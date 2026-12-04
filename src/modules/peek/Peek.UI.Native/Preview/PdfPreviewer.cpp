#include "pch.h"
#include "PdfPreviewer.h"

#include <exception>
#include <utility>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Data.Pdf.h>

namespace
{
    constexpr const wchar_t* kPdfExtensions[] = { L".pdf" };

    // Keeps a WinRT apartment alive for as long as a thread uses WinRT. The apartment is
    // thread local, so a render worker initializes it once instead of on every page.
    void EnsureMtaApartment()
    {
        struct MtaApartment
        {
            MtaApartment() { winrt::init_apartment(winrt::apartment_type::multi_threaded); }
            ~MtaApartment() { winrt::uninit_apartment(); }
        };

        static thread_local MtaApartment apartment;
        (void)apartment;
    }

    // WinRT async operations cannot be awaited by blocking the STA UI thread without a
    // message pump: their completion callback is marshalled back to the STA and would
    // never run, so the UI would deadlock. All WinRT work is therefore done on an MTA
    // thread, where a blocking wait needs no message pump. The caller waits for the
    // result, but the caller here is the render worker, not the UI thread.
    template <typename F>
    void RunOnMtaThread(F&& work)
    {
        std::exception_ptr failure;
        std::thread thread([&]() {
            try
            {
                EnsureMtaApartment();
                work();
            }
            catch (...)
            {
                failure = std::current_exception();
            }
        });
        thread.join();
        if (failure)
        {
            std::rethrow_exception(failure);
        }
    }

    // The Windows Runtime is asynchronous, but the preview interface is not. The operations
    // are therefore awaited with a short lived event.
    template <typename T>
    T AwaitOperation(winrt::Windows::Foundation::IAsyncOperation<T> operation)
    {
        HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event)
        {
            throw winrt::hresult_error(E_FAIL);
        }

        operation.Completed([event](auto&&, auto&&) { SetEvent(event); });
        WaitForSingleObject(event, INFINITE);
        CloseHandle(event);
        return operation.GetResults();
    }

    void AwaitAction(winrt::Windows::Foundation::IAsyncAction action)
    {
        HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event)
        {
            throw winrt::hresult_error(E_FAIL);
        }

        action.Completed([event](auto&&, auto&&) { SetEvent(event); });
        WaitForSingleObject(event, INFINITE);
        CloseHandle(event);
    }
}

bool PdfPreviewer::IsSupported(const FileItem& item)
{
    if (item.is_folder)
    {
        return false;
    }

    const auto extension = item.path.extension().wstring();
    for (const auto* candidate : kPdfExtensions)
    {
        if (_wcsicmp(extension.c_str(), candidate) == 0)
        {
            return true;
        }
    }

    return false;
}

bool PdfPreviewer::Load(const FileItem& item)
{
    // No render from the old document may outlive its WinRT objects.
    StopWorker();
    CloseDocument();
    return PagedPreviewer::Load(item);
}

void PdfPreviewer::CloseDocument()
{
    StopWorker();
    m_document = nullptr;
    m_page_sizes.clear();
}

size_t PdfPreviewer::OpenDocument(const FileItem& item)
{
    CloseDocument();

    size_t count = 0;
    try
    {
        RunOnMtaThread([&]() {
            const auto file = AwaitOperation(
                winrt::Windows::Storage::StorageFile::GetFileFromPathAsync(item.path.c_str()));
            auto document = AwaitOperation(winrt::Windows::Data::Pdf::PdfDocument::LoadFromFileAsync(file));

            const uint32_t page_count = document.PageCount();
            if (page_count == 0)
            {
                return;
            }

            std::vector<SIZE> sizes(page_count);
            for (uint32_t index = 0; index < page_count; ++index)
            {
                const auto page = document.GetPage(index);
                const auto size = page.Size();

                // The page size is kept in device independent pixels (1/96 inch), the unit
                // the PDF runtime reports. It is turned into pixels when the page is shown,
                // so that the page keeps its physical size on the screen.
                sizes[index] = { static_cast<LONG>(std::lround(size.Width)),
                                 static_cast<LONG>(std::lround(size.Height)) };
            }

            m_document = document;
            m_page_sizes = std::move(sizes);
            count = page_count;
        });
    }
    catch (...)
    {
        CloseDocument();
        return 0;
    }

    return count;
}

HBITMAP PdfPreviewer::RenderPage(size_t index, int width, int height)
{
    if (!m_document || width <= 0 || height <= 0)
    {
        return nullptr;
    }

    HBITMAP bitmap = nullptr;
    try
    {
        RunOnMtaThread([&]() {
            const auto page = m_document.GetPage(static_cast<uint32_t>(index));

            auto options = winrt::Windows::Data::Pdf::PdfPageRenderOptions();
            options.DestinationWidth(static_cast<uint32_t>(width));
            options.DestinationHeight(static_cast<uint32_t>(height));

            auto stream = winrt::Windows::Storage::Streams::InMemoryRandomAccessStream();
            AwaitAction(page.RenderToStreamAsync(stream, options));

            const uint64_t size = stream.Size();
            if (size == 0 || size > 64ull * 1024ull * 1024ull)
            {
                return;
            }

            auto reader = winrt::Windows::Storage::Streams::DataReader(stream.GetInputStreamAt(0));
            AwaitOperation(reader.LoadAsync(static_cast<uint32_t>(size)));

            std::vector<uint8_t> bytes(static_cast<size_t>(size));
            reader.ReadBytes(winrt::array_view<uint8_t>(bytes));

            bitmap = DecodeImage(bytes);
        });
    }
    catch (...)
    {
        return nullptr;
    }

    return bitmap;
}

HBITMAP PdfPreviewer::DecodeImage(const std::vector<uint8_t>& bytes)
{
    if (bytes.empty())
    {
        return nullptr;
    }

    try
    {
        if (!m_factory)
        {
            const HRESULT factory_result = CoCreateInstance(CLSID_WICImagingFactory,
                                                            nullptr,
                                                            CLSCTX_INPROC_SERVER,
                                                            IID_PPV_ARGS(&m_factory));
            if (FAILED(factory_result))
            {
                return nullptr;
            }
        }

        CComPtr<IWICStream> stream;
        if (FAILED(m_factory->CreateStream(&stream)) || !stream)
        {
            return nullptr;
        }

        if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()),
                                                static_cast<DWORD>(bytes.size()))))
        {
            return nullptr;
        }

        CComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(m_factory->CreateDecoderFromStream(stream.p,
                                                      nullptr,
                                                      WICDecodeMetadataCacheOnDemand,
                                                      &decoder)) ||
            !decoder)
        {
            return nullptr;
        }

        CComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, &frame)) || !frame)
        {
            return nullptr;
        }

        CComPtr<IWICFormatConverter> converter;
        if (FAILED(m_factory->CreateFormatConverter(&converter)) || !converter)
        {
            return nullptr;
        }

        if (FAILED(converter->Initialize(frame,
                                         GUID_WICPixelFormat32bppBGR,
                                         WICBitmapDitherTypeNone,
                                         nullptr,
                                         0.0,
                                         WICBitmapPaletteTypeCustom)))
        {
            return nullptr;
        }

        // The renderer keeps the aspect ratio of the page, so the bitmap can be a little
        // different from the requested size.
        UINT image_width = 0;
        UINT image_height = 0;
        if (FAILED(frame->GetSize(&image_width, &image_height)) || image_width == 0 || image_height == 0)
        {
            return nullptr;
        }

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = static_cast<LONG>(image_width);
        info.bmiHeader.biHeight = -static_cast<LONG>(image_height);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        void* pixels = nullptr;
        HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!bitmap || !pixels)
        {
            if (bitmap)
            {
                DeleteObject(bitmap);
            }

            return nullptr;
        }

        const UINT stride = image_width * 4;
        const UINT buffer_size = stride * image_height;
        if (FAILED(converter->CopyPixels(nullptr, stride, buffer_size, static_cast<BYTE*>(pixels))))
        {
            DeleteObject(bitmap);
            return nullptr;
        }

        return bitmap;
    }
    catch (...)
    {
        return nullptr;
    }
}

SIZE PdfPreviewer::DocumentPageNaturalSize(size_t index) const
{
    if (index >= m_page_sizes.size())
    {
        return { 1, 1 };
    }

    // The size is measured in device independent pixels (1/96 inch), so it is turned
    // into pixels with the resolution of the screen the page is shown on.
    const double scale = static_cast<double>(m_dpi) / 96.0;
    return { static_cast<LONG>(std::lround(m_page_sizes[index].cx * scale)),
             static_cast<LONG>(std::lround(m_page_sizes[index].cy * scale)) };
}

#include "pch.h"
#include "PptxPreviewer.h"

#include "Trace.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <system_error>

namespace
{
    constexpr const wchar_t* kPptxExtensions[] = { L".pptx", L".ppt", L".ppsx", L".pps" };

    // MsoTriState values used by the PowerPoint object model.
    constexpr LONG kMsoTrue = -1;
    constexpr LONG kMsoFalse = 0;

    HRESULT GetDispId(IDispatch* dispatch, const wchar_t* name, DISPID* id)
    {
        LPOLESTR names[1]{ const_cast<wchar_t*>(name) };
        return dispatch->GetIDsOfNames(IID_NULL, names, 1, LOCALE_USER_DEFAULT, id);
    }

    // DISPPARAMS expects the arguments in reverse order. The arguments are supplied in
    // natural order; only non-owning copies of the VARIANTs are put into the array, the
    // CComVariants keep ownership until the caller returns.
    HRESULT CallDispatch(IDispatch* dispatch,
                         DISPID id,
                         WORD flags,
                         CComVariant* args,
                         UINT count,
                         VARIANT* result)
    {
        std::vector<VARIANTARG> reversed;
        if (count > 0)
        {
            reversed.reserve(count);
            for (UINT i = count; i-- > 0;)
            {
                reversed.push_back(static_cast<const VARIANT&>(args[i]));
            }
        }

        DISPPARAMS params{};
        params.rgvarg = reversed.empty() ? nullptr : reversed.data();
        params.cArgs = count;
        EXCEPINFO exception{};
        UINT bad_argument = 0;
        return dispatch->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &params,
                                result, &exception, &bad_argument);
    }

    HRESULT CallMethod(IDispatch* dispatch,
                       DISPID id,
                       CComVariant* args = nullptr,
                       UINT count = 0,
                       VARIANT* result = nullptr)
    {
        return CallDispatch(dispatch, id, DISPATCH_METHOD, args, count, result);
    }

    HRESULT GetProperty(IDispatch* dispatch, DISPID id, VARIANT* result)
    {
        return CallDispatch(dispatch, id, DISPATCH_PROPERTYGET, nullptr, 0, result);
    }

    HRESULT GetLongProperty(IDispatch* dispatch, DISPID id, LONG* value)
    {
        CComVariant result;
        const HRESULT hr = GetProperty(dispatch, id, &result);
        if (FAILED(hr))
        {
            return hr;
        }

        if (result.vt == VT_I4)
        {
            *value = result.lVal;
            return S_OK;
        }

        if (result.vt == VT_I2)
        {
            *value = result.iVal;
            return S_OK;
        }

        // PowerPoint reports slide dimensions as Single/Float points.
        if (result.vt == VT_R4)
        {
            *value = static_cast<LONG>(std::lround(result.fltVal));
            return S_OK;
        }

        if (result.vt == VT_R8)
        {
            *value = static_cast<LONG>(std::lround(result.dblVal));
            return S_OK;
        }

        return DISP_E_TYPEMISMATCH;
    }

    // An STA that talks to an out-of-process Office server must pump messages while it
    // waits, otherwise COM can reject or delay the calls.
    void PumpMessages()
    {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        Sleep(5);
    }

    // Best effort shutdown: every step is attempted even when a previous one fails.
    void ReleasePowerPoint(CComPtr<IDispatch>& presentation, CComPtr<IDispatch>& application)
    {
        if (presentation)
        {
            DISPID close_id = 0;
            if (SUCCEEDED(GetDispId(presentation, L"Close", &close_id)))
            {
                CComVariant save_changes(static_cast<LONG>(kMsoFalse));
                (void)CallMethod(presentation, close_id, &save_changes, 1);
            }

            presentation.Release();
        }

        if (application)
        {
            DISPID quit_id = 0;
            if (SUCCEEDED(GetDispId(application, L"Quit", &quit_id)))
            {
                (void)CallMethod(application, quit_id);
            }

            application.Release();
        }
    }
}

PptxPreviewer::~PptxPreviewer()
{
    StopExport();
    DeleteTempDirectory();
}

bool PptxPreviewer::IsSupported(const FileItem& item)
{
    if (item.is_folder)
    {
        return false;
    }

    const auto extension = item.path.extension().wstring();
    for (const auto* candidate : kPptxExtensions)
    {
        if (_wcsicmp(extension.c_str(), candidate) == 0)
        {
            return true;
        }
    }

    return false;
}

bool PptxPreviewer::Load(const FileItem& item)
{
    StopExport();
    DeleteTempDirectory();

    if (!IsSupported(item))
    {
        return false;
    }

    wchar_t temp_root[MAX_PATH]{};
    if (GetTempPathW(ARRAYSIZE(temp_root), temp_root) == 0)
    {
        PEEK_TRACE("PptxPreviewer: GetTempPathW failed, error=%lu", GetLastError());
        return false;
    }

    GUID guid{};
    if (FAILED(CoCreateGuid(&guid)))
    {
        PEEK_TRACE("PptxPreviewer: CoCreateGuid failed");
        return false;
    }

    wchar_t unique[64]{};
    if (StringFromGUID2(guid, unique, ARRAYSIZE(unique)) == 0)
    {
        PEEK_TRACE("PptxPreviewer: StringFromGUID2 failed");
        return false;
    }

    m_temp_directory = std::wstring(temp_root) + L"PeekPptx_" + unique;
    std::error_code ec;
    std::filesystem::create_directories(m_temp_directory, ec);
    if (ec)
    {
        PEEK_TRACE("PptxPreviewer: cannot create temp directory, error=%s", ec.message().c_str());
        DeleteTempDirectory();
        return false;
    }

    {
        std::lock_guard lock(m_metadata_mutex);
        m_slide_sizes.clear();
        m_metadata_ready = false;
    }

    m_requested_slide = 0;
    m_stop_export = false;
    m_export_thread = std::thread(&PptxPreviewer::ExportThread, this, item);

    // Wait for the slide count and page size only. The deck keeps exporting after this.
    if (!WaitForSlideCount())
    {
        PEEK_TRACE("PptxPreviewer: PowerPoint did not report the slide deck in time");
        StopExport();
        DeleteTempDirectory();
        return false;
    }

    return PagedPreviewer::Load(item);
}

void PptxPreviewer::ExportThread(FileItem item)
{
    const auto publish_failure = [this] {
        std::lock_guard lock(m_metadata_mutex);
        m_slide_sizes.clear();
        m_metadata_ready = true;
        m_metadata_cv.notify_all();
    };

    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(apartment))
    {
        PEEK_TRACE("PptxPreviewer: CoInitializeEx failed, hr=0x%08X", static_cast<unsigned>(apartment));
        publish_failure();
        return;
    }

    struct Uninitialize
    {
        ~Uninitialize() { CoUninitialize(); }
    } uninitialize;

    CLSID clsid{};
    HRESULT hr = CLSIDFromProgID(L"PowerPoint.Application", &clsid);
    if (FAILED(hr))
    {
        PEEK_TRACE("PptxPreviewer: PowerPoint.Application is not registered, hr=0x%08X", static_cast<unsigned>(hr));
        publish_failure();
        return;
    }

    CComPtr<IDispatch> application;
    hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&application));
    if (FAILED(hr) || !application)
    {
        PEEK_TRACE("PptxPreviewer: cannot start PowerPoint, hr=0x%08X", static_cast<unsigned>(hr));
        publish_failure();
        return;
    }

    CComPtr<IDispatch> presentation;
    struct Cleanup
    {
        CComPtr<IDispatch>& presentation;
        CComPtr<IDispatch>& application;

        ~Cleanup() { ReleasePowerPoint(presentation, application); }
    } cleanup{ presentation, application };

    DISPID presentations_id = 0;
    if (FAILED(GetDispId(application, L"Presentations", &presentations_id)))
    {
        publish_failure();
        return;
    }

    CComVariant presentations;
    hr = GetProperty(application, presentations_id, &presentations);
    if (FAILED(hr) || presentations.vt != VT_DISPATCH || !presentations.pdispVal)
    {
        publish_failure();
        return;
    }

    CComPtr<IDispatch> collection = presentations.pdispVal;

    DISPID open_id = 0;
    if (FAILED(GetDispId(collection, L"Open", &open_id)))
    {
        publish_failure();
        return;
    }

    // Presentations.Open(FileName, ReadOnly, Untitled, WithWindow)
    CComVariant open_args[4];
    open_args[0] = item.path.c_str();
    open_args[1] = static_cast<LONG>(kMsoTrue);
    open_args[2] = static_cast<LONG>(kMsoTrue);
    open_args[3] = static_cast<LONG>(kMsoFalse);

    CComVariant opened;
    hr = CallMethod(collection, open_id, open_args, 4, &opened);
    if (FAILED(hr) || opened.vt != VT_DISPATCH || !opened.pdispVal)
    {
        PEEK_TRACE("PptxPreviewer: Presentations.Open failed, hr=0x%08X", static_cast<unsigned>(hr));
        publish_failure();
        return;
    }

    presentation = opened.pdispVal;

    DISPID slides_id = 0;
    DISPID width_id = 0;
    DISPID height_id = 0;
    if (FAILED(GetDispId(presentation, L"Slides", &slides_id)) ||
        FAILED(GetDispId(presentation, L"SlideWidth", &width_id)) ||
        FAILED(GetDispId(presentation, L"SlideHeight", &height_id)))
    {
        publish_failure();
        return;
    }

    CComVariant slides_value;
    LONG slide_count = 0;
    LONG slide_width = 0;
    LONG slide_height = 0;
    if (FAILED(GetProperty(presentation, slides_id, &slides_value)) ||
        slides_value.vt != VT_DISPATCH || !slides_value.pdispVal ||
        FAILED(GetLongProperty(presentation, width_id, &slide_width)) ||
        FAILED(GetLongProperty(presentation, height_id, &slide_height)))
    {
        publish_failure();
        return;
    }

    CComPtr<IDispatch> slides = slides_value.pdispVal;
    DISPID slides_count_id = 0;
    if (FAILED(GetDispId(slides, L"Count", &slides_count_id)) ||
        FAILED(GetLongProperty(slides, slides_count_id, &slide_count)) ||
        slide_count <= 0 || slide_width <= 0 || slide_height <= 0)
    {
        publish_failure();
        return;
    }

    // PowerPoint reports points (1/72 inch). PagedPreviewer works in DIP (1/96 inch).
    const LONG dip_width = static_cast<LONG>(std::lround(slide_width * 96.0 / 72.0));
    const LONG dip_height = static_cast<LONG>(std::lround(slide_height * 96.0 / 72.0));

    std::vector<SIZE> sizes(static_cast<size_t>(slide_count), { dip_width, dip_height });
    {
        std::lock_guard lock(m_metadata_mutex);
        m_slide_sizes = std::move(sizes);
        m_metadata_ready = true;
        m_metadata_cv.notify_all();
    }

    PEEK_TRACE("PptxPreviewer: deck has %ld slides, %ldx%ld pt", slide_count, slide_width, slide_height);

    // Export at roughly twice the physical slide size, capped so that a huge slide does
    // not produce an unreasonable PNG.
    const double scale = std::min({ 2.0, 1920.0 / slide_width, 1440.0 / slide_height });
    const LONG export_width = std::max(320L, static_cast<LONG>(std::lround(slide_width * scale)));
    const LONG export_height = std::max(240L, static_cast<LONG>(std::lround(slide_height * scale)));

    DISPID item_id = 0;
    if (FAILED(GetDispId(slides, L"Item", &item_id)))
    {
        return;
    }

    std::vector<bool> exported(static_cast<size_t>(slide_count), false);
    size_t next = 0;
    while (!m_stop_export && next < exported.size())
    {
        const size_t requested = m_requested_slide.load();
        const size_t target = (requested < exported.size() && !exported[requested]) ? requested : next;
        if (exported[target])
        {
            while (next < exported.size() && exported[next])
            {
                ++next;
            }
            continue;
        }

        CComVariant index_argument(static_cast<LONG>(target + 1));
        CComVariant slide_value;
        hr = CallMethod(slides, item_id, &index_argument, 1, &slide_value);
        if (FAILED(hr) || slide_value.vt != VT_DISPATCH || !slide_value.pdispVal)
        {
            PEEK_TRACE("PptxPreviewer: Slides.Item(%zu) failed, hr=0x%08X", target + 1, static_cast<unsigned>(hr));
            exported[target] = true;
            continue;
        }

        CComPtr<IDispatch> slide = slide_value.pdispVal;
        DISPID export_id = 0;
        if (SUCCEEDED(GetDispId(slide, L"Export", &export_id)))
        {
            CComVariant export_args[4];
            export_args[0] = SlidePath(target).c_str();
            export_args[1] = L"PNG";
            export_args[2] = export_width;
            export_args[3] = export_height;
            hr = CallMethod(slide, export_id, export_args, 4);
            if (FAILED(hr))
            {
                PEEK_TRACE("PptxPreviewer: Slide.Export(%zu) failed, hr=0x%08X", target + 1, static_cast<unsigned>(hr));
            }
        }

        exported[target] = true;
        while (next < exported.size() && exported[next])
        {
            ++next;
        }

        PumpMessages();
    }

    PEEK_TRACE("PptxPreviewer: export thread finished, %zu slides", exported.size());
}

bool PptxPreviewer::WaitForSlideCount()
{
    std::unique_lock lock(m_metadata_mutex);
    const bool ready = m_metadata_cv.wait_for(lock,
                                               std::chrono::seconds(15),
                                               [this] { return m_metadata_ready; });
    return ready && !m_slide_sizes.empty();
}

void PptxPreviewer::StopExport()
{
    m_stop_export = true;
    if (m_export_thread.joinable())
    {
        m_export_thread.join();
    }

    std::lock_guard lock(m_metadata_mutex);
    m_slide_sizes.clear();
    m_metadata_ready = false;
}

void PptxPreviewer::DeleteTempDirectory()
{
    if (m_temp_directory.empty())
    {
        return;
    }

    std::error_code ec;
    std::filesystem::remove_all(m_temp_directory, ec);
    m_temp_directory.clear();
}

std::wstring PptxPreviewer::SlidePath(size_t index) const
{
    return m_temp_directory + L"\\slide-" + std::to_wstring(index) + L".png";
}

HBITMAP PptxPreviewer::DecodeSlide(const std::wstring& path, int width, int height)
{
    if (width <= 0 || height <= 0)
    {
        return nullptr;
    }

    try
    {
        if (!m_factory)
        {
            const HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory,
                                                nullptr,
                                                CLSCTX_INPROC_SERVER,
                                                IID_PPV_ARGS(&m_factory));
            if (FAILED(hr) || !m_factory)
            {
                return nullptr;
            }
        }

        CComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(m_factory->CreateDecoderFromFilename(path.c_str(),
                                                        nullptr,
                                                        GENERIC_READ,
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

        CComPtr<IWICBitmapScaler> scaler;
        if (FAILED(m_factory->CreateBitmapScaler(&scaler)) || !scaler ||
            FAILED(scaler->Initialize(frame,
                                      static_cast<UINT>(width),
                                      static_cast<UINT>(height),
                                      WICBitmapInterpolationModeFant)))
        {
            return nullptr;
        }

        CComPtr<IWICFormatConverter> converter;
        if (FAILED(m_factory->CreateFormatConverter(&converter)) || !converter ||
            FAILED(converter->Initialize(scaler,
                                         GUID_WICPixelFormat32bppBGR,
                                         WICBitmapDitherTypeNone,
                                         nullptr,
                                         0.0,
                                         WICBitmapPaletteTypeCustom)))
        {
            return nullptr;
        }

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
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

        if (FAILED(converter->CopyPixels(nullptr,
                                         static_cast<UINT>(width) * 4,
                                         static_cast<UINT>(width) * static_cast<UINT>(height) * 4,
                                         static_cast<BYTE*>(pixels))))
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

size_t PptxPreviewer::OpenDocument(const FileItem&)
{
    std::lock_guard lock(m_metadata_mutex);
    return m_slide_sizes.size();
}

HBITMAP PptxPreviewer::RenderPage(size_t index, int width, int height)
{
    // Only the page the user is looking at may jump the export queue. A thumbnail
    // request must not push the visible page back behind another slide.
    if (index == CurrentPage())
    {
        m_requested_slide = index;
    }

    const std::wstring path = SlidePath(index);

    // The export thread writes slides one by one. Waiting here happens on the render
    // worker, so the UI stays responsive while a later slide is being produced.
    for (int attempt = 0; attempt < 1200 && !m_stop_export; ++attempt)
    {
        std::error_code ec;
        if (std::filesystem::exists(path, ec) && std::filesystem::file_size(path, ec) > 0)
        {
            return DecodeSlide(path, width, height);
        }

        Sleep(25);
    }

    return nullptr;
}

SIZE PptxPreviewer::DocumentPageNaturalSize(size_t index) const
{
    std::lock_guard lock(m_metadata_mutex);
    if (index >= m_slide_sizes.size())
    {
        return { 1, 1 };
    }

    return m_slide_sizes[index];
}

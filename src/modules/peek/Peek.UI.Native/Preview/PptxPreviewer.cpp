#include "pch.h"
#include "PptxPreviewer.h"

#include "Trace.h"

#include <cstdint>
#include <system_error>

namespace
{
    constexpr const wchar_t* kPptxExtensions[] = { L".pptx", L".ppt", L".ppsx", L".pps" };

    // MsoTriState values used by the PowerPoint object model.
    constexpr LONG kMsoTrue = -1;
    constexpr LONG kMsoFalse = 0;

    // PpSaveAsFileType.ppSaveAsPDF
    constexpr LONG kPpSaveAsPdf = 32;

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

    // Best effort shutdown. Nothing here is allowed to leave a POWERPNT.EXE behind,
    // so every step is attempted even when a previous one failed.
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
    // The WinRT document has to go before its temporary file is removed.
    m_pdf.reset();
    DeleteTempPdf();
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

std::wstring PptxPreviewer::MakeTempPdfPath()
{
    wchar_t directory[MAX_PATH]{};
    if (GetTempPathW(ARRAYSIZE(directory), directory) == 0)
    {
        PEEK_TRACE("PptxPreviewer: GetTempPathW failed, error=%lu", GetLastError());
        return {};
    }

    GUID guid{};
    const HRESULT guid_result = CoCreateGuid(&guid);
    if (FAILED(guid_result))
    {
        PEEK_TRACE("PptxPreviewer: CoCreateGuid failed, hr=0x%08lX", guid_result);
        return {};
    }

    wchar_t unique[64]{};
    if (StringFromGUID2(guid, unique, ARRAYSIZE(unique)) == 0)
    {
        PEEK_TRACE("PptxPreviewer: StringFromGUID2 failed");
        return {};
    }

    std::wstring name = L"PeekPptx_";
    name += unique;
    name += L".pdf";
    return std::wstring(directory) + name;
}

bool PptxPreviewer::ConvertToPdf(const FileItem& item, const std::wstring& pdf_path)
{
    CLSID clsid{};
    HRESULT hr = CLSIDFromProgID(L"PowerPoint.Application", &clsid);
    if (FAILED(hr))
    {
        PEEK_TRACE("PptxPreviewer: PowerPoint.Application is not registered, hr=0x%08lX", hr);
        return false;
    }

    // A private hidden instance is created instead of attaching to a running one, so
    // quitting it can never close a presentation the user has open.
    CComPtr<IDispatch> application;
    hr = CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&application));
    if (FAILED(hr) || !application)
    {
        PEEK_TRACE("PptxPreviewer: cannot start PowerPoint, hr=0x%08lX", hr);
        return false;
    }

    CComPtr<IDispatch> presentation;

    // Runs on every exit path, including the successful one: Presentation.Close() followed
    // by Application.Quit(). The CComPtr destructors run afterwards and release the
    // interfaces for good.
    struct Cleanup
    {
        CComPtr<IDispatch>& presentation;
        CComPtr<IDispatch>& application;

        ~Cleanup() { ReleasePowerPoint(presentation, application); }
    } cleanup{ presentation, application };

    DISPID presentations_id = 0;
    hr = GetDispId(application, L"Presentations", &presentations_id);
    if (FAILED(hr))
    {
        PEEK_TRACE("PptxPreviewer: GetIDsOfNames(Presentations) failed, hr=0x%08lX", hr);
        return false;
    }

    CComVariant presentations;
    hr = GetProperty(application, presentations_id, &presentations);
    if (FAILED(hr) || presentations.vt != VT_DISPATCH || !presentations.pdispVal)
    {
        PEEK_TRACE("PptxPreviewer: Application.Presentations failed, hr=0x%08lX", hr);
        return false;
    }

    CComPtr<IDispatch> collection = presentations.pdispVal;

    DISPID open_id = 0;
    hr = GetDispId(collection, L"Open", &open_id);
    if (FAILED(hr))
    {
        PEEK_TRACE("PptxPreviewer: GetIDsOfNames(Open) failed, hr=0x%08lX", hr);
        return false;
    }

    // Presentations.Open(FileName, ReadOnly, Untitled, WithWindow)
    CComVariant open_args[4];
    open_args[0] = item.path.c_str();
    open_args[1] = static_cast<LONG>(kMsoTrue);   // ReadOnly
    open_args[2] = static_cast<LONG>(kMsoTrue);   // Untitled: edit a hidden copy
    open_args[3] = static_cast<LONG>(kMsoFalse);  // WithWindow: no visible window

    CComVariant opened;
    hr = CallMethod(collection, open_id, open_args, 4, &opened);
    if (FAILED(hr) || opened.vt != VT_DISPATCH || !opened.pdispVal)
    {
        PEEK_TRACE("PptxPreviewer: Presentations.Open failed, hr=0x%08lX", hr);
        return false;
    }

    presentation = opened.pdispVal;

    DISPID save_id = 0;
    hr = GetDispId(presentation, L"SaveAs", &save_id);
    if (FAILED(hr))
    {
        PEEK_TRACE("PptxPreviewer: GetIDsOfNames(SaveAs) failed, hr=0x%08lX", hr);
        return false;
    }

    // Presentation.SaveAs(Filename, FileFormat)
    CComVariant save_args[2];
    save_args[0] = pdf_path.c_str();
    save_args[1] = static_cast<LONG>(kPpSaveAsPdf);

    hr = CallMethod(presentation, save_id, save_args, 2);
    if (FAILED(hr))
    {
        PEEK_TRACE("PptxPreviewer: Presentation.SaveAs failed, hr=0x%08lX", hr);
        return false;
    }

    std::error_code ec;
    const uintmax_t size = std::filesystem::file_size(pdf_path, ec);
    if (ec || size == 0)
    {
        PEEK_TRACE("PptxPreviewer: converted PDF is missing or empty, size=%llu",
                   static_cast<unsigned long long>(size));
        return false;
    }

    PEEK_TRACE("PptxPreviewer: converted '%ls' to PDF (%llu bytes)",
               item.path.c_str(),
               static_cast<unsigned long long>(size));
    return true;
}

void PptxPreviewer::DeleteTempPdf()
{
    if (m_temp_pdf.empty())
    {
        return;
    }

    std::error_code ec;
    std::filesystem::remove(m_temp_pdf, ec);
    m_temp_pdf.clear();
}

bool PptxPreviewer::Load(const FileItem& item)
{
    // Release the old document before its temporary file is deleted.
    m_pdf.reset();
    DeleteTempPdf();

    if (!IsSupported(item))
    {
        PEEK_TRACE("PptxPreviewer: unsupported item '%ls'", item.path.c_str());
        return false;
    }

    const std::wstring path = MakeTempPdfPath();
    if (path.empty())
    {
        return false;
    }

    if (!ConvertToPdf(item, path))
    {
        std::error_code ec;
        std::filesystem::remove(path, ec);
        return false;
    }

    auto previewer = std::make_unique<PdfPreviewer>();
    const FileItem pdf_item = FileItem::FromPath(path);
    if (!previewer->Load(pdf_item))
    {
        PEEK_TRACE("PptxPreviewer: PdfPreviewer::Load failed for converted PDF");
        // The previewer has to go before the file it has just opened.
        previewer.reset();
        std::error_code ec;
        std::filesystem::remove(path, ec);
        return false;
    }

    previewer->SetDpi(m_dpi);
    m_pdf = std::move(previewer);
    m_temp_pdf = path;
    return true;
}

SIZE PptxPreviewer::PreferredSize() const
{
    return m_pdf ? m_pdf->PreferredSize() : SIZE{ 0, 0 };
}

SIZE PptxPreviewer::ContentSize() const
{
    return m_pdf ? m_pdf->ContentSize() : SIZE{ 0, 0 };
}

SIZE PptxPreviewer::ChromeSize() const
{
    return m_pdf ? m_pdf->ChromeSize() : SIZE{ 0, 0 };
}

void PptxPreviewer::SetDpi(UINT dpi)
{
    m_dpi = dpi == 0 ? 96 : dpi;
    if (m_pdf)
    {
        m_pdf->SetDpi(m_dpi);
    }
}

void PptxPreviewer::SetHostWindow(HWND window)
{
    if (m_pdf)
    {
        m_pdf->SetHostWindow(window);
    }
}

void PptxPreviewer::OnRenderCompleted()
{
    if (m_pdf)
    {
        m_pdf->OnRenderCompleted();
    }
}

void PptxPreviewer::Paint(HDC dc, const RECT& client)
{
    if (m_pdf)
    {
        m_pdf->Paint(dc, client);
    }
}

bool PptxPreviewer::Scroll(int steps, POINT cursor)
{
    return m_pdf ? m_pdf->Scroll(steps, cursor) : false;
}

bool PptxPreviewer::Zoom(int steps, POINT cursor)
{
    return m_pdf ? m_pdf->Zoom(steps, cursor) : false;
}

bool PptxPreviewer::ResetZoom()
{
    return m_pdf ? m_pdf->ResetZoom() : false;
}

bool PptxPreviewer::CanRotate() const
{
    return m_pdf ? m_pdf->CanRotate() : false;
}

int PptxPreviewer::Rotation() const
{
    return m_pdf ? m_pdf->Rotation() : 0;
}

bool PptxPreviewer::Rotate(int steps)
{
    return m_pdf ? m_pdf->Rotate(steps) : false;
}

void PptxPreviewer::OnSurfaceClick()
{
    if (m_pdf)
    {
        m_pdf->OnSurfaceClick();
    }
}

void PptxPreviewer::OnPointerHover(bool hovered)
{
    if (m_pdf)
    {
        m_pdf->OnPointerHover(hovered);
    }
}

bool PptxPreviewer::OnPointerDown(POINT point)
{
    return m_pdf ? m_pdf->OnPointerDown(point) : false;
}

void PptxPreviewer::OnPointerMove(POINT point)
{
    if (m_pdf)
    {
        m_pdf->OnPointerMove(point);
    }
}

void PptxPreviewer::OnPointerUp()
{
    if (m_pdf)
    {
        m_pdf->OnPointerUp();
    }
}

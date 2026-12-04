#pragma once

#include "PdfPreviewer.h"

#include <filesystem>
#include <memory>
#include <string>

// Converts a PowerPoint presentation into a temporary PDF on load and shows that PDF
// with PdfPreviewer. Presentations therefore get the same auto sizing, page thumbnail
// strip, zoom and rotation as every other paged document instead of a fixed-size shell
// preview with black bars.
//
// The conversion uses late-bound PowerPoint automation (no type library import and no
// new link dependencies). On a machine without PowerPoint it simply fails and the host
// falls back to the shell preview handler.
class PptxPreviewer : public IPreviewer
{
public:
    ~PptxPreviewer() override;

    static bool IsSupported(const FileItem& item);

    bool Load(const FileItem& item) override;

    SIZE PreferredSize() const override;
    SIZE ContentSize() const override;
    SIZE ChromeSize() const override;

    void SetDpi(UINT dpi) override;
    void SetHostWindow(HWND window) override;
    void OnRenderCompleted() override;

    void Paint(HDC dc, const RECT& client) override;
    bool Scroll(int steps, POINT cursor) override;
    bool Zoom(int steps, POINT cursor) override;
    bool ResetZoom() override;

    bool CanRotate() const override;
    int Rotation() const override;
    bool Rotate(int steps) override;

    void OnSurfaceClick() override;
    void OnPointerHover(bool hovered) override;
    bool OnPointerDown(POINT point) override;
    void OnPointerMove(POINT point) override;
    void OnPointerUp() override;

private:
    static bool ConvertToPdf(const FileItem& item, const std::wstring& pdf_path);
    static std::wstring MakeTempPdfPath();

    // Removes the converted PDF. The document is released first, so no WinRT handle is
    // still holding the file open.
    void DeleteTempPdf();

    std::unique_ptr<PdfPreviewer> m_pdf;
    std::wstring m_temp_pdf;
};

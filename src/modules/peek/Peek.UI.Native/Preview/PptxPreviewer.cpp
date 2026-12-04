#include "pch.h"
#include "PptxPreviewer.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

namespace
{
    constexpr const wchar_t* kPptxExtensions[] = { L".pptx", L".pptm", L".ppsx", L".ppsm" };

    constexpr COLORREF kTextColor = RGB(0x24, 0x29, 0x2F);
    constexpr COLORREF kTableBorderColor = RGB(0xD0, 0xD7, 0xDE);
    constexpr COLORREF kPlaceholderFill = RGB(0xF0, 0xF2, 0xF5);

    // A colour that is not used by a presentation, so that it can mark the pixels of a
    // scratch surface that were not drawn on.
    constexpr COLORREF kSentinel = RGB(255, 0, 255);
    constexpr int kSentinelBlue = 255;
    constexpr int kSentinelGreen = 0;
    constexpr int kSentinelRed = 255;

    // EMU per point, the unit the sizes of a run are given in.
    constexpr double kEmuPerPoint = 12700.0;
    constexpr double kEmuPerInch = 914400.0;

    // A 2x3 matrix, laid out the way GDI's XFORM is: a point is mapped to
    // (a * x + c * y + e, b * x + d * y + f).
    struct Transform
    {
        double a = 1.0;
        double b = 0.0;
        double c = 0.0;
        double d = 1.0;
        double e = 0.0;
        double f = 0.0;
    };

    // Applies n first, then m.
    constexpr Transform Compose(const Transform& m, const Transform& n)
    {
        Transform result;
        result.a = m.a * n.a + m.c * n.b;
        result.b = m.b * n.a + m.d * n.b;
        result.c = m.a * n.c + m.c * n.d;
        result.d = m.b * n.c + m.d * n.d;
        result.e = m.a * n.e + m.c * n.f + m.e;
        result.f = m.b * n.e + m.d * n.f + m.f;
        return result;
    }

    constexpr Transform Translate(double x, double y)
    {
        Transform result;
        result.e = x;
        result.f = y;
        return result;
    }

    constexpr Transform ScaleBy(double x, double y)
    {
        Transform result;
        result.a = x;
        result.d = y;
        return result;
    }

    Transform Rotate(double radians)
    {
        Transform result;
        result.a = std::cos(radians);
        result.b = std::sin(radians);
        result.c = -std::sin(radians);
        result.d = std::cos(radians);
        return result;
    }

    constexpr XFORM ToXform(const Transform& transform)
    {
        XFORM result{};
        result.eM11 = static_cast<FLOAT>(transform.a);
        result.eM12 = static_cast<FLOAT>(transform.b);
        result.eM21 = static_cast<FLOAT>(transform.c);
        result.eM22 = static_cast<FLOAT>(transform.d);
        result.eDx = static_cast<FLOAT>(transform.e);
        result.eDy = static_cast<FLOAT>(transform.f);
        return result;
    }

    // The smallest rectangle that holds the given rectangle after it was transformed.
    RECT DeviceBox(const Transform& transform, long long x0, long long y0, long long x1, long long y1)
    {
        const double xs[] = { static_cast<double>(x0), static_cast<double>(x1), static_cast<double>(x1), static_cast<double>(x0) };
        const double ys[] = { static_cast<double>(y0), static_cast<double>(y0), static_cast<double>(y1), static_cast<double>(y1) };

        double left = 0.0;
        double top = 0.0;
        double right = 0.0;
        double bottom = 0.0;

        for (int corner = 0; corner < 4; ++corner)
        {
            const double x = transform.a * xs[corner] + transform.c * ys[corner] + transform.e;
            const double y = transform.b * xs[corner] + transform.d * ys[corner] + transform.f;
            if (corner == 0)
            {
                left = right = x;
                top = bottom = y;
            }
            else
            {
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }

        RECT result{};
        result.left = static_cast<LONG>(std::floor(left));
        result.top = static_cast<LONG>(std::floor(top));
        result.right = static_cast<LONG>(std::ceil(right));
        result.bottom = static_cast<LONG>(std::ceil(bottom));
        return result;
    }

    // Maps the own coordinate space of a shape onto the space of its parent.
    Transform LocalTransform(const pptx::Shape& shape)
    {
        Transform result = Translate(static_cast<double>(shape.x), static_cast<double>(shape.y));
        result = Compose(result, Translate(static_cast<double>(shape.cx) / 2.0, static_cast<double>(shape.cy) / 2.0));

        if (shape.rotation != 0)
        {
            const double radians = static_cast<double>(shape.rotation) / 60000.0 * 3.14159265358979323846 / 180.0;
            result = Compose(result, Rotate(radians));
        }

        if (shape.flip_h || shape.flip_v)
        {
            result = Compose(result, ScaleBy(shape.flip_h ? -1.0 : 1.0, shape.flip_v ? -1.0 : 1.0));
        }

        return Compose(result, Translate(-static_cast<double>(shape.cx) / 2.0, -static_cast<double>(shape.cy) / 2.0));
    }

    // Maps the coordinate space of the children of a group onto the space of its parent.
    Transform GroupTransform(const pptx::Shape& shape)
    {
        Transform result = LocalTransform(shape);

        double scale_x = 1.0;
        double scale_y = 1.0;
        if (shape.has_child_space && shape.child_cx > 0 && shape.child_cy > 0)
        {
            scale_x = static_cast<double>(shape.cx) / static_cast<double>(shape.child_cx);
            scale_y = static_cast<double>(shape.cy) / static_cast<double>(shape.child_cy);
            result = Compose(result, Translate(-static_cast<double>(shape.child_x), -static_cast<double>(shape.child_y)));
        }

        return Compose(result, ScaleBy(scale_x, scale_y));
    }

    // The characters that can be broken anywhere, so that a line of them can wrap.
    constexpr bool IsWideCharacter(wchar_t c)
    {
        return (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF) ||
               (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) ||
               (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFF60) ||
               (c >= 0xFFE0 && c <= 0xFFE6);
    }

    // The render worker is a plain std::thread, so it needs an apartment of its own
    // before WIC can be used on it.
    void EnsureComApartment()
    {
        struct Apartment
        {
            bool owned = false;

            Apartment()
            {
                owned = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
            }

            ~Apartment()
            {
                if (owned)
                {
                    CoUninitialize();
                }
            }
        };

        static thread_local Apartment apartment;
        (void)apartment;
    }

    // A piece of text that is measured and drawn as a unit.
    struct Piece
    {
        std::wstring text;
        const pptx::Run* run = nullptr;
        int width = 0;
        int font_pixels = 0;
        bool space = false;
        bool line_break = false;
    };

    struct Line
    {
        std::vector<Piece> pieces;
        int width = 0;
        int height = 0;
        int indent = 0;
        int space_before = 0;
        bool first_of_paragraph = false;
        bool last_of_paragraph = false;
        pptx::Align align = pptx::Align::Left;
        bool bullet = false;
        bool numbered = false;
        int number = 0;
        std::wstring bullet_char;
        const pptx::Run* bullet_run = nullptr;
        int bullet_font_pixels = 0;
    };

    class Renderer
    {
    public:
        using DecodeImage = std::function<HBITMAP(const std::wstring&)>;

        Renderer(HDC dc,
                 void* pixels,
                 int width,
                 int height,
                 long long slide_cx,
                 long long slide_cy,
                 std::wstring theme_font,
                 DecodeImage decode) :
            m_dc(dc),
            m_pixels(static_cast<uint8_t*>(pixels)),
            m_width(width),
            m_height(height),
            m_stride(width * 4),
            m_scale_x(static_cast<double>(width) / static_cast<double>(slide_cx)),
            m_scale_y(static_cast<double>(height) / static_cast<double>(slide_cy)),
            m_pixels_per_point(static_cast<double>(width) / (static_cast<double>(slide_cx) / kEmuPerPoint)),
            m_theme_font(std::move(theme_font)),
            m_decode(std::move(decode))
        {
            m_page = { 0, 0, width, height };
            m_scale = ScaleBy(m_scale_x, m_scale_y);
            SetGraphicsMode(m_dc, GM_ADVANCED);
        }

        ~Renderer()
        {
            for (const auto& entry : m_fonts)
            {
                DeleteObject(entry.second);
            }
        }

        Renderer(const Renderer&) = delete;
        Renderer& operator=(const Renderer&) = delete;

        void Draw(const std::vector<pptx::Shape>& shapes)
        {
            for (const auto& shape : shapes)
            {
                DrawShape(shape, Transform{});
            }
        }

    private:
        int ToX(long long emu) const { return static_cast<int>(std::lround(static_cast<double>(emu) * m_scale_x)); }
        int ToY(long long emu) const { return static_cast<int>(std::lround(static_cast<double>(emu) * m_scale_y)); }
        int FontPixels(int hundredths) const
        {
            return std::max(1, static_cast<int>(std::lround(static_cast<double>(hundredths) / 100.0 * m_pixels_per_point)));
        }

        void ResetTransform()
        {
            XFORM identity{};
            identity.eM11 = 1.0f;
            identity.eM22 = 1.0f;
            SetWorldTransform(m_dc, &identity);
        }

        HFONT Font(int pixels, bool bold, bool italic, const std::wstring& face)
        {
            const std::wstring key = std::to_wstring(pixels) + L'|' + (bold ? L"1" : L"0") + (italic ? L"1" : L"0") + L'|' + face;
            const auto cached = m_fonts.find(key);
            if (cached != m_fonts.end())
            {
                return cached->second;
            }

            const wchar_t* family = face.empty() ? m_theme_font.c_str() : face.c_str();
            HFONT font = CreateFontW(-pixels,
                                     0,
                                     0,
                                     0,
                                     bold ? FW_BOLD : FW_NORMAL,
                                     italic ? TRUE : FALSE,
                                     FALSE,
                                     FALSE,
                                     DEFAULT_CHARSET,
                                     OUT_DEFAULT_PRECIS,
                                     CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH | FF_DONTCARE,
                                     family);
            if (!font)
            {
                // A stock font must not be put into the cache, it is not ours to delete.
                return static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
            }

            m_fonts.emplace(key, font);
            return font;
        }

        int Measure(const std::wstring& text, int pixels, const pptx::Run& run)
        {
            if (text.empty())
            {
                return 0;
            }

            const HGDIOBJ previous = SelectObject(m_dc, Font(pixels, run.bold, run.italic, run.font));
            RECT measure{ 0, 0, 0, 0 };
            DrawTextW(m_dc, text.c_str(), static_cast<int>(text.size()), &measure, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(m_dc, previous);
            return measure.right - measure.left;
        }

        // -----------------------------------------------------------------
        // Geometry
        // -----------------------------------------------------------------

        static void DrawGeometry(HDC dc,
                                 const Transform& transform,
                                 long long x0,
                                 long long y0,
                                 long long x1,
                                 long long y1,
                                 bool rounded,
                                 long long radius,
                                 bool has_fill,
                                 COLORREF fill,
                                 bool has_line,
                                 COLORREF line,
                                 long long line_width)
        {
            const XFORM xform = ToXform(transform);
            SetWorldTransform(dc, &xform);

            HBRUSH brush = has_fill ? CreateSolidBrush(fill) : nullptr;
            HPEN pen = has_line ? CreatePen(PS_SOLID, static_cast<int>(std::max<long long>(1, line_width)), line) : nullptr;

            const HGDIOBJ old_brush = SelectObject(dc, brush ? brush : GetStockObject(NULL_BRUSH));
            const HGDIOBJ old_pen = SelectObject(dc, pen ? pen : GetStockObject(NULL_PEN));

            if (rounded && radius > 0)
            {
                RoundRect(dc,
                          static_cast<int>(x0),
                          static_cast<int>(y0),
                          static_cast<int>(x1),
                          static_cast<int>(y1),
                          static_cast<int>(radius * 2),
                          static_cast<int>(radius * 2));
            }
            else
            {
                Rectangle(dc, static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1), static_cast<int>(y1));
            }

            SelectObject(dc, old_pen);
            SelectObject(dc, old_brush);
            if (pen)
            {
                DeleteObject(pen);
            }
            if (brush)
            {
                DeleteObject(brush);
            }
        }

        // A translucent fill cannot be drawn with GDI directly, so the shape is drawn
        // into a scratch surface and blended into the pixels of the page by hand.
        void PaintTranslucent(const Transform& transform,
                              long long x0,
                              long long y0,
                              long long x1,
                              long long y1,
                              bool rounded,
                              long long radius,
                              COLORREF fill,
                              double alpha,
                              bool has_line,
                              COLORREF line,
                              long long line_width)
        {
            RECT box = DeviceBox(transform, x0, y0, x1, y1);
            if (!IntersectRect(&box, &box, &m_page) || IsRectEmpty(&box))
            {
                return;
            }

            const int width = box.right - box.left;
            const int height = box.bottom - box.top;

            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(info.bmiHeader);
            info.bmiHeader.biWidth = width;
            info.bmiHeader.biHeight = -height;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;

            void* bits = nullptr;
            HBITMAP scratch_bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (!scratch_bitmap || !bits)
            {
                if (scratch_bitmap)
                {
                    DeleteObject(scratch_bitmap);
                }
                return;
            }

            HDC scratch = CreateCompatibleDC(m_dc);
            if (!scratch)
            {
                DeleteObject(scratch_bitmap);
                return;
            }

            const HGDIOBJ previous = SelectObject(scratch, scratch_bitmap);
            const RECT area{ 0, 0, width, height };
            const HBRUSH sentinel = CreateSolidBrush(kSentinel);
            FillRect(scratch, &area, sentinel);
            DeleteObject(sentinel);

            SetGraphicsMode(scratch, GM_ADVANCED);
            const Transform shifted = Compose(Translate(-static_cast<double>(box.left), -static_cast<double>(box.top)), transform);
            DrawGeometry(scratch, shifted, x0, y0, x1, y1, rounded, radius, true, fill, has_line, line, line_width);

            GdiFlush();

            const int blend = static_cast<int>(std::lround(std::clamp(alpha, 0.0, 1.0) * 255.0));
            const auto* source = static_cast<const uint8_t*>(bits);

            // The page itself may still have drawing queued, and its pixels are about to
            // be read and written directly.
            GdiFlush();

            for (int row = 0; row < height; ++row)
            {
                const auto* from = source + static_cast<size_t>(row) * static_cast<size_t>(width) * 4;
                auto* to = m_pixels + (static_cast<size_t>(box.top) + static_cast<size_t>(row)) * static_cast<size_t>(m_stride) +
                           static_cast<size_t>(box.left) * 4;

                for (int column = 0; column < width; ++column)
                {
                    const uint8_t* pixel = from + static_cast<size_t>(column) * 4;
                    if (pixel[0] == kSentinelBlue && pixel[1] == kSentinelGreen && pixel[2] == kSentinelRed)
                    {
                        continue;
                    }

                    uint8_t* target = to + static_cast<size_t>(column) * 4;
                    for (int channel = 0; channel < 3; ++channel)
                    {
                        target[channel] = static_cast<uint8_t>((target[channel] * (255 - blend) + pixel[channel] * blend) / 255);
                    }
                }
            }

            SelectObject(scratch, previous);
            DeleteDC(scratch);
            DeleteObject(scratch_bitmap);
        }

        void PaintRect(const Transform& transform,
                       long long x0,
                       long long y0,
                       long long x1,
                       long long y1,
                       bool rounded,
                       long long radius,
                       bool has_fill,
                       COLORREF fill,
                       double alpha,
                       bool has_line,
                       COLORREF line,
                       long long line_width)
        {
            if (has_fill && alpha < 0.999)
            {
                PaintTranslucent(transform, x0, y0, x1, y1, rounded, radius, fill, alpha, has_line, line, line_width);
                ResetTransform();
                return;
            }

            DrawGeometry(m_dc, transform, x0, y0, x1, y1, rounded, radius, has_fill, fill, has_line, line, line_width);
            ResetTransform();
        }

        // -----------------------------------------------------------------
        // Text
        // -----------------------------------------------------------------

        void BuildLines(const pptx::TextBody& body, int available, std::vector<Line>& lines)
        {
            int number = 0;

            for (const auto& paragraph : body.paragraphs)
            {
                std::vector<Piece> pieces;
                int largest = 0;

                for (const auto& run : paragraph.runs)
                {
                    const int pixels = FontPixels(run.size);
                    largest = std::max(largest, pixels);

                    std::wstring token;
                    const auto flush = [&]() {
                        if (token.empty())
                        {
                            return;
                        }

                        Piece piece;
                        piece.text = token;
                        piece.run = &run;
                        piece.font_pixels = pixels;
                        piece.width = Measure(token, pixels, run);
                        pieces.push_back(std::move(piece));
                        token.clear();
                    };

                    for (const wchar_t c : run.text)
                    {
                        if (c == L'\n')
                        {
                            flush();

                            Piece piece;
                            piece.run = &run;
                            piece.font_pixels = pixels;
                            piece.line_break = true;
                            pieces.push_back(std::move(piece));
                        }
                        else if (c == L' ' || c == L'\t' || c == L'\r')
                        {
                            flush();

                            Piece piece;
                            piece.text = L" ";
                            piece.run = &run;
                            piece.font_pixels = pixels;
                            piece.space = true;
                            piece.width = Measure(L" ", pixels, run);
                            pieces.push_back(std::move(piece));
                        }
                        else if (IsWideCharacter(c))
                        {
                            flush();

                            Piece piece;
                            piece.text.assign(1, c);
                            piece.run = &run;
                            piece.font_pixels = pixels;
                            piece.width = Measure(piece.text, pixels, run);
                            pieces.push_back(std::move(piece));
                        }
                        else
                        {
                            token += c;
                        }
                    }

                    flush();
                }

                if (paragraph.bullet)
                {
                    ++number;
                }

                const int indent = ToX(paragraph.margin_left);
                const int room = available - indent;
                if (room <= 2)
                {
                    continue;
                }

                const int height = paragraph.line_spacing_points > 0.0
                                       ? static_cast<int>(std::lround(paragraph.line_spacing_points * m_pixels_per_point))
                                       : static_cast<int>(std::lround(largest * 1.2 * paragraph.line_spacing_percent / 100.0));

                std::vector<Line> paragraph_lines;
                Line current;

                const auto close = [&]() {
                    while (!current.pieces.empty() && current.pieces.back().space)
                    {
                        current.width -= current.pieces.back().width;
                        current.pieces.pop_back();
                    }

                    paragraph_lines.push_back(current);
                    current = Line{};
                };

                for (auto& piece : pieces)
                {
                    if (piece.line_break)
                    {
                        close();
                        continue;
                    }

                    if (body.wrap && !current.pieces.empty() && current.width + piece.width > room)
                    {
                        if (piece.space)
                        {
                            continue;
                        }

                        close();
                    }

                    if (current.pieces.empty() && piece.space)
                    {
                        continue;
                    }

                    current.width += piece.width;
                    current.pieces.push_back(std::move(piece));
                }

                if (!current.pieces.empty() || paragraph_lines.empty())
                {
                    close();
                }

                for (size_t index = 0; index < paragraph_lines.size(); ++index)
                {
                    Line& line = paragraph_lines[index];
                    line.height = std::max(1, height);
                    line.indent = indent;
                    line.align = paragraph.align;
                    line.first_of_paragraph = index == 0;
                    line.last_of_paragraph = index + 1 == paragraph_lines.size();
                    line.space_before = index == 0 ? static_cast<int>(std::lround(paragraph.space_before * m_pixels_per_point)) : 0;

                    if (paragraph.bullet && line.first_of_paragraph)
                    {
                        line.bullet = true;
                        line.numbered = paragraph.numbered;
                        line.number = number;
                        line.bullet_char = paragraph.bullet_char;
                        line.bullet_run = paragraph.runs.empty() ? nullptr : &paragraph.runs.front();
                        line.bullet_font_pixels = line.bullet_run ? FontPixels(line.bullet_run->size) : std::max(1, largest);
                    }

                    if (index + 1 == paragraph_lines.size())
                    {
                        // The space below the paragraph belongs to its last line.
                        line.height += static_cast<int>(std::lround(paragraph.space_after * m_pixels_per_point));
                    }

                    lines.push_back(std::move(line));
                }
            }
        }

        void DrawTextBody(const pptx::TextBody& body, const RECT& box)
        {
            RECT inner = box;
            inner.left += ToX(body.inset_left);
            inner.top += ToY(body.inset_top);
            inner.right -= ToX(body.inset_right);
            inner.bottom -= ToY(body.inset_bottom);

            const int available = inner.right - inner.left;
            const int height = inner.bottom - inner.top;
            if (available <= 2 || height <= 0)
            {
                return;
            }

            std::vector<Line> lines;
            BuildLines(body, available, lines);
            if (lines.empty())
            {
                return;
            }

            int total = 0;
            for (const auto& line : lines)
            {
                total += line.space_before + line.height;
            }

            int y = inner.top;
            if (body.anchor == 1)
            {
                y += (height - total) / 2;
            }
            else if (body.anchor == 2)
            {
                y += height - total;
            }

            ResetTransform();
            SetBkMode(m_dc, TRANSPARENT);

            for (const auto& line : lines)
            {
                y += line.space_before;

                const int room = available - line.indent;
                int x = inner.left + line.indent;

                if (line.align == pptx::Align::Center)
                {
                    x += (room - line.width) / 2;
                }
                else if (line.align == pptx::Align::Right)
                {
                    x += room - line.width;
                }

                if (line.bullet && line.bullet_run)
                {
                    const std::wstring marker = line.numbered ? std::to_wstring(line.number) + L"." : line.bullet_char;
                    const int marker_width = Measure(marker, line.bullet_font_pixels, *line.bullet_run);
                    const int gap = std::max(2, line.bullet_font_pixels / 3);

                    const HGDIOBJ previous = SelectObject(m_dc, Font(line.bullet_font_pixels, false, false, line.bullet_run->font));
                    SetTextColor(m_dc, line.bullet_run->color.valid ? line.bullet_run->color.rgb : kTextColor);
                    TextOutW(m_dc,
                             x - marker_width - gap,
                             y + (line.height - static_cast<int>(line.bullet_font_pixels * 1.2)) / 2,
                             marker.c_str(),
                             static_cast<int>(marker.size()));
                    SelectObject(m_dc, previous);
                }

                // Justified text spreads the spaces of a line that is not the last one.
                int extra = 0;
                int gaps = 0;
                if (line.align == pptx::Align::Justify && !line.last_of_paragraph && line.width < room)
                {
                    for (const auto& piece : line.pieces)
                    {
                        if (piece.space)
                        {
                            ++gaps;
                        }
                    }

                    if (gaps > 0)
                    {
                        extra = (room - line.width) / gaps;
                    }
                }

                int cursor = x;
                for (const auto& piece : line.pieces)
                {
                    if (piece.space)
                    {
                        cursor += piece.width + extra;
                        continue;
                    }

                    if (piece.text.empty() || !piece.run)
                    {
                        continue;
                    }

                    const HGDIOBJ previous = SelectObject(m_dc, Font(piece.font_pixels, piece.run->bold, piece.run->italic, piece.run->font));
                    SetTextColor(m_dc, piece.run->color.valid ? piece.run->color.rgb : kTextColor);

                    const int top = y + (line.height - static_cast<int>(piece.font_pixels * 1.2)) / 2;
                    TextOutW(m_dc, cursor, top, piece.text.c_str(), static_cast<int>(piece.text.size()));

                    if (piece.run->underline)
                    {
                        RECT underline{ cursor, top + piece.font_pixels, cursor + piece.width, top + piece.font_pixels + 1 };
                        const HBRUSH brush = CreateSolidBrush(piece.run->color.valid ? piece.run->color.rgb : kTextColor);
                        FillRect(m_dc, &underline, brush);
                        DeleteObject(brush);
                    }

                    SelectObject(m_dc, previous);
                    cursor += piece.width;
                }

                y += line.height;
            }
        }

        // -----------------------------------------------------------------
        // Shapes
        // -----------------------------------------------------------------

        void DrawPicture(const pptx::Shape& shape, const Transform& transform)
        {
            if (shape.image_part.empty() || !m_decode)
            {
                return;
            }

            const HBITMAP bitmap = m_decode(shape.image_part);
            if (!bitmap)
            {
                return;
            }

            const RECT box = DeviceBox(transform, 0, 0, shape.cx, shape.cy);
            const int width = box.right - box.left;
            const int height = box.bottom - box.top;
            if (width <= 0 || height <= 0)
            {
                return;
            }

            BITMAP info{};
            if (!GetObjectW(bitmap, sizeof(info), &info) || info.bmWidth <= 0 || info.bmHeight <= 0)
            {
                return;
            }

            RECT source{ 0, 0, info.bmWidth, info.bmHeight };
            if (shape.has_crop)
            {
                source.left = static_cast<LONG>(std::lround(info.bmWidth * shape.crop_left));
                source.top = static_cast<LONG>(std::lround(info.bmHeight * shape.crop_top));
                source.right = info.bmWidth - static_cast<LONG>(std::lround(info.bmWidth * shape.crop_right));
                source.bottom = info.bmHeight - static_cast<LONG>(std::lround(info.bmHeight * shape.crop_bottom));
            }

            if (source.right <= source.left || source.bottom <= source.top)
            {
                return;
            }

            ResetTransform();

            HDC scratch = CreateCompatibleDC(m_dc);
            if (!scratch)
            {
                return;
            }

            const HGDIOBJ previous = SelectObject(scratch, bitmap);

            BLENDFUNCTION blend{};
            blend.BlendOp = AC_SRC_OVER;
            blend.SourceConstantAlpha = 255;
            blend.AlphaFormat = AC_SRC_ALPHA;

            AlphaBlend(m_dc,
                       box.left,
                       box.top,
                       width,
                       height,
                       scratch,
                       source.left,
                       source.top,
                       source.right - source.left,
                       source.bottom - source.top,
                       blend);

            SelectObject(scratch, previous);
            DeleteDC(scratch);
        }

        void DrawTable(const pptx::Shape& shape, const Transform& transform)
        {
            if (shape.columns.empty() || shape.cells.empty())
            {
                return;
            }

            const size_t rows = shape.cells.size();
            const size_t columns = shape.columns.size();

            std::vector<long long> column_edges;
            column_edges.push_back(0);
            for (const long long width : shape.columns)
            {
                column_edges.push_back(column_edges.back() + width);
            }

            std::vector<long long> row_edges;
            row_edges.push_back(0);
            for (const long long height : shape.row_heights)
            {
                row_edges.push_back(row_edges.back() + height);
            }
            while (row_edges.size() <= rows)
            {
                row_edges.push_back(row_edges.back() + 200000);
            }

            std::vector<std::vector<bool>> used(rows, std::vector<bool>(columns, false));

            for (size_t row = 0; row < rows; ++row)
            {
                for (size_t column = 0; column < columns; ++column)
                {
                    if (used[row][column] || column >= shape.cells[row].size())
                    {
                        continue;
                    }

                    const pptx::TableCell& cell = shape.cells[row][column];
                    if (cell.covered)
                    {
                        used[row][column] = true;
                        continue;
                    }

                    const size_t row_span = std::min<size_t>(static_cast<size_t>(std::max(1, cell.row_span)), rows - row);
                    const size_t column_span = std::min<size_t>(static_cast<size_t>(std::max(1, cell.col_span)), columns - column);

                    for (size_t r = row; r < row + row_span; ++r)
                    {
                        for (size_t c = column; c < column + column_span; ++c)
                        {
                            used[r][c] = true;
                        }
                    }

                    const long long x0 = column_edges[column];
                    const long long x1 = column_edges[column + column_span];
                    const long long y0 = row_edges[row];
                    const long long y1 = row_edges[row + row_span];

                    PaintRect(transform, x0, y0, x1, y1, false, 0, true, RGB(255, 255, 255), 1.0, true, kTableBorderColor, 9525);

                    const RECT box = DeviceBox(transform, x0, y0, x1, y1);
                    DrawTextBody(cell.text, box);
                }
            }
        }

        void DrawShape(const pptx::Shape& shape, const Transform& parent)
        {
            if (shape.kind == pptx::ShapeKind::Group)
            {
                const Transform group = Compose(parent, GroupTransform(shape));
                for (const auto& child : shape.children)
                {
                    DrawShape(child, group);
                }
                return;
            }

            const Transform transform = Compose(m_scale, Compose(parent, LocalTransform(shape)));

            switch (shape.kind)
            {
            case pptx::ShapeKind::Picture:
                DrawPicture(shape, transform);
                return;

            case pptx::ShapeKind::Table:
                DrawTable(shape, transform);
                return;

            case pptx::ShapeKind::Placeholder:
                PaintRect(transform, 0, 0, shape.cx, shape.cy, false, 0, true, kPlaceholderFill, 1.0, true, kTableBorderColor, 9525);
                return;

            case pptx::ShapeKind::Shape:
            default:
                break;
            }

            const bool rounded = shape.geometry == L"roundRect" || shape.geometry == L"round2SameRect";
            const long long radius = rounded
                                         ? static_cast<long long>(std::min(shape.cx, shape.cy) * static_cast<double>(shape.adjust) / 100000.0)
                                         : 0;

            const bool has_fill = shape.has_fill && shape.fill.valid;
            const bool has_line = shape.has_line && shape.line.valid && shape.line_width > 0;

            if (has_fill || has_line)
            {
                PaintRect(transform,
                          0,
                          0,
                          shape.cx,
                          shape.cy,
                          rounded,
                          radius,
                          has_fill,
                          shape.fill.rgb,
                          shape.fill.alpha,
                          has_line,
                          shape.line.rgb,
                          shape.line_width);
            }

            if (!shape.text.paragraphs.empty())
            {
                DrawTextBody(shape.text, DeviceBox(transform, 0, 0, shape.cx, shape.cy));
            }
        }

        HDC m_dc = nullptr;
        uint8_t* m_pixels = nullptr;
        int m_width = 0;
        int m_height = 0;
        int m_stride = 0;
        double m_scale_x = 1.0;
        double m_scale_y = 1.0;
        double m_pixels_per_point = 1.0;
        Transform m_scale;
        std::wstring m_theme_font;
        DecodeImage m_decode;
        RECT m_page{};
        std::map<std::wstring, HFONT> m_fonts;
    };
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
    // No render from the old document may outlive the archive it reads from.
    StopWorker();
    CloseDocument();
    return PagedPreviewer::Load(item);
}

void PptxPreviewer::CloseDocument()
{
    StopWorker();

    {
        std::lock_guard lock(m_image_mutex);
        for (const auto& entry : m_images)
        {
            if (entry.second)
            {
                DeleteObject(entry.second);
            }
        }
        m_images.clear();
    }

    m_document.Close();
    m_slide_cx = 0;
    m_slide_cy = 0;
}

size_t PptxPreviewer::OpenDocument(const FileItem& item)
{
    CloseDocument();

    if (!m_document.Open(item.path.wstring()))
    {
        CloseDocument();
        return 0;
    }

    m_slide_cx = m_document.SlideWidth();
    m_slide_cy = m_document.SlideHeight();

    const size_t count = m_document.SlideCount();
    if (count == 0 || m_slide_cx <= 0 || m_slide_cy <= 0)
    {
        CloseDocument();
        return 0;
    }

    return count;
}

SIZE PptxPreviewer::DocumentPageNaturalSize(size_t index) const
{
    (void)index;

    if (m_slide_cx <= 0 || m_slide_cy <= 0)
    {
        return { 1, 1 };
    }

    // The page is measured in EMU, so it is turned into pixels at 96 dpi and then scaled
    // to the resolution of the screen the preview is shown on.
    const double scale = static_cast<double>(m_dpi) / 96.0;
    return { static_cast<LONG>(std::lround(static_cast<double>(m_slide_cx) / kEmuPerInch * 96.0 * scale)),
             static_cast<LONG>(std::lround(static_cast<double>(m_slide_cy) / kEmuPerInch * 96.0 * scale)) };
}

HBITMAP PptxPreviewer::DecodeImage(const std::wstring& part)
{
    std::lock_guard lock(m_image_mutex);

    const auto cached = m_images.find(part);
    if (cached != m_images.end())
    {
        return cached->second;
    }

    HBITMAP bitmap = nullptr;
    std::vector<uint8_t> bytes;

    if (m_document.ReadImageBytes(part, bytes) && !bytes.empty())
    {
        if (!m_factory)
        {
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_factory));
        }

        if (m_factory)
        {
            CComPtr<IWICStream> stream;
            if (SUCCEEDED(m_factory->CreateStream(&stream)) && stream &&
                SUCCEEDED(stream->InitializeFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))))
            {
                CComPtr<IWICBitmapDecoder> decoder;
                if (SUCCEEDED(m_factory->CreateDecoderFromStream(stream.p, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) && decoder)
                {
                    CComPtr<IWICBitmapFrameDecode> frame;
                    if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame)
                    {
                        UINT image_width = 0;
                        UINT image_height = 0;
                        if (SUCCEEDED(frame->GetSize(&image_width, &image_height)) && image_width > 0 && image_height > 0)
                        {
                            CComPtr<IWICFormatConverter> converter;
                            if (SUCCEEDED(m_factory->CreateFormatConverter(&converter)) && converter &&
                                SUCCEEDED(converter->Initialize(frame,
                                                                GUID_WICPixelFormat32bppPBGRA,
                                                                WICBitmapDitherTypeNone,
                                                                nullptr,
                                                                0.0,
                                                                WICBitmapPaletteTypeCustom)))
                            {
                                BITMAPINFO info{};
                                info.bmiHeader.biSize = sizeof(info.bmiHeader);
                                info.bmiHeader.biWidth = static_cast<LONG>(image_width);
                                info.bmiHeader.biHeight = -static_cast<LONG>(image_height);
                                info.bmiHeader.biPlanes = 1;
                                info.bmiHeader.biBitCount = 32;
                                info.bmiHeader.biCompression = BI_RGB;

                                void* pixels = nullptr;
                                HBITMAP created = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
                                if (created && pixels)
                                {
                                    const UINT stride = image_width * 4;
                                    if (SUCCEEDED(converter->CopyPixels(nullptr, stride, stride * image_height, static_cast<BYTE*>(pixels))))
                                    {
                                        bitmap = created;
                                    }
                                    else
                                    {
                                        DeleteObject(created);
                                    }
                                }
                                else if (created)
                                {
                                    DeleteObject(created);
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    m_images.emplace(part, bitmap);
    return bitmap;
}

HBITMAP PptxPreviewer::RenderPage(size_t index, int width, int height)
{
    if (width <= 0 || height <= 0 || m_slide_cx <= 0 || m_slide_cy <= 0)
    {
        return nullptr;
    }

    EnsureComApartment();

    pptx::Slide slide;
    if (!m_document.ReadSlide(index, slide))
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

    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc)
    {
        DeleteObject(bitmap);
        return nullptr;
    }

    const HGDIOBJ previous = SelectObject(dc, bitmap);

    COLORREF background = slide.has_background && slide.background.valid ? slide.background.rgb : RGB(255, 255, 255);
    if (slide.has_background && slide.background.alpha < 0.999)
    {
        // A translucent background sits on the white of the page.
        const double alpha = std::clamp(slide.background.alpha, 0.0, 1.0);
        const auto blend = [alpha](BYTE channel) {
            return static_cast<BYTE>(std::lround(channel * alpha + 255.0 * (1.0 - alpha)));
        };
        background = RGB(blend(GetRValue(background)), blend(GetGValue(background)), blend(GetBValue(background)));
    }

    const RECT area{ 0, 0, width, height };
    const HBRUSH brush = CreateSolidBrush(background);
    FillRect(dc, &area, brush);
    DeleteObject(brush);

    Renderer renderer(dc,
                      pixels,
                      width,
                      height,
                      m_slide_cx,
                      m_slide_cy,
                      m_document.ThemeFont(),
                      [this](const std::wstring& part) { return DecodeImage(part); });
    renderer.Draw(slide.shapes);

    SelectObject(dc, previous);
    DeleteDC(dc);
    return bitmap;
}

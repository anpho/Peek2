#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Reads the parts of a PowerPoint presentation (a .pptx file is a zip archive of xml
// parts) and turns them into a model that can be drawn.
//
// The reader is deliberately approximate: it keeps the parts of a slide that carry the
// visible content - the background, the shapes with their fill and outline, the text
// with its size, colour and alignment, the pictures and the tables. Anything that only
// PowerPoint itself can lay out (charts, SmartArt, animations, themes that are more
// than a colour scheme) is reduced to a placeholder or left out.
//
// Nothing here reaches outside the file: pictures are read from the archive, so a
// preview never loads anything from the network.
namespace pptx
{
    // A colour with the transparency it was given. An unset colour is not drawn.
    struct Color
    {
        bool valid = false;
        COLORREF rgb = 0;
        double alpha = 1.0;
    };

    // A piece of text with a single set of attributes.
    struct Run
    {
        std::wstring text;
        int size = 1800; // in hundredths of a point
        bool bold = false;
        bool italic = false;
        bool underline = false;
        Color color;
        std::wstring font; // empty means the theme font
    };

    enum class Align
    {
        Left,
        Center,
        Right,
        Justify,
    };

    struct Paragraph
    {
        std::vector<Run> runs;
        Align align = Align::Left;
        bool bullet = false;
        bool numbered = false;
        std::wstring bullet_char = L"\u2022";
        long long margin_left = 0; // in EMU, the indent of the text

        // The line spacing is either a percentage of a single line or an exact height.
        double line_spacing_percent = 100.0;
        double line_spacing_points = 0.0;

        // The space above and below the paragraph, in points.
        double space_before = 0.0;
        double space_after = 0.0;
    };

    struct TextBody
    {
        std::vector<Paragraph> paragraphs;

        int anchor = 0; // 0 top, 1 centre, 2 bottom
        bool wrap = true;

        // The distance between the text and the border of the shape, in EMU.
        long long inset_left = 91440;
        long long inset_top = 45720;
        long long inset_right = 91440;
        long long inset_bottom = 45720;
    };

    enum class ShapeKind
    {
        Shape,
        Picture,
        Table,
        Group,
        Placeholder, // something that is not drawn, such as a chart
    };

    struct TableCell
    {
        TextBody text;
        int row_span = 1;
        int col_span = 1;
        bool covered = false; // hidden by a cell that spans over it
    };

    struct Shape
    {
        ShapeKind kind = ShapeKind::Shape;

        // The position and the size in EMU (914400 per inch), in the space of the parent.
        long long x = 0;
        long long y = 0;
        long long cx = 0;
        long long cy = 0;

        int rotation = 0; // in 1/60000 of a degree
        bool flip_h = false;
        bool flip_v = false;

        // A group maps the coordinate space of its children onto its own rectangle.
        bool has_child_space = false;
        long long child_x = 0;
        long long child_y = 0;
        long long child_cx = 0;
        long long child_cy = 0;

        std::wstring geometry = L"rect";
        long long adjust = 16667; // the corner radius of a rounded rectangle, in 1/100000

        bool has_fill = false;
        Color fill;
        bool has_line = false;
        Color line;
        long long line_width = 0; // in EMU

        TextBody text;

        // The part of the archive that holds the picture.
        std::wstring image_part;
        bool has_crop = false;
        double crop_left = 0.0;
        double crop_top = 0.0;
        double crop_right = 0.0;
        double crop_bottom = 0.0;

        // A table: the width of every column, the height of every row and the cells.
        std::vector<long long> columns;
        std::vector<long long> row_heights;
        std::vector<std::vector<TableCell>> cells;

        std::vector<Shape> children;
    };

    struct Slide
    {
        bool has_background = false;
        Color background;
        std::vector<Shape> shapes;
    };

    class Document
    {
    public:
        Document();
        ~Document();

        Document(const Document&) = delete;
        Document& operator=(const Document&) = delete;

        // Opens the file and reads the parts that every slide needs. Returns false when
        // the file is not a presentation this reader understands.
        bool Open(const std::wstring& path);
        void Close();

        size_t SlideCount() const;
        long long SlideWidth() const;
        long long SlideHeight() const;

        // The latin face of the theme, used for the text that names no font.
        const std::wstring& ThemeFont() const;

        // Reads a slide, together with the shapes and the background it inherits from
        // its layout. The result is cached, so a second call is free.
        bool ReadSlide(size_t index, Slide& slide);

        // Reads the bytes of a picture out of the archive.
        bool ReadImageBytes(const std::wstring& part, std::vector<uint8_t>& bytes);

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };
}

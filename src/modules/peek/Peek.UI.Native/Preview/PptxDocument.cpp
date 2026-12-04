#include "pch.h"
#include "PptxDocument.h"

// miniz is a single file C library. The vcpkg port installs the headers under
// include/miniz and builds a static library, so the import decoration has to be
// switched off by hand - the MSBuild integration does not carry the definition over.
#define MINIZ_STATIC_DEFINE
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include <miniz/miniz.h>

#include <xmllite.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <map>
#include <mutex>

namespace
{
    // ---------------------------------------------------------------------
    // The archive
    // ---------------------------------------------------------------------

    std::string Narrow(const std::wstring& text)
    {
        if (text.empty())
        {
            return {};
        }

        const int needed = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (needed <= 1)
        {
            return {};
        }

        std::string result(static_cast<size_t>(needed) - 1, '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, result.data(), needed, nullptr, nullptr);
        return result;
    }

    bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>& bytes)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            return false;
        }

        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > 512ll * 1024 * 1024)
        {
            CloseHandle(file);
            return false;
        }

        bytes.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        const BOOL ok = ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
        CloseHandle(file);

        if (!ok || read != bytes.size())
        {
            bytes.clear();
            return false;
        }

        return true;
    }

    // A zip archive held in memory. The whole file is read up front, which keeps the
    // entry names free of the code page problems a stdio based reader would have on a
    // path that is not ASCII.
    class Zip
    {
    public:
        Zip() { mz_zip_zero_struct(&m_archive); }
        ~Zip() { Close(); }

        Zip(const Zip&) = delete;
        Zip& operator=(const Zip&) = delete;

        bool Open(const std::wstring& path)
        {
            Close();

            if (!ReadWholeFile(path, m_bytes))
            {
                return false;
            }

            mz_zip_zero_struct(&m_archive);
            if (!mz_zip_reader_init_mem(&m_archive, m_bytes.data(), m_bytes.size(), 0))
            {
                m_bytes.clear();
                return false;
            }

            m_open = true;
            return true;
        }

        void Close()
        {
            if (m_open)
            {
                mz_zip_reader_end(&m_archive);
                m_open = false;
            }

            m_bytes.clear();
        }

        bool Extract(const std::wstring& name, std::vector<uint8_t>& bytes)
        {
            if (!m_open)
            {
                return false;
            }

            const std::string entry = Narrow(name);
            if (entry.empty())
            {
                return false;
            }

            size_t size = 0;
            void* data = mz_zip_reader_extract_file_to_heap(&m_archive, entry.c_str(), &size, 0);
            if (!data)
            {
                return false;
            }

            const auto* first = static_cast<const uint8_t*>(data);
            bytes.assign(first, first + size);
            mz_free(data);
            return true;
        }

    private:
        std::vector<uint8_t> m_bytes;
        mz_zip_archive m_archive{};
        bool m_open = false;
    };

    // ---------------------------------------------------------------------
    // A very small xml document
    // ---------------------------------------------------------------------

    // An attribute of an element. Both names are kept: the qualified one tells the two
    // ids of <p:sldId id="733" r:id="rId2"/> apart, which the local name alone cannot.
    struct XmlAttribute
    {
        std::wstring qualified; // with the namespace prefix, for example r:id
        std::wstring name;      // without the prefix, for example id
        std::wstring value;
    };

    struct XmlNode
    {
        std::wstring name; // without the namespace prefix
        std::vector<XmlAttribute> attributes;
        std::vector<XmlNode> children;
        std::wstring text;

        // Looks an attribute up by its name without the namespace prefix.
        const std::wstring* Attribute(std::wstring_view wanted) const
        {
            for (const auto& attribute : attributes)
            {
                if (attribute.name == wanted)
                {
                    return &attribute.value;
                }
            }

            return nullptr;
        }

        // Looks an attribute up by its full name, prefix included.
        const std::wstring* AttributeQualified(std::wstring_view wanted) const
        {
            for (const auto& attribute : attributes)
            {
                if (attribute.qualified == wanted)
                {
                    return &attribute.value;
                }
            }

            return nullptr;
        }

        const XmlNode* Child(std::wstring_view wanted) const
        {
            for (const auto& child : children)
            {
                if (child.name == wanted)
                {
                    return &child;
                }
            }

            return nullptr;
        }
    };

    bool ParseXml(const std::vector<uint8_t>& bytes, XmlNode& root)
    {
        if (bytes.empty())
        {
            return false;
        }

        CComPtr<IStream> stream;
        stream.Attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
        if (!stream)
        {
            return false;
        }

        CComPtr<IXmlReader> reader;
        if (FAILED(CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(&reader.p), nullptr)) || !reader)
        {
            return false;
        }

        if (FAILED(reader->SetInput(stream)))
        {
            return false;
        }

        // Only the open elements are kept, and each of them lives in the child list of a
        // different node, so growing a list never moves a node that is still open.
        std::vector<XmlNode*> open;
        open.push_back(&root);

        XmlNodeType type = XmlNodeType_None;
        while (reader->Read(&type) == S_OK)
        {
            switch (type)
            {
            case XmlNodeType_Element:
            {
                XmlNode node;

                const wchar_t* name = nullptr;
                UINT name_length = 0;
                if (SUCCEEDED(reader->GetLocalName(&name, &name_length)) && name)
                {
                    node.name.assign(name, name_length);
                }

                if (reader->MoveToFirstAttribute() == S_OK)
                {
                    do
                    {
                        const wchar_t* key = nullptr;
                        UINT key_length = 0;
                        const wchar_t* qualified = nullptr;
                        UINT qualified_length = 0;
                        const wchar_t* value = nullptr;
                        UINT value_length = 0;
                        reader->GetLocalName(&key, &key_length);
                        reader->GetQualifiedName(&qualified, &qualified_length);
                        reader->GetValue(&value, &value_length);
                        if (key && value)
                        {
                            XmlAttribute attribute;
                            attribute.name.assign(key, key_length);
                            attribute.qualified.assign(qualified ? qualified : key,
                                                       qualified ? qualified_length : key_length);
                            attribute.value.assign(value, value_length);
                            node.attributes.push_back(std::move(attribute));
                        }
                    } while (reader->MoveToNextAttribute() == S_OK);

                    reader->MoveToElement();
                }

                XmlNode* parent = open.back();
                parent->children.push_back(std::move(node));
                if (reader->IsEmptyElement() != S_OK)
                {
                    open.push_back(&parent->children.back());
                }
                break;
            }

            case XmlNodeType_EndElement:
                if (open.size() > 1)
                {
                    open.pop_back();
                }
                break;

            case XmlNodeType_Text:
            case XmlNodeType_CDATA:
            case XmlNodeType_Whitespace:
            {
                const wchar_t* value = nullptr;
                UINT value_length = 0;
                if (SUCCEEDED(reader->GetValue(&value, &value_length)) && value)
                {
                    open.back()->text.append(value, value_length);
                }
                break;
            }

            default:
                break;
            }
        }

        return !root.children.empty();
    }

    // ---------------------------------------------------------------------
    // Values
    // ---------------------------------------------------------------------

    long long AttributeInt(const XmlNode& node, std::wstring_view name, long long fallback)
    {
        const std::wstring* value = node.Attribute(name);
        if (!value || value->empty())
        {
            return fallback;
        }

        return std::wcstoll(value->c_str(), nullptr, 10);
    }

    bool AttributeBool(const XmlNode& node, std::wstring_view name, bool fallback)
    {
        const std::wstring* value = node.Attribute(name);
        if (!value || value->empty())
        {
            return fallback;
        }

        return *value == L"1" || *value == L"true";
    }

    std::wstring AttributeText(const XmlNode& node, std::wstring_view name)
    {
        const std::wstring* value = node.Attribute(name);
        return value ? *value : std::wstring{};
    }

    // The id of a relationship is namespaced: <p:sldId id="733" r:id="rId2"/>. The
    // unprefixed id next to it is a number PowerPoint keeps for the slide itself, so the
    // prefixed one has to be asked for by its full name. A file that uses another prefix
    // is still understood, as long as the attribute is called id.
    std::wstring RelationshipId(const XmlNode& node)
    {
        if (const std::wstring* value = node.AttributeQualified(L"r:id"))
        {
            return *value;
        }

        for (const auto& attribute : node.attributes)
        {
            const size_t colon = attribute.qualified.find(L':');
            if (colon != std::wstring::npos && attribute.qualified.compare(colon + 1, std::wstring::npos, L"id") == 0)
            {
                return attribute.value;
            }
        }

        return {};
    }

    bool ParseHexColor(const std::wstring& text, COLORREF& color)
    {
        if (text.size() != 6)
        {
            return false;
        }

        unsigned int value = 0;
        for (const wchar_t c : text)
        {
            unsigned int digit = 0;
            if (c >= L'0' && c <= L'9')
            {
                digit = static_cast<unsigned int>(c - L'0');
            }
            else if (c >= L'a' && c <= L'f')
            {
                digit = static_cast<unsigned int>(c - L'a') + 10;
            }
            else if (c >= L'A' && c <= L'F')
            {
                digit = static_cast<unsigned int>(c - L'A') + 10;
            }
            else
            {
                return false;
            }

            value = value * 16 + digit;
        }

        color = RGB(static_cast<BYTE>((value >> 16) & 0xFF), static_cast<BYTE>((value >> 8) & 0xFF), static_cast<BYTE>(value & 0xFF));
        return true;
    }

    void RgbToHsl(COLORREF color, double& hue, double& saturation, double& lightness)
    {
        const double r = GetRValue(color) / 255.0;
        const double g = GetGValue(color) / 255.0;
        const double b = GetBValue(color) / 255.0;

        const double highest = std::max({ r, g, b });
        const double lowest = std::min({ r, g, b });
        lightness = (highest + lowest) / 2.0;

        if (highest == lowest)
        {
            hue = 0.0;
            saturation = 0.0;
            return;
        }

        const double span = highest - lowest;
        saturation = lightness > 0.5 ? span / (2.0 - highest - lowest) : span / (highest + lowest);

        if (highest == r)
        {
            hue = (g - b) / span + (g < b ? 6.0 : 0.0);
        }
        else if (highest == g)
        {
            hue = (b - r) / span + 2.0;
        }
        else
        {
            hue = (r - g) / span + 4.0;
        }

        hue /= 6.0;
    }

    double HueChannel(double p, double q, double t)
    {
        if (t < 0.0)
        {
            t += 1.0;
        }
        if (t > 1.0)
        {
            t -= 1.0;
        }
        if (t < 1.0 / 6.0)
        {
            return p + (q - p) * 6.0 * t;
        }
        if (t < 1.0 / 2.0)
        {
            return q;
        }
        if (t < 2.0 / 3.0)
        {
            return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
        }
        return p;
    }

    COLORREF HslToRgb(double hue, double saturation, double lightness)
    {
        lightness = std::clamp(lightness, 0.0, 1.0);
        saturation = std::clamp(saturation, 0.0, 1.0);

        if (saturation == 0.0)
        {
            const auto value = static_cast<BYTE>(std::lround(lightness * 255.0));
            return RGB(value, value, value);
        }

        const double q = lightness < 0.5 ? lightness * (1.0 + saturation) : lightness + saturation - lightness * saturation;
        const double p = 2.0 * lightness - q;

        const auto red = static_cast<BYTE>(std::lround(HueChannel(p, q, hue + 1.0 / 3.0) * 255.0));
        const auto green = static_cast<BYTE>(std::lround(HueChannel(p, q, hue) * 255.0));
        const auto blue = static_cast<BYTE>(std::lround(HueChannel(p, q, hue - 1.0 / 3.0) * 255.0));
        return RGB(red, green, blue);
    }

    // ---------------------------------------------------------------------
    // Part names
    // ---------------------------------------------------------------------

    std::wstring PartDirectory(const std::wstring& part)
    {
        const size_t slash = part.find_last_of(L'/');
        return slash == std::wstring::npos ? std::wstring{} : part.substr(0, slash);
    }

    std::wstring FileName(const std::wstring& part)
    {
        const size_t slash = part.find_last_of(L'/');
        return slash == std::wstring::npos ? part : part.substr(slash + 1);
    }

    std::wstring RelsPartFor(const std::wstring& part)
    {
        const std::wstring directory = PartDirectory(part);
        return (directory.empty() ? std::wstring{} : directory + L"/") + L"_rels/" + FileName(part) + L".rels";
    }

    // Resolves the target of a relationship against the part that declares it.
    std::wstring ResolveTarget(const std::wstring& part, const std::wstring& target)
    {
        if (target.empty())
        {
            return {};
        }

        std::wstring combined;
        if (target.front() == L'/')
        {
            combined = target.substr(1);
        }
        else
        {
            const std::wstring directory = PartDirectory(part);
            combined = directory.empty() ? target : directory + L"/" + target;
        }

        std::vector<std::wstring> segments;
        size_t start = 0;
        for (;;)
        {
            const size_t slash = combined.find(L'/', start);
            const std::wstring segment = combined.substr(start, slash == std::wstring::npos ? std::wstring::npos : slash - start);
            if (segment == L"..")
            {
                if (!segments.empty())
                {
                    segments.pop_back();
                }
            }
            else if (!segment.empty() && segment != L".")
            {
                segments.push_back(segment);
            }

            if (slash == std::wstring::npos)
            {
                break;
            }

            start = slash + 1;
        }

        std::wstring result;
        for (const auto& segment : segments)
        {
            if (!result.empty())
            {
                result += L'/';
            }
            result += segment;
        }

        return result;
    }

    struct Relationship
    {
        std::wstring type;
        std::wstring target;
    };

    using Relationships = std::map<std::wstring, Relationship>;

    Relationships ParseRelationships(const XmlNode& root)
    {
        Relationships result;
        for (const auto& child : root.children)
        {
            if (child.name != L"Relationship")
            {
                continue;
            }

            Relationship relationship;
            relationship.type = AttributeText(child, L"Type");
            relationship.target = AttributeText(child, L"Target");
            const std::wstring id = AttributeText(child, L"Id");
            if (!id.empty())
            {
                result[id] = relationship;
            }
        }

        return result;
    }

    // The type of a relationship is a url, the last segment is what matters.
    bool TypeEndsWith(const Relationship& relationship, std::wstring_view wanted)
    {
        const std::wstring_view type(relationship.type);
        const size_t slash = type.find_last_of(L'/');
        const std::wstring_view tail = slash == std::wstring_view::npos ? type : type.substr(slash + 1);
        return tail == wanted;
    }
}

namespace pptx
{
    struct Document::Impl
    {
        std::mutex mutex;

        Zip zip;
        bool open = false;

        long long slide_cx = 9144000;
        long long slide_cy = 6858000;
        std::vector<std::wstring> slide_parts;

        // The colour scheme of the theme, by the name a shape refers to.
        std::map<std::wstring, COLORREF> theme_colors;
        std::wstring theme_font = L"Calibri";

        std::map<std::wstring, Relationships> rels_cache;
        std::map<std::wstring, Slide> slide_cache;
        std::map<std::wstring, Slide> layout_cache;
        std::map<std::wstring, std::vector<uint8_t>> image_cache;

        // -----------------------------------------------------------------
        // Parts
        // -----------------------------------------------------------------

        bool ReadPart(const std::wstring& part, std::vector<uint8_t>& bytes)
        {
            return !part.empty() && zip.Extract(part, bytes);
        }

        bool ReadXml(const std::wstring& part, XmlNode& root)
        {
            std::vector<uint8_t> bytes;
            return ReadPart(part, bytes) && ParseXml(bytes, root);
        }

        const Relationships& Rels(const std::wstring& part)
        {
            const std::wstring rels_part = RelsPartFor(part);
            const auto cached = rels_cache.find(rels_part);
            if (cached != rels_cache.end())
            {
                return cached->second;
            }

            Relationships parsed;
            XmlNode root;
            if (ReadXml(rels_part, root))
            {
                parsed = ParseRelationships(root);
            }

            return rels_cache.emplace(rels_part, std::move(parsed)).first->second;
        }

        // The part a relationship of the given kind points at, empty when there is none.
        std::wstring TargetOfType(const std::wstring& part, std::wstring_view type)
        {
            for (const auto& entry : Rels(part))
            {
                if (TypeEndsWith(entry.second, type))
                {
                    return ResolveTarget(part, entry.second.target);
                }
            }

            return {};
        }

        std::wstring TargetOfId(const std::wstring& part, const std::wstring& id)
        {
            const auto& relationships = Rels(part);
            const auto found = relationships.find(id);
            if (found == relationships.end())
            {
                return {};
            }

            return ResolveTarget(part, found->second.target);
        }

        // -----------------------------------------------------------------
        // Colours
        // -----------------------------------------------------------------

        COLORREF ThemeColor(const std::wstring& name) const
        {
            const auto found = theme_colors.find(name);
            return found != theme_colors.end() ? found->second : RGB(0, 0, 0);
        }

        // Reads one of srgbClr, schemeClr, sysClr or prstClr with its modifiers.
        Color ReadColorElement(const XmlNode& node) const
        {
            Color color;

            if (node.name == L"srgbClr")
            {
                color.valid = ParseHexColor(AttributeText(node, L"val"), color.rgb);
            }
            else if (node.name == L"schemeClr")
            {
                std::wstring name = AttributeText(node, L"val");
                // The background and the text colours are aliases of the light and dark pair.
                if (name == L"bg1")
                {
                    name = L"lt1";
                }
                else if (name == L"tx1")
                {
                    name = L"dk1";
                }
                else if (name == L"bg2")
                {
                    name = L"lt2";
                }
                else if (name == L"tx2")
                {
                    name = L"dk2";
                }

                color.rgb = ThemeColor(name);
                color.valid = !theme_colors.empty();
            }
            else if (node.name == L"sysClr")
            {
                color.valid = ParseHexColor(AttributeText(node, L"lastClr"), color.rgb);
            }
            else if (node.name == L"prstClr")
            {
                const std::wstring name = AttributeText(node, L"val");
                if (name == L"white")
                {
                    color.rgb = RGB(255, 255, 255);
                    color.valid = true;
                }
                else if (name == L"black")
                {
                    color.rgb = RGB(0, 0, 0);
                    color.valid = true;
                }
                else if (name == L"red")
                {
                    color.rgb = RGB(255, 0, 0);
                    color.valid = true;
                }
                else if (name == L"green")
                {
                    color.rgb = RGB(0, 128, 0);
                    color.valid = true;
                }
                else if (name == L"blue")
                {
                    color.rgb = RGB(0, 0, 255);
                    color.valid = true;
                }
                else if (name == L"gray" || name == L"grey")
                {
                    color.rgb = RGB(128, 128, 128);
                    color.valid = true;
                }
            }

            if (!color.valid)
            {
                return color;
            }

            for (const auto& modifier : node.children)
            {
                const double amount = static_cast<double>(AttributeInt(modifier, L"val", 100000)) / 100000.0;

                if (modifier.name == L"alpha")
                {
                    color.alpha = std::clamp(amount, 0.0, 1.0);
                }
                else if (modifier.name == L"lumMod" || modifier.name == L"lumOff")
                {
                    double hue = 0.0;
                    double saturation = 0.0;
                    double lightness = 0.0;
                    RgbToHsl(color.rgb, hue, saturation, lightness);
                    lightness = modifier.name == L"lumMod" ? lightness * amount : lightness + amount;
                    color.rgb = HslToRgb(hue, saturation, lightness);
                }
                else if (modifier.name == L"shade")
                {
                    color.rgb = RGB(static_cast<BYTE>(std::lround(GetRValue(color.rgb) * amount)),
                                    static_cast<BYTE>(std::lround(GetGValue(color.rgb) * amount)),
                                    static_cast<BYTE>(std::lround(GetBValue(color.rgb) * amount)));
                }
                else if (modifier.name == L"tint")
                {
                    const double keep = std::clamp(amount, 0.0, 1.0);
                    const auto blend = [keep](BYTE channel) {
                        return static_cast<BYTE>(std::lround(channel * keep + 255.0 * (1.0 - keep)));
                    };
                    color.rgb = RGB(blend(GetRValue(color.rgb)), blend(GetGValue(color.rgb)), blend(GetBValue(color.rgb)));
                }
            }

            return color;
        }

        // Reads the colour out of a container such as solidFill.
        Color ReadColor(const XmlNode& container) const
        {
            for (const auto& child : container.children)
            {
                if (child.name == L"srgbClr" || child.name == L"schemeClr" ||
                    child.name == L"sysClr" || child.name == L"prstClr")
                {
                    return ReadColorElement(child);
                }
            }

            return {};
        }

        // Looks for a solid fill in a list of fill elements. A gradient is reduced to its
        // first stop, which is close enough for a preview.
        bool ReadFill(const XmlNode& properties, Color& color) const
        {
            if (const XmlNode* solid = properties.Child(L"solidFill"))
            {
                color = ReadColor(*solid);
                return color.valid;
            }

            if (const XmlNode* gradient = properties.Child(L"gradFill"))
            {
                if (const XmlNode* list = gradient->Child(L"gsLst"))
                {
                    for (const auto& stop : list->children)
                    {
                        if (stop.name != L"gs")
                        {
                            continue;
                        }

                        color = ReadColor(stop);
                        if (color.valid)
                        {
                            return true;
                        }
                    }
                }
            }

            return false;
        }

        // -----------------------------------------------------------------
        // Shapes
        // -----------------------------------------------------------------

        static void ReadTransform(const XmlNode& xfrm, Shape& shape)
        {
            if (const XmlNode* offset = xfrm.Child(L"off"))
            {
                shape.x = AttributeInt(*offset, L"x", 0);
                shape.y = AttributeInt(*offset, L"y", 0);
            }

            if (const XmlNode* extent = xfrm.Child(L"ext"))
            {
                shape.cx = AttributeInt(*extent, L"cx", 0);
                shape.cy = AttributeInt(*extent, L"cy", 0);
            }

            if (const XmlNode* child_offset = xfrm.Child(L"chOff"))
            {
                shape.child_x = AttributeInt(*child_offset, L"x", 0);
                shape.child_y = AttributeInt(*child_offset, L"y", 0);
                shape.has_child_space = true;
            }

            if (const XmlNode* child_extent = xfrm.Child(L"chExt"))
            {
                shape.child_cx = AttributeInt(*child_extent, L"cx", 0);
                shape.child_cy = AttributeInt(*child_extent, L"cy", 0);
                shape.has_child_space = true;
            }

            shape.rotation = static_cast<int>(AttributeInt(xfrm, L"rot", 0));
            shape.flip_h = AttributeBool(xfrm, L"flipH", false);
            shape.flip_v = AttributeBool(xfrm, L"flipV", false);
        }

        static void ReadGeometry(const XmlNode& properties, Shape& shape)
        {
            const XmlNode* geometry = properties.Child(L"prstGeom");
            if (!geometry)
            {
                return;
            }

            shape.geometry = AttributeText(*geometry, L"prst");
            if (shape.geometry.empty())
            {
                shape.geometry = L"rect";
            }

            if (const XmlNode* list = geometry->Child(L"avLst"))
            {
                for (const auto& guide : list->children)
                {
                    if (guide.name != L"gd")
                    {
                        continue;
                    }

                    const std::wstring name = AttributeText(guide, L"name");
                    if (name != L"adj" && name != L"adj1")
                    {
                        continue;
                    }

                    const std::wstring formula = AttributeText(guide, L"fmla");
                    const size_t space = formula.find(L' ');
                    if (space != std::wstring::npos)
                    {
                        shape.adjust = std::wcstoll(formula.c_str() + space + 1, nullptr, 10);
                    }
                }
            }
        }

        void ReadLine(const XmlNode& properties, Shape& shape) const
        {
            const XmlNode* line = properties.Child(L"ln");
            if (!line || line->Child(L"noFill"))
            {
                return;
            }

            shape.line_width = AttributeInt(*line, L"w", 9525);
            shape.line = ReadColor(*line);
            shape.has_line = shape.line.valid;
        }

        // A shape that only carries a style reference takes its fill and its outline from
        // the theme, which is what PowerPoint does as well.
        void ReadStyleFallback(const XmlNode& node, Shape& shape) const
        {
            const XmlNode* style = node.Child(L"style");
            if (!style)
            {
                return;
            }

            if (!shape.has_fill)
            {
                if (const XmlNode* reference = style->Child(L"fillRef"))
                {
                    const Color color = ReadColor(*reference);
                    if (color.valid && AttributeInt(*reference, L"idx", 0) > 0)
                    {
                        shape.fill = color;
                        shape.has_fill = true;
                    }
                }
            }

            if (!shape.has_line)
            {
                if (const XmlNode* reference = style->Child(L"lnRef"))
                {
                    const Color color = ReadColor(*reference);
                    if (color.valid && AttributeInt(*reference, L"idx", 0) > 0)
                    {
                        shape.line = color;
                        shape.has_line = true;
                        if (shape.line_width == 0)
                        {
                            shape.line_width = 12700;
                        }
                    }
                }
            }
        }

        void ReadRunProperties(const XmlNode& properties, Run& run) const
        {
            run.size = static_cast<int>(AttributeInt(properties, L"sz", 1800));
            run.bold = AttributeBool(properties, L"b", false);
            run.italic = AttributeBool(properties, L"i", false);

            const std::wstring underline = AttributeText(properties, L"u");
            run.underline = !underline.empty() && underline != L"none";

            run.color = ReadColor(properties);

            // The east asian face is the one that renders Chinese, so it wins when the run
            // has one.
            if (const XmlNode* face = properties.Child(L"ea"))
            {
                run.font = AttributeText(*face, L"typeface");
            }
            if (run.font.empty())
            {
                if (const XmlNode* face = properties.Child(L"latin"))
                {
                    run.font = AttributeText(*face, L"typeface");
                }
            }
        }

        // A spacing element is either an exact height in points or a percentage of a line.
        struct Spacing
        {
            double value = 0.0;
            bool points = false;
        };

        static Spacing ReadSpacing(const XmlNode* container)
        {
            Spacing spacing;
            if (!container)
            {
                return spacing;
            }

            if (const XmlNode* points = container->Child(L"spcPts"))
            {
                spacing.value = static_cast<double>(AttributeInt(*points, L"val", 0)) / 100.0;
                spacing.points = true;
                return spacing;
            }

            if (const XmlNode* percent = container->Child(L"spcPct"))
            {
                spacing.value = static_cast<double>(AttributeInt(*percent, L"val", 100000)) / 1000.0;
            }

            return spacing;
        }

        void ReadTextBody(const XmlNode& body, TextBody& text) const
        {
            if (const XmlNode* properties = body.Child(L"bodyPr"))
            {
                const std::wstring anchor = AttributeText(*properties, L"anchor");
                text.anchor = anchor == L"ctr" ? 1 : (anchor == L"b" ? 2 : 0);

                const std::wstring wrap = AttributeText(*properties, L"wrap");
                text.wrap = wrap != L"none";

                text.inset_left = AttributeInt(*properties, L"lIns", text.inset_left);
                text.inset_top = AttributeInt(*properties, L"tIns", text.inset_top);
                text.inset_right = AttributeInt(*properties, L"rIns", text.inset_right);
                text.inset_bottom = AttributeInt(*properties, L"bIns", text.inset_bottom);
            }

            for (const auto& child : body.children)
            {
                if (child.name != L"p")
                {
                    continue;
                }

                Paragraph paragraph;
                const XmlNode* properties = child.Child(L"pPr");

                Spacing line_spacing;
                Spacing before;
                Spacing after;

                if (properties)
                {
                    const std::wstring align = AttributeText(*properties, L"algn");
                    if (align == L"ctr")
                    {
                        paragraph.align = Align::Center;
                    }
                    else if (align == L"r")
                    {
                        paragraph.align = Align::Right;
                    }
                    else if (align == L"just")
                    {
                        paragraph.align = Align::Justify;
                    }

                    paragraph.margin_left = AttributeInt(*properties, L"marL", 0);

                    line_spacing = ReadSpacing(properties->Child(L"lnSpc"));
                    before = ReadSpacing(properties->Child(L"spcBef"));
                    after = ReadSpacing(properties->Child(L"spcAft"));

                    if (properties->Child(L"buNone"))
                    {
                        paragraph.bullet = false;
                    }
                    else if (const XmlNode* character = properties->Child(L"buChar"))
                    {
                        paragraph.bullet = true;
                        const std::wstring value = AttributeText(*character, L"char");
                        if (!value.empty())
                        {
                            paragraph.bullet_char = value;
                        }
                    }
                    else if (properties->Child(L"buAutoNum"))
                    {
                        paragraph.bullet = true;
                        paragraph.numbered = true;
                    }
                }

                for (const auto& item : child.children)
                {
                    if (item.name == L"r" || item.name == L"fld")
                    {
                        Run run;
                        if (const XmlNode* run_properties = item.Child(L"rPr"))
                        {
                            ReadRunProperties(*run_properties, run);
                        }

                        if (const XmlNode* value = item.Child(L"t"))
                        {
                            run.text = value->text;
                        }

                        if (!run.text.empty())
                        {
                            paragraph.runs.push_back(std::move(run));
                        }
                    }
                    else if (item.name == L"br")
                    {
                        // A forced line break, carried as a run of its own.
                        Run run;
                        run.text = L"\n";
                        if (const XmlNode* run_properties = item.Child(L"rPr"))
                        {
                            ReadRunProperties(*run_properties, run);
                        }
                        else if (!paragraph.runs.empty())
                        {
                            run.size = paragraph.runs.back().size;
                            run.font = paragraph.runs.back().font;
                        }

                        paragraph.runs.push_back(std::move(run));
                    }
                }

                // The height of a line follows from the largest run, which is only known
                // once every run has been read.
                int largest = 1800;
                for (const auto& run : paragraph.runs)
                {
                    largest = std::max(largest, run.size);
                }

                if (line_spacing.points)
                {
                    paragraph.line_spacing_points = line_spacing.value;
                }
                else if (line_spacing.value > 0.0)
                {
                    paragraph.line_spacing_percent = line_spacing.value;
                }

                const double line_points = paragraph.line_spacing_points > 0.0
                                               ? paragraph.line_spacing_points
                                               : static_cast<double>(largest) / 100.0 * 1.2 * paragraph.line_spacing_percent / 100.0;

                paragraph.space_before = before.points ? before.value : before.value / 100.0 * line_points;
                paragraph.space_after = after.points ? after.value : after.value / 100.0 * line_points;

                text.paragraphs.push_back(std::move(paragraph));
            }
        }

        void ReadShapeProperties(const XmlNode& node, Shape& shape, bool read_geometry) const
        {
            const XmlNode* properties = node.Child(L"spPr");
            if (!properties)
            {
                return;
            }

            if (const XmlNode* xfrm = properties->Child(L"xfrm"))
            {
                ReadTransform(*xfrm, shape);
            }

            if (read_geometry)
            {
                ReadGeometry(*properties, shape);
            }

            if (properties->Child(L"noFill"))
            {
                shape.has_fill = false;
            }
            else if (ReadFill(*properties, shape.fill))
            {
                shape.has_fill = true;
            }

            ReadLine(*properties, shape);
        }

        void ReadTable(const XmlNode& frame, Shape& shape) const
        {
            const XmlNode* table = nullptr;
            if (const XmlNode* graphic = frame.Child(L"graphic"))
            {
                if (const XmlNode* container = graphic->Child(L"graphicData"))
                {
                    table = container->Child(L"tbl");
                }
            }

            if (!table)
            {
                // A chart or a diagram: keep the frame so that the layout stays intact.
                shape.kind = ShapeKind::Placeholder;
                return;
            }

            shape.kind = ShapeKind::Table;

            if (const XmlNode* grid = table->Child(L"tblGrid"))
            {
                for (const auto& column : grid->children)
                {
                    if (column.name == L"gridCol")
                    {
                        shape.columns.push_back(AttributeInt(column, L"w", 0));
                    }
                }
            }

            for (const auto& row : table->children)
            {
                if (row.name != L"tr")
                {
                    continue;
                }

                shape.row_heights.push_back(AttributeInt(row, L"h", 0));

                std::vector<TableCell> cells;
                for (const auto& cell : row.children)
                {
                    if (cell.name != L"tc")
                    {
                        continue;
                    }

                    TableCell entry;
                    entry.row_span = static_cast<int>(AttributeInt(cell, L"rowSpan", 1));
                    entry.col_span = static_cast<int>(AttributeInt(cell, L"colSpan", 1));
                    entry.covered = AttributeBool(cell, L"hMerge", false) || AttributeBool(cell, L"vMerge", false);

                    if (const XmlNode* body = cell.Child(L"txBody"))
                    {
                        ReadTextBody(*body, entry.text);
                    }

                    cells.push_back(std::move(entry));
                }

                shape.cells.push_back(std::move(cells));
            }
        }

        void ReadPicture(const XmlNode& node, const std::wstring& part, Shape& shape)
        {
            shape.kind = ShapeKind::Picture;

            const XmlNode* fill = node.Child(L"blipFill");
            if (!fill)
            {
                return;
            }

            if (const XmlNode* blip = fill->Child(L"blip"))
            {
                // The picture is referenced by a namespaced id (r:embed), so the full name
                // is asked for first and the unprefixed one is only the fallback.
                const std::wstring* id = blip->AttributeQualified(L"r:embed");
                if (!id)
                {
                    id = blip->Attribute(L"embed");
                }

                if (id && !id->empty())
                {
                    shape.image_part = TargetOfId(part, *id);
                }
            }

            if (const XmlNode* crop = fill->Child(L"srcRect"))
            {
                const double left = static_cast<double>(AttributeInt(*crop, L"l", 0)) / 100000.0;
                const double top = static_cast<double>(AttributeInt(*crop, L"t", 0)) / 100000.0;
                const double right = static_cast<double>(AttributeInt(*crop, L"r", 0)) / 100000.0;
                const double bottom = static_cast<double>(AttributeInt(*crop, L"b", 0)) / 100000.0;
                if (left > 0.0 || top > 0.0 || right > 0.0 || bottom > 0.0)
                {
                    shape.has_crop = true;
                    shape.crop_left = left;
                    shape.crop_top = top;
                    shape.crop_right = right;
                    shape.crop_bottom = bottom;
                }
            }
        }

        void ReadShape(const XmlNode& node, const std::wstring& part, Shape& shape)
        {
            if (node.name == L"sp" || node.name == L"cxnSp")
            {
                shape.kind = ShapeKind::Shape;
                ReadShapeProperties(node, shape, true);
                if (const XmlNode* body = node.Child(L"txBody"))
                {
                    ReadTextBody(*body, shape.text);
                }
                ReadStyleFallback(node, shape);
            }
            else if (node.name == L"pic")
            {
                ReadPicture(node, part, shape);
                ReadShapeProperties(node, shape, false);
            }
            else if (node.name == L"graphicFrame")
            {
                if (const XmlNode* xfrm = node.Child(L"xfrm"))
                {
                    ReadTransform(*xfrm, shape);
                }

                ReadTable(node, shape);
            }
            else if (node.name == L"grpSp")
            {
                shape.kind = ShapeKind::Group;
                if (const XmlNode* properties = node.Child(L"grpSpPr"))
                {
                    if (const XmlNode* xfrm = properties->Child(L"xfrm"))
                    {
                        ReadTransform(*xfrm, shape);
                    }
                }

                for (const auto& child : node.children)
                {
                    if (child.name == L"sp" || child.name == L"pic" || child.name == L"graphicFrame" ||
                        child.name == L"grpSp" || child.name == L"cxnSp")
                    {
                        Shape nested;
                        ReadShape(child, part, nested);
                        shape.children.push_back(std::move(nested));
                    }
                }
            }
        }

        void ReadShapeTree(const XmlNode& tree, const std::wstring& part, std::vector<Shape>& shapes)
        {
            for (const auto& child : tree.children)
            {
                if (child.name == L"sp" || child.name == L"pic" || child.name == L"graphicFrame" ||
                    child.name == L"grpSp" || child.name == L"cxnSp")
                {
                    Shape shape;
                    ReadShape(child, part, shape);
                    shapes.push_back(std::move(shape));
                }
            }
        }

        void ReadBackground(const XmlNode& slide, Slide& out) const
        {
            const XmlNode* common = slide.Child(L"cSld");
            if (!common)
            {
                return;
            }

            const XmlNode* background = common->Child(L"bg");
            if (!background)
            {
                return;
            }

            if (const XmlNode* properties = background->Child(L"bgPr"))
            {
                Color color;
                if (ReadFill(*properties, color))
                {
                    out.background = color;
                    out.has_background = true;
                }
            }
            else if (const XmlNode* reference = background->Child(L"bgRef"))
            {
                const Color color = ReadColor(*reference);
                if (color.valid)
                {
                    out.background = color;
                    out.has_background = true;
                }
            }
        }

        // -----------------------------------------------------------------
        // Documents
        // -----------------------------------------------------------------

        bool LoadTheme(const std::wstring& part)
        {
            XmlNode root;
            if (!ReadXml(part, root) || root.children.empty())
            {
                return false;
            }

            const XmlNode& theme = root.children.front();
            const XmlNode* elements = theme.Child(L"themeElements");
            if (!elements)
            {
                return false;
            }

            if (const XmlNode* scheme = elements->Child(L"clrScheme"))
            {
                for (const auto& entry : scheme->children)
                {
                    const Color color = ReadColor(entry);
                    if (color.valid)
                    {
                        theme_colors[entry.name] = color.rgb;
                    }
                }
            }

            if (const XmlNode* fonts = elements->Child(L"fontScheme"))
            {
                if (const XmlNode* minor = fonts->Child(L"minorFont"))
                {
                    if (const XmlNode* latin = minor->Child(L"latin"))
                    {
                        const std::wstring face = AttributeText(*latin, L"typeface");
                        if (!face.empty())
                        {
                            theme_font = face;
                        }
                    }
                }
            }

            return !theme_colors.empty();
        }

        bool LoadLayout(const std::wstring& part, Slide& out)
        {
            const auto cached = layout_cache.find(part);
            if (cached != layout_cache.end())
            {
                out = cached->second;
                return true;
            }

            XmlNode root;
            if (!ReadXml(part, root) || root.children.empty())
            {
                return false;
            }

            const XmlNode& layout = root.children.front();
            Slide parsed;
            ReadBackground(layout, parsed);

            if (const XmlNode* common = layout.Child(L"cSld"))
            {
                if (const XmlNode* tree = common->Child(L"spTree"))
                {
                    ReadShapeTree(*tree, part, parsed.shapes);
                }
            }

            out = parsed;
            layout_cache.emplace(part, std::move(parsed));
            return true;
        }

        bool LoadSlide(const std::wstring& part, Slide& out)
        {
            const auto cached = slide_cache.find(part);
            if (cached != slide_cache.end())
            {
                out = cached->second;
                return true;
            }

            XmlNode root;
            if (!ReadXml(part, root) || root.children.empty())
            {
                return false;
            }

            const XmlNode& slide = root.children.front();
            Slide parsed;
            ReadBackground(slide, parsed);

            if (const XmlNode* common = slide.Child(L"cSld"))
            {
                if (const XmlNode* tree = common->Child(L"spTree"))
                {
                    ReadShapeTree(*tree, part, parsed.shapes);
                }
            }

            // The shapes and the background of the layout sit underneath the slide.
            const std::wstring layout_part = TargetOfType(part, L"slideLayout");
            if (!layout_part.empty())
            {
                Slide layout;
                if (LoadLayout(layout_part, layout))
                {
                    if (!parsed.has_background && layout.has_background)
                    {
                        parsed.background = layout.background;
                        parsed.has_background = true;
                    }

                    std::vector<Shape> combined = layout.shapes;
                    combined.insert(combined.end(),
                                    std::make_move_iterator(parsed.shapes.begin()),
                                    std::make_move_iterator(parsed.shapes.end()));
                    parsed.shapes = std::move(combined);
                }
            }

            if (!parsed.has_background)
            {
                parsed.background.rgb = RGB(255, 255, 255);
                parsed.background.valid = true;
                parsed.has_background = true;
            }

            out = parsed;
            slide_cache.emplace(part, std::move(parsed));
            return true;
        }
    };

    Document::Document() : m_impl(std::make_unique<Impl>())
    {
    }

    Document::~Document()
    {
        Close();
    }

    void Document::Close()
    {
        std::lock_guard lock(m_impl->mutex);
        m_impl->zip.Close();
        m_impl->open = false;
        m_impl->slide_parts.clear();
        m_impl->theme_colors.clear();
        m_impl->rels_cache.clear();
        m_impl->slide_cache.clear();
        m_impl->layout_cache.clear();
        m_impl->image_cache.clear();
    }

    bool Document::Open(const std::wstring& path)
    {
        Close();

        std::lock_guard lock(m_impl->mutex);
        if (!m_impl->zip.Open(path))
        {
            return false;
        }

        XmlNode root;
        if (!m_impl->ReadXml(L"ppt/presentation.xml", root) || root.children.empty())
        {
            m_impl->zip.Close();
            return false;
        }

        const XmlNode& presentation = root.children.front();

        if (const XmlNode* size = presentation.Child(L"sldSz"))
        {
            m_impl->slide_cx = AttributeInt(*size, L"cx", m_impl->slide_cx);
            m_impl->slide_cy = AttributeInt(*size, L"cy", m_impl->slide_cy);
        }

        // The order of the slides is the order of the list, not the order of the files.
        if (const XmlNode* list = presentation.Child(L"sldIdLst"))
        {
            for (const auto& entry : list->children)
            {
                if (entry.name != L"sldId")
                {
                    continue;
                }

                const std::wstring relationship = RelationshipId(entry);
                if (relationship.empty())
                {
                    continue;
                }

                const std::wstring part = m_impl->TargetOfId(L"ppt/presentation.xml", relationship);
                if (!part.empty())
                {
                    m_impl->slide_parts.push_back(part);
                }
            }
        }

        // A file without a slide list still names its slides in the relationships. The
        // order of the ids is the order of the slides there, which is why the ids are
        // compared by their number and not as text (rId10 would otherwise come before rId2).
        if (m_impl->slide_parts.empty())
        {
            const auto number_of = [](const std::wstring& id) {
                const size_t digits = id.find_first_of(L"0123456789");
                return digits == std::wstring::npos ? 0ll : std::wcstoll(id.c_str() + digits, nullptr, 10);
            };

            std::vector<std::pair<long long, std::wstring>> ordered;
            for (const auto& entry : m_impl->Rels(L"ppt/presentation.xml"))
            {
                if (!TypeEndsWith(entry.second, L"slide"))
                {
                    continue;
                }

                const std::wstring part = ResolveTarget(L"ppt/presentation.xml", entry.second.target);
                if (!part.empty())
                {
                    ordered.emplace_back(number_of(entry.first), part);
                }
            }

            std::sort(ordered.begin(), ordered.end());
            for (auto& entry : ordered)
            {
                m_impl->slide_parts.push_back(std::move(entry.second));
            }
        }

        if (m_impl->slide_parts.empty())
        {
            m_impl->zip.Close();
            return false;
        }

        // The theme hangs off the master of the layout of the first slide.
        std::wstring theme_part;
        const std::wstring layout_part = m_impl->TargetOfType(m_impl->slide_parts.front(), L"slideLayout");
        if (!layout_part.empty())
        {
            const std::wstring master_part = m_impl->TargetOfType(layout_part, L"slideMaster");
            if (!master_part.empty())
            {
                theme_part = m_impl->TargetOfType(master_part, L"theme");
            }
        }

        if (theme_part.empty())
        {
            theme_part = L"ppt/theme/theme1.xml";
        }

        m_impl->LoadTheme(theme_part);
        m_impl->open = true;
        return true;
    }

    size_t Document::SlideCount() const
    {
        std::lock_guard lock(m_impl->mutex);
        return m_impl->slide_parts.size();
    }

    long long Document::SlideWidth() const
    {
        return m_impl->slide_cx;
    }

    long long Document::SlideHeight() const
    {
        return m_impl->slide_cy;
    }

    const std::wstring& Document::ThemeFont() const
    {
        return m_impl->theme_font;
    }

    bool Document::ReadSlide(size_t index, Slide& slide)
    {
        std::lock_guard lock(m_impl->mutex);
        if (!m_impl->open || index >= m_impl->slide_parts.size())
        {
            return false;
        }

        return m_impl->LoadSlide(m_impl->slide_parts[index], slide);
    }

    bool Document::ReadImageBytes(const std::wstring& part, std::vector<uint8_t>& bytes)
    {
        std::lock_guard lock(m_impl->mutex);
        if (!m_impl->open)
        {
            return false;
        }

        const auto cached = m_impl->image_cache.find(part);
        if (cached != m_impl->image_cache.end())
        {
            bytes = cached->second;
            return true;
        }

        if (!m_impl->ReadPart(part, bytes))
        {
            return false;
        }

        m_impl->image_cache.emplace(part, bytes);
        return true;
    }
}

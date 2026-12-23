#include "contract.hh"
#include "internal.hh"
#include "pipeline.hh"
#include <algorithm>
#include <cairo-pdf.h>
#include <charconv>
#include <cmath>
#include <exception>
#include <librsvg/rsvg.h>
#include <libxml/parser.h>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>

namespace toji::imprinter {
namespace {
    using namespace detail;
    using Handle = std::unique_ptr<RsvgHandle, decltype(&g_object_unref)>;
    using Xml = std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)>;
    using XmlText = std::unique_ptr<xmlChar, decltype(xmlFree)>;
    using Surface = std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)>;
    using Context = std::unique_ptr<cairo_t, decltype(&cairo_destroy)>;
    std::string attribute(xmlNode* node, const char* name)
    {
        XmlText bytes(xmlGetNoNsProp(node, BAD_CAST name), xmlFree);
        return bytes ? reinterpret_cast<const char*>(bytes.get()) : "";
    }
    bool named(xmlNode* node, const char* name) { return xmlStrEqual(node->name, BAD_CAST name); }
    bool compositing(std::string_view css, bool stylesheet = false)
    {
        constexpr std::string_view whitespace = " \t\r\n\f";
        std::size_t offset = 0;
        auto space = [&](char c) { return whitespace.find(c) != whitespace.npos; };
        auto skip = [&] {
            while (offset < css.size()) {
                if (space(css[offset]))
                    ++offset;
                else if (css.substr(offset, 2) == "/*") {
                    auto end = css.find("*/", offset + 2);
                    require(end != css.npos, "Unterminated CSS comment.", "imprinter-error");
                    offset = end + 2;
                } else
                    break;
            }
        };
        auto escaped = [&](bool quoted = false) {
            ++offset;
            require(offset < css.size(), "Unsupported CSS escape.", "imprinter-error");
            if (css[offset] == '\n' || css[offset] == '\r' || css[offset] == '\f') {
                require(quoted, "Unsupported CSS escape.", "imprinter-error");
                auto trailing = css[offset++];
                if (trailing == '\r' && offset < css.size() && css[offset] == '\n')
                    ++offset;
                return '\0';
            }
            unsigned int code = 0;
            std::size_t digits = 0;
            constexpr std::string_view hex = "0123456789abcdef";
            while (offset < css.size() && digits < 6) {
                auto c = css[offset];
                if (c >= 'A' && c <= 'F')
                    c = static_cast<char>(c + ('a' - 'A'));
                auto value = hex.find(c);
                if (value == hex.npos)
                    break;
                code = code * 16 + static_cast<unsigned int>(value);
                ++digits;
                ++offset;
            }
            if (!digits) {
                require(css[offset] != '\0', "Invalid CSS escaped code point.", "imprinter-error");
                return css[offset++];
            }
            if (offset < css.size() && space(css[offset])) {
                auto trailing = css[offset++];
                if (trailing == '\r' && offset < css.size() && css[offset] == '\n')
                    ++offset;
            }
            require(code != 0 && code <= 0x10ffff && !(code >= 0xd800 && code <= 0xdfff),
                "Invalid CSS escaped code point.", "imprinter-error");
            return code < 128 ? static_cast<char>(code) : '?';
        };
        auto name = [](unsigned char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'
                || c >= 128;
        };
        std::string blocks;
        bool declaration = !stylesheet;
        while (offset < css.size()) {
            skip();
            if (offset == css.size())
                break;
            auto c = css[offset];
            if (c == '\'' || c == '"') {
                ++offset;
                while (offset < css.size() && css[offset] != c) {
                    require(css[offset] != '\n' && css[offset] != '\r' && css[offset] != '\f', "Invalid CSS string.",
                        "imprinter-error");
                    if (css[offset] == '\\')
                        escaped(true);
                    else
                        ++offset;
                }
                require(offset < css.size(), "Unterminated CSS string.", "imprinter-error");
                ++offset;
                declaration = false;
            } else if (name(static_cast<unsigned char>(c)) || c == '\\') {
                std::string property;
                do {
                    auto token = css[offset] == '\\' ? escaped() : css[offset++];
                    property += token >= 'A' && token <= 'Z' ? static_cast<char>(token + ('a' - 'A')) : token;
                } while (offset < css.size() && (name(static_cast<unsigned char>(css[offset])) || css[offset] == '\\'));
                skip();
                if (declaration && offset < css.size() && css[offset] == ':'
                    && (property == "opacity" || property == "mask" || property == "filter"
                        || property == "mix-blend-mode"))
                    return true;
                declaration = false;
            } else {
                require(c != '@' && c != '\0', "Unsupported CSS syntax.", "imprinter-error");
                if (c == '(' || c == '[' || c == '{') {
                    require(blocks.size() < 64, "CSS nesting exceeds its limit.", "limit-exceeded");
                    blocks += c == '(' ? ')' : c == '[' ? ']' : '}';
                } else if (c == ')' || c == ']' || c == '}') {
                    require(!blocks.empty() && blocks.back() == c, "Unbalanced CSS block.", "imprinter-error");
                    blocks.pop_back();
                }
                declaration = c == '{' || (c == ';' && (stylesheet ? blocks == "}" : blocks.empty()));
                ++offset;
            }
        }
        require(blocks.empty(), "Unterminated CSS block.", "imprinter-error");
        return false;
    }
    void success(gboolean ok, GError* error)
    {
        std::unique_ptr<GError, decltype(&g_error_free)> owned(error, g_error_free);
        require(ok, error ? error->message : "SVG rendering failed.", "imprinter-error");
    }
    Handle handle(const std::string& bytes)
    {
        GError* error = nullptr;
        Handle result(rsvg_handle_new_from_data(reinterpret_cast<const guint8*>(bytes.data()), bytes.size(), &error),
            g_object_unref);
        success(result != nullptr, error);
        rsvg_handle_set_dpi(result.get(), 96);
        return result;
    }
    double dimension(double n)
    {
        require(std::isfinite(n) && n > 0, "Dimensions must be finite and positive.", "imprinter-error");
        return n;
    }
    struct Viewport {
        RsvgRectangle rectangle {};
        double width {}, height {}, scale {};
        Viewport(RsvgHandle* svg, const ImprintOptions& options)
        {
            auto dpi = dimension(options.dpi);
            double iw {}, ih {};
            if (!rsvg_handle_get_intrinsic_size_in_pixels(svg, &iw, &ih)) {
                gboolean has_box = false;
                RsvgRectangle box {};
                rsvg_handle_get_intrinsic_dimensions(svg, nullptr, nullptr, nullptr, nullptr, &has_box, &box);
                require(has_box, "SVG needs absolute dimensions or a viewBox.", "imprinter-error");
                iw = box.width;
                ih = box.height;
            }
            iw = dimension(dimension(iw) * dpi / 96);
            ih = dimension(dimension(ih) * dpi / 96);
            double fit = 1;
            if (options.width)
                fit = dimension(*options.width) / iw;
            if (options.height)
                fit = options.width ? std::min(fit, dimension(*options.height) / ih) : dimension(*options.height) / ih;
            rectangle = {0, 0, iw, ih};
            width = dimension(iw * fit * (72 / dpi));
            height = dimension(ih * fit * (72 / dpi));
            scale = dimension(fit * (72 / dpi));
        }
    };
    cairo_status_t write(void* closure, const unsigned char* bytes, unsigned int size) noexcept
    {
        try {
            static_cast<detail::Buffer*>(closure)->write(bytes, size);
            return CAIRO_STATUS_SUCCESS;
        } catch (...) {
            return CAIRO_STATUS_WRITE_ERROR;
        }
    }
    bool has_xml_declaration(std::string_view bytes)
    {
        auto ascii_lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; };
        auto matches_ci = [&](std::size_t pos, std::string_view token) {
            if (pos + token.size() > bytes.size())
                return false;
            for (std::size_t i = 0; i < token.size(); ++i)
                if (ascii_lower(bytes[pos + i]) != token[i])
                    return false;
            return true;
        };
        for (std::size_t pos = bytes.find("<!"); pos != bytes.npos; pos = bytes.find("<!", pos + 2))
            if (matches_ci(pos + 2, "doctype") || matches_ci(pos + 2, "entity"))
                return true;
        return false;
    }
    bool has_class(std::string_view classes, std::string_view target)
    {
        constexpr std::string_view xml_space = " \t\r\n\f";
        std::size_t pos = 0;
        while (pos < classes.size()) {
            pos = classes.find_first_not_of(xml_space, pos);
            if (pos == classes.npos)
                break;
            auto end = classes.find_first_of(xml_space, pos);
            auto token = classes.substr(pos, end == classes.npos ? classes.size() - pos : end - pos);
            if (token == target)
                return true;
            if (end == classes.npos)
                break;
            pos = end;
        }
        return false;
    }
    std::string materialization_css(const std::set<xmlNode*>& hidden_owners)
    {
        std::string css;
        for (auto* node : hidden_owners) {
            auto id = attribute(node, "id");
            // CSS escapes make arbitrary authored use IDs safe in the materialization rule.
            css += '#';
            for (auto c : id) {
                const char hex[] = "0123456789abcdef";
                auto byte = static_cast<unsigned char>(c);
                if (byte >= 128) {
                    css += c;
                    continue;
                }
                css += '\\';
                css += hex[byte / 16];
                css += hex[byte % 16];
                css += ' ';
            }
            css += " { display: inline !important; }\n";
        }
        return css;
    }
    bool is_ident_start(char c) noexcept { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; }
    bool is_ident_char(char c) noexcept { return is_ident_start(c) || (c >= '0' && c <= '9') || c == '-'; }
    bool is_ascii_space(char c) noexcept
    {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
    }
    bool parse_selector(std::string_view expr, std::string_view& id, std::string_view& cls)
    {
        id = {};
        cls = {};
        if (expr.size() < 2 || expr[0] != '#' || !is_ident_start(expr[1]))
            return false;
        std::size_t pos = 2;
        while (pos < expr.size() && is_ident_char(expr[pos]))
            ++pos;
        id = expr.substr(1, pos - 1);
        if (pos == expr.size())
            return true;
        while (pos < expr.size() && is_ascii_space(expr[pos]))
            ++pos;
        if (pos == expr.size() || expr[pos] != '>')
            return false;
        ++pos;
        while (pos < expr.size() && is_ascii_space(expr[pos]))
            ++pos;
        if (expr.substr(pos, 4) != "use.")
            return false;
        pos += 4;
        if (pos == expr.size() || !is_ident_start(expr[pos]))
            return false;
        const auto cls_start = pos++;
        while (pos < expr.size() && is_ident_char(expr[pos]))
            ++pos;
        if (pos != expr.size())
            return false;
        cls = expr.substr(cls_start, pos - cls_start);
        return true;
    }
    bool contains_ci(std::string_view haystack, std::string_view needle) noexcept
    {
        if (needle.size() > haystack.size())
            return false;
        auto lower = [](char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; };
        for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
            bool match = true;
            for (std::size_t j = 0; j < needle.size(); ++j)
                if (lower(haystack[i + j]) != needle[j]) {
                    match = false;
                    break;
                }
            if (match)
                return true;
        }
        return false;
    }
    bool css_selector_blocks_use_dedup(std::string_view css)
    {
        if (css.find('[') != css.npos || css.find('\\') != css.npos || contains_ci(css, "display")
            || contains_ci(css, "visibility"))
            return true;
        int brace_depth = 0;
        for (std::size_t i = 0; i < css.size(); ++i) {
            const char c = css[i];
            if (c == '{')
                ++brace_depth;
            else if (c == '}' && brace_depth > 0)
                --brace_depth;
            else if (brace_depth == 0) {
                if (c == ':')
                    return true;
                if (c == 'u' && css.substr(i, 3) == "use") {
                    const bool left_ok = (i == 0) || !is_ident_char(css[i - 1]);
                    const bool right_ok = (i + 3 == css.size()) || !is_ident_char(css[i + 3]);
                    if (left_ok && right_ok)
                        return true;
                }
            }
        }
        return false;
    }
    bool css_mentions_any(std::string_view css, std::string_view id, std::string_view class_attr)
    {
        if (css.empty())
            return false;
        if (!id.empty()) {
            std::size_t pos = 0;
            while ((pos = css.find('#', pos)) != css.npos) {
                ++pos;
                if (css.substr(pos, id.size()) == id) {
                    const auto end = pos + id.size();
                    if (end == css.size() || !is_ident_char(css[end]))
                        return true;
                }
            }
        }
        constexpr std::string_view xml_space = " \t\r\n\f";
        std::size_t pos = 0;
        while (pos < class_attr.size()) {
            pos = class_attr.find_first_not_of(xml_space, pos);
            if (pos == class_attr.npos)
                break;
            auto end = class_attr.find_first_of(xml_space, pos);
            auto token = class_attr.substr(pos, end == class_attr.npos ? class_attr.size() - pos : end - pos);
            std::size_t cpos = 0;
            while ((cpos = css.find('.', cpos)) != css.npos) {
                ++cpos;
                if (css.substr(cpos, token.size()) == token) {
                    const auto tend = cpos + token.size();
                    if (tend == css.size() || !is_ident_char(css[tend]))
                        return true;
                }
            }
            if (end == class_attr.npos)
                break;
            pos = end;
        }
        return false;
    }
    bool is_pure_translation_use(xmlNode* node, std::string& href_out)
    {
        if (!named(node, "use"))
            return false;
        href_out.clear();
        for (auto* attr = node->properties; attr; attr = attr->next) {
            if (!attr->name)
                continue;
            const std::string_view aname(reinterpret_cast<const char*>(attr->name));
            const bool no_ns = !attr->ns;
            const bool is_xlink
                = attr->ns && attr->ns->href && xmlStrEqual(attr->ns->href, BAD_CAST "http://www.w3.org/1999/xlink");
            if (aname == "id" && no_ns)
                continue;
            if (aname == "class" && no_ns)
                continue;
            if (aname == "href" && (no_ns || is_xlink)) {
                XmlText val(xmlNodeListGetString(node->doc, attr->children, 1), xmlFree);
                if (!val)
                    return false;
                href_out.assign(reinterpret_cast<const char*>(val.get()));
                if (!href_out.starts_with('#') || href_out.size() < 2)
                    return false;
                continue;
            }
            if ((aname == "x" || aname == "y") && no_ns) {
                XmlText val(xmlNodeListGetString(node->doc, attr->children, 1), xmlFree);
                if (!val)
                    return false;
                const std::string_view sv(reinterpret_cast<const char*>(val.get()));
                double parsed = 0;
                auto [end, err] = std::from_chars(sv.data(), sv.data() + sv.size(), parsed);
                if (err != std::errc {} || end != sv.data() + sv.size() || !std::isfinite(parsed))
                    return false;
                continue;
            }
            return false;
        }
        return !href_out.empty();
    }
    struct Run {
        std::vector<std::string> ids;
        std::string target;
    };
    class Source {
    public:
        explicit Source(const std::string& bytes)
            : svg(nullptr, g_object_unref)
            , document(nullptr, xmlFreeDoc)
        {
            require(bytes.size() <= pdf_limit, "SVG exceeds 128 MiB.", "limit-exceeded");
            require(!has_xml_declaration(bytes), "SVG declarations and entities are unsupported.", "imprinter-error");
            static std::once_flag xml_initialized;
            std::call_once(xml_initialized, [] { xmlInitParser(); });
            document.reset(xmlReadMemory(bytes.data(), static_cast<int>(bytes.size()), nullptr, nullptr,
                XML_PARSE_NONET + XML_PARSE_NOERROR + XML_PARSE_NOWARNING));
            require(document != nullptr && document->intSubset == nullptr && document->extSubset == nullptr,
                "Invalid SVG XML.", "imprinter-error");
            for (auto node = document->children; node; node = node->next)
                require(node->type != XML_PI_NODE, "SVG processing instructions are unsupported.", "imprinter-error");
            root = xmlDocGetRootElement(document.get());
            require(root && named(root, "svg"), "Expected an SVG root.", "imprinter-error");
            visit(root, 0);
        }
        void prepare(JSON targets, const std::string& bytes)
        {
            for (const auto& [target, definition] : object(targets)) {
                auto display = definition.getDictItem("display");
                const bool declared_visible = display.isNull() || text(display) != "none";
                for (const auto& choice : array(definition.getDictItem("selectors"))) {
                    auto expression = text(choice);
                    std::string_view sel_id, sel_cls;
                    require(
                        parse_selector(expression, sel_id, sel_cls), "Unsupported SVG selector.", "imprinter-error");
                    auto parent = ids.find(std::string(sel_id));
                    std::vector<xmlNode*> selected;
                    if (parent != ids.end()) {
                        if (sel_cls.empty())
                            selected.push_back(parent->second);
                        else {
                            for (auto child = parent->second->children; child; child = child->next)
                                if (child->type == XML_ELEMENT_NODE && named(child, "use")
                                    && has_class(attribute(child, "class"), sel_cls))
                                    selected.push_back(child);
                        }
                    }
                    require(
                        !selected.empty(), "Selector has no whole-element matches: " + expression, "imprinter-error");
                    for (auto node : selected) {
                        require(named(node, "g") || named(node, "use"), "Select groups or direct use placements.",
                            "imprinter-error");
                        for (auto ancestor = node; ancestor; ancestor = ancestor->parent)
                            if (ancestor->type == XML_ELEMENT_NODE) {
                                require(!named(ancestor, "defs") && !named(ancestor, "symbol"),
                                    "Selected element occurs inside a template.", "imprinter-error");
                                require(
                                    !owners.contains(ancestor), "Overlapping target selections.", "imprinter-error");
                            }
                        require(!branches.contains(node), "Overlapping target selections.", "imprinter-error");
                        auto authored_id = attribute(node, "id");
                        require(!authored_id.empty(), "Selected use placements need authored IDs.", "imprinter-error");
                        bool add_check = true;
                        if (declared_visible && !css_blocks_use_dedup) {
                            std::string href;
                            if (is_pure_translation_use(node, href)
                                && !css_mentions_any(combined_css, authored_id, attribute(node, "class"))) {
                                add_check = verified_use_templates.emplace(node->parent, std::move(href)).second;
                            }
                        }
                        if (add_check)
                            visibility_checks.emplace_back("#" + authored_id, declared_visible);
                        owners.emplace(node, target);
                        if (!declared_visible)
                            hidden_owners.insert(node);
                        for (auto ancestor = node->parent; ancestor; ancestor = ancestor->parent)
                            branches.insert(ancestor);
                    }
                }
            }
            for (auto child = root->children; child; child = child->next)
                walk(child);
            svg = handle(mutated ? serialize() : bytes);
        }
        void verify(const Viewport& viewport) const
        {
            for (const auto& [id, declared_visible] : visibility_checks) {
                RsvgRectangle ink {}, logical {};
                GError* error = nullptr;
                auto ok = rsvg_handle_get_geometry_for_layer(
                    svg.get(), id.c_str(), &viewport.rectangle, &ink, &logical, &error);
                success(ok, error);
                auto visible = ink.width > 0 && ink.height > 0;
                require(visible == declared_visible, "Authored display must agree with source visibility.",
                    "imprinter-error");
            }
            if (!hidden_owners.empty()) {
                auto css = materialization_css(hidden_owners);
                GError* error = nullptr;
                auto ok = rsvg_handle_set_stylesheet(
                    svg.get(), reinterpret_cast<const guint8*>(css.data()), css.size(), &error);
                success(ok, error);
            }
        }
        std::string paint_all(const Viewport& viewport, std::size_t& remaining) const
        {
            if (runs.empty())
                return {};
            detail::Buffer output(pdf_limit, remaining);
            Surface surface(cairo_pdf_surface_create_for_stream(write, &output, viewport.width, viewport.height),
                cairo_surface_destroy);
            Context context(cairo_create(surface.get()), cairo_destroy);
            for (const auto& run : runs) {
                cairo_save(context.get());
                cairo_scale(context.get(), viewport.scale, viewport.scale);
                for (const auto& id : run.ids) {
                    GError* raw_error = nullptr;
                    auto selector = "#" + id;
                    auto ok = rsvg_handle_render_layer(
                        svg.get(), context.get(), selector.c_str(), &viewport.rectangle, &raw_error);
                    std::unique_ptr<GError, decltype(&g_error_free)> error(raw_error, g_error_free);
                    if (output.failure)
                        std::rethrow_exception(output.failure);
                    require(ok, error ? error->message : "SVG rendering failed.", "imprinter-error");
                }
                cairo_restore(context.get());
                cairo_show_page(context.get());
            }
            cairo_surface_finish(surface.get());
            if (output.failure)
                std::rethrow_exception(output.failure);
            require(cairo_status(context.get()) == CAIRO_STATUS_SUCCESS
                    && cairo_surface_status(surface.get()) == CAIRO_STATUS_SUCCESS,
                "Cairo PDF rendering failed.", "imprinter-error");
            return std::move(output.bytes);
        }
        Handle svg;
        std::vector<Run> runs;

    private:
        Xml document;
        xmlNode* root {};
        std::map<std::string, xmlNode*> ids;
        std::map<xmlNode*, std::string> owners;
        std::set<xmlNode*> hidden_owners;
        std::set<xmlNode*> branches;
        std::vector<std::pair<std::string, bool>> visibility_checks;
        std::set<std::pair<xmlNode*, std::string>> verified_use_templates;
        std::string combined_css;
        bool css_blocks_use_dedup {false};
        bool source_ids_required {false};
        bool mutated {false};
        std::size_t nodes {0};
        std::size_t synthetic_id {0};
        std::string serialize() const
        {
            xmlChar* raw = nullptr;
            int size = 0;
            xmlDocDumpMemoryEnc(document.get(), &raw, &size, "UTF-8");
            XmlText owned(raw, xmlFree);
            require(raw && size >= 0 && static_cast<std::size_t>(size) <= pdf_limit,
                "Serialized SVG exceeds its limit.", "limit-exceeded");
            return {reinterpret_cast<const char*>(raw), static_cast<std::size_t>(size)};
        }
        void visit(xmlNode* node, std::size_t depth)
        {
            require(node->type != XML_PI_NODE, "SVG processing instructions are unsupported.", "imprinter-error");
            if (node->type != XML_ELEMENT_NODE)
                return;
            require(!(node->ns && node->ns->href
                        && xmlStrEqual(node->ns->href, BAD_CAST "http://www.w3.org/2001/XInclude")),
                "SVG XInclude elements are unsupported.", "imprinter-error");
            require(depth < 64 && ++nodes <= 1000000, "SVG tree exceeds its limit.", "limit-exceeded");
            require(!xmlHasProp(node, BAD_CAST "mask") && !xmlHasProp(node, BAD_CAST "filter")
                    && !xmlHasProp(node, BAD_CAST "opacity") && !xmlHasProp(node, BAD_CAST "mix-blend-mode")
                    && !compositing(attribute(node, "style")),
                "Masks, filters, and group opacity are unsupported.", "imprinter-error");
            if (named(node, "style")) {
                XmlText bytes(xmlNodeGetContent(node), xmlFree);
                if (bytes) {
                    std::string_view css(reinterpret_cast<const char*>(bytes.get()));
                    source_ids_required = source_ids_required || css.find('[') != css.npos || css.find('\\') != css.npos
                        || css.find("TojiSource") != css.npos;
                    if (css_selector_blocks_use_dedup(css))
                        css_blocks_use_dedup = true;
                    combined_css.append(css);
                    combined_css.push_back('\n');
                }
                require(!bytes || !compositing(reinterpret_cast<const char*>(bytes.get()), true),
                    "Compositing CSS is unsupported.", "imprinter-error");
            }
            auto id = attribute(node, "id");
            if (!id.empty())
                require(ids.emplace(id, node).second, "Duplicate SVG ID.", "imprinter-error");
            for (auto child = node->children; child; child = child->next)
                visit(child, depth + 1);
        }
        void walk(xmlNode* node)
        {
            if (node->type != XML_ELEMENT_NODE || named(node, "defs") || named(node, "style") || named(node, "title")
                || named(node, "desc") || named(node, "metadata"))
                return;
            if (owners.contains(node) || !branches.contains(node)) {
                auto id = attribute(node, "id");
                if (id.empty()) {
                    require(!source_ids_required, "Source paint roots need authored IDs for this stylesheet.",
                        "imprinter-error");
                    id = "TojiSource" + std::to_string(synthetic_id++);
                    require(!ids.contains(id), "Generated source ID conflicts.", "imprinter-error");
                    xmlSetProp(node, BAD_CAST "id", BAD_CAST id.c_str());
                    mutated = true;
                }
                auto target = owners.contains(node) ? owners.at(node) : "";
                if (runs.empty() || runs.back().target != target)
                    runs.push_back({{}, target});
                runs.back().ids.push_back(id);
            } else {
                require(named(node, "g"), "Selections may split only ordinary groups.", "imprinter-error");
                for (auto child = node->children; child; child = child->next)
                    walk(child);
            }
        }
    };
}
RenderedLayers render(const std::string& bytes, JSON targets, const ImprintOptions& options)
{
    Source source(bytes);
    source.prepare(targets, bytes);
    Viewport viewport(source.svg.get(), options);
    source.verify(viewport);
    require(source.runs.size() <= 65536, "Rendered source exceeds its limit.", "limit-exceeded");
    std::size_t remaining = pdf_limit;
    RenderedLayers result;
    result.width = viewport.width;
    result.height = viewport.height;
    result.pdf = source.paint_all(viewport, remaining);
    result.targets.reserve(source.runs.size());
    for (const auto& run : source.runs)
        result.targets.push_back(run.target);
    return result;
}
}

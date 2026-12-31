#include "css.hh"
#include "geometry.hh"
#include "internal.hh"
#include "processor.hh"
#include <algorithm>
#include <cairo-pdf.h>
#include <cmath>
#include <exception>
#include <functional>
#include <librsvg/rsvg.h>
#include <libxml/parser.h>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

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

    bool has_no_ns_attr(xmlNode* node, const char* name) noexcept
    {
        return xmlHasNsProp(node, BAD_CAST name, nullptr) != nullptr;
    }

    bool named(xmlNode* node, const char* name) noexcept { return xmlStrEqual(node->name, BAD_CAST name) != 0; }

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

    struct Output {
        std::string bytes;
        std::exception_ptr failure;
    };

    cairo_status_t write(void* closure, const unsigned char* bytes, unsigned int size) noexcept
    {
        auto& output = *static_cast<Output*>(closure);
        try {
            require(size <= pdf_limit - output.bytes.size(), "Rendered PDF exceeds 128 MiB.", "limit-exceeded");
            output.bytes.append(reinterpret_cast<const char*>(bytes), size);
            return CAIRO_STATUS_SUCCESS;
        } catch (...) {
            output.failure = std::current_exception();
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
            const auto end = classes.find_first_of(xml_space, pos);
            const auto token = classes.substr(pos, end == classes.npos ? classes.size() - pos : end - pos);
            if (token == target)
                return true;
            if (end == classes.npos)
                break;
            pos = end;
        }
        return false;
    }

    bool any_class_in(std::string_view classes, const std::unordered_set<std::string>& set)
    {
        if (classes.empty() || set.empty())
            return false;
        constexpr std::string_view xml_space = " \t\r\n\f";
        std::size_t pos = 0;
        while (pos < classes.size()) {
            pos = classes.find_first_not_of(xml_space, pos);
            if (pos == classes.npos)
                break;
            const auto end = classes.find_first_of(xml_space, pos);
            const auto token = classes.substr(pos, end == classes.npos ? classes.size() - pos : end - pos);
            if (set.contains(std::string(token)))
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
            append_css_id_selector(css, attribute(node, "id"));
            css += " { display: inline !important; }\n";
        }
        return css;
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

    bool subtree_blocks_instancing(xmlNode* node, const std::map<std::string, xmlNode*>& ids,
        std::unordered_set<xmlNode*>& visiting, std::size_t depth)
    {
        if (!node || depth >= 64)
            return true;
        if (xmlHasProp(node, BAD_CAST "clip-path") || xmlHasProp(node, BAD_CAST "mask")
            || xmlHasProp(node, BAD_CAST "filter"))
            return true;
        if (inline_style_mentions_geometry(attribute(node, "style")))
            return true;
        if (named(node, "symbol") || named(node, "svg") || named(node, "image") || named(node, "text"))
            return true;
        if (!visiting.insert(node).second)
            return true;
        if (named(node, "use")) {
            auto href = attribute(node, "href");
            if (href.empty()) {
                XmlText xh(xmlGetNsProp(node, BAD_CAST "href", BAD_CAST "http://www.w3.org/1999/xlink"), xmlFree);
                if (xh)
                    href.assign(reinterpret_cast<const char*>(xh.get()));
            }
            if (!href.starts_with('#') || href.size() < 2)
                return true;
            const auto it = ids.find(href.substr(1));
            if (it == ids.end())
                return true;
            if (subtree_blocks_instancing(it->second, ids, visiting, depth + 1))
                return true;
        }
        for (auto* child = node->children; child; child = child->next) {
            if (child->type != XML_ELEMENT_NODE)
                continue;
            if (subtree_blocks_instancing(child, ids, visiting, depth + 1))
                return true;
        }
        visiting.erase(node);
        return false;
    }

    bool is_pure_translation_use(xmlNode* node, std::string& href_out, double* x_out = nullptr, double* y_out = nullptr)
    {
        if (!named(node, "use"))
            return false;
        href_out.clear();
        std::string plain_href;
        std::string xlink_href;
        double ux = 0.0, uy = 0.0;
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
                auto& slot = no_ns ? plain_href : xlink_href;
                slot.assign(reinterpret_cast<const char*>(val.get()));
                if (!slot.starts_with('#') || slot.size() < 2)
                    return false;
                continue;
            }
            if ((aname == "x" || aname == "y") && no_ns) {
                XmlText val(xmlNodeListGetString(node->doc, attr->children, 1), xmlFree);
                if (!val)
                    return false;
                double parsed = 0;
                if (!parse_double_strict(trim_ascii(reinterpret_cast<const char*>(val.get())), parsed))
                    return false;
                if (aname == "x")
                    ux = parsed;
                else
                    uy = parsed;
                continue;
            }
            return false;
        }
        // SVG 2 gives unnamespaced href precedence over xlink:href regardless of attribute order.
        href_out = !plain_href.empty() ? std::move(plain_href) : std::move(xlink_href);
        if (x_out)
            *x_out = ux;
        if (y_out)
            *y_out = uy;
        return !href_out.empty();
    }

    struct Run {
        std::vector<std::string> ids;
        std::vector<xmlNode*> nodes;
        std::string target;
        struct PlannedUse {
            std::size_t template_idx {0};
            double ux {0};
            double uy {0};
        };
        std::vector<PlannedUse> planned;
    };

    struct TemplateKey {
        xmlNode* parent {nullptr};
        std::string href;
        std::string class_key;
        bool declared_visible {true};
        auto operator<=>(const TemplateKey&) const = default;
    };

    struct TemplateEntry {
        xmlNode* rep_node {nullptr};
        std::string rep_id;
        double rep_ux {0};
        double rep_uy {0};
        double left {}, top {}, right {}, bottom {};
        std::vector<xmlNode*> clip_ancestors;
        std::vector<std::string> clip_ids;
        std::size_t count {0};
    };

    class Source {
    public:
        explicit Source(const std::string& bytes)
            : svg(nullptr, g_object_unref)
            , document(nullptr, xmlFreeDoc)
        {
            require(bytes.size() <= pdf_limit, "SVG exceeds 128 MiB.", "limit-exceeded");
            require(bytes.find('\0') == bytes.npos, "SVG contains NUL bytes.", "imprinter-error");
            require(!has_xml_declaration(bytes), "SVG declarations and entities are unsupported.", "imprinter-error");
            static std::once_flag xml_initialized;
            std::call_once(xml_initialized, [] { xmlInitParser(); });
            document.reset(xmlReadMemory(bytes.data(), static_cast<int>(bytes.size()), nullptr, nullptr,
                static_cast<int>(static_cast<unsigned>(XML_PARSE_NONET) | static_cast<unsigned>(XML_PARSE_NOERROR)
                    | static_cast<unsigned>(XML_PARSE_NOWARNING))));
            require(document != nullptr && document->intSubset == nullptr && document->extSubset == nullptr,
                "Invalid SVG XML.", "imprinter-error");
            for (auto node = document->children; node; node = node->next)
                require(node->type != XML_PI_NODE, "SVG processing instructions are unsupported.", "imprinter-error");
            root = xmlDocGetRootElement(document.get());
            require(root && named(root, "svg"), "Expected an SVG root.", "imprinter-error");
            visit(root, 0);
        }

        void prepare(const Targets& targets, const std::string& bytes)
        {
            for (const auto& [target, definition] : targets) {
                const bool declared_visible = definition.visible;
                for (const auto& expression : definition.selectors) {
                    std::string_view sel_id, sel_cls;
                    require(
                        parse_selector(expression, sel_id, sel_cls), "Unsupported SVG selector.", "imprinter-error");
                    const auto parent = ids.find(std::string(sel_id));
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
                        const auto authored_id = attribute(node, "id");
                        require(!authored_id.empty(), "Selected use placements need authored IDs.", "imprinter-error");
                        bool add_check = true;
                        if (declared_visible && !style_info.blocks_use_dedup) {
                            std::string href;
                            if (is_pure_translation_use(node, href) && !style_info.ids.contains(authored_id)
                                && !any_class_in(attribute(node, "class"), style_info.classes)) {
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
            plan_instancing(targets);
            svg = handle(mutated ? serialize() : bytes);
        }

        void resolve_placements(const Viewport& viewport, const ImprintOptions& options)
        {
            if (active_templates.empty())
                return;
            Matrix root_m = identity;
            if (!svg_root_matrix(root, viewport.width, viewport.height, viewport.scale, options.dpi, root_m)) {
                disable_instancing();
                return;
            }
            struct TemplateGeom {
                double rep_px {0};
                double rep_py {0};
                Matrix parent_m {identity};
                std::vector<ClipBox> clips;
            };
            std::vector<TemplateGeom> geoms(active_templates.size());
            auto compute_ancestors = [&](xmlNode* start_parent, Matrix& m_out, std::vector<ClipBox>& clips_out) {
                std::vector<xmlNode*> chain;
                for (auto* anc = start_parent; anc && anc != root; anc = anc->parent) {
                    if (anc->type != XML_ELEMENT_NODE || !named(anc, "g"))
                        return false;
                    chain.push_back(anc);
                }
                std::reverse(chain.begin(), chain.end());
                m_out = root_m;
                clips_out.clear();
                for (auto* anc : chain) {
                    const auto tr = attribute(anc, "transform");
                    if (!tr.empty()) {
                        Matrix step = identity;
                        if (!parse_svg_transform(tr, step) || !try_multiply(m_out, step, m_out))
                            return false;
                    }
                    if (has_no_ns_attr(anc, "clip-path")) {
                        std::array<double, 4> rect {};
                        if (!validate_clip_rect(anc, ids, rect))
                            return false;
                        auto tx_pt = [&](double x, double y) {
                            return std::pair<double, double> {
                                m_out[0] * x + m_out[2] * y + m_out[4], m_out[1] * x + m_out[3] * y + m_out[5]};
                        };
                        const auto p0 = tx_pt(rect[0], rect[1]);
                        const auto p1 = tx_pt(rect[0] + rect[2], rect[1]);
                        const auto p2 = tx_pt(rect[0] + rect[2], rect[1] + rect[3]);
                        const auto p3 = tx_pt(rect[0], rect[1] + rect[3]);
                        clips_out.push_back(
                            {p0.first, p0.second, p1.first, p1.second, p2.first, p2.second, p3.first, p3.second});
                    }
                }
                return true;
            };
            for (std::size_t i = 0; i < active_templates.size(); ++i) {
                auto& tpl = active_templates[i];
                auto& g = geoms[i];
                if (!compute_ancestors(tpl.rep_node->parent, g.parent_m, g.clips)) {
                    disable_instancing();
                    return;
                }
                g.rep_px = g.parent_m[0] * tpl.rep_ux + g.parent_m[2] * tpl.rep_uy + g.parent_m[4];
                g.rep_py = g.parent_m[1] * tpl.rep_ux + g.parent_m[3] * tpl.rep_uy + g.parent_m[5];
                if (!std::isfinite(g.rep_px) || !std::isfinite(g.rep_py)) {
                    disable_instancing();
                    return;
                }
            }
            resolved_runs.clear();
            resolved_runs.reserve(runs.size());
            for (const auto& run : runs) {
                if (run.planned.empty()) {
                    resolved_runs.push_back({run.target, 0, {}});
                    continue;
                }
                std::vector<UsePlacement> placements;
                placements.reserve(run.planned.size());
                for (const auto& pu : run.planned) {
                    const auto& g = geoms[pu.template_idx];
                    const double px = g.parent_m[0] * pu.ux + g.parent_m[2] * pu.uy + g.parent_m[4];
                    const double py = g.parent_m[1] * pu.ux + g.parent_m[3] * pu.uy + g.parent_m[5];
                    if (!std::isfinite(px) || !std::isfinite(py)) {
                        disable_instancing();
                        return;
                    }
                    const auto dx = px - g.rep_px;
                    const auto dy = py - g.rep_py;
                    auto& tpl = active_templates[pu.template_idx];
                    // Cairo can discard geometry outside its surface before the PDF is assembled.
                    tpl.left = std::max(tpl.left, std::ceil(dx));
                    tpl.right = std::max(tpl.right, std::ceil(-dx));
                    tpl.top = std::max(tpl.top, std::ceil(dy));
                    tpl.bottom = std::max(tpl.bottom, std::ceil(-dy));
                    if (viewport.width + tpl.left + tpl.right > 14400
                        || viewport.height + tpl.top + tpl.bottom > 14400) {
                        disable_instancing();
                        return;
                    }
                    placements.push_back({pu.template_idx, dx, dy, g.clips});
                }
                resolved_runs.push_back({run.target, 0, std::move(placements)});
            }
        }

        RsvgRectangle ink_bounds(const std::string& id, const Viewport& viewport) const
        {
            RsvgRectangle ink {}, logical {};
            GError* error = nullptr;
            const auto ok = rsvg_handle_get_geometry_for_layer(
                svg.get(), id.c_str(), &viewport.rectangle, &ink, &logical, &error);
            success(ok, error);
            return ink;
        }

        void verify(const Viewport& viewport) const
        {
            for (const auto& [id, declared_visible] : visibility_checks) {
                const auto ink = ink_bounds(id, viewport);
                const bool visible = ink.width > 0 && ink.height > 0;
                require(visible == declared_visible, "Authored display must agree with source visibility.",
                    "imprinter-error");
            }
            if (!hidden_owners.empty()) {
                const auto css = materialization_css(hidden_owners);
                GError* error = nullptr;
                const auto ok = rsvg_handle_set_stylesheet(
                    svg.get(), reinterpret_cast<const guint8*>(css.data()), css.size(), &error);
                success(ok, error);
            }
        }

        std::string paint_all(
            const Viewport& viewport, std::vector<RenderedRun>& out_runs, std::vector<std::size_t>& out_template_pages)
        {
            out_runs.clear();
            out_template_pages.clear();
            if (runs.empty())
                return {};
            Output output;
            Surface surface(cairo_pdf_surface_create_for_stream(write, &output, viewport.width, viewport.height),
                cairo_surface_destroy);
            Context context(cairo_create(surface.get()), cairo_destroy);
            std::size_t page_cursor = 0;
            auto render_ids = [&](const std::vector<std::string>& layer_ids, TemplateEntry* tpl = nullptr) {
                cairo_save(context.get());
                if (tpl) {
                    // Keep the original Cairo coordinates when the unclipped ink already fits.
                    const auto ink = ink_bounds("#" + tpl->rep_id, viewport);
                    if (ink.width > 0 && ink.height > 0 && ink.x > 0 && ink.y > 0
                        && ink.x + ink.width < viewport.rectangle.width
                        && ink.y + ink.height < viewport.rectangle.height)
                        tpl->left = tpl->right = tpl->top = tpl->bottom = 0;
                    cairo_pdf_surface_set_size(surface.get(), viewport.width + tpl->left + tpl->right,
                        viewport.height + tpl->top + tpl->bottom);
                    cairo_translate(context.get(), tpl->left, tpl->top);
                }
                cairo_scale(context.get(), viewport.scale, viewport.scale);
                for (const auto& id : layer_ids) {
                    GError* raw_error = nullptr;
                    const auto selector = "#" + id;
                    const auto ok = rsvg_handle_render_layer(
                        svg.get(), context.get(), selector.c_str(), &viewport.rectangle, &raw_error);
                    std::unique_ptr<GError, decltype(&g_error_free)> error(raw_error, g_error_free);
                    if (output.failure)
                        std::rethrow_exception(output.failure);
                    require(ok, error ? error->message : "SVG rendering failed.", "imprinter-error");
                }
                cairo_restore(context.get());
                cairo_show_page(context.get());
                return page_cursor++;
            };
            out_runs.reserve(runs.size());
            for (std::size_t i = 0; i < runs.size(); ++i) {
                const auto& run = runs[i];
                if (!resolved_runs.empty() && !resolved_runs[i].instanced.empty()) {
                    out_runs.push_back(resolved_runs[i]);
                } else {
                    const std::size_t p_idx = render_ids(run.ids);
                    out_runs.push_back({run.target, p_idx, {}});
                }
            }
            if (!active_templates.empty()) {
                out_template_pages.resize(active_templates.size(), 0);
                std::vector<std::size_t> clipped;
                for (std::size_t i = 0; i < active_templates.size(); ++i) {
                    if (active_templates[i].clip_ids.empty())
                        out_template_pages[i] = render_ids({active_templates[i].rep_id}, &active_templates[i]);
                    else
                        clipped.push_back(i);
                }
                if (!clipped.empty()) {
                    std::string css = hidden_owners.empty() ? std::string {} : materialization_css(hidden_owners);
                    std::set<std::string> emitted_clip_ids;
                    for (const std::size_t i : clipped) {
                        for (const auto& cid : active_templates[i].clip_ids) {
                            if (!emitted_clip_ids.insert(cid).second)
                                continue;
                            append_css_id_selector(css, cid);
                            css += " { clip-path: none !important; }\n";
                        }
                    }
                    GError* error = nullptr;
                    const auto ok = rsvg_handle_set_stylesheet(
                        svg.get(), reinterpret_cast<const guint8*>(css.data()), css.size(), &error);
                    success(ok, error);
                    for (const std::size_t i : clipped)
                        out_template_pages[i] = render_ids({active_templates[i].rep_id}, &active_templates[i]);
                }
            }
            for (auto& run : out_runs) {
                for (auto& use : run.instanced) {
                    const auto& tpl = active_templates[use.template_idx];
                    use.dx -= tpl.left;
                    use.dy += tpl.bottom;
                }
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
        std::vector<RenderedRun> resolved_runs;
        std::vector<TemplateEntry> active_templates;

    private:
        Xml document;
        xmlNode* root {};
        std::map<std::string, xmlNode*> ids;
        std::map<xmlNode*, std::string> owners;
        std::set<xmlNode*> hidden_owners;
        std::set<xmlNode*> branches;
        std::vector<std::pair<std::string, bool>> visibility_checks;
        std::set<std::pair<xmlNode*, std::string>> verified_use_templates;
        StyleInfo style_info;
        bool mutated {false};
        std::size_t nodes {0};
        std::size_t synthetic_id {0};

        void disable_instancing()
        {
            active_templates.clear();
            resolved_runs.clear();
            for (auto& run : runs)
                run.planned.clear();
        }

        std::string ensure_node_id(xmlNode* node, bool& ok)
        {
            auto id = attribute(node, "id");
            if (!id.empty())
                return id;
            if (style_info.source_ids_required) {
                ok = false;
                return {};
            }
            do {
                id = "TojiSource" + std::to_string(synthetic_id++);
            } while (ids.contains(id));
            xmlSetProp(node, BAD_CAST "id", BAD_CAST id.c_str());
            ids.emplace(id, node);
            mutated = true;
            return id;
        }

        void plan_instancing(const Targets& targets)
        {
            if (style_info.blocks_use_instancing)
                return;
            auto check_ancestors = [&](xmlNode* start_parent, std::vector<xmlNode*>& clip_ancs) {
                clip_ancs.clear();
                for (auto* anc = start_parent; anc && anc != root; anc = anc->parent) {
                    if (anc->type != XML_ELEMENT_NODE || !named(anc, "g"))
                        return false;
                    if (inline_style_mentions_geometry(attribute(anc, "style")))
                        return false;
                    if (const auto tr = attribute(anc, "transform"); !tr.empty()) {
                        Matrix dummy = identity;
                        if (!parse_svg_transform(tr, dummy))
                            return false;
                    }
                    if (has_no_ns_attr(anc, "clip-path")) {
                        std::array<double, 4> dummy {};
                        if (!validate_clip_rect(anc, ids, dummy))
                            return false;
                        clip_ancs.push_back(anc);
                    }
                }
                std::reverse(clip_ancs.begin(), clip_ancs.end());
                return true;
            };
            std::unordered_map<xmlNode*, bool> ref_ok_cache;
            auto check_ref = [&](const std::string& href) {
                const auto it = ids.find(href.substr(1));
                if (it == ids.end())
                    return false;
                const auto cached = ref_ok_cache.find(it->second);
                if (cached != ref_ok_cache.end())
                    return cached->second;
                std::unordered_set<xmlNode*> visiting;
                const bool ok = !subtree_blocks_instancing(it->second, ids, visiting, 0);
                ref_ok_cache.emplace(it->second, ok);
                return ok;
            };
            std::vector<TemplateEntry> candidates;
            std::map<TemplateKey, std::size_t> key_to_idx;
            std::vector<std::vector<Run::PlannedUse>> run_candidates(runs.size());
            std::function<bool(xmlNode*, bool, std::vector<Run::PlannedUse>&, std::size_t)> flatten
                = [&](xmlNode* node, bool visible, std::vector<Run::PlannedUse>& out, std::size_t depth) -> bool {
                if (depth >= 64)
                    return false;
                if (node->type != XML_ELEMENT_NODE || named(node, "defs") || named(node, "style")
                    || named(node, "title") || named(node, "desc") || named(node, "metadata"))
                    return true;
                if (named(node, "g")) {
                    if (inline_style_mentions_geometry(attribute(node, "style")))
                        return false;
                    for (auto* child = node->children; child; child = child->next)
                        if (!flatten(child, visible, out, depth + 1))
                            return false;
                    return true;
                }
                if (named(node, "use")) {
                    std::string href;
                    double ux = 0.0, uy = 0.0;
                    if (!is_pure_translation_use(node, href, &ux, &uy))
                        return false;
                    const auto uid = attribute(node, "id");
                    if (!uid.empty() && style_info.ids.contains(uid))
                        return false;
                    if (!check_ref(href))
                        return false;
                    std::vector<xmlNode*> clip_ancs;
                    if (!check_ancestors(node->parent, clip_ancs))
                        return false;
                    auto ckey = effective_class_key(attribute(node, "class"), style_info.classes);
                    TemplateKey tkey {node->parent, href, std::move(ckey), visible};
                    auto [it, inserted] = key_to_idx.try_emplace(std::move(tkey), candidates.size());
                    if (inserted) {
                        TemplateEntry entry;
                        entry.rep_node = node;
                        entry.rep_ux = ux;
                        entry.rep_uy = uy;
                        entry.clip_ancestors = std::move(clip_ancs);
                        candidates.push_back(std::move(entry));
                    }
                    ++candidates[it->second].count;
                    out.push_back({it->second, ux, uy});
                    return true;
                }
                return false;
            };
            for (std::size_t i = 0; i < runs.size(); ++i) {
                const auto& run = runs[i];
                if (run.target.empty())
                    continue;
                const bool vis = targets.at(run.target).visible;
                std::vector<Run::PlannedUse> list;
                bool ok = true;
                for (auto* node : run.nodes) {
                    if (!flatten(node, vis, list, 0)) {
                        ok = false;
                        break;
                    }
                }
                if (ok && !list.empty() && list.size() <= 65536)
                    run_candidates[i] = std::move(list);
            }
            // Activate runs only when at least one template is actually reused (>= 2 occurrences).
            std::vector<bool> run_active(runs.size(), false);
            std::vector<bool> template_checked(candidates.size(), false);
            std::vector<bool> template_has_ids(candidates.size(), true);
            for (std::size_t i = 0; i < runs.size(); ++i) {
                if (run_candidates[i].empty())
                    continue;
                bool any_reused = false;
                for (const auto& pu : run_candidates[i]) {
                    if (candidates[pu.template_idx].count >= 2) {
                        any_reused = true;
                        break;
                    }
                }
                if (!any_reused)
                    continue;
                bool ids_ok = true;
                if (style_info.source_ids_required) {
                    for (const auto& pu : run_candidates[i]) {
                        if (!template_checked[pu.template_idx]) {
                            template_checked[pu.template_idx] = true;
                            auto& tpl = candidates[pu.template_idx];
                            bool ok = !attribute(tpl.rep_node, "id").empty();
                            for (auto* anc : tpl.clip_ancestors)
                                if (ok && attribute(anc, "id").empty())
                                    ok = false;
                            template_has_ids[pu.template_idx] = ok;
                        }
                        if (!template_has_ids[pu.template_idx]) {
                            ids_ok = false;
                            break;
                        }
                    }
                }
                if (ids_ok)
                    run_active[i] = true;
            }
            std::unordered_map<std::size_t, std::size_t> remap;
            for (std::size_t i = 0; i < runs.size(); ++i) {
                if (!run_active[i])
                    continue;
                for (auto& pu : run_candidates[i]) {
                    auto [it, fresh] = remap.try_emplace(pu.template_idx, active_templates.size());
                    if (fresh) {
                        auto& src = candidates[pu.template_idx];
                        bool ok = true;
                        src.rep_id = ensure_node_id(src.rep_node, ok);
                        src.clip_ids.reserve(src.clip_ancestors.size());
                        for (auto* anc : src.clip_ancestors)
                            src.clip_ids.push_back(ensure_node_id(anc, ok));
                        require(ok, "Cannot assign synthetic template ID.", "imprinter-error");
                        active_templates.push_back(std::move(src));
                    }
                    pu.template_idx = it->second;
                }
                runs[i].planned = std::move(run_candidates[i]);
            }
        }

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
                    && !has_compositing(attribute(node, "style")),
                "Masks, filters, and group opacity are unsupported.", "imprinter-error");
            if (named(node, "style")) {
                XmlText bytes(xmlNodeGetContent(node), xmlFree);
                if (bytes) {
                    const std::string_view css(reinterpret_cast<const char*>(bytes.get()));
                    require(!has_compositing(css, true), "Compositing CSS is unsupported.", "imprinter-error");
                    analyze_stylesheet(css, style_info);
                }
            }
            const auto id = attribute(node, "id");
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
                bool ok = true;
                auto id = ensure_node_id(node, ok);
                require(ok, "Source paint roots need authored IDs for this stylesheet.", "imprinter-error");
                auto target = owners.contains(node) ? owners.at(node) : "";
                if (runs.empty() || runs.back().target != target) {
                    require(runs.size() < 65536, "Rendered source exceeds its limit.", "limit-exceeded");
                    runs.push_back({{}, {}, target, {}});
                }
                runs.back().ids.push_back(id);
                runs.back().nodes.push_back(node);
            } else {
                require(named(node, "g"), "Selections may split only ordinary groups.", "imprinter-error");
                for (auto child = node->children; child; child = child->next)
                    walk(child);
            }
        }
    };
}

RenderedLayers render(const std::string& bytes, const Targets& targets, const ImprintOptions& options)
{
    Source source(bytes);
    source.prepare(targets, bytes);
    Viewport viewport(source.svg.get(), options);
    source.verify(viewport);
    source.resolve_placements(viewport, options);
    RenderedLayers result;
    result.width = viewport.width;
    result.height = viewport.height;
    result.pdf = source.paint_all(viewport, result.runs, result.template_pages);
    return result;
}
}

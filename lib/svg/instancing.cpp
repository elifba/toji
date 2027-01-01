#include "instancing.hh"
#include "geometry.hh"
#include "processor.hh"
#include <algorithm>
#include <array>
#include <unordered_map>
#include <unordered_set>

namespace toji::imprinter {
namespace {
    using namespace detail;

    bool subtree_blocks_instancing(xmlNode* node, const std::map<std::string, xmlNode*>& ids,
        std::unordered_set<xmlNode*>& visiting, std::size_t depth)
    {
        if (!node || depth >= 64)
            return true;
        if (xmlHasProp(node, BAD_CAST "clip-path") || xmlHasProp(node, BAD_CAST "mask")
            || xmlHasProp(node, BAD_CAST "filter"))
            return true;
        if (inline_style_mentions_geometry(attr(node, "style")))
            return true;
        if (named_node(node, "symbol") || named_node(node, "svg") || named_node(node, "image")
            || named_node(node, "text"))
            return true;
        if (!visiting.insert(node).second)
            return true;
        if (named_node(node, "use")) {
            auto href = attr(node, "href");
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

    struct AncestorInfo {
        bool valid {false};
        bool has_clip {false};
    };

    struct PlanContext {
        xmlNode* root;
        const std::map<std::string, xmlNode*>& ids;
        const StyleInfo& style_info;
        std::unordered_map<xmlNode*, AncestorInfo> ancestor_info;
        std::unordered_map<xmlNode*, bool> ref_ok_cache;
        std::vector<TemplateEntry> candidates;
        std::map<TemplateKey, std::size_t> key_to_idx;

        bool check_ancestors(xmlNode* start_parent, std::vector<xmlNode*>& clip_ancs)
        {
            clip_ancs.clear();
            for (auto* anc = start_parent; anc && anc != root; anc = anc->parent) {
                auto [it, inserted] = ancestor_info.try_emplace(anc);
                if (inserted) {
                    auto& info = it->second;
                    if (anc->type != XML_ELEMENT_NODE || !named_node(anc, "g"))
                        return false;
                    if (inline_style_mentions_geometry(attr(anc, "style")))
                        return false;
                    if (const auto tr = attr(anc, "transform"); !tr.empty()) {
                        Matrix dummy = identity;
                        if (!parse_svg_transform(tr, dummy))
                            return false;
                    }
                    if (has_attr(anc, "clip-path")) {
                        std::array<double, 4> dummy {};
                        if (!validate_clip_rect(anc, ids, dummy))
                            return false;
                        info.has_clip = true;
                    }
                    info.valid = true;
                }
                if (!it->second.valid)
                    return false;
                if (it->second.has_clip)
                    clip_ancs.push_back(anc);
            }
            std::reverse(clip_ancs.begin(), clip_ancs.end());
            return true;
        }

        bool check_ref(const std::string& href)
        {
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
        }

        bool flatten(xmlNode* node, bool visible, std::vector<Run::PlannedUse>& out, std::size_t depth)
        {
            if (depth >= 64)
                return false;
            if (node->type != XML_ELEMENT_NODE || named_node(node, "defs") || named_node(node, "style")
                || named_node(node, "title") || named_node(node, "desc") || named_node(node, "metadata"))
                return true;
            if (named_node(node, "g")) {
                if (inline_style_mentions_geometry(attr(node, "style")))
                    return false;
                for (auto* child = node->children; child; child = child->next)
                    if (!flatten(child, visible, out, depth + 1))
                        return false;
                return true;
            }
            if (named_node(node, "use")) {
                std::string href;
                double ux = 0.0, uy = 0.0;
                if (!is_pure_translation_use(node, href, &ux, &uy))
                    return false;
                const auto uid = attr(node, "id");
                if (!uid.empty() && style_info.ids.contains(uid))
                    return false;
                if (!check_ref(href))
                    return false;
                std::vector<xmlNode*> clip_ancs;
                if (!check_ancestors(node->parent, clip_ancs))
                    return false;
                auto ckey = effective_class_key(attr(node, "class"), style_info.classes);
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
        }
    };

    std::vector<std::vector<Run::PlannedUse>> collect_candidates(
        PlanContext& ctx, const Targets& targets, const std::vector<Run>& runs)
    {
        std::vector<std::vector<Run::PlannedUse>> run_candidates(runs.size());
        for (std::size_t i = 0; i < runs.size(); ++i) {
            const auto& run = runs[i];
            if (run.target.empty())
                continue;
            const bool vis = targets.at(run.target).visible;
            std::vector<Run::PlannedUse> list;
            bool ok = true;
            for (auto* node : run.nodes) {
                if (!ctx.flatten(node, vis, list, 0)) {
                    ok = false;
                    break;
                }
            }
            if (ok && !list.empty() && list.size() <= 65536)
                run_candidates[i] = std::move(list);
        }
        return run_candidates;
    }

    std::vector<bool> select_active_runs(const std::vector<std::vector<Run::PlannedUse>>& run_candidates,
        const std::vector<TemplateEntry>& candidates, bool source_ids_required)
    {
        // Activate runs only when at least one template is actually reused (>= 2 occurrences).
        std::vector<bool> run_active(run_candidates.size(), false);
        std::vector<bool> template_checked(candidates.size(), false);
        std::vector<bool> template_has_ids(candidates.size(), true);
        for (std::size_t i = 0; i < run_candidates.size(); ++i) {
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
            if (source_ids_required) {
                for (const auto& pu : run_candidates[i]) {
                    if (!template_checked[pu.template_idx]) {
                        template_checked[pu.template_idx] = true;
                        const auto& tpl = candidates[pu.template_idx];
                        bool ok = !attr(tpl.rep_node, "id").empty();
                        for (auto* anc : tpl.clip_ancestors)
                            if (ok && attr(anc, "id").empty())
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
        return run_active;
    }

    void assign_active_templates(std::vector<std::vector<Run::PlannedUse>>& run_candidates,
        const std::vector<bool>& run_active, std::vector<TemplateEntry>& candidates, std::vector<Run>& runs,
        std::vector<TemplateEntry>& active_templates, const std::function<std::string(xmlNode*, bool&)>& ensure_node_id)
    {
        std::unordered_map<std::size_t, std::size_t> remap;
        for (std::size_t i = 0; i < run_candidates.size(); ++i) {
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
}

std::string materialization_css(const std::set<xmlNode*>& hidden_owners)
{
    std::string css;
    for (auto* node : hidden_owners) {
        append_css_id_selector(css, attr(node, "id"));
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

bool is_pure_translation_use(xmlNode* node, std::string& href_out, double* x_out, double* y_out)
{
    if (!named_node(node, "use"))
        return false;
    href_out.clear();
    std::string plain_href;
    std::string xlink_href;
    double ux = 0.0, uy = 0.0;
    for (auto* attribute = node->properties; attribute; attribute = attribute->next) {
        if (!attribute->name)
            continue;
        const std::string_view aname(reinterpret_cast<const char*>(attribute->name));
        const bool no_ns = !attribute->ns;
        const bool is_xlink = attribute->ns && attribute->ns->href
            && xmlStrEqual(attribute->ns->href, BAD_CAST "http://www.w3.org/1999/xlink");
        if (aname == "id" && no_ns)
            continue;
        if (aname == "class" && no_ns)
            continue;
        if (aname == "href" && (no_ns || is_xlink)) {
            XmlText val(xmlNodeListGetString(node->doc, attribute->children, 1), xmlFree);
            if (!val)
                return false;
            auto& slot = no_ns ? plain_href : xlink_href;
            slot.assign(reinterpret_cast<const char*>(val.get()));
            if (!slot.starts_with('#') || slot.size() < 2)
                return false;
            continue;
        }
        if ((aname == "x" || aname == "y") && no_ns) {
            XmlText val(xmlNodeListGetString(node->doc, attribute->children, 1), xmlFree);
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

void plan_instancing(xmlNode* root, std::map<std::string, xmlNode*>& ids, const StyleInfo& style_info,
    const Targets& targets, std::vector<Run>& runs, std::vector<TemplateEntry>& active_templates,
    const std::function<std::string(xmlNode*, bool&)>& ensure_node_id)
{
    if (style_info.blocks_use_instancing)
        return;
    PlanContext ctx {root, ids, style_info, {}, {}, {}, {}};
    auto run_candidates = collect_candidates(ctx, targets, runs);
    const auto run_active = select_active_runs(run_candidates, ctx.candidates, style_info.source_ids_required);
    assign_active_templates(run_candidates, run_active, ctx.candidates, runs, active_templates, ensure_node_id);
}
}

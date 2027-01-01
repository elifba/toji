#ifndef TOJI_IMPRINTER_INSTANCING_HH
#define TOJI_IMPRINTER_INSTANCING_HH

#include "css.hh"
#include "render.hh"
#include <cstddef>
#include <functional>
#include <libxml/tree.h>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace toji::imprinter {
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

std::string materialization_css(const std::set<xmlNode*>& hidden_owners);
bool parse_selector(std::string_view expr, std::string_view& id, std::string_view& cls);
bool is_pure_translation_use(xmlNode* node, std::string& href_out, double* x_out = nullptr, double* y_out = nullptr);
void plan_instancing(xmlNode* root, std::map<std::string, xmlNode*>& ids, const StyleInfo& style_info,
    const Targets& targets, std::vector<Run>& runs, std::vector<TemplateEntry>& active_templates,
    const std::function<std::string(xmlNode*, bool&)>& ensure_node_id);
}
#endif

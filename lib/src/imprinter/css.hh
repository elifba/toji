#ifndef TOJI_IMPRINTER_CSS_HH
#define TOJI_IMPRINTER_CSS_HH

#include <string>
#include <string_view>
#include <unordered_set>

namespace toji::imprinter {
struct StyleInfo {
    std::unordered_set<std::string> classes;
    std::unordered_set<std::string> ids;
    bool blocks_use_dedup {false};
    bool blocks_use_instancing {false};
    bool source_ids_required {false};
};

bool is_ascii_space(char c) noexcept;
bool is_ident_start(char c) noexcept;
bool is_ident_char(char c) noexcept;
bool contains_ci(std::string_view haystack, std::string_view needle) noexcept;
std::string_view trim_ascii(std::string_view sv) noexcept;

bool has_compositing(std::string_view css, bool stylesheet = false);
bool inline_style_mentions_geometry(std::string_view style) noexcept;
void analyze_stylesheet(std::string_view css, StyleInfo& info);
void append_css_id_selector(std::string& css, std::string_view id);
std::string effective_class_key(std::string_view class_attr, const std::unordered_set<std::string>& css_classes);
}
#endif

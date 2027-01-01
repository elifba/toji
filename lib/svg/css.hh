#ifndef TOJI_IMPRINTER_CSS_HH
#define TOJI_IMPRINTER_CSS_HH

#include <functional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace toji::imprinter {
struct TransparentStringHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view sv) const noexcept { return std::hash<std::string_view> {}(sv); }
};
using StringSet = std::unordered_set<std::string, TransparentStringHash, std::equal_to<>>;

struct StyleInfo {
    StringSet classes;
    std::unordered_set<std::string> ids;
    bool blocks_use_dedup {false};
    bool blocks_use_instancing {false};
    bool source_ids_required {false};
};

template <class Function> void for_each_class_token(std::string_view class_attr, Function&& visit)
{
    constexpr std::string_view xml_space = " \t\r\n\f";
    std::size_t pos = 0;
    while (pos < class_attr.size()) {
        pos = class_attr.find_first_not_of(xml_space, pos);
        if (pos == class_attr.npos)
            break;
        const auto end = class_attr.find_first_of(xml_space, pos);
        const auto token = class_attr.substr(pos, end == class_attr.npos ? class_attr.size() - pos : end - pos);
        if (!visit(token))
            return;
        if (end == class_attr.npos)
            break;
        pos = end;
    }
}

bool is_ascii_space(char c) noexcept;
bool is_ident_start(char c) noexcept;
bool is_ident_char(char c) noexcept;
bool contains_ci(std::string_view haystack, std::string_view needle) noexcept;
std::string_view trim_ascii(std::string_view sv) noexcept;

bool has_compositing(std::string_view css, bool stylesheet = false);
bool inline_style_mentions_geometry(std::string_view style) noexcept;
void analyze_stylesheet(std::string_view css, StyleInfo& info);
void append_css_id_selector(std::string& css, std::string_view id);
std::string effective_class_key(std::string_view class_attr, const StringSet& css_classes);
}
#endif

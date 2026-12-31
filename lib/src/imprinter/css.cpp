#include "css.hh"
#include "processor.hh"
#include <algorithm>
#include <vector>

namespace toji::imprinter {
using detail::require;

bool is_ascii_space(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

bool is_ident_start(char c) noexcept { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; }

bool is_ident_char(char c) noexcept { return is_ident_start(c) || (c >= '0' && c <= '9') || c == '-'; }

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

std::string_view trim_ascii(std::string_view sv) noexcept
{
    while (!sv.empty() && is_ascii_space(sv.front()))
        sv.remove_prefix(1);
    while (!sv.empty() && is_ascii_space(sv.back()))
        sv.remove_suffix(1);
    return sv;
}

namespace {
    bool is_css_space(char c) noexcept { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'; }

    bool is_css_name(unsigned char c) noexcept
    {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'
            || c >= 128;
    }

    void skip_space_and_comments(std::string_view css, std::size_t& offset)
    {
        while (offset < css.size()) {
            if (is_css_space(css[offset]))
                ++offset;
            else if (css.substr(offset, 2) == "/*") {
                const auto end = css.find("*/", offset + 2);
                require(end != css.npos, "Unterminated CSS comment.", "imprinter-error");
                offset = end + 2;
            } else {
                break;
            }
        }
    }

    char read_css_escape(std::string_view css, std::size_t& offset, bool quoted = false)
    {
        ++offset;
        require(offset < css.size(), "Unsupported CSS escape.", "imprinter-error");
        if (css[offset] == '\n' || css[offset] == '\r' || css[offset] == '\f') {
            require(quoted, "Unsupported CSS escape.", "imprinter-error");
            const auto trailing = css[offset++];
            if (trailing == '\r' && offset < css.size() && css[offset] == '\n')
                ++offset;
            return '\0';
        }
        unsigned int code = 0;
        std::size_t digits = 0;
        constexpr std::string_view hex = "0123456789abcdef";
        while (offset < css.size() && digits < 6) {
            char c = css[offset];
            if (c >= 'A' && c <= 'F')
                c = static_cast<char>(c + ('a' - 'A'));
            const auto value = hex.find(c);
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
        if (offset < css.size() && is_css_space(css[offset])) {
            const auto trailing = css[offset++];
            if (trailing == '\r' && offset < css.size() && css[offset] == '\n')
                ++offset;
        }
        require(code != 0 && code <= 0x10ffff && !(code >= 0xd800 && code <= 0xdfff), "Invalid CSS escaped code point.",
            "imprinter-error");
        return code < 128 ? static_cast<char>(code) : '?';
    }

    void skip_css_string(std::string_view css, std::size_t& offset)
    {
        const char quote = css[offset++];
        while (offset < css.size() && css[offset] != quote) {
            require(css[offset] != '\n' && css[offset] != '\r' && css[offset] != '\f', "Invalid CSS string.",
                "imprinter-error");
            if (css[offset] == '\\')
                read_css_escape(css, offset, true);
            else
                ++offset;
        }
        require(offset < css.size(), "Unterminated CSS string.", "imprinter-error");
        ++offset;
    }
}

bool has_compositing(std::string_view css, bool stylesheet)
{
    std::size_t offset = 0;
    std::string blocks;
    bool declaration = !stylesheet;
    while (offset < css.size()) {
        skip_space_and_comments(css, offset);
        if (offset == css.size())
            break;
        const char c = css[offset];
        if (c == '\'' || c == '"') {
            skip_css_string(css, offset);
            declaration = false;
        } else if (is_css_name(static_cast<unsigned char>(c)) || c == '\\') {
            std::string property;
            do {
                const char token = css[offset] == '\\' ? read_css_escape(css, offset) : css[offset++];
                property += token >= 'A' && token <= 'Z' ? static_cast<char>(token + ('a' - 'A')) : token;
            } while (
                offset < css.size() && (is_css_name(static_cast<unsigned char>(css[offset])) || css[offset] == '\\'));
            skip_space_and_comments(css, offset);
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

bool inline_style_mentions_geometry(std::string_view style) noexcept
{
    if (style.empty())
        return false;
    // Escapes in inline styles are conservatively treated as geometry-affecting.
    if (style.find('\\') != style.npos)
        return true;
    return contains_ci(style, "clip-path") || contains_ci(style, "transform") || contains_ci(style, "display")
        || contains_ci(style, "visibility");
}

void analyze_stylesheet(std::string_view css, StyleInfo& info)
{
    if (css.find('[') != css.npos || css.find('\\') != css.npos || css.find("TojiSource") != css.npos)
        info.source_ids_required = true;
    if (css.find('[') != css.npos || css.find('\\') != css.npos || contains_ci(css, "display")
        || contains_ci(css, "visibility"))
        info.blocks_use_dedup = true;

    std::size_t offset = 0;
    int brace_depth = 0;
    while (offset < css.size()) {
        const char c = css[offset];
        if (c == '/' && offset + 1 < css.size() && css[offset + 1] == '*') {
            const auto end = css.find("*/", offset + 2);
            if (end == css.npos)
                break;
            offset = end + 2;
            continue;
        }
        if (c == '\'' || c == '"') {
            const char quote = c;
            ++offset;
            while (offset < css.size() && css[offset] != quote) {
                if (css[offset] == '\\' && offset + 1 < css.size())
                    offset += 2;
                else
                    ++offset;
            }
            if (offset < css.size())
                ++offset;
            continue;
        }
        if (c == '{') {
            ++brace_depth;
            ++offset;
            continue;
        }
        if (c == '}') {
            if (brace_depth > 0)
                --brace_depth;
            ++offset;
            continue;
        }
        if (brace_depth == 0) {
            if (c == ':' || c == '+' || c == '~') {
                info.blocks_use_dedup = true;
                ++offset;
                continue;
            }
            if (c == '.' || c == '#') {
                ++offset;
                const auto start = offset;
                while (offset < css.size() && is_css_name(static_cast<unsigned char>(css[offset])))
                    ++offset;
                if (offset > start) {
                    if (c == '.')
                        info.classes.emplace(css.substr(start, offset - start));
                    else
                        info.ids.emplace(css.substr(start, offset - start));
                }
                continue;
            }
            if (c == 'u' && css.substr(offset, 3) == "use") {
                const bool left_ok = (offset == 0) || !is_css_name(static_cast<unsigned char>(css[offset - 1]));
                const bool right_ok
                    = (offset + 3 == css.size()) || !is_css_name(static_cast<unsigned char>(css[offset + 3]));
                if (left_ok && right_ok)
                    info.blocks_use_dedup = true;
            }
        }
        ++offset;
    }

    if (info.blocks_use_dedup || contains_ci(css, "clip-path") || contains_ci(css, "transform"))
        info.blocks_use_instancing = true;
}

void append_css_id_selector(std::string& css, std::string_view id)
{
    constexpr char hex[] = "0123456789abcdef";
    css += '#';
    for (const char c : id) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 128) {
            css += c;
            continue;
        }
        css += '\\';
        css += hex[byte / 16];
        css += hex[byte % 16];
        css += ' ';
    }
}

std::string effective_class_key(std::string_view class_attr, const std::unordered_set<std::string>& css_classes)
{
    if (class_attr.empty() || css_classes.empty())
        return {};
    constexpr std::string_view xml_space = " \t\r\n\f";
    std::vector<std::string> matched;
    std::size_t pos = 0;
    while (pos < class_attr.size()) {
        pos = class_attr.find_first_not_of(xml_space, pos);
        if (pos == class_attr.npos)
            break;
        const auto end = class_attr.find_first_of(xml_space, pos);
        const auto token = class_attr.substr(pos, end == class_attr.npos ? class_attr.size() - pos : end - pos);
        std::string tok_str(token);
        if (css_classes.contains(tok_str))
            matched.push_back(std::move(tok_str));
        if (end == class_attr.npos)
            break;
        pos = end;
    }
    if (matched.empty())
        return {};
    std::sort(matched.begin(), matched.end());
    matched.erase(std::unique(matched.begin(), matched.end()), matched.end());
    std::string key;
    for (std::size_t i = 0; i < matched.size(); ++i) {
        if (i > 0)
            key.push_back(' ');
        key += matched[i];
    }
    return key;
}
}

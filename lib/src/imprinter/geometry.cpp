#include "geometry.hh"
#include "css.hh"
#include <charconv>
#include <cmath>
#include <memory>

namespace toji::imprinter {
namespace {
    using XmlText = std::unique_ptr<xmlChar, decltype(xmlFree)>;

    std::string attr(xmlNode* node, const char* name)
    {
        XmlText bytes(xmlGetNoNsProp(node, BAD_CAST name), xmlFree);
        return bytes ? reinterpret_cast<const char*>(bytes.get()) : "";
    }

    bool has_attr(xmlNode* node, const char* name) noexcept
    {
        return xmlHasNsProp(node, BAD_CAST name, nullptr) != nullptr;
    }

    bool named_node(xmlNode* node, const char* name) noexcept { return xmlStrEqual(node->name, BAD_CAST name) != 0; }

    bool parse_clip_url(std::string_view val, std::string& clip_id)
    {
        auto s = trim_ascii(val);
        if (!s.starts_with("url(") || !s.ends_with(')'))
            return false;
        s.remove_prefix(4);
        s.remove_suffix(1);
        s = trim_ascii(s);
        if (s.size() >= 2 && ((s.front() == '\'' && s.back() == '\'') || (s.front() == '"' && s.back() == '"'))) {
            s.remove_prefix(1);
            s.remove_suffix(1);
            s = trim_ascii(s);
        }
        if (s.size() < 2 || s[0] != '#')
            return false;
        clip_id.assign(s.substr(1));
        return true;
    }
}

bool try_multiply(const Matrix& a, const Matrix& b, Matrix& out) noexcept
{
    Matrix result {a[0] * b[0] + a[2] * b[1], a[1] * b[0] + a[3] * b[1], a[0] * b[2] + a[2] * b[3],
        a[1] * b[2] + a[3] * b[3], a[0] * b[4] + a[2] * b[5] + a[4], a[1] * b[4] + a[3] * b[5] + a[5]};
    for (const double n : result)
        if (!std::isfinite(n))
            return false;
    out = result;
    return true;
}

bool parse_double_strict(std::string_view sv, double& out) noexcept
{
    if (sv.empty())
        return false;
    if (sv.front() == '+') {
        sv.remove_prefix(1);
        if (sv.empty())
            return false;
    }
    auto [end, err] = std::from_chars(sv.data(), sv.data() + sv.size(), out);
    return err == std::errc {} && end == sv.data() + sv.size() && std::isfinite(out);
}

bool parse_number_list(std::string_view sv, std::vector<double>& out)
{
    out.clear();
    std::size_t i = 0;
    auto skip_sep = [&] {
        while (i < sv.size() && (is_ascii_space(sv[i]) || sv[i] == ','))
            ++i;
    };
    skip_sep();
    while (i < sv.size()) {
        const auto start = i;
        if (sv[i] == '+' || sv[i] == '-')
            ++i;
        bool digits = false;
        while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
            digits = true;
            ++i;
        }
        if (i < sv.size() && sv[i] == '.') {
            ++i;
            while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
                digits = true;
                ++i;
            }
        }
        if (!digits)
            return false;
        if (i < sv.size() && (sv[i] == 'e' || sv[i] == 'E')) {
            ++i;
            if (i < sv.size() && (sv[i] == '+' || sv[i] == '-'))
                ++i;
            bool exp_digits = false;
            while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
                exp_digits = true;
                ++i;
            }
            if (!exp_digits)
                return false;
        }
        double val = 0;
        if (!parse_double_strict(sv.substr(start, i - start), val))
            return false;
        out.push_back(val);
        skip_sep();
    }
    return true;
}

bool parse_svg_transform(std::string_view sv, Matrix& out)
{
    out = identity;
    std::size_t i = 0;
    auto skip_ws_comma = [&] {
        while (i < sv.size() && (is_ascii_space(sv[i]) || sv[i] == ','))
            ++i;
    };
    std::vector<double> args;
    skip_ws_comma();
    while (i < sv.size()) {
        const auto name_start = i;
        while (i < sv.size() && is_ident_start(sv[i]))
            ++i;
        const auto fn = sv.substr(name_start, i - name_start);
        while (i < sv.size() && is_ascii_space(sv[i]))
            ++i;
        if (i >= sv.size() || sv[i] != '(')
            return false;
        ++i;
        const auto arg_start = i;
        const auto close = sv.find(')', i);
        if (close == sv.npos)
            return false;
        if (!parse_number_list(sv.substr(arg_start, close - arg_start), args))
            return false;
        i = close + 1;
        Matrix step = identity;
        if (fn == "translate") {
            if (args.size() != 1 && args.size() != 2)
                return false;
            step = {1, 0, 0, 1, args[0], args.size() == 2 ? args[1] : 0.0};
        } else if (fn == "scale") {
            if (args.size() != 1 && args.size() != 2)
                return false;
            step = {args[0], 0, 0, args.size() == 2 ? args[1] : args[0], 0, 0};
        } else if (fn == "rotate") {
            if (args.size() != 1 && args.size() != 3)
                return false;
            constexpr double pi = 3.14159265358979323846;
            const double rad = args[0] * (pi / 180.0);
            const double cs = std::cos(rad);
            const double sn = std::sin(rad);
            if (args.size() == 1)
                step = {cs, sn, -sn, cs, 0, 0};
            else {
                const double cx = args[1], cy = args[2];
                step = {cs, sn, -sn, cs, cx - cs * cx + sn * cy, cy - sn * cx - cs * cy};
            }
        } else if (fn == "matrix") {
            if (args.size() != 6)
                return false;
            step = {args[0], args[1], args[2], args[3], args[4], args[5]};
        } else {
            return false;
        }
        if (!try_multiply(out, step, out))
            return false;
        skip_ws_comma();
    }
    const double det = out[0] * out[3] - out[1] * out[2];
    return std::isfinite(det) && det != 0.0;
}

bool svg_root_matrix(
    xmlNode* root, double viewport_width, double viewport_height, double viewport_scale, double dpi, Matrix& out)
{
    if (has_attr(root, "transform") || has_attr(root, "clip-path"))
        return false;
    const auto style = attr(root, "style");
    if (inline_style_mentions_geometry(style))
        return false;
    const auto par = attr(root, "preserveAspectRatio");
    if (!par.empty()) {
        std::string normalized;
        bool in_ws = false;
        for (const char c : trim_ascii(par)) {
            if (is_ascii_space(c)) {
                if (!in_ws) {
                    normalized.push_back(' ');
                    in_ws = true;
                }
            } else {
                normalized.push_back(c);
                in_ws = false;
            }
        }
        if (normalized != "xMidYMid" && normalized != "xMidYMid meet")
            return false;
    }
    const auto vb = attr(root, "viewBox");
    if (!vb.empty()) {
        std::vector<double> nums;
        if (!parse_number_list(vb, nums) || nums.size() != 4 || nums[2] <= 0.0 || nums[3] <= 0.0)
            return false;
        const double vx = nums[0], vy = nums[1], vw = nums[2], vh = nums[3];
        const double s = std::min(viewport_width / vw, viewport_height / vh);
        const double tx = (viewport_width - vw * s) / 2.0 - vx * s;
        const double ty = (viewport_height - vh * s) / 2.0 - vy * s;
        out = {s, 0, 0, s, tx, ty};
        return std::isfinite(s) && s > 0.0 && std::isfinite(tx) && std::isfinite(ty);
    }
    const double s = (dpi / 96.0) * viewport_scale;
    out = {s, 0, 0, s, 0, 0};
    return std::isfinite(s) && s > 0.0;
}

bool validate_clip_rect(xmlNode* ancestor, const std::map<std::string, xmlNode*>& ids, std::array<double, 4>& rect_out)
{
    std::string clip_id;
    if (!parse_clip_url(attr(ancestor, "clip-path"), clip_id))
        return false;
    const auto it = ids.find(clip_id);
    if (it == ids.end() || !named_node(it->second, "clipPath"))
        return false;
    xmlNode* cp = it->second;
    const auto units = attr(cp, "clipPathUnits");
    if (!units.empty() && units != "userSpaceOnUse")
        return false;
    if (has_attr(cp, "transform") || has_attr(cp, "clip-path") || has_attr(cp, "style"))
        return false;
    xmlNode* rect = nullptr;
    for (auto* child = cp->children; child; child = child->next) {
        if (child->type != XML_ELEMENT_NODE)
            continue;
        if (rect != nullptr || !named_node(child, "rect"))
            return false;
        rect = child;
    }
    if (!rect)
        return false;
    if (has_attr(rect, "rx") || has_attr(rect, "ry") || has_attr(rect, "transform") || has_attr(rect, "clip-path")
        || has_attr(rect, "style"))
        return false;
    double x = 0, y = 0, w = 0, h = 0;
    if (const auto xs = attr(rect, "x"); !xs.empty() && !parse_double_strict(trim_ascii(xs), x))
        return false;
    if (const auto ys = attr(rect, "y"); !ys.empty() && !parse_double_strict(trim_ascii(ys), y))
        return false;
    const auto ws = attr(rect, "width");
    const auto hs = attr(rect, "height");
    if (ws.empty() || hs.empty() || !parse_double_strict(trim_ascii(ws), w) || !parse_double_strict(trim_ascii(hs), h)
        || w <= 0.0 || h <= 0.0)
        return false;
    rect_out = {x, y, w, h};
    return true;
}
}

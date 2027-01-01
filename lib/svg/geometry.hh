#ifndef TOJI_IMPRINTER_GEOMETRY_HH
#define TOJI_IMPRINTER_GEOMETRY_HH

#include "imprinter.hh"
#include <array>
#include <libxml/tree.h>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace toji::imprinter {
using XmlText = std::unique_ptr<xmlChar, decltype(xmlFree)>;

inline std::string attr(xmlNode* node, const char* name)
{
    XmlText bytes(xmlGetNoNsProp(node, BAD_CAST name), xmlFree);
    return bytes ? reinterpret_cast<const char*>(bytes.get()) : "";
}

inline bool has_attr(xmlNode* node, const char* name) noexcept
{
    return xmlHasNsProp(node, BAD_CAST name, nullptr) != nullptr;
}

inline bool named_node(xmlNode* node, const char* name) noexcept { return xmlStrEqual(node->name, BAD_CAST name) != 0; }

using Matrix = std::array<double, 6>;
inline constexpr Matrix identity {1, 0, 0, 1, 0, 0};

bool try_multiply(const Matrix& a, const Matrix& b, Matrix& out) noexcept;
bool parse_double_strict(std::string_view sv, double& out) noexcept;
bool parse_number_list(std::string_view sv, std::vector<double>& out);
bool parse_svg_transform(std::string_view sv, Matrix& out);
bool svg_root_matrix(
    xmlNode* root, double viewport_width, double viewport_height, double viewport_scale, double dpi, Matrix& out);
bool validate_clip_rect(xmlNode* ancestor, const std::map<std::string, xmlNode*>& ids, std::array<double, 4>& rect_out);
}
#endif

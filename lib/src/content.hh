#ifndef TOJI_CONTENT_HH
#define TOJI_CONTENT_HH
#include "contract.hh"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <qpdf/QPDFTokenizer.hh>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace toji::detail {
enum class OpKind : std::uint8_t {
    other,
    inline_image,
    q,
    Q,
    cm,
    w,
    G,
    RG,
    g,
    rg,
    gs,
    m,
    l,
    c,
    v,
    y,
    h,
    re,
    S,
    s,
    f,
    f_star,
    B,
    B_star,
    b,
    b_star,
    n,
    W,
    W_star,
    Do,
    BMC,
    BDC,
    EMC,
    BT,
    ET,
};
inline constexpr bool is_path_kind(OpKind kind) noexcept { return kind >= OpKind::m && kind <= OpKind::re; }
inline constexpr bool is_paint_kind(OpKind kind) noexcept { return kind >= OpKind::S && kind <= OpKind::b_star; }
inline constexpr std::uint8_t path_arity(OpKind kind) noexcept
{
    switch (kind) {
    case OpKind::m:
    case OpKind::l:
        return 2;
    case OpKind::c:
        return 6;
    case OpKind::v:
    case OpKind::y:
    case OpKind::re:
        return 4;
    default:
        return 0;
    }
}
struct Operand {
    std::uint32_t off {};
    std::uint32_t len_meta {};
    static constexpr Operand make(
        std::uint32_t off, std::uint32_t len, QPDFTokenizer::token_type_e type, bool decoded = false) noexcept
    {
        return {off, (len & 0x03ffffffU) | (decoded ? 0x04000000U : 0U) | (static_cast<std::uint32_t>(type) << 27U)};
    }
    [[nodiscard]] constexpr QPDFTokenizer::token_type_e type() const noexcept
    {
        return static_cast<QPDFTokenizer::token_type_e>(len_meta >> 27U);
    }
    [[nodiscard]] constexpr std::uint32_t len() const noexcept { return len_meta & 0x03ffffffU; }
    [[nodiscard]] constexpr bool has_decoded() const noexcept { return (len_meta & 0x04000000U) != 0U; }
};
struct Operation {
    std::uint32_t op_begin {};
    std::uint32_t begin {};
    std::uint32_t end {};
    std::uint32_t match_end {};
    std::int32_t scope_idx {-1};
    std::uint16_t op_count {};
    std::uint8_t op_len {};
    OpKind kind {OpKind::other};
};
struct PaintScope {
    double width {0};
    std::array<double, 3> stroke {};
    std::array<double, 3> fill {};
    std::uint8_t stroke_count {0};
    std::uint8_t fill_count {0};
    bool closed_plain {false};
    bool closed_implicit {false};
};
struct Content {
    Content() = default;
    Content(const Content&) = delete;
    Content& operator=(const Content&) = delete;
    Content(Content&&) = default;
    Content& operator=(Content&&) = default;
    // Operations, operands, names, and scopes borrow these stable allocations, including after a move.
    std::unique_ptr<std::string> bytes;
    std::vector<Operation> operations;
    std::vector<Operand> operands;
    std::vector<PaintScope> scopes;
    std::unordered_map<std::uint32_t, std::string> decoded_names;
    std::unordered_map<std::uint32_t, std::uint32_t> long_op_lens;
    std::size_t decoded_name_bytes {0};
};
inline std::string_view operand_raw(const Content& content, const Operand& token) noexcept
{
    return {content.bytes->data() + token.off, token.len()};
}
inline std::string_view operand_name_at(const Content& content, std::uint32_t operand_idx)
{
    const auto& token = content.operands[operand_idx];
    if (!token.has_decoded())
        return operand_raw(content, token);
    return content.decoded_names.at(operand_idx);
}
inline std::string_view op_view(const Content& content, const Operation& op)
{
    if (op.kind == OpKind::inline_image)
        return "inline-image";
    const std::uint32_t len = op.op_len < 255
        ? op.op_len
        : content.long_op_lens.at(static_cast<std::uint32_t>(&op - content.operations.data()));
    return std::string_view(*content.bytes).substr(op.end - len, len);
}
std::string_view operand_name(const Content&, const Operation&, std::size_t);
std::string name(const Content&, const Operation&, std::size_t);
double operand(const Content&, const Operation&, std::size_t);
void count(const Content&, const Operation&, std::size_t);
Content tokenize(std::string);
OpKind classify_op(std::string_view) noexcept;
bool path_op(std::string_view) noexcept;
bool paint_op(std::string_view) noexcept;
bool empty_move(const std::vector<Operation>&, std::size_t, std::size_t) noexcept;
std::string path_geometry(const Content&, std::size_t, std::size_t);
std::uint64_t path_geometry_hash(const Content&, std::size_t, std::size_t);
std::string geometry(const Content&, std::size_t, std::size_t, const Matrix&);
}
#endif

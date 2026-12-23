#include "content.hh"
#include <array>
#include <charconv>
#include <cmath>
#include <qpdf/BufferInputSource.hh>

namespace toji::detail {
namespace {
    using Token = QPDFTokenizer::Token;
    constexpr std::uint8_t cls_space = 1;
    constexpr std::uint8_t cls_digit = 2;
    constexpr std::uint8_t cls_delim = 4;
    constexpr std::uint8_t cls_fallback = 8;
    constexpr std::array<std::uint8_t, 256> make_char_classes() noexcept
    {
        std::array<std::uint8_t, 256> table {};
        for (unsigned char c : {'\0', '\t', '\n', '\f', '\r', ' '})
            table[c] = cls_space | cls_delim;
        for (unsigned char c = '0'; c <= '9'; ++c)
            table[c] = cls_digit;
        for (unsigned char c : {'/', '%', '[', ']'})
            table[c] = cls_delim;
        for (unsigned char c : {'(', ')', '<', '>', '{', '}', '#'})
            table[c] = cls_fallback | cls_delim;
        return table;
    }
    constexpr auto char_classes = make_char_classes();
    inline bool classify_fast_op(std::string_view raw, OpKind& kind) noexcept
    {
        switch (raw.size()) {
        case 1:
            switch (raw[0]) {
            case 'q':
                kind = OpKind::q;
                return true;
            case 'Q':
                kind = OpKind::Q;
                return true;
            case 'w':
                kind = OpKind::w;
                return true;
            case 'G':
                kind = OpKind::G;
                return true;
            case 'g':
                kind = OpKind::g;
                return true;
            case 'm':
                kind = OpKind::m;
                return true;
            case 'l':
                kind = OpKind::l;
                return true;
            case 'c':
                kind = OpKind::c;
                return true;
            case 'v':
                kind = OpKind::v;
                return true;
            case 'y':
                kind = OpKind::y;
                return true;
            case 'h':
                kind = OpKind::h;
                return true;
            case 'S':
                kind = OpKind::S;
                return true;
            case 's':
                kind = OpKind::s;
                return true;
            case 'f':
                kind = OpKind::f;
                return true;
            case 'B':
                kind = OpKind::B;
                return true;
            case 'b':
                kind = OpKind::b;
                return true;
            case 'n':
                kind = OpKind::n;
                return true;
            case 'W':
                kind = OpKind::W;
                return true;
            case 'J':
            case 'j':
            case 'M':
            case 'd':
                kind = OpKind::other;
                return true;
            default:
                return false;
            }
        case 2:
            if (raw == "cm") {
                kind = OpKind::cm;
                return true;
            }
            if (raw == "RG") {
                kind = OpKind::RG;
                return true;
            }
            if (raw == "rg") {
                kind = OpKind::rg;
                return true;
            }
            if (raw == "gs") {
                kind = OpKind::gs;
                return true;
            }
            if (raw == "re") {
                kind = OpKind::re;
                return true;
            }
            if (raw == "f*") {
                kind = OpKind::f_star;
                return true;
            }
            if (raw == "B*") {
                kind = OpKind::B_star;
                return true;
            }
            if (raw == "b*") {
                kind = OpKind::b_star;
                return true;
            }
            if (raw == "W*") {
                kind = OpKind::W_star;
                return true;
            }
            if (raw == "Do") {
                kind = OpKind::Do;
                return true;
            }
            if (raw == "BT") {
                kind = OpKind::BT;
                return true;
            }
            if (raw == "ET") {
                kind = OpKind::ET;
                return true;
            }
            return false;
        case 3:
            if (raw == "BMC") {
                kind = OpKind::BMC;
                return true;
            }
            if (raw == "BDC") {
                kind = OpKind::BDC;
                return true;
            }
            if (raw == "EMC") {
                kind = OpKind::EMC;
                return true;
            }
            return false;
        default:
            return false;
        }
    }
    inline void hash_combine(std::uint64_t& seed, std::uint64_t value) noexcept
    {
        value ^= seed + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U);
        seed ^= value;
    }
    void hash_number(std::uint64_t& h, std::string_view raw)
    {
        bool negative = raw.starts_with('-');
        if (negative || raw.starts_with('+'))
            raw.remove_prefix(1);
        auto point = raw.find('.');
        auto integer = raw.substr(0, point);
        auto fraction = point == raw.npos ? std::string_view {} : raw.substr(point + 1);
        auto first = integer.find_first_not_of('0');
        integer.remove_prefix(first == integer.npos ? integer.size() : first);
        auto last = fraction.find_last_not_of('0');
        fraction = fraction.substr(0, last == fraction.npos ? 0 : last + 1);
        std::uint64_t local = 14695981039346656037ULL;
        auto mix = [&](unsigned char ch) noexcept {
            local ^= ch;
            local *= 1099511628211ULL;
        };
        if (negative && (!integer.empty() || !fraction.empty()))
            mix('-');
        if (integer.empty())
            mix('0');
        else
            for (char ch : integer)
                mix(static_cast<unsigned char>(ch));
        if (!fraction.empty()) {
            mix('.');
            for (char ch : fraction)
                mix(static_cast<unsigned char>(ch));
        }
        mix(' ');
        hash_combine(h, local);
    }
    void hash_op(std::uint64_t& h, const Content& content, const Operation& op)
    {
        for (std::uint16_t j = 0; j < op.op_count; ++j) {
            const auto& token = content.operands[op.op_begin + j];
            const auto raw = operand_raw(content, token);
            if (token.type() == QPDFTokenizer::tt_integer || token.type() == QPDFTokenizer::tt_real)
                hash_number(h, raw);
            else {
                std::uint64_t local = 14695981039346656037ULL;
                for (char ch : raw) {
                    local ^= static_cast<unsigned char>(ch);
                    local *= 1099511628211ULL;
                }
                hash_combine(h, local);
            }
        }
        hash_combine(h, 0xff00U | static_cast<std::uint64_t>(op.kind));
    }
    bool try_operand(const Content& content, const Operand& token, double& result) noexcept
    {
        if (token.type() != QPDFTokenizer::tt_integer && token.type() != QPDFTokenizer::tt_real)
            return false;
        auto raw = operand_raw(content, token);
        if (raw.starts_with('+')) {
            raw.remove_prefix(1);
            if (raw.starts_with('-'))
                return false;
        }
        auto [end, error] = std::from_chars(raw.data(), raw.data() + raw.size(), result, std::chars_format::fixed);
        return error == std::errc {} && end == raw.data() + raw.size() && std::isfinite(result);
    }
    bool valid_finite_decimal(const Content& content, const Operand& token, bool fast_scanned) noexcept
    {
        const auto type = token.type();
        if (type != QPDFTokenizer::tt_integer && type != QPDFTokenizer::tt_real)
            return false;
        if (fast_scanned && token.len() <= 300)
            return true;
        auto raw = operand_raw(content, token);
        if (raw.empty())
            return false;
        std::size_t idx = 0;
        if (raw[idx] == '+' || raw[idx] == '-') {
            ++idx;
            if (idx == raw.size())
                return false;
        }
        std::size_t int_nonzero = 0;
        bool saw_digit = false;
        while (idx < raw.size() && char_classes[static_cast<unsigned char>(raw[idx])] == cls_digit) {
            saw_digit = true;
            if (int_nonzero > 0 || raw[idx] != '0')
                ++int_nonzero;
            ++idx;
        }
        if (idx < raw.size() && raw[idx] == '.') {
            ++idx;
            while (idx < raw.size() && char_classes[static_cast<unsigned char>(raw[idx])] == cls_digit) {
                saw_digit = true;
                ++idx;
            }
        }
        if (!saw_digit || idx != raw.size())
            return false;
        if (int_nonzero <= 300)
            return true;
        double ignored = 0;
        return try_operand(content, token, ignored);
    }
    void append_number(std::string& output, std::string_view raw)
    {
        bool negative = raw.starts_with('-');
        if (negative || raw.starts_with('+'))
            raw.remove_prefix(1);
        auto point = raw.find('.');
        auto integer = raw.substr(0, point);
        auto fraction = point == raw.npos ? std::string_view {} : raw.substr(point + 1);
        auto first = integer.find_first_not_of('0');
        integer.remove_prefix(first == integer.npos ? integer.size() : first);
        auto last = fraction.find_last_not_of('0');
        fraction = fraction.substr(0, last == fraction.npos ? 0 : last + 1);
        if (negative && (!integer.empty() || !fraction.empty()))
            output += '-';
        output.append(integer.empty() ? "0" : integer);
        if (!fraction.empty()) {
            output += '.';
            output.append(fraction);
        }
    }
}

OpKind classify_op(std::string_view raw) noexcept
{
    OpKind kind = OpKind::other;
    if (classify_fast_op(raw, kind))
        return kind;
    return OpKind::other;
}

class Tokens {
public:
    explicit Tokens(std::string bytes)
    {
        content.bytes = std::make_unique<std::string>(std::move(bytes));
        data = *content.bytes;
        content.operations.reserve(data.size() / 24 + 8);
        content.operands.reserve(data.size() / 5 + 8);
    }
    Content content;
    void reset()
    {
        content.operations.clear();
        content.operands.clear();
        content.scopes.clear();
        content.decoded_names.clear();
        content.long_op_lens.clear();
        content.decoded_name_bytes = 0;
        begin = 0;
        first = 0;
        nesting.clear();
    }
    void handleToken(const Token& token, std::size_t start, std::size_t end)
    {
        auto type = token.getType();
        if (type == QPDFTokenizer::tt_name) {
            auto raw = data.substr(start, end - start);
            const auto& decoded = token.getValue();
            if (decoded == raw)
                append_operand(type, start, end, false, {});
            else
                append_operand(type, start, end, true, decoded);
            return;
        }
        OpKind kind = OpKind::other;
        if (type == QPDFTokenizer::tt_word && nesting.empty())
            kind = classify_op(data.substr(start, end - start));
        append(type, start, end, kind);
    }
    bool scan()
    {
        const char* const base = data.data();
        const std::size_t size = data.size();
        auto& ops = content.operations;
        auto& operands = content.operands;
        std::size_t position = 0;
        while (position < size) {
            const auto c = static_cast<unsigned char>(base[position]);
            const auto cls = char_classes[c];
            if (cls & cls_space) {
                ++position;
                continue;
            }
            if (cls & cls_fallback)
                return false;
            if (c == '%') {
                while (position < size && base[position] != '\r' && base[position] != '\n')
                    ++position;
                continue;
            }
            const auto start = position++;
            if (c == '[' || c == ']') {
                append(c == '[' ? QPDFTokenizer::tt_array_open : QPDFTokenizer::tt_array_close, start, position,
                    OpKind::other);
                continue;
            }
            if (c == '/') {
                while (position < size) {
                    const auto next_cls = char_classes[static_cast<unsigned char>(base[position])];
                    if (next_cls & cls_delim) {
                        if (next_cls & cls_fallback)
                            return false;
                        break;
                    }
                    ++position;
                }
                if (nesting.empty()) {
                    if (operands.size() == first)
                        begin = start;
                    require(operands.size() - first < 50000, "Content operands exceed 50000.", "limit-exceeded");
                    operands.push_back(Operand::make(static_cast<std::uint32_t>(start),
                        static_cast<std::uint32_t>(position - start), QPDFTokenizer::tt_name));
                } else {
                    append_operand(QPDFTokenizer::tt_name, start, position, false, {});
                }
                continue;
            }
            if ((cls & cls_digit) || c == '-' || c == '+' || c == '.') {
                std::size_t n = start;
                if (c == '+' || c == '-')
                    ++n;
                const auto int_start = n;
                while (n < size && char_classes[static_cast<unsigned char>(base[n])] == cls_digit)
                    ++n;
                auto digits = n - int_start;
                auto type = QPDFTokenizer::tt_integer;
                if (n < size && base[n] == '.') {
                    type = QPDFTokenizer::tt_real;
                    const auto frac_start = ++n;
                    while (n < size && char_classes[static_cast<unsigned char>(base[n])] == cls_digit)
                        ++n;
                    digits += n - frac_start;
                }
                if (digits > 0) {
                    if (n == size) {
                        position = n;
                    } else {
                        const auto next_cls = char_classes[static_cast<unsigned char>(base[n])];
                        if (next_cls & cls_delim) {
                            if (next_cls & cls_fallback)
                                return false;
                            position = n;
                        } else {
                            return false;
                        }
                    }
                    if (operands.size() == first)
                        begin = start;
                    require(operands.size() - first < 50000, "Content operands exceed 50000.", "limit-exceeded");
                    operands.push_back(Operand::make(
                        static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(position - start), type));
                    continue;
                }
                return false;
            }
            while (position < size) {
                const auto next_cls = char_classes[static_cast<unsigned char>(base[position])];
                if (next_cls & cls_delim) {
                    if (next_cls & cls_fallback)
                        return false;
                    break;
                }
                ++position;
            }
            const auto len = position - start;
            const auto raw = data.substr(start, len);
            OpKind kind = OpKind::other;
            if (!classify_fast_op(raw, kind))
                return false;
            if (nesting.empty()) {
                if (operands.size() == first)
                    begin = start;
                require(ops.size() < 1000000, "Content operations exceed 1000000.", "limit-exceeded");
                const auto op_count = static_cast<std::uint16_t>(operands.size() - first);
                ops.push_back({static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(begin),
                    static_cast<std::uint32_t>(position), 0, -1, op_count, static_cast<std::uint8_t>(len), kind});
                first = operands.size();
            } else {
                append(QPDFTokenizer::tt_word, start, position, kind);
            }
        }
        return true;
    }
    void append_operand(QPDFTokenizer::token_type_e type, std::size_t start, std::size_t end, bool has_decoded,
        std::string_view decoded)
    {
        if (content.operands.size() == first)
            begin = start;
        require(content.operands.size() - first < 50000, "Content operands exceed 50000.", "limit-exceeded");
        const auto idx = static_cast<std::uint32_t>(content.operands.size());
        if (has_decoded) {
            auto [it, inserted] = content.decoded_names.emplace(idx, std::string(decoded));
            if (inserted)
                content.decoded_name_bytes
                    += sizeof(std::uint32_t) + sizeof(std::string) + it->second.capacity() + sizeof(void*) * 2;
        }
        content.operands.push_back(Operand::make(
            static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(end - start), type, has_decoded));
    }
    void append(QPDFTokenizer::token_type_e type, std::size_t start, std::size_t end, OpKind kind)
    {
        require(type != QPDFTokenizer::tt_bad, "Invalid content token.", "pdf-syntax");
        if (type == QPDFTokenizer::tt_eof || type == QPDFTokenizer::tt_space || type == QPDFTokenizer::tt_comment)
            return;
        if (content.operands.size() == first)
            begin = start;
        if (type == QPDFTokenizer::tt_inline_image) {
            require(content.operands.size() == first && nesting.empty(), "Malformed inline image.", "pdf-syntax");
            require(content.operations.size() < 1000000, "Content operations exceed 1000000.", "limit-exceeded");
            content.operations.push_back({static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(start),
                static_cast<std::uint32_t>(end), 0, -1, 0, 0, OpKind::inline_image});
            return;
        }
        if (type == QPDFTokenizer::tt_array_open || type == QPDFTokenizer::tt_dict_open) {
            require(nesting.size() < 32, "Operand nesting exceeds 32.", "limit-exceeded");
            nesting.push_back(type);
        } else if (type == QPDFTokenizer::tt_array_close || type == QPDFTokenizer::tt_dict_close) {
            require(!nesting.empty()
                    && ((type == QPDFTokenizer::tt_array_close && nesting.back() == QPDFTokenizer::tt_array_open)
                        || (type == QPDFTokenizer::tt_dict_close && nesting.back() == QPDFTokenizer::tt_dict_open)),
                "Unbalanced content operand.", "pdf-syntax");
            nesting.pop_back();
        }
        if (type == QPDFTokenizer::tt_word && nesting.empty()) {
            require(content.operations.size() < 1000000, "Content operations exceed 1000000.", "limit-exceeded");
            const auto op_count = static_cast<std::uint16_t>(content.operands.size() - first);
            const auto raw_len = static_cast<std::uint32_t>(end - start);
            std::uint8_t op_len = raw_len < 255 ? static_cast<std::uint8_t>(raw_len) : std::uint8_t {255};
            if (op_len == 255)
                content.long_op_lens.emplace(static_cast<std::uint32_t>(content.operations.size()), raw_len);
            content.operations.push_back({static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(begin),
                static_cast<std::uint32_t>(end), 0, -1, op_count, op_len, kind});
            first = content.operands.size();
        } else {
            append_operand(type, start, end, false, {});
        }
    }
    void handleEOF()
    {
        require(content.operands.size() == first && nesting.empty(), "Trailing content operands.", "pdf-syntax");
        if (content.operands.capacity() > 64 && content.operands.capacity() > content.operands.size() * 3 / 2)
            content.operands.shrink_to_fit();
        if (content.operations.capacity() > 64 && content.operations.capacity() > content.operations.size() * 3 / 2)
            content.operations.shrink_to_fit();
    }

private:
    std::string_view data;
    std::size_t begin {0}, first {0};
    std::vector<QPDFTokenizer::token_type_e> nesting;
};
std::string_view operand_name(const Content& content, const Operation& op, std::size_t i)
{
    require(i < op.op_count && content.operands[op.op_begin + i].type() == QPDFTokenizer::tt_name,
        "Expected a PDF name.", "pdf-syntax");
    return operand_name_at(content, static_cast<std::uint32_t>(op.op_begin + i));
}
std::string name(const Content& content, const Operation& op, std::size_t i)
{
    return std::string(operand_name(content, op, i));
}
double operand(const Content& content, const Operation& op, std::size_t i)
{
    require(i < op.op_count, "Expected a PDF number.", "pdf-syntax");
    const auto& token = content.operands[op.op_begin + i];
    require(token.type() == QPDFTokenizer::tt_integer || token.type() == QPDFTokenizer::tt_real,
        "Expected a PDF number.", "pdf-syntax");
    return pdf_number(operand_raw(content, token));
}
void count(const Content& content, const Operation& op, std::size_t n)
{
    if (op.op_count != n) [[unlikely]]
        fail("Invalid operand count for " + std::string(op_view(content, op)), "pdf-syntax");
}
Content tokenize(std::string data)
{
    Tokens tokens(std::move(data));
    const bool fast_scanned = tokens.scan();
    if (!fast_scanned) {
        tokens.reset();
        Buffer buffer(*tokens.content.bytes);
        BufferInputSource input("Toji content", &buffer);
        QPDFTokenizer tokenizer;
        tokenizer.allowEOF();
        while (true) {
            auto token = tokenizer.readToken(input, "", true);
            if (token.getType() == QPDFTokenizer::tt_eof)
                break;
            tokens.handleToken(
                token, static_cast<std::size_t>(input.getLastOffset()), static_cast<std::size_t>(input.tell()));
            if (token.isWord("ID")) {
                char space {};
                input.read(&space, 1);
                tokenizer.expectInlineImage(input);
            }
        }
    }
    tokens.handleEOF();
    auto& content = tokens.content;
    auto& ops = content.operations;
    const auto& operands = content.operands;
    std::vector<std::uint32_t> marked;
    std::vector<std::uint32_t> figure_bdcs;
    for (std::uint32_t i = 0; i < ops.size(); ++i) {
        const auto& op = ops[i];
        switch (op.kind) {
        case OpKind::BMC:
            count(content, op, 1);
            operand_name(content, op, 0);
            require(marked.size() < 64, "Marked content exceeds depth 64.", "limit-exceeded");
            marked.push_back(i);
            break;
        case OpKind::BDC:
            require(op.op_count >= 2, "Invalid operand count for BDC", "pdf-syntax");
            operand_name(content, op, 0);
            if (operands[op.op_begin + 1].type() == QPDFTokenizer::tt_name) {
                count(content, op, 2);
                if (operand_name_at(content, op.op_begin) == "/Figure")
                    figure_bdcs.push_back(i);
            } else {
                require(operands[op.op_begin + 1].type() == QPDFTokenizer::tt_dict_open, "Invalid BDC properties.",
                    "pdf-syntax");
                std::size_t depth = 0;
                for (std::uint16_t j = 1; j < op.op_count; ++j) {
                    const auto type = operands[op.op_begin + j].type();
                    if (type == QPDFTokenizer::tt_dict_open)
                        ++depth;
                    else if (type == QPDFTokenizer::tt_dict_close) {
                        require(depth > 0, "Invalid BDC properties.", "pdf-syntax");
                        --depth;
                        require(depth > 0 || j + 1 == op.op_count, "Invalid operand count for BDC", "pdf-syntax");
                    }
                }
                require(depth == 0, "Invalid BDC properties.", "pdf-syntax");
            }
            require(marked.size() < 64, "Marked content exceeds depth 64.", "limit-exceeded");
            marked.push_back(i);
            break;
        case OpKind::EMC:
            count(content, op, 0);
            require(!marked.empty(), "Marked content underflow.", "pdf-syntax");
            ops[marked.back()].match_end = i;
            marked.pop_back();
            break;
        default:
            break;
        }
    }
    require(marked.empty(), "Unclosed marked content.", "pdf-syntax");
    // Pre-analyze valid paint scopes once per immutable stream so repeated Form invocations skip re-parsing.
    content.scopes.reserve(figure_bdcs.size());
    for (std::uint32_t begin : figure_bdcs) {
        const auto end = ops[begin].match_end;
        if (end < begin + 9)
            continue;
        if (ops[begin + 1].kind != OpKind::q || ops[begin + 1].op_count != 0 || ops[begin + 2].kind != OpKind::w
            || ops[begin + 2].op_count != 1 || (ops[begin + 3].kind != OpKind::G && ops[begin + 3].kind != OpKind::RG)
            || (ops[begin + 4].kind != OpKind::g && ops[begin + 4].kind != OpKind::rg)
            || ops[begin + 5].kind != OpKind::gs || ops[begin + 5].op_count != 1
            || operands[ops[begin + 5].op_begin].type() != QPDFTokenizer::tt_name || !is_paint_kind(ops[end - 2].kind)
            || ops[end - 2].op_count != 0 || ops[end - 1].kind != OpKind::Q || ops[end - 1].op_count != 0
            || ops[end].op_count != 0)
            continue;
        const std::uint8_t stroke_n = ops[begin + 3].kind == OpKind::G ? 1 : 3;
        const std::uint8_t fill_n = ops[begin + 4].kind == OpKind::g ? 1 : 3;
        if (ops[begin + 3].op_count != stroke_n || ops[begin + 4].op_count != fill_n)
            continue;
        PaintScope scope;
        bool ok = try_operand(content, operands[ops[begin + 2].op_begin], scope.width);
        scope.stroke_count = stroke_n;
        for (std::uint8_t j = 0; ok && j < stroke_n; ++j)
            ok = try_operand(content, operands[ops[begin + 3].op_begin + j], scope.stroke[j]);
        scope.fill_count = fill_n;
        for (std::uint8_t j = 0; ok && j < fill_n; ++j)
            ok = try_operand(content, operands[ops[begin + 4].op_begin + j], scope.fill[j]);
        if (!ok)
            continue;
        bool has_subpath = false;
        bool all_prev_closed = true;
        bool last_closed = false;
        for (std::uint32_t i = begin + 6; i < end - 2; ++i) {
            const auto& op = ops[i];
            if (!is_path_kind(op.kind)) {
                ok = false;
                break;
            }
            const auto n = path_arity(op.kind);
            if (op.op_count != n) {
                ok = false;
                break;
            }
            for (std::uint8_t j = 0; j < n; ++j) {
                if (!valid_finite_decimal(content, operands[op.op_begin + j], fast_scanned)) {
                    ok = false;
                    break;
                }
            }
            if (!ok)
                break;
            if (empty_move(ops, i, end - 2))
                continue;
            if (op.kind == OpKind::m || op.kind == OpKind::re) {
                if (has_subpath && !last_closed)
                    all_prev_closed = false;
                has_subpath = true;
                last_closed = (op.kind == OpKind::re);
            } else {
                if (!has_subpath) {
                    ok = false;
                    break;
                }
                last_closed = (op.kind == OpKind::h);
            }
        }
        if (!ok || !has_subpath)
            continue;
        scope.closed_plain = all_prev_closed && last_closed;
        scope.closed_implicit = all_prev_closed && (last_closed || ops[end - 3].kind != OpKind::m);
        ops[begin].scope_idx = static_cast<std::int32_t>(content.scopes.size());
        content.scopes.push_back(scope);
    }
    return std::move(content);
}
bool path_op(std::string_view op) noexcept { return is_path_kind(classify_op(op)); }
bool paint_op(std::string_view op) noexcept { return is_paint_kind(classify_op(op)); }
bool empty_move(const std::vector<Operation>& ops, std::size_t index, std::size_t end) noexcept
{
    return ops[index].kind == OpKind::m
        && (index + 1 == end || ops[index + 1].kind == OpKind::m || ops[index + 1].kind == OpKind::re);
}
std::uint64_t path_geometry_hash(const Content& content, std::size_t start, std::size_t end)
{
    std::uint64_t hash = 0;
    const auto& ops = content.operations;
    for (std::size_t i = start; i < end; ++i) {
        if (!is_path_kind(ops[i].kind) || empty_move(ops, i, end))
            continue;
        hash_op(hash, content, ops[i]);
    }
    return hash;
}
std::string path_geometry(const Content& content, std::size_t start, std::size_t end)
{
    std::string result;
    const auto& ops = content.operations;
    for (std::size_t i = start; i < end; ++i) {
        if (!is_path_kind(ops[i].kind) || empty_move(ops, i, end))
            continue;
        for (std::uint16_t j = 0; j < ops[i].op_count; ++j) {
            const auto& token = content.operands[ops[i].op_begin + j];
            const auto raw = operand_raw(content, token);
            if (token.type() == QPDFTokenizer::tt_integer || token.type() == QPDFTokenizer::tt_real)
                append_number(result, raw);
            else
                result += raw;
            result += ' ';
        }
        result += op_view(content, ops[i]);
        result += ' ';
    }
    return result;
}
std::string geometry(const Content& content, std::size_t start, std::size_t end, const Matrix& matrix)
{
    std::string result;
    for (auto n : matrix) {
        append_number(result, decimal(n));
        result += ' ';
    }
    result += path_geometry(content, start, end);
    return result;
}
}

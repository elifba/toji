#include "json.hh"
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>
#include <unordered_set>

namespace toji {
namespace {
    const Json& null_value() noexcept
    {
        static const Json instance;
        return instance;
    }

    void append_utf8(std::string& out, std::uint32_t cp)
    {
        if (cp < 0x80U) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800U) {
            out.push_back(static_cast<char>(0xc0U | (cp >> 6U)));
            out.push_back(static_cast<char>(0x80U | (cp & 0x3fU)));
        } else if (cp < 0x10000U) {
            out.push_back(static_cast<char>(0xe0U | (cp >> 12U)));
            out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3fU)));
            out.push_back(static_cast<char>(0x80U | (cp & 0x3fU)));
        } else {
            out.push_back(static_cast<char>(0xf0U | (cp >> 18U)));
            out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3fU)));
            out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3fU)));
            out.push_back(static_cast<char>(0x80U | (cp & 0x3fU)));
        }
    }

    std::optional<std::uint32_t> decode_utf8(std::string_view input, std::size_t& pos)
    {
        const auto lead = static_cast<unsigned char>(input[pos]);
        std::uint32_t cp = 0;
        std::size_t need = 0;
        if ((lead & 0xe0U) == 0xc0U) {
            cp = lead & 0x1fU;
            need = 1;
        } else if ((lead & 0xf0U) == 0xe0U) {
            cp = lead & 0x0fU;
            need = 2;
        } else if ((lead & 0xf8U) == 0xf0U) {
            cp = lead & 0x07U;
            need = 3;
        } else {
            return std::nullopt;
        }
        if (input.size() - pos <= need)
            return std::nullopt;
        for (std::size_t k = 1; k <= need; ++k) {
            const auto cont = static_cast<unsigned char>(input[pos + k]);
            if ((cont & 0xc0U) != 0x80U)
                return std::nullopt;
            cp = (cp << 6U) | (cont & 0x3fU);
        }
        const std::uint32_t min_cp = need == 1 ? 0x80U : (need == 2 ? 0x800U : 0x10000U);
        if (cp < min_cp || cp > 0x10ffffU || (cp >= 0xd800U && cp <= 0xdfffU))
            return std::nullopt;
        pos += 1 + need;
        return cp;
    }

    void write_escaped_string(std::string_view value, std::string& out, std::size_t limit)
    {
        static constexpr char hex[] = "0123456789abcdef";
        auto ensure = [&](std::size_t add) {
            detail::require(
                add <= limit - out.size(), "Serialized JSON exceeds the trusted byte limit.", "limit-exceeded");
        };
        ensure(1);
        out.push_back('"');
        std::size_t start = 0;
        for (std::size_t i = 0; i < value.size(); ++i) {
            const auto ch = static_cast<unsigned char>(value[i]);
            if (ch >= 0x80U) {
                auto next = i;
                if (decode_utf8(value, next)) {
                    i = next - 1;
                    continue;
                }
            } else if (ch >= 0x20U && ch != '"' && ch != '\\')
                continue;
            if (i > start) {
                ensure(i - start);
                out.append(value.data() + start, i - start);
            }
            switch (ch) {
            case '\\':
                ensure(2);
                out.append("\\\\", 2);
                break;
            case '"':
                ensure(2);
                out.append("\\\"", 2);
                break;
            case '\b':
                ensure(2);
                out.append("\\b", 2);
                break;
            case '\f':
                ensure(2);
                out.append("\\f", 2);
                break;
            case '\n':
                ensure(2);
                out.append("\\n", 2);
                break;
            case '\r':
                ensure(2);
                out.append("\\r", 2);
                break;
            case '\t':
                ensure(2);
                out.append("\\t", 2);
                break;
            default: {
                // Host file names can contain bytes that are not valid UTF-8.
                if (ch >= 0x80U) {
                    ensure(3);
                    append_utf8(out, 0xfffdU);
                    break;
                }
                const auto uc = static_cast<unsigned int>(ch);
                const char esc[6] {'\\', 'u', '0', '0', hex[(uc >> 4U) & 0x0fU], hex[uc & 0x0fU]};
                ensure(6);
                out.append(esc, 6);
                break;
            }
            }
            start = i + 1;
        }
        if (start < value.size()) {
            ensure(value.size() - start);
            out.append(value.data() + start, value.size() - start);
        }
        ensure(1);
        out.push_back('"');
    }

    void write_value(const Json& item, std::string& out, std::size_t limit)
    {
        auto append = [&](std::string_view token) {
            detail::require(token.size() <= limit - out.size(), "Serialized JSON exceeds the trusted byte limit.",
                "limit-exceeded");
            out.append(token.data(), token.size());
        };
        if (item.is_null()) {
            append("null");
            return;
        }
        if (item.is_bool()) {
            append(item.as_bool() ? "true" : "false");
            return;
        }
        if (item.is_number()) {
            append(item.as_number());
            return;
        }
        if (item.is_string()) {
            write_escaped_string(item.as_string(), out, limit);
            return;
        }
        if (item.is_array()) {
            append("[");
            bool first = true;
            for (const auto& element : item.as_array()) {
                if (!first)
                    append(",");
                first = false;
                write_value(element, out, limit);
            }
            append("]");
            return;
        }
        append("{");
        bool first = true;
        for (const auto& [key, child] : item.as_object()) {
            if (!first)
                append(",");
            first = false;
            write_escaped_string(key, out, limit);
            append(":");
            write_value(child, out, limit);
        }
        append("}");
    }

    class Parser {
    public:
        Parser(std::string_view input, bool strict)
            : input_(input)
            , strict_(strict)
        {
            if (strict_)
                keys_.resize(32);
        }

        Json parse_root()
        {
            skip_ws();
            auto result = parse_value();
            skip_ws();
            detail::require(pos_ == input_.size(), "Trailing characters after JSON value.");
            return result;
        }

    private:
        std::string_view input_;
        std::size_t pos_ {0};
        std::size_t depth_ {0};
        std::size_t count_ {0};
        bool strict_ {true};
        std::vector<std::unordered_set<std::string>> keys_;

        static constexpr bool is_ws(unsigned char c) noexcept
        {
            return c == ' ' || c == '\t' || c == '\n' || c == '\r';
        }

        void skip_ws() noexcept
        {
            while (pos_ < input_.size() && is_ws(static_cast<unsigned char>(input_[pos_])))
                ++pos_;
        }

        static int hex_digit(unsigned char c) noexcept
        {
            if (c >= '0' && c <= '9')
                return c - '0';
            if (c >= 'a' && c <= 'f')
                return 10 + (c - 'a');
            if (c >= 'A' && c <= 'F')
                return 10 + (c - 'A');
            return -1;
        }

        std::uint32_t parse_hex4()
        {
            detail::require(pos_ + 4 <= input_.size(), "Incomplete Unicode escape.");
            std::uint32_t code = 0;
            for (int i = 0; i < 4; ++i) {
                const int digit = hex_digit(static_cast<unsigned char>(input_[pos_++]));
                detail::require(digit >= 0, "Invalid hex digit in Unicode escape.");
                code = (code << 4U) | static_cast<std::uint32_t>(digit);
            }
            return code;
        }

        std::string parse_string()
        {
            constexpr std::size_t max_bytes = 4096;
            detail::require(pos_ < input_.size() && input_[pos_] == '"', "Expected JSON string.");
            ++pos_;
            const std::size_t start = pos_;
            while (pos_ < input_.size()) {
                const auto c = static_cast<unsigned char>(input_[pos_]);
                if (c == '"') {
                    const auto len = pos_ - start;
                    if (strict_)
                        detail::require(len <= max_bytes, "JSON string exceeds 4096 bytes.", "limit-exceeded");
                    ++pos_;
                    return std::string(input_.data() + start, len);
                }
                if (c == '\\' || c < 0x20U || c >= 0x80U)
                    break;
                ++pos_;
            }
            std::string out;
            if (pos_ > start)
                out.append(input_.data() + start, pos_ - start);
            while (pos_ < input_.size()) {
                const auto c = static_cast<unsigned char>(input_[pos_]);
                if (c == '"') {
                    ++pos_;
                    if (strict_)
                        detail::require(out.size() <= max_bytes, "JSON string exceeds 4096 bytes.", "limit-exceeded");
                    return out;
                }
                if (c == '\\') {
                    ++pos_;
                    detail::require(pos_ < input_.size(), "Unterminated JSON escape.");
                    const char esc = input_[pos_++];
                    switch (esc) {
                    case '"':
                    case '\\':
                    case '/':
                        out.push_back(esc);
                        break;
                    case 'b':
                        out.push_back('\b');
                        break;
                    case 'f':
                        out.push_back('\f');
                        break;
                    case 'n':
                        out.push_back('\n');
                        break;
                    case 'r':
                        out.push_back('\r');
                        break;
                    case 't':
                        out.push_back('\t');
                        break;
                    case 'u': {
                        std::uint32_t cp = parse_hex4();
                        if (cp >= 0xd800U && cp <= 0xdbffU) {
                            detail::require(
                                pos_ + 2 <= input_.size() && input_[pos_] == '\\' && input_[pos_ + 1] == 'u',
                                "Unpaired high UTF-16 surrogate.");
                            pos_ += 2;
                            const std::uint32_t low = parse_hex4();
                            detail::require(low >= 0xdc00U && low <= 0xdfffU, "Invalid low UTF-16 surrogate.");
                            cp = 0x10000U + ((cp - 0xd800U) << 10U) + (low - 0xdc00U);
                        } else if (cp >= 0xdc00U && cp <= 0xdfffU) {
                            detail::fail("Unpaired low UTF-16 surrogate.");
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default:
                        detail::fail("Invalid JSON escape sequence.");
                    }
                } else if (c < 0x80U) {
                    detail::require(c >= 0x20U, "Unescaped control character in JSON string.");
                    out.push_back(static_cast<char>(c));
                    ++pos_;
                } else {
                    const auto before = pos_;
                    detail::require(decode_utf8(input_, pos_).has_value(), "Invalid Unicode.");
                    out.append(input_.data() + before, pos_ - before);
                }
                if (strict_ && out.size() > max_bytes)
                    detail::fail("JSON string exceeds 4096 bytes.", "limit-exceeded");
            }
            detail::fail("Unterminated JSON string.");
        }

        Json parse_number()
        {
            const std::size_t start = pos_;
            if (input_[pos_] == '-') {
                ++pos_;
                detail::require(pos_ < input_.size(), "Invalid JSON number.");
            }
            std::size_t int_digits = 0;
            if (input_[pos_] == '0') {
                ++pos_;
                int_digits = 1;
                detail::require(pos_ == input_.size() || !(input_[pos_] >= '0' && input_[pos_] <= '9'),
                    "Leading zeros in JSON number.");
            } else {
                detail::require(input_[pos_] >= '1' && input_[pos_] <= '9', "Invalid JSON number.");
                const auto int_start = pos_;
                while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9')
                    ++pos_;
                int_digits = pos_ - int_start;
            }
            if (pos_ < input_.size() && input_[pos_] == '.') {
                ++pos_;
                detail::require(
                    pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9', "Invalid JSON fraction.");
                while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9')
                    ++pos_;
            }
            bool has_exp = false;
            if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
                has_exp = true;
                ++pos_;
                if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-'))
                    ++pos_;
                detail::require(
                    pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9', "Invalid JSON exponent.");
                while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9')
                    ++pos_;
            }
            const auto raw = input_.substr(start, pos_ - start);
            if (strict_ && (has_exp || int_digits > 300)) {
                double parsed = 0;
                auto [end, error] = std::from_chars(raw.data(), raw.data() + raw.size(), parsed);
                detail::require(error == std::errc {} && end == raw.data() + raw.size() && std::isfinite(parsed),
                    "Number is not a finite binary64 value.");
            }
            return Json::number(std::string(raw));
        }

        Json parse_object()
        {
            if (strict_)
                detail::require(depth_ < 32, "JSON nesting exceeds 32.", "limit-exceeded");
            const auto frame_idx = depth_++;
            if (strict_)
                keys_[frame_idx].clear();
            ++pos_;
            auto obj = Json::object();
            skip_ws();
            if (pos_ < input_.size() && input_[pos_] == '}') {
                ++pos_;
                --depth_;
                return obj;
            }
            for (;;) {
                skip_ws();
                auto key = parse_string();
                if (strict_)
                    detail::require(keys_[frame_idx].insert(key).second, "Duplicate JSON member: " + key);
                skip_ws();
                detail::require(pos_ < input_.size() && input_[pos_] == ':', "Expected ':' after JSON key.");
                ++pos_;
                skip_ws();
                if (strict_)
                    detail::require(++count_ <= 50000, "JSON item count exceeds the trusted limit.", "limit-exceeded");
                obj.set(std::move(key), parse_value());
                skip_ws();
                detail::require(pos_ < input_.size(), "Unterminated JSON object.");
                if (input_[pos_] == '}') {
                    ++pos_;
                    break;
                }
                detail::require(input_[pos_] == ',', "Expected ',' or '}' in JSON object.");
                ++pos_;
            }
            --depth_;
            return obj;
        }

        Json parse_array()
        {
            if (strict_)
                detail::require(depth_ < 32, "JSON nesting exceeds 32.", "limit-exceeded");
            ++depth_;
            ++pos_;
            auto arr = Json::array();
            skip_ws();
            if (pos_ < input_.size() && input_[pos_] == ']') {
                ++pos_;
                --depth_;
                return arr;
            }
            for (;;) {
                skip_ws();
                if (strict_)
                    detail::require(++count_ <= 50000, "JSON item count exceeds the trusted limit.", "limit-exceeded");
                arr.push(parse_value());
                skip_ws();
                detail::require(pos_ < input_.size(), "Unterminated JSON array.");
                if (input_[pos_] == ']') {
                    ++pos_;
                    break;
                }
                detail::require(input_[pos_] == ',', "Expected ',' or ']' in JSON array.");
                ++pos_;
            }
            --depth_;
            return arr;
        }

        Json parse_value()
        {
            detail::require(pos_ < input_.size(), "Unexpected end of JSON input.");
            const char ch = input_[pos_];
            if (ch == '{')
                return parse_object();
            if (ch == '[')
                return parse_array();
            if (ch == '"')
                return Json::string(parse_string());
            if (ch == 't') {
                detail::require(input_.substr(pos_, 4) == "true", "Invalid JSON literal.");
                pos_ += 4;
                return Json::boolean(true);
            }
            if (ch == 'f') {
                detail::require(input_.substr(pos_, 5) == "false", "Invalid JSON literal.");
                pos_ += 5;
                return Json::boolean(false);
            }
            if (ch == 'n') {
                detail::require(input_.substr(pos_, 4) == "null", "Invalid JSON literal.");
                pos_ += 4;
                return {};
            }
            if (ch == '-' || (ch >= '0' && ch <= '9'))
                return parse_number();
            detail::fail("Invalid JSON value.");
        }
    };
}

Json Json::object(std::initializer_list<std::pair<std::string, Json>> members)
{
    Object map;
    for (const auto& [key, child] : members)
        map.insert_or_assign(key, child);
    return Json(std::move(map));
}

bool Json::as_bool() const
{
    detail::require(is_bool(), "Expected a boolean.");
    return std::get<bool>(value_);
}

const std::string& Json::as_number() const
{
    detail::require(is_number(), "Expected a number.");
    return std::get<Number>(value_).raw;
}

const std::string& Json::as_string() const
{
    detail::require(is_string(), "Expected a string.");
    return std::get<std::string>(value_);
}

const Json::Array& Json::as_array() const
{
    detail::require(is_array(), "Expected an array.");
    return std::get<Array>(value_);
}

const Json::Object& Json::as_object() const
{
    detail::require(is_object(), "Expected an object.");
    return std::get<Object>(value_);
}

Json::Array& Json::as_array_mut()
{
    detail::require(is_array(), "Expected an array.");
    return std::get<Array>(value_);
}

Json::Object& Json::as_object_mut()
{
    detail::require(is_object(), "Expected an object.");
    return std::get<Object>(value_);
}

const Json* Json::find(std::string_view key) const
{
    if (!is_object())
        return nullptr;
    const auto& map = std::get<Object>(value_);
    const auto found = map.find(std::string(key));
    return found == map.end() ? nullptr : &found->second;
}

Json* Json::find(std::string_view key)
{
    if (!is_object())
        return nullptr;
    auto& map = std::get<Object>(value_);
    const auto found = map.find(std::string(key));
    return found == map.end() ? nullptr : &found->second;
}

const Json& Json::at_or_null(std::string_view key) const
{
    const auto* found = find(key);
    return found ? *found : null_value();
}

void Json::set(std::string key, Json value) { as_object_mut().insert_or_assign(std::move(key), std::move(value)); }

void Json::push(Json value) { as_array_mut().push_back(std::move(value)); }

namespace json {
    Json parse(std::string_view bytes, const std::string& source, std::size_t byte_limit)
    {
        try {
            detail::require(bytes.size() <= byte_limit, "JSON exceeds the trusted byte limit.", "limit-exceeded");
            detail::require(!bytes.starts_with("\xef\xbb\xbf"), "A JSON byte-order mark is not permitted.");
            Parser parser(bytes, true);
            return parser.parse_root();
        } catch (const Error& error) {
            auto code = error.code();
            if (code != "limit-exceeded")
                code = source == "request" ? "invalid-request" : "invalid-contract";
            throw Error(code, error.what(), source, "");
        } catch (const std::exception& error) {
            throw Error(source == "request" ? "invalid-request" : "invalid-contract", error.what(), source, "");
        }
    }

    Json parse_trusted(std::string_view bytes)
    {
        Parser parser(bytes, false);
        return parser.parse_root();
    }

    std::string encode(const Json& value, std::size_t limit)
    {
        std::string out;
        write_value(value, out, limit);
        return out;
    }

    std::string quote(std::string_view text)
    {
        std::string out;
        write_escaped_string(text, out, std::numeric_limits<std::size_t>::max());
        return out;
    }
}

Error::Error(const std::string& code, const std::string& message, const std::string& source,
    const std::string& location, const std::string& details)
    : std::runtime_error(message)
    , code_(code)
    , source_(source)
{
    auto result = Json::object({{"code", Json::string(code)}, {"message", Json::string(message)}});
    if (!source.empty()) {
        result.set("source", Json::string(source));
        result.set("location", Json::string(location));
    }
    if (!details.empty())
        result.set("details", json::parse_trusted(details));
    record = json::encode(result, pipeline_limit);
}

namespace detail {
    [[noreturn]] void fail(std::string_view message, std::string_view code)
    {
        throw Error(std::string(code), std::string(message));
    }

    Matrix multiply(const Matrix& a, const Matrix& b)
    {
        Matrix result {a[0] * b[0] + a[2] * b[1], a[1] * b[0] + a[3] * b[1], a[0] * b[2] + a[2] * b[3],
            a[1] * b[2] + a[3] * b[3], a[0] * b[4] + a[2] * b[5] + a[4], a[1] * b[4] + a[3] * b[5] + a[5]};
        for (const auto n : result)
            require(std::isfinite(n), "Transform arithmetic overflow.", "unsupported-context");
        return result;
    }

    std::string decimal(double value)
    {
        require(std::isfinite(value), "Unrepresentable style number.", "unsupported-context");
        if (value == 0)
            value = 0;
        std::array<char, 32> buffer {};
        auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        require(error == std::errc {}, "Cannot serialize style number.");
        std::string result(buffer.data(), end);
        const auto exponent = result.find('e');
        if (exponent == std::string::npos)
            return result;
        const int power = std::stoi(result.substr(exponent + 1));
        auto mantissa = result.substr(0, exponent);
        const bool negative = mantissa.starts_with('-');
        if (negative)
            mantissa.erase(0, 1);
        const auto dot = mantissa.find('.');
        const int point = static_cast<int>(dot == std::string::npos ? mantissa.size() : dot) + power;
        if (dot != std::string::npos)
            mantissa.erase(dot, 1);
        if (point <= 0)
            result = "0." + std::string(static_cast<std::size_t>(-point), '0') + mantissa;
        else if (point >= static_cast<int>(mantissa.size()))
            result = mantissa + std::string(static_cast<std::size_t>(point - static_cast<int>(mantissa.size())), '0');
        else {
            mantissa.insert(static_cast<std::size_t>(point), ".");
            result = mantissa;
        }
        return (negative ? "-" : "") + result;
    }

    std::string pointer(const std::string& key)
    {
        std::string result;
        for (const char c : key)
            result += c == '~' ? "~0" : c == '/' ? "~1" : std::string(1, c);
        return result;
    }

    void identifier(const std::string& text, std::string_view code)
    {
        require(text.size() <= 4096, "JSON string exceeds 4096 bytes.", "limit-exceeded");
        require(!text.empty(), "An ID must not be empty.", code);
        std::size_t position = 0;
        while (position < text.size()) {
            const auto byte = static_cast<unsigned char>(text[position]);
            if (byte < 0x80U) {
                require(byte >= 32U && byte != 127U, "An ID contains a control character.", code);
                ++position;
                continue;
            }
            const auto cp = decode_utf8(text, position);
            if (!cp)
                fail("Invalid Unicode.", code);
            require(*cp > 159U, "An ID contains a control character.", code);
        }
    }
}
}

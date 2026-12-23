#include "contract.hh"
#include "pipeline.hh"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <qpdf/QPDFCryptoProvider.hh>
#include <qpdf/QUtil.hh>
#include <unordered_map>
#include <unordered_set>
#include <zlib.h>

namespace toji {
Error::Error(const std::string& code, const std::string& message, const std::string& source,
    const std::string& location, const std::string& details)
    : std::runtime_error(message)
    , code_(code)
    , source_(source)
{
    auto result = detail::dictionary({{"code", JSON::makeString(code)}, {"message", JSON::makeString(message)}});
    if (!source.empty()) {
        result.addDictionaryMember("source", JSON::makeString(source));
        result.addDictionaryMember("location", JSON::makeString(location));
    }
    if (!details.empty())
        result.addDictionaryMember("details", JSON::parse(details));
    record = result.unparse();
}
}

namespace toji::detail {
std::string sha256(std::string_view bytes)
{
    auto digest = QPDFCryptoProvider::getImpl();
    digest->SHA2_init(256);
    digest->SHA2_update(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size());
    digest->SHA2_finalize();
    return QUtil::hex_encode(digest->SHA2_digest());
}
[[noreturn]] void fail(std::string_view message, std::string_view code)
{
    throw Error(std::string(code), std::string(message));
}
std::string flate_fast(std::string_view data, std::size_t max_bytes, std::size_t& remaining)
{
    require(data.size() <= max_bytes, "Stream exceeds byte limit.", "limit-exceeded");
    auto size = compressBound(static_cast<uLong>(data.size()));
    std::string output(size, '\0');
    auto status = compress2(reinterpret_cast<Bytef*>(output.data()), &size, reinterpret_cast<const Bytef*>(data.data()),
        static_cast<uLong>(data.size()), Z_BEST_SPEED);
    require(status != Z_MEM_ERROR, "Stream compression allocation failed.", "limit-exceeded");
    require(status == Z_OK, "Cannot compress PDF stream.", "pdf-syntax");
    output.resize(size);
    require(output.size() <= remaining, "Pipeline byte budget exceeded.", "limit-exceeded");
    remaining -= output.size();
    return output;
}
std::string pointer(const std::string& key)
{
    std::string result;
    for (char c : key)
        result += c == '~' ? "~0" : c == '/' ? "~1" : std::string(1, c);
    return result;
}
static void unicode(
    const std::string& string, bool id = false, std::string_view code = "invalid-contract", std::size_t limit = 4096)
{
    require(string.size() <= limit, "JSON string exceeds " + std::to_string(limit) + " bytes.", "limit-exceeded");
    require(!id || !string.empty(), "An ID must not be empty.", code);
    std::size_t position = 0;
    while (position < string.size()) {
        auto byte = static_cast<unsigned char>(string[position]);
        if (byte < 0x80) {
            require(!id || (byte >= 32 && byte != 127), "An ID contains a control character.", code);
            ++position;
            continue;
        }
        bool error = false;
        auto c = QUtil::get_next_utf8_codepoint(string, position, error);
        require(!error && c <= 0x10ffff && !(c >= 0xd800 && c <= 0xdfff), "Invalid Unicode.", code);
        require(!id || (c >= 32 && !(c >= 127 && c <= 159)), "An ID contains a control character.", code);
    }
}
void identifier(const std::string& string, std::string_view code) { unicode(string, true, code); }
class DirectJsonParser {
public:
    DirectJsonParser(std::string_view input, std::size_t item_limit, bool covers, bool validated)
        : input(input)
        , item_limit(item_limit)
        , covers(covers)
        , validated(validated)
    {
        if (!validated)
            pool.resize(32);
    }
    JSON parse_root()
    {
        skip_ws();
        auto result = parse_value(false);
        skip_ws();
        require(pos == input.size(), "Trailing characters after JSON value.");
        return result;
    }

private:
    struct Frame {
        std::vector<std::string> small;
        std::unordered_set<std::string> large;
        bool spilled {false};
    };
    std::string_view input;
    std::size_t pos {0};
    std::size_t depth {0};
    std::size_t count {0};
    std::size_t item_limit;
    bool covers;
    bool validated;
    std::vector<Frame> pool;

    static constexpr bool is_ws(unsigned char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
    void skip_ws() noexcept
    {
        const char* base = input.data();
        const std::size_t sz = input.size();
        while (pos < sz && is_ws(static_cast<unsigned char>(base[pos])))
            ++pos;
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
    unsigned int parse_hex4()
    {
        require(pos + 4 <= input.size(), "Incomplete Unicode escape.");
        unsigned int code = 0;
        for (int i = 0; i < 4; ++i) {
            int d = hex_digit(static_cast<unsigned char>(input[pos++]));
            require(d >= 0, "Invalid hex digit in Unicode escape.");
            code = (code << 4U) | static_cast<unsigned int>(d);
        }
        return code;
    }
    static void append_utf8(std::string& out, unsigned int cp)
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
    std::string parse_string(std::size_t max_bytes)
    {
        require(pos < input.size() && input[pos] == '"', "Expected JSON string.");
        ++pos;
        const std::size_t start = pos;
        const char* base = input.data();
        const std::size_t sz = input.size();
        // Fast path for unescaped ASCII strings.
        while (pos < sz) {
            const auto c = static_cast<unsigned char>(base[pos]);
            if (c == '"') {
                const auto len = pos - start;
                if (!validated)
                    require(len <= max_bytes, "JSON string exceeds " + std::to_string(max_bytes) + " bytes.",
                        "limit-exceeded");
                ++pos;
                return std::string(base + start, len);
            }
            if (c == '\\' || c < 0x20U || c >= 0x80U)
                break;
            ++pos;
        }
        std::string out;
        if (pos > start)
            out.append(base + start, pos - start);
        while (pos < sz) {
            const auto c = static_cast<unsigned char>(base[pos]);
            if (c == '"') {
                ++pos;
                if (!validated)
                    require(out.size() <= max_bytes, "JSON string exceeds " + std::to_string(max_bytes) + " bytes.",
                        "limit-exceeded");
                return out;
            }
            if (c == '\\') {
                ++pos;
                require(pos < sz, "Unterminated JSON escape.");
                const char esc = base[pos++];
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
                    unsigned int cp = parse_hex4();
                    if (cp >= 0xd800U && cp <= 0xdbffU) {
                        require(pos + 2 <= sz && base[pos] == '\\' && base[pos + 1] == 'u',
                            "Unpaired high UTF-16 surrogate.");
                        pos += 2;
                        unsigned int low = parse_hex4();
                        require(low >= 0xdc00U && low <= 0xdfffU, "Invalid low UTF-16 surrogate.");
                        cp = 0x10000U + ((cp - 0xd800U) << 10U) + (low - 0xdc00U);
                    } else if (cp >= 0xdc00U && cp <= 0xdfffU) {
                        fail("Unpaired low UTF-16 surrogate.");
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    fail("Invalid JSON escape sequence.");
                }
                if (!validated && out.size() > max_bytes)
                    fail("JSON string exceeds " + std::to_string(max_bytes) + " bytes.", "limit-exceeded");
            } else if (c < 0x80U) {
                require(c >= 0x20U, "Unescaped control character in JSON string.");
                out.push_back(static_cast<char>(c));
                ++pos;
                if (!validated && out.size() > max_bytes)
                    fail("JSON string exceeds " + std::to_string(max_bytes) + " bytes.", "limit-exceeded");
            } else {
                const auto before = pos;
                unsigned int cp = 0;
                std::size_t need = 0;
                if ((c & 0xe0U) == 0xc0U) {
                    cp = c & 0x1fU;
                    need = 1;
                } else if ((c & 0xf0U) == 0xe0U) {
                    cp = c & 0x0fU;
                    need = 2;
                } else if ((c & 0xf8U) == 0xf0U) {
                    cp = c & 0x07U;
                    need = 3;
                } else {
                    fail("Invalid JSON UTF-8.");
                }
                require(pos + 1 + need <= sz, "Invalid JSON UTF-8.");
                for (std::size_t k = 1; k <= need; ++k) {
                    const auto cont = static_cast<unsigned char>(base[pos + k]);
                    require((cont & 0xc0U) == 0x80U, "Invalid JSON UTF-8.");
                    cp = (cp << 6U) | (cont & 0x3fU);
                }
                const unsigned int min_cp = need == 1 ? 0x80U : (need == 2 ? 0x800U : 0x10000U);
                require(cp >= min_cp && cp <= 0x10ffffU && !(cp >= 0xd800U && cp <= 0xdfffU), "Invalid JSON UTF-8.");
                pos += 1 + need;
                out.append(base + before, pos - before);
                if (!validated && out.size() > max_bytes)
                    fail("JSON string exceeds " + std::to_string(max_bytes) + " bytes.", "limit-exceeded");
            }
        }
        fail("Unterminated JSON string.");
    }
    JSON parse_number()
    {
        const std::size_t start = pos;
        const char* base = input.data();
        const std::size_t sz = input.size();
        if (base[pos] == '-') {
            ++pos;
            require(pos < sz, "Invalid JSON number.");
        }
        std::size_t int_digits = 0;
        if (base[pos] == '0') {
            ++pos;
            int_digits = 1;
            require(pos == sz || !(base[pos] >= '0' && base[pos] <= '9'), "Leading zeros in JSON number.");
        } else {
            require(base[pos] >= '1' && base[pos] <= '9', "Invalid JSON number.");
            const auto int_start = pos;
            while (pos < sz && base[pos] >= '0' && base[pos] <= '9')
                ++pos;
            int_digits = pos - int_start;
        }
        if (pos < sz && base[pos] == '.') {
            ++pos;
            require(pos < sz && base[pos] >= '0' && base[pos] <= '9', "Invalid JSON fraction.");
            while (pos < sz && base[pos] >= '0' && base[pos] <= '9')
                ++pos;
        }
        bool has_exp = false;
        if (pos < sz && (base[pos] == 'e' || base[pos] == 'E')) {
            has_exp = true;
            ++pos;
            if (pos < sz && (base[pos] == '+' || base[pos] == '-'))
                ++pos;
            require(pos < sz && base[pos] >= '0' && base[pos] <= '9', "Invalid JSON exponent.");
            while (pos < sz && base[pos] >= '0' && base[pos] <= '9')
                ++pos;
        }
        const auto raw = input.substr(start, pos - start);
        if (!validated && (has_exp || int_digits > 300)) {
            double result {};
            auto [end, error] = std::from_chars(raw.data(), raw.data() + raw.size(), result);
            require(error == std::errc {} && end == raw.data() + raw.size() && std::isfinite(result),
                "Number is not a finite binary64 value.");
        }
        return JSON::makeNumber(std::string(raw));
    }
    JSON parse_object()
    {
        if (!validated)
            require(depth < 32, "JSON nesting exceeds 32.", "limit-exceeded");
        const auto frame_idx = depth++;
        if (!validated) {
            auto& frame = pool[frame_idx];
            frame.small.clear();
            if (frame.spilled) {
                frame.large.clear();
                frame.spilled = false;
            }
        }
        ++pos; // '{'
        auto dict = JSON::makeDictionary();
        skip_ws();
        if (pos < input.size() && input[pos] == '}') {
            ++pos;
            --depth;
            return dict;
        }
        while (true) {
            skip_ws();
            auto key = parse_string(4096);
            if (!validated) {
                auto& frame = pool[frame_idx];
                if (!frame.spilled) {
                    for (const auto& existing : frame.small)
                        require(existing != key, "Duplicate JSON member: " + key);
                    if (frame.small.size() < 16)
                        frame.small.push_back(key);
                    else {
                        frame.large.reserve(32);
                        for (auto& existing : frame.small)
                            frame.large.emplace(std::move(existing));
                        frame.small.clear();
                        frame.large.insert(key);
                        frame.spilled = true;
                    }
                } else {
                    require(frame.large.insert(key).second, "Duplicate JSON member: " + key);
                }
            }
            skip_ws();
            require(pos < input.size() && input[pos] == ':', "Expected ':' after JSON key.");
            ++pos;
            skip_ws();
            if (!validated)
                require(++count <= item_limit, "JSON item count exceeds the trusted limit.", "limit-exceeded");
            auto val = parse_value(covers && key == "cover");
            dict.addDictionaryMember(key, val);
            skip_ws();
            require(pos < input.size(), "Unterminated JSON object.");
            if (input[pos] == '}') {
                ++pos;
                break;
            }
            require(input[pos] == ',', "Expected ',' or '}' in JSON object.");
            ++pos;
        }
        --depth;
        return dict;
    }
    JSON parse_array()
    {
        if (!validated)
            require(depth < 32, "JSON nesting exceeds 32.", "limit-exceeded");
        ++depth;
        ++pos; // '['
        auto arr = JSON::makeArray();
        skip_ws();
        if (pos < input.size() && input[pos] == ']') {
            ++pos;
            --depth;
            return arr;
        }
        while (true) {
            skip_ws();
            if (!validated)
                require(++count <= item_limit, "JSON item count exceeds the trusted limit.", "limit-exceeded");
            arr.addArrayElement(parse_value(false));
            skip_ws();
            require(pos < input.size(), "Unterminated JSON array.");
            if (input[pos] == ']') {
                ++pos;
                break;
            }
            require(input[pos] == ',', "Expected ',' or ']' in JSON array.");
            ++pos;
        }
        --depth;
        return arr;
    }
    JSON parse_value(bool is_cover)
    {
        require(pos < input.size(), "Unexpected end of JSON input.");
        const char ch = input[pos];
        if (ch == '{')
            return parse_object();
        if (ch == '[')
            return parse_array();
        if (ch == '"')
            return JSON::makeString(parse_string(is_cover ? std::size_t {256} * 1024 : 4096));
        if (ch == 't') {
            require(input.substr(pos, 4) == "true", "Invalid JSON literal.");
            pos += 4;
            return JSON::makeBool(true);
        }
        if (ch == 'f') {
            require(input.substr(pos, 5) == "false", "Invalid JSON literal.");
            pos += 5;
            return JSON::makeBool(false);
        }
        if (ch == 'n') {
            require(input.substr(pos, 4) == "null", "Invalid JSON literal.");
            pos += 4;
            return JSON::makeNull();
        }
        if (ch == '-' || (ch >= '0' && ch <= '9'))
            return parse_number();
        fail("Invalid JSON value.");
    }
};
JSON parse_validated(std::string_view bytes)
{
    DirectJsonParser parser(bytes, 2000000, false, true);
    return parser.parse_root();
}
JSON parse(const std::string& bytes, const std::string& source, std::size_t limit)
{
    try {
        const auto ceiling = source == "manifest" ? manifest_limit : limit;
        require(bytes.size() <= ceiling, "JSON exceeds the trusted byte limit.", "limit-exceeded");
        require(!bytes.starts_with("\xef\xbb\xbf"), "A JSON byte-order mark is not permitted.");
        DirectJsonParser parser(
            bytes, source == "manifest" ? 2000000 : 50000, source == "request" && limit == recipe_limit, false);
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
std::string text(JSON item)
{
    std::string result;
    require(item.getString(result), "Expected a string.");
    return result;
}
double number(JSON item)
{
    std::string encoded;
    require(item.getNumber(encoded), "Expected a number.");
    double result {};
    auto [end, error] = std::from_chars(encoded.data(), encoded.data() + encoded.size(), result);
    require(error == std::errc {} && end == encoded.data() + encoded.size() && std::isfinite(result),
        "Number is not a finite binary64 value.");
    return result;
}
double pdf_number(std::string_view string)
{
    if (string.starts_with('+')) {
        string.remove_prefix(1);
        require(!string.starts_with('-'), "Invalid PDF numeric string.");
    }
    double result {};
    auto [end, error] = std::from_chars(string.data(), string.data() + string.size(), result, std::chars_format::fixed);
    require(error != std::errc::invalid_argument && end == string.data() + string.size() && std::isfinite(result),
        "Invalid PDF numeric string.");
    require(error == std::errc {}, "Number is not a finite binary64 value.");
    return result;
}
std::string decimal(double n)
{
    require(std::isfinite(n), "Unrepresentable style number.", "unsupported-context");
    if (n == 0)
        n = 0;
    std::array<char, 32> buffer {};
    auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), n);
    require(error == std::errc {}, "Cannot serialize style number.");
    std::string result(buffer.data(), end);
    auto exponent = result.find('e');
    if (exponent == std::string::npos)
        return result;
    int power = std::stoi(result.substr(exponent + 1));
    auto mantissa = result.substr(0, exponent);
    bool negative = mantissa.starts_with('-');
    if (negative)
        mantissa.erase(0, 1);
    auto dot = mantissa.find('.');
    int point = static_cast<int>(dot == std::string::npos ? mantissa.size() : dot) + power;
    if (dot != std::string::npos)
        mantissa.erase(dot, 1);
    if (point <= 0)
        result = "0." + std::string(static_cast<std::size_t>(-point), '0') + mantissa;
    else if (point >= static_cast<int>(mantissa.size()))
        result = mantissa + std::string(point - mantissa.size(), '0');
    else {
        mantissa.insert(point, ".");
        result = mantissa;
    }
    return (negative ? "-" : "") + result;
}
std::vector<JSON> array(JSON item)
{
    require(item.isArray(), "Expected an array.");
    std::vector<JSON> result;
    item.forEachArrayItem([&](JSON child) { result.push_back(child); });
    return result;
}
std::map<std::string, JSON> object(JSON item)
{
    require(item.isDictionary(), "Expected an object.");
    std::map<std::string, JSON> result;
    // QPDF exposes dictionary keys in JSON-escaped form.
    item.forEachDictItem([&](const std::string& key, JSON child) {
        result.emplace(key.find('\\') == key.npos ? key : text(JSON::parse("\"" + key + "\"")), child);
    });
    return result;
}
bool empty_array(JSON item)
{
    require(item.isArray(), "Expected an array.");
    bool empty = true;
    item.forEachArrayItem([&](JSON child) {
        (void)child;
        empty = false;
    });
    return empty;
}
bool empty_object(JSON item)
{
    require(item.isDictionary(), "Expected an object.");
    bool empty = true;
    item.forEachDictItem([&](const std::string& key, JSON child) {
        (void)key;
        (void)child;
        empty = false;
    });
    return empty;
}
bool has_member(JSON item, std::string_view key)
{
    require(item.isDictionary(), "Expected an object.");
    const bool simple
        = std::none_of(key.begin(), key.end(), [](unsigned char c) { return c < 32 || c == '"' || c == '\\'; });
    if (simple && !item.getDictItem(std::string(key)).isNull())
        return true;
    bool found = false;
    item.forEachDictItem([&](const std::string& raw, JSON child) {
        (void)child;
        if (found)
            return;
        auto decoded = raw.find('\\') == raw.npos ? raw : text(JSON::parse("\"" + raw + "\""));
        if (decoded == key)
            found = true;
    });
    return found;
}
JSON member(JSON item, const std::string& key)
{
    if (std::none_of(key.begin(), key.end(), [](unsigned char c) { return c < 32 || c == '"' || c == '\\'; }))
        return item.getDictItem(key);
    auto encoded = JSON::makeString(key).unparse();
    return item.getDictItem(encoded.substr(1, encoded.size() - 2));
}
std::uint64_t fields_mask(
    JSON item, std::initializer_list<std::string_view> required, std::initializer_list<std::string_view> optional)
{
    require(item.isDictionary(), "Expected an object.");
    const auto req_count = required.size();
    std::uint64_t mask = 0;
    item.forEachDictItem([&](const std::string& raw, JSON child) {
        (void)child;
        std::string decoded;
        std::string_view key = raw;
        if (raw.find('\\') != raw.npos) {
            decoded = text(JSON::parse("\"" + raw + "\""));
            key = decoded;
        }
        bool matched = false;
        std::size_t bit = 0;
        for (auto name : required) {
            if (key == name) {
                mask |= std::uint64_t {1} << bit;
                matched = true;
                break;
            }
            ++bit;
        }
        if (!matched) {
            bit = req_count;
            for (auto name : optional) {
                if (key == name) {
                    mask |= std::uint64_t {1} << bit;
                    matched = true;
                    break;
                }
                ++bit;
            }
        }
        require(matched, "Unknown field: " + std::string(key));
    });
    std::size_t bit = 0;
    for (auto name : required) {
        require((mask & (std::uint64_t {1} << bit)) != 0, "Missing field: " + std::string(name));
        ++bit;
    }
    return mask;
}
std::set<std::string> fields(JSON item, const std::set<std::string>& required, const std::set<std::string>& optional)
{
    require(item.isDictionary(), "Expected an object.");
    std::set<std::string> present;
    item.forEachDictItem([&](const std::string& raw, JSON child) {
        (void)child;
        auto key = raw.find('\\') == raw.npos ? raw : text(JSON::parse("\"" + raw + "\""));
        require(required.contains(key) || optional.contains(key), "Unknown field: " + key);
        present.insert(std::move(key));
    });
    for (const auto& key : required)
        require(present.contains(key), "Missing field: " + key);
    return present;
}
JSON dictionary(std::initializer_list<std::pair<std::string, JSON>> members)
{
    auto result = JSON::makeDictionary();
    for (const auto& [key, child] : members)
        result.addDictionaryMember(key, child);
    return result;
}
static void write_json_string(std::string_view value, Buffer& output)
{
    static constexpr char hex[] = "0123456789abcdef";
    output.push('"');
    std::size_t start = 0;
    for (std::size_t i = 0; i < value.size(); ++i) {
        const auto ch = static_cast<unsigned char>(value[i]);
        if ((ch > 34 && ch != '\\') || ch == ' ' || ch == 33)
            continue;
        if (i > start)
            output.append(value.substr(start, i - start));
        switch (ch) {
        case '\\':
            output.append("\\\\");
            break;
        case '"':
            output.append("\\\"");
            break;
        case '\b':
            output.append("\\b");
            break;
        case '\f':
            output.append("\\f");
            break;
        case '\n':
            output.append("\\n");
            break;
        case '\r':
            output.append("\\r");
            break;
        case '\t':
            output.append("\\t");
            break;
        default: {
            const auto uc = static_cast<unsigned int>(ch);
            char esc[6] {'\\', 'u', '0', '0', hex[(uc >> 4U) & 0x0fU], hex[uc & 0x0fU]};
            output.append(std::string_view(esc, 6));
            break;
        }
        }
        start = i + 1;
    }
    if (start < value.size())
        output.append(value.substr(start));
    output.push('"');
}
static void write_json(JSON item, Buffer& output)
{
    if (item.isNull()) {
        output.append("null");
        return;
    }
    std::string scalar;
    if (item.getString(scalar)) {
        write_json_string(scalar, output);
        return;
    }
    if (item.getNumber(scalar)) {
        output.append(scalar);
        return;
    }
    bool flag = false;
    if (item.getBool(flag)) {
        output.append(flag ? "true" : "false");
        return;
    }
    if (item.isDictionary()) {
        output.push('{');
        bool first = true;
        item.forEachDictItem([&](const std::string& key, JSON child) {
            if (!first)
                output.push(',');
            first = false;
            output.push('"');
            output.append(key);
            output.append("\":");
            write_json(child, output);
        });
        output.push('}');
        return;
    }
    if (item.isArray()) {
        output.push('[');
        bool first = true;
        item.forEachArrayItem([&](JSON child) {
            if (!first)
                output.push(',');
            first = false;
            write_json(child, output);
        });
        output.push(']');
        return;
    }
    CompactJSON compact(output);
    item.write(&compact);
}
std::string encode(JSON item, std::size_t limit, std::size_t& remaining)
{
    Buffer output(limit, remaining);
    write_json(item, output);
    return std::move(output.bytes);
}
std::string encode(JSON item, std::size_t limit)
{
    auto remaining = limit;
    return encode(item, limit, remaining);
}
bool equal(JSON a, JSON b)
{
    std::string sa, sb;
    if (a.getString(sa) && b.getString(sb))
        return sa == sb;
    if (a.getNumber(sa) && b.getNumber(sb))
        return number(a) == number(b);
    return a.unparse() == b.unparse();
}
static bool numeric_property(const std::string& property)
{
    return property == "stroke-width" || property == "stroke-opacity" || property == "fill-opacity";
}
static bool color_property(const std::string& property)
{
    return property == "stroke-color" || property == "fill-color";
}
static void domain(JSON item, const std::string& property)
{
    if (numeric_property(property)) {
        double n = number(item);
        require(property == "stroke-width" ? n > 0 : n >= 0 && n <= 1, "Style number is outside the property domain.");
    } else if (color_property(property)) {
        auto color = text(item);
        require(color.size() == 7 && color[0] == '#'
                && color.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos,
            "Invalid RGB color.");
    } else
        require(property == "display" && (text(item) == "inline" || text(item) == "none"), "Invalid display value.");
}
static bool within_bounds(JSON item, JSON schema)
{
    auto members = object(schema);
    auto n = number(item);
    bool admitted = true;
    for (const auto& key : {"minimum", "maximum", "exclusiveMinimum", "exclusiveMaximum"}) {
        if (!members.contains(key))
            continue;
        auto bound = number(members.at(key));
        admitted = admitted
            && (key == std::string("minimum")                ? n >= bound
                    : key == std::string("maximum")          ? n <= bound
                    : key == std::string("exclusiveMinimum") ? n > bound
                                                             : n < bound);
    }
    return admitted;
}
JSON canonical_value(JSON item)
{
    std::string encoded;
    if (item.getNumber(encoded) && encoded.starts_with('-') && number(item) == 0)
        return JSON::makeNumber("0");
    return item;
}
void value(JSON item, JSON schema, const std::string& property)
{
    domain(item, property);
    auto members = object(schema);
    if (numeric_property(property))
        require(within_bounds(item, schema), "Value violates a schema bound.");
    if (members.contains("enum")) {
        auto choices = array(members.at("enum"));
        require(std::any_of(choices.begin(), choices.end(), [&](JSON choice) { return equal(item, choice); }),
            "Value is not in the schema enum.");
    }
}
Bindings bind_inputs(const std::map<std::string, std::string>& inputs)
{
    require(inputs.size() <= input_limit, "Inputs exceed 32.", "limit-exceeded");
    Bindings bindings;
    for (const auto& [id, bytes] : inputs)
        bindings.emplace(id, BoundInput {bytes});
    return bindings;
}
bool blank(const std::string& value)
{
    // Match the whitespace removed by ECMAScript String.trim() in annotation consumers.
    static constexpr std::u32string_view spaces = U"\t\n\v\f\r "
                                                  U"\u00a0\u1680\u2000\u2001\u2002\u2003\u2004\u2005\u2006\u2007\u2008"
                                                  U"\u2009\u200a\u2028\u2029\u202f\u205f\u3000\ufeff";
    std::size_t position = 0;
    while (position < value.size()) {
        bool error = false;
        auto c = QUtil::get_next_utf8_codepoint(value, position, error);
        require(!error, "Invalid Unicode.");
        if (spaces.find(static_cast<char32_t>(c)) == spaces.npos)
            return false;
    }
    return true;
}
void publication(JSON item, const std::string& source)
{
    try {
        fields(item, {"id", "compat"});
        auto id = text(item.getDictItem("id"));
        identifier(id);
        require(!blank(id), "Empty publication identity.");
        auto compat = number(item.getDictItem("compat"));
        require(compat >= 1 && compat <= 9007199254740991.0 && std::floor(compat) == compat,
            "Publication compat must be a positive safe integer.");
    } catch (const Error& error) {
        throw Error(error.code(), error.what(), source, "/publication");
    }
}
void semantics(const std::map<std::string, JSON>& parameters, const std::string& source)
{
    std::map<std::pair<std::string, std::string>, std::string> properties;
    for (const auto& [id, parameter] : parameters) {
        try {
            auto present = object(parameter);
            require(present.contains("family") == present.contains("key"), "Style family and key must occur together.");
            if (!present.contains("family"))
                continue;
            auto family = text(parameter.getDictItem("family")), key = text(parameter.getDictItem("key"));
            identifier(family);
            identifier(key);
            require(!blank(family) && !blank(key), "Empty Style family or key.");
            auto property = text(parameter.getDictItem("binding").getDictItem("property"));
            auto [item, added] = properties.emplace(std::make_pair(family, key), property);
            require(added || item->second == property, "Semantic key has conflicting paint properties.");
        } catch (const Error& error) {
            throw Error(error.code(), error.what(), source, "/parameters/" + pointer(id));
        }
    }
}
void annotations(JSON item, const std::set<std::string>& present)
{
    if (present.contains("description")) {
        auto description = text(item.getDictItem("description"));
        if (present.contains("details"))
            require(!blank(description), "Details require a nonempty description.");
    } else
        require(!present.contains("details"), "Details require a description.");
    if (present.contains("details"))
        text(item.getDictItem("details"));
}
void schema(JSON item, const std::string& property)
{
    std::set<std::string> optional {"$schema", "enum", "title", "description", "details", "default"};
    if (numeric_property(property))
        for (auto key : {"minimum", "maximum", "exclusiveMinimum", "exclusiveMaximum"})
            optional.insert(key);
    if (color_property(property))
        optional.insert("pattern");
    auto present = fields(item, {"type"}, optional);
    require(text(item.getDictItem("type")) == (numeric_property(property) ? "number" : "string"),
        "Schema type disagrees with property.");
    if (present.contains("$schema"))
        require(text(item.getDictItem("$schema")) == "https://json-schema.org/draft/2020-12/schema",
            "Unsupported schema dialect.");
    if (present.contains("title"))
        text(item.getDictItem("title"));
    annotations(item, present);
    if (present.contains("pattern"))
        require(text(item.getDictItem("pattern")) == "^#[0-9a-fA-F]{6}$", "Unsupported color pattern.");
    if (present.contains("enum")) {
        auto choices = array(item.getDictItem("enum"));
        require(!choices.empty(), "Empty enum.");
        bool admitted = false;
        std::set<double> numbers;
        std::set<std::string> strings;
        for (const auto& choice : choices) {
            domain(choice, property);
            require(numeric_property(property) ? numbers.insert(number(choice)).second
                                               : strings.insert(text(choice)).second,
                "Duplicate enum value.");
            // Enum and bounds intersect; an excluded choice does not invalidate the enum.
            admitted = (numeric_property(property) ? within_bounds(choice, item) : true) || admitted;
        }
        require(admitted, "Schema admits no property value.");
    } else if (numeric_property(property)) {
        double low = property == "stroke-width" ? std::numeric_limits<double>::denorm_min() : 0;
        double high = property == "stroke-width" ? std::numeric_limits<double>::max() : 1;
        for (auto key : {"minimum", "exclusiveMinimum", "maximum", "exclusiveMaximum"}) {
            if (!present.contains(key))
                continue;
            double bound = number(item.getDictItem(key));
            if (key == std::string("exclusiveMinimum"))
                bound = std::nextafter(bound, INFINITY);
            if (key == std::string("exclusiveMaximum"))
                bound = std::nextafter(bound, -INFINITY);
            if (key == std::string("minimum") || key == std::string("exclusiveMinimum"))
                low = std::max(low, bound);
            else
                high = std::min(high, bound);
        }
        require(std::isfinite(low) && std::isfinite(high) && low <= high, "Schema admits no property value.");
    }
    if (property == "display") {
        require(present.contains("enum"), "Display requires an enum.");
        auto choices = array(item.getDictItem("enum"));
        require(choices.size() == 2 && !equal(choices[0], choices[1]), "Display enum must contain inline and none.");
    }
    if (present.contains("default"))
        value(item.getDictItem("default"), item, property);
}
static std::vector<std::string> ids(JSON item, bool nonempty = true)
{
    std::vector<std::string> result;
    std::set<std::string> unique;
    for (const auto& child : array(item)) {
        auto id = text(child);
        unicode(id, true);
        require(unique.insert(id).second, "Duplicate ID: " + id);
        result.push_back(id);
    }
    require(!nonempty || !result.empty(), "Empty ID array.");
    return result;
}
static void resource(JSON item)
{
    std::string name;
    require(item.getString(name), "Expected a string.");
    auto letter = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
    require(!name.empty() && letter(name.front())
            && std::all_of(name.begin() + 1, name.end(),
                [&](char c) { return letter(c) || (c >= '0' && c <= '9') || c == '.' || c == '-'; }),
        "Invalid resource name.");
}
static void color(JSON item, bool stroke)
{
    fields_mask(item, {"operator", "operands"});
    auto op = text(item.getDictItem("operator"));
    require(stroke ? op == "G" || op == "RG" : op == "g" || op == "rg", "Invalid baseline color operator.");
    std::size_t count = 0;
    require(item.getDictItem("operands").isArray(), "Expected an array.");
    item.getDictItem("operands").forEachArrayItem([&](JSON child) {
        ++count;
        auto n = pdf_number(text(child));
        require(n >= 0 && n <= 1, "Invalid baseline color component.");
    });
    require(count == (op.size() == 1 ? 1 : 3), "Invalid color operand count.");
}
std::vector<JSON> locators(JSON root, JSON region)
{
    auto direct = region.getDictItem("records");
    return array(
        direct.isNull() ? member(root.getDictItem("recordSets"), text(region.getDictItem("recordSet"))) : direct);
}
std::string baseline_ref(JSON region, JSON record)
{
    auto id = text(record.getDictItem("baseline"));
    auto refs = region.getDictItem("baselineRefs");
    return refs.isNull() ? id : text(member(refs, id));
}
static std::uint32_t png_u32(std::string_view bytes, std::size_t offset)
{
    std::uint32_t result {0};
    for (std::size_t i = 0; i < 4; ++i)
        result = (result << 8U) | static_cast<std::uint32_t>(static_cast<unsigned char>(bytes.at(offset + i)));
    return result;
}
static void check_png_ihdr_payload(std::string_view ihdr, std::uint32_t max_edge, std::size_t max_pixels,
    std::string_view size_message, std::string_view invalid_message, std::uint32_t& out_width,
    std::uint32_t& out_height, unsigned char& out_depth, unsigned char& out_color)
{
    out_width = png_u32(ihdr, 0);
    out_height = png_u32(ihdr, 4);
    require(out_width > 0 && out_height > 0 && out_width <= 2147483647 && out_height <= 2147483647, invalid_message);
    require(out_width <= max_edge && out_height <= max_edge && out_height <= max_pixels / out_width, size_message,
        "limit-exceeded");
    out_depth = static_cast<unsigned char>(ihdr[8]);
    out_color = static_cast<unsigned char>(ihdr[9]);
    const bool valid = out_color == 0
        ? out_depth == 1 || out_depth == 2 || out_depth == 4 || out_depth == 8 || out_depth == 16
        : out_color == 3 ? out_depth == 1 || out_depth == 2 || out_depth == 4 || out_depth == 8
        : out_color == 2 || out_color == 4 || out_color == 6 ? out_depth == 8 || out_depth == 16
                                                             : false;
    require(valid && ihdr[10] == 0 && ihdr[11] == 0 && (ihdr[12] == 0 || ihdr[12] == 1), invalid_message);
}
void validate_png_ihdr(std::string_view header, std::uint32_t max_edge, std::size_t max_pixels,
    std::string_view size_message, std::string_view invalid_message)
{
    require(header.size() == 33 && header.starts_with(std::string_view("\x89PNG\r\n\x1a\n", 8))
            && header.substr(8, 8) == std::string_view("\0\0\0\x0dIHDR", 8),
        invalid_message);
    std::uint32_t width = 0, height = 0;
    unsigned char depth = 0, color = 0;
    check_png_ihdr_payload(
        header.substr(16, 13), max_edge, max_pixels, size_message, invalid_message, width, height, depth, color);
    const auto actual_crc = crc32(0, reinterpret_cast<const Bytef*>(header.data() + 12), static_cast<uInt>(17));
    require(actual_crc == png_u32(header, 29), invalid_message);
}
JSON png_metadata(std::string_view bytes)
{
    require(bytes.starts_with("\x89PNG\r\n\x1a\n"), "Invalid preview PNG signature.");
    std::size_t offset = 8, chunks = 0;
    std::uint32_t width = 0, height = 0;
    unsigned char depth = 0, color = 0;
    bool palette = false, data = false, data_ended = false;
    std::size_t data_bytes = 0;
    while (offset < bytes.size()) {
        require(++chunks <= 65536, "PNG chunks exceed 65536.", "limit-exceeded");
        require(bytes.size() - offset >= 12, "Truncated PNG chunk.");
        auto size = static_cast<std::size_t>(png_u32(bytes, offset));
        require(size <= bytes.size() - offset - 12, "PNG chunk exceeds its payload.");
        auto type = bytes.substr(offset + 4, 4);
        for (char c : type)
            require((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'), "Invalid PNG chunk type.");
        require(type[2] >= 'A' && type[2] <= 'Z', "Invalid PNG reserved chunk bit.");
        auto checksum
            = crc32(0, reinterpret_cast<const Bytef*>(bytes.data() + offset + 4), static_cast<uInt>(size + 4));
        require(checksum == png_u32(bytes, offset + size + 8), "PNG chunk checksum mismatch.");
        require(type != "acTL" && type != "fcTL" && type != "fdAT", "Animated PNG previews are unsupported.");
        auto payload = bytes.substr(offset + 8, size);
        require(chunks != 1 || type == "IHDR", "PNG must start with IHDR.");
        if (type == "IHDR") {
            require(chunks == 1 && size == 13, "Invalid or repeated PNG header.");
            check_png_ihdr_payload(payload, 16777216, 16777216, "Preview pixels exceed 16777216.",
                "Invalid or unsupported PNG dimensions.", width, height, depth, color);
        } else if (type == "PLTE") {
            require(!palette && !data && color != 0 && color != 4 && size > 0 && size <= 768 && size % 3 == 0,
                "Invalid PNG palette.");
            require(color != 3 || size / 3 <= (std::size_t {1} << depth), "PNG palette exceeds its bit depth.");
            palette = true;
        } else if (type == "IDAT") {
            require(!data_ended && (color != 3 || palette), "Invalid PNG image-data order.");
            data = true;
            data_bytes += size;
        } else if (type == "IEND") {
            require(size == 0 && data && data_bytes > 0 && offset + 12 == bytes.size(), "Invalid PNG ending.");
            return dictionary({{"width", JSON::makeInt(width)}, {"height", JSON::makeInt(height)}});
        } else {
            require(type[0] >= 'a' && type[0] <= 'z', "Unknown critical PNG chunk.");
            if (data)
                data_ended = true;
        }
        offset += size + 12;
    }
    throw Error("invalid-contract", "PNG has no IEND chunk.");
}
void profile_sets(JSON sets, const std::map<std::string, JSON>& parameters)
{
    auto items = array(sets);
    std::set<std::string> set_ids, owned;
    for (const auto& set : items) {
        auto present = fields(set, {"id", "name", "parameters", "profiles"}, {"family", "description", "details"});
        if (present.contains("family")) {
            auto family = text(set.getDictItem("family"));
            identifier(family);
            require(!blank(family), "Empty Style family.");
        }
        auto id = text(set.getDictItem("id"));
        identifier(id);
        require(set_ids.insert(id).second, "Duplicate profile set ID.");
        require(!blank(text(set.getDictItem("name"))), "Empty profile set name.");
        annotations(set, present);
        std::set<std::string> scope;
        for (const auto& parameter : ids(set.getDictItem("parameters"))) {
            require(parameters.contains(parameter) && owned.insert(parameter).second,
                "Unknown or repeated profile parameter.");
            scope.insert(parameter);
        }
        auto profiles = array(set.getDictItem("profiles"));
        require(!profiles.empty() && profiles.size() <= 32, "A profile set requires 1 to 32 profiles.");
        std::set<std::string> profile_ids, profile_names;
        for (const auto& profile : profiles) {
            auto fields_present = fields(profile, {"id", "name", "overrides"}, {"description", "details"});
            auto identity = text(profile.getDictItem("id"));
            identifier(identity);
            require(profile_ids.insert(identity).second, "Duplicate profile ID.");
            require(!blank(text(profile.getDictItem("name"))), "Empty profile name.");
            if (present.contains("family"))
                require(profile_names.insert(text(profile.getDictItem("name"))).second,
                    "Duplicate profile name in a Style family.");
            annotations(profile, fields_present);
            for (const auto& [parameter, choice] : object(profile.getDictItem("overrides"))) {
                require(scope.contains(parameter), "Override is outside its profile set.");
                const auto& definition = parameters.at(parameter);
                value(choice, definition.getDictItem("schema"),
                    text(definition.getDictItem("binding").getDictItem("property")));
            }
        }
        require(object(profiles.front().getDictItem("overrides")).empty(),
            "The first profile must restore original styles.");
    }
}
std::string pdf_title(JSON value)
{
    auto title = text(value);
    require(!blank(title) && title.size() <= 4096, "PDF title requires 1 to 4096 bytes.");
    std::size_t position {0};
    while (position < title.size()) {
        bool error {false};
        auto code = QUtil::get_next_utf8_codepoint(title, position, error);
        require(!error
                && (code == 9 || code == 10 || code == 13 || (code >= 32 && code <= 0xd7ff)
                    || (code >= 0xe000 && code <= 0xfffd) || (code >= 0x10000 && code <= 0x10ffff)),
            "PDF title contains invalid XML text.");
    }
    return title;
}
void document_metadata(JSON metadata, std::size_t pages)
{
    fields(metadata, {"title", "coverPage"});
    pdf_title(metadata.getDictItem("title"));
    auto page = number(metadata.getDictItem("coverPage"));
    require(page >= 1 && page <= static_cast<double>(pages) && std::floor(page) == page,
        "Cover page must identify a physical Output page.");
}

void page_metadata(JSON page)
{
    auto present = fields(page, {}, {"name", "tags", "preview"});
    for (const auto& key : {"name", "preview"})
        if (present.contains(key)) {
            auto string = text(page.getDictItem(key));
            unicode(string, true);
            require(!blank(string), "Page text must contain non-whitespace characters.");
        }
    if (present.contains("tags")) {
        std::set<std::string> seen;
        for (const auto& tag : array(page.getDictItem("tags"))) {
            auto string = text(tag);
            unicode(string, true);
            require(!blank(string) && seen.insert(string).second, "Page tags must be nonblank and unique.");
        }
    }
}
bool annotated(JSON pages)
{
    for (const auto& page : array(pages))
        if (!object(page).empty())
            return true;
    return false;
}
void manifest(JSON root, std::size_t page_count)
{
    auto present = fields(root, {"version", "pages", "regions", "baselines", "targets", "parameters"},
        {"groups", "recordSets", "profileSets", "publication"});
    require(number(root.getDictItem("version")) == 1, "Unsupported contract version.", "unsupported-version");
    if (present.contains("publication"))
        publication(root.getDictItem("publication"));
    auto pages = array(root.getDictItem("pages"));
    auto baselines = root.getDictItem("baselines");
    auto targets = object(root.getDictItem("targets"));
    auto parameters = object(root.getDictItem("parameters"));
    require(!pages.empty() && pages.size() == page_count, "Page array must match the PDF page count.");
    for (std::size_t index = 0; index < pages.size(); ++index) {
        try {
            page_metadata(pages[index]);
        } catch (const Error& error) {
            throw Error(error.code(), error.what(), "manifest", "/pages/" + std::to_string(index));
        }
    }
    auto paint = !parameters.empty();
    require(!empty_object(root.getDictItem("regions")) == paint && !empty_object(baselines) == paint
            && !targets.empty() == paint,
        "Paint maps must be nonempty together or empty together.");
    require(paint || annotated(root.getDictItem("pages")), "Manifest has no paint or page metadata.");
    require(
        paint || (!present.contains("recordSets") && !present.contains("groups") && !present.contains("profileSets")),
        "Metadata-only manifests cannot contain paint presentation or record sets.");
    struct BaselineInfo {
        bool strokes {false};
        bool fills {false};
        bool zero_fill_alpha {false};
    };
    std::unordered_map<std::string, BaselineInfo> baseline_info;
    std::unordered_set<std::string> used_baselines;
    static const std::set<std::string> valid_paints {"S", "s", "f", "f*", "B", "B*", "b", "b*"};
    for_each_member(baselines, [&](const std::string& id, JSON item) {
        unicode(id, true);
        fields_mask(item, {"paint", "width", "stroke", "fill", "strokeOpacity", "fillOpacity", "display", "fillRule"});
        auto paint = text(item.getDictItem("paint"));
        require(valid_paints.contains(paint), "Invalid baseline painting operator.");
        require(pdf_number(text(item.getDictItem("width"))) >= 0, "Negative baseline width.");
        color(item.getDictItem("stroke"), true);
        color(item.getDictItem("fill"), false);
        double fill_alpha = 0;
        for (auto key : {"strokeOpacity", "fillOpacity"}) {
            double n = pdf_number(text(item.getDictItem(key)));
            require(n >= 0 && n <= 1, "Invalid baseline alpha.");
            if (std::string_view(key) == "fillOpacity")
                fill_alpha = n;
        }
        domain(item.getDictItem("display"), "display");
        auto rule = text(item.getDictItem("fillRule"));
        require(rule == "nonzero" || rule == "evenodd", "Invalid fill rule.");
        const bool fills = paint != "S" && paint != "s";
        if (fills)
            require((paint.ends_with('*')) == (rule == "evenodd"), "Fill rule disagrees with baseline paint.");
        baseline_info.emplace(id, BaselineInfo {paint != "f" && paint != "f*", fills, fill_alpha == 0});
    });
    auto record_sets = root.getDictItem("recordSets");
    auto templates = present.contains("recordSets") ? object(record_sets) : std::map<std::string, JSON> {};
    require(!present.contains("recordSets") || !templates.empty(), "Empty record set table.");
    struct RecordSetInfo {
        std::size_t count {0};
        std::unordered_set<std::string> slots;
        std::set<std::pair<std::string, int>> slot_fills; // 0=none, 1=latent, 2=existing
        bool has_fill {false};
    };
    struct Capability {
        bool stroke {false};
        bool fill {false};
    };
    auto validate_path = [](JSON path_json) {
        require(path_json.isArray(), "Expected an array.");
        std::size_t depth = 0;
        path_json.forEachArrayItem([&](JSON step) {
            require(++depth <= 16, "Form path exceeds 16.", "limit-exceeded");
            fields_mask(step, {"resource", "occurrence"});
            resource(step.getDictItem("resource"));
            auto n = number(step.getDictItem("occurrence"));
            require(n >= 0 && n <= 65536 && std::floor(n) == n, "Invalid Form occurrence.");
        });
    };
    std::unordered_map<std::string, RecordSetInfo> validated_sets;
    std::unordered_map<std::string, Capability> region_caps;
    std::size_t record_count = 0;
    for_each_member(root.getDictItem("regions"), [&](const std::string& id, JSON item) {
        unicode(id, true);
        bool shared = !item.getDictItem("recordSet").isNull();
        if (shared)
            fields_mask(item, {"page", "marker", "recordSet", "baselineRefs"});
        else
            fields_mask(item, {"page", "marker", "records"});
        auto page = number(item.getDictItem("page"));
        require(page >= 0 && page < static_cast<double>(page_count) && std::floor(page) == page,
            "Region page must be a physical page index.");
        resource(item.getDictItem("marker"));
        Capability cap;
        if (shared) {
            auto set_id = text(item.getDictItem("recordSet"));
            unicode(set_id, true);
            require(templates.contains(set_id), "Unknown record set.");
            std::unordered_map<std::string, std::string> refs;
            for_each_member(item.getDictItem("baselineRefs"), [&](const std::string& slot, JSON baseline) {
                unicode(slot, true);
                auto baseline_id = text(baseline);
                require(baseline_info.contains(baseline_id), "Unknown baseline reference.");
                refs.emplace(slot, std::move(baseline_id));
            });
            auto set_it = validated_sets.find(set_id);
            if (set_it == validated_sets.end()) {
                const auto& records_json = templates.at(set_id);
                require(records_json.isArray(), "Expected an array.");
                RecordSetInfo info;
                records_json.forEachArrayItem([&](JSON record) {
                    ++info.count;
                    fields_mask(record, {"path", "marker", "baseline", "fill"});
                    resource(record.getDictItem("marker"));
                    validate_path(record.getDictItem("path"));
                    auto fill = text(record.getDictItem("fill"));
                    require(fill == "existing" || fill == "latent" || fill == "none", "Invalid fill capability.");
                    auto slot = text(record.getDictItem("baseline"));
                    int fill_kind = fill == "existing" ? 2 : fill == "latent" ? 1 : 0;
                    if (fill_kind != 0)
                        info.has_fill = true;
                    info.slots.insert(slot);
                    info.slot_fills.emplace(std::move(slot), fill_kind);
                });
                require(info.count > 0, "Empty region.");
                set_it = validated_sets.emplace(set_id, std::move(info)).first;
            }
            const auto& info = set_it->second;
            require(info.count <= 500000 - record_count, "Paint records exceed 500000.", "limit-exceeded");
            record_count += info.count;
            cap.fill = info.has_fill;
            for (const auto& [slot, fill_kind] : info.slot_fills) {
                auto ref_it = refs.find(slot);
                require(ref_it != refs.end(), "Missing baseline reference.");
                const auto& baseline_id = ref_it->second;
                used_baselines.insert(baseline_id);
                const auto& bi = baseline_info.at(baseline_id);
                require((fill_kind == 2) == bi.fills, "Fill capability disagrees with baseline paint.");
                if (fill_kind == 1)
                    require(bi.zero_fill_alpha, "Latent fill has nonzero baseline alpha.");
                cap.stroke = cap.stroke || bi.strokes;
            }
            require(info.slots.size() == refs.size(), "Unused baseline reference.");
        } else {
            auto records_json = item.getDictItem("records");
            require(records_json.isArray(), "Expected an array.");
            std::size_t local_count = 0;
            records_json.forEachArrayItem([&](JSON record) {
                ++local_count;
                require(local_count <= 500000 - record_count, "Paint records exceed 500000.", "limit-exceeded");
                fields_mask(record, {"path", "marker", "baseline", "fill"});
                resource(record.getDictItem("marker"));
                validate_path(record.getDictItem("path"));
                auto fill = text(record.getDictItem("fill"));
                require(fill == "existing" || fill == "latent" || fill == "none", "Invalid fill capability.");
                auto baseline_id = text(record.getDictItem("baseline"));
                auto bi_it = baseline_info.find(baseline_id);
                require(bi_it != baseline_info.end(), "Unknown baseline.");
                used_baselines.insert(baseline_id);
                const auto& bi = bi_it->second;
                require((fill == "existing") == bi.fills, "Fill capability disagrees with baseline paint.");
                if (fill == "latent")
                    require(bi.zero_fill_alpha, "Latent fill has nonzero baseline alpha.");
                cap.stroke = cap.stroke || bi.strokes;
                cap.fill = cap.fill || fill != "none";
            });
            require(local_count > 0, "Empty region.");
            record_count += local_count;
        }
        region_caps.emplace(id, cap);
    });
    require(validated_sets.size() == templates.size(), "Unused record set.");
    require(used_baselines.size() == baseline_info.size(), "Unused baseline.");
    std::unordered_set<std::string> owned;
    std::unordered_map<std::string, Capability> target_caps;
    for (const auto& [id, item] : targets) {
        unicode(id, true);
        Capability cap;
        for (const auto& region : ids(item)) {
            auto rcap = region_caps.find(region);
            require(rcap != region_caps.end(), "Unknown target region.");
            require(owned.insert(region).second, "Region belongs to multiple targets.");
            cap.stroke = cap.stroke || rcap->second.stroke;
            cap.fill = cap.fill || rcap->second.fill;
        }
        target_caps.emplace(id, cap);
    }
    require(owned.size() == region_caps.size(), "Region has no target.");
    std::set<std::pair<std::string, std::string>> bound;
    std::unordered_set<std::string> used_targets;
    static const std::set<std::string> valid_properties {
        "stroke-width", "stroke-color", "stroke-opacity", "fill-color", "fill-opacity", "display"};
    for (const auto& [id, parameter] : parameters) {
        try {
            unicode(id, true);
            auto present = fields(parameter, {"schema", "binding"}, {"value", "family", "key"});
            auto binding = parameter.getDictItem("binding");
            fields(binding, {"targets", "property"});
            auto property = text(binding.getDictItem("property"));
            require(valid_properties.contains(property), "Unsupported property.");
            schema(parameter.getDictItem("schema"), property);
            if (present.contains("value"))
                value(parameter.getDictItem("value"), parameter.getDictItem("schema"), property);
            bool eligible = false;
            for (const auto& target : ids(binding.getDictItem("targets"))) {
                auto tcap = target_caps.find(target);
                require(tcap != target_caps.end(), "Unknown binding target.");
                bool target_eligible = property == "display"
                    || (property.starts_with("stroke-") ? tcap->second.stroke : tcap->second.fill);
                require(target_eligible, "Binding target has no eligible records.");
                eligible = true;
                require(bound.emplace(target, property).second, "Conflicting property bindings.");
                used_targets.insert(target);
            }
            require(eligible, "Empty binding.");
        } catch (const Error& error) {
            throw Error(error.code(), error.what(), "manifest", "/parameters/" + pointer(id));
        }
    }
    require(used_targets.size() == targets.size(), "Every target requires a parameter binding.");
    semantics(parameters);
    if (present.contains("profileSets"))
        profile_sets(root.getDictItem("profileSets"), parameters);
    if (present.contains("groups")) {
        std::set<std::string> grouped;
        for (const auto& group : array(root.getDictItem("groups"))) {
            auto group_fields = fields(group, {"title", "parameters"}, {"description", "details"});
            text(group.getDictItem("title"));
            annotations(group, group_fields);
            for (const auto& id : ids(group.getDictItem("parameters"), false))
                require(parameters.contains(id) && grouped.insert(id).second, "Unknown or repeated UI parameter.");
        }
    }
}
Matrix multiply(const Matrix& a, const Matrix& b)
{
    Matrix result {a[0] * b[0] + a[2] * b[1], a[1] * b[0] + a[3] * b[1], a[0] * b[2] + a[2] * b[3],
        a[1] * b[2] + a[3] * b[3], a[0] * b[4] + a[2] * b[5] + a[4], a[1] * b[4] + a[3] * b[5] + a[5]};
    for (auto n : result)
        require(std::isfinite(n), "Transform arithmetic overflow.", "unsupported-context");
    return result;
}
double uniform_scale(const Matrix& matrix)
{
    double x = std::hypot(matrix[0], matrix[1]), y = std::hypot(matrix[2], matrix[3]);
    require(std::isfinite(x) && std::isfinite(y) && x > 0 && y > 0 && std::abs(x / y - 1) <= 1e-9
            && std::abs((matrix[0] / x) * (matrix[2] / y) + (matrix[1] / x) * (matrix[3] / y)) <= 1e-9,
        "Width binding requires a nonsingular uniform transform.", "unsupported-context");
    return x;
}
}

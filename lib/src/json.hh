#ifndef TOJI_JSON_HH
#define TOJI_JSON_HH

#include "processor.hh"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace toji {
class Json {
public:
    struct Number {
        std::string raw;
    };
    using Array = std::vector<Json>;
    using Object = std::map<std::string, Json, std::less<>>;

    Json() noexcept
        : value_(nullptr)
    {
    }
    static Json boolean(bool value) noexcept { return Json(value); }
    static Json integer(std::int64_t value) { return Json(Number {std::to_string(value)}); }
    static Json number(std::string raw) { return Json(Number {std::move(raw)}); }
    static Json string(std::string value) { return Json(std::move(value)); }
    static Json array(Array value = {}) { return Json(std::move(value)); }
    static Json object(Object value = {}) { return Json(std::move(value)); }

    bool is_null() const noexcept { return std::holds_alternative<std::nullptr_t>(value_); }
    bool is_bool() const noexcept { return std::holds_alternative<bool>(value_); }
    bool is_number() const noexcept { return std::holds_alternative<Number>(value_); }
    bool is_string() const noexcept { return std::holds_alternative<std::string>(value_); }
    bool is_array() const noexcept { return std::holds_alternative<Array>(value_); }
    bool is_object() const noexcept { return std::holds_alternative<Object>(value_); }

    bool as_bool() const;
    const std::string& as_number() const;
    const std::string& as_string() const;
    const Array& as_array() const;
    const Object& as_object() const;

    const Json* find(std::string_view key) const;
    const Json& at_or_null(std::string_view key) const;

    void set(std::string key, Json value);
    void push(Json value);

private:
    explicit Json(bool value) noexcept
        : value_(value)
    {
    }
    explicit Json(Number value) noexcept
        : value_(std::move(value))
    {
    }
    explicit Json(std::string value) noexcept
        : value_(std::move(value))
    {
    }
    explicit Json(Array value) noexcept
        : value_(std::move(value))
    {
    }
    explicit Json(Object value) noexcept
        : value_(std::move(value))
    {
    }

    Array& as_array_mut();
    Object& as_object_mut();

    std::variant<std::nullptr_t, bool, std::string, Number, Array, Object> value_;
};

namespace json {
    Json parse(std::string_view bytes, const std::string& source, std::size_t byte_limit = json_limit);
    Json parse_trusted(std::string_view bytes);
    std::string encode(const Json& value, std::size_t limit);
    std::string quote(std::string_view text);
    std::string sanitize_controls(std::string_view text);
}
}
#endif

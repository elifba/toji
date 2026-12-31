#ifndef TOJI_PROCESSOR_HH
#define TOJI_PROCESSOR_HH

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

namespace toji {
namespace detail {
    [[noreturn]] void fail(std::string_view, std::string_view code = "invalid-contract");
    inline void require(bool ok, std::string_view message, std::string_view code = "invalid-contract")
    {
        if (!ok) [[unlikely]]
            fail(message, code);
    }
}
inline constexpr std::size_t pdf_limit = std::size_t {128} * 1024 * 1024;
inline constexpr std::size_t pipeline_limit = std::size_t {512} * 1024 * 1024;
inline constexpr std::size_t manifest_limit = std::size_t {16} * 1024 * 1024;
inline constexpr std::size_t json_limit = std::size_t {1024} * 1024;
inline constexpr std::size_t recipe_limit = std::size_t {16} * 1024 * 1024;
inline constexpr std::size_t input_limit = 32;

class Error : public std::runtime_error {
public:
    Error(const std::string& code, const std::string& message, const std::string& source = {},
        const std::string& location = {}, const std::string& details = {});
    static Error from_record(
        std::string code, const std::string& message, std::string source, std::string location, std::string raw_record);
    const std::string& code() const { return code_; }
    const std::string& source() const { return source_; }
    const std::string& location() const { return location_; }
    const std::string& json() const { return record; }

private:
    struct RawTag { };
    Error(RawTag, std::string code, const std::string& message, std::string source, std::string location,
        std::string raw_record);

    std::string code_, source_, location_;
    std::string record;
};
}
#endif

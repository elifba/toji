#ifndef TOJI_PROCESSOR_HH
#define TOJI_PROCESSOR_HH

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

namespace toji {
namespace detail {
    using Matrix = std::array<double, 6>;
    inline constexpr Matrix identity {1, 0, 0, 1, 0, 0};
    Matrix multiply(const Matrix&, const Matrix&);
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
    const std::string& code() const { return code_; }
    const std::string& source() const { return source_; }
    const std::string& json() const { return record; }

private:
    std::string code_, source_;
    std::string record;
};
}
#endif

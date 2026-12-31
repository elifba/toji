#ifndef TOJI_PROCESSOR_HH
#define TOJI_PROCESSOR_HH

#include <array>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace toji {
namespace detail {
    class Engine;
    struct Index;
    struct Previews;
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
inline constexpr std::size_t locator_limit = std::size_t {128} * 1024 * 1024;
inline constexpr std::size_t json_limit = std::size_t {1024} * 1024;
inline constexpr std::size_t recipe_limit = std::size_t {16} * 1024 * 1024;
inline constexpr std::size_t input_limit = 32;
inline constexpr std::size_t page_limit = 10000;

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

// Owns validated bytes. Operations leave this document and its input unchanged.
class Document {
public:
    static Document read(std::string bytes);
    const std::string& pdf() const { return *bytes; }
    const std::string& describe() const { return *description; }
    bool prepared() const { return has_paint; }
    bool has_manifest() const { return has_contract; }
    Document style(const std::string& overrides) const;
    Document style(const std::string& overrides, const std::string& reset) const;
    Document reset(const std::optional<std::string>& ids = std::nullopt) const;
    Document extract(const std::string& pages) const;
    std::string preview(std::size_t page) const;
    std::size_t cached_bytes() const noexcept;

private:
    friend class detail::Engine;
    enum class Change : unsigned char { style, reset, reset_all };
    Document(std::string bytes, std::string description, bool manifest, bool prepared,
        std::shared_ptr<const detail::Index> index, std::shared_ptr<const detail::Previews> previews);
    Document change(const std::string& request, Change, const std::string& reset = "[]") const;
    std::shared_ptr<const std::string> bytes;
    std::shared_ptr<const std::string> description;
    bool has_contract, has_paint;
    std::shared_ptr<const detail::Index> index;
    std::shared_ptr<const detail::Previews> previews;
};

struct Artifact {
    Document document;
    std::string provenance;
};
Artifact compose(const std::string& plan, const std::map<std::string, std::string>& inputs);
}
#endif

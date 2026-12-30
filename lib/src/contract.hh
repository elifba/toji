#ifndef TOJI_CONTRACT_HH
#define TOJI_CONTRACT_HH

#include "processor.hh"
#include <array>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <qpdf/JSON.hh>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace toji {
struct Resolution;
}

namespace toji::detail {
inline constexpr char manifest_pdf_version[] = "1.7";
struct BoundInput {
    const std::string& bytes;
    const Document* document {nullptr};
};
using Bindings = std::map<std::string, BoundInput>;
Bindings bind_inputs(const std::map<std::string, std::string>&);
Artifact compose_bound(const std::string& plan, const Bindings& inputs);
Resolution resolve_recipe_bound(const std::string& recipe, const Bindings& inputs, bool force);
using Matrix = std::array<double, 6>;
inline constexpr Matrix identity {1, 0, 0, 1, 0, 0};
[[noreturn]] void fail(std::string_view, std::string_view code = "invalid-contract");
inline void require(bool ok, std::string_view message, std::string_view code = "invalid-contract")
{
    if (!ok) [[unlikely]]
        fail(message, code);
}
std::string pointer(const std::string&);
JSON parse(const std::string&, const std::string& source, std::size_t limit = json_limit);
JSON parse_validated(std::string_view bytes);
void identifier(const std::string&, std::string_view code = "invalid-contract");
std::string text(JSON);
double number(JSON);
double pdf_number(std::string_view);
std::string decimal(double);
std::vector<JSON> array(JSON);
std::map<std::string, JSON> object(JSON);
template <class Function> void for_each_member(JSON item, Function&& fn)
{
    require(item.isDictionary(), "Expected an object.");
    item.forEachDictItem([&](const std::string& raw, JSON child) {
        if (raw.find('\\') == raw.npos)
            fn(raw, child);
        else
            fn(text(JSON::parse("\"" + raw + "\"")), child);
    });
}
bool empty_array(JSON);
bool empty_object(JSON);
bool has_member(JSON, std::string_view key);
JSON member(JSON, const std::string& key);
std::uint64_t fields_mask(
    JSON, std::initializer_list<std::string_view> required, std::initializer_list<std::string_view> optional = {});
std::set<std::string> fields(JSON, const std::set<std::string>& required, const std::set<std::string>& optional = {});
void annotations(JSON, const std::set<std::string>& present);
JSON dictionary(std::initializer_list<std::pair<std::string, JSON>>);
std::string encode(JSON, std::size_t limit, std::size_t& remaining);
std::string encode(JSON, std::size_t limit);
std::string flate_fast(std::string_view data, std::size_t max_bytes, std::size_t& remaining);
bool equal(JSON, JSON);
std::string sha256(std::string_view);
bool blank(const std::string&);
void publication(JSON, const std::string& source = "manifest");
template <class Function> auto request_at(const std::string& location, Function operation)
{
    try {
        return operation();
    } catch (const Error& error) {
        throw Error(
            error.code() == "invalid-contract" ? "invalid-request" : error.code(), error.what(), "request", location);
    }
}
std::vector<JSON> locators(JSON manifest, JSON region);
std::string baseline_ref(JSON region, JSON locator);
void validate_png_ihdr(std::string_view header, std::uint32_t max_edge, std::size_t max_pixels,
    std::string_view size_message, std::string_view invalid_message);
JSON png_metadata(std::string_view bytes);
JSON canonical_value(JSON);
void value(JSON, JSON schema, const std::string& property);
void schema(JSON, const std::string& property);
void semantics(const std::map<std::string, JSON>& parameters, const std::string& source = "manifest");
void profile_sets(JSON, const std::map<std::string, JSON>& parameters);
void page_metadata(JSON);
std::string pdf_title(JSON);
void document_metadata(JSON, std::size_t pages);
bool annotated(JSON pages);
void manifest(JSON, std::size_t pages);
Matrix multiply(const Matrix&, const Matrix&);
double uniform_scale(const Matrix&);
}
#endif

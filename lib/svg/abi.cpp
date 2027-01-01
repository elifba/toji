#include "imprinter.hh"
#include "json.hh"
#include <algorithm>
#include <cairo.h>
#include <cstddef>
#include <cstdint>
#include <fontconfig/fontconfig.h>
#include <librsvg/rsvg.h>
#include <libxml/parser.h>
#include <new>
#include <pango/pangocairo.h>
#include <string>
#include <unordered_map>

namespace {
struct SvgResult {
    std::uint32_t status {0};
    std::string primary;
    std::string secondary;
};

std::unordered_map<std::uint64_t, SvgResult>& results()
{
    static std::unordered_map<std::uint64_t, SvgResult> table;
    return table;
}

std::uint64_t store_result(SvgResult result) noexcept
{
    try {
        static std::uint64_t next_handle = 1;
        const std::uint64_t handle = next_handle++;
        results().emplace(handle, std::move(result));
        return handle;
    } catch (...) {
        return 0;
    }
}

SvgResult* find_result(std::uint64_t handle) noexcept
{
    try {
        auto& table = results();
        const auto it = table.find(handle);
        return it == table.end() ? nullptr : &it->second;
    } catch (...) {
        return nullptr;
    }
}

std::string as_string(const std::uint8_t* ptr, std::size_t len)
{
    if (!ptr || len == 0)
        return {};
    return std::string(reinterpret_cast<const char*>(ptr), len);
}

std::uint64_t store_error(std::uint32_t status, const char* fallback_message) noexcept
{
    try {
        SvgResult out;
        out.status = status;
        out.primary = fallback_message;
        return store_result(std::move(out));
    } catch (...) {
        return 0;
    }
}
}

extern "C" {
std::uint64_t toji_svg_render(const std::uint8_t* svg_ptr, std::size_t svg_len, const std::uint8_t* targets_ptr,
    std::size_t targets_len, double width, bool has_width, double height, bool has_height, double dpi) noexcept
{
    try {
        SvgResult out;
        toji::ImprintOptions options;
        if (has_width)
            options.width = width;
        if (has_height)
            options.height = height;
        options.dpi = dpi;
        auto artwork = toji::render_svg(as_string(svg_ptr, svg_len), as_string(targets_ptr, targets_len), options);
        out.status = 0;
        out.primary = std::move(artwork.pdf);
        out.secondary = std::move(artwork.layout);
        return store_result(std::move(out));
    } catch (const toji::Error& error) {
        return store_error(1, error.json().c_str());
    } catch (const std::bad_alloc&) {
        return store_error(1, R"({"code":"limit-exceeded","message":"Imprinter allocation failed."})");
    } catch (const std::exception& error) {
        return store_error(2, error.what());
    } catch (...) {
        return store_error(2, "SVG rendering failed.");
    }
}

std::uint32_t toji_svg_status(std::uint64_t handle) noexcept
{
    auto* result = find_result(handle);
    return result ? result->status : 2;
}

std::uint32_t toji_svg_copy(
    std::uint64_t handle, std::uint32_t kind, std::uint32_t offset, std::uint8_t* out_ptr, std::size_t out_len) noexcept
{
    if (kind > 1)
        return 0;
    auto* result = find_result(handle);
    if (!result)
        return 0;
    const auto& src = kind == 0 ? result->primary : result->secondary;
    if (!out_ptr || out_len == 0)
        return static_cast<std::uint32_t>(src.size());
    const std::size_t start = offset;
    if (start >= src.size())
        return 0;
    const auto count = std::min<std::size_t>(out_len, src.size() - start);
    std::copy_n(src.data() + start, count, reinterpret_cast<char*>(out_ptr));
    return static_cast<std::uint32_t>(count);
}

void toji_svg_free(std::uint64_t handle) noexcept
{
    if (handle == 0)
        return;
    try {
        results().erase(handle);
    } catch (...) { // NOLINT(bugprone-empty-catch) -- Handle cleanup cannot throw across the C ABI boundary.
    }
}

std::uint64_t toji_svg_versions() noexcept
{
    try {
        SvgResult out;
        auto info = toji::Json::object();
        const auto rsvg = std::to_string(rsvg_major_version) + '.' + std::to_string(rsvg_minor_version) + '.'
            + std::to_string(rsvg_micro_version);
        info.set("cairo", toji::Json::string(cairo_version_string()));
        info.set("librsvg", toji::Json::string(rsvg));
        info.set("libxml", toji::Json::string(xmlParserVersion));
        info.set("pango", toji::Json::string(pango_version_string()));
        info.set("fontconfig", toji::Json::integer(FcGetVersion()));
        out.status = 0;
        out.primary = toji::json::encode(info, toji::json_limit);
        return store_result(std::move(out));
    } catch (...) {
        return 0;
    }
}

void toji_svg_cleanup() noexcept
{
    try {
        pango_cairo_font_map_set_default(nullptr);
        FcFini();
    } catch (...) { // NOLINT(bugprone-empty-catch) -- Cleanup cannot throw across the C ABI boundary.
    }
}
}

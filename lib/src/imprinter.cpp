#include "imprinter/internal.hh"
#include "json.hh"
#include "session.hh"
#include <array>
#include <charconv>
#include <cmath>
#include <new>
#include <stdexcept>

namespace toji {
namespace {
    using namespace detail;

    Json json_number(double value)
    {
        require(std::isfinite(value), "Unrepresentable layout number.", "imprinter-error");
        if (value == 0.0)
            value = 0.0;
        std::array<char, 32> buffer {};
        auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        require(error == std::errc {}, "Cannot serialize layout number.", "imprinter-error");
        return Json::number(std::string(buffer.data(), end));
    }

    // Cairo uses a top-left origin. Express positions and clips in PDF page space.
    Json layout(const imprinter::RenderedLayers& layers)
    {
        auto runs = Json::array();
        for (const auto& run : layers.runs) {
            auto item = Json::object();
            item.set("target", Json::string(run.target));
            if (run.instanced.empty()) {
                item.set("page", Json::integer(static_cast<std::int64_t>(run.page_idx)));
            } else {
                auto placements = Json::array();
                for (const auto& use : run.instanced) {
                    const auto page = layers.template_pages.at(use.template_idx);
                    auto clips = Json::array();
                    for (const auto& clip : use.clips) {
                        auto quad = Json::array();
                        for (std::size_t i = 0; i < clip.size(); i += 2) {
                            quad.push(json_number(clip[i]));
                            quad.push(json_number(layers.height - clip[i + 1]));
                        }
                        clips.push(std::move(quad));
                    }
                    auto placement = Json::object();
                    placement.set("page", Json::integer(static_cast<std::int64_t>(page)));
                    placement.set("x", json_number(use.dx));
                    placement.set("y", json_number(-use.dy));
                    placement.set("clips", std::move(clips));
                    placements.push(std::move(placement));
                }
                item.set("placements", std::move(placements));
            }
            runs.push(std::move(item));
        }
        auto root = Json::object();
        root.set("width", json_number(layers.width));
        root.set("height", json_number(layers.height));
        root.set("runs", std::move(runs));
        return root;
    }
}

Artwork render_svg(const std::string& svg, const std::string& targets, const ImprintOptions& options)
{
    try {
        imprinter::Targets selected;
        const auto parsed = json::parse_trusted(targets);
        for (const auto& [id, definition] : parsed.as_object()) {
            const auto& display = definition.at_or_null("display");
            auto& target = selected[id];
            target.visible = display.is_null() || display.as_string() != "none";
            for (const auto& selector : definition.at_or_null("selectors").as_array())
                target.selectors.push_back(selector.as_string());
        }
        auto layers = imprinter::render(svg, selected, options);
        return {std::move(layers.pdf), json::encode(layout(layers), pdf_limit)};
    } catch (const Error&) {
        throw;
    } catch (const std::bad_alloc&) {
        throw Error("limit-exceeded", "Imprinter allocation failed.");
    } catch (const std::exception& error) {
        throw Error("imprinter-error", error.what());
    }
}

std::string imprint(const std::string& svg, const std::string& declaration, const ImprintOptions& options)
{
    try {
        Session session;
        const auto targets = session.declaration(declaration, options.preview);
        const auto artwork = render_svg(svg, targets, options);
        return session.imprint(artwork.pdf, artwork.layout);
    } catch (const Error&) {
        throw;
    } catch (const std::bad_alloc&) {
        throw Error("limit-exceeded", "Imprinter allocation failed.");
    }
}
}

#include "contract.hh"
#include "imprinter/internal.hh"
#include <new>

namespace toji {
namespace {
    using namespace detail;

    // Cairo uses a top-left origin. Express positions and clips in PDF page space.
    JSON layout(const imprinter::RenderedLayers& layers)
    {
        auto number = [](double n) { return JSON::makeNumber(decimal(n)); };
        auto runs = JSON::makeArray();
        for (const auto& run : layers.runs) {
            auto item = dictionary({{"target", JSON::makeString(run.target)}});
            if (run.instanced.empty()) {
                item.addDictionaryMember("page", JSON::makeInt(static_cast<long long>(run.page_idx)));
            } else {
                auto placements = JSON::makeArray();
                for (const auto& use : run.instanced) {
                    const auto page = layers.template_pages.at(use.template_idx);
                    auto clips = JSON::makeArray();
                    for (const auto& clip : use.clips) {
                        auto quad = JSON::makeArray();
                        for (std::size_t i = 0; i < clip.size(); i += 2) {
                            quad.addArrayElement(number(clip[i]));
                            quad.addArrayElement(number(layers.height - clip[i + 1]));
                        }
                        clips.addArrayElement(quad);
                    }
                    placements.addArrayElement(dictionary({{"page", JSON::makeInt(static_cast<long long>(page))},
                        {"x", number(use.dx)}, {"y", number(-use.dy)}, {"clips", clips}}));
                }
                item.addDictionaryMember("placements", placements);
            }
            runs.addArrayElement(item);
        }
        return dictionary({{"width", number(layers.width)}, {"height", number(layers.height)}, {"runs", runs}});
    }
}
Artwork render_svg(const std::string& svg, const std::string& targets, const ImprintOptions& options)
{
    try {
        imprinter::Targets selected;
        for (const auto& [id, definition] : detail::object(JSON::parse(targets))) {
            auto display = definition.getDictItem("display");
            auto& target = selected[id];
            target.visible = display.isNull() || detail::text(display) != "none";
            for (const auto& selector : detail::array(definition.getDictItem("selectors")))
                target.selectors.push_back(detail::text(selector));
        }
        auto layers = imprinter::render(svg, selected, options);
        return {std::move(layers.pdf), encode(layout(layers), pdf_limit)};
    } catch (const Error&) {
        throw;
    } catch (const std::bad_alloc&) {
        throw Error("limit-exceeded", "Imprinter allocation failed.");
    } catch (const std::exception& error) {
        throw Error("imprinter-error", error.what());
    }
}
}

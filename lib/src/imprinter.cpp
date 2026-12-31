#include "engine.h"
#include "imprinter/internal.hh"
#include "json.hh"
#include <cstdint>
#include <new>
#include <stdexcept>

namespace toji {
namespace {
    using namespace detail;

    const std::uint8_t* bytes_ptr(const std::string& value) noexcept
    {
        return reinterpret_cast<const std::uint8_t*>(value.data());
    }

    class EngineSession {
    public:
        EngineSession()
            : handle_(toji_create())
        {
            if (!handle_ || blood_last_trap_code() != 0)
                throw std::runtime_error("Cannot create the processor session.");
        }
        EngineSession(const EngineSession&) = delete;
        EngineSession& operator=(const EngineSession&) = delete;
        ~EngineSession() { toji_destroy(handle_); }

        std::string take_result() const
        {
            if (blood_last_trap_code() != 0)
                throw std::runtime_error("Processor runtime failure.");
            const auto status = toji_status(handle_);
            if (blood_last_trap_code() != 0)
                throw std::runtime_error("Processor runtime failure.");
            const auto size = toji_copy(handle_, false, nullptr, 0);
            if (blood_last_trap_code() != 0)
                throw std::runtime_error("Processor runtime failure.");
            std::string output(size, '\0');
            if (size != 0) {
                const auto written = toji_copy(handle_, false, reinterpret_cast<std::uint8_t*>(output.data()), size);
                if (blood_last_trap_code() != 0 || written != size)
                    throw std::runtime_error("Incomplete processor result.");
            }
            if (status == 0)
                return output;
            const auto record = json::parse_trusted(output);
            if (status == 2)
                throw std::runtime_error(record.at_or_null("hostError").as_string());
            const auto* details = record.find("details");
            const auto& source = record.at_or_null("source");
            const auto& location = record.at_or_null("location");
            throw Error(record.at_or_null("code").as_string(), record.at_or_null("message").as_string(),
                source.is_string() ? source.as_string() : std::string {},
                location.is_string() ? location.as_string() : std::string {},
                details && !details->is_null() ? json::encode(*details, pipeline_limit) : std::string {});
        }

        std::string declaration(const std::string& bytes, const std::optional<std::string>& preview) const
        {
            toji_declaration(handle_, bytes_ptr(bytes), bytes.size(), preview ? bytes_ptr(*preview) : nullptr,
                preview ? preview->size() : 0, preview.has_value());
            return take_result();
        }

        std::string produce(const std::string& pdf, const std::string& layout) const
        {
            toji_imprint(handle_, bytes_ptr(pdf), pdf.size(), bytes_ptr(layout), layout.size());
            return take_result();
        }

    private:
        std::uint64_t handle_ {0};
    };

    // Cairo uses a top-left origin. Express positions and clips in PDF page space.
    Json layout(const imprinter::RenderedLayers& layers)
    {
        auto number = [](double n) { return Json::number(decimal(n)); };
        auto runs = Json::array();
        for (const auto& run : layers.runs) {
            auto item = Json::object({{"target", Json::string(run.target)}});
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
                            quad.push(number(clip[i]));
                            quad.push(number(layers.height - clip[i + 1]));
                        }
                        clips.push(std::move(quad));
                    }
                    placements.push(Json::object({{"page", Json::integer(static_cast<std::int64_t>(page))},
                        {"x", number(use.dx)}, {"y", number(-use.dy)}, {"clips", std::move(clips)}}));
                }
                item.set("placements", std::move(placements));
            }
            runs.push(std::move(item));
        }
        return Json::object(
            {{"width", number(layers.width)}, {"height", number(layers.height)}, {"runs", std::move(runs)}});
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
    EngineSession session;
    const auto targets = session.declaration(declaration, options.preview);
    const auto artwork = render_svg(svg, targets, options);
    return session.produce(artwork.pdf, artwork.layout);
}
}

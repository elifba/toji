#include "session.hh"
#include "command.hh"
#include "engine.h"

namespace toji::cli {
namespace {
    const std::uint8_t* data(const std::string& s) { return reinterpret_cast<const std::uint8_t*>(s.data()); }

    void check_runtime()
    {
        if (blood_last_trap_code() != 0)
            throw std::runtime_error("Processor runtime failure.");
        check_interrupt();
    }

    std::string copy(std::uint64_t handle, bool provenance)
    {
        auto size = toji_copy(handle, provenance, nullptr, 0);
        check_runtime();
        std::string result(size, '\0');
        if (size != 0) {
            auto written = toji_copy(handle, provenance, reinterpret_cast<std::uint8_t*>(result.data()), size);
            check_runtime();
            if (written != size)
                throw std::runtime_error("Incomplete processor result.");
        }
        return result;
    }
}

Session::Session()
    : handle(toji_create())
{
    if (!handle || blood_last_trap_code() != 0)
        throw std::runtime_error("Cannot create the processor session.");
}
Session::~Session() { toji_destroy(handle); }

void Session::check() const
{
    check_runtime();
    auto status = toji_status(handle);
    check_runtime();
    if (status == 0)
        return;
    auto record = json::parse_trusted(copy(handle, false));
    if (status == 2)
        throw std::runtime_error(record.at_or_null("hostError").as_string());
    auto field = [&](std::string_view name) {
        const auto& value = record.at_or_null(name);
        return value.is_string() ? value.as_string() : std::string {};
    };
    const auto* details = record.find("details");
    throw Error(field("code"), field("message"), field("source"), field("location"),
        details && !details->is_null() ? json::encode(*details, pipeline_limit) : std::string {});
}

std::string Session::result() const
{
    check();
    return copy(handle, false);
}

void Session::open(const std::string& pdf)
{
    document = toji_read(handle, data(pdf), pdf.size());
    check();
}

std::string Session::declaration(const std::string& bytes, const std::optional<std::string>& preview)
{
    toji_declaration(handle, data(bytes), bytes.size(), preview ? data(*preview) : nullptr,
        preview ? preview->size() : 0, preview.has_value());
    return result();
}

std::string Session::imprint(const std::string& pdf, const std::string& layout)
{
    toji_imprint(handle, data(pdf), pdf.size(), data(layout), layout.size());
    return result();
}

bool Session::has_manifest() const
{
    auto found = toji_has_manifest(handle, document);
    check_runtime();
    return found;
}

std::string Session::describe()
{
    toji_describe(handle, document);
    return result();
}

std::string Session::style(const std::string& changes, const std::string& reset)
{
    toji_style(handle, document, data(changes), changes.size(), data(reset), reset.size());
    return result();
}

std::string Session::reset(const std::optional<std::string>& ids)
{
    toji_reset(handle, document, ids ? data(*ids) : nullptr, ids ? ids->size() : 0, ids.has_value());
    return result();
}

std::string Session::extract(const std::string& pages)
{
    toji_extract(handle, document, data(pages), pages.size());
    return result();
}

void Session::input(const std::string& id, const std::string& bytes)
{
    toji_input(handle, data(id), id.size(), data(bytes), bytes.size());
    check();
}

std::string Session::recipe_inputs(const std::string& recipe)
{
    toji_recipe_inputs(handle, data(recipe), recipe.size());
    return result();
}

std::string Session::resolve(const std::string& recipe, bool force)
{
    toji_resolve_recipe(handle, data(recipe), recipe.size(), force);
    return result();
}

std::string Session::compose(const std::string& plan)
{
    toji_compose(handle, data(plan), plan.size());
    return result();
}

std::string Session::provenance() const { return copy(handle, true); }
}

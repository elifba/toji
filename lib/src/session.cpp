#include "session.hh"
#include "engine.h"
#include "json.hh"
#include <stdexcept>

namespace toji::detail {
namespace {
    const std::uint8_t* bytes_ptr(const std::string& s) noexcept
    {
        return reinterpret_cast<const std::uint8_t*>(s.data());
    }
}

Session::Session(InterruptCheck interrupt_check)
    : interrupt_check_(interrupt_check)
    , handle_(toji_create())
{
    if (!handle_ || blood_last_trap_code() != 0) {
        if (handle_)
            toji_destroy(handle_);
        throw std::runtime_error("Cannot create the processor session.");
    }
}

Session::~Session() { toji_destroy(handle_); }

void Session::check_runtime() const
{
    if (blood_last_trap_code() != 0)
        throw std::runtime_error("Processor runtime failure.");
    if (interrupt_check_)
        interrupt_check_();
}

std::string Session::copy(bool provenance) const
{
    const auto size = toji_copy(handle_, provenance, 0, nullptr, 0);
    check_runtime();
    std::string output(size, '\0');
    if (size != 0) {
        const auto written = toji_copy(handle_, provenance, 0, reinterpret_cast<std::uint8_t*>(output.data()), size);
        check_runtime();
        if (written != size)
            throw std::runtime_error("Incomplete processor result.");
    }
    return output;
}

void Session::check() const
{
    check_runtime();
    const auto status = toji_status(handle_);
    check_runtime();
    if (status == 0)
        return;
    const auto raw = copy(false);
    if (status == 2) {
        std::string message = "Processor host failure.";
        try {
            const auto record = json::parse_trusted(raw);
            if (const auto* host_error = record.find("hostError"); host_error && host_error->is_string())
                message = host_error->as_string();
        } catch (const std::exception&) {
            // Malformed host-error JSON must remain a host failure (exit code 2).
            message = "Processor host failure.";
        }
        throw std::runtime_error(message);
    }
    auto record = json::parse_trusted(raw);
    const auto* code_node = record.find("code");
    const auto* message_node = record.find("message");
    if (!code_node || !code_node->is_string() || code_node->as_string().empty() || !message_node
        || !message_node->is_string() || message_node->as_string().empty())
        throw std::runtime_error("Malformed processor error record.");
    auto field = [&](std::string_view name) {
        const auto* value = record.find(name);
        return value && value->is_string() ? value->as_string() : std::string {};
    };
    throw Error::from_record(
        code_node->as_string(), message_node->as_string(), field("source"), field("location"), raw);
}

std::string Session::result() const
{
    check();
    return copy(false);
}

void Session::open(const std::string& pdf)
{
    const auto id = toji_read(handle_, bytes_ptr(pdf), pdf.size());
    check();
    document_ = id;
}

#ifdef TOJI_HAS_IMPRINTER
std::string Session::declaration(const std::string& bytes, const std::optional<std::string>& preview)
{
    toji_declaration(handle_, bytes_ptr(bytes), bytes.size(), preview ? bytes_ptr(*preview) : nullptr,
        preview ? preview->size() : 0, preview.has_value());
    return result();
}

std::string Session::imprint(const std::string& pdf, const std::string& layout)
{
    toji_imprint(handle_, bytes_ptr(pdf), pdf.size(), bytes_ptr(layout), layout.size());
    return result();
}
#endif

bool Session::has_manifest() const
{
    const auto found = toji_has_manifest(handle_, document_);
    check_runtime();
    return found;
}

std::string Session::describe()
{
    toji_describe(handle_, document_);
    return result();
}

std::string Session::style(const std::string& changes, const std::string& reset)
{
    toji_style(handle_, document_, bytes_ptr(changes), changes.size(), bytes_ptr(reset), reset.size());
    return result();
}

std::string Session::reset(const std::optional<std::string>& ids)
{
    toji_reset(handle_, document_, ids ? bytes_ptr(*ids) : nullptr, ids ? ids->size() : 0, ids.has_value());
    return result();
}

std::string Session::extract(const std::string& pages)
{
    toji_extract(handle_, document_, bytes_ptr(pages), pages.size());
    return result();
}

void Session::input(const std::string& id, const std::string& bytes)
{
    toji_input(handle_, bytes_ptr(id), id.size(), bytes_ptr(bytes), bytes.size());
    check();
}

std::string Session::recipe_inputs(const std::string& recipe)
{
    toji_recipe_inputs(handle_, bytes_ptr(recipe), recipe.size());
    return result();
}

std::string Session::resolve(const std::string& recipe, bool force)
{
    toji_resolve_recipe(handle_, bytes_ptr(recipe), recipe.size(), force);
    return result();
}

std::string Session::compose(const std::string& plan)
{
    toji_compose(handle_, bytes_ptr(plan), plan.size());
    return result();
}

std::string Session::provenance() const { return copy(true); }
}

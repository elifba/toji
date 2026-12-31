#ifndef TOJI_COMMAND_HH
#define TOJI_COMMAND_HH
#include "json.hh"
#include "session.hh"
#include <cstddef>
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

namespace toji::cli {
using Session = toji::detail::Session;

class Interrupt final : public std::runtime_error {
public:
    Interrupt()
        : std::runtime_error("Operation cancelled.")
    {
    }
};
struct Arguments {
    std::string input;
    std::map<std::string, std::string> options;
    void validate(
        std::initializer_list<std::string_view> required, std::initializer_list<std::string_view> optional = {}) const;
};

std::string pointer(std::string_view key);
void identifier(const std::string& text, std::string_view code = "invalid-contract");
template <class Function> auto request_at(const std::string& location, Function operation)
{
    try {
        return operation();
    } catch (const Error& error) {
        throw Error(
            error.code() == "invalid-contract" ? "invalid-request" : error.code(), error.what(), "request", location);
    }
}

Session make_session();
std::string read(const std::string&, std::size_t);
std::map<std::string, std::string> bindings(const std::string&);
std::string read_at(const std::string& root, const std::string& file, std::size_t);
void check_directory(const std::string& root);
void check_interrupt();
void signals();
void install(const std::string&, const std::string&, std::string_view suffix = {});
void changed(const Arguments&, const std::string&);
void describe(const Arguments&);
void profiles(const Arguments&);
void verify(const Arguments&);
void apply(const Arguments&);
void resolve(const Arguments&);
void align(const Arguments&);
void recipe_checks(const Json& report, bool jsonl, bool verbose);
void reset(const Arguments&);
void extract(const Arguments&);
void compose(const Arguments&);
void style(const Arguments&);
#ifdef TOJI_HAS_IMPRINTER
void imprint(const Arguments&);
#endif
void version();
}
#endif

#include "command.hh"
#include <iostream>

namespace toji::cli {
void compose(const Arguments& args)
{
    args.validate({"--inputs", "--output"});
    auto plan = read(args.input, json_limit);
    auto paths = bindings(args.options.at("--inputs"));
    auto session = make_session();
    std::size_t remaining = pdf_limit;
    for (const auto& [id, file] : paths) {
        auto bytes = read(file, remaining);
        remaining -= bytes.size();
        session.input(id, bytes);
    }
    auto result = session.compose(plan);
    auto provenance = session.provenance();
    install(args.options.at("--output"), result);
    std::cout << provenance << "\n";
}
}

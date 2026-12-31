#include "command.hh"
#include <optional>

namespace toji::cli {
void reset(const Arguments& args)
{
    args.validate({"--output"}, {"--ids"});
    auto document = make_session();
    document.open(read(args.input, pdf_limit));
    check_interrupt();
    changed(args,
        document.reset(args.options.contains("--ids")
                ? std::optional<std::string>(read(args.options.at("--ids"), json_limit))
                : std::nullopt));
}
}

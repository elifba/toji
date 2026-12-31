#include "command.hh"

namespace toji::cli {
void extract(const Arguments& args)
{
    args.validate({"--pages", "--output"});
    auto document = make_session();
    document.open(read(args.input, pdf_limit));
    changed(args, document.extract(read(args.options.at("--pages"), json_limit)));
}
}

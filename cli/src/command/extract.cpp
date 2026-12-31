#include "command.hh"

namespace toji::cli {
void extract(const Arguments& args)
{
    args.validate({"--pages", "--output"});
    Session document;
    document.open(read(args.input, pdf_limit));
    changed(args, document.extract(read(args.options.at("--pages"), json_limit)));
}
}

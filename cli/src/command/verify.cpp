#include "command.hh"
#include <iostream>

namespace toji::cli {
void verify(const Arguments& args)
{
    args.validate({});
    Session document;
    document.open(read(args.input, pdf_limit));
    check_interrupt();
    if (!document.has_manifest())
        throw Error("missing-contract", "PDF has no toji.json attachment.");
    std::cout << "{\"valid\":true,\"version\":1}\n";
}
}

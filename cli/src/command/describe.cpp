#include "command.hh"
#include <iostream>

namespace toji::cli {
void describe(const Arguments& args)
{
    args.validate({});
    Session document;
    document.open(read(args.input, pdf_limit));
    check_interrupt();
    std::cout << document.describe() << "\n";
}
}

#include "command.hh"
#include <iostream>

namespace toji::cli {
void profiles(const Arguments& args)
{
    args.validate({});
    Session document;
    document.open(read(args.input, pdf_limit));
    auto sets = JSON::parse(document.describe()).getDictItem("profileSets");
    check_interrupt();
    std::cout << detail::encode(sets.isNull() ? JSON::makeArray() : sets, manifest_limit) << '\n';
}
}

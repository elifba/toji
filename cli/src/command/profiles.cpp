#include "command.hh"
#include <iostream>

namespace toji::cli {
void profiles(const Arguments& args)
{
    args.validate({});
    auto document = make_session();
    document.open(read(args.input, pdf_limit));
    const auto described = json::parse_trusted(document.describe());
    const auto* sets = described.find("profileSets");
    check_interrupt();
    std::cout << json::encode(sets && !sets->is_null() ? *sets : Json::array(), manifest_limit) << '\n';
}
}

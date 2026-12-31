#include "command.hh"
#include <utility>
#include <vector>

namespace toji::cli {
void style(const Arguments& args)
{
    args.validate({"--output"}, {"--overrides", "--profile", "--set"});
    bool profile = args.options.contains("--profile");
    if (profile == args.options.contains("--overrides"))
        throw std::runtime_error("Supply exactly one of --overrides and --profile.");
    if (args.options.contains("--set") && !profile)
        throw std::runtime_error("--set requires --profile.");
    Session document;
    document.open(read(args.input, pdf_limit));
    check_interrupt();
    if (!profile) {
        changed(args, document.style(read(args.options.at("--overrides"), json_limit)));
        return;
    }
    auto description = JSON::parse(document.describe());
    if (detail::object(description.getDictItem("parameters")).empty())
        throw Error("missing-contract", "PDF has no editable Toji paint.");
    auto sets = description.getDictItem("profileSets");
    auto available = JSON::makeArray();
    std::vector<std::pair<JSON, JSON>> matches;
    if (!sets.isNull())
        for (const auto& set : detail::array(sets)) {
            auto ids = JSON::makeArray();
            for (const auto& choice : detail::array(set.getDictItem("profiles"))) {
                ids.addArrayElement(choice.getDictItem("id"));
                if (detail::text(choice.getDictItem("id")) == args.options.at("--profile")
                    && (!args.options.contains("--set")
                        || detail::text(set.getDictItem("id")) == args.options.at("--set")))
                    matches.emplace_back(set, choice);
            }
            available.addArrayElement(detail::dictionary({{"set", set.getDictItem("id")}, {"profiles", ids}}));
        }
    if (matches.size() != 1)
        throw std::runtime_error(
            std::string(matches.empty() ? "Unknown profile selection. " : "Ambiguous profile ID. Use --set. ")
            + "Available set and profile IDs: " + detail::encode(available, manifest_limit));
    const auto& [set, choice] = matches.front();
    changed(args,
        document.style(detail::encode(choice.getDictItem("overrides"), json_limit),
            detail::encode(set.getDictItem("parameters"), json_limit)));
}
}

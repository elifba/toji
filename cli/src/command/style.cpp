#include "command.hh"
#include <utility>
#include <vector>

namespace toji::cli {
void style(const Arguments& args)
{
    args.validate({"--output"}, {"--overrides", "--profile", "--set"});
    const bool profile = args.options.contains("--profile");
    if (profile == args.options.contains("--overrides"))
        throw std::runtime_error("Supply exactly one of --overrides and --profile.");
    if (args.options.contains("--set") && !profile)
        throw std::runtime_error("--set requires --profile.");
    auto document = make_session();
    document.open(read(args.input, pdf_limit));
    check_interrupt();
    if (!profile) {
        changed(args, document.style(read(args.options.at("--overrides"), json_limit)));
        return;
    }
    const auto description = json::parse_trusted(document.describe());
    if (description.at_or_null("parameters").as_object().empty())
        throw Error("missing-contract", "PDF has no editable Toji paint.");
    const auto* sets = description.find("profileSets");
    auto available = Json::array();
    std::vector<std::pair<const Json*, const Json*>> matches;
    if (sets && !sets->is_null())
        for (const auto& set : sets->as_array()) {
            auto ids = Json::array();
            for (const auto& choice : set.at_or_null("profiles").as_array()) {
                ids.push(choice.at_or_null("id"));
                if (choice.at_or_null("id").as_string() == args.options.at("--profile")
                    && (!args.options.contains("--set")
                        || set.at_or_null("id").as_string() == args.options.at("--set")))
                    matches.emplace_back(&set, &choice);
            }
            auto entry = Json::object();
            entry.set("set", set.at_or_null("id"));
            entry.set("profiles", std::move(ids));
            available.push(std::move(entry));
        }
    if (matches.size() != 1)
        throw std::runtime_error(
            std::string(matches.empty() ? "Unknown profile selection. " : "Ambiguous profile ID. Use --set. ")
            + "Available set and profile IDs: " + json::encode(available, manifest_limit));
    const auto& [set, choice] = matches.front();
    changed(args,
        document.style(json::encode(choice->at_or_null("overrides"), json_limit),
            json::encode(set->at_or_null("parameters"), json_limit)));
}
}

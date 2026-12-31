#include "command.hh"
#include <iostream>

namespace toji::cli {
void recipe_checks(JSON report, bool jsonl, bool verbose)
{
    for (const auto& input : detail::array(report.getDictItem("inputs"))) {
        if (!jsonl && !verbose && detail::text(input.getDictItem("state")) != "review")
            continue;
        auto event = JSON::makeDictionary();
        for (const auto& [key, value] : detail::object(input))
            event.addDictionaryMember(key, value);
        event.addDictionaryMember("type", JSON::makeString("input"));
        (jsonl ? std::cout : std::cerr) << detail::encode(event, pipeline_limit) << '\n';
    }
}
static void recipe(const Arguments& args, const std::string& operation)
{
    if (operation != "resolve")
        args.validate({"--output"}, {"--root", "--inputs", "--force", "--verbose", "--jsonl"});
    else
        args.validate({}, {"--root", "--inputs", "--force", "--verbose", "--jsonl"});
    const bool mapped = args.options.contains("--inputs");
    if (mapped && args.options.contains("--root"))
        throw std::runtime_error("Use --inputs for explicit bindings or --root for filename lookup.");
    auto recipe = read(args.input, recipe_limit);
    Session session;
    auto definitions = detail::object(JSON::parse(session.recipe_inputs(recipe)));
    std::map<std::string, std::string> paths;
    if (mapped) {
        paths = bindings(args.options.at("--inputs"));
        detail::request_at("/inputs",
            [&] { detail::require(paths.size() == definitions.size(), "Recipe Input bindings do not match."); });
        for (const auto& [id, path] : paths) {
            (void)path;
            detail::request_at("/inputs/" + detail::pointer(id),
                [&] { detail::require(definitions.contains(id), "Unknown Recipe Input binding."); });
        }
    }
    auto root = args.options.contains("--root") ? args.options.at("--root") : ".";
    if (args.options.contains("--root"))
        check_directory(root);
    std::size_t remaining = pdf_limit;
    for (const auto& [id, definition] : definitions) {
        (void)definition;
        auto file = mapped ? paths.at(id) : id;
        try {
            auto bytes = mapped ? read(file, remaining) : read_at(root, file, remaining);
            remaining -= bytes.size();
            session.input(id, bytes);
        } catch (const Interrupt&) {
            throw;
        } catch (const Error& error) {
            auto location = "/inputs/" + detail::pointer(id);
            auto reported = error.source().empty() ? Error(error.code(), error.what(), "request", location) : error;
            auto checks = JSON::makeArray();
            auto diagnostics = JSON::makeArray();
            diagnostics.addArrayElement(JSON::parse(reported.json()));
            checks.addArrayElement(detail::dictionary(
                {{"input", JSON::makeString(id)}, {"state", JSON::makeString("error")}, {"diagnostics", diagnostics}}));
            throw Error(reported.code(), reported.what(), "request", location,
                detail::encode(
                    detail::dictionary({{"state", JSON::makeString("error")}, {"inputs", checks}}), recipe_limit));
        } catch (const std::exception& error) {
            throw std::runtime_error("Cannot bind Recipe Input " + JSON::makeString(id).unparse() + " from "
                + JSON::makeString(file).unparse() + ": " + error.what());
        }
    }
    check_interrupt();
    auto resolved = JSON::parse(session.resolve(recipe, args.options.contains("--force")));
    check_interrupt();
    bool jsonl = args.options.contains("--jsonl");
    recipe_checks(resolved.getDictItem("checks"), jsonl, args.options.contains("--verbose"));
    std::string result;
    if (operation == "resolve")
        result = detail::encode(resolved.getDictItem("plan"), json_limit);
    else if (operation == "align") {
        install(args.options.at("--output"), detail::encode(resolved.getDictItem("aligned"), recipe_limit), "\n");
        result = "{\"ok\":true}";
    } else {
        auto output = session.compose(detail::encode(resolved.getDictItem("plan"), json_limit));
        result = session.provenance();
        install(args.options.at("--output"), output);
    }
    if (jsonl) {
        auto prefix = "{\"type\":\"result\",\"operation\":" + detail::encode(JSON::makeString(operation), json_limit)
            + ",\"result\":";
        detail::require(result.size() <= pipeline_limit - prefix.size() - 1,
            "Serialized JSON exceeds the trusted byte limit.", "limit-exceeded");
        std::cout << prefix << result << "}\n";
    } else
        std::cout << result << '\n';
}
void apply(const Arguments& args) { recipe(args, "apply"); }
void resolve(const Arguments& args) { recipe(args, "resolve"); }
void align(const Arguments& args) { recipe(args, "align"); }
}

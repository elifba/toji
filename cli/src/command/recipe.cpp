#include "command.hh"
#include <iostream>

namespace toji::cli {
void recipe_checks(const Json& report, bool jsonl, bool verbose)
{
    for (const auto& input : report.at_or_null("inputs").as_array()) {
        if (!jsonl && !verbose && input.at_or_null("state").as_string() != "review")
            continue;
        auto event = Json::object();
        for (const auto& [key, value] : input.as_object())
            event.set(key, value);
        event.set("type", Json::string("input"));
        (jsonl ? std::cout : std::cerr) << json::encode(event, pipeline_limit) << '\n';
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
    auto session = make_session();
    const auto parsed_definitions = json::parse_trusted(session.recipe_inputs(recipe));
    const auto& definitions = parsed_definitions.as_object();
    std::map<std::string, std::string> paths;
    if (mapped) {
        paths = bindings(args.options.at("--inputs"));
        for (const auto& [id, path] : paths) {
            (void)path;
            request_at("/inputs/" + pointer(id),
                [&] { detail::require(definitions.contains(id), "Unknown Recipe Input binding."); });
        }
        request_at("/inputs",
            [&] { detail::require(paths.size() == definitions.size(), "Recipe Input bindings do not match."); });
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
            auto location = "/inputs/" + pointer(id);
            const bool normalize = error.source().empty() || error.location().empty();
            auto reported = normalize ? Error(error.code(), error.what(), "request", location) : error;
            auto checks = Json::array();
            auto diagnostics = Json::array();
            diagnostics.push(json::parse_trusted(reported.json()));
            auto entry = Json::object();
            entry.set("input", Json::string(id));
            entry.set("state", Json::string("error"));
            entry.set("diagnostics", std::move(diagnostics));
            checks.push(std::move(entry));
            auto report = Json::object();
            report.set("state", Json::string("error"));
            report.set("inputs", std::move(checks));
            throw Error(reported.code(), reported.what(), reported.source(), reported.location(),
                json::encode(report, recipe_limit));
        } catch (const std::exception& error) {
            throw std::runtime_error(
                "Cannot bind Recipe Input " + json::quote(id) + " from " + json::quote(file) + ": " + error.what());
        }
    }
    check_interrupt();
    const auto resolved = json::parse_trusted(session.resolve(recipe, args.options.contains("--force")));
    check_interrupt();
    const bool jsonl = args.options.contains("--jsonl");
    recipe_checks(resolved.at_or_null("checks"), jsonl, args.options.contains("--verbose"));
    std::string result;
    if (operation == "resolve")
        result = json::encode(resolved.at_or_null("plan"), json_limit);
    else if (operation == "align") {
        install(args.options.at("--output"), json::encode(resolved.at_or_null("aligned"), recipe_limit), "\n");
        result = "{\"ok\":true}";
    } else {
        auto output = session.compose(json::encode(resolved.at_or_null("plan"), json_limit));
        result = session.provenance();
        install(args.options.at("--output"), output);
    }
    if (jsonl) {
        auto prefix = "{\"type\":\"result\",\"operation\":" + json::quote(operation) + ",\"result\":";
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

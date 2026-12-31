#include "command.hh"
#include <iostream>
#include <map>
#include <string_view>

static constexpr std::string_view usage = "Usage: toji COMMAND INPUT [OPTIONS]";
static constexpr std::string_view help
    = R"(
       toji --help
       toji --version

Commands and required options:
  describe PDF
  profiles PDF
  verify PDF
  style PDF --output PDF (--overrides JSON | --profile ID [--set ID])
  reset PDF --output PDF [--ids JSON]
  extract PDF --output PDF --pages JSON
  compose PLAN --output PDF --inputs JSON
  apply RECIPE --output PDF
  resolve RECIPE
  align RECIPE --output JSON
)"
#ifdef TOJI_HAS_IMPRINTER
      R"(  imprint SVG --output PDF --declaration JSON
)"
#endif
      R"(
Recipe options: [--inputs JSON | --root DIRECTORY] [--force] [--verbose] [--jsonl]
)"
#ifdef TOJI_HAS_IMPRINTER
      R"(Imprint options: [--width PIXELS] [--height PIXELS] [--dpi DPI] [--preview PNG]
)"
#endif
    ;

static bool valueless_flag(std::string_view key) { return key == "--force" || key == "--verbose" || key == "--jsonl"; }

static int run(int argc, char* argv[])
{
    const auto operation = argc > 1 ? std::string_view(argv[1]) : std::string_view {};
    const bool recipe = operation == "apply" || operation == "resolve" || operation == "align";
    bool jsonl = false;
    for (int i = 3; recipe && i < argc; ++i) {
        const std::string_view key = argv[i];
        jsonl = jsonl || key == "--jsonl";
        if (key.starts_with("--") && !valueless_flag(key))
            ++i;
    }
    try {
        auto failure = [jsonl](toji::Json record) {
            if (jsonl) {
                const auto& details = record.at_or_null("details");
                if (!details.at_or_null("inputs").is_null())
                    toji::cli::recipe_checks(details, true, true);
                record.set("type", toji::Json::string("error"));
            }
            const auto& code = record.at_or_null("code");
            if (code.is_string() && code.as_string() == "review-required")
                record.set("message",
                    toji::Json::string(
                        "Review the Input diagnostics. Retry with --force only if you accept the changed PDFs."));
            (jsonl ? std::cout : std::cerr) << toji::json::encode(record, toji::pipeline_limit) << '\n';
        };
        try {
            using namespace toji::cli;
            signals();
            if (argc == 2 && operation == "--help") {
                std::cout << usage << help;
                return 0;
            }
            if (argc == 2 && operation == "--version") {
                version();
                return 0;
            }
            if (argc < 3)
                throw std::runtime_error(std::string(usage));
#ifndef TOJI_HAS_IMPRINTER
            if (operation == "imprint")
                throw std::runtime_error("SVG production is disabled in this build.");
#endif
            const std::map<std::string_view, void (*)(const Arguments&)> commands {{"describe", describe},
                {"profiles", profiles}, {"verify", toji::cli::verify}, {"apply", apply}, {"reset", reset},
                {"extract", extract}, {"compose", compose}, {"resolve", resolve}, {"align", align}, {"style", style}
#ifdef TOJI_HAS_IMPRINTER
                ,
                {"imprint", imprint}
#endif
            };
            auto command = commands.find(operation);
            if (command == commands.end())
                throw std::runtime_error("Unknown command.");
            Arguments args {argv[2], {}};
            for (int i = 3; i < argc; ++i) {
                std::string key = argv[i];
                if (valueless_flag(key)) {
                    if (!args.options.emplace(key, "").second)
                        throw std::runtime_error("Invalid or duplicate option.");
                } else {
                    if (i + 1 >= argc || !key.starts_with("--"))
                        throw std::runtime_error("Invalid or duplicate option.");
                    ++i;
                    if (!args.options.emplace(key, argv[i]).second)
                        throw std::runtime_error("Invalid or duplicate option.");
                }
            }
            command->second(args);
            return 0;
        } catch (const toji::cli::Interrupt& error) {
            if (jsonl) {
                auto record = toji::Json::object();
                record.set("code", toji::Json::string("cancelled"));
                record.set("message", toji::Json::string(error.what()));
                failure(std::move(record));
            } else
                std::cerr << "toji: " << error.what() << '\n';
            return 130;
        } catch (const toji::Error& error) {
            auto parsed = toji::json::parse_trusted(error.json());
            if (operation == "verify") {
                auto wrapper = toji::Json::object();
                wrapper.set("valid", toji::Json::boolean(false));
                wrapper.set("error", parsed);
                std::cout << toji::json::encode(wrapper, toji::pipeline_limit) << '\n';
            }
            failure(std::move(parsed));
            return 1;
        } catch (const std::exception& error) {
            if (jsonl) {
                auto record = toji::Json::object();
                record.set("code", toji::Json::string("host-error"));
                record.set("message", toji::Json::string(error.what()));
                failure(std::move(record));
            } else
                std::cerr << "toji: " << toji::json::sanitize_controls(error.what()) << '\n';
            return 2;
        }
    } catch (...) {
        if (jsonl)
            std::cout << "{\"type\":\"error\",\"code\":\"host-error\",\"message\":\"CLI operation failed.\"}\n";
        else
            std::cerr << "toji: Operation failed.\n";
        return 2;
    }
}

int main(int argc, char* argv[])
{
    auto status = run(argc, argv);
    std::cout.flush();
    if (!std::cout.good()) {
        std::cerr << "toji: Cannot write stdout.\n";
        return 2;
    }
    return status;
}

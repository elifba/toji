#include "command.hh"
#include "imprinter.hh"
#include <charconv>
#include <cmath>
#include <fontconfig/fontconfig.h>
#include <pango/pangocairo.h>

namespace toji::cli {
namespace {
    // Release process-owned font caches without resetting Cairo's still-shared objects.
    struct RendererCaches {
        ~RendererCaches()
        {
            pango_cairo_font_map_set_default(nullptr);
            FcFini();
        }
    };
}
void imprint(const Arguments& args)
{
    args.validate({"--declaration", "--output"}, {"--width", "--height", "--dpi", "--preview"});
    ImprintOptions options;
    auto dimension = [&](const std::string& key) {
        const auto& bytes = args.options.at(key);
        double n {};
        auto [end, error] = std::from_chars(bytes.data(), bytes.data() + bytes.size(), n);
        if (error != std::errc {} || end != bytes.data() + bytes.size() || !std::isfinite(n) || n <= 0)
            throw std::runtime_error("Invalid " + key + ": expected a finite positive number.");
        return n;
    };
    if (args.options.contains("--width"))
        options.width = dimension("--width");
    if (args.options.contains("--height"))
        options.height = dimension("--height");
    if (args.options.contains("--dpi"))
        options.dpi = dimension("--dpi");
    std::optional<std::string> preview;
    if (args.options.contains("--preview"))
        preview = read(args.options.at("--preview"), pdf_limit);
    auto svg = read(args.input, pdf_limit);
    Session session;
    auto targets = session.declaration(read(args.options.at("--declaration"), json_limit), preview);
    RendererCaches caches;
    auto artwork = render_svg(svg, targets, options);
    changed(args, session.imprint(artwork.pdf, artwork.layout));
}
}

#ifndef TOJI_IMPRINTER_HH
#define TOJI_IMPRINTER_HH

#include <optional>
#include <string>

namespace toji {
struct ImprintOptions {
    std::optional<double> width, height;
    double dpi {96};
};
struct Artwork {
    std::string pdf, layout;
};
Artwork render_svg(const std::string& svg, const std::string& targets, const ImprintOptions& = {});
}
#endif

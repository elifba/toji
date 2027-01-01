#ifndef TOJI_PREPARE_HH
#define TOJI_PREPARE_HH

#include "processor.hh"
#include <optional>
#include <string>

namespace toji {
struct PrepareOptions {
    std::optional<double> width, height;
    double dpi {96};
    std::optional<std::string> preview;
};
struct Artwork {
    std::string pdf, layout;
};
Artwork render_svg(const std::string& svg, const std::string& targets, const PrepareOptions& = {});
std::string prepare(const std::string& svg, const std::string& declaration, const PrepareOptions& = {});
}
#endif

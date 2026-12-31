#ifndef TOJI_IMPRINTER_INTERNAL_HH
#define TOJI_IMPRINTER_INTERNAL_HH

#include "imprinter.hh"
#include <array>
#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace toji::imprinter {
struct Target {
    bool visible {true};
    std::vector<std::string> selectors;
};
using Targets = std::map<std::string, Target>;
using ClipBox = std::array<double, 8>;
struct UsePlacement {
    std::size_t template_idx {0};
    double dx {0};
    double dy {0};
    std::vector<ClipBox> clips;
};
struct RenderedRun {
    std::string target;
    std::size_t page_idx {0}; // valid when instanced.empty()
    std::vector<UsePlacement> instanced; // nonempty => assemble from rendered templates
};
struct RenderedLayers {
    double width {0};
    double height {0};
    std::string pdf;
    std::vector<RenderedRun> runs;
    std::vector<std::size_t> template_pages; // page index in `pdf` for each unique template
};
RenderedLayers render(const std::string& svg, const Targets& targets, const ImprintOptions&);
}
#endif

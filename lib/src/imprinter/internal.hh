#ifndef TOJI_IMPRINTER_INTERNAL_HH
#define TOJI_IMPRINTER_INTERNAL_HH

#include "imprinter.hh"
#include <cstddef>
#include <qpdf/JSON.hh>
#include <qpdf/QPDF.hh>
#include <string>
#include <unordered_map>
#include <vector>

namespace toji::imprinter {
struct CaptureBudget {
    std::size_t remaining {pdf_limit}, visits {0}, records {0}, metadata {0};
    std::unordered_map<std::string, std::string> baselines;
};
struct RenderedLayers {
    double width {0};
    double height {0};
    std::string pdf;
    std::vector<std::string> targets;
};
RenderedLayers render(const std::string& svg, JSON targets, const ImprintOptions&);
void annotate(QPDF&, QPDFObjectHandle form, JSON manifest, JSON definition, const std::string& target,
    const std::string& region, const std::string& resource, CaptureBudget&);
}
#endif

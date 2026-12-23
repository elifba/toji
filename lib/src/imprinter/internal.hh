#ifndef TOJI_IMPRINTER_INTERNAL_HH
#define TOJI_IMPRINTER_INTERNAL_HH

#include "imprinter.hh"
#include <array>
#include <cstddef>
#include <memory>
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
struct ClipBox {
    bool is_rect {true};
    std::array<double, 8> p {}; // is_rect: {x, y, w, h, 0,0,0,0}; else {x0,y0,x1,y1,x2,y2,x3,y3} in Cairo top-down pt
    bool operator==(const ClipBox&) const noexcept = default;
};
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
class InstancedEmitter {
public:
    virtual ~InstancedEmitter() = default;
    virtual void emit_run(std::size_t run_idx, const RenderedRun& run, const std::string& region,
        const std::string& resource, QPDFObjectHandle objects, std::string& page_content) = 0;
};
RenderedLayers render(const std::string& svg, JSON targets, const ImprintOptions&);
void annotate(QPDF&, QPDFObjectHandle form, JSON manifest, JSON definition, const std::string& target,
    const std::string& region, const std::string& resource, CaptureBudget&);
std::unique_ptr<InstancedEmitter> create_instanced_emitter(QPDF& document,
    const std::vector<QPDFObjectHandle>& template_forms, const RenderedLayers& rendered, JSON manifest,
    JSON targets_def, CaptureBudget& budget);
}
#endif

#ifndef TOJI_PROCESSOR_ENGINE_HH
#define TOJI_PROCESSOR_ENGINE_HH

#include "content.hh"
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <qpdf/QPDF.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace toji::detail {
using Object = QPDFObjectHandle;
inline constexpr std::size_t stream_limit = std::size_t {32} * 1024 * 1024;
struct Budget {
    std::size_t remaining {pipeline_limit}, visits {0};
    std::size_t locator_remaining {locator_limit};
    void consume(std::size_t n)
    {
        require(n <= remaining, "Pipeline bytes exceed 512 MiB.", "limit-exceeded");
        remaining -= n;
    }
};
struct OutlineInput {
    std::string id, title;
    QPDF& document;
    const std::vector<QPDFPageObjectHelper>& pages;
    std::vector<std::pair<std::size_t, std::size_t>> retained;
};
void compose_outlines(QPDF&, const std::vector<OutlineInput>&, Budget&);
struct ObjGenHash {
    std::size_t operator()(const QPDFObjGen& gen) const noexcept
    {
        return (static_cast<std::size_t>(static_cast<unsigned int>(gen.getObj())) << 16U)
            ^ static_cast<std::size_t>(static_cast<unsigned int>(gen.getGen()));
    }
};
struct PathRef {
    std::shared_ptr<const Content> content;
    std::uint32_t start {0};
    std::uint32_t end {0};
    std::uint64_t hash {0};
};
struct PathHashKey {
    Matrix matrix {};
    std::uint64_t hash {0};
    bool operator==(const PathHashKey& other) const noexcept { return hash == other.hash && matrix == other.matrix; }
};
struct PathHashKeyHash {
    std::size_t operator()(const PathHashKey& key) const noexcept
    {
        std::size_t h = static_cast<std::size_t>(key.hash ^ (key.hash >> 32U));
        for (double value : key.matrix) {
            std::uint64_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            h ^= std::hash<std::uint64_t> {}(bits) + 0x9e3779b97f4a7c15ULL + (h << 6U) + (h >> 2U);
        }
        return h;
    }
};
struct Index {
    std::unordered_map<std::string_view, std::shared_ptr<const Content>> contents;
    std::size_t bytes {0};
};
struct Previews {
    std::vector<std::string> pages;
    std::map<std::string, std::shared_ptr<const std::string>> images;
    std::size_t bytes {0};
};
struct State {
    Matrix matrix {identity};
    bool normal {true}, mask {false}, stroke_overprint {false}, fill_overprint {false}, groups {true};
    bool alpha_shape {false}, optional_content {false};
    bool colors_supported {true};
    bool supported() const
    {
        return normal && !mask && !stroke_overprint && !fill_overprint && !alpha_shape && !optional_content && groups;
    }
};
struct Step {
    std::string resource;
    std::size_t occurrence {};
    auto operator<=>(const Step&) const = default;
};
struct FormVisitKey {
    int obj {0};
    int gen {0};
    Matrix matrix {};
    double unit {1};
    std::size_t shape {0};
    std::vector<Step> path;
    std::uint8_t flags {0};
    bool track_latent {false};
    auto operator<=>(const FormVisitKey&) const = default;
};
struct OwnedPathRef {
    Matrix matrix {};
    PathRef ref;
};
struct ValidatedForm {
    std::size_t consumed_bytes {0};
    std::size_t visits {0};
    std::vector<std::pair<std::size_t, double>> matched;
    std::vector<OwnedPathRef> fills;
    std::vector<OwnedPathRef> latents;
    std::optional<Object> copy;
};
enum class FillKind : std::uint8_t { none, latent, existing };
struct SubFormKey {
    int obj {0};
    int gen {0};
    std::array<double, 4> linear {};
    double unit {1};
    std::size_t target_idx {0};
    std::uint8_t flags {0};
    bool track_latent {false};
    std::size_t marker_count {0};
    auto operator<=>(const SubFormKey&) const = default;
};
struct SubMatched {
    std::string_view marker;
    std::size_t baseline_key {0};
    FillKind fill {FillKind::none};
    double scale {1};
};
struct ValidatedSubForm {
    std::size_t consumed_bytes {0};
    std::size_t visits {0};
    double base_tx {0};
    double base_ty {0};
    std::vector<SubMatched> matched;
    std::vector<OwnedPathRef> fills;
    std::vector<OwnedPathRef> latents;
    std::optional<Object> copy;
};
struct ParsedBaseline {
    std::size_t key {0};
    JSON json;
    std::string width;
    std::string stroke_op;
    std::string fill_op;
    std::string paint;
    std::string stroke_alpha;
    std::string fill_alpha;
    std::string display;
    std::string fill_rule;
    std::vector<std::string> stroke;
    std::vector<std::string> fill;
    double width_num {0};
    double stroke_alpha_num {0};
    double fill_alpha_num {0};
    std::array<double, 3> stroke_nums {};
    std::array<double, 3> fill_nums {};
    bool strokes {true};
};
struct ParsedLocator {
    std::string marker;
    std::string baseline_slot;
    FillKind fill {FillKind::none};
    std::size_t fill_text_size {0};
    std::vector<Step> path;
    std::size_t resource_bytes {0};
    JSON json;
};
struct Record {
    std::size_t region_idx {0};
    std::size_t page {0};
    std::size_t target_idx {0};
    std::string_view marker;
    FillKind fill {FillKind::none};
    std::size_t baseline_key {0};
    bool strokes {true};
    std::span<const Step> path;
    JSON locator;
    double scale {1}, unit {1};
    std::size_t found {0};
};
struct Replacement {
    std::size_t begin, end;
    std::string bytes;
};
struct Style {
    std::string width, stroke_op, fill_op, paint, stroke_alpha, fill_alpha;
    std::vector<std::string> stroke, fill;
    std::string base_prefix;
    double width_num {0}, stroke_alpha_num {0}, fill_alpha_num {0};
    std::array<double, 3> stroke_nums {}, fill_nums {};
};
struct StyleKey {
    std::size_t target_idx {0};
    std::size_t baseline_key {0};
    FillKind fill {FillKind::none};
    bool editing {false};
    double scale {1};
    double unit {1};
    bool operator==(const StyleKey&) const noexcept = default;
};
struct StyleKeyHash {
    std::size_t operator()(const StyleKey& key) const noexcept
    {
        auto mix = [](std::size_t seed, std::size_t value) noexcept {
            return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U));
        };
        std::size_t h = std::hash<std::size_t> {}(key.target_idx);
        h = mix(h, std::hash<std::size_t> {}(key.baseline_key));
        h = mix(h, (static_cast<std::size_t>(key.fill) << 1U) | (key.editing ? 1U : 0U));
        std::uint64_t sb = 0, ub = 0;
        std::memcpy(&sb, &key.scale, sizeof(sb));
        std::memcpy(&ub, &key.unit, sizeof(ub));
        h = mix(h, std::hash<std::uint64_t> {}(sb));
        h = mix(h, std::hash<std::uint64_t> {}(ub));
        return h;
    }
};
struct CachedForm {
    Object original;
    Object resources;
    std::string attr_key;
    Object result;
};
bool qpdf_limit_message(std::string_view);
bool empty_dictionary(Object);
std::string decode(Object, Budget&, std::size_t limit = stream_limit);
void compress(Object, const std::string&, Budget&);
JSON copy_object(JSON);
JSON mapped_profiles(JSON, const std::map<std::string, std::string>&, const std::string& prefix = {});
class RecordSetCatalog {
public:
    struct CanonicalSet {
        std::string set_id;
        std::vector<std::string> slot_order;
        std::vector<std::size_t> slot_counts;
        std::size_t record_count {0};
        std::size_t static_bytes {0};
    };
    struct CanonicalRegion {
        std::string set_id;
        JSON baseline_refs;
        std::size_t record_count {0};
        std::size_t fixed_locator_bytes {0};
    };
    CanonicalRegion canonicalize(JSON manifest, JSON old_sets,
        std::unordered_map<std::string, CanonicalSet>& existing_sets, JSON region, Budget& budget,
        const std::map<std::string, std::string>* baseline_ids = nullptr, std::string_view target_id = {},
        bool track_locator_bytes = false);
    JSON take_sets() { return std::move(sets); }

private:
    std::string register_set(JSON records, std::string encoded);
    JSON sets = JSON::makeDictionary();
    std::unordered_map<std::string, std::string> known;
    std::size_t template_bytes {0};
};
JSON share_records(JSON, Budget&);
void prune_previews(QPDF&, const std::set<std::string>& managed, JSON pages);
std::size_t content_cache_bytes(const Content&);
class Engine {
public:
    Engine();
    explicit Engine(const std::string& input, Budget* shared_budget = nullptr, bool validated = false,
        std::shared_ptr<const Index> previous = {});
    std::string describe();
    std::string preview(std::size_t page);
    bool prepared() const { return !parameters.empty(); }
    void apply_initial_values(JSON authored);
    void update(JSON next, const std::set<std::size_t>* active_pages = nullptr);
    std::string write(JSON next);
    std::optional<std::string> extract(JSON request);
    static Artifact compose(JSON plan, const Bindings& inputs);
    std::shared_ptr<const Index> take_index() { return std::make_shared<Index>(std::move(index)); }
    std::shared_ptr<const Previews> take_previews() { return std::make_shared<Previews>(std::move(previews)); }
    JSON manifest = JSON::makeDictionary();
    QPDF document;

private:
    struct Composer;
    struct FormTraversal;
    friend struct Composer;
    friend struct FormTraversal;
    Budget owned_budget;
    Budget& budget;
    Object payload;
    std::map<std::string, Object> files;
    std::set<std::string> managed_previews;
    std::map<std::string, JSON> images;
    Previews previews;
    std::vector<QPDFPageObjectHelper> pages;
    std::vector<std::string> region_names;
    std::vector<std::size_t> region_target;
    std::vector<std::size_t> region_page;
    std::vector<std::size_t> region_shape;
    std::unordered_map<std::string, std::size_t> target_ids;
    std::vector<ParsedBaseline> parsed_baselines;
    std::unordered_map<std::string, std::vector<ParsedLocator>> parsed_sets;
    std::deque<std::vector<ParsedLocator>> inline_locators;
    std::vector<Record> records;
    std::vector<std::map<std::vector<Step>, std::unordered_map<std::string_view, std::size_t>>> shape_locators;
    std::vector<std::size_t> regions_found;
    std::vector<std::vector<std::size_t>> record_order;
    std::vector<std::vector<std::size_t>> region_records;
    std::vector<std::uint8_t> region_locator_changed;
    bool locators_dirty {false};
    std::map<FormVisitKey, ValidatedForm> validated_forms;
    std::map<FormVisitKey, ValidatedForm> edited_forms;
    std::map<SubFormKey, std::vector<ValidatedSubForm>> validated_subforms;
    std::map<SubFormKey, std::vector<ValidatedSubForm>> edited_subforms;
    std::size_t validated_subform_count {0};
    std::size_t edited_subform_count {0};
    std::vector<OwnedPathRef>* recording_fills {nullptr};
    std::vector<OwnedPathRef>* recording_latents {nullptr};
    std::size_t recording_path_bytes {0};
    std::map<std::pair<std::size_t, std::string>, std::size_t> page_markers;
    std::map<std::string, JSON> parameters;
    std::vector<std::map<std::string, JSON>> choices, original_choices;
    std::vector<bool> target_width_bound;
    std::set<QPDFObjGen> ancestors;
    std::unordered_map<PathHashKey, std::vector<PathRef>, PathHashKeyHash> fills, latent_paths;
    std::unordered_set<std::size_t> latent_pages, changed_pages, changed_targets;
    std::vector<std::set<std::vector<Step>>> changed_paths;
    std::map<std::string, std::vector<std::size_t>> parameter_records;
    std::unordered_map<StyleKey, Style, StyleKeyHash> styles;
    std::map<std::string, JSON> summaries;
    std::shared_ptr<const Index> previous;
    Index index;
    std::unordered_map<QPDFObjGen, std::shared_ptr<const Content>, ObjGenHash> decoded_streams;
    std::unordered_map<QPDFObjGen, std::unordered_set<std::string>, ObjGenHash> verified_markers;
    std::unordered_map<QPDFObjGen, std::unordered_map<std::string, std::pair<double, double>>, ObjGenHash>
        resource_alphas;
    std::unordered_map<std::string, std::vector<CachedForm>> forms;
    std::size_t form_bytes {0};
    std::vector<Object> load_document(const std::string& input, bool validated);
    void load_manifest(Object spec, bool validated);
    void index_manifest(bool validated);
    std::shared_ptr<const Content> parsed(const std::string&);
    std::shared_ptr<const Content> stream_content(Object);
    Object styled_form(Object, const std::string&, Object);
    void attachments(Object, std::set<QPDFObjGen>&, std::set<std::string>&, std::vector<Object>&, std::size_t);
    void load_previews(bool validate);
    JSON image(const std::string& file);
    void verify_marker(Object properties, const std::string& key);
    void traverse(bool editing, const std::set<std::size_t>* active_pages = nullptr);
    std::optional<std::string> owner(const std::shared_ptr<const Content>&, Object, State, std::size_t page,
        std::optional<std::size_t> region, const std::vector<Step>& path, double unit, bool editing, std::size_t depth,
        bool* locator_changed = nullptr, bool* resources_changed = nullptr);
    const Style& paint_style(const Record&, bool editing);
    void record_path_ref(const std::shared_ptr<const Content>&, std::uint32_t start, std::uint32_t end,
        std::uint64_t hash, const Matrix&, bool latent);
    std::string_view inspect(Record&, const std::shared_ptr<const Content>&, std::size_t begin, std::size_t end,
        Object states, const State&, std::unordered_map<std::string, std::pair<double, double>>&,
        std::map<std::string, std::string>&, std::size_t&, std::vector<Replacement>&, bool);
    std::optional<JSON> baseline(const Record&, const std::string&);
    JSON summary(const std::string&, JSON);
    JSON retained(const std::map<std::size_t, std::size_t>& indexes);
    std::string save(std::optional<JSON> next);
};
}
#endif

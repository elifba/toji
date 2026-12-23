#include "content.hh"
#include "internal.hh"
#include "pipeline.hh"
#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <qpdf/Pipeline.hh>
#include <qpdf/QPDFObjGen.hh>

namespace toji::imprinter {
namespace {
    using namespace detail;
    using Object = QPDFObjectHandle;
    using Box = std::array<double, 4>;
    struct Bound {
        Box box;
        Matrix matrix;
    };
    std::string decode(Object form, std::size_t& remaining)
    {
        Buffer output(std::size_t {32} * 1024 * 1024, remaining);
        bool filtered = false;
        auto ok = form.pipeStreamData(&output, &filtered, 0, qpdf_dl_generalized, true);
        if (output.failure)
            std::rethrow_exception(output.failure);
        require(ok, "Cannot decode rendered content.", "imprinter-error");
        return std::move(output.bytes);
    }
    double number(Object item)
    {
        require(item.isNumber(), "Expected a PDF number.", "pdf-syntax");
        return pdf_number(item.unparse());
    }
    template <std::size_t N> std::array<double, N> numbers(Object item)
    {
        require(item.isArray() && item.getArrayNItems() == N, "Invalid PDF array.", "pdf-syntax");
        std::array<double, N> result {};
        for (std::size_t i = 0; i < N; ++i)
            result[i] = number(item.getArrayItem(static_cast<int>(i)));
        return result;
    }
    JSON strings(const std::vector<std::string>& values)
    {
        auto result = JSON::makeArray();
        for (const auto& value : values)
            result.addArrayElement(JSON::makeString(value));
        return result;
    }
    struct State {
        Matrix matrix {identity};
        std::string width {"1"}, stroke_op {"G"}, fill_op {"g"};
        std::vector<std::string> stroke {"0"}, fill {"0"};
        double stroke_alpha {1}, fill_alpha {1}, miter {10};
        bool normal {true}, mask {false}, stroke_overprint {false}, fill_overprint {false}, alpha_shape {false},
            groups {true};
        std::vector<Box> clips;
    };
    bool fills(std::string_view paint) { return paint != "S" && paint != "s"; }
    bool strokes(std::string_view paint) { return paint != "f" && paint != "f*"; }
    struct Paint {
        std::size_t start, end;
        std::string op, key;
        std::string_view path;
        std::string width, stroke_op, fill_op, stroke_alpha, fill_alpha;
        std::vector<std::string> stroke, fill;
        bool closed {false};
    };
    struct Edit {
        std::size_t first, last;
        std::string bytes;
    };
    Box extent(const Content& content, std::size_t start, std::size_t end, const Matrix& matrix)
    {
        const auto& ops = content.operations;
        constexpr auto infinity = std::numeric_limits<double>::infinity();
        Box box {infinity, infinity, -infinity, -infinity};
        auto point = [&](double x, double y) {
            auto tx = matrix[0] * x + matrix[2] * y + matrix[4];
            auto ty = matrix[1] * x + matrix[3] * y + matrix[5];
            require(std::isfinite(tx) && std::isfinite(ty), "Path extent arithmetic overflow.", "unsupported-context");
            box = {std::min(box[0], tx), std::min(box[1], ty), std::max(box[2], tx), std::max(box[3], ty)};
        };
        for (auto i = start; i < end; ++i) {
            const auto& op = ops[i];
            if (op.kind == OpKind::re) {
                auto x = operand(content, op, 0), y = operand(content, op, 1), w = operand(content, op, 2),
                     h = operand(content, op, 3);
                point(x, y);
                point(x + w, y);
                point(x + w, y + h);
                point(x, y + h);
            } else
                for (std::uint32_t j = 0; j < op.op_count; j += 2)
                    point(operand(content, op, j), operand(content, op, j + 1));
        }
        require(std::isfinite(box[0]), "Empty editable path.", "imprinter-error");
        return box;
    }
    bool closed(const Content& content, std::size_t start, std::size_t end, OpKind paint)
    {
        const auto& ops = content.operations;
        std::vector<bool> subpaths;
        for (auto i = start; i < end; ++i) {
            if (empty_move(ops, i, end))
                continue;
            if (ops[i].kind == OpKind::m || ops[i].kind == OpKind::re)
                subpaths.push_back(ops[i].kind == OpKind::re);
            else {
                require(!subpaths.empty(), "Path has no initial point.", "pdf-syntax");
                subpaths.back() = ops[i].kind == OpKind::h;
            }
        }
        if (!subpaths.empty() && (paint == OpKind::s || paint == OpKind::b || paint == OpKind::b_star))
            subpaths.back() = true;
        return !subpaths.empty() && std::all_of(subpaths.begin(), subpaths.end(), [](bool value) { return value; });
    }
    void prove_width(const Content& content, std::size_t start, std::size_t end, const State& state,
        const std::vector<Bound>& bounds, JSON schema)
    {
        uniform_scale(state.matrix);
        double maximum = std::numeric_limits<double>::infinity();
        for (const auto* key : {"maximum", "exclusiveMaximum"}) {
            auto limit = schema.getDictItem(key);
            if (!limit.isNull())
                maximum = std::min(maximum, detail::number(limit));
        }
        auto choices = schema.getDictItem("enum");
        if (!choices.isNull()) {
            double high = 0;
            for (const auto& choice : array(choices))
                high = std::max(high, detail::number(choice));
            maximum = std::min(maximum, high);
        }
        require(std::isfinite(maximum) && maximum > 0, "A width binding needs a finite positive maximum.",
            "imprinter-error");
        auto box = extent(content, start, end, state.matrix);
        auto radius = maximum * (72 / 25.4) * std::max(std::sqrt(2.0), state.miter) / 2;
        require(std::isfinite(radius), "Stroke extent arithmetic overflow.", "unsupported-context");
        box = {box[0] - radius, box[1] - radius, box[2] + radius, box[3] + radius};
        for (auto n : box)
            require(std::isfinite(n), "Stroke extent arithmetic overflow.", "unsupported-context");
        for (const auto& clip : state.clips)
            box = {std::max(box[0], clip[0]), std::max(box[1], clip[1]), std::min(box[2], clip[2]),
                std::min(box[3], clip[3])};
        if (box[0] > box[2] || box[1] > box[3])
            return;
        for (const auto& bound : bounds) {
            const auto& m = bound.matrix;
            auto det = m[0] * m[3] - m[1] * m[2];
            require(std::isfinite(det) && det != 0, "Singular export bound.", "unsupported-context");
            for (auto x : {box[0], box[2]})
                for (auto y : {box[1], box[3]}) {
                    auto lx = (m[3] * (x - m[4]) - m[2] * (y - m[5])) / det;
                    auto ly = (-m[1] * (x - m[4]) + m[0] * (y - m[5])) / det;
                    require(lx >= bound.box[0] && lx <= bound.box[2] && ly >= bound.box[1] && ly <= bound.box[3],
                        "Maximum stroke width exceeds an export bound.", "imprinter-error");
                }
        }
    }
    Object resources_copy(Object resources)
    {
        require(resources.isDictionary(), "Located Forms require explicit resources.", "imprinter-error");
        auto copy = resources.unsafeShallowCopy();
        for (const auto* key : {"/XObject", "/ExtGState", "/Properties"}) {
            auto value = resources.getKey(key);
            require(value.isNull() || value.isDictionary(), "Invalid resource dictionary.", "pdf-syntax");
            copy.replaceKey(key, value.isNull() ? Object::newDictionary() : value.unsafeShallowCopy());
        }
        return copy;
    }
    class Capture {
    public:
        Capture(QPDF& document, JSON manifest, JSON definition, const std::string& target, std::string region,
            CaptureBudget& budget)
            : document(document)
            , manifest(manifest)
            , region(std::move(region))
            , budget(budget)
        {
            auto original = definition.getDictItem("display");
            display = original.isNull() ? "inline" : text(original);
            auto fill = definition.getDictItem("fill");
            require(fill.isNull() || fill.getBool(latent), "Expected a fill boolean.");
            for (const auto& [id, parameter] : object(manifest.getDictItem("parameters"))) {
                (void)id;
                auto binding = parameter.getDictItem("binding");
                if (text(binding.getDictItem("property")) == "stroke-width")
                    for (const auto& item : array(binding.getDictItem("targets")))
                        if (text(item) == target)
                            width_schema = parameter.getDictItem("schema");
            }
        }
        void form(Object form, State state, JSON path, std::vector<Bound> bounds, std::set<QPDFObjGen> active)
        {
            require(array(path).size() <= 16 && ++budget.visits <= 65536, "Form traversal exceeds its limit.",
                "limit-exceeded");
            require(active.insert(form.getObjGen()).second, "Cyclic Form invocation.", "imprinter-error");
            auto dict = form.getDict();
            auto matrix = dict.getKey("/Matrix");
            if (!matrix.isNull())
                state.matrix = multiply(state.matrix, numbers<6>(matrix));
            bounds.push_back({numbers<4>(dict.getKey("/BBox")), state.matrix});
            auto group = dict.getKey("/Group");
            if (!group.isNull()) {
                auto isolated = group.isDictionary() ? group.getKey("/I") : Object::newNull();
                auto knockout = group.isDictionary() ? group.getKey("/K") : Object::newNull();
                auto space = group.isDictionary() ? group.getKey("/CS") : Object::newNull();
                state.groups = state.groups && group.isDictionary()
                    && group.getKey("/S").isNameAndEquals("/Transparency") && isolated.isBool()
                    && isolated.getBoolValue() && (knockout.isNull() || (knockout.isBool() && !knockout.getBoolValue()))
                    && (space.isNameAndEquals("/DeviceGray") || space.isNameAndEquals("/DeviceRGB"));
            }
            auto resources = resources_copy(dict.getKey("/Resources"));
            dict.replaceKey("/Resources", resources);
            auto colors = resources.getKey("/ColorSpace");
            require(colors.isNull()
                    || (colors.isDictionary() && !colors.hasKey("/DefaultGray") && !colors.hasKey("/DefaultRGB")),
                "Default color replacement is unsupported.", "unsupported-context");
            auto content = tokenize(decode(form, budget.remaining));
            const auto& ops = content.operations;
            std::vector<State> stack;
            std::vector<Paint> paints;
            std::vector<Edit> edits;
            std::set<std::string> replaced_forms;
            std::optional<std::size_t> start;
            bool clipping = false;
            for (std::size_t i = 0; i < ops.size(); ++i) {
                const auto& op = ops[i];
                require(op.kind != OpKind::inline_image, "Inline images in editable source are unsupported.",
                    "imprinter-error");
                if (is_path_kind(op.kind)) {
                    if (!start)
                        start = i;
                    count(content, op, path_arity(op.kind));
                } else if (is_paint_kind(op.kind)) {
                    const auto op_str = op_view(content, op);
                    count(content, op, 0);
                    require(start.has_value() && !clipping && state.normal && !state.mask && !state.stroke_overprint
                            && !state.fill_overprint && !state.alpha_shape && state.groups,
                        "Unsupported editable painting context.", "unsupported-context");
                    for (auto j = *start; j < i; ++j)
                        require(is_path_kind(ops[j].kind), "Non-path instruction interrupts editable geometry.",
                            "imprinter-error");
                    if (strokes(op_str) && width_schema)
                        prove_width(content, *start, i, state, bounds, *width_schema);
                    auto stroke_alpha = decimal(state.stroke_alpha);
                    auto fill_alpha = fills(op_str) ? decimal(state.fill_alpha) : std::string("0");
                    auto first = ops[*start].begin;
                    paints.push_back({first, op.end, std::string(op_str),
                        latent ? geometry(content, *start, i, state.matrix) : std::string {},
                        std::string_view(*content.bytes).substr(first, op.begin - first), state.width, state.stroke_op,
                        state.fill_op, std::move(stroke_alpha), std::move(fill_alpha), state.stroke, state.fill,
                        latent && closed(content, *start, i, op.kind)});
                    start.reset();
                    clipping = false;
                } else if (op.kind == OpKind::W || op.kind == OpKind::W_star) {
                    count(content, op, 0);
                    require(start.has_value(), "Clip has no path.", "pdf-syntax");
                    for (auto j = *start; j < i; ++j)
                        require(is_path_kind(ops[j].kind), "Non-path instruction interrupts clip geometry.",
                            "imprinter-error");
                    state.clips.push_back(extent(content, *start, i, state.matrix));
                    clipping = true;
                } else if (op.kind == OpKind::n) {
                    count(content, op, 0);
                    start.reset();
                    clipping = false;
                } else if (op.kind == OpKind::q) {
                    count(content, op, 0);
                    require(stack.size() < 64, "Graphics state exceeds depth 64.", "limit-exceeded");
                    stack.push_back(state);
                } else if (op.kind == OpKind::Q) {
                    count(content, op, 0);
                    require(!stack.empty(), "Graphics-state underflow.", "pdf-syntax");
                    state = stack.back();
                    stack.pop_back();
                } else if (op.kind == OpKind::cm) {
                    count(content, op, 6);
                    Matrix local {};
                    for (std::size_t j = 0; j < 6; ++j)
                        local[j] = operand(content, op, j);
                    state.matrix = multiply(state.matrix, local);
                } else if (op.kind == OpKind::w || op_view(content, op) == "M") {
                    count(content, op, 1);
                    auto n = operand(content, op, 0);
                    require(n >= 0, "Negative line style.", "pdf-syntax");
                    if (op.kind == OpKind::w)
                        state.width = decimal(n);
                    else
                        state.miter = n;
                } else if (op.kind == OpKind::G || op.kind == OpKind::RG || op.kind == OpKind::g
                    || op.kind == OpKind::rg) {
                    const auto op_str = op_view(content, op);
                    count(content, op, op_str.size() == 1 ? 1 : 3);
                    std::vector<std::string> values;
                    values.reserve(op.op_count);
                    for (std::uint16_t j = 0; j < op.op_count; ++j)
                        values.push_back(decimal(operand(content, op, j)));
                    if (op.kind == OpKind::G || op.kind == OpKind::RG) {
                        state.stroke_op = op_str;
                        state.stroke = std::move(values);
                    } else {
                        state.fill_op = op_str;
                        state.fill = std::move(values);
                    }
                } else if (op.kind == OpKind::gs) {
                    count(content, op, 1);
                    apply_graphics_state(resources, name(content, op, 0), state);
                } else if (op.kind == OpKind::Do) {
                    count(content, op, 1);
                    require(!start && !clipping, "Form interrupts a path.", "imprinter-error");
                    auto objects = resources.getKey("/XObject");
                    auto child_key = name(content, op, 0);
                    auto child = objects.getKey(child_key);
                    require(child.isStream(), "Missing XObject.", "pdf-syntax");
                    require(child.getDict().getKey("/Subtype").isNameAndEquals("/Form"),
                        "Images in editable source are unsupported.", "unsupported-context");
                    require(!active.contains(child.getObjGen()), "Cyclic Form invocation.", "imprinter-error");
                    auto isolated = child.copyStream();
                    replaced_forms.insert(child_key);
                    auto resource = "/TojiForm" + std::to_string(edits.size());
                    require(!objects.hasKey(resource), "Generated Form resource conflicts.", "imprinter-error");
                    objects.replaceKey(resource, isolated);
                    auto child_path = JSON::makeArray();
                    for (const auto& step : array(path))
                        child_path.addArrayElement(step);
                    child_path.addArrayElement(dictionary(
                        {{"resource", JSON::makeString(resource.substr(1))}, {"occurrence", JSON::makeInt(0)}}));
                    auto next_active = active;
                    next_active.insert(child.getObjGen());
                    this->form(isolated, state, child_path, bounds, std::move(next_active));
                    edits.push_back({op.begin, op.end, "\n" + resource + " Do\n"});
                } else {
                    const auto op_str = op_view(content, op);
                    require(op_str != "BT", "Text in editable source is unsupported.", "unsupported-context");
                    require(op_str != "sh", "Shading in editable source is unsupported.", "unsupported-context");
                    require(op_str != "K" && op_str != "k" && op_str != "CS" && op_str != "cs" && op_str != "SC"
                            && op_str != "sc" && op_str != "SCN" && op_str != "scn",
                        "Unsupported editable color space.", "unsupported-context");
                }
            }
            require(stack.empty() && !start && !clipping, "Incomplete rendered graphics object.", "pdf-syntax");
            for (const auto& key : replaced_forms)
                resources.getKey("/XObject").removeKey(key);
            emit_paints(paints, resources, path, edits);
            splice_stream(form, *content.bytes, edits, budget.remaining);
        }

    private:
        static void apply_graphics_state(Object resources, const std::string& key_name, State& state)
        {
            auto alpha = resources.getKey("/ExtGState").getKey(key_name);
            require(alpha.isDictionary(), "Missing graphics state.", "pdf-syntax");
            if (alpha.hasKey("/CA"))
                state.stroke_alpha = number(alpha.getKey("/CA"));
            if (alpha.hasKey("/ca"))
                state.fill_alpha = number(alpha.getKey("/ca"));
            if (alpha.hasKey("/LW")) {
                auto width = number(alpha.getKey("/LW"));
                require(width >= 0, "Negative line style.", "pdf-syntax");
                state.width = decimal(width);
            }
            if (alpha.hasKey("/ML")) {
                auto miter = number(alpha.getKey("/ML"));
                require(miter >= 0, "Negative line style.", "pdf-syntax");
                state.miter = miter;
            }
            if (alpha.hasKey("/BM"))
                state.normal = alpha.getKey("/BM").isNameAndEquals("/Normal");
            if (alpha.hasKey("/SMask"))
                state.mask = !alpha.getKey("/SMask").isNameAndEquals("/None");
            if (alpha.hasKey("/OP")) {
                auto stroke = alpha.getKey("/OP");
                require(stroke.isBool(), "Invalid overprint state.", "pdf-syntax");
                state.stroke_overprint = state.fill_overprint = stroke.getBoolValue();
            }
            if (alpha.hasKey("/op")) {
                auto fill = alpha.getKey("/op");
                require(fill.isBool(), "Invalid overprint state.", "pdf-syntax");
                state.fill_overprint = fill.getBoolValue();
            }
            if (alpha.hasKey("/AIS")) {
                auto shape = alpha.getKey("/AIS");
                require(shape.isBool(), "Invalid alpha-is-shape setting.", "pdf-syntax");
                state.alpha_shape = shape.getBoolValue();
            }
        }
        void emit_paints(const std::vector<Paint>& paints, Object resources, JSON path, std::vector<Edit>& edits)
        {
            std::set<std::string> filled;
            if (latent)
                for (const auto& paint : paints)
                    if (fills(paint.op))
                        filled.insert(paint.key);
            auto properties = resources.getKey("/Properties");
            auto states = resources.getKey("/ExtGState");
            auto baselines = manifest.getDictItem("baselines");
            auto records = manifest.getDictItem("regions").getDictItem(region).getDictItem("records");
            const bool hidden = display == "none";
            const std::size_t path_json_len = encode(path, json_limit).size();
            constexpr std::size_t record_shell
                = std::string_view("{\"baseline\":\"\",\"fill\":\"\",\"marker\":\"\",\"path\":}").size();
            std::map<std::pair<std::string, std::string>, std::string> alphas;
            std::string baseline_key;
            baseline_key.reserve(64);
            for (std::size_t i = 0; i < paints.size(); ++i) {
                const auto& paint = paints[i];
                std::string_view fill = fills(paint.op)                     ? "existing"
                    : latent && paint.closed && !filled.contains(paint.key) ? "latent"
                                                                            : "none";
                auto marker = "P" + std::to_string(i);
                require(!properties.hasKey("/" + marker), "Paint resource conflicts.", "imprinter-error");
                properties.replaceKey("/" + marker, Object::newDictionary());
                baseline_key.clear();
                baseline_key += paint.op;
                baseline_key.push_back('\0');
                baseline_key += paint.width;
                baseline_key.push_back('\0');
                baseline_key += paint.stroke_op;
                for (const auto& s : paint.stroke) {
                    baseline_key.push_back('\0');
                    baseline_key += s;
                }
                baseline_key.push_back('\1');
                baseline_key += paint.fill_op;
                for (const auto& s : paint.fill) {
                    baseline_key.push_back('\0');
                    baseline_key += s;
                }
                baseline_key.push_back('\1');
                baseline_key += paint.stroke_alpha;
                baseline_key.push_back('\0');
                baseline_key += paint.fill_alpha;
                baseline_key.push_back('\0');
                baseline_key += display;
                auto found = budget.baselines.find(baseline_key);
                std::string baseline_id;
                if (found != budget.baselines.end())
                    baseline_id = found->second;
                else {
                    baseline_id = "B" + std::to_string(budget.baselines.size());
                    auto baseline
                        = dictionary({{"paint", JSON::makeString(paint.op)}, {"width", JSON::makeString(paint.width)},
                            {"stroke",
                                dictionary({{"operator", JSON::makeString(paint.stroke_op)},
                                    {"operands", strings(paint.stroke)}})},
                            {"fill",
                                dictionary({{"operator", JSON::makeString(paint.fill_op)},
                                    {"operands", strings(paint.fill)}})},
                            {"strokeOpacity", JSON::makeString(paint.stroke_alpha)},
                            {"fillOpacity", JSON::makeString(paint.fill_alpha)}, {"display", JSON::makeString(display)},
                            {"fillRule", JSON::makeString(paint.op.ends_with('*') ? "evenodd" : "nonzero")}});
                    metadata(encode(baseline, json_limit).size() + baseline_id.size() + 4);
                    budget.baselines.emplace(baseline_key, baseline_id);
                    baselines.addDictionaryMember(baseline_id, baseline);
                }
                require(++budget.records <= 500000, "Paint records exceed 500000.", "limit-exceeded");
                auto record = dictionary({{"path", path}, {"marker", JSON::makeString(marker)},
                    {"baseline", JSON::makeString(baseline_id)}, {"fill", JSON::makeString(std::string(fill))}});
                metadata(record_shell + baseline_id.size() + fill.size() + marker.size() + path_json_len + 1);
                records.addArrayElement(record);
                const std::string ca = hidden ? "0" : paint.stroke_alpha;
                const std::string fa = hidden ? "0" : paint.fill_alpha;
                auto pair = std::make_pair(ca, fa);
                auto alpha = alphas.find(pair);
                auto alpha_name = alpha != alphas.end() ? alpha->second : "/TojiAlpha" + std::to_string(alphas.size());
                if (alpha == alphas.end()) {
                    require(!states.hasKey(alpha_name), "Alpha resource conflicts.", "imprinter-error");
                    auto value = Object::newDictionary();
                    value.replaceKey("/Type", Object::newName("/ExtGState"));
                    value.replaceKey("/CA", Object::newReal(ca));
                    value.replaceKey("/ca", Object::newReal(fa));
                    states.replaceKey(alpha_name, document.makeIndirectObject(value));
                    alphas.emplace(std::move(pair), alpha_name);
                }
                std::string replacement;
                replacement.reserve(paint.path.size() + 96);
                replacement += "\n/Figure /";
                replacement += marker;
                replacement += " BDC\nq ";
                replacement += paint.width;
                replacement += " w ";
                for (const auto& n : paint.stroke) {
                    replacement += n;
                    replacement += ' ';
                }
                replacement += paint.stroke_op;
                replacement += ' ';
                for (const auto& n : paint.fill) {
                    replacement += n;
                    replacement += ' ';
                }
                replacement += paint.fill_op;
                replacement += ' ';
                replacement += alpha_name;
                replacement += " gs\n";
                replacement.append(paint.path);
                replacement += '\n';
                replacement += paint.op;
                replacement += "\nQ EMC\n";
                edits.push_back({paint.start, paint.end, std::move(replacement)});
            }
        }
        static void splice_stream(
            Object form, const std::string& source, std::vector<Edit>& edits, std::size_t& remaining)
        {
            std::string bytes;
            bytes.reserve(source.size() + edits.size() * 96);
            std::size_t offset = 0;
            std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.first < b.first; });
            auto append = [&](std::string_view part) {
                require(
                    part.size() <= pdf_limit - bytes.size(), "Annotated stream exceeds its limit.", "limit-exceeded");
                bytes.append(part);
            };
            for (const auto& edit : edits) {
                require(edit.first >= offset && edit.last >= edit.first && edit.last <= source.size(),
                    "Overlapping capture edits.", "imprinter-error");
                append(std::string_view(source).substr(offset, edit.first - offset));
                append(edit.bytes);
                offset = edit.last;
            }
            append(std::string_view(source).substr(offset));
            auto compressed = flate_fast(bytes, pdf_limit, remaining);
            form.replaceStreamData(compressed, Object::newName("/FlateDecode"), Object::newNull());
        }
        QPDF& document;
        JSON manifest;
        std::string region, display;
        bool latent {false};
        CaptureBudget& budget;
        void metadata(std::size_t bytes)
        {
            require(bytes <= manifest_limit - budget.metadata, "Captured manifest exceeds 16 MiB.", "limit-exceeded");
            budget.metadata += bytes;
        }
        std::optional<JSON> width_schema;
    };
}
void annotate(QPDF& document, Object form, JSON manifest, JSON definition, const std::string& target,
    const std::string& region, const std::string& resource, CaptureBudget& budget)
{
    Capture capture(document, manifest, definition, target, region, budget);
    auto path = JSON::makeArray();
    path.addArrayElement(dictionary({{"resource", JSON::makeString(resource)}, {"occurrence", JSON::makeInt(0)}}));
    capture.form(form, State {}, path, {}, {});
}
namespace {
    struct GsRef {
        std::size_t begin {0};
        std::size_t end {0};
        std::string key;
    };
    struct TemplatePaint {
        std::size_t start_rel {0};
        std::size_t end_rel {0};
        std::string op;
        std::string geom_key;
        std::string path_bytes;
        std::string width;
        std::string stroke_op;
        std::string fill_op;
        std::string stroke_alpha;
        std::string fill_alpha;
        std::vector<std::string> stroke;
        std::vector<std::string> fill;
        double miter {10};
        double width_val {1};
        bool closed {false};
        Box local_box {};
        std::vector<Box> internal_clips;
    };
    struct ParsedTemplate {
        std::string body;
        std::vector<GsRef> gs_refs;
        std::vector<TemplatePaint> paints;
        std::unordered_map<std::string, Object> extgstates;
        std::unordered_map<std::string, std::string> extgstate_sigs;
        std::vector<std::string> extgstate_order;
    };
    struct RowItem {
        std::size_t tpl_idx {0};
        double rel_dx {0};
        double rel_dy {0};
        std::string rel_dx_str;
        std::string rel_dy_str;
    };
    struct PlannedRow {
        double base_x {0};
        double base_y {0};
        std::string signature;
        std::vector<RowItem> items;
    };
    struct PlannedSegment {
        std::vector<ClipBox> clips;
        std::vector<PlannedRow> rows;
    };
    struct PaintMeta {
        std::string marker;
        std::string baseline_id;
        std::string fill;
        Box expanded_box {};
        bool has_stroke {false};
        std::vector<Box> internal_clips;
    };
    struct CachedRowForm {
        Object form;
        std::vector<PaintMeta> paints;
    };
    double max_schema_width(JSON schema)
    {
        double maximum = std::numeric_limits<double>::infinity();
        for (const auto* key : {"maximum", "exclusiveMaximum"}) {
            auto limit = schema.getDictItem(key);
            if (!limit.isNull())
                maximum = std::min(maximum, detail::number(limit));
        }
        auto choices = schema.getDictItem("enum");
        if (!choices.isNull()) {
            double high = 0;
            for (const auto& choice : array(choices))
                high = std::max(high, detail::number(choice));
            maximum = std::min(maximum, high);
        }
        require(std::isfinite(maximum) && maximum > 0, "A width binding needs a finite positive maximum.",
            "imprinter-error");
        return maximum;
    }
    Box clip_aabb(const ClipBox& c) noexcept
    {
        if (c.is_rect)
            return {c.p[0], c.p[1], c.p[0] + c.p[2], c.p[1] + c.p[3]};
        const double min_x = std::min({c.p[0], c.p[2], c.p[4], c.p[6]});
        const double max_x = std::max({c.p[0], c.p[2], c.p[4], c.p[6]});
        const double min_y = std::min({c.p[1], c.p[3], c.p[5], c.p[7]});
        const double max_y = std::max({c.p[1], c.p[3], c.p[5], c.p[7]});
        return {min_x, min_y, max_x, max_y};
    }
    void check_page_bound(const Box& expanded, double tx, double ty, const std::vector<Box>& internal_clips,
        const std::vector<ClipBox>& outer_clips, double page_w, double page_h)
    {
        Box box {expanded[0] + tx, expanded[1] + ty, expanded[2] + tx, expanded[3] + ty};
        for (double n : box)
            require(std::isfinite(n), "Stroke extent arithmetic overflow.", "unsupported-context");
        for (const auto& clip : internal_clips)
            box = {std::max(box[0], clip[0] + tx), std::max(box[1], clip[1] + ty), std::min(box[2], clip[2] + tx),
                std::min(box[3], clip[3] + ty)};
        for (const auto& oclip : outer_clips) {
            auto cb = clip_aabb(oclip);
            box = {std::max(box[0], cb[0]), std::max(box[1], cb[1]), std::min(box[2], cb[2]), std::min(box[3], cb[3])};
        }
        if (box[0] > box[2] || box[1] > box[3])
            return;
        require(box[0] >= 0.0 && box[2] <= page_w && box[1] >= 0.0 && box[3] <= page_h,
            "Maximum stroke width exceeds an export bound.", "imprinter-error");
    }
    std::string build_row_sig(const std::vector<RowItem>& items)
    {
        std::string sig;
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (i > 0)
                sig.push_back(';');
            sig += std::to_string(items[i].tpl_idx);
            sig.push_back(',');
            sig += items[i].rel_dx_str;
            sig.push_back(',');
            sig += items[i].rel_dy_str;
        }
        return sig;
    }
    std::vector<PlannedSegment> plan_segments(const std::vector<UsePlacement>& placements)
    {
        std::vector<PlannedSegment> segments;
        std::size_t i = 0;
        while (i < placements.size()) {
            PlannedSegment seg;
            seg.clips = placements[i].clips;
            std::size_t seg_end = i + 1;
            while (seg_end < placements.size() && placements[seg_end].clips == seg.clips)
                ++seg_end;
            std::vector<PlannedRow> raw_rows;
            std::size_t j = i;
            while (j < seg_end) {
                const double ry = placements[j].dy;
                std::size_t row_end = j + 1;
                while (row_end < seg_end && std::abs(placements[row_end].dy - ry) <= 1e-9)
                    ++row_end;
                PlannedRow row;
                row.base_x = placements[j].dx;
                row.base_y = placements[j].dy;
                row.items.reserve(row_end - j);
                for (std::size_t k = j; k < row_end; ++k) {
                    const double rdx = placements[k].dx - row.base_x;
                    const double rdy = placements[k].dy - row.base_y;
                    row.items.push_back({placements[k].template_idx, rdx, rdy, decimal(rdx), decimal(rdy)});
                }
                row.signature = build_row_sig(row.items);
                raw_rows.push_back(std::move(row));
                j = row_end;
            }
            // Visit-cap safeguard: bundle consecutive rows if a single segment has > 128 rows.
            if (raw_rows.size() > 128) {
                const std::size_t bundle = (raw_rows.size() + 63) / 64;
                std::vector<PlannedRow> bundled;
                for (std::size_t r = 0; r < raw_rows.size(); r += bundle) {
                    const std::size_t rend = std::min(raw_rows.size(), r + bundle);
                    PlannedRow br;
                    br.base_x = raw_rows[r].base_x;
                    br.base_y = raw_rows[r].base_y;
                    for (std::size_t rr = r; rr < rend; ++rr) {
                        const double ox = raw_rows[rr].base_x - br.base_x;
                        const double oy = raw_rows[rr].base_y - br.base_y;
                        for (const auto& it : raw_rows[rr].items) {
                            const double rdx = ox + it.rel_dx;
                            const double rdy = oy + it.rel_dy;
                            br.items.push_back({it.tpl_idx, rdx, rdy, decimal(rdx), decimal(rdy)});
                        }
                    }
                    br.signature = build_row_sig(br.items);
                    bundled.push_back(std::move(br));
                }
                seg.rows = std::move(bundled);
            } else {
                seg.rows = std::move(raw_rows);
            }
            segments.push_back(std::move(seg));
            i = seg_end;
        }
        return segments;
    }
    ParsedTemplate parse_template(
        QPDF& document, Object tpl_form, double page_h, bool need_latent, CaptureBudget& budget)
    {
        auto dict = tpl_form.getDict();
        auto group = dict.getKey("/Group");
        require(group.isNull()
                || (group.isDictionary() && group.getKey("/S").isNameAndEquals("/Transparency")
                    && group.getKey("/CS").isNameAndEquals("/DeviceRGB") && group.getKey("/I").isBool()
                    && group.getKey("/I").getBoolValue() && !group.hasKey("/K")),
            "Unexpected Cairo page compositing context.", "unsupported-context");
        auto resources = resources_copy(dict.getKey("/Resources"));
        auto colors = resources.getKey("/ColorSpace");
        require(colors.isNull()
                || (colors.isDictionary() && !colors.hasKey("/DefaultGray") && !colors.hasKey("/DefaultRGB")),
            "Default color replacement is unsupported.", "unsupported-context");
        auto raw_bytes = decode(tpl_form, budget.remaining);
        auto content = tokenize(raw_bytes);
        const auto& ops = content.operations;
        require(!ops.empty() && ops[0].kind == OpKind::cm && ops[0].op_count == 6,
            "Unexpected Cairo template transform.", "imprinter-error");
        require(std::abs(operand(content, ops[0], 0) - 1.0) <= 1e-6 && std::abs(operand(content, ops[0], 1)) <= 1e-6
                && std::abs(operand(content, ops[0], 2)) <= 1e-6 && std::abs(operand(content, ops[0], 3) + 1.0) <= 1e-6
                && std::abs(operand(content, ops[0], 4)) <= 1e-6
                && std::abs(operand(content, ops[0], 5) - page_h) <= 1e-2,
            "Unexpected Cairo template page matrix.", "imprinter-error");
        const std::size_t body_start = ops[0].end;
        ParsedTemplate result;
        result.body = raw_bytes.substr(body_start);
        auto gs_dict = resources.getKey("/ExtGState");
        if (gs_dict.isDictionary()) {
            for (const auto& [k, v] : gs_dict.ditems()) {
                Object v_mut = v;
                Object cloned = v_mut.isIndirect() ? document.copyForeignObject(v_mut) : v_mut.shallowCopy();
                result.extgstates.emplace(k, cloned);
                result.extgstate_sigs.emplace(k, v_mut.unparseResolved());
                result.extgstate_order.push_back(k);
            }
        }
        State state;
        std::vector<State> stack;
        std::optional<std::size_t> start;
        bool clipping = false;
        for (std::size_t i = 1; i < ops.size(); ++i) {
            const auto& op = ops[i];
            require(op.kind != OpKind::inline_image, "Inline images in editable source are unsupported.",
                "imprinter-error");
            if (is_path_kind(op.kind)) {
                if (!start)
                    start = i;
                count(content, op, path_arity(op.kind));
            } else if (is_paint_kind(op.kind)) {
                const auto op_str = op_view(content, op);
                count(content, op, 0);
                require(start.has_value() && !clipping && state.normal && !state.mask && !state.stroke_overprint
                        && !state.fill_overprint && !state.alpha_shape && state.groups,
                    "Unsupported editable painting context.", "unsupported-context");
                for (auto j = *start; j < i; ++j)
                    require(is_path_kind(ops[j].kind), "Non-path instruction interrupts editable geometry.",
                        "imprinter-error");
                uniform_scale(state.matrix);
                const auto first = ops[*start].begin;
                TemplatePaint tp;
                tp.start_rel = first - body_start;
                tp.end_rel = op.end - body_start;
                tp.op = std::string(op_str);
                if (need_latent) {
                    tp.geom_key = geometry(content, *start, i, state.matrix);
                    tp.closed = closed(content, *start, i, op.kind);
                }
                tp.path_bytes = std::string(std::string_view(*content.bytes).substr(first, op.begin - first));
                tp.width = state.width;
                tp.width_val = pdf_number(state.width);
                tp.stroke_op = state.stroke_op;
                tp.fill_op = state.fill_op;
                tp.stroke = state.stroke;
                tp.fill = state.fill;
                tp.stroke_alpha = decimal(state.stroke_alpha);
                tp.fill_alpha = fills(op_str) ? decimal(state.fill_alpha) : std::string("0");
                tp.miter = state.miter;
                tp.local_box = extent(content, *start, i, state.matrix);
                tp.internal_clips = state.clips;
                result.paints.push_back(std::move(tp));
                start.reset();
                clipping = false;
            } else if (op.kind == OpKind::W || op.kind == OpKind::W_star) {
                count(content, op, 0);
                require(start.has_value(), "Clip has no path.", "pdf-syntax");
                for (auto j = *start; j < i; ++j)
                    require(
                        is_path_kind(ops[j].kind), "Non-path instruction interrupts clip geometry.", "imprinter-error");
                state.clips.push_back(extent(content, *start, i, state.matrix));
                clipping = true;
            } else if (op.kind == OpKind::n) {
                count(content, op, 0);
                start.reset();
                clipping = false;
            } else if (op.kind == OpKind::q) {
                count(content, op, 0);
                require(stack.size() < 64, "Graphics state exceeds depth 64.", "limit-exceeded");
                stack.push_back(state);
            } else if (op.kind == OpKind::Q) {
                count(content, op, 0);
                require(!stack.empty(), "Graphics-state underflow.", "pdf-syntax");
                state = stack.back();
                stack.pop_back();
            } else if (op.kind == OpKind::cm) {
                count(content, op, 6);
                Matrix local {};
                for (std::size_t j = 0; j < 6; ++j)
                    local[j] = operand(content, op, j);
                state.matrix = multiply(state.matrix, local);
            } else if (op.kind == OpKind::w || op_view(content, op) == "M") {
                count(content, op, 1);
                auto n = operand(content, op, 0);
                require(n >= 0, "Negative line style.", "pdf-syntax");
                if (op.kind == OpKind::w)
                    state.width = decimal(n);
                else
                    state.miter = n;
            } else if (op.kind == OpKind::G || op.kind == OpKind::RG || op.kind == OpKind::g || op.kind == OpKind::rg) {
                const auto op_str = op_view(content, op);
                count(content, op, op_str.size() == 1 ? 1 : 3);
                std::vector<std::string> values;
                values.reserve(op.op_count);
                for (std::uint16_t j = 0; j < op.op_count; ++j)
                    values.push_back(decimal(operand(content, op, j)));
                if (op.kind == OpKind::G || op.kind == OpKind::RG) {
                    state.stroke_op = op_str;
                    state.stroke = std::move(values);
                } else {
                    state.fill_op = op_str;
                    state.fill = std::move(values);
                }
            } else if (op.kind == OpKind::gs) {
                count(content, op, 1);
                auto key = name(content, op, 0);
                auto alpha = gs_dict.getKey(key);
                require(alpha.isDictionary(), "Missing graphics state.", "pdf-syntax");
                if (alpha.hasKey("/CA"))
                    state.stroke_alpha = number(alpha.getKey("/CA"));
                if (alpha.hasKey("/ca"))
                    state.fill_alpha = number(alpha.getKey("/ca"));
                if (alpha.hasKey("/LW")) {
                    auto width = number(alpha.getKey("/LW"));
                    require(width >= 0, "Negative line style.", "pdf-syntax");
                    state.width = decimal(width);
                }
                if (alpha.hasKey("/ML")) {
                    auto miter = number(alpha.getKey("/ML"));
                    require(miter >= 0, "Negative line style.", "pdf-syntax");
                    state.miter = miter;
                }
                if (alpha.hasKey("/BM"))
                    state.normal = alpha.getKey("/BM").isNameAndEquals("/Normal");
                if (alpha.hasKey("/SMask"))
                    state.mask = !alpha.getKey("/SMask").isNameAndEquals("/None");
                if (alpha.hasKey("/OP")) {
                    auto stroke = alpha.getKey("/OP");
                    require(stroke.isBool(), "Invalid overprint state.", "pdf-syntax");
                    state.stroke_overprint = state.fill_overprint = stroke.getBoolValue();
                }
                if (alpha.hasKey("/op")) {
                    auto fill = alpha.getKey("/op");
                    require(fill.isBool(), "Invalid overprint state.", "pdf-syntax");
                    state.fill_overprint = fill.getBoolValue();
                }
                if (alpha.hasKey("/AIS")) {
                    auto shape = alpha.getKey("/AIS");
                    require(shape.isBool(), "Invalid alpha-is-shape setting.", "pdf-syntax");
                    state.alpha_shape = shape.getBoolValue();
                }
                result.gs_refs.push_back({op.begin - body_start, op.end - body_start, std::move(key)});
            } else {
                const auto op_str = op_view(content, op);
                require(op_str != "Do", "Nested Form inside instanced template is unsupported.", "unsupported-context");
                require(op_str != "BT", "Text in editable source is unsupported.", "unsupported-context");
                require(op_str != "sh", "Shading in editable source is unsupported.", "unsupported-context");
                require(op_str != "K" && op_str != "k" && op_str != "CS" && op_str != "cs" && op_str != "SC"
                        && op_str != "sc" && op_str != "SCN" && op_str != "scn",
                    "Unsupported editable color space.", "unsupported-context");
            }
        }
        require(stack.empty() && !start && !clipping, "Incomplete rendered graphics object.", "pdf-syntax");
        require(!result.paints.empty(), "Selected element has no editable paths.", "imprinter-error");
        return result;
    }
    struct TargetInfo {
        std::string display {"inline"};
        bool latent {false};
        std::optional<double> max_width;
    };
    class InstancedEmitterImpl final : public InstancedEmitter {
    public:
        InstancedEmitterImpl(QPDF& document, const std::vector<Object>& template_forms, const RenderedLayers& rendered,
            JSON manifest, JSON targets_def, CaptureBudget& budget)
            : document(document)
            , manifest(manifest)
            , budget(budget)
            , page_w(rendered.width)
            , page_h(rendered.height)
        {
            for (const auto& [tname, def] : object(targets_def)) {
                TargetInfo info;
                auto d = def.getDictItem("display");
                info.display = d.isNull() ? "inline" : text(d);
                auto f = def.getDictItem("fill");
                require(f.isNull() || f.getBool(info.latent), "Expected a fill boolean.");
                target_info.emplace(tname, std::move(info));
            }
            for (const auto& [id, parameter] : object(manifest.getDictItem("parameters"))) {
                (void)id;
                auto binding = parameter.getDictItem("binding");
                if (text(binding.getDictItem("property")) == "stroke-width") {
                    const double mw = max_schema_width(parameter.getDictItem("schema"));
                    for (const auto& item : array(binding.getDictItem("targets"))) {
                        auto it = target_info.find(text(item));
                        if (it != target_info.end())
                            it->second.max_width = it->second.max_width ? std::min(*it->second.max_width, mw) : mw;
                    }
                }
            }
            std::vector<bool> tpl_need_latent(template_forms.size(), false);
            run_segments.resize(rendered.runs.size());
            for (std::size_t r = 0; r < rendered.runs.size(); ++r) {
                const auto& run = rendered.runs[r];
                if (run.instanced.empty())
                    continue;
                run_segments[r] = plan_segments(run.instanced);
                const bool latent = target_info.at(run.target).latent;
                for (const auto& seg : run_segments[r])
                    for (const auto& row : seg.rows) {
                        ++row_counts[run.target][row.signature];
                        if (latent)
                            for (const auto& item : row.items)
                                tpl_need_latent[item.tpl_idx] = true;
                    }
            }
            templates.reserve(template_forms.size());
            for (std::size_t t = 0; t < template_forms.size(); ++t)
                templates.push_back(parse_template(document, template_forms[t], page_h, tpl_need_latent[t], budget));
            template_filled.resize(templates.size());
            for (std::size_t t = 0; t < templates.size(); ++t) {
                if (!tpl_need_latent[t])
                    continue;
                for (const auto& p : templates[t].paints)
                    if (fills(p.op))
                        template_filled[t].insert(p.geom_key);
            }
            // Avoid 2-step Form path manifest overhead (~34 B/record) on ultra-dense pages.
            std::size_t total_instanced_records = 0;
            for (const auto& segs : run_segments)
                for (const auto& seg : segs)
                    for (const auto& row : seg.rows)
                        for (const auto& item : row.items)
                            total_instanced_records += templates[item.tpl_idx].paints.size();
            allow_row_forms = (total_instanced_records <= 6000);
        }
        void emit_run(std::size_t run_idx, const RenderedRun& run, const std::string& region,
            const std::string& resource, Object objects, std::string& page_content) override
        {
            const auto& info = target_info.at(run.target);
            const auto& segs = run_segments[run_idx];
            auto l_form = document.newStream();
            auto l_dict = l_form.getDict();
            l_dict.replaceKey("/Type", Object::newName("/XObject"));
            l_dict.replaceKey("/Subtype", Object::newName("/Form"));
            l_dict.replaceKey("/BBox",
                Object::newArray({Object::newInteger(0), Object::newInteger(0), Object::newReal(decimal(page_w)),
                    Object::newReal(decimal(page_h))}));
            auto l_res = Object::newDictionary();
            auto l_xobj = Object::newDictionary();
            auto l_states = Object::newDictionary();
            auto l_props = Object::newDictionary();
            l_res.replaceKey("/XObject", l_xobj);
            l_res.replaceKey("/ExtGState", l_states);
            l_res.replaceKey("/Properties", l_props);
            l_dict.replaceKey("/Resources", l_res);

            std::string l_stream = "1 0 0 -1 0 " + decimal(page_h) + " cm\n";
            if (!allow_row_forms) {
                std::size_t approx = 0;
                for (const auto& seg : segs)
                    for (const auto& row : seg.rows)
                        approx += row.items.size() * 256;
                l_stream.reserve(l_stream.size() + approx);
            }
            auto records = manifest.getDictItem("regions").getDictItem(region).getDictItem("records");
            auto& counts_for_target = row_counts[run.target];
            auto& cache_for_target = row_cache[run.target];
            std::unordered_map<std::string, std::string> sig_to_tname;
            std::unordered_map<std::string, std::size_t> tname_occ;
            std::size_t next_t = 0;

            std::size_t inline_marker = 0;
            std::map<std::pair<std::string, std::string>, std::string> inline_alphas;
            std::unordered_map<std::string, std::string> inline_gs_sigs;
            std::size_t inline_next_gs = 0;
            auto l_path = array_with_step(resource, 0);
            const std::size_t l_path_json_len = encode(l_path, json_limit).size();

            for (const auto& seg : segs) {
                if (!seg.clips.empty()) {
                    l_stream += "q\n";
                    for (const auto& c : seg.clips) {
                        if (c.is_rect) {
                            l_stream += decimal(c.p[0]) + ' ' + decimal(c.p[1]) + ' ' + decimal(c.p[2]) + ' '
                                + decimal(c.p[3]) + " re W n\n";
                        } else {
                            l_stream += decimal(c.p[0]) + ' ' + decimal(c.p[1]) + " m " + decimal(c.p[2]) + ' '
                                + decimal(c.p[3]) + " l " + decimal(c.p[4]) + ' ' + decimal(c.p[5]) + " l "
                                + decimal(c.p[6]) + ' ' + decimal(c.p[7]) + " l h W n\n";
                        }
                    }
                }
                for (const auto& row : seg.rows) {
                    const bool shared = allow_row_forms && counts_for_target.at(row.signature) >= 2;
                    if (shared) {
                        auto cit = cache_for_target.find(row.signature);
                        if (cit == cache_for_target.end())
                            cit = cache_for_target.emplace(row.signature, build_row_form(row, info)).first;
                        const auto& cached = cit->second;
                        auto [tit, fresh_t] = sig_to_tname.try_emplace(row.signature, "T" + std::to_string(next_t));
                        if (fresh_t) {
                            ++next_t;
                            l_xobj.replaceKey("/" + tit->second, cached.form);
                        }
                        const auto& tname = tit->second;
                        const std::size_t occ = tname_occ[tname]++;
                        require(++budget.visits <= 65536, "Form traversal exceeds its limit.", "limit-exceeded");
                        if (row.base_x == 0.0 && row.base_y == 0.0)
                            l_stream += "q /" + tname + " Do Q\n";
                        else
                            l_stream += "q 1 0 0 1 " + decimal(row.base_x) + ' ' + decimal(row.base_y) + " cm /" + tname
                                + " Do Q\n";
                        auto step_path = JSON::makeArray();
                        step_path.addArrayElement(
                            dictionary({{"resource", JSON::makeString(resource)}, {"occurrence", JSON::makeInt(0)}}));
                        step_path.addArrayElement(dictionary({{"resource", JSON::makeString(tname)},
                            {"occurrence", JSON::makeInt(static_cast<long long>(occ))}}));
                        const std::size_t path_json_len = encode(step_path, json_limit).size();
                        for (const auto& pm : cached.paints) {
                            if (info.max_width && pm.has_stroke)
                                check_page_bound(pm.expanded_box, row.base_x, row.base_y, pm.internal_clips, seg.clips,
                                    page_w, page_h);
                            require(++budget.records <= 500000, "Paint records exceed 500000.", "limit-exceeded");
                            auto rec = dictionary({{"path", step_path}, {"marker", JSON::makeString(pm.marker)},
                                {"baseline", JSON::makeString(pm.baseline_id)}, {"fill", JSON::makeString(pm.fill)}});
                            metadata(record_shell + pm.baseline_id.size() + pm.fill.size() + pm.marker.size()
                                + path_json_len + 1);
                            records.addArrayElement(rec);
                        }
                    } else {
                        std::vector<PaintMeta> item_metas;
                        const bool translate = row.base_x != 0.0 || row.base_y != 0.0;
                        if (translate)
                            l_stream += "q 1 0 0 1 " + decimal(row.base_x) + ' ' + decimal(row.base_y) + " cm\n";
                        append_row_body(row, info, l_stream, l_states, l_props, inline_marker, inline_alphas,
                            inline_gs_sigs, inline_next_gs, item_metas, nullptr);
                        if (translate)
                            l_stream += "Q\n";
                        for (const auto& pm : item_metas) {
                            if (info.max_width && pm.has_stroke)
                                check_page_bound(pm.expanded_box, row.base_x, row.base_y, pm.internal_clips, seg.clips,
                                    page_w, page_h);
                            require(++budget.records <= 500000, "Paint records exceed 500000.", "limit-exceeded");
                            auto rec = dictionary({{"path", l_path}, {"marker", JSON::makeString(pm.marker)},
                                {"baseline", JSON::makeString(pm.baseline_id)}, {"fill", JSON::makeString(pm.fill)}});
                            metadata(record_shell + pm.baseline_id.size() + pm.fill.size() + pm.marker.size()
                                + l_path_json_len + 1);
                            records.addArrayElement(rec);
                        }
                    }
                }
                if (!seg.clips.empty())
                    l_stream += "Q\n";
            }
            auto compressed = flate_fast(l_stream, pdf_limit, budget.remaining);
            l_form.replaceStreamData(compressed, Object::newName("/FlateDecode"), Object::newNull());
            objects.replaceKey("/" + resource, l_form);
            page_content += "/Figure /" + region + " BDC\n";
            page_content += "q /" + resource + " Do Q\n";
            page_content += "EMC\n";
        }

    private:
        static constexpr std::size_t record_shell
            = std::string_view("{\"baseline\":\"\",\"fill\":\"\",\"marker\":\"\",\"path\":}").size();
        static JSON array_with_step(const std::string& resource, std::size_t occ)
        {
            auto path = JSON::makeArray();
            path.addArrayElement(dictionary({{"resource", JSON::makeString(resource)},
                {"occurrence", JSON::makeInt(static_cast<long long>(occ))}}));
            return path;
        }
        void metadata(std::size_t bytes)
        {
            require(bytes <= manifest_limit - budget.metadata, "Captured manifest exceeds 16 MiB.", "limit-exceeded");
            budget.metadata += bytes;
        }
        std::string register_baseline(const TemplatePaint& paint, const std::string& display)
        {
            std::string key;
            key.reserve(64);
            key += paint.op;
            key.push_back('\0');
            key += paint.width;
            key.push_back('\0');
            key += paint.stroke_op;
            for (const auto& s : paint.stroke) {
                key.push_back('\0');
                key += s;
            }
            key.push_back('\1');
            key += paint.fill_op;
            for (const auto& s : paint.fill) {
                key.push_back('\0');
                key += s;
            }
            key.push_back('\1');
            key += paint.stroke_alpha;
            key.push_back('\0');
            key += paint.fill_alpha;
            key.push_back('\0');
            key += display;
            auto found = budget.baselines.find(key);
            if (found != budget.baselines.end())
                return found->second;
            auto baseline_id = "B" + std::to_string(budget.baselines.size());
            auto baseline = dictionary({{"paint", JSON::makeString(paint.op)}, {"width", JSON::makeString(paint.width)},
                {"stroke",
                    dictionary({{"operator", JSON::makeString(paint.stroke_op)}, {"operands", strings(paint.stroke)}})},
                {"fill",
                    dictionary({{"operator", JSON::makeString(paint.fill_op)}, {"operands", strings(paint.fill)}})},
                {"strokeOpacity", JSON::makeString(paint.stroke_alpha)},
                {"fillOpacity", JSON::makeString(paint.fill_alpha)}, {"display", JSON::makeString(display)},
                {"fillRule", JSON::makeString(paint.op.ends_with('*') ? "evenodd" : "nonzero")}});
            metadata(encode(baseline, json_limit).size() + baseline_id.size() + 4);
            budget.baselines.emplace(std::move(key), baseline_id);
            manifest.getDictItem("baselines").addDictionaryMember(baseline_id, baseline);
            return baseline_id;
        }
        void append_row_body(const PlannedRow& row, const TargetInfo& info, std::string& out, Object states,
            Object props, std::size_t& next_marker, std::map<std::pair<std::string, std::string>, std::string>& alphas,
            std::unordered_map<std::string, std::string>& gs_sigs, std::size_t& next_gs, std::vector<PaintMeta>& metas,
            Box* bbox_out)
        {
            const bool hidden = info.display == "none";
            for (const auto& item : row.items) {
                const auto& tpl = templates[item.tpl_idx];
                std::unordered_map<std::string, std::string> gs_remap;
                for (const auto& k : tpl.extgstate_order) {
                    const auto& sig = tpl.extgstate_sigs.at(k);
                    auto existing = gs_sigs.find(k);
                    if (existing != gs_sigs.end()) {
                        if (existing->second == sig)
                            continue;
                        std::string new_name;
                        do {
                            new_name = "/TojiGS" + std::to_string(next_gs++);
                        } while (states.hasKey(new_name));
                        states.replaceKey(new_name, tpl.extgstates.at(k));
                        gs_sigs.emplace(new_name, sig);
                        gs_remap.emplace(k, std::move(new_name));
                    } else if (states.hasKey(k)) {
                        std::string new_name;
                        do {
                            new_name = "/TojiGS" + std::to_string(next_gs++);
                        } while (states.hasKey(new_name));
                        states.replaceKey(new_name, tpl.extgstates.at(k));
                        gs_sigs.emplace(new_name, sig);
                        gs_remap.emplace(k, std::move(new_name));
                    } else {
                        states.replaceKey(k, tpl.extgstates.at(k));
                        gs_sigs.emplace(k, sig);
                    }
                }
                std::vector<Edit> edits;
                edits.reserve(tpl.paints.size() + gs_remap.size());
                for (const auto& gr : tpl.gs_refs) {
                    auto rit = gs_remap.find(gr.key);
                    if (rit != gs_remap.end())
                        edits.push_back({gr.begin, gr.end, rit->second + " gs"});
                }
                const auto& filled_set = template_filled[item.tpl_idx];
                for (const auto& paint : tpl.paints) {
                    std::string_view fill = fills(paint.op)                                   ? "existing"
                        : info.latent && paint.closed && !filled_set.contains(paint.geom_key) ? "latent"
                                                                                              : "none";
                    auto marker = "P" + std::to_string(next_marker++);
                    require(!props.hasKey("/" + marker), "Paint resource conflicts.", "imprinter-error");
                    props.replaceKey("/" + marker, Object::newDictionary());
                    auto baseline_id = register_baseline(paint, info.display);
                    const std::string ca = hidden ? "0" : paint.stroke_alpha;
                    const std::string fa = hidden ? "0" : paint.fill_alpha;
                    auto pair = std::make_pair(ca, fa);
                    auto ait = alphas.find(pair);
                    std::string alpha_name;
                    if (ait != alphas.end())
                        alpha_name = ait->second;
                    else {
                        do {
                            alpha_name = "/TojiAlpha" + std::to_string(alphas.size());
                        } while (states.hasKey(alpha_name));
                        auto value = Object::newDictionary();
                        value.replaceKey("/Type", Object::newName("/ExtGState"));
                        value.replaceKey("/CA", Object::newReal(ca));
                        value.replaceKey("/ca", Object::newReal(fa));
                        states.replaceKey(alpha_name, document.makeIndirectObject(value));
                        alphas.emplace(std::move(pair), alpha_name);
                    }
                    std::string replacement;
                    replacement.reserve(paint.path_bytes.size() + 96);
                    replacement += "\n/Figure /";
                    replacement += marker;
                    replacement += " BDC\nq ";
                    replacement += paint.width;
                    replacement += " w ";
                    for (const auto& n : paint.stroke) {
                        replacement += n;
                        replacement += ' ';
                    }
                    replacement += paint.stroke_op;
                    replacement += ' ';
                    for (const auto& n : paint.fill) {
                        replacement += n;
                        replacement += ' ';
                    }
                    replacement += paint.fill_op;
                    replacement += ' ';
                    replacement += alpha_name;
                    replacement += " gs\n";
                    replacement += paint.path_bytes;
                    replacement += '\n';
                    replacement += paint.op;
                    replacement += "\nQ EMC\n";
                    edits.push_back({paint.start_rel, paint.end_rel, std::move(replacement)});

                    const bool has_stroke = strokes(paint.op);
                    double radius = 0.0;
                    if (info.max_width && has_stroke)
                        radius = *info.max_width * (72.0 / 25.4) * std::max(std::sqrt(2.0), paint.miter) / 2.0;
                    require(std::isfinite(radius), "Stroke extent arithmetic overflow.", "unsupported-context");
                    Box exp_box {paint.local_box[0] - radius + item.rel_dx, paint.local_box[1] - radius + item.rel_dy,
                        paint.local_box[2] + radius + item.rel_dx, paint.local_box[3] + radius + item.rel_dy};
                    for (double v : exp_box)
                        require(std::isfinite(v), "Stroke extent arithmetic overflow.", "unsupported-context");
                    std::vector<Box> shifted_clips;
                    shifted_clips.reserve(paint.internal_clips.size());
                    for (const auto& ic : paint.internal_clips)
                        shifted_clips.push_back(
                            {ic[0] + item.rel_dx, ic[1] + item.rel_dy, ic[2] + item.rel_dx, ic[3] + item.rel_dy});
                    if (bbox_out) {
                        const double pad
                            = std::max(radius, paint.width_val * std::max(std::sqrt(2.0), paint.miter)) + 16.0;
                        Box bb {paint.local_box[0] - pad + item.rel_dx, paint.local_box[1] - pad + item.rel_dy,
                            paint.local_box[2] + pad + item.rel_dx, paint.local_box[3] + pad + item.rel_dy};
                        *bbox_out = {std::min((*bbox_out)[0], bb[0]), std::min((*bbox_out)[1], bb[1]),
                            std::max((*bbox_out)[2], bb[2]), std::max((*bbox_out)[3], bb[3])};
                    }
                    metas.push_back({std::move(marker), std::move(baseline_id), std::string(fill), exp_box, has_stroke,
                        std::move(shifted_clips)});
                }
                std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.first < b.first; });
                if (item.rel_dx == 0.0 && item.rel_dy == 0.0)
                    out += "q\n";
                else
                    out += "q 1 0 0 1 " + item.rel_dx_str + ' ' + item.rel_dy_str + " cm\n";
                std::size_t off = 0;
                auto append_part = [&](std::string_view part) {
                    require(
                        part.size() <= pdf_limit - out.size(), "Annotated stream exceeds its limit.", "limit-exceeded");
                    out.append(part);
                };
                for (const auto& e : edits) {
                    require(e.first >= off && e.last >= e.first && e.last <= tpl.body.size(),
                        "Overlapping capture edits.", "imprinter-error");
                    append_part(std::string_view(tpl.body).substr(off, e.first - off));
                    append_part(e.bytes);
                    off = e.last;
                }
                append_part(std::string_view(tpl.body).substr(off));
                out += "\nQ\n";
            }
        }
        CachedRowForm build_row_form(const PlannedRow& row, const TargetInfo& info)
        {
            auto form = document.newStream();
            auto dict = form.getDict();
            dict.replaceKey("/Type", Object::newName("/XObject"));
            dict.replaceKey("/Subtype", Object::newName("/Form"));
            auto res = Object::newDictionary();
            auto states = Object::newDictionary();
            auto props = Object::newDictionary();
            res.replaceKey("/XObject", Object::newDictionary());
            res.replaceKey("/ExtGState", states);
            res.replaceKey("/Properties", props);
            dict.replaceKey("/Resources", res);

            constexpr double inf = std::numeric_limits<double>::infinity();
            Box bbox {inf, inf, -inf, -inf};
            std::string body;
            body.reserve(row.items.size() * 256);
            std::size_t next_marker = 0;
            std::map<std::pair<std::string, std::string>, std::string> alphas;
            std::unordered_map<std::string, std::string> gs_sigs;
            std::size_t next_gs = 0;
            CachedRowForm cached;
            append_row_body(
                row, info, body, states, props, next_marker, alphas, gs_sigs, next_gs, cached.paints, &bbox);
            require(std::isfinite(bbox[0]), "Row Form has no editable paths.", "imprinter-error");
            dict.replaceKey("/BBox",
                Object::newArray({Object::newReal(decimal(bbox[0])), Object::newReal(decimal(bbox[1])),
                    Object::newReal(decimal(bbox[2])), Object::newReal(decimal(bbox[3]))}));
            auto compressed = flate_fast(body, pdf_limit, budget.remaining);
            form.replaceStreamData(compressed, Object::newName("/FlateDecode"), Object::newNull());
            cached.form = form;
            return cached;
        }
        QPDF& document;
        JSON manifest;
        CaptureBudget& budget;
        double page_w {0};
        double page_h {0};
        bool allow_row_forms {true};
        std::unordered_map<std::string, TargetInfo> target_info;
        std::vector<std::vector<PlannedSegment>> run_segments;
        std::unordered_map<std::string, std::unordered_map<std::string, std::size_t>> row_counts;
        std::unordered_map<std::string, std::unordered_map<std::string, CachedRowForm>> row_cache;
        std::vector<ParsedTemplate> templates;
        std::vector<std::set<std::string>> template_filled;
    };
}
std::unique_ptr<InstancedEmitter> create_instanced_emitter(QPDF& document, const std::vector<Object>& template_forms,
    const RenderedLayers& rendered, JSON manifest, JSON targets_def, CaptureBudget& budget)
{
    return std::make_unique<InstancedEmitterImpl>(document, template_forms, rendered, manifest, targets_def, budget);
}
}

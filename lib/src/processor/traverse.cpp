#include "engine.hh"
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace toji::detail {
static Object checked_resources(Object source, bool editing)
{
    require(source.isDictionary(), "Missing Resources dictionary.");
    auto result = editing ? source.unsafeShallowCopy() : source;
    for (auto key : {"/XObject", "/ExtGState"}) {
        auto child = source.getKey(key);
        if (!child.isNull()) {
            require(child.isDictionary(), "Invalid resource subdictionary.");
            if (editing)
                result.replaceKey(key, child.unsafeShallowCopy());
        }
    }
    return result;
}
static bool group_supported(Object owner)
{
    auto group = owner.getKey("/Group");
    if (group.isNull())
        return true;
    if (!group.isDictionary())
        return false;
    auto isolated = group.getKey("/I"), knockout = group.getKey("/K"), space = group.getKey("/CS");
    return group.getKey("/S").isNameAndEquals("/Transparency") && isolated.isBool() && isolated.getBoolValue()
        && (knockout.isNull() || (knockout.isBool() && !knockout.getBoolValue()))
        && (space.isNameAndEquals("/DeviceGray") || space.isNameAndEquals("/DeviceRGB"));
}
static bool is_alpha_dict(Object alpha)
{
    if (!alpha.isDictionary())
        return false;
    if (!alpha.getKey("/Type").isNameAndEquals("/ExtGState") || !alpha.getKey("/CA").isNumber()
        || !alpha.getKey("/ca").isNumber())
        return false;
    for (const auto& key : alpha.getKeys()) {
        if (key != "/Type" && key != "/CA" && key != "/ca" && !alpha.getKey(key).isNull())
            return false;
    }
    return true;
}
void Engine::verify_marker(Object properties, const std::string& key)
{
    require(properties.isDictionary(), "Missing marker properties.");
    if (properties.isIndirect()) {
        auto gen = properties.getObjGen();
        auto found = verified_markers.find(gen);
        if (found != verified_markers.end() && found->second.contains(key))
            return;
        auto item = properties.getKey(key);
        require(item.isDictionary() && empty_dictionary(item), "Marker must resolve to an empty dictionary.");
        if (verified_markers.size() < 4096 || found != verified_markers.end()) {
            auto& bucket = verified_markers[gen];
            if (bucket.size() < 256 && key.size() <= 4096)
                bucket.insert(key);
        }
        return;
    }
    auto item = properties.getKey(key);
    require(item.isDictionary() && empty_dictionary(item), "Marker must resolve to an empty dictionary.");
}
static std::uint8_t state_flags(const State& state) noexcept
{
    return static_cast<std::uint8_t>((state.normal ? 1U : 0U) | (state.mask ? 2U : 0U)
        | (state.stroke_overprint ? 4U : 0U) | (state.fill_overprint ? 8U : 0U) | (state.groups ? 16U : 0U)
        | (state.alpha_shape ? 32U : 0U) | (state.optional_content ? 64U : 0U) | (state.colors_supported ? 128U : 0U));
}
static Matrix normalize_matrix(Matrix matrix) noexcept
{
    for (double& value : matrix)
        if (value == 0)
            value = 0;
    return matrix;
}
void Engine::record_path_ref(const std::shared_ptr<const Content>& content, std::uint32_t start, std::uint32_t end,
    std::uint64_t hash, const Matrix& matrix, bool latent)
{
    auto normalized = normalize_matrix(matrix);
    PathHashKey key {normalized, hash};
    auto& bucket = latent ? latent_paths : fills;
    auto& refs = bucket[key];
    if (refs.empty()) {
        budget.consume(64);
        if (recording_fills)
            recording_path_bytes += 64;
    }
    const bool already = std::any_of(refs.begin(), refs.end(), [&](const PathRef& existing) {
        return existing.content.get() == content.get() && existing.start == start && existing.end == end;
    });
    if (!already)
        refs.push_back({content, start, end, hash});
    if (recording_fills && recording_latents) {
        auto& recorded = latent ? *recording_latents : *recording_fills;
        recorded.push_back({normalized, {content, start, end, hash}});
    }
}
std::string_view Engine::inspect(Record& record, const std::shared_ptr<const Content>& content_ptr, std::size_t begin,
    std::size_t end, Object states, const State& state,
    std::unordered_map<std::string, std::pair<double, double>>& alphas, std::map<std::string, std::string>& alpha_keys,
    std::size_t& next_alpha, std::vector<Replacement>& replacements, bool editing)
{
    const auto& content = *content_ptr;
    const auto& ops = content.operations;
    require(state.supported(), "Unsupported editable painting context.", "unsupported-context");
    require(state.colors_supported, "Default color-space replacement is unsupported.", "unsupported-context");
    if (target_width_bound[record.target_idx] && record.strokes)
        record.scale = uniform_scale(state.matrix);
    const auto& original_paint = parsed_baselines[record.baseline_key].paint;
    const auto& expected = paint_style(record, false);
    std::string_view alpha_name;
    const auto scope_idx = ops[begin].scope_idx;
    if (scope_idx >= 0) {
        const auto& scope = content.scopes[static_cast<std::size_t>(scope_idx)];
        if (record.fill == FillKind::latent) {
            bool implicit_close = original_paint == "s" || original_paint == "b" || original_paint == "b*";
            require(implicit_close ? scope.closed_implicit : scope.closed_plain, "Open subpath cannot acquire fill.");
        }
        if (!editing && record.fill != FillKind::none && latent_pages.contains(record.page))
            record_path_ref(content_ptr, static_cast<std::uint32_t>(begin + 6), static_cast<std::uint32_t>(end - 2),
                path_geometry_hash(content, begin + 6, end - 2), state.matrix, record.fill == FillKind::latent);
        require(scope.stroke_count == expected.stroke.size(),
            "Invalid operand count for " + std::string(op_view(content, ops[begin + 3])), "pdf-syntax");
        require(scope.fill_count == expected.fill.size(),
            "Invalid operand count for " + std::string(op_view(content, ops[begin + 4])), "pdf-syntax");
        require(op_view(content, ops[begin + 3]) == expected.stroke_op
                && op_view(content, ops[begin + 4]) == expected.fill_op
                && op_view(content, ops[end - 2]) == expected.paint && scope.width == expected.width_num,
            "Current paint disagrees with saved choices.");
        for (std::size_t i = 0; i < expected.stroke.size(); ++i)
            require(scope.stroke[i] == expected.stroke_nums[i], "Current stroke color disagrees with saved choices.");
        for (std::size_t i = 0; i < expected.fill.size(); ++i)
            require(scope.fill[i] == expected.fill_nums[i], "Current fill color disagrees with saved choices.");
        alpha_name = operand_name_at(content, ops[begin + 5].op_begin);
    } else {
        require(end >= begin + 9, "Incomplete paint scope.");
        require(ops[begin + 1].kind == OpKind::q && ops[begin + 2].kind == OpKind::w
                && (ops[begin + 3].kind == OpKind::G || ops[begin + 3].kind == OpKind::RG)
                && (ops[begin + 4].kind == OpKind::g || ops[begin + 4].kind == OpKind::rg)
                && ops[begin + 5].kind == OpKind::gs && is_paint_kind(ops[end - 2].kind)
                && ops[end - 1].kind == OpKind::Q,
            "Invalid paint-scope grammar.");
        count(content, ops[begin + 1], 0);
        count(content, ops[begin + 2], 1);
        count(content, ops[begin + 5], 1);
        count(content, ops[end - 2], 0);
        count(content, ops[end - 1], 0);
        count(content, ops[end], 0);
        bool has_subpath = false;
        bool all_prev_closed = true;
        bool last_closed = false;
        for (std::size_t i = begin + 6; i < end - 2; ++i) {
            const auto& op = ops[i];
            require(is_path_kind(op.kind), "Non-path operation inside paint scope.");
            const auto n = path_arity(op.kind);
            count(content, op, n);
            for (std::uint8_t j = 0; j < n; ++j)
                operand(content, op, j);
            if (empty_move(ops, i, end - 2))
                continue;
            if (op.kind == OpKind::m || op.kind == OpKind::re) {
                if (has_subpath && !last_closed)
                    all_prev_closed = false;
                has_subpath = true;
                last_closed = (op.kind == OpKind::re);
            } else {
                require(has_subpath, "Path has no current subpath.");
                last_closed = (op.kind == OpKind::h);
            }
        }
        require(has_subpath, "Empty paint path.");
        if (ops[end - 3].kind != OpKind::m
            && (original_paint == "s" || original_paint == "b" || original_paint == "b*"))
            last_closed = true;
        if (record.fill == FillKind::latent)
            require(all_prev_closed && last_closed, "Open subpath cannot acquire fill.");
        if (!editing && record.fill != FillKind::none && latent_pages.contains(record.page))
            record_path_ref(content_ptr, static_cast<std::uint32_t>(begin + 6), static_cast<std::uint32_t>(end - 2),
                path_geometry_hash(content, begin + 6, end - 2), state.matrix, record.fill == FillKind::latent);
        count(content, ops[begin + 3], expected.stroke.size());
        count(content, ops[begin + 4], expected.fill.size());
        require(op_view(content, ops[begin + 3]) == expected.stroke_op
                && op_view(content, ops[begin + 4]) == expected.fill_op
                && op_view(content, ops[end - 2]) == expected.paint
                && operand(content, ops[begin + 2], 0) == expected.width_num,
            "Current paint disagrees with saved choices.");
        for (std::size_t i = 0; i < expected.stroke.size(); ++i)
            require(operand(content, ops[begin + 3], i) == expected.stroke_nums[i],
                "Current stroke color disagrees with saved choices.");
        for (std::size_t i = 0; i < expected.fill.size(); ++i)
            require(operand(content, ops[begin + 4], i) == expected.fill_nums[i],
                "Current fill color disagrees with saved choices.");
        alpha_name = operand_name(content, ops[begin + 5], 0);
    }
    std::pair<double, double> actual;
    bool hit = false;
    std::string alpha_str(alpha_name);
    if (auto cached = alphas.find(alpha_str); cached != alphas.end()) {
        actual = cached->second;
        hit = true;
    } else if (!editing && states.isIndirect()) {
        if (auto dict_it = resource_alphas.find(states.getObjGen()); dict_it != resource_alphas.end())
            if (auto found = dict_it->second.find(alpha_str); found != dict_it->second.end()) {
                actual = found->second;
                hit = true;
            }
    }
    if (!hit) {
        require(states.isDictionary(), "Missing alpha resources.");
        auto alpha = states.getKey(alpha_str);
        require(is_alpha_dict(alpha), "Invalid paint alpha resource.");
        actual = {alpha.getKey("/CA").getNumericValue(), alpha.getKey("/ca").getNumericValue()};
        if (alpha_str.size() <= 4096) {
            if (alphas.size() < 256)
                alphas.emplace(alpha_str, actual);
            if (!editing && states.isIndirect()
                && (resource_alphas.size() < 4096 || resource_alphas.contains(states.getObjGen()))) {
                auto& bucket = resource_alphas[states.getObjGen()];
                if (bucket.size() < 256)
                    bucket.emplace(alpha_str, actual);
            }
        }
    }
    require(actual.first == expected.stroke_alpha_num && actual.second == expected.fill_alpha_num,
        "Current alpha disagrees with saved choices.");
    if (!editing)
        return alpha_name;
    const auto& next = paint_style(record, true);
    if (next.width == expected.width && next.stroke == expected.stroke && next.fill == expected.fill
        && next.stroke_op == expected.stroke_op && next.fill_op == expected.fill_op && next.paint == expected.paint
        && next.stroke_alpha == expected.stroke_alpha && next.fill_alpha == expected.fill_alpha)
        return alpha_name;
    std::string_view key = alpha_name;
    std::string allocated_key;
    if (next.stroke_alpha != expected.stroke_alpha || next.fill_alpha != expected.fill_alpha) {
        auto replacement_alpha = Object::newDictionary();
        replacement_alpha.replaceKey("/Type", Object::newName("/ExtGState"));
        replacement_alpha.replaceKey("/CA", Object::newReal(next.stroke_alpha));
        replacement_alpha.replaceKey("/ca", Object::newReal(next.fill_alpha));
        auto signature = replacement_alpha.unparseResolved();
        if (alpha_keys.empty() && next_alpha == 0) {
            for (const auto& [existing_key, existing] : states.ditems()) {
                if (!existing_key.starts_with("/TojiAlpha") || !existing.isDictionary())
                    continue;
                alpha_keys.try_emplace(existing.unparseResolved(), existing_key);
            }
        }
        if (auto found = alpha_keys.find(signature); found != alpha_keys.end())
            key = found->second;
        else {
            while (states.hasKey("/TojiAlpha" + std::to_string(next_alpha)))
                ++next_alpha;
            allocated_key = "/TojiAlpha" + std::to_string(next_alpha++);
            states.replaceKey(allocated_key, replacement_alpha);
            if (alphas.size() < 256)
                alphas.emplace(allocated_key, std::make_pair(next.stroke_alpha_num, next.fill_alpha_num));
            key = alpha_keys.emplace(std::move(signature), std::move(allocated_key)).first->second;
        }
    }
    std::string prefix;
    prefix.reserve(next.base_prefix.size() + key.size() + 3);
    prefix += next.base_prefix;
    prefix += key;
    prefix += " gs";
    replacements.push_back({ops[begin + 2].begin, ops[begin + 5].end, std::move(prefix)});
    replacements.push_back({ops[end - 2].begin, ops[end - 2].end, next.paint});
    return key;
}
std::size_t content_cache_bytes(const Content& content)
{
    return sizeof(Content) + content.bytes->capacity() + content.operations.capacity() * sizeof(Operation)
        + content.operands.capacity() * sizeof(Operand) + content.scopes.capacity() * sizeof(PaintScope)
        + content.long_op_lens.size() * (sizeof(std::uint32_t) * 2 + sizeof(void*) * 2) + content.decoded_name_bytes;
}
std::shared_ptr<const Content> Engine::parsed(const std::string& data)
{
    auto found = index.contents.find(data);
    if (found != index.contents.end())
        return found->second;
    std::shared_ptr<const Content> result;
    if (previous) {
        auto cached = previous->contents.find(data);
        if (cached != previous->contents.end())
            result = cached->second;
    }
    if (!result)
        result = std::make_shared<Content>(tokenize(data));
    const auto size = content_cache_bytes(*result);
    // Retain visited syntax so obsolete input streams cannot crowd out the output.
    constexpr std::size_t cache_limit = std::size_t {64} * 1024 * 1024;
    if (size <= cache_limit - index.bytes) {
        index.contents.emplace(*result->bytes, result);
        index.bytes += size;
    }
    return result;
}
std::shared_ptr<const Content> Engine::stream_content(Object stream)
{
    if (stream.isIndirect()) {
        auto found = decoded_streams.find(stream.getObjGen());
        if (found != decoded_streams.end()) {
            budget.consume(found->second->bytes->size());
            return found->second;
        }
    }
    auto bytes = decode(stream, budget);
    auto content = parsed(bytes);
    if (stream.isIndirect())
        decoded_streams.emplace(stream.getObjGen(), content);
    return content;
}
static std::string form_attributes_key(Object original, Object resources, std::size_t limit)
{
    auto attributes = original.getDict().unsafeShallowCopy();
    auto signature = resources.unsafeShallowCopy();
    auto states = resources.getKey("/ExtGState");
    if (states.isDictionary()) {
        auto copied = states.unsafeShallowCopy();
        for (const auto& [state_name, alpha] : states.ditems()) {
            if (is_alpha_dict(alpha)) {
                auto resolved = Object::newDictionary();
                for (auto key : {"/Type", "/CA", "/ca"})
                    resolved.replaceKey(key, alpha.getKey(key).shallowCopy());
                copied.replaceKey(state_name, resolved);
            }
        }
        signature.replaceKey("/ExtGState", copied);
    }
    attributes.replaceKey("/Resources", signature);
    for (auto key : {"/Length", "/Filter", "/DecodeParms"})
        attributes.removeKey(key);
    return encode(attributes.getJSON(2), limit);
}
Object Engine::styled_form(Object original, const std::string& data, Object resources)
{
    constexpr std::size_t cache_limit = std::size_t {8} * 1024 * 1024;
    auto orig_dict = original.getDict();
    // Tagged Forms retain their own structure-tree identity.
    const bool cacheable
        = !orig_dict.hasKey("/StructParent") && !orig_dict.hasKey("/StructParents") && data.size() <= cache_limit;
    if (cacheable) {
        auto found = forms.find(data);
        if (found != forms.end()) {
            std::string incoming_key;
            bool have_incoming = false;
            try {
                incoming_key = form_attributes_key(original, resources, cache_limit - data.size());
                have_incoming = true;
            } catch (const Error& error) {
                if (error.code() != "limit-exceeded")
                    throw;
            }
            if (have_incoming) {
                for (auto& entry : found->second) {
                    if (entry.attr_key.empty()) {
                        try {
                            auto computed
                                = form_attributes_key(entry.original, entry.resources, cache_limit - data.size());
                            if (computed.size() <= cache_limit - form_bytes) {
                                form_bytes += computed.size();
                                entry.attr_key = std::move(computed);
                            } else
                                continue;
                        } catch (const Error& error) {
                            if (error.code() != "limit-exceeded")
                                throw;
                            continue;
                        }
                    }
                    if (entry.attr_key == incoming_key)
                        return entry.result;
                }
            }
        }
    }
    auto dict = orig_dict.shallowCopy();
    dict.replaceKey("/Resources", resources);
    dict.removeKey("/Length");
    dict.removeKey("/Filter");
    dict.removeKey("/DecodeParms");
    auto result = document.newStream();
    result.replaceDict(dict);
    compress(result, data, budget);
    if (cacheable) {
        auto found = forms.find(data);
        const std::size_t entry_size
            = sizeof(CachedForm) + (found == forms.end() ? data.size() + sizeof(void*) * 4 : 0);
        if (entry_size <= cache_limit - form_bytes) {
            form_bytes += entry_size;
            forms[data].push_back({original, resources, {}, result});
        }
    }
    return result;
}
static Matrix parse_form_matrix(Object dict, const Matrix& parent)
{
    auto matrix = dict.getKey("/Matrix");
    if (matrix.isNull())
        return parent;
    require(matrix.isArray() && matrix.getArrayNItems() == 6, "Invalid Form Matrix.");
    Matrix local {};
    for (int j = 0; j < 6; ++j) {
        auto n = matrix.getArrayItem(j);
        require(n.isNumber(), "Invalid Form Matrix number.");
        local[static_cast<std::size_t>(j)] = n.getNumericValue();
    }
    return multiply(parent, local);
}
static void apply_extgstate(const Content& content, const Operation& op, Object extgstate_dict, State& state,
    std::unordered_set<std::string_view>& used_states, bool editing)
{
    count(content, op, 1);
    auto alpha_key = operand_name(content, op, 0);
    auto alpha = extgstate_dict.getKeyIfDict(std::string(alpha_key));
    if (editing)
        used_states.insert(alpha_key);
    require(alpha.isDictionary(), "Missing graphics-state resource.", "pdf-syntax");
    auto blend = alpha.getKey("/BM"), mask = alpha.getKey("/SMask");
    if (!blend.isNull())
        state.normal = blend.isNameAndEquals("/Normal");
    if (!mask.isNull())
        state.mask = !mask.isNameAndEquals("/None");
    auto stroke = alpha.getKey("/OP"), fill = alpha.getKey("/op");
    if (!stroke.isNull()) {
        require(stroke.isBool(), "Invalid stroke overprint.");
        state.stroke_overprint = state.fill_overprint = stroke.getBoolValue();
    }
    if (!fill.isNull()) {
        require(fill.isBool(), "Invalid fill overprint.");
        state.fill_overprint = fill.getBoolValue();
    }
    auto shape = alpha.getKey("/AIS");
    if (!shape.isNull()) {
        require(shape.isBool(), "Invalid alpha-is-shape setting.");
        state.alpha_shape = shape.getBoolValue();
    }
}
static std::string apply_stream_replacements(
    std::string_view data, std::vector<Replacement>& replacements, Budget& budget)
{
    std::sort(replacements.begin(), replacements.end(), [](const auto& a, const auto& b) { return a.begin < b.begin; });
    std::string result;
    result.reserve(data.size());
    std::size_t position = 0;
    for (const auto& edit : replacements) {
        require(position <= edit.begin && edit.begin <= edit.end && edit.end <= data.size(),
            "Overlapping style replacements.");
        require(
            edit.begin - position <= stream_limit - result.size(), "Edited stream exceeds 32 MiB.", "limit-exceeded");
        result.append(data, position, edit.begin - position);
        require(edit.bytes.size() <= stream_limit - result.size(), "Edited stream exceeds 32 MiB.", "limit-exceeded");
        result += edit.bytes;
        position = edit.end;
    }
    require(data.size() - position <= stream_limit - result.size(), "Edited stream exceeds 32 MiB.", "limit-exceeded");
    result.append(data, position, data.size() - position);
    budget.consume(result.size());
    return result;
}
struct Engine::FormTraversal {
    FormTraversal(Engine& engine, const std::shared_ptr<const Content>& content, Object resources,
        std::optional<std::size_t> region, const std::vector<Step>& path, std::size_t page, double unit, bool editing,
        std::size_t depth, bool* locator_changed, bool* resources_changed)
        : engine(engine)
        , content(content)
        , resources(resources)
        , properties_dict(resources.getKey("/Properties"))
        , extgstate_dict(resources.getKey("/ExtGState"))
        , region(region)
        , path(path)
        , page(page)
        , unit(unit)
        , editing(editing)
        , depth(depth)
        , locator_changed(locator_changed)
        , resources_changed(resources_changed)
    {
    }
    Engine& engine;
    const std::shared_ptr<const Content>& content;
    Object resources;
    Object properties_dict;
    Object extgstate_dict;
    std::optional<std::size_t> region;
    const std::vector<Step>& path;
    std::size_t page {0};
    double unit {1};
    bool editing {false};
    std::size_t depth {0};
    bool* locator_changed {nullptr};
    bool* resources_changed {nullptr};
    const std::unordered_map<std::string_view, std::size_t>* active_markers {nullptr};
    std::unordered_map<std::string, std::pair<double, double>> alphas;
    std::map<std::string, std::string> alpha_keys;
    std::unordered_map<std::string_view, std::size_t> do_counts;
    bool has_null_resource_form {false};
    std::size_t next_alpha {0}, next_form {0};
    struct PendingFormEdit {
        std::size_t op_begin {0};
        std::size_t op_end {0};
        std::string orig_key;
        std::size_t orig_occurrence {0};
        std::optional<std::size_t> region;
        std::optional<Object> replacement;
    };
    std::vector<PendingFormEdit> pending_forms;
    std::vector<State> stack;
    std::map<std::string, std::size_t> invocations;
    std::vector<Replacement> replacements;
    std::unordered_set<std::string_view> replaced_states, used_states;
    std::set<std::string> replaced_forms, used_forms;
    std::vector<std::size_t> oc_ends;
    bool inherited_unvisited_form {false};
    std::size_t region_end {std::numeric_limits<std::size_t>::max()}, region_depth {0};
    bool pending_clip {false}, pending_path {false}, text_object {false};
    std::size_t path_start {0};

    void bind_markers()
    {
        active_markers = nullptr;
        if (!region)
            return;
        const auto& locators = engine.shape_locators[engine.region_shape[*region]];
        auto found = locators.find(path);
        if (found != locators.end())
            active_markers = &found->second;
    }

    void resolve_pending_forms()
    {
        if (!editing || pending_forms.empty())
            return;
        struct KeyInfo {
            std::size_t total {0};
            std::size_t replaced {0};
            bool same_obj {true};
            Object first_obj;
        };
        std::unordered_map<std::string, KeyInfo> key_info;
        for (const auto& edit : pending_forms) {
            auto& ki = key_info[edit.orig_key];
            ++ki.total;
            if (edit.replacement) {
                if (ki.replaced == 0)
                    ki.first_obj = *edit.replacement;
                else if (!edit.replacement->isIndirect() || !ki.first_obj.isIndirect()
                    || edit.replacement->getObjGen() != ki.first_obj.getObjGen())
                    ki.same_obj = false;
                ++ki.replaced;
            }
        }
        auto xobjects = resources.getKeyIfDict("/XObject");
        std::unordered_set<std::string> in_place_keys;
        if (!has_null_resource_form) {
            for (const auto& [k, ki] : key_info) {
                if (ki.replaced > 0 && ki.replaced == ki.total && ki.same_obj && ki.total == do_counts[k]) {
                    xobjects.replaceKey(k, ki.first_obj);
                    if (resources_changed)
                        *resources_changed = true;
                    in_place_keys.insert(k);
                    used_forms.insert(k);
                }
            }
        }
        std::map<std::optional<std::size_t>, std::unordered_map<std::string, std::size_t>> rewritten_occ;
        std::map<std::size_t, std::map<Step, std::pair<std::string, std::size_t>>> region_step_rewrites;
        for (const auto& edit : pending_forms) {
            std::string next_key = edit.orig_key;
            if (auto repl = edit.replacement; repl.has_value() && !in_place_keys.contains(edit.orig_key)) {
                while (xobjects.hasKey("/TojiForm" + std::to_string(next_form)))
                    ++next_form;
                next_key = "/TojiForm" + std::to_string(next_form++);
                xobjects.replaceKey(next_key, *repl);
                replacements.push_back({edit.op_begin, edit.op_end, next_key + " Do"});
                replaced_forms.insert(edit.orig_key);
            }
            const auto next_occ = rewritten_occ[edit.region][next_key]++;
            if (const auto reg = edit.region;
                reg.has_value() && (next_key != edit.orig_key || next_occ != edit.orig_occurrence)) {
                const auto rid = *reg;
                region_step_rewrites[rid].emplace(
                    Step {edit.orig_key.substr(1), edit.orig_occurrence}, std::make_pair(next_key.substr(1), next_occ));
                engine.region_locator_changed[rid] = 1;
                if (locator_changed)
                    *locator_changed = true;
            }
            used_forms.insert(next_key);
        }
        const std::size_t step_depth = path.size();
        for (const auto& [rid, rewrites] : region_step_rewrites) {
            for (auto rec_idx : engine.region_records[rid]) {
                auto& record = engine.records.at(rec_idx);
                if (record.path.size() <= step_depth || !std::equal(path.begin(), path.end(), record.path.begin()))
                    continue;
                auto rewrite = rewrites.find(record.path[step_depth]);
                if (rewrite == rewrites.end())
                    continue;
                auto steps = array(record.locator.getDictItem("path"));
                steps[step_depth] = dictionary({{"resource", JSON::makeString(rewrite->second.first)},
                    {"occurrence", JSON::makeInt(static_cast<long long>(rewrite->second.second))}});
                auto next_path = JSON::makeArray();
                for (const auto& step : steps)
                    next_path.addArrayElement(step);
                record.locator = copy_object(record.locator);
                record.locator.addDictionaryMember("path", next_path);
            }
        }
        pending_forms.clear();
    }

    bool handle_figure_bdc(std::size_t& i, const State& state)
    {
        const auto& ops = content->operations;
        const auto& operands = content->operands;
        const auto& op = ops[i];
        if (op.kind != OpKind::BDC || operand_name_at(*content, op.op_begin) != "/Figure"
            || operands[op.op_begin + 1].type() != QPDFTokenizer::tt_name)
            return false;
        const auto key_sv = operand_name_at(*content, op.op_begin + 1);
        const auto marker_sv = key_sv.substr(1);
        if (depth == 0) {
            auto found = engine.page_markers.find(std::make_pair(page, std::string(marker_sv)));
            if (found != engine.page_markers.end()) {
                require(!region && !pending_path && !text_object, "Nested or interrupted page region.");
                region = found->second;
                require(++engine.regions_found[*region] == 1, "Ambiguous page region.");
                engine.verify_marker(properties_dict, std::string(key_sv));
                region_end = op.match_end;
                region_depth = stack.size();
                invocations.clear();
                bind_markers();
                return true;
            }
        }
        if (!active_markers || !region)
            return false;
        auto match = active_markers->find(marker_sv);
        if (match == active_markers->end())
            return false;
        require(!pending_clip && !pending_path && !text_object, "Ambiguous or interrupted paint scope.");
        const auto rid = *region;
        auto r = engine.region_records[rid][match->second];
        require(++engine.records[r].found == 1, "Ambiguous paint marker.");
        engine.verify_marker(properties_dict, std::string(key_sv));
        engine.records[r].unit = unit;
        engine.record_order[rid].push_back(r);
        auto effective = state;
        effective.optional_content = effective.optional_content || !oc_ends.empty();
        const auto end = op.match_end;
        if (editing) {
            auto orig_alpha = operand_name(*content, ops[i + 5], 0);
            used_states.emplace(!engine.changed_targets.contains(engine.records[r].target_idx)
                    ? orig_alpha
                    : engine.inspect(engine.records[r], content, i, end, extgstate_dict, effective, alphas, alpha_keys,
                          next_alpha, replacements, true));
            replaced_states.emplace(orig_alpha);
        } else {
            static_cast<void>(engine.inspect(engine.records[r], content, i, end, extgstate_dict, effective, alphas,
                alpha_keys, next_alpha, replacements, false));
        }
        i = end;
        return true;
    }

    void replay_form(std::size_t rid, const ValidatedForm& cached, bool track_latent)
    {
        engine.budget.consume(cached.consumed_bytes);
        require(cached.visits <= 65536 - engine.budget.visits, "Form traversal exceeds limit.", "limit-exceeded");
        engine.budget.visits += cached.visits;
        const auto& reg_recs = engine.region_records[rid];
        for (const auto& [local_idx, scale] : cached.matched) {
            auto r = reg_recs[local_idx];
            require(++engine.records[r].found == 1, "Ambiguous paint marker.");
            engine.records[r].scale = scale;
            engine.records[r].unit = unit;
            engine.record_order[rid].push_back(r);
        }
        if (track_latent) {
            for (const auto& pk : cached.fills)
                engine.record_path_ref(pk.ref.content, pk.ref.start, pk.ref.end, pk.ref.hash, pk.matrix, false);
            for (const auto& pk : cached.latents)
                engine.record_path_ref(pk.ref.content, pk.ref.start, pk.ref.end, pk.ref.hash, pk.matrix, true);
        }
    }

    void visit_form(const Operation& op, const State& state)
    {
        count(*content, op, 1);
        auto key = name(*content, op, 0);
        auto occurrence = invocations[key]++;
        auto xobjects = resources.getKeyIfDict("/XObject");
        auto form = xobjects.getKeyIfDict(key);
        require(form.isStream(), "Missing XObject resource.", "pdf-syntax");
        if (!form.getDict().getKey("/Subtype").isNameAndEquals("/Form")) {
            if (editing)
                pending_forms.push_back({op.begin, op.end, key, occurrence, region, std::nullopt});
            return;
        }
        require(!pending_path && !text_object, "Form interrupts a graphics object.", "pdf-syntax");
        auto child_path = path;
        if (region)
            child_path.push_back({key.substr(1), occurrence});
        std::optional<Object> replacement_obj;
        if (!editing || (region && engine.changed_paths[*region].contains(child_path))) {
            struct AncestorGuard {
                std::set<QPDFObjGen>& set;
                QPDFObjGen gen;
                ~AncestorGuard() { set.erase(gen); }
            };
            require(engine.ancestors.insert(form.getObjGen()).second, "Cyclic Form invocation.");
            AncestorGuard ancestor_guard {engine.ancestors, form.getObjGen()};
            auto dict = form.getDict();
            auto child_resources = dict.getKey("/Resources");
            if (region)
                require(child_resources.isDictionary(), "Located Form must have explicit Resources.");
            if (child_resources.isNull())
                child_resources = resources;
            child_resources = checked_resources(child_resources, editing);
            auto child_state = state;
            child_state.groups = state.groups && group_supported(dict);
            child_state.optional_content = state.optional_content || !oc_ends.empty() || dict.hasKey("/OC");
            auto defaults = resources.getKey("/ColorSpace");
            if (!defaults.isNull() && defaults.isDictionary()
                && (defaults.hasKey("/DefaultGray") || defaults.hasKey("/DefaultRGB")))
                child_state.groups = false;
            child_state.matrix = parse_form_matrix(dict, state.matrix);
            const bool can_cache_read = !editing && depth == 0 && region.has_value() && form.isIndirect();
            const bool can_cache_edit = editing && depth == 0 && region.has_value() && form.isIndirect()
                && !dict.hasKey("/StructParent") && !dict.hasKey("/StructParents");
            const bool track_latent = !editing && engine.latent_pages.contains(page);
            struct RecordGuard {
                std::vector<OwnedPathRef>*& fills_slot;
                std::vector<OwnedPathRef>*& latents_slot;
                std::size_t& bytes_slot;
                std::vector<OwnedPathRef>* prev_fills;
                std::vector<OwnedPathRef>* prev_latents;
                std::size_t prev_bytes;
                ~RecordGuard()
                {
                    fills_slot = prev_fills;
                    latents_slot = prev_latents;
                    bytes_slot = prev_bytes;
                }
            };
            if (can_cache_read || can_cache_edit) {
                auto og = form.getObjGen();
                FormVisitKey visit_key {og.getObj(), og.getGen(), normalize_matrix(child_state.matrix), unit,
                    engine.region_shape[*region], child_path, state_flags(child_state), track_latent};
                auto& cache = editing ? engine.edited_forms : engine.validated_forms;
                if (auto found = cache.find(visit_key); found != cache.end()) {
                    replay_form(*region, found->second, track_latent);
                    if (editing && found->second.copy)
                        replacement_obj = *found->second.copy;
                } else {
                    auto rem_before = engine.budget.remaining;
                    auto visits_before = engine.budget.visits;
                    auto order_before = engine.record_order[*region].size();
                    bool child_locator_changed = false;
                    bool child_resources_changed = false;
                    ValidatedForm entry;
                    RecordGuard guard {engine.recording_fills, engine.recording_latents, engine.recording_path_bytes,
                        engine.recording_fills, engine.recording_latents, engine.recording_path_bytes};
                    if (track_latent) {
                        engine.recording_fills = &entry.fills;
                        engine.recording_latents = &entry.latents;
                        engine.recording_path_bytes = 0;
                    }
                    auto child_content = engine.stream_content(form);
                    auto rewritten = engine.owner(child_content, child_resources, child_state, page, region, child_path,
                        unit, editing, depth + 1, &child_locator_changed, &child_resources_changed);
                    auto path_bytes = engine.recording_path_bytes;
                    auto owner_bytes = (rem_before - engine.budget.remaining) - path_bytes;
                    engine.recording_fills = guard.prev_fills;
                    engine.recording_latents = guard.prev_latents;
                    engine.recording_path_bytes = guard.prev_bytes;
                    if (child_locator_changed && locator_changed)
                        *locator_changed = true;
                    std::optional<Object> copy;
                    if (editing && (rewritten || child_resources_changed)) {
                        if (rewritten)
                            copy = engine.styled_form(form, *rewritten, child_resources);
                        else {
                            auto shallow = form.copyStream();
                            shallow.getDict().replaceKey("/Resources", child_resources);
                            copy = std::move(shallow);
                        }
                        replacement_obj = *copy;
                    }
                    if ((!editing || !child_locator_changed) && cache.size() < 4096) {
                        entry.consumed_bytes = owner_bytes;
                        entry.visits = engine.budget.visits - visits_before;
                        const auto base
                            = engine.region_records[*region].empty() ? 0 : engine.region_records[*region].front();
                        const auto& order = engine.record_order[*region];
                        entry.matched.reserve(order.size() - order_before);
                        for (std::size_t k = order_before; k < order.size(); ++k)
                            entry.matched.emplace_back(order[k] - base, engine.records[order[k]].scale);
                        entry.copy = std::move(copy);
                        cache.emplace(std::move(visit_key), std::move(entry));
                    }
                }
            } else {
                bool handled_subform = false;
                const bool can_subform = depth >= 1 && region.has_value() && form.isIndirect()
                    && (!editing || (!dict.hasKey("/StructParent") && !dict.hasKey("/StructParents")));
                if (can_subform) {
                    const auto& loc_map = engine.shape_locators[engine.region_shape[*region]];
                    auto loc_it = loc_map.find(child_path);
                    bool is_leaf = false;
                    if (loc_it != loc_map.end()) {
                        auto next_it = std::next(loc_it);
                        is_leaf = next_it == loc_map.end() || next_it->first.size() <= child_path.size()
                            || !std::equal(child_path.begin(), child_path.end(), next_it->first.begin());
                    }
                    if (is_leaf) {
                        handled_subform = true;
                        auto og = form.getObjGen();
                        auto norm_m = normalize_matrix(child_state.matrix);
                        SubFormKey sub_key {og.getObj(), og.getGen(), {norm_m[0], norm_m[1], norm_m[2], norm_m[3]},
                            unit, engine.region_target[*region], state_flags(child_state), track_latent,
                            loc_it->second.size()};
                        auto& sub_cache = editing ? engine.edited_subforms : engine.validated_subforms;
                        auto& sub_count = editing ? engine.edited_subform_count : engine.validated_subform_count;
                        const auto& reg_recs = engine.region_records[*region];
                        const ValidatedSubForm* hit = nullptr;
                        if (auto bit = sub_cache.find(sub_key); bit != sub_cache.end()) {
                            for (const auto& entry : bit->second) {
                                if (entry.matched.size() != loc_it->second.size())
                                    continue;
                                bool all_match = true;
                                for (const auto& sm : entry.matched) {
                                    auto mit = loc_it->second.find(sm.marker);
                                    if (mit == loc_it->second.end()) {
                                        all_match = false;
                                        break;
                                    }
                                    const auto& rec = engine.records[reg_recs[mit->second]];
                                    if (rec.baseline_key != sm.baseline_key || rec.fill != sm.fill) {
                                        all_match = false;
                                        break;
                                    }
                                }
                                if (all_match) {
                                    hit = &entry;
                                    break;
                                }
                            }
                        }
                        if (hit) {
                            engine.budget.consume(hit->consumed_bytes);
                            require(hit->visits <= 65536 - engine.budget.visits, "Form traversal exceeds limit.",
                                "limit-exceeded");
                            engine.budget.visits += hit->visits;
                            for (const auto& sm : hit->matched) {
                                auto r = reg_recs[loc_it->second.at(sm.marker)];
                                require(++engine.records[r].found == 1, "Ambiguous paint marker.");
                                engine.records[r].scale = sm.scale;
                                engine.records[r].unit = unit;
                                engine.record_order[*region].push_back(r);
                            }
                            if (track_latent) {
                                const double dtx = child_state.matrix[4] - hit->base_tx;
                                const double dty = child_state.matrix[5] - hit->base_ty;
                                for (const auto& pk : hit->fills) {
                                    Matrix m = pk.matrix;
                                    m[4] += dtx;
                                    m[5] += dty;
                                    engine.record_path_ref(
                                        pk.ref.content, pk.ref.start, pk.ref.end, pk.ref.hash, m, false);
                                }
                                for (const auto& pk : hit->latents) {
                                    Matrix m = pk.matrix;
                                    m[4] += dtx;
                                    m[5] += dty;
                                    engine.record_path_ref(
                                        pk.ref.content, pk.ref.start, pk.ref.end, pk.ref.hash, m, true);
                                }
                            }
                            if (editing && hit->copy)
                                replacement_obj = *hit->copy;
                        } else {
                            auto rem_before = engine.budget.remaining;
                            auto visits_before = engine.budget.visits;
                            auto order_before = engine.record_order[*region].size();
                            bool child_locator_changed = false;
                            bool child_resources_changed = false;
                            ValidatedSubForm entry;
                            entry.base_tx = child_state.matrix[4];
                            entry.base_ty = child_state.matrix[5];
                            RecordGuard guard {engine.recording_fills, engine.recording_latents,
                                engine.recording_path_bytes, engine.recording_fills, engine.recording_latents,
                                engine.recording_path_bytes};
                            if (track_latent) {
                                engine.recording_fills = &entry.fills;
                                engine.recording_latents = &entry.latents;
                                engine.recording_path_bytes = 0;
                            }
                            auto child_content = engine.stream_content(form);
                            auto rewritten = engine.owner(child_content, child_resources, child_state, page, region,
                                child_path, unit, editing, depth + 1, &child_locator_changed, &child_resources_changed);
                            auto sub_path_bytes = engine.recording_path_bytes;
                            auto owner_bytes = (rem_before - engine.budget.remaining) - sub_path_bytes;
                            engine.recording_fills = guard.prev_fills;
                            engine.recording_latents = guard.prev_latents;
                            engine.recording_path_bytes = guard.prev_bytes;
                            if (track_latent && guard.prev_fills && guard.prev_latents) {
                                guard.prev_fills->insert(
                                    guard.prev_fills->end(), entry.fills.begin(), entry.fills.end());
                                guard.prev_latents->insert(
                                    guard.prev_latents->end(), entry.latents.begin(), entry.latents.end());
                                engine.recording_path_bytes += sub_path_bytes;
                            }
                            if (child_locator_changed && locator_changed)
                                *locator_changed = true;
                            std::optional<Object> copy;
                            if (editing && (rewritten || child_resources_changed)) {
                                if (rewritten)
                                    copy = engine.styled_form(form, *rewritten, child_resources);
                                else {
                                    auto shallow = form.copyStream();
                                    shallow.getDict().replaceKey("/Resources", child_resources);
                                    copy = std::move(shallow);
                                }
                                replacement_obj = *copy;
                            }
                            if ((!editing || !child_locator_changed) && sub_count < 4096) {
                                auto& bucket = sub_cache[sub_key];
                                if (bucket.size() < 8) {
                                    entry.consumed_bytes = owner_bytes;
                                    entry.visits = engine.budget.visits - visits_before;
                                    const auto& order = engine.record_order[*region];
                                    entry.matched.reserve(order.size() - order_before);
                                    for (std::size_t k = order_before; k < order.size(); ++k) {
                                        const auto& rec = engine.records[order[k]];
                                        entry.matched.push_back({rec.marker, rec.baseline_key, rec.fill, rec.scale});
                                    }
                                    entry.copy = std::move(copy);
                                    bucket.push_back(std::move(entry));
                                    ++sub_count;
                                }
                            }
                        }
                    }
                }
                if (!handled_subform) {
                    bool child_resources_changed = false;
                    auto child_content = engine.stream_content(form);
                    auto rewritten = engine.owner(child_content, child_resources, child_state, page, region, child_path,
                        unit, editing, depth + 1, locator_changed, &child_resources_changed);
                    if (editing && (rewritten || child_resources_changed)) {
                        if (rewritten)
                            replacement_obj = engine.styled_form(form, *rewritten, child_resources);
                        else {
                            auto shallow = form.copyStream();
                            shallow.getDict().replaceKey("/Resources", child_resources);
                            replacement_obj = std::move(shallow);
                        }
                    }
                }
            }
        } else if (editing && form.getDict().getKey("/Resources").isNull()) {
            inherited_unvisited_form = true;
        }
        if (editing)
            pending_forms.push_back({op.begin, op.end, key, occurrence, region, std::move(replacement_obj)});
    }

    std::optional<std::string> run(State state)
    {
        bind_markers();
        auto colors = resources.getKey("/ColorSpace");
        state.colors_supported = colors.isNull()
            || (colors.isDictionary() && !colors.hasKey("/DefaultGray") && !colors.hasKey("/DefaultRGB"));
        const auto& ops = content->operations;
        const auto& operands = content->operands;
        if (editing) {
            for (const auto& op : ops) {
                if (op.kind == OpKind::Do && op.op_count == 1 && operands[op.op_begin].type() == QPDFTokenizer::tt_name)
                    ++do_counts[operand_name_at(*content, op.op_begin)];
            }
            if (auto xobjects = resources.getKeyIfDict("/XObject"); xobjects.isDictionary()) {
                for (const auto& [xk, cnt] : do_counts) {
                    (void)cnt;
                    auto obj = xobjects.getKey(std::string(xk));
                    if (obj.isStream() && obj.getDict().getKey("/Subtype").isNameAndEquals("/Form")
                        && obj.getDict().getKey("/Resources").isNull()) {
                        has_null_resource_form = true;
                        break;
                    }
                }
            }
        }
        for (std::size_t i = 0; i < ops.size(); ++i) {
            const auto& op = ops[i];
            if ((op.kind == OpKind::BMC || op.kind == OpKind::BDC) && operand_name_at(*content, op.op_begin) == "/OC")
                oc_ends.push_back(op.match_end);
            if (handle_figure_bdc(i, state))
                continue;
            while (!oc_ends.empty() && i == oc_ends.back())
                oc_ends.pop_back();
            if (i == region_end) {
                require(stack.size() == region_depth && !pending_path && !text_object,
                    "Region does not contain complete graphics objects.");
                region.reset();
                active_markers = nullptr;
                invocations.clear();
                region_end = std::numeric_limits<std::size_t>::max();
            }
            switch (op.kind) {
            case OpKind::q:
                count(*content, op, 0);
                require(stack.size() < 64, "Graphics state exceeds depth 64.", "limit-exceeded");
                stack.push_back(state);
                break;
            case OpKind::Q:
                count(*content, op, 0);
                require(!stack.empty(), "Graphics-state underflow.", "pdf-syntax");
                state = stack.back();
                stack.pop_back();
                break;
            case OpKind::cm: {
                count(*content, op, 6);
                Matrix local {};
                for (std::size_t j = 0; j < 6; ++j)
                    local[j] = operand(*content, op, j);
                state.matrix = multiply(state.matrix, local);
                break;
            }
            case OpKind::gs:
                apply_extgstate(*content, op, extgstate_dict, state, used_states, editing);
                break;
            case OpKind::Do:
                visit_form(op, state);
                break;
            case OpKind::BT:
                count(*content, op, 0);
                require(!text_object && !pending_path, "Invalid text object.", "pdf-syntax");
                text_object = true;
                break;
            case OpKind::ET:
                count(*content, op, 0);
                require(text_object, "Text-object underflow.", "pdf-syntax");
                text_object = false;
                break;
            case OpKind::m:
            case OpKind::l:
            case OpKind::c:
            case OpKind::v:
            case OpKind::y:
            case OpKind::h:
            case OpKind::re:
                if (!pending_path)
                    path_start = i;
                pending_path = true;
                break;
            case OpKind::W:
            case OpKind::W_star:
                pending_clip = true;
                break;
            case OpKind::f:
            case OpKind::f_star:
            case OpKind::B:
            case OpKind::B_star:
            case OpKind::b:
            case OpKind::b_star:
                if (!editing && pending_path && engine.latent_pages.contains(page))
                    engine.record_path_ref(content, static_cast<std::uint32_t>(path_start),
                        static_cast<std::uint32_t>(i), path_geometry_hash(*content, path_start, i), state.matrix,
                        false);
                pending_path = pending_clip = false;
                break;
            case OpKind::S:
            case OpKind::s:
            case OpKind::n:
                pending_path = pending_clip = false;
                break;
            default:
                break;
            }
        }
        require(stack.empty() && !pending_path && !text_object, "Unbalanced content graphics objects.", "pdf-syntax");
        resolve_pending_forms();
        if (!editing || replacements.empty())
            return std::nullopt;
        auto result = apply_stream_replacements(*content->bytes, replacements, engine.budget);
        if (!inherited_unvisited_form) {
            for (const auto& key : replaced_states)
                if (key.starts_with("/TojiAlpha") && !used_states.contains(key))
                    extgstate_dict.removeKey(std::string(key));
            for (const auto& key : replaced_forms)
                if (key.starts_with("/TojiForm") && !used_forms.contains(key))
                    resources.getKey("/XObject").removeKey(key);
        }
        return result;
    }
};
std::optional<std::string> Engine::owner(const std::shared_ptr<const Content>& content, Object resources, State state,
    std::size_t page, std::optional<std::size_t> region, const std::vector<Step>& path, double unit, bool editing,
    std::size_t depth, bool* locator_changed, bool* resources_changed)
{
    require(depth <= 16 && ++budget.visits <= 65536, "Form traversal exceeds limit.", "limit-exceeded");
    FormTraversal traversal {
        *this, content, resources, region, path, page, unit, editing, depth, locator_changed, resources_changed};
    return traversal.run(state);
}
void Engine::traverse(bool editing, const std::set<std::size_t>* active_pages)
{
    styles.clear();
    validated_forms.clear();
    edited_forms.clear();
    validated_subforms.clear();
    edited_subforms.clear();
    validated_subform_count = 0;
    edited_subform_count = 0;
    regions_found.assign(region_names.size(), 0);
    for (auto& order : record_order)
        order.clear();
    fills.clear();
    latent_paths.clear();
    for (auto& record : records)
        record.found = 0;
    for (std::size_t p = 0; p < pages.size(); ++p) {
        if (editing && !changed_pages.contains(p))
            continue;
        fills.clear();
        latent_paths.clear();
        auto page = pages[p];
        auto owner_object = page.getObjectHandle();
        auto unit_object = owner_object.getKey("/UserUnit");
        double unit = 1;
        if (!unit_object.isNull()) {
            require(unit_object.isNumber(), "Invalid page UserUnit.");
            unit = unit_object.getNumericValue();
        }
        require(std::isfinite(unit) && unit > 0 && unit <= 75000, "Invalid page UserUnit.");
        auto streams = page.getPageContents();
        std::shared_ptr<const Content> page_content;
        if (streams.size() == 1)
            page_content = stream_content(streams.front());
        else {
            std::string data;
            for (const auto& stream : streams) {
                auto bytes = decode(stream, budget);
                require(bytes.size() < stream_limit - data.size(), "Page content exceeds 32 MiB.", "limit-exceeded");
                data += bytes;
                data += '\n';
            }
            page_content = parsed(data);
        }
        auto resources = checked_resources(page.getAttribute("/Resources", false), editing);
        State state;
        state.groups = group_supported(owner_object);
        bool page_resources_changed = false;
        auto rewritten = owner(
            page_content, resources, state, p, std::nullopt, {}, unit, editing, 0, nullptr, &page_resources_changed);
        for (const auto& [key, latents] : latent_paths) {
            auto found = fills.find(key);
            if (found == fills.end())
                continue;
            std::unordered_set<std::string> fill_geoms;
            fill_geoms.reserve(found->second.size());
            for (const auto& ref : found->second)
                fill_geoms.emplace(path_geometry(*ref.content, ref.start, ref.end));
            for (const auto& ref : latents)
                require(!fill_geoms.contains(path_geometry(*ref.content, ref.start, ref.end)),
                    "Latent stroke duplicates a separate fill.");
        }
        if (editing && (rewritten || page_resources_changed)) {
            owner_object.replaceKey("/Resources", resources);
            if (rewritten) {
                auto stream = document.newStream();
                compress(stream, *rewritten, budget);
                owner_object.replaceKey("/Contents", stream);
            }
        }
    }
    for (std::size_t rid = 0; rid < region_names.size(); ++rid) {
        if (editing
            && (!changed_targets.contains(region_target[rid])
                || (active_pages && !active_pages->contains(region_page[rid]))))
            continue;
        require(regions_found[rid] == 1, "Missing page region: " + region_names[rid]);
        require(record_order[rid] == region_records[rid], "Paint locators are missing or out of execution order.");
    }
    for (const auto& record : records)
        if (!editing
            || (changed_targets.contains(record.target_idx) && (!active_pages || active_pages->contains(record.page))))
            require(record.found == 1, "Unresolved paint locator.");
}
}

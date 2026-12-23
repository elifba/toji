#include "engine.hh"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <utility>

namespace toji::detail {
static std::vector<std::string> rgb(JSON value)
{
    auto hex = text(value);
    std::vector<std::string> result;
    result.reserve(3);
    for (int i = 1; i < 7; i += 2)
        result.push_back(decimal(std::stoi(hex.substr(i, 2), nullptr, 16) / 255.0));
    return result;
}
static Style compute_style(const Record& record, const ParsedBaseline& b, const std::map<std::string, JSON>& selected)
{
    Style result;
    result.width = b.width;
    result.stroke_op = b.stroke_op;
    result.fill_op = b.fill_op;
    result.paint = b.paint;
    result.stroke_alpha = b.stroke_alpha;
    result.fill_alpha = b.fill_alpha;
    result.stroke = b.stroke;
    result.fill = b.fill;
    result.width_num = b.width_num;
    result.stroke_alpha_num = b.stroke_alpha_num;
    result.fill_alpha_num = b.fill_alpha_num;
    result.stroke_nums = b.stroke_nums;
    result.fill_nums = b.fill_nums;
    for (const auto& [property, choice] : selected) {
        if (property == "stroke-width") {
            auto physical = number(choice);
            auto local = physical * (72.0 / 25.4) / record.unit / record.scale;
            require(std::isfinite(local) && local > 0, "Unrepresentable physical width.", "unsupported-context");
            result.width = decimal(local);
            result.width_num = pdf_number(result.width);
            require(result.width_num > 0
                    && std::abs(result.width_num * record.scale * record.unit * (25.4 / 72.0) - physical) <= 1e-8,
                "Physical width cannot be serialized accurately.", "unsupported-context");
        } else if (property == "stroke-color") {
            result.stroke_op = "RG";
            result.stroke = rgb(choice);
            for (std::size_t i = 0; i < result.stroke.size(); ++i)
                result.stroke_nums[i] = pdf_number(result.stroke[i]);
        } else if (property == "fill-color") {
            result.fill_op = "rg";
            result.fill = rgb(choice);
            for (std::size_t i = 0; i < result.fill.size(); ++i)
                result.fill_nums[i] = pdf_number(result.fill[i]);
        } else if (property == "stroke-opacity") {
            result.stroke_alpha = decimal(number(choice));
            result.stroke_alpha_num = pdf_number(result.stroke_alpha);
        } else if (property == "fill-opacity") {
            result.fill_alpha = decimal(number(choice));
            result.fill_alpha_num = pdf_number(result.fill_alpha);
        }
    }
    if (record.fill == FillKind::latent && result.fill_alpha_num > 0) {
        result.paint = result.paint == "s" ? "b" : "B";
        if (b.fill_rule == "evenodd")
            result.paint += '*';
    }
    auto display = selected.contains("display") ? text(selected.at("display")) : b.display;
    if (display == "none") {
        result.stroke_alpha = result.fill_alpha = "0";
        result.stroke_alpha_num = result.fill_alpha_num = 0;
    }
    result.base_prefix = result.width + " w ";
    for (const auto& n : result.stroke) {
        result.base_prefix += n;
        result.base_prefix += ' ';
    }
    result.base_prefix += result.stroke_op;
    result.base_prefix += ' ';
    for (const auto& n : result.fill) {
        result.base_prefix += n;
        result.base_prefix += ' ';
    }
    result.base_prefix += result.fill_op;
    result.base_prefix += ' ';
    return result;
}
const Style& Engine::paint_style(const Record& record, bool editing)
{
    StyleKey key {record.target_idx, record.baseline_key, record.fill, editing, record.scale, record.unit};
    auto found = styles.find(key);
    if (found != styles.end())
        return found->second;
    auto selected = editing ? choices[record.target_idx] : original_choices[record.target_idx];
    if (!record.strokes)
        for (auto property : {"stroke-width", "stroke-color", "stroke-opacity"})
            selected.erase(property);
    if (record.fill == FillKind::none)
        for (auto property : {"fill-color", "fill-opacity"})
            selected.erase(property);
    return styles.emplace(key, compute_style(record, parsed_baselines[record.baseline_key], selected)).first->second;
}
std::optional<JSON> Engine::baseline(const Record& record, const std::string& property)
{
    const auto& b = parsed_baselines[record.baseline_key];
    if (property == "display")
        return JSON::makeString(b.display);
    if (property == "stroke-width") {
        auto width = b.width_num;
        auto physical = width * record.scale * record.unit * (25.4 / 72.0);
        if (!std::isfinite(physical) || (width > 0 && physical == 0))
            return std::nullopt;
        return JSON::makeNumber(decimal(physical));
    }
    if (property == "stroke-opacity" || property == "fill-opacity")
        return JSON::makeNumber(decimal(property == "stroke-opacity" ? b.stroke_alpha_num : b.fill_alpha_num));
    const auto& values = property == "stroke-color" ? b.stroke_nums : b.fill_nums;
    const auto count = property == "stroke-color" ? b.stroke.size() : b.fill.size();
    std::ostringstream hex;
    hex << '#' << std::uppercase << std::hex << std::setfill('0');
    for (std::size_t i = 0; i < (count == 1 ? 3 : count); ++i) {
        auto n = count == 1 ? values[0] : values[i];
        auto byte = std::round(n * 255);
        if (byte / 255.0 != n)
            return std::nullopt;
        hex << std::setw(2) << static_cast<int>(byte);
    }
    return JSON::makeString(hex.str());
}
JSON Engine::summary(const std::string& id, JSON parameter)
{
    if (summaries.contains(id))
        return summaries.at(id);
    auto property = text(parameter.getDictItem("binding").getDictItem("property"));
    auto schema = parameter.getDictItem("schema");
    std::vector<JSON> colors;
    if (property.ends_with("color")) {
        auto annotation = schema.getDictItem("default");
        if (!annotation.isNull())
            colors.push_back(annotation);
        auto choices_enum = schema.getDictItem("enum");
        if (!choices_enum.isNull())
            for (const auto& choice : array(choices_enum))
                colors.push_back(choice);
    }
    JSON first;
    bool unrepresentable = false;
    std::string raw_first;
    std::set<std::tuple<std::size_t, double, double>> seen;
    for (const auto& index : parameter_records.at(id)) {
        const auto& record = records.at(index);
        auto key = std::make_tuple(record.baseline_key, property == "stroke-width" ? record.scale : 1,
            property == "stroke-width" ? record.unit : 1);
        if (!seen.insert(std::move(key)).second)
            continue;
        auto candidate = baseline(record, property);
        auto raw = candidate ? candidate->unparse() : "";
        if (!candidate && property == "stroke-width") {
            raw = decimal(parsed_baselines[record.baseline_key].width_num) + " " + decimal(record.scale) + " "
                + decimal(record.unit);
        } else if (!candidate) {
            const auto& b = parsed_baselines[record.baseline_key];
            const auto& nums = property == "stroke-color" ? b.stroke_nums : b.fill_nums;
            const auto n = property == "stroke-color" ? b.stroke.size() : b.fill.size();
            raw.clear();
            for (std::size_t i = 0; i < (n == 1 ? 3 : n); ++i)
                raw += decimal(n == 1 ? nums[0] : nums[i]) + " ";
        }
        if (candidate && !colors.empty()) {
            auto canonical = text(*candidate);
            for (const auto& choice : colors) {
                auto spelling = text(choice);
                if (std::equal(spelling.begin(), spelling.end(), canonical.begin(), canonical.end(),
                        [](char a, char b) { return (a >= 'a' && a <= 'f' ? a - 'a' + 'A' : a) == b; })) {
                    candidate = choice;
                    break;
                }
            }
        }
        if (raw_first.empty()) {
            raw_first = raw;
            if (candidate)
                first = *candidate;
        } else if (raw != raw_first)
            return summaries[id] = dictionary({{"kind", JSON::makeString("mixed")}});
        if (!candidate) {
            unrepresentable = true;
            continue;
        }
        try {
            value(*candidate, schema, property);
        } catch (const Error&) {
            unrepresentable = true;
        }
    }
    if (unrepresentable)
        return summaries[id] = dictionary({{"kind", JSON::makeString("unrepresentable")},
                   {"reason", JSON::makeString("The original paint has no value in this parameter's domain.")}});
    return summaries[id] = dictionary({{"kind", JSON::makeString("uniform")}, {"value", first}});
}
void Engine::update(JSON next, const std::set<std::size_t>* active_pages)
{
    changed_targets.clear();
    changed_pages.clear();
    changed_paths.assign(region_names.size(), {});
    region_locator_changed.assign(region_names.size(), 0);
    for (auto& target_choice : choices)
        target_choice.clear();
    std::unordered_set<std::size_t> invalidated;
    for (const auto& [id, parameter] : object(next.getDictItem("parameters"))) {
        auto previous_param = parameters.at(id);
        bool saved = !previous_param.getDictItem("value").isNull();
        bool supplied = !parameter.getDictItem("value").isNull();
        bool changed = saved != supplied
            || (saved && supplied && !equal(previous_param.getDictItem("value"), parameter.getDictItem("value")));
        if (changed)
            for (auto index : parameter_records.at(id))
                invalidated.insert(records.at(index).page);
        auto binding = parameter.getDictItem("binding");
        auto prop = text(binding.getDictItem("property"));
        for (const auto& target : array(binding.getDictItem("targets"))) {
            auto tid = target_ids.at(text(target));
            if (changed)
                changed_targets.insert(tid);
            if (supplied)
                choices[tid][prop] = parameter.getDictItem("value");
        }
    }
    for (const auto& record : records) {
        if (!changed_targets.contains(record.target_idx))
            continue;
        if (active_pages && !active_pages->contains(record.page))
            continue;
        changed_pages.insert(record.page);
        auto& paths = changed_paths[record.region_idx];
        for (std::size_t n = 1; n <= record.path.size(); ++n)
            paths.emplace(record.path.begin(), record.path.begin() + static_cast<std::ptrdiff_t>(n));
    }
    // Editing visits only changed occurrences; the caller validates the complete serialized result.
    traverse(true, active_pages);
    if (std::any_of(region_locator_changed.begin(), region_locator_changed.end(),
            [](std::uint8_t changed) { return changed != 0; })) {
        locators_dirty = true;
        auto updated_regions = copy_object(next.getDictItem("regions"));
        for (std::size_t rid = 0; rid < region_names.size(); ++rid) {
            if (!region_locator_changed[rid])
                continue;
            const auto& id = region_names[rid];
            auto region = copy_object(member(updated_regions, id));
            auto refs = region.getDictItem("baselineRefs");
            auto locs = JSON::makeArray();
            for (auto index : region_records[rid]) {
                auto loc = records.at(index).locator;
                if (!refs.isNull()) {
                    loc = copy_object(loc);
                    loc.addDictionaryMember("baseline", member(refs, text(loc.getDictItem("baseline"))));
                }
                locs.addArrayElement(loc);
            }
            auto replaced = dictionary(
                {{"page", region.getDictItem("page")}, {"marker", region.getDictItem("marker")}, {"records", locs}});
            updated_regions.addDictionaryMember(id, replaced);
        }
        next.addDictionaryMember("regions", updated_regions);
    }
    if (!invalidated.empty()) {
        auto annotations = JSON::makeArray();
        auto page_list = array(next.getDictItem("pages"));
        for (std::size_t index = 0; index < page_list.size(); ++index) {
            if (!invalidated.contains(index) || page_list[index].getDictItem("preview").isNull()) {
                annotations.addArrayElement(page_list[index]);
                continue;
            }
            auto page = JSON::makeDictionary();
            for (const auto& [key, val] : object(page_list[index]))
                if (key != "preview")
                    page.addDictionaryMember(key, val);
            annotations.addArrayElement(page);
        }
        next.addDictionaryMember("pages", annotations);
    }
    manifest = std::move(next);
    parameters = object(manifest.getDictItem("parameters"));
}
std::string Engine::write(JSON next)
{
    update(next);
    return save(manifest);
}
}

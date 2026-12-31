#include "contract.hh"
#include "imprinter/internal.hh"
#include "pipeline.hh"
#include "processor/engine.hh"
#ifdef TOJI_VEIN
#include "imprint.h"
#endif
#include <algorithm>
#include <new>
#include <qpdf/Pipeline.hh>
#include <qpdf/QPDFEFStreamObjectHelper.hh>
#include <qpdf/QPDFEmbeddedFileDocumentHelper.hh>
#include <qpdf/QPDFFileSpecObjectHelper.hh>
#include <qpdf/QPDFPageDocumentHelper.hh>
#include <qpdf/QPDFWriter.hh>
#include <set>

namespace toji {
namespace {
    using namespace detail;
    using Object = QPDFObjectHandle;
    JSON declaration(const std::string& bytes, bool preview)
    {
        auto root = parse(bytes, "declaration");
        auto present = fields(root, {"targets", "parameters"}, {"groups", "profileSets", "publication", "page"});
        if (present.contains("publication"))
            publication(root.getDictItem("publication"), "declaration");
        auto targets = object(root.getDictItem("targets"));
        auto parameters = object(root.getDictItem("parameters"));
        require(targets.empty() == parameters.empty(), "Targets and parameters must be empty together.");
        if (present.contains("page")) {
            auto page = root.getDictItem("page");
            auto supplied = fields(page, {}, {"name", "tags"});
            require(!supplied.empty(), "Page annotations must not be empty.");
            page_metadata(page);
        }
        require(!targets.empty() || present.contains("page") || preview, "Declaration has no paint or page metadata.");
        require(!targets.empty() || (!present.contains("groups") && !present.contains("profileSets")),
            "Metadata-only declarations cannot contain paint presentation.");
        for (const auto& [id, target] : targets) {
            identifier(id);
            auto fields_present = fields(target, {"selectors"}, {"fill", "display"});
            auto selectors = array(target.getDictItem("selectors"));
            require(!selectors.empty(), "Target selectors must not be empty.");
            std::set<std::string> unique;
            for (const auto& selector : selectors)
                require(unique.insert(text(selector)).second, "Repeated selector.");
            if (fields_present.contains("fill")) {
                bool value = false;
                require(target.getDictItem("fill").getBool(value), "Target fill must be a boolean.");
            }
            if (fields_present.contains("display")) {
                auto display = text(target.getDictItem("display"));
                require(display == "inline" || display == "none", "Invalid target display.");
            }
        }
        std::set<std::pair<std::string, std::string>> bound;
        std::set<std::string> used_targets;
        for (const auto& [id, parameter] : parameters) {
            identifier(id);
            auto fields_present = fields(parameter, {"schema", "binding"}, {"value", "family", "key"});
            auto binding = parameter.getDictItem("binding");
            fields(binding, {"targets", "property"});
            auto property = text(binding.getDictItem("property"));
            require(std::set<std::string> {"stroke-width", "stroke-color", "stroke-opacity", "fill-color",
                        "fill-opacity", "display"}
                        .contains(property),
                "Unsupported parameter property.");
            schema(parameter.getDictItem("schema"), property);
            if (fields_present.contains("value"))
                value(parameter.getDictItem("value"), parameter.getDictItem("schema"), property);
            auto selected = array(binding.getDictItem("targets"));
            require(!selected.empty(), "Binding targets must not be empty.");
            for (const auto& target : selected) {
                auto target_id = text(target);
                require(targets.contains(target_id) && bound.emplace(target_id, property).second,
                    "Unknown, duplicate, or conflicting binding target.");
                used_targets.insert(target_id);
            }
        }
        require(used_targets.size() == targets.size(), "Every target requires a parameter binding.");
        semantics(parameters, "declaration");
        if (present.contains("profileSets"))
            profile_sets(root.getDictItem("profileSets"), parameters);
        auto groups = present.contains("groups") ? root.getDictItem("groups") : JSON::makeArray();
        std::set<std::string> grouped;
        for (const auto& group : array(groups)) {
            auto group_fields = fields(group, {"title", "parameters"}, {"description", "details"});
            text(group.getDictItem("title"));
            annotations(group, group_fields);
            for (const auto& id : array(group.getDictItem("parameters")))
                require(parameters.contains(text(id)) && grouped.insert(text(id)).second,
                    "Unknown or repeated group parameter.");
        }
        auto remaining = JSON::makeArray();
        for (const auto& [id, definition] : parameters) {
            (void)definition;
            if (!grouped.contains(id))
                remaining.addArrayElement(JSON::makeString(id));
        }
        if (!array(remaining).empty())
            groups.addArrayElement(
                dictionary({{"title", JSON::makeString("Other controls")}, {"parameters", remaining}}));
        if (!parameters.empty())
            root.addDictionaryMember("groups", groups);
        return root;
    }
    std::string serialize(QPDF& document)
    {
        std::size_t remaining = pdf_limit;
        Buffer output(pdf_limit, remaining);
        QPDFWriter writer(document);
        writer.setOutputPipeline(&output);
        writer.setDecodeLevel(qpdf_dl_none);
        writer.setCompressStreams(false);
        writer.setMinimumPDFVersion(manifest_pdf_version);
        writer.setDeterministicID(true);
        writer.write();
        require(document.getWarnings().empty(), "Produced PDF contains warnings.", "pdf-syntax");
        return std::move(output.bytes);
    }
    std::string package(QPDF& document, JSON root, const std::optional<std::string>& png)
    {
        auto payload = detail::encode(root, manifest_limit);
#ifdef TOJI_VEIN
        auto layers = serialize(document);
        std::string_view preview = png ? std::string_view(*png) : "";
        std::string output(std::min(pdf_limit, layers.size() + payload.size() + preview.size() + 4096), '\0');
        auto write = [&] {
            auto size = toji_package(reinterpret_cast<const uint8_t*>(layers.data()), layers.size(),
                reinterpret_cast<const uint8_t*>(payload.data()), payload.size(),
                reinterpret_cast<const uint8_t*>(preview.data()), preview.size(),
                reinterpret_cast<uint8_t*>(output.data()), output.size());
            require(size != -1 && size <= static_cast<int32_t>(pdf_limit), "Packaged PDF exceeds limits.",
                "limit-exceeded");
            require(size > 0, "Vein could not package the PDF.", "imprinter-error");
            return static_cast<std::size_t>(size);
        };
        auto size = write();
        if (size > output.size()) {
            output.resize(size);
            require(write() == size, "Vein returned an inconsistent size.", "imprinter-error");
        }
        output.resize(size);
        return output;
#else
        if (png) {
            auto image = document.newStream();
            image.replaceStreamData(*png, Object::newNull(), Object::newNull());
            image.getDict().replaceKey("/Type", Object::newName("/EmbeddedFile"));
            image.getDict().replaceKey("/Subtype", Object::newName("/image/png"));
            QPDFEmbeddedFileDocumentHelper(document).replaceEmbeddedFile("preview.png",
                QPDFFileSpecObjectHelper::createFileSpec(document, "preview.png", QPDFEFStreamObjectHelper(image)));
        }
        std::size_t remaining = pdf_limit;
        auto compressed = detail::flate_fast(payload, manifest_limit, remaining);
        auto stream = document.newStream();
        stream.replaceStreamData(compressed, Object::newName("/FlateDecode"), Object::newNull());
        stream.getDict().replaceKey("/Type", Object::newName("/EmbeddedFile"));
        stream.getDict().replaceKey("/Subtype", Object::newName("/application/json"));
        QPDFEmbeddedFileDocumentHelper(document).replaceEmbeddedFile("toji.json",
            QPDFFileSpecObjectHelper::createFileSpec(document, "toji.json", QPDFEFStreamObjectHelper(stream)));
        return serialize(document);
#endif
    }
}
void detail::Engine::apply_initial_values(JSON authored)
{
    // Enforce the capture limit before record sharing can shrink the manifest.
    encode(manifest, manifest_limit, budget.remaining);
    pages = QPDFPageDocumentHelper(document).getAllPages();
    previews.pages.resize(pages.size());
    index_manifest(false);
    manifest.addDictionaryMember("parameters", authored);
    update(manifest);
    manifest = share_records(manifest, budget);
}
Document imprint(const std::string& svg, const std::string& bytes, const ImprintOptions& options)
{
    try {
        require(!options.preview || options.preview->size() <= pdf_limit, "Preview exceeds 128 MiB.", "limit-exceeded");
        if (options.preview)
            png_metadata(*options.preview);
        auto source = declaration(bytes, options.preview.has_value());
        auto targets = JSON::makeDictionary(), parameters = JSON::makeDictionary();
        for (const auto& [id, definition] : object(source.getDictItem("targets"))) {
            (void)definition;
            targets.addDictionaryMember(id, JSON::makeArray());
        }
        bool has_overrides = false;
        for (auto& [id, parameter] : object(source.getDictItem("parameters"))) {
            auto initial = parameter.getDictItem("value");
            if (initial.isNull()) {
                parameters.addDictionaryMember(id, parameter);
                continue;
            }
            has_overrides = true;
            auto clean = JSON::makeDictionary();
            for (const auto& [key, item] : object(parameter))
                if (key != "value")
                    clean.addDictionaryMember(key, item);
            parameters.addDictionaryMember(id, clean);
            parameter.addDictionaryMember("value", canonical_value(initial));
        }
        auto annotations = JSON::makeArray();
        annotations.addArrayElement(
            source.getDictItem("page").isNull() ? JSON::makeDictionary() : source.getDictItem("page"));
        Engine engine;
        auto& root = engine.manifest;
        root = dictionary({{"version", JSON::makeInt(1)}, {"pages", annotations}, {"regions", JSON::makeDictionary()},
            {"baselines", JSON::makeDictionary()}, {"targets", targets}, {"parameters", parameters}});
        if (!source.getDictItem("groups").isNull())
            root.addDictionaryMember("groups", source.getDictItem("groups"));
        if (!source.getDictItem("profileSets").isNull())
            root.addDictionaryMember("profileSets", source.getDictItem("profileSets"));
        if (!source.getDictItem("publication").isNull())
            root.addDictionaryMember("publication", source.getDictItem("publication"));
        auto& document = engine.document;
        auto page = Object::newDictionary(), resources = Object::newDictionary(), objects = Object::newDictionary(),
             properties = Object::newDictionary();
        page.replaceKey("/Type", Object::newName("/Page"));
        resources.replaceKey("/XObject", objects);
        resources.replaceKey("/Properties", properties);
        page.replaceKey("/Resources", resources);
        std::string content;
        imprinter::CaptureBudget budget;
        auto rendered = imprinter::render(svg, source.getDictItem("targets"), options);
        if (!rendered.runs.empty()) {
            QPDF layer;
            layer.setSuppressWarnings(true);
            layer.setAttemptRecovery(false);
            layer.setImmediateCopyFrom(true);
            layer.processMemoryFile("Cairo SVG layer", rendered.pdf.data(), rendered.pdf.size());
            auto layer_pages = QPDFPageDocumentHelper(layer).getAllPages();
            const std::size_t expected_pages = rendered.template_pages.size()
                + static_cast<std::size_t>(std::count_if(rendered.runs.begin(), rendered.runs.end(),
                    [](const imprinter::RenderedRun& r) { return r.instanced.empty(); }));
            require(layer_pages.size() >= expected_pages && !layer_pages.empty(),
                "Rendered layer page count disagrees.", "imprinter-error");
            page.replaceKey("/MediaBox", layer_pages[0].getMediaBox().shallowCopy());
            std::vector<Object> template_forms;
            std::unique_ptr<imprinter::InstancedEmitter> emitter;
            if (!rendered.template_pages.empty()) {
                template_forms.reserve(rendered.template_pages.size());
                for (std::size_t tp : rendered.template_pages) {
                    require(tp < layer_pages.size(), "Template page index out of bounds.", "imprinter-error");
                    template_forms.push_back(layer_pages[tp].getFormXObjectForPage());
                }
                emitter = imprinter::create_instanced_emitter(
                    document, template_forms, rendered, root, source.getDictItem("targets"), budget);
            }
            for (std::size_t run_idx = 0; run_idx < rendered.runs.size(); ++run_idx) {
                const auto& run = rendered.runs[run_idx];
                const auto& target = run.target;
                auto resource = "L" + std::to_string(run_idx), region = "R" + std::to_string(run_idx);
                if (!run.instanced.empty()) {
                    require(!target.empty() && emitter != nullptr, "Instanced run requires an editable target.",
                        "imprinter-error");
                    auto records = JSON::makeArray();
                    root.getDictItem("regions").addDictionaryMember(region,
                        dictionary(
                            {{"page", JSON::makeInt(0)}, {"marker", JSON::makeString(region)}, {"records", records}}));
                    member(targets, target).addArrayElement(JSON::makeString(region));
                    properties.replaceKey("/" + region, Object::newDictionary());
                    emitter->emit_run(run_idx, run, region, resource, objects, content);
                    require(!array(records).empty(), "Selected element has no editable paths.", "imprinter-error");
                    continue;
                }
                require(
                    run.page_idx < layer_pages.size(), "Rendered layer page index out of bounds.", "imprinter-error");
                auto form = document.copyForeignObject(layer_pages[run.page_idx].getFormXObjectForPage());
                // Cairo's synthetic page group is not an authored compositing boundary between source runs.
                auto group = form.getDict().getKey("/Group");
                require(group.isNull()
                        || (group.isDictionary() && group.getKey("/S").isNameAndEquals("/Transparency")
                            && group.getKey("/CS").isNameAndEquals("/DeviceRGB") && group.getKey("/I").isBool()
                            && group.getKey("/I").getBoolValue() && !group.hasKey("/K")),
                    "Unexpected Cairo page compositing context.", "unsupported-context");
                form.getDict().removeKey("/Group");
                objects.replaceKey("/" + resource, form);
                if (!target.empty()) {
                    auto records = JSON::makeArray();
                    root.getDictItem("regions").addDictionaryMember(region,
                        dictionary(
                            {{"page", JSON::makeInt(0)}, {"marker", JSON::makeString(region)}, {"records", records}}));
                    member(targets, target).addArrayElement(JSON::makeString(region));
                    properties.replaceKey("/" + region, Object::newDictionary());
                    imprinter::annotate(document, form, root, member(source.getDictItem("targets"), target), target,
                        region, resource, budget);
                    require(!array(records).empty(), "Selected element has no editable paths.", "imprinter-error");
                    content += "/Figure /" + region + " BDC\n";
                } else if (!form.getDict().hasKey("/Filter")) {
                    std::size_t raw_rem = pdf_limit;
                    Buffer raw(pdf_limit, raw_rem);
                    bool filtered = false;
                    auto ok = form.pipeStreamData(&raw, &filtered, 0, qpdf_dl_none, true);
                    if (raw.failure)
                        std::rethrow_exception(raw.failure);
                    if (ok && raw.bytes.size() > 512) {
                        auto compressed = detail::flate_fast(raw.bytes, pdf_limit, budget.remaining);
                        if (compressed.size() < raw.bytes.size())
                            form.replaceStreamData(compressed, Object::newName("/FlateDecode"), Object::newNull());
                    }
                }
                content += "q /" + resource + " Do Q\n";
                if (!target.empty())
                    content += "EMC\n";
            }
            require(layer.getWarnings().empty(), "Rendered PDF contains warnings.", "pdf-syntax");
        }
        if (!page.hasKey("/MediaBox"))
            page.replaceKey("/MediaBox",
                Object::newArray({Object::newInteger(0), Object::newInteger(0),
                    Object::newReal(decimal(rendered.width)), Object::newReal(decimal(rendered.height))}));
        if (content.size() > 512) {
            auto compressed = detail::flate_fast(content, pdf_limit, budget.remaining);
            auto content_stream = document.newStream();
            content_stream.replaceStreamData(compressed, Object::newName("/FlateDecode"), Object::newNull());
            page.replaceKey("/Contents", content_stream);
        } else
            page.replaceKey("/Contents", document.newStream(content));
        QPDFPageDocumentHelper(document).addPage(QPDFPageObjectHelper(document.makeIndirectObject(page)), false);
        if (has_overrides)
            engine.apply_initial_values(source.getDictItem("parameters"));
        if (options.preview) {
            auto annotation = array(root.getDictItem("pages")).at(0);
            annotation.addDictionaryMember("preview", JSON::makeString("preview.png"));
        }
        if (!empty_object(parameters) || annotated(root.getDictItem("pages")))
            return Document::read(package(document, root, options.preview));
        return Document::read(serialize(document));
    } catch (const Error&) {
        throw;
    } catch (const std::bad_alloc&) {
        throw Error("limit-exceeded", "Imprinter allocation failed.");
    } catch (const std::exception& error) {
        throw Error("imprinter-error", error.what());
    }
}
}

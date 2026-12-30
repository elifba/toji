#include "contract.hh"
#include "imprinter/internal.hh"
#include "pipeline.hh"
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
    void embed(QPDF& document, JSON root)
    {
        auto payload = detail::encode(root, manifest_limit);
        std::size_t remaining = pdf_limit;
        auto compressed = detail::flate_fast(payload, manifest_limit, remaining);
        auto stream = document.newStream();
        stream.replaceStreamData(compressed, Object::newName("/FlateDecode"), Object::newNull());
        stream.getDict().replaceKey("/Type", Object::newName("/EmbeddedFile"));
        stream.getDict().replaceKey("/Subtype", Object::newName("/application/json"));
        QPDFEmbeddedFileDocumentHelper(document).replaceEmbeddedFile("toji.json",
            QPDFFileSpecObjectHelper::createFileSpec(document, "toji.json", QPDFEFStreamObjectHelper(stream)));
    }
    Document finish(QPDF& document)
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
        return Document::read(std::move(output.bytes));
    }
}
Document imprint(const std::string& svg, const std::string& bytes, const ImprintOptions& options)
{
    try {
        require(!options.preview || options.preview->size() <= pdf_limit, "Preview exceeds 128 MiB.", "limit-exceeded");
        if (options.preview)
            png_metadata(*options.preview);
        auto source = declaration(bytes, options.preview.has_value());
        auto targets = JSON::makeDictionary(), parameters = JSON::makeDictionary(), overrides = JSON::makeDictionary();
        for (const auto& [id, definition] : object(source.getDictItem("targets"))) {
            (void)definition;
            targets.addDictionaryMember(id, JSON::makeArray());
        }
        bool has_overrides = false;
        for (const auto& [id, parameter] : object(source.getDictItem("parameters"))) {
            auto clean = dictionary(
                {{"schema", parameter.getDictItem("schema")}, {"binding", parameter.getDictItem("binding")}});
            for (const auto* field : {"family", "key"})
                if (!parameter.getDictItem(field).isNull())
                    clean.addDictionaryMember(field, parameter.getDictItem(field));
            parameters.addDictionaryMember(id, clean);
            if (!parameter.getDictItem("value").isNull()) {
                overrides.addDictionaryMember(id, parameter.getDictItem("value"));
                has_overrides = true;
            }
        }
        auto annotations = JSON::makeArray();
        annotations.addArrayElement(
            source.getDictItem("page").isNull() ? JSON::makeDictionary() : source.getDictItem("page"));
        auto root
            = dictionary({{"version", JSON::makeInt(1)}, {"pages", annotations}, {"regions", JSON::makeDictionary()},
                {"baselines", JSON::makeDictionary()}, {"targets", targets}, {"parameters", parameters}});
        if (!source.getDictItem("groups").isNull())
            root.addDictionaryMember("groups", source.getDictItem("groups"));
        if (!source.getDictItem("profileSets").isNull())
            root.addDictionaryMember("profileSets", source.getDictItem("profileSets"));
        if (!source.getDictItem("publication").isNull())
            root.addDictionaryMember("publication", source.getDictItem("publication"));
        QPDF document;
        document.emptyPDF();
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
        auto attach_preview = [&](QPDF& target, JSON& manifest_root) {
            auto annotation = array(manifest_root.getDictItem("pages")).at(0);
            annotation.addDictionaryMember("preview", JSON::makeString("preview.png"));
            auto updated_pages = JSON::makeArray();
            updated_pages.addArrayElement(annotation);
            manifest_root.addDictionaryMember("pages", updated_pages);
            auto image = target.newStream();
            image.replaceStreamData(*options.preview, Object::newNull(), Object::newNull());
            image.getDict().replaceKey("/Type", Object::newName("/EmbeddedFile"));
            image.getDict().replaceKey("/Subtype", Object::newName("/image/png"));
            QPDFEmbeddedFileDocumentHelper(target).replaceEmbeddedFile("preview.png",
                QPDFFileSpecObjectHelper::createFileSpec(target, "preview.png", QPDFEFStreamObjectHelper(image)));
            embed(target, manifest_root);
        };
        if (options.preview && !has_overrides) {
            attach_preview(document, root);
            return finish(document);
        }
        if (!object(parameters).empty() || annotated(root.getDictItem("pages")))
            embed(document, root);
        auto prepared = finish(document);
        if (has_overrides)
            prepared = prepared.style(detail::encode(overrides, json_limit));
        if (!options.preview)
            return prepared;
        QPDF final;
        final.setSuppressWarnings(true);
        final.setAttemptRecovery(false);
        final.processMemoryFile("Toji preview production", prepared.pdf().data(), prepared.pdf().size());
        QPDFEmbeddedFileDocumentHelper files(final);
        if (auto manifest = files.getEmbeddedFile("toji.json")) {
            std::size_t remaining = manifest_limit;
            Buffer stream_bytes(manifest_limit, remaining);
            bool filtered = false;
            auto ok = manifest->getObjectHandle().getKey("/EF").getKey("/F").pipeStreamData(
                &stream_bytes, &filtered, 0, qpdf_dl_generalized, true);
            if (stream_bytes.failure)
                std::rethrow_exception(stream_bytes.failure);
            require(ok, "Cannot decode produced manifest.", "imprinter-error");
            root = detail::parse(stream_bytes.bytes, "manifest");
        }
        attach_preview(final, root);
        return finish(final);
    } catch (const Error&) {
        throw;
    } catch (const std::bad_alloc&) {
        throw Error("limit-exceeded", "Imprinter allocation failed.");
    } catch (const std::exception& error) {
        throw Error("imprinter-error", error.what());
    }
}
}

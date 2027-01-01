// QPDF exposes content callbacks and their original byte offsets only in C++.
#include <cstdint>
#include <qpdf/Pl_String.hh>
#include <qpdf/QPDFPageObjectHelper.hh>
#include <qpdf/qpdf-c.h>
#include <stdexcept>
#include <string_view>

extern "C" int inspect_event(uint64_t, const char*, size_t, const char*, size_t);

namespace {
using Object = QPDFObjectHandle;

struct Contents final : Object::ParserCallbacks {
    uint64_t handle;
    unsigned& visits;
    unsigned depth;
    Object resources;
    std::string bytes;
    size_t start = 0;
    unsigned operands = 0;
    bool inlineImage = false;
    Object operand;

    Contents(uint64_t handle, unsigned& visits, unsigned depth)
        : handle(handle)
        , visits(visits)
        , depth(depth)
    {
    }

    void emit(std::string_view name, std::string_view value = {}) const
    {
        if (!inspect_event(handle, name.data(), name.size(), value.data(), value.size()))
            throw std::runtime_error("Invalid graphics state");
    }

    void stream(std::string_view name, Object object) const
    {
        auto data = object.getStreamData();
        emit(name, {reinterpret_cast<const char*>(data->getBuffer()), data->getSize()});
    }

    void fonts() const
    {
        auto fonts = resources.getKeyIfDict("/Font");
        if (fonts.isNull())
            return;
        for (auto& [_, font] : fonts.getDictAsMap()) {
            auto children = font.getKeyIfDict("/DescendantFonts");
            for (const auto& child : children.isArray() ? children.getArrayAsVector() : std::vector<Object> {font}) {
                auto descriptor = child.getKeyIfDict("/FontDescriptor");
                for (auto key : {"/FontFile", "/FontFile2", "/FontFile3"}) {
                    auto file = descriptor.getKeyIfDict(key);
                    if (!file.isNull())
                        stream(key, file);
                }
            }
        }
    }

    void walk(const Object& object, const Object& inherited = Object::newNull())
    {
        if (depth > 16 || ++visits > 65536)
            throw std::runtime_error("Exceeded Form traversal limit");
        QPDFPageObjectHelper page(object);
        if (!depth) {
            for (auto key : {"/MediaBox", "/CropBox", "/BleedBox", "/TrimBox", "/ArtBox"})
                emit(key, page.getAttribute(key, false).unparseResolved());
            auto rotation = page.getAttribute("/Rotate", false);
            auto unit = page.getAttribute("/UserUnit", false);
            emit("/Rotate", rotation.isNull() ? "0" : rotation.unparseResolved());
            emit("/UserUnit", unit.isNull() ? "1" : unit.unparseResolved());
        } else {
            emit("/Form", page.getAttribute("/Matrix", false).unparseResolved());
            emit("/BBox", page.getAttribute("/BBox", false).unparseResolved());
        }
        resources = page.getAttribute("/Resources", false);
        if (resources.isNull())
            resources = inherited;
        else
            fonts();

        Pl_String buffer("contents", nullptr, bytes);
        page.pipeContents(&buffer);
        page.parseContents(this);
        if (depth)
            emit("/EndForm");
    }

    void draw()
    {
        if (operands != 1 || !operand.isName())
            throw std::runtime_error("Expected an XObject name");
        auto target = resources.getKeyIfDict("/XObject").getKeyIfDict(operand.getName());
        if (!target.isStream())
            throw std::runtime_error("Missing XObject");
        auto dict = target.getDict();
        if (dict.getKey("/Subtype").isNameAndEquals("/Form")) {
            Contents(handle, visits, depth + 1).walk(target, resources);
            return;
        }
        for (auto key : {"/Width", "/Height", "/ColorSpace", "/BitsPerComponent", "/Decode"})
            emit(key, dict.getKey(key).unparseResolved());
        for (auto key : {"/SMask", "/Mask"}) {
            if (!dict.hasKey(key))
                continue;
            auto mask = dict.getKey(key);
            if (mask.isStream()) {
                auto md = mask.getDict();
                emit(key);
                for (auto attr : {"/Width", "/Height", "/ColorSpace", "/BitsPerComponent", "/Decode"})
                    emit(attr, md.getKey(attr).unparseResolved());
                stream(key, mask);
            } else {
                emit(key, mask.unparseResolved());
            }
        }
        stream("/Image", target);
    }

    void handleObject(Object object, size_t offset, size_t length) override
    {
        if (!object.isOperator()) {
            operand = object;
            ++operands;
            return;
        }
        auto op = object.getOperatorValue();
        if (op == "BI")
            inlineImage = true;
        if (inlineImage && op != "EI")
            return;
        if (offset < start || offset > bytes.size() || length > bytes.size() - offset)
            throw std::runtime_error("Invalid content offset");
        auto raw = std::string_view(bytes).substr(start, offset + length - start);
        auto first = raw.find_first_not_of(" \t\n\r\f\0", 0, 6);
        if (first == std::string_view::npos)
            throw std::runtime_error("Missing operator");
        raw.remove_prefix(first);
        if (op == "Do")
            draw();
        else
            emit(inlineImage ? "BI" : op, raw);
        start = offset + length;
        inlineImage = false;
        operands = 0;
    }

    void handleEOF() override
    {
        if (operands || inlineImage)
            throw std::runtime_error("Incomplete content stream");
    }
};
}

extern "C" int inspect_page(qpdf_data doc, size_t index, uint64_t handle)
{
    return qpdf_c_wrap(doc, [&] {
        unsigned visits = 0;
        Contents(handle, visits, 0).walk(qpdf_c_get_qpdf(doc)->getAllPages().at(index));
    });
}

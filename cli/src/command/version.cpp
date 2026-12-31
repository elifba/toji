#include "command.hh"
#include <cairo.h>
#include <fontconfig/fontconfig.h>
#include <iostream>
#include <librsvg/rsvg.h>
#include <libxml/parser.h>
#include <pango/pango.h>
#include <qpdf/QPDF.hh>

namespace toji::cli {
void version()
{
    auto rsvg = std::to_string(rsvg_major_version) + '.' + std::to_string(rsvg_minor_version) + '.'
        + std::to_string(rsvg_micro_version);
    auto info = detail::dictionary({{"version", JSON::makeString(TOJI_VERSION)}, {"contract", JSON::makeInt(1)},
        {"blood", JSON::makeString(TOJI_BLOOD_VERSION)}, {"veinSha256", JSON::makeString(TOJI_VEIN_SHA256)},
        {"qpdf", JSON::makeString(QPDF::QPDFVersion())}, {"cairo", JSON::makeString(cairo_version_string())},
        {"librsvg", JSON::makeString(rsvg)}, {"libxml", JSON::makeString(xmlParserVersion)},
        {"pango", JSON::makeString(pango_version_string())}, {"fontconfig", JSON::makeInt(FcGetVersion())}});
    std::cout << detail::encode(info, json_limit) << '\n';
}
}

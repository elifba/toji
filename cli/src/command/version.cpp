#include "command.hh"
#include <iostream>
#ifdef TOJI_HAS_IMPRINTER
#include <cairo.h>
#include <fontconfig/fontconfig.h>
#include <librsvg/rsvg.h>
#include <libxml/parser.h>
#include <pango/pango.h>
#endif

namespace toji::cli {
void version()
{
    auto info = Json::object();
    info.set("version", Json::string(TOJI_VERSION));
    info.set("contract", Json::integer(1));
    info.set("blood", Json::string(TOJI_BLOOD_VERSION));
    info.set("veinSha256", Json::string(TOJI_VEIN_SHA256));
#ifdef TOJI_HAS_IMPRINTER
    auto rsvg = std::to_string(rsvg_major_version) + '.' + std::to_string(rsvg_minor_version) + '.'
        + std::to_string(rsvg_micro_version);
    info.set("cairo", Json::string(cairo_version_string()));
    info.set("librsvg", Json::string(rsvg));
    info.set("libxml", Json::string(xmlParserVersion));
    info.set("pango", Json::string(pango_version_string()));
    info.set("fontconfig", Json::integer(FcGetVersion()));
#endif
    std::cout << json::encode(info, json_limit) << '\n';
}
}

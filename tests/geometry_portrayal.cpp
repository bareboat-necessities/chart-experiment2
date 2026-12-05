#include "chart1_instructions.hpp"
#include "portrayal.hpp"
#include "portrayal_bundle.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string_view>

namespace {

enum Primitive { point = 1, curve = 2, surface = 3 };

void expect_light_and_fog_symbols(const std::filesystem::path& catalogue) {
    chart::PortrayalAtlas atlas{};
    atlas.catalogue = catalogue;
    for (char32_t glyph = U' '; glyph <= U'~'; ++glyph) {
        atlas.symbols.emplace(chart::chart1_glyph_name(glyph, false),
                              chart::AtlasSymbol{8, 10, 4, 5, 0, 0, 1, 1, 8});
    }
    atlas.symbols.emplace("LIGHTS11", chart::AtlasSymbol{8, 10, 4, 5, 0.1F, 0, 1, 1});
    atlas.symbols.emplace("LIGHTS13", chart::AtlasSymbol{8, 10, 4, 5, 0.2F, 0, 1, 1});
    atlas.symbols.emplace("FOGSIG01", chart::AtlasSymbol{8, 10, 4, 5, 0.3F, 0, 1, 1});
    chart::EncScene scene{};
    scene.points = {
        {0, 0, "LIGHTS", {{"COLOUR", "3"}, {"LITCHR", "2"}, {"SIGPER", "3"}}},
        {0, 0, "LIGHTS", {{"COLOUR", "1"}, {"LITCHR", "2"}, {"SIGPER", "5"}}},
        {400, 0, "LIGHTS", {{"COLOUR", "1"}, {"LITCHR", "2"}, {"SIGPER", "5"}}},
        {800, 0, "FOGSIG", {{"CATFOG", "7"}, {"SIGGEN", "5"}}},
    };
    chart::PortrayalSettings settings{};
    settings.chart_one = true;
    std::vector<chart::SymbolInstance> symbols;
    const auto stats = chart::portray(scene, atlas, symbols, settings, true);
    if (stats.rule_errors || stats.missing_symbols || stats.mapped_points != scene.points.size()) {
        throw std::runtime_error("Light and fog features failed portrayal");
    }
    const auto require_symbol = [&](const std::string& name, float x, float degrees) {
        const auto& expected = atlas.symbols.at(name);
        const auto radians = degrees * std::numbers::pi_v<float> / 180.0F;
        const auto matching = [&](const auto& symbol) {
            return symbol.x == x && symbol.u0 == expected.u0 &&
                   std::abs(symbol.rotation - radians) < 0.001F;
        };
        if (std::ranges::count_if(symbols, matching) != 1) {
            throw std::runtime_error("Unexpected portrayal for " + name);
        }
    };
    require_symbol("LIGHTS11", 0, 135);
    require_symbol("LIGHTS13", 0, 45);
    require_symbol("LIGHTS13", 400, 135);
    require_symbol("FOGSIG01", 800, 0);
}

void expect(chart::S101GeometryPortrayal& portrayal, const chart::EncPoint& feature, Primitive primitive,
            std::initializer_list<std::string_view> required,
            std::initializer_list<std::string_view> forbidden = {}) {
    const auto commands = portrayal.commands(feature, primitive);
    const auto contains = [&](std::string_view expected) {
        return std::ranges::any_of(commands, [&](const auto& command) {
            return command.find(expected) != std::string::npos;
        });
    };
    for (const auto expected : required) {
        if (!contains(expected)) {
            throw std::runtime_error(feature.acronym + " omitted " + std::string(expected));
        }
    }
    for (const auto unexpected : forbidden) {
        if (contains(unexpected)) {
            throw std::runtime_error(feature.acronym + " emitted " + std::string(unexpected));
        }
    }
}

void expect_hydrography_symbols(chart::S101GeometryPortrayal& portrayal) {
    const chart::EncPoint radio{0, 0, "RDOCAL", {{"TRAFIC", "1"}, {"ORIENT", "90"},
                                                {"COMCHA", "74"}, {"OBJNAM", "13"}}};
    expect(portrayal, radio, point, {"Rotation:GeographicCRS,90", "PointInstruction:RDOCAL02",
                                    "TextInstruction:Nr 13", "TextInstruction:ch 74"});
    expect(portrayal, radio, curve, {"SimpleLineStyle:dash,0.32,TRFCD", "PointInstruction:RDOCAL02",
                                    "TextInstruction:ch 74"});
    expect(portrayal, {0, 0, "RDOCAL", {{"TRAFIC", "4"}, {"ORIENT", "90"}}}, curve,
           {"PointInstruction:RDOCAL03"});
    expect(portrayal, {0, 0, "RDOCAL", {{"TRAFIC", "1"}}}, point, {"PointInstruction:RCLDEF01"});

    const chart::EncPoint foul_ground{0, 0, "OBSTRN", {{"CATOBS", "7"}}};
    expect(portrayal, foul_ground, point, {"PointInstruction:FOULGND1"});
    expect(portrayal, foul_ground, surface,
           {"PointInstruction:FOULGD51", "SimpleLineStyle:dash,0.32,CHGRD"});
    expect(portrayal, foul_ground, curve, {}, {"PointInstruction:FOULGND1", "PointInstruction:FOULGD51"});

    const chart::EncPoint seagrass{0, 0, "WEDKLP", {{"CATWED", "3"}}};
    expect(portrayal, seagrass, point, {"PointInstruction:SEAGRASS"});
    expect(portrayal, seagrass, surface, {"PointInstruction:SEAGRASS", "SimpleLineStyle:dash,0.32,CHGRF"});
    expect(portrayal, {0, 0, "OSPARE", {{"CATPRA", "9"}}}, surface, {"PointInstruction:WNDFRM52"});
    expect(portrayal, {0, 0, "OSPARE", {{"CATPRA", "8"}}}, surface, {"PointInstruction:TNKFRM"});
    expect(portrayal, {0, 0, "OSPARE", {{"INFORM", "Wave farm"}}}, surface, {"PointInstruction:RENERG51"});
    expect(portrayal, {0, 0, "OSPARE", {{"INFORM", "Current farm"}}}, surface, {"PointInstruction:RENERG51"});
    expect(portrayal, {0, 0, "OSPARE", {}}, surface, {"PointInstruction:CTYARE51"});
}

} // namespace

int main(int argc, char** argv) try {
    if (argc != 2) {
        throw std::runtime_error("Pass the official S-101 portrayal catalogue ZIP");
    }
    expect_light_and_fog_symbols(argv[1]);
    chart::S101GeometryPortrayal portrayal(argv[1], chart::PortrayalSettings{});
    expect_hydrography_symbols(portrayal);
    expect(portrayal, {0, 0, "COALNE", {{"QUAPOS", "2"}}}, curve, {"LineInstruction:LOWACC21"});
    expect(portrayal, {0, 0, "COALNE", {}}, curve, {"SimpleLineStyle:solid,0.32,CSTLN"});
    expect(portrayal, {0, 0, "ICEARE", {}}, surface,
           {"ColorFill:NODTA,0.5", "AreaFillReference:ICEARE04", "SimpleLineStyle:dash,0.32,CHGRD"});
    expect(portrayal, {0, 0, "FNCLNE", {{"CONVIS", "1"}}}, curve, {"SimpleLineStyle:solid,0.32,CHBLK"});
    expect(portrayal, {0, 0, "FNCLNE", {{"CONVIS", "2"}}}, curve, {"SimpleLineStyle:solid,0.32,LANDF"});
    expect(portrayal, {0, 0, "OILBAR", {}}, curve, {"SimpleLineStyle:dash,0.32,CHBLK"});
    expect(portrayal, {0, 0, "PIPOHD", {{"VERCLR", "20"}}}, curve, {"TextInstruction:clr 20.0"});
    expect(portrayal, {0, 0, "FERYRT", {{"CATFRY", "1"}}}, curve, {"LineInstruction:FERYRT01"});
    expect(portrayal, {0, 0, "FERYRT", {{"CATFRY", "2"}}}, curve, {"LineInstruction:FERYRT02"});
    expect(portrayal, {0, 0, "RAILWY", {}}, curve, {"SimpleLineStyle:solid,0.64,LANDF"});
    expect(portrayal, {0, 0, "RUNWAY", {}}, curve, {"SimpleLineStyle:solid,0.96,LANDF"});
    expect(portrayal, {0, 0, "RUNWAY", {}}, surface, {"ColorFill:CHBRN"});
    expect(portrayal, {0, 0, "DYKCON", {{"CONRAD", "2"}}}, curve, {"SimpleLineStyle:solid,0.96,LANDF"});
    expect(portrayal, {0, 0, "DYKCON", {{"CONRAD", "3"}}}, curve, {"SimpleLineStyle:solid,0.64,CHBLK"});
    expect(portrayal, {0, 0, "DYKCON", {}}, surface, {"ColorFill:CHBRN", "SimpleLineStyle:solid,0.32,LANDF"});
    expect(portrayal, {0, 0, "TUNNEL", {{"HORCLR", "12.5"}, {"VERCLR", "4.2"}}}, surface,
           {"SimpleLineStyle:dash,0.32,CHGRD", "TextInstruction:V.clr  4.2", "TextInstruction:H.clr 12.5"});
    expect(portrayal, {0, 0, "SLOTOP", {{"CATSLO", "1"}}}, curve, {"SimpleLineStyle:solid,0.32,LANDF"});
    expect(portrayal, {0, 0, "SLOTOP", {{"CATSLO", "2"}, {"CONRAD", "1"}}}, curve,
           {"SimpleLineStyle:solid,0.32,CHBLK"});
    expect(portrayal, {0, 0, "RADLNE", {{"ORIENT", "270"}}}, curve,
           {"SimpleLineStyle:dash,0.64,TRFCD", "TextInstruction:270 deg"});
    expect(portrayal, {0, 0, "RADRNG", {}}, surface, {"SimpleLineStyle:dash,0.32,TRFCF"});
    expect(portrayal, {0, 0, "LOCMAG", {}}, curve, {"PointInstruction:LOCMAG01"}, {"TextInstruction:"});
    expect(portrayal, {0, 0, "LOCMAG", {{"VALLMA", "120"}}}, curve,
           {"PointInstruction:LOCMAG01", "TextInstruction:(2°)"});
    const chart::EncPoint magnetic_variation{0, 0, "MAGVAR",
                                              {{"RYRMGV", "2018"}, {"VALACM", "8"}, {"VALMAG", "-4.25"}}};
    expect(portrayal, magnetic_variation, point, {"PointInstruction:MAGVAR01", "TextInstruction:-4.250"});
    expect(portrayal, magnetic_variation, curve, {"SimpleLineStyle:solid,0.64,CHMGF",
                                                "PointInstruction:MAGVAR51", "TextInstruction:varn -4.25"});
    expect(portrayal, magnetic_variation, surface, {"PointInstruction:MAGVAR51"}, {"TextInstruction:"});
    expect(portrayal, {0, 0, "RECTRC", {{"ORIENT", "90"}}}, surface,
           {"SimpleLineStyle:dash,0.32,CHGRD", "PointInstruction:RECDEF51"}, {"TextInstruction:"});
    chart::PortrayalSettings symbolized;
    symbolized.plain_boundaries = false;
    chart::S101GeometryPortrayal tracks(argv[1], symbolized);
    expect(tracks, {0, 0, "RECTRC", {{"ORIENT", "91"}, {"CATTRK", "1"}, {"TRAFIC", "4"}}}, surface,
           {"LineInstruction:NAVARE51", "PointInstruction:RECTRC56", "TextInstruction:091 deg"});
    expect(tracks, {0, 0, "RECTRC", {{"ORIENT", "90"}, {"CATTRK", "1"}, {"TRAFIC", "4"}}}, curve,
           {"LineInstruction:RECTRC10", "TextInstruction:090 deg"}, {"PointInstruction:RECTRC56"});
    expect(portrayal, {0, 0, "CONVYR", {{"CATCON", "1"}, {"VERCLR", "18"}}}, curve,
           {"SimpleLineStyle:dash,1.28,CHGRD", "TextInstruction:clr 18.0"});
    expect(portrayal, {0, 0, "DAMCON", {{"CATDAM", "3"}}}, surface,
           {"ColorFill:CHBRN", "SimpleLineStyle:solid,0.64,CSTLN"});
    expect(portrayal, {0, 0, "BRIDGE", {{"OBJNAM", "Test Bridge"}, {"CATBRG", "1"}, {"VERCLR", "12"}}},
           curve, {"SimpleLineStyle:solid,1.6,CHGRD", "TextInstruction:Test Bridge", "TextInstruction:V.clr 12.0"},
           {"PointInstruction:BRIDGE01"});
    expect(portrayal, {0, 0, "BRIDGE", {{"CATBRG", "5"}, {"VERCCL", "3"}, {"VERCOP", "14"}}}, curve,
           {"PointInstruction:BRIDGE01", "TextInstruction:V.clr cl  3.0", "TextInstruction:V.clr op 14.0"});
    expect(portrayal, {0, 0, "BRIDGE", {{"CATBRG", "5"}, {"VERCCL", "3"}}}, curve,
           {"TextInstruction:V.clr cl  3.0", "TextInstruction:V.clr op ∞"});
    expect(portrayal, {0, 0, "BRIDGE", {{"CATBRG", "5"}, {"VERCCL", "3"}, {"VERCOP", ""}}}, curve,
           {"TextInstruction:V.clr cl  3.0"}, {"∞"});

    expect(portrayal, {0, 0, "NAVLNE", {{"CATNAV", "1"}, {"ORIENT", "5"}}}, curve,
           {"SimpleLineStyle:dash,0.32,CHGRD", "TextInstruction:005 deg"});
    expect(portrayal, {0, 0, "NAVLNE", {{"CATNAV", "2"}, {"ORIENT", "270"}}}, curve,
           {"SimpleLineStyle:dash,0.32,CHGRD", "TextInstruction:270 deg"});
    expect(portrayal, {0, 0, "NAVLNE", {{"CATNAV", "1"}}}, curve,
           {"SimpleLineStyle:dash,0.32,CHGRD"}, {"TextInstruction:"});

    expect(portrayal, {0, 0, "STSLNE", {}}, curve, {"SimpleLineStyle:dash,0.32,CHGRF"});
    for (const auto* acronym : {"CONZNE", "COSARE", "EXEZNE", "FSHZNE", "TESARE"}) {
        expect(portrayal, {0, 0, acronym, {}}, surface, {"SimpleLineStyle:dash,0.64,CHGRF"});
    }
    expect(portrayal, {0, 0, "CUSZNE", {}}, surface, {"SimpleLineStyle:dash,0.32,CHGRF"});
    expect(portrayal, {0, 0, "HRBARE", {}}, surface, {"SimpleLineStyle:dash,0.64,CHGRD"});
    expect(tracks, {0, 0, "HRBARE", {}}, surface, {"LineInstruction:NAVARE51"});

    expect(portrayal, {0, 0, "BOYSPP", {{"BOYSHP", "4"}, {"CATSPM", "(1:27)"},
                                       {"COLOUR", "(2:6,5)"}, {"COLPAT", "(1:2)"}}}, point,
           {"PointInstruction:BOYNDM02"});
    expect(portrayal, {0, 0, "BOYSPP", {{"BOYSHP", "5"}, {"CATSPM", "27"},
                                       {"COLOUR", "5,6"}, {"COLPAT", "2"}}}, point,
           {"PointInstruction:BOYNDM02"});
    expect(portrayal, {0, 0, "BOYSPP", {{"BOYSHP", "5"}, {"CATSPM", "27"},
                                       {"COLOUR", "5,6"}, {"COLPAT", "1"}}}, point,
           {"PointInstruction:BOYSPP35"}, {"PointInstruction:BOYNDM02"});
    expect(portrayal, {0, 0, "SMCFAC", {{"CATSCF", "(1:29)"}}}, point,
           {"PointInstruction:BOYMOR11"}, {"PointInstruction:SMCFAC02"});
    expect(portrayal, {0, 0, "SMCFAC", {{"CATSCF", "29"}}}, surface,
           {"ColorFill:CHBRN", "PointInstruction:SMCFAC02"}, {"PointInstruction:BOYMOR11"});
    expect(portrayal, {0, 0, "SMCFAC", {{"CATSCF", "2"}}}, point, {"PointInstruction:SMCFAC02"});

    expect(portrayal, {0, 0, "LIGHTS", {{"CATLIT", "(1:16)"}, {"ORIENT", "270"},
                                       {"COLOUR", "6"}, {"VALNMR", "4"}}}, point,
           {"PointInstruction:MOIRE01", "TextInstruction:270 deg"});
    expect(portrayal, {0, 0, "LIGHTS", {{"CATLIT", "1"}, {"ORIENT", "270"},
                                       {"COLOUR", "6"}, {"VALNMR", "4"}}}, point,
           {"TextInstruction:270 deg"}, {"PointInstruction:MOIRE01"});
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

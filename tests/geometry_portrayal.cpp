#include "portrayal.hpp"

#include <algorithm>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {

enum Primitive { curve = 2, surface = 3 };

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

} // namespace

int main(int argc, char** argv) try {
    if (argc != 2) {
        throw std::runtime_error("Pass the official S-101 portrayal catalogue ZIP");
    }
    chart::S101GeometryPortrayal portrayal(argv[1], chart::PortrayalSettings{});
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
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

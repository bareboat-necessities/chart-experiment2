#include "portrayal.hpp"

#include "chart1_instructions.hpp"
#include "portrayal_bundle.hpp"

#include <lua.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <unordered_set>

namespace chart {
namespace {

using namespace std::string_view_literals;

// S-65 Annex B 2.1.0 feature relationships. Branching conversions are below.
// The feature codes name the IHO portrayal modules, which choose the exact SVGs.
constexpr std::pair<std::string_view, const char*> feature_codes[]{
    {"ACHARE", "AnchorageArea"}, {"ACHBRT", "AnchorBerth"}, {"AIRARE", "AirportAirfield"},
    {"BCNCAR", "CardinalBeacon"}, {"BCNISD", "IsolatedDangerBeacon"}, {"BCNLAT", "LateralBeacon"},
    {"BCNSAW", "SafeWaterBeacon"}, {"BCNSPP", "SpecialPurposeGeneralBeacon"},
    {"BERTHS", "Berth"}, {"BOYCAR", "CardinalBuoy"}, {"BOYINB", "InstallationBuoy"},
    {"BOYISD", "IsolatedDangerBuoy"}, {"BOYLAT", "LateralBuoy"}, {"BOYSAW", "SafeWaterBuoy"},
    {"BOYSPP", "SpecialPurposeGeneralBuoy"}, {"BUAARE", "BuiltUpArea"}, {"BUISGL", "Building"},
    {"CGUSTA", "CoastGuardStation"}, {"CHKPNT", "Checkpoint"}, {"CRANES", "Crane"},
    {"CTNARE", "CautionArea"}, {"CTSARE", "CargoTranshipmentArea"}, {"CURENT", "CurrentNonGravitational"},
    {"DAMCON", "Dam"}, {"DAYMAR", "Daymark"}, {"DISMAR", "DistanceMark"},
    {"DMPGRD", "DumpingGround"}, {"FOGSIG", "FogSignal"}, {"FORSTC", "FortifiedStructure"},
    {"FSHFAC", "FishingFacility"}, {"GATCON", "Gate"}, {"GRIDRN", "Gridiron"},
    {"HRBFAC", "HarbourFacility"}, {"HULKES", "Hulk"}, {"LNDARE", "LandArea"},
    {"LNDELV", "LandElevation"}, {"LNDRGN", "LandRegion"}, {"LITFLT", "LightFloat"},
    {"LITVES", "LightVessel"}, {"LOCMAG", "LocalMagneticAnomaly"}, {"LOGPON", "LogPond"},
    {"MAGVAR", "MagneticVariation"}, {"MARCUL", "MarineFarmCulture"}, {"MIPARE", "MilitaryPracticeArea"},
    {"OBSTRN", "Obstruction"}, {"OFSPLF", "OffshorePlatform"}, {"PILBOP", "PilotBoardingPlace"},
    {"PILPNT", "Pile"}, {"PRCARE", "PrecautionaryArea"}, {"PRDARE", "ProductionStorageArea"},
    {"PYLONS", "PylonBridgeSupport"}, {"RADRFL", "RadarReflector"}, {"RADSTA", "RadarStation"},
    {"RAPIDS", "Rapids"}, {"RDOCAL", "RadioCallingInPoint"}, {"RDOSTA", "RadioStation"},
    {"RCTLPT", "RecommendedTrafficLanePart"},
    {"RETRFL", "Retroreflector"}, {"RSCSTA", "RescueStation"}, {"RTPBCN", "RadarTransponderBeacon"},
    {"SBDARE", "SeabedArea"}, {"SEAARE", "SeaAreaNamedWaterArea"}, {"SILTNK", "SiloTank"},
    {"SISTAT", "SignalStationTraffic"}, {"SISTAW", "SignalStationWarning"},
    {"SLCONS", "ShorelineConstruction"}, {"SLOGRD", "SlopingGround"},
    {"SMCFAC", "SmallCraftFacility"}, {"SNDWAV", "Sandwave"}, {"SPLARE", "SeaplaneLandingArea"},
    {"SPRING", "Spring"}, {"SWPARE", "HighConfidenceDepthArea"},
    {"TS_FEB", "TidalStreamFloodEbb"}, {"TS_PAD", "TidalStreamPanelData"},
    {"UWTROC", "UnderwaterAwashRock"}, {"VEGATN", "Vegetation"}, {"WATFAL", "Waterfall"},
    {"WATTUR", "WaterTurbulence"}, {"WEDKLP", "WeedKelp"}, {"WRECKS", "Wreck"},
};

enum class ValueKind { integer, list, scaled, text };

struct Attribute {
    std::string_view source;
    const char* target;
    ValueKind kind;
};

constexpr Attribute attributes[]{
    {"BCNSHP", "beaconShape", ValueKind::integer}, {"BOYSHP", "buoyShape", ValueKind::integer},
    {"CATAIR", "categoryOfAirportAirfield", ValueKind::list}, {"CATACH", "categoryOfAnchorage", ValueKind::list},
    {"CATCAM", "categoryOfCardinalMark", ValueKind::integer}, {"CATCRN", "categoryOfCrane", ValueKind::integer},
    {"CATDAM", "categoryOfDam", ValueKind::integer}, {"CATDIS", "categoryOfDistanceMark", ValueKind::integer},
    {"CATDPG", "categoryOfDumpingGround", ValueKind::list}, {"CATFIF", "categoryOfFishingFacility", ValueKind::integer},
    {"CATFOG", "categoryOfFogSignal", ValueKind::integer}, {"CATGAT", "categoryOfGate", ValueKind::integer},
    {"CATHAF", "categoryOfHarbourFacility", ValueKind::list},
    {"CATLAM", "categoryOfLateralMark", ValueKind::integer}, {"CATLIT", "categoryOfLight", ValueKind::list},
    {"CATLMK", "categoryOfLandmark", ValueKind::list}, {"CATLND", "categoryOfLandRegion", ValueKind::list},
    {"CATMFA", "categoryOfMarineFarm", ValueKind::integer}, {"CATOBS", "categoryOfObstruction", ValueKind::integer},
    {"CATOFP", "categoryOfOffshorePlatform", ValueKind::list}, {"CATPLE", "categoryOfPile", ValueKind::integer},
    {"CATPRA", "categoryOfProductionArea", ValueKind::integer}, {"CATRAS", "categoryOfRadarStation", ValueKind::integer},
    {"CATROS", "categoryOfRadioStation", ValueKind::list}, {"CATRSC", "categoryOfRescueStation", ValueKind::list},
    {"CATSIL", "categoryOfSiloTank", ValueKind::integer}, {"CATSLC", "categoryOfShorelineConstruction", ValueKind::integer},
    {"CATSLO", "categoryOfSlope", ValueKind::integer}, {"CATSPM", "categoryOfSpecialPurposeMark", ValueKind::list},
    {"CATVEG", "categoryOfVegetation", ValueKind::list}, {"CATWRK", "categoryOfWreck", ValueKind::integer},
    {"CAT_TS", "categoryOfTidalStream", ValueKind::integer},
    {"COLOUR", "colour", ValueKind::list}, {"COLPAT", "colourPattern", ValueKind::list},
    {"COMCHA", "communicationChannel", ValueKind::text}, {"CONDTN", "condition", ValueKind::integer},
    {"CONRAD", "radarConspicuous", ValueKind::integer}, {"CONVIS", "visualProminence", ValueKind::integer},
    {"DRVAL1", "depthRangeMinimumValue", ValueKind::scaled},
    {"DRVAL2", "depthRangeMaximumValue", ValueKind::scaled}, {"ELEVAT", "elevation", ValueKind::scaled},
    {"EXPSOU", "expositionOfSounding", ValueKind::integer}, {"FUNCTN", "function", ValueKind::list},
    {"HEIGHT", "height", ValueKind::scaled}, {"MARSYS", "marksNavigationalSystemOf", ValueKind::integer},
    {"NATCON", "natureOfConstruction", ValueKind::list}, {"NATQUA", "natureOfSurfaceQualifyingTerms", ValueKind::list},
    {"NATSUR", "natureOfSurface", ValueKind::list}, {"ORIENT", "orientationValue", ValueKind::scaled},
    {"PRODCT", "product", ValueKind::list}, {"QUASOU", "qualityOfVerticalMeasurement", ValueKind::list},
    {"RESTRN", "restriction", ValueKind::list}, {"SIGGEN", "signalGeneration", ValueKind::list},
    {"STATUS", "status", ValueKind::list}, {"SURROUNDING_DEPTH", "surroundingDepth", ValueKind::scaled},
    {"TECSOU", "techniqueOfVerticalMeasurement", ValueKind::list}, {"TOPSHP", "topmarkDaymarkShape", ValueKind::integer},
    {"TRAFIC", "trafficFlow", ValueKind::integer}, {"VALMAG", "valueOfMagneticVariation", ValueKind::scaled},
    {"VALLMA", "valueOfLocalMagneticAnomaly", ValueKind::scaled}, {"VALNMR", "valueOfNominalRange", ValueKind::scaled},
    {"VALSOU", "valueOfSounding", ValueKind::scaled}, {"WATLEV", "waterLevelEffect", ValueKind::integer},
};

constexpr std::string_view host = R"(
PrimitiveType = {None = 0, Point = 1, Curve = 2, Surface = 3, MultiPoint = 4}
scaminInfinite = 2147483647
sqParams = {'SpatialAssociation', 'theQualityInformation', 'SpatialQuality'}
unpack = table.unpack
EqMetaMethodGuarantee = false
EncodeDEFString = function(text) return text end
Debug = {StartPerformance = function() end, StopPerformance = function() end}

local emptyIterator = function() return nil end
local emptyAssociation = {GetInformationAssociation = emptyIterator}
local pointMethods = {
    GetFlattenedSpatialAssociations = function() return emptyIterator end,
    GetSpatialAssociation = function() return emptyAssociation end,
    GetSpatialAssociations = function() return {} end,
    FlattenSpatialAssociation = function() return {} end,
    GetFeatureAssociations = function() return {} end,
    GetInformationAssociations = function() return {} end,
    GetFeatureAssociation = emptyIterator,
    GetInformationAssociation = emptyIterator,
}
function GetFeatureName(feature)
    local primary = feature.featureName[1]
    return primary and primary.name or nil
end

function ChartViewerRun(rule, feature, context)
    setmetatable(feature, {__index = pointMethods})
    local output = {}
    local portrayal = {
        DrawingInstructions = output,
        AddInstructions = function(_, value) output[#output + 1] = value end,
        AddTextInstruction = function(_, text)
            if (feature.Code == 'SeabedArea' or feature.Code == 'HighConfidenceDepthArea')
                and text and #text > 0 then
                output[#output + 1] = {text}
            end
        end,
        GetColocatedTextCount = function() return 0 end,
        GetInstructionCount = function() return #output end,
        AddSpatialReference = function() end,
        SimpleLineStyle = function() end,
    }
    rule(feature, portrayal, context)
    return output
end

local soundingFeature = setmetatable({Code = 'Sounding'}, {__index = pointMethods})
function ChartViewerSounding(depth, context)
    return SNDFRM04(soundingFeature, nil, context, nil, CreateScaledDecimal(depth, 1))
end

function ChartViewerSector(feature, first, last, orientation)
    local sector = {colour = feature.colour, valueOfNominalRange = feature.valueOfNominalRange}
    if first and last then
        sector.sectorLimit = {
            sectorLimitOne = {sectorBearing = CreateScaledDecimal(first, 3)},
            sectorLimitTwo = {sectorBearing = CreateScaledDecimal(last, 3)},
        }
    elseif orientation then
        sector.directionalCharacter = {orientation = {
            orientationValue = CreateScaledDecimal(orientation, 3)
        }}
    end
    feature.rhythmOfLight.lightSector = {sector}
    feature.sectorCharacteristics = {feature.rhythmOfLight}
end
)";

std::string_view get(const EncPoint& point, std::string_view acronym) {
    const auto field = std::ranges::find(point.attributes, acronym,
                                         &std::pair<std::string, std::string>::first);
    return field == point.attributes.end() ? std::string_view{} : std::string_view(field->second);
}

std::string_view trimmed(std::string_view value) {
    const auto first = value.find_first_not_of(" \r\n\t");
    if (first == std::string_view::npos) {
        return {};
    }
    return value.substr(first, value.find_last_not_of(" \r\n\t") - first + 1U);
}

template <typename T>
std::optional<T> number(std::string_view input) {
    input = trimmed(input);
    if (input.empty()) {
        return std::nullopt;
    }
    T value{};
    const auto end = input.data() + input.size();
    const auto result = std::from_chars(input.data(), end, value);
    if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

std::vector<int> integer_list(std::string_view input) {
    // GDAL formats OFTIntegerList as "(length:a,b,c)".
    if (input.starts_with('(') && input.ends_with(')')) {
        const auto colon = input.find(':');
        if (colon == std::string_view::npos) {
            return {};
        }
        input = input.substr(colon + 1, input.size() - colon - 2);
    }
    if (input.size() > 1024) {
        return {};
    }
    std::vector<int> values;
    while (!input.empty()) {
        const auto delimiter = input.find(',');
        if (const auto parsed = number<int>(input.substr(0, delimiter))) {
            values.push_back(*parsed);
        }
        if (delimiter == std::string_view::npos) {
            break;
        }
        input.remove_prefix(delimiter + 1);
    }
    return values;
}

const char* feature_code(const EncPoint& point) {
    const auto mode = [&point](std::string_view key) { return number<int>(get(point, key)).value_or(0); };
    if (point.acronym == "MORFAC") {
        switch (mode("CATMOR")) {
            case 1:
            case 2: return "Dolphin";
            case 3: return "Bollard";
            case 4: return "ShorelineConstruction";
            case 5: return "Pile";
            case 7: return "MooringBuoy";
            default: return nullptr;
        }
    }
    if (point.acronym == "LIGHTS") {
        const auto categories = integer_list(get(point, "CATLIT"));
        if (std::ranges::find(categories, 6) != categories.end()) {
            return "LightAirObstruction";
        }
        if (std::ranges::find(categories, 7) != categories.end()) {
            return "LightFogDetector";
        }
        if ((!get(point, "SECTR1").empty() && !get(point, "SECTR2").empty()) ||
            std::ranges::find(categories, 1) != categories.end() ||
            std::ranges::find(categories, 16) != categories.end()) {
            return "LightSectored";
        }
        return "LightAllAround";
    }
    if (point.acronym == "LNDMRK") {
        const auto categories = integer_list(get(point, "CATLMK"));
        return std::ranges::find(categories, 19) != categories.end() ? "WindTurbine" : "Landmark";
    }
    if (point.acronym == "CTRPNT") {
        return (mode("CATCTR") == 1 || mode("CATCTR") == 5) ? "Landmark" : nullptr;
    }
    if (point.acronym == "RUNWAY") {
        return mode("CATRUN") == 2 ? "Helipad" : nullptr;
    }
    if (point.acronym == "TOPMAR") {
        return "Daymark";
    }
    if (point.acronym == "RESARE") {
        const auto categories = integer_list(get(point, "CATREA"));
        // S-65 Annex B assigns dredging areas to offshore production instead.
        return std::ranges::find(categories, 21) == categories.end() ? "RestrictedArea" : nullptr;
    }
    const auto match = std::ranges::find(feature_codes, point.acronym,
                                         &std::pair<std::string_view, const char*>::first);
    return match == std::ranges::end(feature_codes) ? nullptr : match->second;
}

std::string lua_error_text(lua_State* state) {
    const auto* error = lua_tostring(state, -1);
    return error ? error : "Lua returned a non-text error";
}

class LuaStack {
public:
    explicit LuaStack(lua_State* value) : state(value), top(lua_gettop(state)) {}
    ~LuaStack() { lua_settop(state, top); }
    LuaStack(const LuaStack&) = delete;
    LuaStack& operator=(const LuaStack&) = delete;

private:
    lua_State* state;
    int top;
};

void call(lua_State* state, int arguments, int results) {
    if (lua_pcall(state, arguments, results, 0) != LUA_OK) {
        throw std::runtime_error(lua_error_text(state));
    }
}

void load_script(lua_State* state, std::string_view buffer, const char* name) {
    if (luaL_loadbufferx(state, buffer.data(), buffer.size(), name, "t") != LUA_OK) {
        throw std::runtime_error(lua_error_text(state));
    }
}

void push_scaled(lua_State* state, double value, int digits = 3) {
    if (!std::isfinite(value) || std::abs(value) > 1.0e8) {
        lua_pushnil(state);
        return;
    }
    constexpr int factors[]{1, 10, 100, 1000};
    lua_getglobal(state, "CreateScaledDecimal");
    lua_pushinteger(state, std::llround(value * factors[digits]));
    lua_pushinteger(state, digits);
    call(state, 2, 1);
}

void set_number(lua_State* state, int feature, const char* name, int value) {
    lua_pushinteger(state, value);
    lua_setfield(state, feature, name);
}

void set_list(lua_State* state, int feature, const char* name, const std::vector<int>& values) {
    lua_createtable(state, static_cast<int>(values.size()), 0);
    int index = 1;
    for (auto value : values) {
        lua_pushinteger(state, value);
        lua_seti(state, -2, index++);
    }
    lua_setfield(state, feature, name);
}

void scale_field(lua_State* state, int feature, const char* name, double value) {
    push_scaled(state, value);
    lua_setfield(state, feature, name);
}

void push_feature(lua_State* state, const EncPoint& point, const char* rule, int topmark) {
    lua_createtable(state, 0, 20);
    const auto feature = lua_absindex(state, -1);
    lua_pushstring(state, rule);
    lua_setfield(state, feature, "Code");
    const bool source_area = point.acronym == "RESARE" || point.acronym == "SWPARE";
    set_number(state, feature, "PrimitiveType", source_area ? 3 : 1);

    // Some mandatory list fields may be empty after an S-57 unknown attribute value.
    for (const char* name : {"colour", "status", "signalGeneration", "featureName",
                            "categoryOfAnchorage", "categoryOfSpecialPurposeMark", "categoryOfLight",
                            "categoryOfAirportAirfield"}) {
        lua_newtable(state);
        lua_setfield(state, feature, name);
    }
    for (const auto& [key, value] : point.attributes) {
        const auto attribute = std::ranges::find(attributes, key, &Attribute::source);
        if (attribute == std::ranges::end(attributes)) {
            continue;
        }
        switch (attribute->kind) {
            case ValueKind::integer:
                if (const auto parsed = number<int>(value)) {
                    set_number(state, feature, attribute->target, *parsed);
                }
                break;
            case ValueKind::list:
                set_list(state, feature, attribute->target, integer_list(value));
                break;
            case ValueKind::scaled:
                if (const auto parsed = number<double>(value)) {
                    scale_field(state, feature, attribute->target, *parsed);
                }
                break;
            case ValueKind::text:
                lua_pushlstring(state, value.data(), value.size());
                lua_setfield(state, feature, attribute->target);
                break;
        }
    }
    const auto name = get(point, "OBJNAM");
    if (!name.empty()) {
        lua_getfield(state, feature, "featureName");
        lua_createtable(state, 0, 1);
        lua_pushlstring(state, name.data(), name.size());
        lua_setfield(state, -2, "name");
        lua_seti(state, -2, 1);
        lua_pop(state, 1);
    }
    if (point.acronym == "CTRPNT") {
        const auto category = number<int>(get(point, "CATCTR"));
        set_list(state, feature, "categoryOfLandmark", {category == 1 ? 22 : 23});
        set_number(state, feature, "visualProminence", 2);
    }
    if (point.acronym == "RESARE") {
        auto categories = integer_list(get(point, "CATREA"));
        std::ranges::replace(categories, 26, 32);
        set_list(state, feature, "categoryOfRestrictedArea", categories);
        set_list(state, feature, "restriction", integer_list(get(point, "RESTRN")));
    }
    if (point.acronym == "MORFAC") {
        const auto category = number<int>(get(point, "CATMOR"));
        if (category == 1 || category == 2) {
            set_number(state, feature, "categoryOfDolphin", *category);
        } else if (category == 4) {
            set_number(state, feature, "categoryOfShorelineConstruction", 23);
        } else if (category == 7 && get(point, "BOYSHP").empty()) {
            set_number(state, feature, "buoyShape", 3);
        }
    }
    if (topmark != 0) {
        lua_createtable(state, 0, 1);
        lua_pushinteger(state, topmark);
        lua_setfield(state, -2, "topmarkDaymarkShape");
        lua_setfield(state, feature, "topmark");
    }
    if (point.acronym == "TS_FEB" || point.acronym == "CURENT") {
        lua_createtable(state, 0, 1);
        if (const auto speed = number<double>(get(point, "CURVEL"))) {
            scale_field(state, lua_absindex(state, -1), "speedMaximum", *speed);
        }
        lua_setfield(state, feature, "speed");
    }
    if (point.acronym == "SBDARE") {
        lua_createtable(state, 4, 0);
        int index = 1;
        for (const auto nature : integer_list(get(point, "NATSUR"))) {
            // S-101 SeabedArea accepts this subset of S-57 nature-of-surface codes.
            constexpr int converted[]{1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 14, 17, 18};
            if (std::ranges::find(converted, nature) != std::ranges::end(converted)) {
                lua_createtable(state, 0, 1);
                set_number(state, lua_absindex(state, -1), "natureOfSurface", nature);
                lua_seti(state, -2, index++);
            }
        }
        lua_setfield(state, feature, "surfaceCharacteristics");
    }
    if (point.acronym == "LIGHTS") {
        const auto range = number<double>(get(point, "VALNMR"));
        lua_pushboolean(state, range && *range >= 10.0);
        lua_setfield(state, feature, "majorLight");
        lua_createtable(state, 0, 3);
        const auto rhythm = lua_absindex(state, -1);
        if (const auto characteristic = number<int>(get(point, "LITCHR"))) {
            set_number(state, rhythm, "lightCharacteristic", *characteristic);
        }
        if (const auto period = number<double>(get(point, "SIGPER"))) {
            scale_field(state, rhythm, "signalPeriod", *period);
        }
        lua_createtable(state, 1, 0);
        const auto signal_group = get(point, "SIGGRP");
        if (!signal_group.empty()) {
            lua_pushlstring(state, signal_group.data(), signal_group.size());
            lua_seti(state, -2, 1);
        }
        lua_setfield(state, rhythm, "signalGroup");
        lua_setfield(state, feature, "rhythmOfLight");
        if (std::string_view(rule) == "LightSectored") {
            lua_getglobal(state, "ChartViewerSector");
            lua_pushvalue(state, feature);
            for (const auto attribute : {"SECTR1", "SECTR2", "ORIENT"}) {
                if (const auto value = number<double>(get(point, attribute)); value && *value >= 0.0 && *value <= 360.0) {
                    lua_pushinteger(state, std::llround(*value * 1000.0));
                } else {
                    lua_pushnil(state);
                }
            }
            call(state, 4, 0);
        }
    }
}

class Rules {
public:
    Rules(const std::filesystem::path& catalogue, double safety_depth)
        : state_(luaL_newstate(), &lua_close) {
        if (!state_) {
            throw std::runtime_error("Cannot initialize Lua portrayal");
        }
        auto* state = state_.get();
        luaL_openlibs(state);
        for (const auto library : {"io", "os", "debug", "dofile", "loadfile", "load"}) {
            lua_pushnil(state);
            lua_setglobal(state, library);
        }

        lua_getglobal(state, "package");
        lua_getfield(state, -1, "searchers");
        for (int i = 2; i <= 4; ++i) {
            lua_pushnil(state);
            lua_seti(state, -2, i);
        }
        lua_pop(state, 1);
        lua_getfield(state, -1, "preload");
        for (const auto& [name, script] : load_catalogue_rules(catalogue)) {
            load_script(state, script, name.c_str());
            lua_setfield(state, -2, name.c_str());
        }
        lua_pop(state, 2);

        load_script(state, host, "ChartViewerHost");
        call(state, 0, 0);
        load_module("S100Scripting");
        load_module("SNDFRM04");

        lua_createtable(state, 0, 8);
        const auto context = lua_absindex(state, -1);
        scale_field(state, context, "SafetyDepth", safety_depth);
        scale_field(state, context, "SafetyContour", std::max(safety_depth, 30.0));
        scale_field(state, context, "SafetyHeight", 10.0);
        lua_pushboolean(state, true);
        lua_setfield(state, context, "SimplifiedSymbols");
        lua_pushboolean(state, true);
        lua_setfield(state, context, "PlainBoundaries");
        context_ = luaL_ref(state, LUA_REGISTRYINDEX);
    }

    void point(const EncPoint& point, const char* module, int topmark, auto emit, auto text) {
        auto* state = state_.get();
        const LuaStack frame(state);
        load_module(module);
        lua_getglobal(state, "ChartViewerRun");
        if (lua_getglobal(state, module) != LUA_TFUNCTION) {
            throw std::runtime_error("IHO rule does not implement the expected point entry");
        }
        push_feature(state, point, module, topmark);
        lua_rawgeti(state, LUA_REGISTRYINDEX, context_);
        call(state, 3, 1);
        for (std::size_t index = 1; index <= lua_rawlen(state, -1); ++index) {
            lua_geti(state, -1, static_cast<lua_Integer>(index));
            std::size_t size = 0;
            if (lua_istable(state, -1)) {
                lua_geti(state, -1, 1);
                if (const auto* label = lua_tolstring(state, -1, &size)) {
                    text(std::string_view(label, size));
                }
                lua_pop(state, 1);
            } else if (const auto* instruction = lua_tolstring(state, -1, &size)) {
                emit(std::string_view(instruction, size));
            }
            lua_pop(state, 1);
        }
    }

    void sounding(float depth, auto emit) {
        if (!std::isfinite(depth) || std::abs(depth) >= 100'000.0F) {
            return;
        }
        auto* state = state_.get();
        const LuaStack frame(state);
        lua_getglobal(state, "ChartViewerSounding");
        lua_pushinteger(state, std::llround(static_cast<double>(depth) * 10.0));
        lua_rawgeti(state, LUA_REGISTRYINDEX, context_);
        call(state, 2, 2);
        const auto offset = static_cast<float>(lua_tonumber(state, -1));
        lua_pop(state, 1);
        for (std::size_t index = 1; index <= lua_rawlen(state, -1); ++index) {
            lua_geti(state, -1, static_cast<lua_Integer>(index));
            if (const auto* symbol = lua_tostring(state, -1)) {
                emit(symbol, offset);
            }
            lua_pop(state, 1);
        }
    }

private:
    void load_module(const std::string& name) {
        if (loaded_.contains(name)) {
            return;
        }
        auto* state = state_.get();
        lua_getglobal(state, "require");
        lua_pushlstring(state, name.data(), name.size());
        call(state, 1, 0);
        loaded_.insert(name);
    }

    std::unique_ptr<lua_State, decltype(&lua_close)> state_;
    std::unordered_set<std::string> loaded_;
    int context_{};
};

constexpr float rad_per_degree = std::numbers::pi_v<float> / 180.0F;

struct Placement {
    int priority{12};
    float x{};
    float y{};
    float rotation_degrees{};
    float max_scale{};
    float scale{1.0F};
    float world_units_per_pixel{};
};

void instructions(std::string_view list, Placement& placement, auto emit) {
    while (!list.empty()) {
        const auto separator = list.find(';');
        const auto operation = list.substr(0, separator);
        const auto colon = operation.find(':');
        const auto verb = operation.substr(0, colon);
        if (colon != std::string_view::npos) {
            const auto argument = operation.substr(colon + 1);
            const auto comma = argument.find(',');
            if (verb == "PointInstruction") {
                emit(argument.substr(0, comma), placement);
            } else if (verb == "LocalOffset" && comma != std::string_view::npos) {
                placement.x = number<float>(argument.substr(0, comma)).value_or(0);
                placement.y = number<float>(argument.substr(comma + 1)).value_or(0);
            } else if (verb == "Rotation" && comma != std::string_view::npos) {
                placement.rotation_degrees = number<float>(argument.substr(comma + 1)).value_or(0);
            } else if (verb == "DrawingPriority") {
                placement.priority = std::clamp(number<int>(argument).value_or(12), 0, 31);
            } else if (verb == "ScaleMinimum") {
                placement.max_scale = std::max(0.0F, number<float>(argument).value_or(0));
            } else if (verb == "ScaleFactor") {
                placement.scale = std::clamp(number<float>(argument).value_or(1), 0.25F, 4.0F);
            }
        }
        if (separator == std::string_view::npos) {
            break;
        }
        list.remove_prefix(separator + 1U);
    }
}

constexpr std::string_view missing_symbol = "QUESMRK1";

struct SymbolOutput {
    const PortrayalAtlas& atlas;
    MappingStats stats;
    std::array<std::vector<SymbolInstance>, 32> layers;

    bool emit(std::string_view name, float world_x, float world_y, const Placement& placement,
              bool count_missing = true) {
        const auto symbol = atlas.symbols.find(std::string(name));
        if (symbol == atlas.symbols.end()) {
            stats.missing_symbols += count_missing ? 1U : 0U;
            return false;
        }
        const auto& entry = symbol->second;
        const auto angle = placement.rotation_degrees * rad_per_degree;
        const auto sin_angle = std::sin(angle);
        const auto cos_angle = std::cos(angle);
        const auto dx = placement.x * portrayal_pixels_per_mm;
        const auto dy = -placement.y * portrayal_pixels_per_mm;
        // The Vulkan shader rotates the quad about its feature position. Convert the
        // portrayal-space offset back into that quad's local coordinate system.
        layers[static_cast<std::size_t>(placement.priority)].push_back({
            world_x, world_y, entry.width * placement.scale, entry.height * placement.scale,
            entry.anchor_x * placement.scale - (cos_angle * dx + sin_angle * dy),
            entry.anchor_y * placement.scale - (cos_angle * dy - sin_angle * dx),
            entry.u0, entry.v0, entry.u1, entry.v1, angle, placement.max_scale,
            placement.world_units_per_pixel});
        return true;
    }

    void emit_motif(const EncPoint& point) {
        const auto& motif = *point.motif;
        const int priority = motif.clip ? 1 : 13;
        if (!emit(motif.glyph, point.x, point.y,
                  {.priority = priority, .rotation_degrees = motif.rotation_degrees})) {
            return;
        }
        auto& layer = layers[static_cast<std::size_t>(priority)];
        auto& instance = layer.back();
        instance.world_units_per_pixel = motif.metres_per_mm / portrayal_pixels_per_mm;
        if (!motif.clip) {
            return;
        }

        const auto& bounds = *motif.clip;
        const auto scale = instance.world_units_per_pixel;
        const auto left = std::max(0.0F, (bounds.min_x - point.x) / scale + instance.anchor_x);
        const auto right = std::min(instance.width, (bounds.max_x - point.x) / scale + instance.anchor_x);
        const auto top = std::max(0.0F, (point.y - bounds.max_y) / scale + instance.anchor_y);
        const auto bottom = std::min(instance.height, (point.y - bounds.min_y) / scale + instance.anchor_y);
        if (right <= left || bottom <= top) {
            layer.pop_back();
            return;
        }
        const auto width = instance.width;
        const auto height = instance.height;
        const auto u0 = instance.u0;
        const auto v0 = instance.v0;
        instance.u0 = std::lerp(u0, instance.u1, left / width);
        instance.u1 = std::lerp(u0, instance.u1, right / width);
        instance.v0 = std::lerp(v0, instance.v1, top / height);
        instance.v1 = std::lerp(v0, instance.v1, bottom / height);
        instance.width = right - left;
        instance.height = bottom - top;
        instance.anchor_x -= left;
        instance.anchor_y -= top;
    }
};

std::uint64_t position_key(const EncPoint& point) {
    return (static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(point.x)) << 32U) |
           std::bit_cast<std::uint32_t>(point.y);
}

bool buoy_or_beacon(const EncPoint& point) {
    return point.acronym.starts_with("BOY") || point.acronym.starts_with("BCN") ||
           (point.acronym == "MORFAC" && get(point, "CATMOR") == "7");
}

bool label(SymbolOutput& output, const EncPoint& point, const Chart1PointInstruction& command,
           float max_scale) {
    const auto& sample = output.atlas.symbols.at(chart1_glyph_name('A', false));
    const auto scale = command.text_body_mm / chart1_reference_text_mm;
    const auto advance = sample.width * scale / portrayal_pixels_per_mm;
    const auto height = sample.height * scale / portrayal_pixels_per_mm;
    const auto width = advance * static_cast<float>(command.text.size());
    float left = command.offset_x_mm;
    float top = command.offset_y_mm;
    if (command.horizontal_justification == 1) {
        left -= width / 2.0F;
    } else if (command.horizontal_justification == 2) {
        left -= width;
    }
    if (command.vertical_justification == 2) {
        top += height / 2.0F;
    } else if (command.vertical_justification == 1) {
        top += height;
    }
    bool drawn = false;
    for (const auto character : command.text) {
        if (character != ' ') {
            const auto ascii = (character >= '!' && character <= '~') ? character : '?';
            auto name = chart1_glyph_name(ascii, command.magenta);
            if (command.magenta && !output.atlas.symbols.contains(name)) {
                name = chart1_glyph_name(ascii, false);
            }
            drawn |= output.emit(name, point.x, point.y, {.priority = 30, .x = left,
                .y = top, .max_scale = max_scale, .scale = scale,
                .world_units_per_pixel = point.world_units_per_pixel});
        }
        left += advance;
    }
    return drawn;
}

void chart1_symbols(SymbolOutput& output, const EncPoint& point, float max_scale) {
    bool drawn = false;
    for (const auto& command : parse_chart1_point_instructions(get(point, "SYMINS"))) {
        if (!command.symbol.empty()) {
            drawn |= output.emit(command.symbol, point.x, point.y,
                                 {.priority = 24, .x = command.offset_x_mm, .y = command.offset_y_mm,
                                  .rotation_degrees = command.rotation_degrees, .max_scale = max_scale,
                                  .world_units_per_pixel = point.world_units_per_pixel});
        } else if (!command.text.empty()) {
            drawn |= label(output, point, command, max_scale);
        }
    }
    output.stats.mapped_points += drawn ? 1U : 0U;
}

} // namespace

MappingStats portray(const EncScene& scene, const PortrayalAtlas& atlas,
                     std::vector<SymbolInstance>& symbols, double safety_depth) {
    Rules rules(atlas.catalogue, safety_depth);
    SymbolOutput output{atlas, {}, {}};
    std::unordered_map<std::uint64_t, int> topmarks;
    std::unordered_set<std::uint64_t> topmark_supports;
    for (const auto& point : scene.points) {
        if (point.acronym == "TOPMAR") {
            if (const auto shape = number<int>(get(point, "TOPSHP"))) {
                topmarks.emplace(position_key(point), *shape);
            }
        }
    }
    if (!topmarks.empty()) {
        for (const auto& point : scene.points) {
            if (buoy_or_beacon(point) && topmarks.contains(position_key(point))) {
                topmark_supports.insert(position_key(point));
            }
        }
    }

    for (const auto& sounding : scene.soundings) {
        bool drawn = false;
        rules.sounding(sounding.depth, [&](auto symbol, float offset) {
            drawn |= output.emit(symbol, sounding.x, sounding.y,
                                 {.priority = 18, .x = offset, .max_scale = sounding.max_scale,
                                  .world_units_per_pixel = sounding.world_units_per_pixel});
        });
        output.stats.sounding_labels += drawn ? 1U : 0U;
    }

    std::unordered_set<std::string> diagnostic_rules;
    for (const auto& point : scene.points) {
        if (point.motif) {
            output.emit_motif(point);
            continue;
        }
        const auto max_scale = std::max(0.0F, number<float>(get(point, "SCAMIN")).value_or(0));
        if (point.acronym == "NEWOBJ") {
            chart1_symbols(output, point, max_scale);
            continue;
        }
        if (point.acronym == "T_HMON") {
            // S-101 leaves harmonic tide data to other products. Keep the S-52
            // Chart 1 station depiction using its same-named catalogue SVG.
            output.stats.mapped_points += output.emit("TIDEHT01", point.x, point.y,
                {.priority = 4, .max_scale = max_scale, .world_units_per_pixel = point.world_units_per_pixel});
            continue;
        }
        const auto* rule = feature_code(point);
        if (!rule) {
            ++output.stats.unsupported_points;
            continue;
        }
        const auto key = position_key(point);
        if (point.acronym == "TOPMAR" && topmark_supports.contains(key)) {
            continue;
        }
        int topmark = 0;
        if (buoy_or_beacon(point)) {
            if (const auto entry = topmarks.find(key); entry != topmarks.end()) {
                topmark = entry->second;
            }
        }
        Placement placement{.max_scale = max_scale, .world_units_per_pixel = point.world_units_per_pixel};
        bool drawn = false;
        const auto emit = [&](std::string_view list) {
            instructions(list, placement, [&](auto symbol, const auto& options) {
                drawn |= output.emit(symbol, point.x, point.y, options);
            });
        };
        const auto text = [&](std::string_view content) {
            Chart1PointInstruction command{};
            command.text = content;
            command.offset_x_mm = placement.x;
            command.offset_y_mm = placement.y;
            command.horizontal_justification = 1;
            command.vertical_justification = 2;
            drawn |= label(output, point, command, placement.max_scale);
        };
        try {
            rules.point(point, rule, topmark, emit, text);
            if (!drawn && point.acronym == "LIGHTS") {
                // Sector and major-light arcs are geometric instructions; retain the
                // catalogue's local light flare on this point-only rendering pass.
                EncPoint flare = point;
                std::erase_if(flare.attributes, [](const auto& item) { return item.first == "VALNMR"; });
                rules.point(flare, "LightAllAround", 0, emit, text);
            }
        } catch (const std::runtime_error& error) {
            ++output.stats.rule_errors;
            if (diagnostic_rules.insert(rule).second) {
                std::clog << "S-101 rule " << rule << ": " << error.what() << '\n';
            }
            if (!drawn) {
                output.emit(missing_symbol, point.x, point.y,
                            {.max_scale = max_scale, .world_units_per_pixel = point.world_units_per_pixel}, false);
            }
        }
        output.stats.mapped_points += drawn ? 1U : 0U;
    }

    std::size_t count = 0;
    for (const auto& layer : output.layers) {
        count += layer.size();
    }
    symbols.reserve(symbols.size() + count);
    for (const auto& layer : output.layers) {
        symbols.insert(symbols.end(), layer.begin(), layer.end());
    }
    return output.stats;
}

} // namespace chart

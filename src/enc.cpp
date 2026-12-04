#include "enc.hpp"

#include <gdal_priv.h>
#include <geos_c.h>
#include <ogrsf_frmts.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

namespace chart {
namespace {

using Color = std::uint32_t;

// Day colors from the IHO S-101 2.1.0 portrayal catalog's daySvgStyle.css.
constexpr Color no_data = rgba(147, 174, 187);
constexpr Color land_fill = rgba(191, 190, 143);
constexpr Color land_feature = rgba(141, 100, 46);
constexpr Color coastline = rgba(76, 91, 99);
constexpr Color contour = rgba(118, 140, 151);
constexpr Color deep_water = rgba(201, 237, 255);
constexpr Color shallow_water = rgba(97, 183, 255);
constexpr Color intertidal = rgba(88, 175, 156);
constexpr Color regulation = rgba(192, 69, 209);
constexpr Color general = rgba(0, 0, 0);

constexpr double safety_contour = 30;
constexpr double degree = std::numbers::pi / 180;
constexpr double earth_radius = 6'378'137;

struct XY {
    double x;
    double y;
};

class Projection {
public:
    explicit Projection(double longitude, double latitude)
        : longitude_(longitude), northing_(northing(latitude)),
          metres_(earth_radius * std::cos(bounded_latitude(latitude) * degree)) {}

    XY operator()(double longitude, double latitude) const {
        if (!std::isfinite(longitude) || !std::isfinite(latitude) || std::abs(latitude) > 90) {
            const auto missing = std::numeric_limits<double>::quiet_NaN();
            return {missing, missing};
        }
        return {std::remainder(longitude - longitude_, 360.0) * degree * metres_,
                (northing(latitude) - northing_) * metres_};
    }

private:
    static double bounded_latitude(double latitude) {
        return std::clamp(latitude, -85.0511287798, 85.0511287798);
    }

    static double northing(double latitude) {
        return std::asinh(std::tan(bounded_latitude(latitude) * degree));
    }

    double longitude_;
    double northing_;
    double metres_;
};

class Bounds {
public:
    void include(XY point) {
        const auto x = static_cast<float>(point.x);
        const auto y = static_cast<float>(point.y);
        bounds_.min_x = std::min(bounds_.min_x, x);
        bounds_.min_y = std::min(bounds_.min_y, y);
        bounds_.max_x = std::max(bounds_.max_x, x);
        bounds_.max_y = std::max(bounds_.max_y, y);
    }

    [[nodiscard]] bool empty() const {
        return bounds_.min_x > bounds_.max_x || bounds_.min_y > bounds_.max_y;
    }

    [[nodiscard]] ChartBounds frame() const {
        auto result = bounds_;
        // Keep point-only or line-only cells frameable.
        constexpr float minimum_span = 20;
        if (result.max_x - result.min_x < minimum_span) {
            result.min_x -= minimum_span / 2;
            result.max_x += minimum_span / 2;
        }
        if (result.max_y - result.min_y < minimum_span) {
            result.min_y -= minimum_span / 2;
            result.max_y += minimum_span / 2;
        }
        return result;
    }

private:
    static constexpr float infinity_ = std::numeric_limits<float>::infinity();
    ChartBounds bounds_{infinity_, infinity_, -infinity_, -infinity_};
};

bool finite(XY point) {
    return std::isfinite(point.x) && std::isfinite(point.y);
}

ChartVertex vertex(XY point, Color color) {
    return {static_cast<float>(point.x), static_cast<float>(point.y), color};
}

std::optional<double> number(const OGRFeature& feature, const char* field) {
    const int index = feature.GetFieldIndex(field);
    if (index < 0 || !feature.IsFieldSetAndNotNull(index)) {
        return std::nullopt;
    }
    const double value = feature.GetFieldAsDouble(index);
    if (!std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

Color depth_color(const OGRFeature& feature) {
    const auto minimum = number(feature, "DRVAL1");
    const auto maximum = number(feature, "DRVAL2");
    if (!minimum && !maximum) {
        return no_data;
    }
    if (minimum.value_or(maximum.value_or(0)) >= safety_contour &&
        (!maximum || *maximum > safety_contour)) {
        return deep_water;
    }
    if ((minimum && *minimum < 0) || (maximum && *maximum <= 0)) {
        return intertidal;
    }
    return shallow_water;
}

enum class Pass : std::size_t {
    water, land, structures, boundaries, hazards, count
};

struct Style {
    Color fill{};
    Color edge{};
    Pass pass{Pass::boundaries};
    bool surface_symbol{};
};

Color chart_one_color(std::string_view token) {
    // Explicit chart-legend swatches are also drawn from the S-101 DAY palette.
    static constexpr std::pair<std::string_view, Color> colors[]{
        {"ADINF", rgba(165, 165, 39)}, {"CHBLK", general}, {"CHGRD", coastline},
        {"CHGRF", contour}, {"CHMGD", regulation}, {"DEPCN", contour}, {"DEPSC", coastline},
        {"DEPDW", deep_water}, {"DEPMD", rgba(167, 217, 251)}, {"DEPMS", rgba(130, 202, 255)},
        {"DEPVS", shallow_water}, {"DEPIT", intertidal}, {"DNGHL", rgba(234, 84, 113)},
        {"LANDA", land_fill}, {"NINFO", rgba(227, 128, 57)}, {"NODTA", no_data},
        {"RADLO", rgba(47, 142, 32)}, {"RESBL", rgba(46, 123, 255)},
        {"TRFCD", regulation}, {"TRFCF", rgba(203, 169, 249)},
    };
    for (const auto& [name, color] : colors) {
        if (name == token) {
            return color;
        }
    }
    return 0;
}

Style chart_one_style(const OGRFeature& feature) {
    const int index = feature.GetFieldIndex("SYMINS");
    if (index < 0 || !feature.IsFieldSetAndNotNull(index)) {
        return {};
    }
    Style style{0, 0, Pass::hazards};
    std::string_view instructions = feature.GetFieldAsString(index);
    while (!instructions.empty()) {
        if (instructions.starts_with("TX(") || instructions.starts_with("TE(")) {
            // Text instructions may themselves contain semicolons and parentheses.
            break;
        }
        const auto delimiter = instructions.find(';');
        const auto instruction = instructions.substr(0, delimiter);
        if (instruction.starts_with("AC(") && instruction.ends_with(')')) {
            const auto args = instruction.substr(3, instruction.size() - 4);
            const auto comma = args.find(',');
            style.fill = chart_one_color(args.substr(0, comma));
            if (style.fill && comma != std::string_view::npos) {
                const auto transparency_arg = args.substr(comma + 1);
                unsigned int level{};
                const auto* end = transparency_arg.data() + transparency_arg.size();
                const auto parsed = std::from_chars(transparency_arg.data(), end, level);
                if (parsed.ec == std::errc{} && parsed.ptr == end && level <= 3) {
                    style.fill = (style.fill & 0x00ff'ffffU) | ((255U * (4U - level) / 4U) << 24U);
                }
            }
        } else if (instruction.starts_with("LS(") && instruction.ends_with(')')) {
            const auto comma = instruction.rfind(',');
            if (comma != std::string_view::npos) {
                style.edge = chart_one_color(instruction.substr(comma + 1, instruction.size() - comma - 2));
            }
        } else if (instruction == "LC(NONHODAT)" || instruction == "LC(SCLBDY51)" ||
                   instruction == "LC(QUESMRK1)") {
            style.edge = coastline;
        } else if (instruction == "LC(CHCRDEL1)" || instruction == "LC(CHCRID01)" ||
                   instruction == "LC(CHRVDEL2)" || instruction == "LC(CHRVID02)" ||
                   instruction == "LC(INDHLT02)") {
            style.edge = regulation;
        }
        if (delimiter == std::string_view::npos) {
            break;
        }
        instructions.remove_prefix(delimiter + 1);
    }
    return style;
}

Style style_for(std::string_view acronym, const OGRFeature& feature) {
    if (acronym == "NEWOBJ") {
        return chart_one_style(feature);
    }
    if (acronym == "DEPARE") {
        return {depth_color(feature), 0, Pass::water};
    }
    if (acronym == "DRGARE") {
        return {depth_color(feature), contour, Pass::structures};
    }
    if (acronym == "DEPCNT") {
        return {0, contour, Pass::water};
    }

    static const std::unordered_map<std::string_view, Style> styles{
        {"UNSARE", {no_data, 0, Pass::water}},
        {"LNDARE", {land_fill, 0, Pass::land}},
        {"COALNE", {0, coastline, Pass::land}},
        {"SLCONS", {land_fill, coastline, Pass::structures}},
        {"FLODOC", {land_fill, coastline, Pass::structures}},
        {"PONTON", {land_fill, coastline, Pass::structures}},
        {"BUAARE", {land_feature, 0, Pass::structures}},
        {"BUISGL", {land_feature, land_feature, Pass::structures}},
        {"LNDMRK", {land_feature, land_feature, Pass::structures}},
        {"LAKARE", {shallow_water, coastline, Pass::structures}},
        {"RIVERS", {shallow_water, general, Pass::structures}},
        {"CANALS", {shallow_water, general, Pass::structures}},
        {"DOCARE", {shallow_water, general, Pass::structures}},
        {"LOKBSN", {shallow_water, general, Pass::structures}},
        {"DRYDOC", {land_fill, coastline, Pass::structures}},
        {"BRIDGE", {0, coastline, Pass::structures}},
        {"DYKCON", {0, coastline, Pass::structures}},
        {"DAMCON", {land_fill, coastline, Pass::structures}},
        {"CAUSWY", {land_fill, coastline, Pass::structures}},
        {"ROADWY", {0, land_feature, Pass::structures}},
        {"RAILWY", {0, land_feature, Pass::structures}},
        {"RUNWAY", {0, land_feature, Pass::structures}},
        {"CBLOHD", {0, coastline, Pass::structures}},
        {"PIPOHD", {0, coastline, Pass::structures}},
        {"CBLSUB", {0, regulation, Pass::boundaries}},
        {"PIPSOL", {0, regulation, Pass::boundaries}},
        {"FAIRWY", {0, coastline, Pass::boundaries}},
        {"NAVLNE", {0, general, Pass::boundaries}},
        {"RECTRC", {0, general, Pass::boundaries}},
        {"FERYRT", {0, coastline, Pass::boundaries}},
        {"ASLXIS", {0, regulation, Pass::boundaries}},
        {"DWRTCL", {0, general, Pass::boundaries}},
        {"DWRTPT", {0, coastline, Pass::boundaries}},
        {"TSSLPT", {0, regulation, Pass::boundaries}},
        {"TSSBND", {0, regulation, Pass::boundaries}},
        {"TSSCRS", {0, regulation, Pass::boundaries}},
        {"TSSRON", {0, regulation, Pass::boundaries}},
        {"TSEZNE", {0, regulation, Pass::boundaries}},
        {"ISTZNE", {0, regulation, Pass::boundaries}},
        {"RESARE", {0, regulation, Pass::boundaries, true}},
        {"AIRARE", {0, regulation, Pass::boundaries, true}},
        {"CTNARE", {0, regulation, Pass::boundaries, true}},
        {"ACHARE", {0, regulation, Pass::boundaries, true}},
        {"MIPARE", {0, regulation, Pass::boundaries, true}},
        {"FSHGRD", {0, regulation, Pass::boundaries}},
        {"DMPGRD", {0, regulation, Pass::boundaries}},
        {"SPLARE", {0, regulation, Pass::boundaries}},
        {"MARCUL", {0, regulation, Pass::boundaries}},
        {"OBSTRN", {0, general, Pass::hazards, true}},
        {"WRECKS", {0, general, Pass::hazards, true}},
    };
    const auto style = styles.find(acronym);
    return style == styles.end() ? Style{} : style->second;
}

class Geos {
public:
    Geos() : context(GEOS_init_r()) {
        if (!context) {
            throw std::runtime_error("Cannot initialize the GEOS geometry engine");
        }
    }

    ~Geos() { GEOS_finish_r(context); }
    Geos(const Geos&) = delete;
    Geos& operator=(const Geos&) = delete;

    const GEOSContextHandle_t context;
};

struct GeosDeleter {
    GEOSContextHandle_t context;
    void operator()(GEOSGeometry* geometry) const {
        GEOSGeom_destroy_r(context, geometry);
    }
};
using GeosGeometry = std::unique_ptr<GEOSGeometry, GeosDeleter>;
using Feature = std::unique_ptr<OGRFeature, decltype(&OGRFeature::DestroyFeature)>;

bool underwater_hazard(std::string_view acronym) {
    return acronym == "OBSTRN" || acronym == "UWTROC" || acronym == "WRECKS";
}

class SurroundingDepths {
public:
    explicit SurroundingDepths(GEOSContextHandle_t context) : context_(context) {}

    void area(GeosGeometry shape, double minimum) {
        areas_.push_back({std::move(shape), minimum});
    }

    void hazard(GeosGeometry shape, std::size_t symbol) {
        hazards_.push_back({std::move(shape), symbol});
    }

    void apply(std::vector<EncPoint>& points) {
        if (areas_.empty() || hazards_.empty()) {
            return;
        }
        const auto destroy = [context = context_](GEOSSTRtree* tree) {
            GEOSSTRtree_destroy_r(context, tree);
        };
        std::unique_ptr<GEOSSTRtree, decltype(destroy)> tree(GEOSSTRtree_create_r(context_, 10), destroy);
        if (!tree) {
            throw std::runtime_error("Cannot create the depth-area spatial index");
        }
        for (auto& area : areas_) {
            GEOSSTRtree_insert_r(context_, tree.get(), area.shape.get(), &area);
        }
        for (const auto& hazard : hazards_) {
            Query query{context_, hazard.shape.get(),
                        GEOSGeomTypeId_r(context_, hazard.shape.get()) == GEOS_POINT, {}};
            GEOSSTRtree_query_r(context_, tree.get(), hazard.shape.get(), intersect, &query);
            if (query.deepest) {
                std::array<char, 64> decimal;
                const auto result = std::to_chars(decimal.data(), decimal.data() + decimal.size(),
                                                  *query.deepest);
                if (result.ec == std::errc{}) {
                    points[hazard.symbol].attributes.emplace_back("SURROUNDING_DEPTH",
                        std::string(decimal.data(), result.ptr));
                }
            }
        }
    }

private:
    struct DepthArea { GeosGeometry shape; double minimum; };
    struct Hazard { GeosGeometry shape; std::size_t symbol; };
    struct Query {
        GEOSContextHandle_t context;
        const GEOSGeometry* shape;
        bool is_point;
        std::optional<double> deepest;
    };

    static void intersect(void* item, void* user) {
        const auto& area = *static_cast<const DepthArea*>(item);
        auto& query = *static_cast<Query*>(user);
        if (query.deepest && area.minimum <= *query.deepest) {
            return;
        }
        // A non-point hazard must enter the area's interior. Merely touching
        // the boundary should not make it a hazard in a different depth band.
        const char crosses = query.is_point
            ? GEOSCovers_r(query.context, area.shape.get(), query.shape)
            : GEOSRelatePattern_r(query.context, area.shape.get(), query.shape, "T********");
        if (crosses == 1) {
            query.deepest = area.minimum;
        }
    }

    GEOSContextHandle_t context_;
    std::vector<DepthArea> areas_;
    std::vector<Hazard> hazards_;
};

class GeometryReader {
public:
    explicit GeometryReader(Projection projection)
        : projection_(projection), surrounding_depths_(geos_.context) {}

    void read(std::string_view acronym, const OGRFeature& feature) {
        const auto* geometry = feature.GetGeometryRef();
        if (!geometry || geometry->IsEmpty()) {
            return;
        }
        const auto style = style_for(acronym, feature);
        read_geometry(*geometry, acronym, feature, style);
    }

    void include_coverage(const OGRGeometry& geometry) {
        switch (wkbFlatten(geometry.getGeometryType())) {
        case wkbPolygon: {
            const auto* ring = geometry.toPolygon()->getExteriorRing();
            for (int i = 0; ring && i < ring->getNumPoints(); ++i) {
                const auto point = project(*ring, i);
                if (finite(point)) {
                    coverage_.include(point);
                }
            }
            break;
        }
        case wkbMultiPolygon:
        case wkbGeometryCollection:
            for (const auto* part : *geometry.toGeometryCollection()) {
                include_coverage(*part);
            }
            break;
        default:
            break;
        }
    }

    EncScene finish() && {
        if (geometry_bounds_.empty()) {
            throw std::runtime_error("The S-57 cell has no supported drawable geometry");
        }
        scene_.bounds = coverage_.empty() ? geometry_bounds_.frame() : coverage_.frame();
        flatten(triangles_, scene_.triangles);
        flatten(lines_, scene_.lines);
        surrounding_depths_.apply(scene_.points);
        if (rejected_polygons_ != 0) {
            std::clog << "Skipped fill for " << rejected_polygons_
                      << " S-57 area(s) GEOS could not triangulate\n";
        }
        return std::move(scene_);
    }

private:
    using Batches = std::array<std::vector<ChartVertex>, static_cast<std::size_t>(Pass::count)>;

    static void flatten(Batches& batches, std::vector<ChartVertex>& output) {
        std::size_t count{};
        for (const auto& batch : batches) {
            count += batch.size();
        }
        output.reserve(count);
        for (auto& batch : batches) {
            output.insert(output.end(), batch.begin(), batch.end());
        }
    }

    XY project(const OGRLineString& geometry, int index) const {
        return projection_(geometry.getX(index), geometry.getY(index));
    }

    void read_geometry(const OGRGeometry& geometry, std::string_view acronym,
                       const OGRFeature& feature, const Style& style) {
        switch (wkbFlatten(geometry.getGeometryType())) {
        case wkbPoint:
            point(*geometry.toPoint(), acronym, feature);
            break;
        case wkbLineString:
            line(*geometry.toLineString(), style);
            if (underwater_hazard(acronym)) {
                hazard_line(*geometry.toLineString(), acronym, feature);
            }
            break;
        case wkbPolygon:
            polygon(*geometry.toPolygon(), acronym, feature, style);
            break;
        case wkbMultiPoint:
        case wkbMultiLineString:
        case wkbMultiPolygon:
        case wkbGeometryCollection:
            for (const auto* part : *geometry.toGeometryCollection()) {
                read_geometry(*part, acronym, feature, style);
            }
            break;
        default:
            break;
        }
    }

    void point(const OGRPoint& geometry, std::string_view acronym, const OGRFeature& feature) {
        const auto position = projection_(geometry.getX(), geometry.getY());
        if (!finite(position) || geometry.IsEmpty()) {
            return;
        }
        if (acronym == "SOUNDG") {
            const double depth = geometry.Is3D() ? geometry.getZ()
                : number(feature, "DEPTH").value_or(std::numeric_limits<double>::quiet_NaN());
            if (std::isfinite(depth) && std::abs(depth) <= 100'000) {
                geometry_bounds_.include(position);
                scene_.soundings.push_back({static_cast<float>(position.x),
                    static_cast<float>(position.y), static_cast<float>(depth),
                    static_cast<float>(std::max(0.0, number(feature, "SCAMIN").value_or(0)))});
            }
            return;
        }
        const auto id = symbol(position, acronym, feature);
        if (underwater_hazard(acronym)) {
            const auto ctx = geos_.context;
            GeosGeometry shape(GEOSGeom_createPointFromXY_r(ctx, position.x, position.y), GeosDeleter{ctx});
            if (shape) {
                surrounding_depths_.hazard(std::move(shape), id);
            }
        }
    }

    std::size_t symbol(XY position, std::string_view acronym, const OGRFeature& feature) {
        geometry_bounds_.include(position);
        EncPoint point{static_cast<float>(position.x), static_cast<float>(position.y),
                       std::string(acronym), {}};
        for (int i = 0; i < feature.GetFieldCount(); ++i) {
            if (!feature.IsFieldSetAndNotNull(i)) {
                continue;
            }
            std::string_view name = feature.GetFieldDefnRef(i)->GetNameRef();
            if (name == "RCID" || name == "PRIM" || name == "GRUP" || name == "OBJL" ||
                name == "RVER" || name == "AGEN" || name == "FIDN" || name == "FIDS" ||
                name == "LNAM" || name == "LNAM_REFS" || name == "FFPT_RIND") {
                continue;
            }
            point.attributes.emplace_back(name, feature.GetFieldAsString(i));
        }
        scene_.points.push_back(std::move(point));
        return scene_.points.size() - 1;
    }

    void line(const OGRLineString& source, const Style& style) {
        if (!style.edge || source.getNumPoints() < 2) {
            return;
        }
        auto& output = lines_[static_cast<std::size_t>(style.pass)];
        XY previous = project(source, 0);
        for (int i = 1; i < source.getNumPoints(); ++i) {
            const auto current = project(source, i);
            if (finite(previous) && finite(current) &&
                (current.x != previous.x || current.y != previous.y)) {
                output.push_back(vertex(previous, style.edge));
                output.push_back(vertex(current, style.edge));
                geometry_bounds_.include(previous);
                geometry_bounds_.include(current);
            }
            previous = current;
        }
    }

    void hazard_line(const OGRLineString& source, std::string_view acronym,
                     const OGRFeature& feature) {
        OGRLineString projected;
        for (int i = 0; i < source.getNumPoints(); ++i) {
            const auto position = project(source, i);
            if (!finite(position)) {
                return;
            }
            projected.addPoint(position.x, position.y);
        }
        if (projected.getNumPoints() < 2) {
            return;
        }
        const auto ctx = geos_.context;
        GeosGeometry shape(projected.exportToGEOS(ctx), GeosDeleter{ctx});
        if (shape) {
            GeosGeometry location(GEOSInterpolateNormalized_r(ctx, shape.get(), 0.5), GeosDeleter{ctx});
            place_symbol(std::move(shape), location, acronym, feature);
        }
    }

    void polygon(const OGRPolygon& source, std::string_view acronym, const OGRFeature& feature,
                 const Style& style) {
        const auto* exterior = source.getExteriorRing();
        if (!exterior) {
            return;
        }

        if (style.edge) {
            line(*exterior, style);
            for (int i = 0; i < source.getNumInteriorRings(); ++i) {
                line(*source.getInteriorRing(i), style);
            }
        }

        if (!style.fill && !style.surface_symbol) {
            return;
        }
        OGRPolygon projected;
        if (!add_projected_ring(projected, *exterior)) {
            rejected_polygons_ += style.fill != 0;
            return;
        }
        for (int i = 0; i < source.getNumInteriorRings(); ++i) {
            if (!add_projected_ring(projected, *source.getInteriorRing(i))) {
                rejected_polygons_ += style.fill != 0;
                return;
            }
        }
        fill_and_symbol(projected, acronym, feature, style);
    }

    bool add_projected_ring(OGRPolygon& polygon, const OGRLinearRing& source) const {
        auto ring = std::make_unique<OGRLinearRing>();
        for (int i = 0; i < source.getNumPoints(); ++i) {
            const auto position = project(source, i);
            if (!finite(position)) {
                return false;
            }
            if (i == 0 || position.x != ring->getX(ring->getNumPoints() - 1) ||
                          position.y != ring->getY(ring->getNumPoints() - 1)) {
                ring->addPoint(position.x, position.y);
            }
        }
        ring->closeRings();
        if (ring->getNumPoints() < 4) {
            return false;
        }
        return polygon.addRingDirectly(ring.release()) == OGRERR_NONE;
    }

    void fill_and_symbol(const OGRPolygon& polygon, std::string_view acronym,
                         const OGRFeature& feature, const Style& style) {
        const auto ctx = geos_.context;
        GeosGeometry shape(polygon.exportToGEOS(ctx), GeosDeleter{ctx});
        if (!shape) {
            rejected_polygons_ += style.fill != 0;
            return;
        }

        if (style.fill) {
            GeosGeometry triangulation(GEOSConstrainedDelaunayTriangulation_r(ctx, shape.get()),
                                       GeosDeleter{ctx});
            if (!triangulation) {
                GeosGeometry repaired(GEOSMakeValid_r(ctx, shape.get()), GeosDeleter{ctx});
                if (repaired) {
                    shape = std::move(repaired);
                    triangulation.reset(GEOSConstrainedDelaunayTriangulation_r(ctx, shape.get()));
                }
            }
            auto& output = triangles_[static_cast<std::size_t>(style.pass)];
            const auto start = output.size();
            if (triangulation) {
                append_triangles(triangulation.get(), style.fill, output);
            }
            rejected_polygons_ += output.size() == start;
        }

        if (style.surface_symbol) {
            GeosGeometry location(GEOSPointOnSurface_r(ctx, shape.get()), GeosDeleter{ctx});
            place_symbol(std::move(shape), location, acronym, feature);
        } else if (acronym == "DEPARE") {
            if (const auto minimum = number(feature, "DRVAL1")) {
                surrounding_depths_.area(std::move(shape), *minimum);
            }
        }
    }

    void place_symbol(GeosGeometry shape, const GeosGeometry& location,
                      std::string_view acronym, const OGRFeature& feature) {
        const auto ctx = geos_.context;
        XY position{};
        if (location && GEOSGeomGetX_r(ctx, location.get(), &position.x) &&
            GEOSGeomGetY_r(ctx, location.get(), &position.y) && finite(position)) {
            const auto id = symbol(position, acronym, feature);
            if (underwater_hazard(acronym)) {
                surrounding_depths_.hazard(std::move(shape), id);
            }
        }
    }

    void append_triangles(const GEOSGeometry* triangulation, Color color,
                          std::vector<ChartVertex>& output) {
        const auto ctx = geos_.context;
        const auto type = GEOSGeomTypeId_r(ctx, triangulation);
        if (type == GEOS_POLYGON) {
            const auto* ring = GEOSGetExteriorRing_r(ctx, triangulation);
            const auto* coordinates = ring ? GEOSGeom_getCoordSeq_r(ctx, ring) : nullptr;
            unsigned int size{};
            if (!coordinates || !GEOSCoordSeq_getSize_r(ctx, coordinates, &size) || size != 4) {
                return;
            }
            std::array<XY, 3> positions{};
            for (unsigned int i = 0; i < positions.size(); ++i) {
                if (!GEOSCoordSeq_getXY_r(ctx, coordinates, i, &positions[i].x, &positions[i].y) ||
                    !finite(positions[i])) {
                    return;
                }
            }
            for (const auto position : positions) {
                output.push_back(vertex(position, color));
                geometry_bounds_.include(position);
            }
        } else if (type == GEOS_GEOMETRYCOLLECTION || type == GEOS_MULTIPOLYGON) {
            for (int i = 0, count = GEOSGetNumGeometries_r(ctx, triangulation); i < count; ++i) {
                append_triangles(GEOSGetGeometryN_r(ctx, triangulation, i), color, output);
            }
        }
    }

    Projection projection_;
    Geos geos_;
    SurroundingDepths surrounding_depths_;
    Bounds coverage_;
    Bounds geometry_bounds_;
    Batches triangles_;
    Batches lines_;
    EncScene scene_;
    std::size_t rejected_polygons_{};
};

std::optional<XY> reference_position(OGRLayer& layer, bool coverage) {
    layer.ResetReading();
    std::optional<XY> result;
    for (Feature feature(layer.GetNextFeature(), OGRFeature::DestroyFeature); feature;
         feature.reset(layer.GetNextFeature())) {
        const auto* geometry = feature->GetGeometryRef();
        if (!geometry || geometry->IsEmpty() ||
            (coverage && number(*feature, "CATCOV").value_or(1) != 1)) {
            continue;
        }
        OGREnvelope envelope;
        geometry->getEnvelope(&envelope);
        XY candidate{(envelope.MinX + envelope.MaxX) / 2, (envelope.MinY + envelope.MaxY) / 2};
        if (envelope.MaxX - envelope.MinX > 180) {
            candidate.x = envelope.MaxX;
        }
        if (finite(candidate)) {
            result = candidate;
            break;
        }
    }
    layer.ResetReading();
    return result;
}

bool drawable_layer(std::string_view name) {
    return name != "DSID" && !name.starts_with("M_") && !name.starts_with("$");
}

XY find_reference(GDALDataset& dataset) {
    if (auto* coverage = dataset.GetLayerByName("M_COVR")) {
        if (const auto origin = reference_position(*coverage, true)) {
            return *origin;
        }
    }
    for (int i = 0; i < dataset.GetLayerCount(); ++i) {
        auto* layer = dataset.GetLayer(i);
        if (layer && drawable_layer(layer->GetName())) {
            if (const auto origin = reference_position(*layer, false)) {
                return *origin;
            }
        }
    }
    throw std::runtime_error("The S-57 cell contains no geographic geometry");
}

} // namespace

EncScene read_enc(const std::filesystem::path& base_cell) {
    GDALAllRegister();
    const char* const drivers[] = {"S57", nullptr};
    const char* const options[] = {"UPDATES=APPLY", "RECODE_BY_DSSI=ON", nullptr};
    std::unique_ptr<GDALDataset, decltype(&GDALClose)> dataset(
        static_cast<GDALDataset*>(GDALOpenEx(base_cell.c_str(), GDAL_OF_VECTOR | GDAL_OF_VERBOSE_ERROR,
                                             drivers, options, nullptr)),
        GDALClose);
    if (!dataset) {
        throw std::runtime_error("Cannot open S-57 base cell " + base_cell.string() +
                                 " (" + CPLGetLastErrorMsg() + ")");
    }

    const auto origin = find_reference(*dataset);
    GeometryReader reader(Projection(origin.x, origin.y));
    for (int i = 0; i < dataset->GetLayerCount(); ++i) {
        auto* layer = dataset->GetLayer(i);
        if (!layer) {
            continue;
        }
        const std::string_view acronym = layer->GetName();
        if (acronym != "M_COVR" && !drawable_layer(acronym)) {
            continue;
        }
        layer->ResetReading();
        for (Feature feature(layer->GetNextFeature(), OGRFeature::DestroyFeature); feature;
             feature.reset(layer->GetNextFeature())) {
            if (acronym == "M_COVR") {
                const auto* geometry = feature->GetGeometryRef();
                if (geometry && number(*feature, "CATCOV").value_or(1) == 1) {
                    reader.include_coverage(*geometry);
                }
            } else {
                reader.read(acronym, *feature);
            }
        }
    }
    return std::move(reader).finish();
}

} // namespace chart

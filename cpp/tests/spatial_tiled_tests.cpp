#include "qupathxx/spatial_tiled.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace qpx;

namespace {
constexpr double inf = std::numeric_limits<double>::infinity();
constexpr std::size_t kib = 1024;

void checked(bool ok, const char* expression, int line) {
    if (!ok) throw std::runtime_error("spatial tiled line " + std::to_string(line) + ": " + expression);
}
#define CHECK(...) checked((__VA_ARGS__), #__VA_ARGS__, __LINE__)

template<class Error, class F>
void rejects(F fn, const char* reason) {
    try {
        fn();
    } catch (const Error& e) {
        if (std::string(e.what()).find(reason) == std::string::npos) throw;
        return;
    }
    throw std::runtime_error(std::string("expected spatial refusal: ") + reason);
}

class MetadataOnlyServer final : public ImageServer {
public:
    MetadataOnlyServer() {
        info_.width = info_.height = 4096;
        info_.levels = {{4096, 4096, 1}};
    }
    const ImageMetadata& metadata() const override { return info_; }
    std::string reader_id() const override { return "tiled-metadata-only"; }
    PixelBuffer read_region(const RegionRequest&) const override {
        ++reads;
        throw std::runtime_error("spatial tiling read pixels");
    }
    void close() override {}
    bool closed() const override { return false; }
    mutable std::atomic<int> reads{0};

private:
    ImageMetadata info_;
};

Roi cell_body(Point p) { return Roi::rectangle({p.x - .5, p.y - .5, 1, 1}); }
std::uint64_t cell(Document& d, Point p) { return d.add_cell(cell_body(p)); }
std::uint64_t target(Document& d, Point p) { return d.add_roi(Roi::points({p})); }

SpatialTileOptions tiles(double width, double height, double halo = 0) {
    SpatialTileOptions options;
    options.tile_width = width;
    options.tile_height = height;
    options.halo_x = options.halo_y = halo;
    return options;
}

bool exact(double a, double b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }
bool exact(Point a, Point b) { return exact(a.x, b.x) && exact(a.y, b.y); }

void near(double a, double b) {
    if (std::abs(a - b) > 1e-12 * std::max(std::abs(a), std::abs(b)) || !std::isfinite(a) || !std::isfinite(b))
        throw std::runtime_error("tiled relative error exceeds 1e-12: " + std::to_string(a) + " vs " + std::to_string(b));
}

void check_owner(const SpatialTileGrid& grid, Point p) {
    const auto id = grid.owner_tile(p);
    std::size_t hits = 0;
    for (const auto& tile : grid.tiles) {
        if (!tile.owns(p)) continue;
        ++hits;
        CHECK(id == tile.tile_id);
        CHECK(tile.halo_contains(p));
    }
    CHECK(hits == (id ? 1u : 0u));
}

void tile_plan() {
    auto options = tiles(.3, .7, .240);
    options.domain = Rect{-2.3, -5.7, 3.13, 3.2};
    const auto grid = plan_spatial_tiles({0, 0, 1, 1}, options);
    const auto repeat = plan_spatial_tiles({}, options);
    CHECK(grid.rows == 5 && grid.columns == 11 && grid.tiles.size() == 55);
    CHECK(grid.domain.x == options.domain->x && grid.domain.width == options.domain->width);
    for (const auto& tile : grid.tiles) {
        const auto& same = repeat.tiles[tile.tile_id];
        CHECK(tile.tile_id == tile.row * grid.columns + tile.col);
        CHECK(exact(tile.max_x, same.max_x) && exact(tile.max_y, same.max_y));
        CHECK(exact(tile.halo_max_x, same.halo_max_x) && exact(tile.halo_max_y, same.halo_max_y));
        CHECK(tile.include_max_x == (tile.col + 1 == grid.columns));
        CHECK(tile.include_max_y == (tile.row + 1 == grid.rows));
        if (!tile.include_max_x)
            CHECK(exact(tile.max_x, grid.tiles[tile.tile_id + 1].core.x));
        if (!tile.include_max_y)
            CHECK(exact(tile.max_y, grid.tiles[tile.tile_id + grid.columns].core.y));
        for (const double x : {tile.core.x, tile.max_x, std::nextafter(tile.max_x, -inf), std::nextafter(tile.max_x, inf)}) {
            for (const double y : {tile.core.y, tile.max_y, std::nextafter(tile.max_y, -inf), std::nextafter(tile.max_y, inf)})
                check_owner(grid, {x, y});
        }
    }
    CHECK(grid.owner_tile({grid.domain_max_x, grid.domain_max_y}) == grid.tiles.back().tile_id);
    CHECK(!grid.owner_tile({std::nextafter(grid.domain_max_x, inf), grid.domain_max_y}));
    CHECK(!grid.owner_tile({std::numeric_limits<double>::quiet_NaN(), grid.domain.y}));

    // The sum of a rounded extent and its origin does not recover this seam.
    const auto coarse = plan_spatial_tiles({-2.716, -1, 400, 2}, tiles(65.3, 1));
    const auto& before = coarse.tiles[1];
    const auto split = before.max_x;
    CHECK(before.core.x + before.core.width > split);
    CHECK(coarse.owner_tile({split, -.5}) == 2);
    CHECK(coarse.owner_tile({std::nextafter(split, -inf), -.5}) == 1);
    check_owner(coarse, {split, -.5});

    // Sub-ULP split increments coalesce while preserving every stored point.
    const auto rounded = plan_spatial_tiles({1e16, 0, 8, 2}, tiles(.5, 1));
    CHECK(rounded.columns == 4);
    for (const auto& tile : rounded.tiles) {
        CHECK(tile.max_x > tile.core.x);
        check_owner(rounded, {tile.core.x, tile.core.y});
        check_owner(rounded, {tile.max_x, tile.max_y});
    }

    for (const auto domain : {Rect{4, 5, 0, 1000}, Rect{4, 5, 1000, 0}, Rect{4, 5, 0, 0}}) {
        const auto one = plan_spatial_tiles(domain, tiles(.1, .1));
        CHECK(one.rows == 1 && one.columns == 1 && one.tiles.front().include_max_x && one.tiles.front().include_max_y);
        CHECK(one.owner_tile({one.domain_max_x, one.domain_max_y}) == 0);
        check_owner(one, {one.domain_max_x, one.domain_max_y});
        check_owner(one, {std::nextafter(one.domain_max_x, inf), one.domain_max_y});
    }

    rejects<std::invalid_argument>([] { plan_spatial_tiles({0, 0, -1, 2}); }, "bounds");
    for (const auto value : {0., -1., inf, std::numeric_limits<double>::quiet_NaN()}) {
        auto invalid = tiles(value, 1);
        rejects<std::invalid_argument>([&] { invalid.validate(); }, "size");
        invalid = tiles(1, value);
        rejects<std::invalid_argument>([&] { invalid.validate(); }, "size");
        if (value != 0) {
            invalid = tiles(1, 1);
            invalid.halo_x = value;
            rejects<std::invalid_argument>([&] { invalid.validate(); }, "halo");
            invalid.halo_x = 0;
            invalid.halo_y = value;
            rejects<std::invalid_argument>([&] { invalid.validate(); }, "halo");
        }
    }
    options = tiles(1, 1);
    options.domain = Rect{1, 2, 3, inf};
    rejects<std::invalid_argument>([&] { options.validate(); }, "bounds");
    options.domain.reset();
    for (const auto limit : {0u, 1000001u}) {
        options.max_tiles = limit;
        rejects<std::invalid_argument>([&] { options.validate(); }, "max_tiles");
    }
    options.max_tiles = 9;
    CHECK(plan_spatial_tiles({0, 0, 3, 3}, options).tiles.size() == 9);
    --options.max_tiles;
    rejects<std::length_error>([&] { plan_spatial_tiles({0, 0, 3, 3}, options); }, "max_tiles");
    for (const auto limit : {64 * kib - 1, kib * kib * kib + 1}) {
        options.tile_work_bytes = limit;
        rejects<std::invalid_argument>([&] { options.validate(); }, "64 KiB..1 GiB");
    }
}

template<class Row>
void same_source(const Row& a, const Row& b) {
    CHECK(a.source_id == b.source_id && a.source_revision == b.source_revision);
    CHECK(a.source_kind == b.source_kind && a.source_nucleus == b.source_nucleus);
    CHECK(exact(a.source_centroid, b.source_centroid));
}

void compare_distances(const TiledSpatialDistanceResult& actual, const SpatialDistanceResult& baseline,
    const SpatialTileOptions& options) {
    CHECK(actual.input_sha256 == baseline.input_sha256() && actual.equivalent_result_sha256 == baseline.sha256());
    CHECK(actual.sha256.size() == 64 && actual.rows.size() == baseline.rows().size() && actual.elapsed_ms >= 0);
    std::size_t matched = 0;
    for (std::size_t i = 0; i < actual.rows.size(); ++i) {
        const auto& a = actual.rows[i];
        const auto& b = baseline.rows()[i];
        same_source(a, b);
        CHECK(a.target_id == b.target_id && a.target_revision == b.target_revision && a.target_kind == b.target_kind);
        CHECK(a.target_nucleus == b.target_nucleus && a.distance.has_value() == b.distance.has_value());
        CHECK(a.target_centroid.has_value() == b.target_centroid.has_value());
        if (a.target_centroid) CHECK(exact(*a.target_centroid, *b.target_centroid));
        if (a.distance) {
            CHECK(exact(*a.distance, *b.distance));
            ++matched;
        }
    }
    std::size_t sources = 0, matches = 0, nonempty = 0, peak = 0;
    std::uint64_t certified = 0, fallback = 0, tests = 0;
    CHECK(actual.tiles.size() == actual.grid.tiles.size());
    for (const auto& tile : actual.tiles) {
        sources += tile.source_count;
        matches += tile.matched_count;
        nonempty += tile.source_count != 0;
        peak = std::max(peak, tile.tile_work_bytes);
        certified += tile.certified_halo_queries;
        fallback += tile.fallback_queries;
        tests += tile.distance_tests;
        CHECK(tile.certified_halo_queries + tile.fallback_queries == tile.source_count);
        CHECK(tile.min_distance.has_value() == (tile.matched_count != 0));
        CHECK(tile.max_distance.has_value() == tile.min_distance.has_value());
        CHECK(tile.mean_distance.has_value() == tile.min_distance.has_value());
    }
    CHECK(sources == actual.total_sources && sources == actual.rows.size());
    CHECK(matches == matched && matches == actual.matched_sources && nonempty == actual.non_empty_tiles);
    CHECK(certified == actual.certified_halo_queries && fallback == actual.fallback_queries && tests == actual.distance_tests);
    CHECK(peak == actual.peak_tile_work_bytes && peak <= options.tile_work_bytes);
}

void centroid() {
    auto server = std::make_shared<MetadataOnlyServer>();
    Document doc(server);
    doc.set_calibration(2, .5);
    const auto low = target(doc, {7, 8});
    const auto high = target(doc, {9, 8});
    const auto on_outer = cell(doc, {8, 8});
    const auto coincident = cell(doc, {16, 8});
    const auto other = target(doc, {16, 8});
    const auto nuclear = doc.add_cell(Roi::rectangle({16, 0, 8, 8}), Roi::rectangle({16, 1, 2, 2}));
    const auto body_point = target(doc, {20, 4});
    const std::vector<std::uint64_t> sources{nuclear, coincident, on_outer};
    const std::vector<std::uint64_t> targets{body_point, coincident, high, low, other, nuclear};
    SpatialDistanceOptions parameters;
    parameters.units = SpatialDistanceUnits::Micrometres;
    for (const bool exclude : {false, true}) {
        parameters.exclude_self = exclude;
        for (const bool prefer_nucleus : {false, true}) {
            parameters.prefer_nucleus = prefer_nucleus;
            const SpatialDistanceRequest request(doc, sources, targets, parameters);
            const auto baseline = measure_spatial_distances(request);
            CHECK(baseline->rows().front().target_id == low && baseline->rows().front().distance == 2);
            CHECK(baseline->rows()[1].target_id == (exclude ? other : coincident));
            CHECK(baseline->rows()[2].source_nucleus == prefer_nucleus);
            if (exclude && !prefer_nucleus) CHECK(baseline->rows()[2].target_id == body_point);
            std::string previous;
            for (auto options : {tiles(8, 8), tiles(5.3, 3.1, 2), tiles(4, 5, 20)}) {
                options.domain = Rect{8, 0, 16, 16};
                const auto tiled = aggregate_tiled_distances(request, options);
                CHECK(tiled.algorithm == "qpx.tiled-centroid-nearest/1");
                compare_distances(tiled, *baseline, options);
                CHECK(tiled.sha256 != previous);
                previous = tiled.sha256;
                if (options.halo_x == 0) CHECK(tiled.fallback_queries > 0);
                if (options.halo_x == 20) CHECK(tiled.certified_halo_queries == sources.size());
            }
            compare_distances(aggregate_tiled_distances(request), *baseline, {});
        }
    }
    const SpatialDistanceRequest empty(doc, sources, {}, parameters);
    const auto no_targets = aggregate_tiled_distances(empty);
    compare_distances(no_targets, *measure_spatial_distances(empty), {});
    CHECK(no_targets.matched_sources == 0 && no_targets.fallback_queries == sources.size() && no_targets.distance_tests == 0);

    auto outside = tiles(8, 8);
    outside.domain = Rect{9, 0, 15, 16};
    rejects<std::invalid_argument>([&] { aggregate_tiled_distances(empty, outside); }, "omits a source");
    CHECK(server->reads == 0);
}

void signed_distances() {
    auto server = std::make_shared<MetadataOnlyServer>();
    Document doc(server);
    doc.set_calibration(2, .5);
    const auto low = doc.add_rectangle({0, 0, 4, 16});
    const auto right = doc.add_rectangle({12, 0, 4, 16});
    const auto overlap = doc.add_rectangle({14, 4, 8, 8});
    const auto distant = doc.add_rectangle({3000, 3000, 60, 60});
    const auto tie = cell(doc, {8, 8});
    const auto edge = cell(doc, {16, 8});
    const auto inside = cell(doc, {15, 8});
    std::vector<std::uint64_t> cells{inside, tie, edge};
    std::vector<std::uint64_t> regions{distant, overlap, low, right};
    SpatialDistanceOptions parameters;
    parameters.metric = SpatialDistanceMetric::SignedBoundary;
    parameters.units = SpatialDistanceUnits::Micrometres;
    {
        auto seam = tiles(8, 8);
        seam.domain = Rect{8, 0, 32, 32};
        const SpatialDistanceRequest request(doc, cells, regions, parameters);
        const auto whole = measure_spatial_distances(request);
        const auto tiled = aggregate_tiled_distances(request, seam);
        compare_distances(tiled, *whole, seam);
        CHECK(tiled.fallback_queries > 0 && tiled.distance_tests < whole->distance_tests());
        CHECK(tiled.rows[0].target_id == low && tiled.rows[0].distance == 8);
        CHECK(tiled.rows[1].distance && exact(*tiled.rows[1].distance, 0.));
        CHECK(tiled.rows[2].distance == -2);
    }
    if (has_geos()) {
        const auto hole = doc.add_roi(Roi::polygon({{24, 0}, {40, 0}, {40, 20}, {24, 20}},
            {{{28, 4}, {36, 4}, {36, 12}, {28, 12}}}));
        const auto multi = doc.add_roi(Roi::multipolygon({
            PolygonPart({{28, 24}, {35, 24}, {35, 32}, {28, 32}}),
            PolygonPart({{40, 24}, {44, 24}, {44, 32}, {40, 32}})}));
        const auto diagonal = doc.add_roi(Roi::polygon({{8, 16}, {24, 32}, {8, 32}}));
        const auto curve = doc.add_roi(Roi::ellipse({43, 4, 8, 10}));
        cells.insert(cells.end(), {cell(doc, {28, 8}), cell(doc, {32, 8}), cell(doc, {40, 32}),
            cell(doc, {16, 24}), cell(doc, {16, 24 + 1e-10}), cell(doc, {47, 9})});
        regions.insert(regions.end(), {curve, multi, diagonal, hole});
        parameters.polygonize_curves = true;
    }
    const SpatialDistanceRequest request(doc, cells, regions, parameters);
    const auto whole = measure_spatial_distances(request);
    for (auto options : {tiles(8, 8), tiles(13.7, 5.3, .125), tiles(512, 512, 16)}) {
        options.domain = Rect{8, 0, 48, 32};
        const auto tiled = aggregate_tiled_distances(request, options);
        CHECK(tiled.algorithm == "qpx.tiled-signed-boundary-nearest/1");
        compare_distances(tiled, *whole, options);
        if (options.halo_x == 16) CHECK(tiled.certified_halo_queries > 0);
    }
    const SpatialDistanceRequest empty(doc, cells, {}, parameters);
    compare_distances(aggregate_tiled_distances(empty), *measure_spatial_distances(empty), {});
    CHECK(server->reads == 0);
}

void compare_neighborhoods(const TiledSpatialNeighborhoodResult& actual, const SpatialNeighborhoodResult& baseline,
    const SpatialTileOptions& options) {
    CHECK(actual.input_sha256 == baseline.input_sha256() && actual.equivalent_result_sha256 == baseline.sha256());
    CHECK(actual.sha256.size() == 64 && actual.rows.size() == baseline.rows().size());
    for (std::size_t i = 0; i < actual.rows.size(); ++i) {
        same_source(actual.rows[i], baseline.rows()[i]);
        CHECK(actual.rows[i].count == baseline.rows()[i].count);
    }
    std::uint64_t counts = 0, tests = 0;
    std::size_t sources = 0, nonempty = 0, peak = 0;
    CHECK(actual.tiles.size() == actual.grid.tiles.size());
    for (const auto& tile : actual.tiles) {
        counts += tile.total_neighbors;
        tests += tile.distance_tests;
        sources += tile.source_count;
        nonempty += tile.source_count != 0;
        peak = std::max(peak, tile.tile_work_bytes);
        CHECK(tile.min_neighbors.has_value() == (tile.source_count != 0));
        CHECK(tile.max_neighbors.has_value() == tile.min_neighbors.has_value());
        CHECK(tile.mean_neighbors.has_value() == tile.min_neighbors.has_value());
    }
    CHECK(counts == actual.total_neighbors && tests == actual.distance_tests);
    CHECK(sources == actual.rows.size() && sources == actual.total_sources && nonempty == actual.non_empty_tiles);
    CHECK(actual.mean_neighbors == static_cast<double>(counts) / static_cast<double>(sources));
    CHECK(actual.peak_tile_work_bytes == peak && peak <= options.tile_work_bytes);
}

void neighborhoods() {
    auto server = std::make_shared<MetadataOnlyServer>();
    Document doc(server);
    doc.set_calibration(.5, 2);
    const auto a = cell(doc, {8, 8});
    const auto b = cell(doc, {32, 32});
    const std::vector<std::uint64_t> sources{b, a};
    const std::vector<std::uint64_t> targets{target(doc, {18, 8}), target(doc, {8, 10.5}),
        target(doc, {14, 10}), target(doc, {std::nextafter(18., inf), 8}),
        target(doc, {8, std::nextafter(10.5, inf)}), target(doc, {8, 8}),
        target(doc, {34, 32}), a};
    SpatialNeighborhoodOptions parameters;
    parameters.units = SpatialDistanceUnits::Micrometres;
    parameters.radius = 5;
    for (const bool exclude : {true, false}) {
        parameters.exclude_self = exclude;
        for (const auto* selection : {&targets, static_cast<const std::vector<std::uint64_t>*>(nullptr)}) {
            const SpatialNeighborhoodRequest request(doc, sources,
                selection ? *selection : std::vector<std::uint64_t>{}, parameters);
            const auto baseline = measure_spatial_neighborhoods(request);
            CHECK(baseline->rows()[0].count == (selection ? (exclude ? 4u : 5u) : 0u));
            CHECK(baseline->rows()[1].count == (selection ? 1u : 0u));
            for (auto options : {tiles(8, 8), tiles(5.3, 19.1, 2), tiles(17, 17, 20)}) {
                options.domain = Rect{0, 0, 32, 32};
                const auto tiled = aggregate_tiled_neighborhoods(request, options);
                CHECK(tiled.algorithm == "qpx.tiled-centroid-radius-count/1");
                CHECK(tiled.grid.halo_x >= std::nextafter(10., inf) && tiled.grid.halo_y >= std::nextafter(2.5, inf));
                compare_neighborhoods(tiled, *baseline, options);
            }
        }
    }

    // Rounding in calibrated subnormal units admits a target beyond radius/scale.
    const auto tiny = std::numeric_limits<double>::denorm_min();
    doc.set_calibration(tiny, 1);
    parameters.radius = tiny;
    const auto p = target(doc, {0, 0});
    const auto q = target(doc, {1.25, 0});
    const SpatialNeighborhoodRequest subnormal(doc, {p}, {q}, parameters);
    const auto baseline = measure_spatial_neighborhoods(subnormal);
    CHECK(baseline->rows()[0].count == 1);
    auto narrow = tiles(.0625, .0625);
    narrow.domain = Rect{0, 0, .0625, .0625};
    compare_neighborhoods(aggregate_tiled_neighborhoods(subnormal, narrow), *baseline, narrow);
    narrow.domain = Rect{1, 0, 1, 1};
    rejects<std::invalid_argument>([&] { aggregate_tiled_neighborhoods(subnormal, narrow); }, "omits a source");
    CHECK(server->reads == 0);
}

void compare_density(const TiledSpatialDensityResult& actual, const SpatialDensityResult& baseline,
    const SpatialTileOptions& options) {
    CHECK(actual.input_sha256 == baseline.input_sha256() && actual.sha256.size() == 64);
    CHECK(actual.algorithm == "qpx.tiled-roi-tissue-density/1" && actual.geometry_policy == baseline.geometry_policy());
    CHECK(actual.rows.size() == baseline.rows().size() && actual.peak_tile_work_bytes <= options.tile_work_bytes);
    std::size_t used_tiles = 0, previous_tile = actual.grid.tiles.size();
    std::uint64_t previous_window = 0, operations = 0, membership = 0, total = 0;
    for (const auto& item : actual.contributions) {
        CHECK(item.tile_id < actual.grid.tiles.size());
        if (item.tile_id != previous_tile) {
            CHECK(previous_tile == actual.grid.tiles.size() || previous_tile < item.tile_id);
            previous_window = 0;
            previous_tile = item.tile_id;
            ++used_tiles;
        }
        CHECK(previous_window < item.window_id);
        CHECK(item.tile_work_bytes <= actual.peak_tile_work_bytes);
        CHECK(item.row == item.tile_id / actual.grid.columns && item.col == item.tile_id % actual.grid.columns);
        CHECK(item.density_per_mm2.has_value() == (item.area_mm2 > 0));
        if (item.density_per_mm2) near(*item.density_per_mm2, static_cast<double>(item.count) / item.area_mm2);
        previous_window = item.window_id;
        operations += item.geometry_operations;
        membership += item.membership_tests;
    }
    CHECK(used_tiles == actual.non_empty_tiles && operations <= actual.geometry_operations && membership <= actual.membership_tests);

    double pixels = 0, mm2 = 0;
    for (std::size_t i = 0; i < actual.rows.size(); ++i) {
        const auto& row = actual.rows[i];
        const auto& whole = baseline.rows()[i];
        CHECK(row.window_id == whole.window_id && row.window_revision == whole.window_revision && row.count == whole.count);
        CHECK(row.density_per_mm2.has_value() == whole.density_per_mm2.has_value());
        near(row.area_pixels, whole.area_pixels);
        near(row.area_mm2, whole.area_mm2);
        if (row.density_per_mm2) near(*row.density_per_mm2, *whole.density_per_mm2);
        double tile_pixels = 0, tile_mm2 = 0;
        std::uint64_t count = 0;
        std::size_t contributions = 0;
        for (const auto& item : actual.contributions) {
            if (item.window_id != row.window_id) continue;
            ++contributions;
            tile_pixels += item.area_pixels;
            tile_mm2 += item.area_mm2;
            count += item.count;
        }
        CHECK(count == row.count && contributions == row.contributing_tiles);
        near(tile_pixels, row.area_pixels);
        near(tile_mm2, row.area_mm2);
        pixels += row.area_pixels;
        mm2 += row.area_mm2;
        total += row.count;
    }
    CHECK(total == actual.total_count);
    near(actual.total_area_pixels, pixels);
    near(actual.total_area_mm2, mm2);
}

void density() {
    if (!has_geos()) return;
    auto server = std::make_shared<MetadataOnlyServer>();
    Document doc(server);
    doc.set_calibration(.625, 2);
    auto translated = [&](Roi roi) { return doc.add_roi(roi.translated(16, 16)); };
    const auto window = translated(Roi::rectangle({0, 0, 32, 32}));
    const auto triangle = translated(Roi::polygon({{0, 0}, {24, 12}, {2, 30}}));
    const auto empty = translated(Roi::rectangle({60, 60, 2, 2}));
    const auto base = translated(Roi::polygon({{0, 0}, {24, 0}, {24, 24}, {0, 24}},
        {{{8, 8}, {12, 8}, {12, 12}, {8, 12}}}));
    const auto extension = translated(Roi::rectangle({16, 0, 16, 12}));
    const auto multipart = translated(Roi::multipolygon({
        PolygonPart({{28, 18}, {30, 18}, {30, 20}, {28, 20}}),
        PolygonPart({{36, 0}, {38, 0}, {38, 2}, {36, 2}})}));
    const auto strip = translated(Roi::rectangle({16, 2, 2, 20}));
    const auto strip2 = translated(Roi::rectangle({6, 14, 4, 2}));
    const std::vector<std::uint64_t> tissue{multipart, extension, base};
    const std::vector<std::uint64_t> exclusions{strip2, strip};
    std::vector<std::uint64_t> cells;
    for (const auto p : {Point{0, 0}, {8, 8}, {10, 10}, {12, 10}, {16, 8}, {18, 8}, {17, 8}, {18.5, 8},
        {16, 0}, {24, 24}, {32, 8}, {31, 12}, {28, 18}, {29, 19}, {30, 20}, {32, 16}, {8, 14}, {6, 15},
        {8, 16}, {9, 17}, {33, 8}, {36, 1}})
        cells.push_back(cell(doc, {p.x + 16, p.y + 16}));
    cells.push_back(cell(doc, {4095, 4095}));
    const std::vector<std::uint64_t> windows{empty, triangle, window};
    const SpatialDensityRequest request(doc, windows, tissue, exclusions, cells);
    const auto whole = measure_spatial_density(request);
    CHECK(whole->rows()[0].count == 12 && whole->rows()[0].area_pixels == 612);
    CHECK(!whole->rows()[2].footprint);
    for (auto options : {tiles(8, 8), tiles(4.15, 7.6, .125), tiles(13, 11, 5)}) {
        options.domain = Rect{16, 16, 64, 64};
        const auto tiled = aggregate_tiled_density(request, options);
        CHECK(tiled.grid.halo_x >= 1 && tiled.grid.halo_y >= 1);
        compare_density(tiled, *whole, options);
        CHECK(tiled.rows.front().contributing_tiles > 1);
    }
    const auto default_grid = aggregate_tiled_density(request);
    CHECK(default_grid.grid.domain_max_x == 4096 && default_grid.grid.domain_max_y == 4096);
    compare_density(default_grid, *whole, {});
    const SpatialDensityRequest no_cells(doc, windows, tissue, exclusions, {});
    auto small = tiles(8, 8);
    small.domain = Rect{16, 16, 64, 64};
    const auto vacant = aggregate_tiled_density(no_cells, small);
    compare_density(vacant, *measure_spatial_density(no_cells), small);
    CHECK(vacant.membership_tests == 0 && vacant.total_count == 0 && vacant.rows.front().density_per_mm2 == 0);

    // The custom domain crops contributions and keeps its closed upper edge.
    small.domain = Rect{16, 16, 8, 8};
    const auto crop = doc.add_rectangle(*small.domain);
    const auto cropped = aggregate_tiled_density(SpatialDensityRequest(doc, {window}, tissue, exclusions, cells), small);
    const auto clipped = measure_spatial_density(SpatialDensityRequest(doc, {crop}, tissue, exclusions, cells));
    CHECK(cropped.rows[0].count == clipped->rows()[0].count && cropped.rows[0].count == 2);
    near(cropped.rows[0].area_pixels, clipped->rows()[0].area_pixels);
    small.domain = Rect{16, 16, 0, 24};
    const auto line = aggregate_tiled_density(SpatialDensityRequest(doc, {window}, tissue, exclusions, cells), small);
    CHECK(line.rows[0].count == 1 && line.rows[0].area_pixels == 0 && !line.rows[0].density_per_mm2);
    CHECK(server->reads == 0);
}

void density_sliver() {
    if (!has_geos()) return;
    auto server = std::make_shared<MetadataOnlyServer>();
    Document doc(server);
    doc.set_calibration(.625, 2);
    const auto window = doc.add_rectangle({90, 90, 850, 850});
    const auto tissue = doc.add_roi(Roi::polygon(
        {{100, 100}, {900, 860}, {900, 860 + 2e-8}, {100, 100 + 2e-8}}));
    const auto on_edge = cell(doc, {500, 480});
    const SpatialDensityRequest request(doc, {window}, {tissue}, {}, {on_edge});
    const auto whole = measure_spatial_density(request);
    CHECK(whole->rows()[0].count == 1 && whole->rows()[0].area_pixels > 0);
    const auto options = tiles(137.5, 117.25);
    compare_density(aggregate_tiled_density(request, options), *whole, options);
    CHECK(server->reads == 0);
}

void budgets() {
    auto server = std::make_shared<MetadataOnlyServer>();
    Document doc(server);
    doc.set_calibration(1, 2);
    const auto source = cell(doc, {5, 5});
    const auto b = cell(doc, {6, 6});
    const auto a = cell(doc, {4, 4});
    const auto window = doc.add_rectangle({0, 0, 20, 20});
    const std::vector<std::uint64_t> sources{source};
    const std::vector<std::uint64_t> targets{a, b};
    auto options = tiles(10, 10, 10);
    options.domain = Rect{0, 0, 10, 10};
    SpatialDistanceOptions distance;
    std::atomic<bool> cancel{true};
    const SpatialDistanceRequest centroid_request(doc, sources, targets, distance);
    rejects<std::runtime_error>([&] { aggregate_tiled_distances(centroid_request, options, &cancel); }, "cancelled");
    distance.max_distance_tests = 2;
    CHECK(aggregate_tiled_distances(SpatialDistanceRequest(doc, sources, targets, distance), options).distance_tests == 2);
    --distance.max_distance_tests;
    rejects<std::length_error>([&] {
        aggregate_tiled_distances(SpatialDistanceRequest(doc, sources, targets, distance), options);
    }, "distance-test budget");

    distance.max_distance_tests = 4;
    distance.metric = SpatialDistanceMetric::SignedBoundary;
    const SpatialDistanceRequest boundary_request(doc, sources, {window}, distance);
    CHECK(aggregate_tiled_distances(boundary_request, options).distance_tests == 4);
    rejects<std::runtime_error>([&] { aggregate_tiled_distances(boundary_request, options, &cancel); }, "cancelled");
    --distance.max_distance_tests;
    rejects<std::length_error>([&] {
        aggregate_tiled_distances(SpatialDistanceRequest(doc, sources, {window}, distance), options);
    }, "segment-test budget");

    SpatialNeighborhoodOptions neighborhood;
    neighborhood.radius = 10;
    neighborhood.max_distance_tests = 2;
    const SpatialNeighborhoodRequest radius_request(doc, sources, targets, neighborhood);
    CHECK(aggregate_tiled_neighborhoods(radius_request, options).distance_tests == 2);
    rejects<std::runtime_error>([&] { aggregate_tiled_neighborhoods(radius_request, options, &cancel); }, "cancelled");
    --neighborhood.max_distance_tests;
    rejects<std::length_error>([&] {
        aggregate_tiled_neighborhoods(SpatialNeighborhoodRequest(doc, sources, targets, neighborhood), options);
    }, "distance-test budget");

    auto too_many = options;
    too_many.tile_width = 1;
    too_many.max_tiles = 9;
    rejects<std::length_error>([&] { aggregate_tiled_distances(centroid_request, too_many); }, "max_tiles");

    auto heavy_plan = tiles(1, 1);
    heavy_plan.domain = Rect{0, 0, 200, 200};
    distance = {};
    distance.work_bytes = 1024 * kib;
    const SpatialDistanceRequest small_distance(doc, sources, targets, distance);
    CHECK(small_distance.required_work_bytes() < distance.work_bytes);
    rejects<std::length_error>([&] { aggregate_tiled_distances(small_distance, heavy_plan); }, "request work budget");
    neighborhood.work_bytes = 1024 * kib;
    const SpatialNeighborhoodRequest small_radius(doc, sources, targets, neighborhood);
    CHECK(small_radius.required_work_bytes() < neighborhood.work_bytes);
    rejects<std::length_error>([&] { aggregate_tiled_neighborhoods(small_radius, heavy_plan); }, "request work budget");

    if (has_geos()) {
        SpatialDensityOptions density_options;
        density_options.max_geometry_vertices = 64;
        density_options.work_bytes = 1024 * kib;
        density_options.max_membership_tests = 2;
        density_options.max_geometry_operations = 3;
        auto density_request = [&] {
            return SpatialDensityRequest(doc, {window}, {window}, {}, targets, density_options);
        };
        const auto density_exact = aggregate_tiled_density(density_request(), options);
        CHECK(density_exact.membership_tests == 2 && density_exact.geometry_operations == 3);
        rejects<std::runtime_error>([&] { aggregate_tiled_density(density_request(), options, &cancel); }, "cancelled");
        rejects<std::length_error>([&] { aggregate_tiled_density(density_request(), heavy_plan); }, "request work budget");
        --density_options.max_membership_tests;
        rejects<std::length_error>([&] { aggregate_tiled_density(density_request(), options); }, "membership budget");
        ++density_options.max_membership_tests;
        --density_options.max_geometry_operations;
        rejects<std::length_error>([&] { aggregate_tiled_density(density_request(), options); }, "geometry operation budget");

        const auto holes = doc.add_roi(Roi::polygon({{1, 1}, {19, 1}, {19, 19}, {1, 19}},
            {{{3, 3}, {5, 3}, {5, 5}, {3, 5}}, {{12, 12}, {14, 12}, {14, 14}, {12, 14}}}));
        const auto other = doc.add_rectangle({0, 0, 21, 21});
        density_options.max_geometry_operations = 100;
        density_options.max_geometry_vertices = 20;
        const SpatialDensityRequest tight_vertices(doc, {window, other}, {holes}, {}, {}, density_options);
        rejects<std::length_error>([&] { aggregate_tiled_density(tight_vertices, options); }, "retained vertex budget");
    }
    CHECK(server->reads == 0);
}

void scale() {
    auto server = std::make_shared<MetadataOnlyServer>();
    Document doc(server);
    doc.set_calibration(.35, .82);
    std::vector<ObjectEdit> edits;
    edits.reserve(10000);
    std::uint32_t random = 0x3a9b571fu;
    auto offset = [&] {
        random = random * 1664525u + 1013904223u;
        return static_cast<int>((random >> 16) % 1001u) - 500;
    };
    for (std::size_t i = 0; i < 10000; ++i) {
        const double x = (i % 2 ? 3072. : 1024.) + offset();
        const double y = (i % 4 < 2 ? 1024. : 3072.) + offset();
        edits.push_back(ObjectEdit::create_geometry(cell_body(i % 100 == 0 ? Point{1024, 1024} : Point{x, y}),
            "Cell", 0, "", ObjectKind::Cell));
    }
    auto cells = doc.execute(edits, "Synthetic tiled cohort");
    CHECK(cells.size() == 10000);
    std::reverse(cells.begin(), cells.end());
    std::vector<std::uint64_t> annotations, exclusions;
    for (int r = 0; r < 2; ++r) {
        for (int c = 0; c < 2; ++c) {
            const double x = 544. + c * 2048., y = 544. + r * 2048.;
            if (has_geos()) {
                annotations.push_back(doc.add_roi(Roi::polygon(
                    {{x, y}, {x + 960, y}, {x + 950, y + 960}, {x, y + 960}},
                    {{{x + 470, y + 470}, {x + 490, y + 470}, {x + 490, y + 490}, {x + 470, y + 490}}})));
                exclusions.push_back(doc.add_rectangle({x + 456, y + 200, 24, 100}));
            } else {
                annotations.push_back(doc.add_rectangle({x, y, 960, 960}));
            }
            annotations.push_back(doc.add_rectangle({x + 350, y + 580, 650, 410}));
        }
    }

    auto options = tiles(256, 256);
    options.domain = Rect{0, 0, 4096, 4096};
    options.tile_work_bytes = 128 * kib;
    auto tight = tiles(4096, 4096);
    tight.domain = options.domain;
    tight.tile_work_bytes = 64 * kib;

    SpatialDistanceOptions distance;
    distance.units = SpatialDistanceUnits::Micrometres;
    const SpatialDistanceRequest nearest(doc, cells, cells, distance);
    const auto tiled_distance = aggregate_tiled_distances(nearest, options);
    compare_distances(tiled_distance, *measure_spatial_distances(nearest), options);
    CHECK(tiled_distance.sha256 == aggregate_tiled_distances(nearest, options).sha256);
    CHECK(tiled_distance.certified_halo_queries && tiled_distance.fallback_queries);
    rejects<std::length_error>([&] { aggregate_tiled_distances(nearest, tight); }, "tile work budget");

    distance.metric = SpatialDistanceMetric::SignedBoundary;
    const SpatialDistanceRequest boundary(doc, cells, annotations, distance);
    const auto whole_boundary = measure_spatial_distances(boundary);
    const auto tiled_boundary = aggregate_tiled_distances(boundary, options);
    compare_distances(tiled_boundary, *whole_boundary, options);
    CHECK(tiled_boundary.distance_tests < whole_boundary->distance_tests());
    CHECK(tiled_boundary.sha256 == aggregate_tiled_distances(boundary, options).sha256);

    SpatialNeighborhoodOptions counts;
    counts.units = SpatialDistanceUnits::Micrometres;
    counts.radius = 14;
    const SpatialNeighborhoodRequest neighborhood(doc, cells, cells, counts);
    const auto tiled_counts = aggregate_tiled_neighborhoods(neighborhood, options);
    compare_neighborhoods(tiled_counts, *measure_spatial_neighborhoods(neighborhood), options);
    CHECK(tiled_counts.sha256 == aggregate_tiled_neighborhoods(neighborhood, options).sha256);
    rejects<std::length_error>([&] { aggregate_tiled_neighborhoods(neighborhood, tight); }, "tile work budget");

    if (has_geos()) {
        const auto slide = doc.add_rectangle(*options.domain);
        const auto cross = doc.add_rectangle({1024, 512, 2048, 3072});
        const SpatialDensityRequest density_request(doc, {cross, slide}, annotations, exclusions, cells);
        const auto tiled_density = aggregate_tiled_density(density_request, options);
        compare_density(tiled_density, *measure_spatial_density(density_request), options);
        CHECK(tiled_density.sha256 == aggregate_tiled_density(density_request, options).sha256);
        CHECK(tiled_density.total_count > 9000);
        rejects<std::length_error>([&] { aggregate_tiled_density(density_request, tight); }, "tile work budget");
    }
    CHECK(server->reads == 0);
    std::cout << "O03 10000-cell workload matched whole-ROI measurements and digest checks\n";
}
} // namespace

int main() {
    try {
        static_assert(sizeof(SpatialDistanceOptions) == 32, "legacy spatial request ABI");
        tile_plan();
        centroid();
        signed_distances();
        neighborhoods();
        density();
        density_sliver();
        budgets();
        scale();
        std::cout << "O03 ownership, exact distance/radius equivalence, density, budgets and zero pixel reads passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

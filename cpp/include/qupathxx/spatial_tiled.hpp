#pragma once

#include "qupathxx/spatial_density.hpp"
#include "qupathxx/spatial_neighborhood.hpp"

namespace qpx {

struct SpatialTileOptions {
    double tile_width = 512.0, tile_height = 512.0;
    double halo_x = 0.0, halo_y = 0.0;
    std::optional<Rect> domain;
    std::size_t max_tiles = 65536;
    std::size_t tile_work_bytes = 32u * 1024 * 1024;
    void validate() const;
};

struct SpatialTileSpec {
    std::size_t tile_id = 0, row = 0, col = 0;
    Rect core{};
    double max_x = 0, max_y = 0;
    bool include_max_x = false, include_max_y = false;
    Rect halo{};
    double halo_max_x = 0, halo_max_y = 0;
    bool owns(Point) const noexcept;
    bool halo_contains(Point) const noexcept;
};

struct SpatialTileGrid {
    Rect domain{};
    double domain_max_x = 0, domain_max_y = 0;
    std::size_t rows = 0, columns = 0;
    double tile_width = 0, tile_height = 0, halo_x = 0, halo_y = 0;
    std::vector<SpatialTileSpec> tiles;
    std::optional<std::size_t> owner_tile(Point) const noexcept;
};

// An explicit options.domain overrides the supplied default domain. Adjacent
// cores share the stored split coordinate, with only the final edge closed.
SpatialTileGrid plan_spatial_tiles(Rect domain, const SpatialTileOptions& = {});

struct SpatialTileDistanceSummary {
    std::size_t tile_id = 0, row = 0, col = 0;
    Rect core{}, halo{};
    std::size_t source_count = 0, matched_count = 0, halo_target_count = 0;
    std::uint64_t certified_halo_queries = 0, fallback_queries = 0, distance_tests = 0;
    std::size_t tile_work_bytes = 0;
    std::optional<double> min_distance, max_distance, mean_distance;
};

struct TiledSpatialDistanceResult {
    SpatialTileGrid grid;
    std::vector<SpatialDistanceRow> rows;
    std::vector<SpatialTileDistanceSummary> tiles;
    std::size_t total_sources = 0, matched_sources = 0, non_empty_tiles = 0;
    std::uint64_t certified_halo_queries = 0, fallback_queries = 0, distance_tests = 0;
    std::size_t peak_tile_work_bytes = 0;
    double elapsed_ms = 0;
    std::string algorithm, input_sha256, sha256, equivalent_result_sha256;
};

TiledSpatialDistanceResult aggregate_tiled_distances(const SpatialDistanceRequest&,
    const SpatialTileOptions& = {}, const std::atomic<bool>* cancelled = nullptr);

struct SpatialTileNeighborhoodSummary {
    std::size_t tile_id = 0, row = 0, col = 0;
    Rect core{}, halo{};
    std::size_t source_count = 0, halo_target_count = 0;
    std::uint64_t total_neighbors = 0, distance_tests = 0;
    std::size_t tile_work_bytes = 0;
    std::optional<std::uint64_t> min_neighbors, max_neighbors;
    std::optional<double> mean_neighbors;
};

struct TiledSpatialNeighborhoodResult {
    SpatialTileGrid grid;
    std::vector<SpatialNeighborhoodRow> rows;
    std::vector<SpatialTileNeighborhoodSummary> tiles;
    std::size_t total_sources = 0, non_empty_tiles = 0;
    std::uint64_t total_neighbors = 0, distance_tests = 0;
    double mean_neighbors = 0;
    std::size_t peak_tile_work_bytes = 0;
    double elapsed_ms = 0;
    std::string algorithm, input_sha256, sha256, equivalent_result_sha256;
};

TiledSpatialNeighborhoodResult aggregate_tiled_neighborhoods(const SpatialNeighborhoodRequest&,
    const SpatialTileOptions& = {}, const std::atomic<bool>* cancelled = nullptr);

struct SpatialTileDensityContribution {
    std::size_t tile_id = 0, row = 0, col = 0;
    std::uint64_t window_id = 0, count = 0;
    double area_pixels = 0, area_mm2 = 0;
    std::optional<double> density_per_mm2;
    std::uint64_t membership_tests = 0, geometry_operations = 0;
    std::size_t tile_work_bytes = 0;
};

struct TiledSpatialDensityRow {
    std::uint64_t window_id = 0, window_revision = 0, count = 0;
    double area_pixels = 0, area_mm2 = 0;
    std::optional<double> density_per_mm2;
    std::size_t contributing_tiles = 0;
};

struct TiledSpatialDensityResult {
    SpatialTileGrid grid;
    std::vector<TiledSpatialDensityRow> rows;
    std::vector<SpatialTileDensityContribution> contributions;
    std::uint64_t total_count = 0;
    std::size_t non_empty_tiles = 0;
    std::uint64_t membership_tests = 0, geometry_operations = 0;
    double total_area_pixels = 0, total_area_mm2 = 0;
    std::size_t peak_tile_work_bytes = 0;
    double elapsed_ms = 0;
    std::string algorithm = "qpx.tiled-roi-tissue-density/1";
    std::string geometry_policy = "qpx.polygon512-closed-exclusion/1";
    std::string input_sha256, sha256;
};

TiledSpatialDensityResult aggregate_tiled_density(const SpatialDensityRequest&,
    const SpatialTileOptions& = {}, const std::atomic<bool>* cancelled = nullptr);

} // namespace qpx

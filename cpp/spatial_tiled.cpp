#include "qupathxx/spatial_tiled.hpp"

#include "boundary_metric.hpp"
#include "qupathxx/spatial_index.hpp"
#include "sha256.hpp"
#include "spatial_snapshot.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string_view>

namespace qpx {

struct SpatialTiledKernel {
    static const auto& boundary_snapshot(const SpatialDistanceRequest& request) {
        return static_cast<const SpatialDistanceRequest::Data::Boundary&>(*request.data_);
    }
};

namespace {
using Clock = std::chrono::steady_clock;
constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr double largest = std::numeric_limits<double>::max();
constexpr std::size_t scratch_bytes = 8192;

void checkpoint(const std::atomic<bool>* cancelled) {
    if (cancelled && cancelled->load(std::memory_order_relaxed))
        throw std::runtime_error("tiled spatial analysis cancelled");
}

double elapsed_ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

class WorkBudget {
public:
    explicit WorkBudget(std::size_t limit) : limit_(limit) {}
    void check(std::size_t bytes) const {
        if (bytes > limit_ - retained_)
            throw std::length_error("tiled spatial request work budget exceeded");
    }
    void add(std::size_t bytes) {
        check(bytes);
        retained_ += bytes;
    }
    void release(std::size_t bytes) { retained_ -= bytes; }

private:
    std::size_t limit_, retained_ = 0;
};

template<class T>
void reserve_work(std::vector<T>& values, std::size_t count, WorkBudget& work) {
    work.check(count * sizeof(T));
    values.reserve(count);
    work.add(values.capacity() * sizeof(T));
}

class TileBudget {
public:
    TileBudget(const SpatialTileOptions& options, const WorkBudget& work)
        : limit_(options.tile_work_bytes), work_(work) {}

    void observe(std::size_t payload) {
        if (payload > limit_ - scratch_bytes)
            throw std::length_error("spatial tile work budget exceeded");
        const auto bytes = payload + scratch_bytes;
        work_.check(bytes);
        peak_ = std::max(peak_, bytes);
    }
    std::size_t peak() const { return peak_; }

private:
    std::size_t limit_, peak_ = 0;
    const WorkBudget& work_;
};

// Rect is the presentation extent. All classification and clipping use the
// represented endpoints, including those lost by subtracting and re-adding.
struct Box {
    double x0 = infinity, y0 = infinity, x1 = -infinity, y1 = -infinity;

    void include(Point p) {
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
    }
    void include(const Box& b) {
        include(Point{b.x0, b.y0});
        include(Point{b.x1, b.y1});
    }
    Rect rect() const { return {x0, y0, x1 - x0, y1 - y0}; }
    bool contains(Point p) const { return x0 <= p.x && p.x <= x1 && y0 <= p.y && p.y <= y1; }
    bool covers(const Box& b) const { return contains({b.x0, b.y0}) && contains({b.x1, b.y1}); }
    bool intersects(const Box& b) const {
        return x0 <= b.x1 && b.x0 <= x1 && y0 <= b.y1 && b.y0 <= y1;
    }
};

Box rect_box(Rect r) { return {r.x, r.y, r.x + r.width, r.y + r.height}; }
Box core_box(const SpatialTileSpec& t) { return {t.core.x, t.core.y, t.max_x, t.max_y}; }
Box halo_box(const SpatialTileSpec& t) { return {t.halo.x, t.halo.y, t.halo_max_x, t.halo_max_y}; }

std::size_t split_count(double first, double last, double step, std::size_t limit) {
    auto split = [&](std::size_t i) { return std::fma(static_cast<double>(i), step, first); };
    if (split(limit) < last) throw std::length_error("spatial grid exceeds max_tiles");
    std::size_t lo = 1, hi = limit;
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        if (split(mid) < last) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

void split_edges(std::vector<double>& edges, double first, double last, double step, std::size_t count,
    const std::atomic<bool>* cancelled) {
    edges.push_back(first);
    for (std::size_t i = 1; i < count; ++i) {
        checkpoint(cancelled);
        const auto edge = std::fma(static_cast<double>(i), step, first);
        if (edge > edges.back()) edges.push_back(edge);
    }
    edges.push_back(last);
}

double halo_edge(double edge, double offset, double direction) {
    if (offset == 0) return edge;
    const auto expanded = std::nextafter(edge + direction * offset, direction * infinity);
    return std::clamp(expanded, -largest, largest);
}

SpatialTileGrid make_grid(Box domain, const SpatialTileOptions& options, WorkBudget* work,
    const std::atomic<bool>* cancelled, const Box* coverage = nullptr) {
    const auto extent = domain.rect();
    if (!std::isfinite(extent.width) || !std::isfinite(extent.height))
        throw std::overflow_error("spatial tile domain extent exceeds finite range");
    const bool degenerate = extent.width == 0 || extent.height == 0;
    const auto nx = degenerate ? 1 : split_count(domain.x0, domain.x1, options.tile_width, options.max_tiles);
    const auto ny = degenerate ? 1 : split_count(domain.y0, domain.y1, options.tile_height, options.max_tiles);
    if (work) work->check((nx + ny + 2) * sizeof(double));
    std::vector<double> x_edges, y_edges;
    x_edges.reserve(nx + 1);
    y_edges.reserve(ny + 1);
    const auto edge_bytes = (x_edges.capacity() + y_edges.capacity()) * sizeof(double);
    if (work) work->add(edge_bytes);
    split_edges(x_edges, domain.x0, domain.x1, options.tile_width, nx, cancelled);
    split_edges(y_edges, domain.y0, domain.y1, options.tile_height, ny, cancelled);

    SpatialTileGrid grid;
    grid.domain = options.domain.value_or(extent);
    grid.domain_max_x = domain.x1;
    grid.domain_max_y = domain.y1;
    grid.rows = y_edges.size() - 1;
    grid.columns = x_edges.size() - 1;
    grid.tile_width = options.tile_width;
    grid.tile_height = options.tile_height;
    grid.halo_x = options.halo_x;
    grid.halo_y = options.halo_y;
    if (grid.rows > options.max_tiles / grid.columns)
        throw std::length_error("spatial grid exceeds max_tiles");
    const auto tiles = grid.rows * grid.columns;
    if (work) reserve_work(grid.tiles, tiles, *work);
    else grid.tiles.reserve(tiles);
    for (std::size_t r = 0; r < grid.rows; ++r) {
        for (std::size_t c = 0; c < grid.columns; ++c) {
            checkpoint(cancelled);
            const Box core{x_edges[c], y_edges[r], x_edges[c + 1], y_edges[r + 1]};
            Box halo{halo_edge(core.x0, grid.halo_x, -1), halo_edge(core.y0, grid.halo_y, -1),
                     halo_edge(core.x1, grid.halo_x, 1), halo_edge(core.y1, grid.halo_y, 1)};
            // An extreme radius can overflow a pixel extent. Clip that axis
            // to the actual data coverage while keeping every eligible point.
            if (coverage && !std::isfinite(halo.x1 - halo.x0)) {
                halo.x0 = std::max(halo.x0, coverage->x0);
                halo.x1 = std::min(halo.x1, coverage->x1);
            }
            if (coverage && !std::isfinite(halo.y1 - halo.y0)) {
                halo.y0 = std::max(halo.y0, coverage->y0);
                halo.y1 = std::min(halo.y1, coverage->y1);
            }
            const auto halo_rect = halo.rect();
            if (!std::isfinite(halo_rect.width) || !std::isfinite(halo_rect.height))
                throw std::overflow_error("spatial tile halo extent exceeds finite range");
            grid.tiles.push_back({grid.tiles.size(), r, c, core.rect(), core.x1, core.y1,
                c + 1 == grid.columns, r + 1 == grid.rows, halo_rect, halo.x1, halo.y1});
        }
    }
    if (work) work->release(edge_bytes);
    return grid;
}

struct OwnedPoint {
    std::size_t tile, index;
};
using OwnedPoints = std::vector<OwnedPoint>;
using OwnedIterator = OwnedPoints::const_iterator;

template<class Object>
OwnedPoints assign_owners(const SpatialTileGrid& grid, std::size_t count, Object object, bool require_all,
    WorkBudget& work, const std::atomic<bool>* cancelled) {
    OwnedPoints owned;
    reserve_work(owned, count, work);
    for (std::size_t i = 0; i < count; ++i) {
        checkpoint(cancelled);
        const auto tile = grid.owner_tile(object(i).centroid);
        if (tile) owned.push_back({*tile, i});
        else if (require_all) throw std::invalid_argument("spatial tile domain omits a source");
    }
    std::sort(owned.begin(), owned.end(), [](const auto& a, const auto& b) {
        return a.tile == b.tile ? a.index < b.index : a.tile < b.tile;
    });
    checkpoint(cancelled);
    return owned;
}

OwnedIterator tile_end(OwnedIterator first, OwnedIterator last, std::size_t tile) {
    while (first != last && first->tile == tile) ++first;
    return first;
}

template<class Request>
Box centroid_extent(const Request& request, bool include_targets, const std::atomic<bool>* cancelled) {
    Box extent;
    for (std::size_t i = 0; i < request.source_count(); ++i) {
        checkpoint(cancelled);
        extent.include(request.source_object(i).centroid);
    }
    if (include_targets) {
        for (std::size_t i = 0; i < request.target_count(); ++i) {
            checkpoint(cancelled);
            extent.include(request.target_object(i).centroid);
        }
    }
    return extent;
}

SpatialEntry point_entry(std::uint64_t id, Point p) { return {id, {p.x, p.y, 0, 0}}; }

template<class Fill, class Admit>
SpatialIndex make_index(std::size_t count, Fill fill, Admit admit, const std::atomic<bool>* cancelled) {
    admit(SpatialIndex::estimated_bytes(count));
    std::vector<SpatialEntry> entries;
    entries.reserve(count);
    admit(SpatialIndex::estimated_bytes(count) + (entries.capacity() - count) * sizeof(SpatialEntry));
    fill(entries);
    SpatialIndex index(std::move(entries));
    checkpoint(cancelled);
    admit(index.payload_bytes());
    return index;
}

// Select the narrower of the two sorted axis ranges. This avoids a whole
// target scan for every local point index without building a global tree.
template<class Request>
class PointTargets {
public:
    PointTargets(const Request& request, WorkBudget& work, const std::atomic<bool>* cancelled)
        : request_(request), cancelled_(cancelled) {
        sort_axis(by_x_, work, x);
        sort_axis(by_y_, work, y);
    }

    SpatialIndex local(const SpatialTileSpec& tile, TileBudget& budget) const {
        const auto box = halo_box(tile);
        const auto xs = range(by_x_, box.x0, box.x1, x);
        const auto ys = range(by_y_, box.y0, box.y1, y);
        const auto candidates = xs.second - xs.first <= ys.second - ys.first ? xs : ys;
        auto visit = [&](auto accept) {
            for (auto it = candidates.first; it != candidates.second; ++it) {
                checkpoint(cancelled_);
                const auto& target = request_.target_object(*it);
                if (tile.halo_contains(target.centroid)) accept(target);
            }
        };
        std::size_t count = 0;
        visit([&](const auto&) { ++count; });
        return make_index(count, [&](auto& entries) {
            visit([&](const auto& target) { entries.push_back(point_entry(target.id, target.centroid)); });
        }, [&](std::size_t bytes) { budget.observe(bytes); }, cancelled_);
    }

private:
    using Indices = std::vector<std::size_t>;
    const Request& request_;
    const std::atomic<bool>* cancelled_;
    Indices by_x_, by_y_;

    static double x(Point p) { return p.x; }
    static double y(Point p) { return p.y; }

    template<class Coordinate>
    void sort_axis(Indices& order, WorkBudget& work, Coordinate coordinate) {
        reserve_work(order, request_.target_count(), work);
        order.resize(request_.target_count());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            return coordinate(request_.target_object(a).centroid) < coordinate(request_.target_object(b).centroid);
        });
        checkpoint(cancelled_);
    }

    template<class Coordinate>
    auto range(const Indices& order, double lo, double hi, Coordinate coordinate) const {
        const auto first = std::lower_bound(order.begin(), order.end(), lo, [&](std::size_t i, double value) {
            return coordinate(request_.target_object(i).centroid) < value;
        });
        const auto last = std::upper_bound(first, order.end(), hi, [&](double value, std::size_t i) {
            return value < coordinate(request_.target_object(i).centroid);
        });
        return std::make_pair(first, last);
    }
};

class CompensatedSum {
public:
    void add(double value) {
        const auto next = sum_ + value;
        correction_ += std::abs(sum_) >= std::abs(value) ? (sum_ - next) + value : (value - next) + sum_;
        sum_ = next;
    }
    double value() const { return sum_ + correction_; }

private:
    double sum_ = 0, correction_ = 0;
};

void hash_text(Sha256& hash, std::string_view value) {
    hash.integer(value.size());
    hash.update(value.data(), value.size());
}

void hash_real(Sha256& hash, double value) {
    std::uint64_t bits;
    static_assert(sizeof(value) == sizeof(bits));
    std::memcpy(&bits, &value, sizeof(bits));
    hash.integer(bits);
}

void hash_box(Sha256& hash, const Box& box) {
    for (const auto coord : {box.x0, box.y0, box.x1, box.y1}) hash_real(hash, coord);
}

template<class Result>
void hash_plan(Sha256& hash, const Result& result, const std::atomic<bool>* cancelled) {
    hash_text(hash, result.algorithm);
    hash_text(hash, result.input_sha256);
    const auto& grid = result.grid;
    hash_box(hash, {grid.domain.x, grid.domain.y, grid.domain_max_x, grid.domain_max_y});
    for (const auto size : {grid.tile_width, grid.tile_height, grid.halo_x, grid.halo_y}) hash_real(hash, size);
    hash.integer(grid.rows);
    hash.integer(grid.columns);
    for (const auto& tile : grid.tiles) {
        checkpoint(cancelled);
        hash_box(hash, core_box(tile));
        hash_box(hash, halo_box(tile));
    }
}

template<class Summary>
void set_tile(Summary& summary, const SpatialTileSpec& tile) {
    summary.tile_id = tile.tile_id;
    summary.row = tile.row;
    summary.col = tile.col;
}

template<class Result>
void init_rows_and_tiles(Result& result, std::size_t sources, WorkBudget& work) {
    result.total_sources = sources;
    reserve_work(result.rows, sources, work);
    reserve_work(result.tiles, result.grid.tiles.size(), work);
    result.rows.resize(sources);
    result.tiles.resize(result.grid.tiles.size());
}

std::optional<std::uint64_t> excluded_id(const SpatialDistanceOptions& options, std::uint64_t source) {
    return options.exclude_self ? std::optional<std::uint64_t>(source) : std::nullopt;
}

template<class Row>
void set_source(Row& row, const SpatialObjectSnapshot& source) {
    row.source_id = source.id;
    row.source_revision = source.revision;
    row.source_centroid = source.centroid;
    row.source_kind = source.kind;
    row.source_nucleus = source.nucleus;
}

void set_target(SpatialDistanceRow& row, const SpatialDistanceRequest& request, const SpatialNeighbor& nearest) {
    std::size_t lo = 0, hi = request.target_count();
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        if (request.target_object(mid).id < nearest.id) lo = mid + 1;
        else hi = mid;
    }
    if (lo == request.target_count() || request.target_object(lo).id != nearest.id)
        throw std::logic_error("tiled spatial index returned an uncaptured target");
    const auto& target = request.target_object(lo);
    row.target_id = target.id;
    row.target_revision = target.revision;
    row.target_centroid = target.centroid;
    row.target_kind = target.kind;
    row.target_nucleus = target.nucleus;
    row.distance = nearest.distance;
}

Box ring_box(const std::vector<Ring>& rings, const std::atomic<bool>* cancelled) {
    Box box;
    for (const auto& ring : rings) {
        for (Point p : ring) {
            checkpoint(cancelled);
            box.include(p);
        }
    }
    return box;
}

double axis_distance(double hi, double lo, double scale) {
    const auto delta = hi - lo;
    return std::isfinite(delta) ? delta * scale : hi * scale - lo * scale;
}

double halo_margin(Point p, const SpatialTileSpec& t, double sx, double sy) {
    const auto margin = std::min({axis_distance(p.x, t.halo.x, sx), axis_distance(t.halo_max_x, p.x, sx),
                                 axis_distance(p.y, t.halo.y, sy), axis_distance(t.halo_max_y, p.y, sy)});
    // Leave room for rounded subtraction/scaling at the coordinate extrema,
    // including the index's scale-first branch when a subtraction overflows.
    return std::min(margin, largest) * (1 - 8 * std::numeric_limits<double>::epsilon());
}

double boundary_guard(const Box& extent, double sx, double sy) {
    const auto pixels = extent.rect();
    const auto span = std::max(pixels.width * sx, pixels.height * sy);
    if (!std::isfinite(pixels.width) || !std::isfinite(pixels.height) || span > largest / 8)
        return infinity;
    // The boundary kernel divides a segment component by its length, then
    // multiplies by a clamped projection. Allow for roundoff in those steps
    // as well as in the initial scaled coordinates and final subtraction.
    return span * (32 * std::numeric_limits<double>::epsilon()) +
        32 * std::numeric_limits<double>::denorm_min();
}

double boundary_lower_bound(Point p, const Box& box, double sx, double sy, double guard) {
    if (!std::isfinite(guard)) return 0;
    const auto dx = p.x < box.x0 ? axis_distance(box.x0, p.x, sx) :
                    p.x > box.x1 ? axis_distance(p.x, box.x1, sx) : 0.;
    const auto dy = p.y < box.y0 ? axis_distance(box.y0, p.y, sy) :
                    p.y > box.y1 ? axis_distance(p.y, box.y1, sy) : 0.;
    return std::max(0., std::nextafter(std::max(dx, dy) - guard, 0.));
}

double radius_halo(double radius, double scale) {
    const auto next_radius = std::nextafter(radius, infinity);
    // Expanding before division protects subnormal calibrated distances,
    // where a rounded-in axis distance can differ by a large relative error.
    auto pixels = (std::isfinite(next_radius) ? next_radius : radius) / scale;
    for (int i = 0; i < 4; ++i) pixels = std::nextafter(pixels, infinity);
    return pixels;
}

} // namespace

void SpatialTileOptions::validate() const {
    if (!std::isfinite(tile_width) || tile_width <= 0 || !std::isfinite(tile_height) || tile_height <= 0)
        throw std::invalid_argument("spatial tile sizes must be positive and finite");
    if (!std::isfinite(halo_x) || halo_x < 0 || !std::isfinite(halo_y) || halo_y < 0)
        throw std::invalid_argument("spatial tile halos must be nonnegative and finite");
    if (domain) validate_query_bounds(*domain);
    if (max_tiles == 0 || max_tiles > 1000000)
        throw std::invalid_argument("spatial max_tiles must be in 1..1000000");
    constexpr std::size_t kib = 1024;
    if (tile_work_bytes < 64 * kib || tile_work_bytes > kib * kib * kib)
        throw std::invalid_argument("spatial tile work budget must be in 64 KiB..1 GiB");
}

bool SpatialTileSpec::owns(Point p) const noexcept {
    return p.x >= core.x && (p.x < max_x || (include_max_x && p.x == max_x)) &&
           p.y >= core.y && (p.y < max_y || (include_max_y && p.y == max_y));
}

bool SpatialTileSpec::halo_contains(Point p) const noexcept { return halo_box(*this).contains(p); }

std::optional<std::size_t> SpatialTileGrid::owner_tile(Point p) const noexcept {
    if (tiles.empty() || !(p.x >= domain.x && p.x <= domain_max_x && p.y >= domain.y && p.y <= domain_max_y))
        return std::nullopt;
    // Find the first interval whose upper edge still owns the coordinate.
    // Search the actual splits instead of rounding a quotient at the seam.
    auto find = [&](double coord, std::size_t count, std::size_t stride, auto edge) {
        std::size_t lo = 0, hi = count - 1;
        while (lo < hi) {
            const auto mid = lo + (hi - lo) / 2;
            if (coord < edge(tiles[mid * stride])) hi = mid;
            else lo = mid + 1;
        }
        return lo;
    };
    const auto col = find(p.x, columns, 1, [](const auto& tile) { return tile.max_x; });
    const auto row = find(p.y, rows, columns, [](const auto& tile) { return tile.max_y; });
    return row * columns + col;
}

SpatialTileGrid plan_spatial_tiles(Rect domain, const SpatialTileOptions& options) {
    options.validate();
    domain = options.domain.value_or(domain);
    validate_query_bounds(domain);
    auto grid = make_grid(rect_box(domain), options, nullptr, nullptr);
    grid.domain = domain;
    return grid;
}

TiledSpatialDistanceResult aggregate_tiled_distances(const SpatialDistanceRequest& request,
    const SpatialTileOptions& options, const std::atomic<bool>* cancelled) {
    const auto started = Clock::now();
    options.validate();
    checkpoint(cancelled);
    const auto parameters = request.options();
    const auto sx = request.x_scale(), sy = request.y_scale();
    const auto* boundary = parameters.metric == SpatialDistanceMetric::SignedBoundary
        ? &SpatialTiledKernel::boundary_snapshot(request) : nullptr;
    TiledSpatialDistanceResult result;
    result.algorithm = boundary ? "qpx.tiled-signed-boundary-nearest/1" : "qpx.tiled-centroid-nearest/1";
    result.input_sha256 = request.input_sha256();
    WorkBudget work(parameters.work_bytes);
    work.add(request.snapshot_bytes() + sizeof(result) + scratch_bytes);

    auto extent = centroid_extent(request, !boundary && !options.domain, cancelled);
    const auto source_domain = options.domain ? rect_box(*options.domain) : extent;
    if (options.domain && !source_domain.covers(extent))
        throw std::invalid_argument("spatial tile domain omits a source");
    std::vector<Box> boxes;
    if (boundary) {
        reserve_work(boxes, request.target_count(), work);
        for (const auto& rings : boundary->rings) {
            const auto box = ring_box(rings, cancelled);
            extent.include(box);
            boxes.push_back(box);
        }
    }
    const auto guard = boundary ? boundary_guard(extent, sx, sy) : 0.;
    result.grid = make_grid(options.domain ? source_domain : extent, options, &work, cancelled);
    init_rows_and_tiles(result, request.source_count(), work);
    const auto owned = assign_owners(result.grid, request.source_count(),
        [&](std::size_t i) -> const auto& { return request.source_object(i); }, true, work, cancelled);
    std::optional<PointTargets<SpatialDistanceRequest>> point_targets;
    if (!boundary) point_targets.emplace(request, work, cancelled);

    std::optional<SpatialIndex> full_index;
    auto remaining = parameters.max_distance_tests;
    auto first = owned.begin();
    for (const auto& tile : result.grid.tiles) {
        checkpoint(cancelled);
        auto& summary = result.tiles[tile.tile_id];
        set_tile(summary, tile);
        summary.core = tile.core;
        summary.halo = tile.halo;
        const auto last = tile_end(first, owned.end(), tile.tile_id);
        if (first == last) continue;
        ++result.non_empty_tiles;
        summary.source_count = static_cast<std::size_t>(last - first);
        TileBudget budget(options, work);
        const auto tests_before = remaining;
        std::vector<std::size_t> halo_targets;
        std::optional<SpatialIndex> local_index;
        if (boundary) {
            const auto box = halo_box(tile);
            auto visit = [&](auto accept) {
                for (std::size_t i = 0; i < boxes.size(); ++i) {
                    checkpoint(cancelled);
                    if (box.intersects(boxes[i])) accept(i);
                }
            };
            std::size_t count = 0;
            visit([&](std::size_t) { ++count; });
            budget.observe(count * sizeof(std::size_t));
            halo_targets.reserve(count);
            budget.observe(halo_targets.capacity() * sizeof(std::size_t));
            visit([&](std::size_t i) { halo_targets.push_back(i); });
            summary.halo_target_count = count;
        } else {
            local_index.emplace(point_targets->local(tile, budget));
            summary.halo_target_count = local_index->size();
        }

        for (auto it = first; it != last; ++it) {
            checkpoint(cancelled);
            const auto& source = request.source_object(it->index);
            auto& row = result.rows[it->index];
            set_source(row, source);
            const auto point = source.centroid;
            const auto margin = halo_margin(point, tile, sx, sy);
            std::optional<SpatialNeighbor> best;
            if (boundary) {
                auto evaluate = [&](std::size_t i) {
                    const auto id = request.target_object(i).id;
                    const auto distance = detail::signed_boundary_distance(boundary->geometry[i], boundary->rings[i],
                        point, sx, sy, remaining, cancelled);
                    if (!best || std::abs(distance) < std::abs(best->distance) ||
                        (std::abs(distance) == std::abs(best->distance) && id < best->id))
                        best = SpatialNeighbor{id, distance};
                };
                for (const auto i : halo_targets) evaluate(i);
                if (best && margin > guard && std::abs(best->distance) < std::nextafter(margin - guard, 0.)) {
                    ++summary.certified_halo_queries;
                } else {
                    ++summary.fallback_queries;
                    auto halo_it = halo_targets.begin();
                    for (std::size_t i = 0; i < boxes.size(); ++i) {
                        checkpoint(cancelled);
                        if (halo_it != halo_targets.end() && i == *halo_it) {
                            ++halo_it;
                            continue;
                        }
                        if (!best || boundary_lower_bound(point, boxes[i], sx, sy, guard) <= std::abs(best->distance))
                            evaluate(i);
                    }
                }
            } else {
                const auto exclude = excluded_id(parameters, source.id);
                try {
                    best = local_index->nearest_point(point, sx, sy, exclude, cancelled, &remaining);
                } catch (const std::overflow_error&) {
                    // All local distances can overflow even with a finite
                    // nearest target outside the halo. Let the full query decide.
                }
                if (best && best->distance < margin) {
                    ++summary.certified_halo_queries;
                } else {
                    ++summary.fallback_queries;
                    if (!full_index) {
                        full_index.emplace(make_index(request.target_count(), [&](auto& entries) {
                            for (std::size_t i = 0; i < request.target_count(); ++i) {
                                checkpoint(cancelled);
                                const auto& target = request.target_object(i);
                                entries.push_back(point_entry(target.id, target.centroid));
                            }
                        }, [&](std::size_t bytes) { work.check(bytes + budget.peak()); }, cancelled));
                        work.add(full_index->payload_bytes());
                    }
                    best = full_index->nearest_point(point, sx, sy, exclude, cancelled, &remaining);
                }
            }
            if (best) {
                set_target(row, request, *best);
                ++summary.matched_count;
                summary.min_distance = summary.min_distance ? std::min(*summary.min_distance, best->distance) : best->distance;
                summary.max_distance = summary.max_distance ? std::max(*summary.max_distance, best->distance) : best->distance;
            }
        }
        if (summary.matched_count) {
            const auto count = static_cast<double>(summary.matched_count);
            const auto magnitude = std::max(std::abs(*summary.min_distance), std::abs(*summary.max_distance));
            int exponent = 0;
            if (magnitude >= largest / count) std::frexp(magnitude, &exponent);
            CompensatedSum sum;
            for (auto it = first; it != last; ++it) {
                checkpoint(cancelled);
                const auto d = result.rows[it->index].distance;
                if (d) sum.add(std::ldexp(*d, -exponent));
            }
            summary.mean_distance = std::ldexp(sum.value() / count, exponent);
        }
        summary.distance_tests = tests_before - remaining;
        summary.tile_work_bytes = budget.peak();
        result.matched_sources += summary.matched_count;
        result.certified_halo_queries += summary.certified_halo_queries;
        result.fallback_queries += summary.fallback_queries;
        result.peak_tile_work_bytes = std::max(result.peak_tile_work_bytes, budget.peak());
        first = last;
    }

    // Match the legacy result encoding exactly, including binary64 distance
    // bits, optional target identity and canonical ascending source order.
    Sha256 equivalent;
    hash_text(equivalent, boundary ? "qpx.signed-boundary-nearest-result/1" : "qpx.centroid-nearest-result/1");
    hash_text(equivalent, result.input_sha256);
    equivalent.integer(result.rows.size());
    for (const auto& row : result.rows) {
        checkpoint(cancelled);
        equivalent.integer(row.source_id);
        equivalent.integer(row.target_id.has_value());
        if (row.target_id) {
            equivalent.integer(*row.target_id);
            hash_real(equivalent, *row.distance);
        }
    }
    result.equivalent_result_sha256 = equivalent.finish();
    Sha256 hash;
    hash_plan(hash, result, cancelled);
    hash_text(hash, result.equivalent_result_sha256);
    result.sha256 = hash.finish();
    result.distance_tests = parameters.max_distance_tests - remaining;
    result.elapsed_ms = elapsed_ms(started);
    checkpoint(cancelled);
    return result;
}

TiledSpatialNeighborhoodResult aggregate_tiled_neighborhoods(const SpatialNeighborhoodRequest& request,
    const SpatialTileOptions& options, const std::atomic<bool>* cancelled) {
    const auto started = Clock::now();
    options.validate();
    checkpoint(cancelled);
    const auto parameters = request.options();
    const auto sx = request.x_scale(), sy = request.y_scale();
    auto effective = options;
    effective.halo_x = std::max(options.halo_x, radius_halo(parameters.radius, sx));
    effective.halo_y = std::max(options.halo_y, radius_halo(parameters.radius, sy));
    const auto sources = centroid_extent(request, false, cancelled);
    const auto domain = options.domain ? rect_box(*options.domain) : centroid_extent(request, true, cancelled);
    if (options.domain && !domain.covers(sources))
        throw std::invalid_argument("spatial tile domain omits a source");
    auto coverage = domain;
    if (options.domain) {
        for (std::size_t i = 0; i < request.target_count(); ++i) {
            checkpoint(cancelled);
            coverage.include(request.target_object(i).centroid);
        }
    }
    TiledSpatialNeighborhoodResult result;
    result.algorithm = "qpx.tiled-centroid-radius-count/1";
    result.input_sha256 = request.input_sha256();
    WorkBudget work(parameters.work_bytes);
    work.add(request.snapshot_bytes() + sizeof(result) + scratch_bytes);
    result.grid = make_grid(domain, effective, &work, cancelled, &coverage);
    init_rows_and_tiles(result, request.source_count(), work);
    const auto owned = assign_owners(result.grid, request.source_count(),
        [&](std::size_t i) -> const auto& { return request.source_object(i); }, true, work, cancelled);
    const PointTargets<SpatialNeighborhoodRequest> targets(request, work, cancelled);

    auto remaining = parameters.max_distance_tests;
    auto first = owned.begin();
    for (const auto& tile : result.grid.tiles) {
        checkpoint(cancelled);
        auto& summary = result.tiles[tile.tile_id];
        set_tile(summary, tile);
        summary.core = tile.core;
        summary.halo = tile.halo;
        const auto last = tile_end(first, owned.end(), tile.tile_id);
        if (first == last) continue;
        ++result.non_empty_tiles;
        summary.source_count = static_cast<std::size_t>(last - first);
        const auto tests_before = remaining;
        TileBudget budget(effective, work);
        const auto index = targets.local(tile, budget);
        summary.halo_target_count = index.size();
        for (; first != last; ++first) {
            checkpoint(cancelled);
            const auto& source = request.source_object(first->index);
            auto& row = result.rows[first->index];
            set_source(row, source);
            row.count = index.count_points_within(source.centroid, parameters.radius, sx, sy,
                excluded_id(parameters, source.id), cancelled, &remaining);
            summary.total_neighbors += row.count;
            summary.min_neighbors = summary.min_neighbors ? std::min(*summary.min_neighbors, row.count) : row.count;
            summary.max_neighbors = summary.max_neighbors ? std::max(*summary.max_neighbors, row.count) : row.count;
        }
        summary.mean_neighbors = static_cast<double>(summary.total_neighbors) / static_cast<double>(summary.source_count);
        summary.distance_tests = tests_before - remaining;
        summary.tile_work_bytes = budget.peak();
        result.total_neighbors += summary.total_neighbors;
        result.peak_tile_work_bytes = std::max(result.peak_tile_work_bytes, budget.peak());
    }
    result.mean_neighbors = static_cast<double>(result.total_neighbors) / static_cast<double>(result.total_sources);
    result.distance_tests = parameters.max_distance_tests - remaining;

    Sha256 equivalent;
    hash_text(equivalent, "qpx.centroid-radius-count-result/1");
    hash_text(equivalent, result.input_sha256);
    equivalent.integer(result.rows.size());
    for (const auto& row : result.rows) {
        checkpoint(cancelled);
        equivalent.integer(row.source_id);
        equivalent.integer(row.count);
    }
    result.equivalent_result_sha256 = equivalent.finish();
    Sha256 hash;
    hash_plan(hash, result, cancelled);
    hash_text(hash, result.equivalent_result_sha256);
    result.sha256 = hash.finish();
    result.elapsed_ms = elapsed_ms(started);
    checkpoint(cancelled);
    return result;
}

namespace {
Box intersection(const Box& a, const Box& b) {
    return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)};
}

Rect covering_rect(const Box& box) {
    auto rect = box.rect();
    if (rect.x + rect.width < box.x1) rect.width = std::nextafter(rect.width, infinity);
    if (rect.y + rect.height < box.y1) rect.height = std::nextafter(rect.height, infinity);
    return rect;
}

Roi box_roi(const Box& box) {
    const auto rect = box.rect();
    if (rect.x + rect.width == box.x1 && rect.y + rect.height == box.y1)
        return Roi::rectangle(rect);
    return Roi::polygon({{box.x0, box.y0}, {box.x1, box.y0}, {box.x1, box.y1}, {box.x0, box.y1}});
}

std::size_t vertex_count(const Roi& roi) {
    if (roi.kind() == RoiKind::Rectangle) return 4;
    std::size_t count = 0;
    for (const auto& ring : roi.paths()) count += ring.size();
    return count;
}

// The same polygonization, operation order and vertex budgets as the
// whole-window kernel apply before distributing any area or memberships.
class DensityGeometry {
public:
    DensityGeometry(const SpatialDensityOptions& options, TiledSpatialDensityResult& result,
        const std::atomic<bool>* cancelled) : options_(options), result_(result), cancelled_(cancelled) {}

    std::optional<Roi> apply(const Roi& a, const Roi& b, BooleanOp op) const {
        checkpoint(cancelled_);
        if (result_.geometry_operations == options_.max_geometry_operations)
            throw std::length_error("density geometry operation budget exceeded");
        ++result_.geometry_operations;
        auto result = a.boolean_operation(b, op);
        checkpoint(cancelled_);
        if (result) checked_vertices(*result);
        return result;
    }

    template<class Object>
    std::optional<Roi> unite(std::size_t count, Object object) const {
        std::optional<Roi> result;
        for (std::size_t i = 0; i < count; ++i) {
            checkpoint(cancelled_);
            auto polygon = object(i).geometry.as_polygon();
            checked_vertices(polygon);
            if (result) result = apply(*result, polygon, BooleanOp::Union);
            else result = std::move(polygon);
        }
        return result;
    }

    bool contains(const Roi& roi, Point point) const {
        checkpoint(cancelled_);
        if (result_.membership_tests == options_.max_membership_tests)
            throw std::length_error("density membership budget exceeded");
        ++result_.membership_tests;
        return roi.contains(point);
    }

    std::size_t checked_vertices(const Roi& roi) const {
        const auto count = vertex_count(roi);
        if (count > options_.max_geometry_vertices)
            throw std::length_error("density output vertex budget exceeded");
        return count;
    }

private:
    const SpatialDensityOptions& options_;
    TiledSpatialDensityResult& result_;
    const std::atomic<bool>* cancelled_;
};

struct DensityFootprint {
    std::size_t window_index;
    Roi roi;
    Box box;
    Rect query;
};

struct DensityArea {
    CompensatedSum pixels;
    double scale = 1;
};

double density_area_scale(const DensityFootprint& footprint, const Box& domain, double partitioned,
    const DensityGeometry& geometry) {
    double reference = footprint.roi.area();
    if (!domain.covers(footprint.box)) {
        const auto clip = intersection(domain, footprint.box);
        if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1) return 1;
        const auto clipped = geometry.apply(footprint.roi, box_roi(clip), BooleanOp::Intersection);
        reference = clipped ? clipped->area() : 0.;
    }
    const auto difference = std::abs(reference - partitioned);
    if (difference <= 1e-13 * reference) return 1;

    // GEOS represents even seam intersections in binary64. On narrow
    // diagonal pieces a subpixel vertex rounding error can be significant
    // relative to area. Preserve the measured proportions while conserving
    // the native footprint area within a coordinate-roundoff allowance.
    const auto& box = footprint.box;
    const auto coord = std::max({std::abs(box.x0), std::abs(box.y0), std::abs(box.x1), std::abs(box.y1)});
    const auto allowance = 64 * std::numeric_limits<double>::epsilon() * coord * footprint.roi.perimeter();
    if (difference > allowance || reference == 0 || partitioned == 0)
        throw std::overflow_error("tiled density could not conserve the footprint area");
    return reference / partitioned;
}

double physical_area(double pixels, double sx, double sy) {
    int a = 0, x = 0, y = 0;
    const auto mantissa = std::frexp(pixels, &a) * std::frexp(sx, &x) * std::frexp(sy, &y) / 1e6;
    const auto result = std::ldexp(mantissa, a + x + y);
    if (!std::isfinite(result) || result <= 0)
        throw std::overflow_error("density calibrated area is not positive finite");
    return result;
}

template<class Row>
void calibrate_density(Row& row, double sx, double sy) {
    if (row.area_pixels == 0) return;
    row.area_mm2 = physical_area(row.area_pixels, sx, sy);
    row.density_per_mm2 = static_cast<double>(row.count) / row.area_mm2;
    if (!std::isfinite(*row.density_per_mm2)) throw std::overflow_error("density is not finite");
}

void append_contribution(std::vector<SpatialTileDensityContribution>& contributions,
    const SpatialTileDensityContribution& item, WorkBudget& work, std::size_t tile_bytes) {
    if (contributions.size() == contributions.capacity()) {
        const auto old = contributions.capacity();
        const auto count = std::max(std::size_t{1}, 2 * old);
        work.check(count * sizeof(item) + tile_bytes);
        contributions.reserve(count);
        work.release(old * sizeof(item));
        work.add(contributions.capacity() * sizeof(item));
        work.check(tile_bytes);
    }
    contributions.push_back(item);
}

template<class Row>
void hash_density_values(Sha256& hash, const Row& row) {
    hash.integer(row.window_id);
    hash.integer(row.count);
    hash_real(hash, row.area_pixels);
    hash_real(hash, row.area_mm2);
    hash.integer(row.density_per_mm2.has_value());
    if (row.density_per_mm2) hash_real(hash, *row.density_per_mm2);
}
} // namespace

TiledSpatialDensityResult aggregate_tiled_density(const SpatialDensityRequest& request,
    const SpatialTileOptions& options, const std::atomic<bool>* cancelled) {
    const auto started = Clock::now();
    options.validate();
    checkpoint(cancelled);
    const auto parameters = request.options();
    const auto sx = request.x_scale(), sy = request.y_scale();
    auto effective = options;
    effective.halo_x = std::max(1., options.halo_x);
    effective.halo_y = std::max(1., options.halo_y);
    const auto& source = request.provenance()->source;
    const Rect image{0, 0, static_cast<double>(source.width), static_cast<double>(source.height)};
    const auto image_box = rect_box(image);
    const auto domain = rect_box(options.domain.value_or(image));

    TiledSpatialDensityResult result;
    result.input_sha256 = request.input_sha256();
    WorkBudget work(parameters.work_bytes);
    // The native geometry allowance covers GEOS temporaries. Owned vectors
    // and retained ROI payloads are checked separately.
    work.add(request.snapshot_bytes() + sizeof(result) + scratch_bytes + parameters.max_geometry_vertices * 1024);
    result.grid = make_grid(domain, effective, &work, cancelled);
    reserve_work(result.rows, request.window_count(), work);
    result.rows.resize(request.window_count());
    std::vector<DensityArea> areas;
    reserve_work(areas, request.window_count(), work);
    areas.resize(request.window_count());
    const auto owned = assign_owners(result.grid, request.cell_count(),
        [&](std::size_t i) -> const auto& { return request.cell_object(i); }, false, work, cancelled);

    const DensityGeometry geometry(parameters, result, cancelled);
    const auto tissue = geometry.unite(request.tissue_count(), [&](std::size_t i) -> const auto& {
        return request.tissue_object(i);
    });
    const auto excluded = geometry.unite(request.exclusion_count(), [&](std::size_t i) -> const auto& {
        return request.exclusion_object(i);
    });
    const auto bounds = Roi::rectangle(image);
    std::vector<DensityFootprint> footprints;
    reserve_work(footprints, request.window_count(), work);
    std::size_t retained_vertices = 0;
    for (std::size_t i = 0; i < request.window_count(); ++i) {
        checkpoint(cancelled);
        const auto& window = request.window_object(i);
        auto& row = result.rows[i];
        row.window_id = window.id;
        row.window_revision = window.revision;
        auto footprint = geometry.apply(window.geometry.as_polygon(), bounds, BooleanOp::Intersection);
        if (footprint) footprint = geometry.apply(*footprint, *tissue, BooleanOp::Intersection);
        if (footprint && excluded) footprint = geometry.apply(*footprint, *excluded, BooleanOp::Difference);
        if (!footprint) continue;
        const auto count = geometry.checked_vertices(*footprint);
        if (count > parameters.max_geometry_vertices - retained_vertices)
            throw std::length_error("density retained vertex budget exceeded");
        retained_vertices += count;
        work.add(footprint->payload_bytes());
        const auto box = ring_box(footprint->paths(), cancelled);
        auto query = footprint->bounds();
        query.width = std::nextafter(query.width, infinity);
        query.height = std::nextafter(query.height, infinity);
        footprints.push_back({i, std::move(*footprint), box, query});
    }

    const auto windows = make_index(footprints.size(), [&](auto& entries) {
        for (std::size_t i = 0; i < footprints.size(); ++i) {
            checkpoint(cancelled);
            entries.push_back({i, covering_rect(footprints[i].box)});
        }
    }, [&](std::size_t bytes) { work.check(bytes); }, cancelled);
    work.add(windows.payload_bytes());

    auto first = owned.begin();
    for (const auto& tile : result.grid.tiles) {
        checkpoint(cancelled);
        const auto last = tile_end(first, owned.end(), tile.tile_id);
        const auto owned_first = first;
        first = last;
        const auto core = core_box(tile);
        if (!core.intersects(image_box) || footprints.empty()) continue;
        TileBudget budget(effective, work);
        budget.observe(3 * footprints.size() * sizeof(std::uint64_t));
        auto candidates = windows.query(covering_rect(intersection(core, image_box)));
        checkpoint(cancelled);
        if (candidates.empty()) continue;
        std::sort(candidates.begin(), candidates.end());
        const auto window_bytes = candidates.capacity() * sizeof(std::uint64_t);
        const auto point_count = static_cast<std::size_t>(last - owned_first);
        const auto point_query_bytes = 3 * point_count * sizeof(std::uint64_t);
        const auto local = make_index(point_count, [&](auto& entries) {
            for (auto it = owned_first; it != last; ++it) {
                checkpoint(cancelled);
                entries.push_back(point_entry(it->index, request.cell_object(it->index).centroid));
            }
        }, [&](std::size_t bytes) { budget.observe(bytes + window_bytes + point_query_bytes); }, cancelled);
        const auto index_bytes = window_bytes + local.payload_bytes();

        const auto previous_contributions = result.contributions.size();
        for (const auto id : candidates) {
            checkpoint(cancelled);
            const auto& footprint = footprints[static_cast<std::size_t>(id)];
            if (!core.intersects(footprint.box)) continue;
            auto& row = result.rows[footprint.window_index];
            const auto operations_before = result.geometry_operations;
            const auto membership_before = result.membership_tests;
            SpatialTileDensityContribution contribution;
            set_tile(contribution, tile);
            contribution.window_id = row.window_id;
            if (core.covers(footprint.box)) {
                contribution.area_pixels = footprint.roi.area();
            } else {
                const auto clip = intersection(core, footprint.box);
                if (clip.x0 < clip.x1 && clip.y0 < clip.y1) {
                    const auto rectangle = box_roi(clip);
                    const auto operands = rectangle.payload_bytes() + footprint.roi.payload_bytes();
                    budget.observe(index_bytes + operands);
                    const auto piece = geometry.apply(footprint.roi, rectangle, BooleanOp::Intersection);
                    if (piece) {
                        budget.observe(index_bytes + operands + piece->payload_bytes());
                        contribution.area_pixels = piece->area();
                    }
                }
            }

            const auto cells = local.query(footprint.query);
            checkpoint(cancelled);
            budget.observe(index_bytes + cells.capacity() * sizeof(std::uint64_t));
            for (const auto cell : cells) {
                checkpoint(cancelled);
                const auto point = request.cell_object(static_cast<std::size_t>(cell)).centroid;
                // Evaluate the intersection with the halo as predicates on
                // the represented footprint and exclusion. A second GEOS
                // overlay could round an oblique boundary across this point.
                const bool in_halo = tile.halo_contains(point);
                if (in_halo && geometry.contains(footprint.roi, point) &&
                    (!excluded || !geometry.contains(*excluded, point)))
                    ++contribution.count;
            }

            if (!contribution.count && contribution.area_pixels == 0) continue;
            contribution.membership_tests = result.membership_tests - membership_before;
            contribution.geometry_operations = result.geometry_operations - operations_before;
            contribution.tile_work_bytes = budget.peak();
            append_contribution(result.contributions, contribution, work, budget.peak());
            areas[footprint.window_index].pixels.add(contribution.area_pixels);
            row.count += contribution.count;
            ++row.contributing_tiles;
        }
        if (result.contributions.size() > previous_contributions) ++result.non_empty_tiles;
        result.peak_tile_work_bytes = std::max(result.peak_tile_work_bytes, budget.peak());
    }

    if (result.grid.tiles.size() > 1) {
        for (const auto& footprint : footprints) {
            checkpoint(cancelled);
            auto& area = areas[footprint.window_index];
            area.scale = density_area_scale(footprint, domain, area.pixels.value(), geometry);
        }
    }
    for (auto& area : areas) area.pixels = {};
    for (auto& contribution : result.contributions) {
        checkpoint(cancelled);
        const auto row = std::lower_bound(result.rows.begin(), result.rows.end(), contribution.window_id,
            [](const auto& item, std::uint64_t id) { return item.window_id < id; });
        auto& area = areas[static_cast<std::size_t>(row - result.rows.begin())];
        contribution.area_pixels *= area.scale;
        calibrate_density(contribution, sx, sy);
        area.pixels.add(contribution.area_pixels);
    }

    CompensatedSum pixels, mm2;
    for (std::size_t i = 0; i < result.rows.size(); ++i) {
        checkpoint(cancelled);
        auto& row = result.rows[i];
        row.area_pixels = areas[i].pixels.value();
        calibrate_density(row, sx, sy);
        result.total_count += row.count;
        pixels.add(row.area_pixels);
        mm2.add(row.area_mm2);
    }
    result.total_area_pixels = pixels.value();
    result.total_area_mm2 = mm2.value();

    Sha256 hash;
    hash_plan(hash, result, cancelled);
    hash_text(hash, result.geometry_policy);
    hash.integer(result.rows.size());
    for (const auto& row : result.rows) {
        checkpoint(cancelled);
        hash_density_values(hash, row);
        hash.integer(row.window_revision);
        hash.integer(row.contributing_tiles);
    }
    hash.integer(result.contributions.size());
    for (const auto& contribution : result.contributions) {
        checkpoint(cancelled);
        hash.integer(contribution.tile_id);
        hash_density_values(hash, contribution);
    }
    result.sha256 = hash.finish();
    result.elapsed_ms = elapsed_ms(started);
    checkpoint(cancelled);
    return result;
}

} // namespace qpx

#include "qupathxx/segmentation_model.hpp"
#include "label_analysis_internal.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace qpx {
namespace {
using DType = SegmentationTensorDType;
using Layout = SegmentationTensorLayout;
using detail::label_charge;
using detail::label_hash_text;
using detail::label_pixels;

constexpr auto unassigned = std::numeric_limits<std::uint32_t>::max();
constexpr double two_pi = 6.283185307179586476925286766559;

class WorkBudget {
  public:
    explicit WorkBudget(std::size_t limit) : limit_(limit) {}

    void charge(std::size_t count, std::size_t size) { label_charge(used_, count, size, limit_); }

    template <class T>
    void reserve(std::vector<T>& values, std::size_t count) {
        const auto previous = values.capacity();
        if (count <= previous)
            return;
        charge(count, sizeof(T));
        values.reserve(count);
        used_ -= previous * sizeof(T);
        charge(values.capacity() - count, sizeof(T));
    }

    template <class T>
    void append(std::vector<T>& values, T value) {
        if (values.size() == values.capacity()) {
            const auto allocated = values.capacity();
            const auto available = (limit_ - used_) / sizeof(T);
            const auto growth = allocated > available / 2 ? available : 2 * allocated;
            reserve(values, std::max(allocated + 1, growth));
        }
        values.push_back(std::move(value));
    }

    template <class T>
    void release(const std::vector<T>& values) { used_ -= values.capacity() * sizeof(T); }

  private:
    std::size_t used_ = 0, limit_;
};

struct Counts {
    std::uint64_t considered = 0, suppressed = 0, small = 0, flow_error = 0;
};

void check_region_limit(std::size_t count, std::size_t limit) {
    if (count > limit)
        throw WorkflowCaptureLimit("Segmentation post-processing exceeded the region limit");
}

void require_tensor(const SegmentationTensor& tensor, std::int64_t width, std::int64_t height,
                    std::uint32_t channels) {
    const SegmentationTensorSpec spec{tensor.name, tensor.dtype, tensor.layout, channels,
                                      height, height, width, width, 1};
    if (!tensor.matches_spec(spec, height, width, channels))
        throw std::invalid_argument("Segmentation post-processing tensor shape differs from the crop");
}

class FloatPlane {
  public:
    FloatPlane(const SegmentationTensor& tensor, std::int64_t width, std::int64_t height,
               std::uint32_t channels)
        : values_(tensor.as_float32()), pixels_(label_pixels(width, height)), channels_(channels),
          planar_(tensor.layout == Layout::NCHW || tensor.layout == Layout::CHW) {
        require_tensor(tensor, width, height, channels);
    }

    float operator()(std::size_t pixel, std::size_t channel = 0) const {
        return values_[planar_ ? channel * pixels_ + pixel : pixel * channels_ + channel];
    }

    const std::vector<float>& values() const { return values_; }

  private:
    const std::vector<float>& values_;
    std::size_t pixels_, channels_;
    bool planar_;
};

std::uint32_t compact(std::vector<std::uint32_t>& labels, std::vector<std::uint32_t>& map,
                      std::size_t max_regions, const std::atomic<bool>* cancelled) {
    std::uint32_t next = 0;
    for (std::size_t i = 0; i < labels.size(); ++i) {
        if (!(i & 4095u))
            workflow_checkpoint(cancelled);
        auto& code = map[labels[i]];
        if (code == unassigned) {
            ++next;
            check_region_limit(next, max_regions);
            code = next;
        }
        labels[i] = code;
    }
    return next;
}

SegmentationPostProcessResult finish(const char* algorithm, std::int64_t width, std::int64_t height,
    std::vector<std::uint32_t> labels, std::vector<std::uint32_t> source, const Counts& counts,
    std::size_t max_regions, std::size_t work_bytes, const std::atomic<bool>* cancelled) {
    std::size_t used = sizeof(SegmentationPostProcessResult) + 256;
    label_charge(used, source.capacity(), sizeof(std::uint32_t), work_bytes);
    if (work_bytes - used < 4096)
        throw WorkflowCaptureLimit("No work remains for the segmentation label raster");
    const auto raster_work = std::min<std::size_t>(work_bytes - used, 1024ull * 1024 * 1024);
    LabelRaster raster(width, height, std::move(labels), {max_regions, raster_work}, cancelled);
    Sha256 hash;
    label_hash_text(hash, "qpx.segmentation-model-postprocess/1");
    label_hash_text(hash, algorithm);
    label_hash_text(hash, raster.sha256());
    hash.integer(source.size());
    for (std::size_t i = 0; i < source.size(); ++i) {
        if (!(i & 4095u))
            workflow_checkpoint(cancelled);
        hash.integer(source[i]);
    }
    for (auto n : {counts.considered, counts.suppressed, counts.small, counts.flow_error})
        hash.integer(n);
    return {std::move(raster), std::move(source), counts.considered, counts.suppressed,
            counts.small, counts.flow_error, hash.finish()};
}

std::vector<std::uint32_t> consecutive_sources(std::uint32_t regions, WorkBudget& work) {
    work.charge(regions, sizeof(std::uint32_t));
    std::vector<std::uint32_t> source(regions);
    std::iota(source.begin(), source.end(), 1u);
    return source;
}

struct Point {
    double x, y;
};

double cross(Point a, Point b) { return a.x * b.y - a.y * b.x; }

struct Box {
    std::int64_t left, top, right, bottom;
    bool intersects(const Box& other) const {
        return left < other.right && other.left < right && top < other.bottom && other.top < bottom;
    }
};

struct PolygonMask {
    Box box{};
    std::vector<std::uint32_t> pixels;
};

struct StarCandidate {
    std::uint32_t pixel;
    float probability;
};

std::vector<Point> star_directions(std::size_t rays) {
    constexpr Point cardinal[] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
    std::vector<Point> directions(rays);
    for (std::size_t k = 0; k < rays; ++k) {
        const auto angle = two_pi * static_cast<double>(k) / static_cast<double>(rays);
        directions[k] = 4 * k % rays == 0 ? cardinal[4 * k / rays] : Point{std::cos(angle), std::sin(angle)};
    }
    return directions;
}

bool inside_star(Point p, const std::vector<Point>& directions, const std::vector<double>& radii) {
    if (p.x == 0.0 && p.y == 0.0)
        return true;
    auto angle = std::atan2(p.y, p.x);
    if (angle < 0.0)
        angle += two_pi;
    const auto rays = directions.size();
    const auto k = std::min(rays - 1, static_cast<std::size_t>(angle * static_cast<double>(rays) / two_pi));
    const auto next = (k + 1) % rays;
    const auto a = directions[k], b = directions[next];
    const auto left = std::max(0.0, cross(p, b)), right = std::max(0.0, cross(a, p));
    // This is the forward half-plane of the polygon edge in its polar sector,
    // divided by the two radii to avoid products of very large distances.
    // A zero ray reduces the sector to the surviving ray segment.
    const auto term = [](double part, double radius) {
        return part == 0.0 ? 0.0 : radius == 0.0 ? std::numeric_limits<double>::infinity() : part / radius;
    };
    return term(left, radii[k]) + term(right, radii[next]) <= cross(a, b);
}

PolygonMask rasterize_star(const StarCandidate& candidate, const FloatPlane& distances,
    const std::vector<Point>& directions, std::vector<double>& radii,
    std::int64_t width, std::int64_t height, double scale, WorkBudget& work,
    const std::atomic<bool>* cancelled) {
    const auto cx = static_cast<std::int64_t>(candidate.pixel) % width;
    const auto cy = static_cast<std::int64_t>(candidate.pixel) / width;
    double min_x = 0.0, max_x = 0.0, min_y = 0.0, max_y = 0.0;
    bool has_ray = false;
    for (std::size_t k = 0; k < directions.size(); ++k) {
        const auto radius = static_cast<double>(distances(candidate.pixel, k)) * scale;
        if (!std::isfinite(radius))
            throw std::invalid_argument("Scaled StarDist ray is outside the finite range");
        radii[k] = radius;
        has_ray = has_ray || radius > 0.0;
        const auto x = radius * directions[k].x, y = radius * directions[k].y;
        min_x = std::min(min_x, x);
        max_x = std::max(max_x, x);
        min_y = std::min(min_y, y);
        max_y = std::max(max_y, y);
    }
    PolygonMask polygon;
    if (!has_ray)
        return polygon;
    const auto clipped = [](double coordinate, std::int64_t bound) {
        return static_cast<std::int64_t>(std::clamp(coordinate, 0.0, static_cast<double>(bound)));
    };
    // Both the ray origin and tested points are at pixel centers. Their
    // half-pixel offsets cancel when computing the relative coordinates.
    polygon.box = {clipped(static_cast<double>(cx) + std::ceil(min_x), width),
                   clipped(static_cast<double>(cy) + std::ceil(min_y), height),
                   clipped(static_cast<double>(cx) + std::floor(max_x) + 1.0, width),
                   clipped(static_cast<double>(cy) + std::floor(max_y) + 1.0, height)};
    const auto& box = polygon.box;
    for (std::int64_t y = box.top; y < box.bottom; ++y) {
        workflow_checkpoint(cancelled);
        for (std::int64_t x = box.left; x < box.right; ++x) {
            if (!((x - box.left) & 4095))
                workflow_checkpoint(cancelled);
            if (inside_star({static_cast<double>(x - cx), static_cast<double>(y - cy)}, directions, radii))
                work.append(polygon.pixels, static_cast<std::uint32_t>(y * width + x));
        }
    }
    return polygon;
}

bool overlaps(const PolygonMask& a, const PolygonMask& b, double threshold,
              const std::atomic<bool>* cancelled) {
    if (!a.box.intersects(b.box))
        return false;
    std::size_t i = 0, j = 0, steps = 0;
    std::uint64_t shared = 0;
    while (i < a.pixels.size() && j < b.pixels.size()) {
        if (!(steps++ & 4095u))
            workflow_checkpoint(cancelled);
        const auto x = a.pixels[i], y = b.pixels[j];
        if (x == y)
            ++shared;
        if (x <= y)
            ++i;
        if (y <= x)
            ++j;
    }
    const auto combined = static_cast<std::uint64_t>(a.pixels.size()) + b.pixels.size() - shared;
    return static_cast<double>(shared) / static_cast<double>(combined) > threshold;
}

Point flow_at(const FloatPlane& flows, Point p, std::size_t w, std::size_t h) {
    const auto x = static_cast<std::size_t>(p.x), y = static_cast<std::size_t>(p.y);
    const auto next_x = std::min(x + 1, w - 1), next_y = std::min(y + 1, h - 1);
    const auto dx = p.x - static_cast<double>(x), dy = p.y - static_cast<double>(y);
    const auto sample = [&](std::size_t c) {
        const double a = flows(y * w + x, c), b = flows(y * w + next_x, c);
        const double d = flows(next_y * w + x, c), e = flows(next_y * w + next_x, c);
        const double top = a + dx * (b - a), bottom = d + dx * (e - d);
        return top + dy * (bottom - top);
    };
    return {sample(1), sample(0)};
}

std::uint32_t group_sinks(std::vector<std::uint32_t>& at, std::size_t occupied,
    std::size_t w, std::size_t h, double radius, WorkBudget& work, const std::atomic<bool>* cancelled) {
    if (!occupied)
        return 0;
    if (radius >= std::hypot(static_cast<double>(w - 1), static_cast<double>(h - 1))) {
        for (std::size_t i = 0; i < at.size(); ++i) {
            if (!(i & 4095u))
                workflow_checkpoint(cancelled);
            if (at[i])
                at[i] = 1;
        }
        return 1;
    }
    const auto extent = static_cast<std::size_t>(std::floor(radius));
    const auto squared = radius * radius;
    std::vector<std::uint32_t> queue;
    work.reserve(queue, occupied);
    std::uint32_t groups = 0;
    for (std::size_t i = 0; i < at.size(); ++i) {
        if (!(i & 4095u))
            workflow_checkpoint(cancelled);
        if (at[i] != unassigned)
            continue;
        at[i] = ++groups;
        queue.clear();
        queue.push_back(static_cast<std::uint32_t>(i));
        for (std::size_t j = 0; j < queue.size(); ++j) {
            workflow_checkpoint(cancelled);
            const auto x = queue[j] % w, y = queue[j] / w;
            for (auto yy = y > extent ? y - extent : 0; yy <= std::min(h - 1, y + extent); ++yy) {
                const auto dy = static_cast<double>(yy) - static_cast<double>(y);
                for (auto xx = x > extent ? x - extent : 0; xx <= std::min(w - 1, x + extent); ++xx) {
                    if (!(xx & 4095u))
                        workflow_checkpoint(cancelled);
                    auto& sink = at[yy * w + xx];
                    if (sink != unassigned)
                        continue;
                    const auto dx = static_cast<double>(xx) - static_cast<double>(x);
                    if (dx * dx + dy * dy <= squared) {
                        sink = groups;
                        queue.push_back(static_cast<std::uint32_t>(yy * w + xx));
                    }
                }
            }
        }
    }
    work.release(queue);
    return groups;
}
} // namespace

SegmentationPostProcessResult postprocess_instanseg_labels(const SegmentationTensor& tensor,
    std::int64_t width, std::int64_t height, std::size_t max_regions, std::size_t work_bytes,
    const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    LabelRasterLimits{max_regions, 4096}.validate();
    require_tensor(tensor, width, height, 1);
    const auto n = label_pixels(width, height);
    std::size_t used = 0;
    label_charge(used, n, 2 * sizeof(std::uint32_t), work_bytes);
    std::vector<std::uint32_t> labels(n);
    const auto convert = [&](const auto& values) {
        using T = typename std::decay_t<decltype(values)>::value_type;
        for (std::size_t i = 0; i < n; ++i) {
            if (!(i & 4095u))
                workflow_checkpoint(cancelled);
            const auto value = values[i];
            if constexpr (std::is_same_v<T, float>) {
                if (!std::isfinite(value) || value < 0.0f || value > 16777216.0f || std::trunc(value) != value)
                    throw std::runtime_error("InstanSeg returned an invalid Float32 label code");
            } else if constexpr (std::is_same_v<T, std::int32_t>) {
                if (value < 0)
                    throw std::runtime_error("InstanSeg returned a negative Int32 label code");
            }
            labels[i] = static_cast<std::uint32_t>(value);
        }
    };
    switch (tensor.dtype) {
    case DType::Float32: convert(tensor.as_float32()); break;
    case DType::Int32: convert(std::get<std::vector<std::int32_t>>(tensor.storage)); break;
    case DType::UInt32: convert(tensor.as_uint32()); break;
    default: throw std::invalid_argument("Unsupported InstanSeg label dtype");
    }
    auto source = labels;
    std::size_t comparisons = 0;
    std::sort(source.begin(), source.end(), [&](auto a, auto b) {
        if (!(comparisons++ & 4095u))
            workflow_checkpoint(cancelled);
        return a < b;
    });
    source.erase(source.begin(), std::upper_bound(source.begin(), source.end(), 0u));
    source.erase(std::unique(source.begin(), source.end()), source.end());
    check_region_limit(source.size(), max_regions);
    for (std::size_t i = 0; i < n; ++i) {
        if (!(i & 4095u))
            workflow_checkpoint(cancelled);
        auto& label = labels[i];
        if (label)
            label = static_cast<std::uint32_t>(std::lower_bound(source.begin(), source.end(), label) - source.begin() + 1);
    }
    const Counts counts{source.size()};
    return finish("instanseg", width, height, std::move(labels), std::move(source), counts,
                  max_regions, work_bytes, cancelled);
}

SegmentationPostProcessResult postprocess_stardist_2d(const SegmentationTensor& prob,
    const SegmentationTensor& dist, std::int64_t width, std::int64_t height,
    const StarDistPostProcessOptions& options, std::size_t work_bytes, const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    options.validate();
    const auto n = label_pixels(width, height);
    const auto rays = dist.channel_count();
    if (rays < 3)
        throw std::invalid_argument("StarDist requires at least three distance rays");
    const FloatPlane probabilities(prob, width, height, 1), distances(dist, width, height, rays);
    for (std::size_t i = 0; i < distances.values().size(); ++i) {
        if (!(i & 4095u))
            workflow_checkpoint(cancelled);
        const auto distance = distances.values()[i];
        if (!std::isfinite(distance) || distance < 0.0f)
            throw std::invalid_argument("StarDist distances must be finite and nonnegative");
    }
    Counts counts;
    for (std::size_t i = 0; i < n; ++i) {
        if (!(i & 4095u))
            workflow_checkpoint(cancelled);
        const auto p = probabilities(i);
        if (!(p >= 0.0f && p <= 1.0f))
            throw std::invalid_argument("StarDist probabilities must be finite and in [0, 1]");
        if (p >= options.prob_threshold && ++counts.considered > options.max_candidates)
            throw WorkflowCaptureLimit("StarDist exceeded the candidate limit");
    }
    WorkBudget work(work_bytes);
    work.charge(n, sizeof(std::uint32_t));
    std::vector<std::uint32_t> labels(n), sources;
    {
        std::vector<StarCandidate> candidates;
        work.reserve(candidates, static_cast<std::size_t>(counts.considered));
        for (std::size_t i = 0; i < n; ++i) {
            if (!(i & 4095u))
                workflow_checkpoint(cancelled);
            const auto p = probabilities(i);
            if (p >= options.prob_threshold)
                candidates.push_back({static_cast<std::uint32_t>(i), p});
        }
        std::size_t comparisons = 0;
        std::sort(candidates.begin(), candidates.end(), [&](const auto& a, const auto& b) {
            if (!(comparisons++ & 4095u))
                workflow_checkpoint(cancelled);
            return a.probability == b.probability ? a.pixel < b.pixel : a.probability > b.probability;
        });
        work.charge(rays, sizeof(Point) + sizeof(double));
        const auto directions = star_directions(rays);
        std::vector<double> radii(rays);
        std::vector<PolygonMask> accepted;
        std::vector<std::uint32_t> map;
        work.append(map, 0u);
        std::size_t regions = 0;
        for (const auto& candidate : candidates) {
            workflow_checkpoint(cancelled);
            auto mask = rasterize_star(candidate, distances, directions, radii,
                                       width, height, options.ray_scale, work, cancelled);
            if (mask.pixels.empty()) {
                ++counts.small;
                continue;
            }
            bool suppressed = false;
            if (options.nms_iou_threshold < 1.0) {
                for (std::size_t i = 0; i < accepted.size(); ++i) {
                    if (!(i & 4095u))
                        workflow_checkpoint(cancelled);
                    if (overlaps(mask, accepted[i], options.nms_iou_threshold, cancelled)) {
                        suppressed = true;
                        break;
                    }
                }
            }
            if (suppressed) {
                ++counts.suppressed;
                work.release(mask.pixels);
                continue;
            }
            const auto code = static_cast<std::uint32_t>(map.size());
            std::uint64_t painted = 0;
            for (std::size_t i = 0; i < mask.pixels.size(); ++i) {
                if (!(i & 4095u))
                    workflow_checkpoint(cancelled);
                auto& label = labels[mask.pixels[i]];
                if (!label) {
                    label = code;
                    ++painted;
                }
            }
            if (options.nms_iou_threshold < 1.0)
                work.append(accepted, std::move(mask));
            else
                work.release(mask.pixels);
            if (painted < options.min_area_pixels) {
                ++counts.small;
                work.append(map, 0u);
            } else {
                check_region_limit(++regions, options.max_regions);
                work.append(map, unassigned);
            }
        }
        sources = consecutive_sources(compact(labels, map, options.max_regions, cancelled), work);
    }
    return finish("stardist-2d", width, height, std::move(labels), std::move(sources), counts,
                  options.max_regions, work_bytes, cancelled);
}

SegmentationPostProcessResult postprocess_cellpose_2d(const SegmentationTensor& flows,
    const SegmentationTensor& cellprob, std::int64_t width, std::int64_t height,
    const CellposePostProcessOptions& options, std::size_t work_bytes, const std::atomic<bool>* cancelled) {
    workflow_checkpoint(cancelled);
    options.validate();
    const auto n = label_pixels(width, height);
    const auto w = static_cast<std::size_t>(width), h = static_cast<std::size_t>(height);
    const FloatPlane field(flows, width, height, 2), probabilities(cellprob, width, height, 1);
    for (const auto* values : {&field.values(), &probabilities.values()}) {
        for (std::size_t i = 0; i < values->size(); ++i) {
            if (!(i & 4095u))
                workflow_checkpoint(cancelled);
            if (!std::isfinite((*values)[i]))
                throw std::invalid_argument("Cellpose flows and probabilities must be finite");
        }
    }
    WorkBudget work(work_bytes);
    work.charge(n, 2 * sizeof(std::uint32_t));
    const bool check_flow = options.flow_error_threshold > 0.0;
    if (check_flow)
        work.charge(n, sizeof(Point));
    Counts counts;
    std::vector<std::uint32_t> labels(n, unassigned), sources;
    {
        std::vector<std::uint32_t> at(n);
        std::vector<Point> endpoints(check_flow ? n : 0);
        std::size_t occupied = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (!(i & 255u))
                workflow_checkpoint(cancelled);
            if (probabilities(i) <= options.cellprob_threshold)
                continue;
            Point p{static_cast<double>(i % w), static_cast<double>(i / w)};
            for (std::uint32_t iter = 0; iter < options.n_iter; ++iter) {
                if (!(iter & 63u))
                    workflow_checkpoint(cancelled);
                const auto flow = flow_at(field, p, w, h);
                const auto step = options.step_size / std::max(1.0, std::hypot(flow.y, flow.x));
                const Point next{std::clamp(p.x + step * flow.x, 0.0, static_cast<double>(w - 1)),
                                 std::clamp(p.y + step * flow.y, 0.0, static_cast<double>(h - 1))};
                if (p.x == next.x && p.y == next.y)
                    break;
                p = next;
            }
            const auto x = static_cast<std::size_t>(p.x + 0.5), y = static_cast<std::size_t>(p.y + 0.5);
            const auto sink = y * w + x;
            labels[i] = static_cast<std::uint32_t>(sink);
            if (!at[sink]) {
                at[sink] = unassigned;
                ++occupied;
            }
            if (check_flow)
                endpoints[i] = p;
        }
        const auto groups = group_sinks(at, occupied, w, h, options.convergence_radius, work, cancelled);
        counts.considered = groups;
        struct Group {
            std::uint64_t pixels = 0, checked = 0;
            Point sink{};
            double error = 0.0;
        };
        const auto slots = static_cast<std::size_t>(groups) + 1;
        work.charge(slots, sizeof(Group) + sizeof(std::uint32_t));
        std::vector<Group> stats(slots);
        std::vector<std::uint32_t> map(slots);
        for (std::size_t i = 0; i < n; ++i) {
            if (!(i & 4095u))
                workflow_checkpoint(cancelled);
            auto& label = labels[i];
            label = label == unassigned ? 0 : at[label];
            if (!label)
                continue;
            auto& group = stats[label];
            ++group.pixels;
            if (check_flow) {
                group.sink.x += endpoints[i].x;
                group.sink.y += endpoints[i].y;
            }
        }
        if (check_flow) {
            for (std::size_t i = 1; i < stats.size(); ++i) {
                if (!(i & 4095u))
                    workflow_checkpoint(cancelled);
                const auto size = static_cast<double>(stats[i].pixels);
                stats[i].sink.x /= size;
                stats[i].sink.y /= size;
            }
            for (std::size_t i = 0; i < n; ++i) {
                if (!(i & 4095u))
                    workflow_checkpoint(cancelled);
                if (!labels[i])
                    continue;
                auto& group = stats[labels[i]];
                const auto dx = group.sink.x - static_cast<double>(i % w);
                const auto dy = group.sink.y - static_cast<double>(i / w);
                const auto distance = std::hypot(dy, dx);
                if (distance <= 1.0)
                    continue;
                const double fx = field(i, 1), fy = field(i, 0);
                const auto norm = std::hypot(fy, fx);
                const auto ex = (norm > 0.0 ? fx / norm : 0.0) - dx / distance;
                const auto ey = (norm > 0.0 ? fy / norm : 0.0) - dy / distance;
                group.error += ex * ex + ey * ey;
                ++group.checked;
            }
        }
        for (std::size_t i = 1; i < stats.size(); ++i) {
            if (!(i & 4095u))
                workflow_checkpoint(cancelled);
            const auto& group = stats[i];
            if (group.checked && group.error / static_cast<double>(group.checked) > options.flow_error_threshold)
                ++counts.flow_error;
            else if (group.pixels < options.min_area_pixels)
                ++counts.small;
            else
                map[i] = unassigned;
        }
        sources = consecutive_sources(compact(labels, map, options.max_regions, cancelled), work);
    }
    return finish("cellpose-2d", width, height, std::move(labels), std::move(sources), counts,
                  options.max_regions, work_bytes, cancelled);
}
} // namespace qpx

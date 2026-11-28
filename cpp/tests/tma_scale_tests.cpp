#include "qupathxx/tma_dearray.hpp"

#include "../sha256.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

using namespace qpx;

namespace {
constexpr double pi = 3.14159265358979323846;
constexpr std::size_t csv_limit = 64u * 1024 * 1024;
using Slots = std::vector<std::size_t>;

void checked(bool ok, const char* expression, int line) {
    if (!ok) throw std::runtime_error("TMA scale line " + std::to_string(line) + ": " + expression);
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
    throw std::runtime_error(std::string("expected TMA refusal: ") + reason);
}

struct Layout {
    std::size_t rows, columns;
    double rotation = 0, shear_x = 0, shear_y = 0;
    int jitter = 0, rx = 11, ry = 14;
    Slots missing;
    TmaPolarity polarity = TmaPolarity::DarkOnLight;
};

struct Position {
    int x, y;
};

struct Panel {
    Layout layout;
    std::vector<Position> centers;
    int width = 0, height = 0;
};

Panel make_panel(Layout layout) {
    const auto angle = layout.rotation * pi / 180;
    const auto cosine = std::cos(angle), sine = std::sin(angle);
    Panel panel{std::move(layout), {}, 0, 0};
    const auto& spec = panel.layout;
    panel.centers.reserve(spec.rows * spec.columns);
    int min_x = 0, min_y = 0, max_x = 0, max_y = 0;
    for (std::size_t row = 0; row < spec.rows; ++row) {
        for (std::size_t col = 0; col < spec.columns; ++col) {
            const auto r = static_cast<double>(row), c = static_cast<double>(col);
            const auto u = c * 42 + r * spec.shear_x;
            const auto v = c * spec.shear_y + r * 47;
            const auto jx = spec.jitter * (static_cast<int>(col % 3) - 1);
            const auto jy = spec.jitter * (static_cast<int>(row % 3) - 1);
            const auto x = static_cast<int>(std::lround(cosine * u - sine * v)) + jx;
            const auto y = static_cast<int>(std::lround(sine * u + cosine * v)) + jy;
            min_x = std::min(min_x, x);
            min_y = std::min(min_y, y);
            max_x = std::max(max_x, x);
            max_y = std::max(max_y, y);
            panel.centers.push_back({x, y});
        }
    }
    const auto padding = std::max(spec.rx, spec.ry) + 14;
    for (auto& p : panel.centers) {
        p.x += padding - min_x;
        p.y += padding - min_y;
    }
    panel.width = max_x - min_x + 2 * padding;
    panel.height = max_y - min_y + 2 * padding;
    return panel;
}

bool missing(const Panel& panel, std::size_t slot) {
    return std::find(panel.layout.missing.begin(), panel.layout.missing.end(), slot) != panel.layout.missing.end();
}

void write_pixel(PixelBuffer& image, int x, int y, std::uint8_t value, std::uint8_t alpha) {
    const auto at = static_cast<std::size_t>((y * image.width() + x) * 4);
    auto& rgba = image.writable_bytes();
    rgba[at] = rgba[at + 1] = rgba[at + 2] = value;
    rgba[at + 3] = alpha;
}

void paint(PixelBuffer& image, const Panel& panel, int dx = 0, int dy = 0) {
    const bool dark = panel.layout.polarity == TmaPolarity::DarkOnLight;
    const std::uint8_t background = dark ? 238 : 17;
    const std::uint8_t foreground = dark ? 17 : 238;
    for (int y = 0; y < panel.height; ++y)
        for (int x = 0; x < panel.width; ++x)
            write_pixel(image, x + dx, y + dy, background, 255);

    // Exact integer test of the pixel center (x+1/2, y+1/2) in an ellipse.
    const auto rx = panel.layout.rx, ry = panel.layout.ry;
    const auto rx2 = std::int64_t{rx} * rx, ry2 = std::int64_t{ry} * ry;
    for (std::size_t i = 0; i < panel.centers.size(); ++i) {
        if (missing(panel, i)) continue;
        const auto p = panel.centers[i];
        for (int y = -ry; y < ry; ++y) {
            for (int x = -rx; x < rx; ++x) {
                const auto u = 2 * std::int64_t{x} + 1, v = 2 * std::int64_t{y} + 1;
                if (u * u * ry2 + v * v * rx2 <= 4 * rx2 * ry2)
                    write_pixel(image, dx + p.x + x, dy + p.y + y, foreground, 255);
            }
        }
    }
    // Foreground-colored pixels with invalid alpha in the panel margin.
    for (int y = 2; y < 6; ++y)
        for (int x = 2; x < 6; ++x)
            write_pixel(image, dx + x, dy + y, foreground, 0);
}

PixelBuffer raster(const Panel& panel) {
    PixelBuffer image(panel.width, panel.height);
    paint(image, panel);
    return image;
}

TmaDearrayOptions options_for(const Panel& panel) {
    TmaDearrayOptions options;
    options.rows = panel.layout.rows;
    options.columns = panel.layout.columns;
    options.core_width = 2. * panel.layout.rx;
    options.core_height = 2. * panel.layout.ry;
    options.polarity = panel.layout.polarity;
    options.max_fit_error = .22;
    return options;
}

double verify_grid(const Panel& panel, const TmaDearrayResult& proposal, int dx = 0, int dy = 0, double scale = 1) {
    CHECK(proposal.grid.rows == panel.layout.rows && proposal.grid.columns == panel.layout.columns);
    CHECK(proposal.cores.size() == panel.centers.size() && proposal.grid.cores.size() == panel.centers.size());
    CHECK(proposal.candidates == panel.centers.size() - panel.layout.missing.size());
    CHECK(proposal.input_sha256.size() == 64 && proposal.recipe_sha256.size() == 64);
    double maximum = 0;
    for (std::size_t i = 0; i < panel.centers.size(); ++i) {
        const auto p = panel.centers[i];
        const auto& measured = proposal.cores[i];
        const auto& exported = proposal.grid.cores[i];
        const auto x = (p.x + dx) * scale, y = (p.y + dy) * scale;
        maximum = std::max(maximum, std::hypot(measured.center.x - x, measured.center.y - y));
        CHECK(measured.valid_fraction == 1);
        CHECK(measured.observed == !missing(panel, i) && exported.missing == missing(panel, i));
        CHECK(measured.fit_error.has_value() == measured.observed);
        if (measured.observed) CHECK(measured.center.x == x && measured.center.y == y && *measured.fit_error <= .22);
        const auto b = exported.bounds;
        CHECK(std::hypot(b.x + b.width / 2 - measured.center.x, b.y + b.height / 2 - measured.center.y) <= 1e-12);
    }
    CHECK(maximum <= 2.0);
    return maximum;
}

std::shared_ptr<const TmaDearrayResult> detect(const Panel& panel, const PixelBuffer& image) {
    return detect_tma_grid(image, image.width(), image.height(), options_for(panel));
}

void harder_layouts() {
    const auto skewed = make_panel({5, 6, 10., -3.5, 1.5, 0, 10, 14, {0, 11, 14, 24},
        TmaPolarity::LightOnDark});
    const auto rotated = raster(skewed);
    const auto result = detect(skewed, rotated);
    const auto max_skew_error = verify_grid(skewed, *result);

    const auto no_corners = make_panel({6, 8, -7., 2., 1.5, 0, 11, 14, {0, 3, 7, 16, 21, 31, 34, 40, 43, 47}});
    const auto max_edge_error = verify_grid(no_corners, *detect(no_corners, raster(no_corners)));

    const auto jittered = make_panel({6, 8, 7., -1., 1.5, 2, 11, 14, {}});
    const auto jitter_result = detect(jittered, raster(jittered));
    CHECK(jitter_result->lattice_rmse > .02);
    CHECK(verify_grid(jittered, *jitter_result) == 0);
    auto excessive_spec = jittered.layout;
    excessive_spec.jitter = 9;
    const auto excessive = make_panel(excessive_spec);
    const auto distorted = raster(excessive);
    rejects<std::invalid_argument>([&] { detect(excessive, distorted); }, "ambiguous");

    auto absent_axis = jittered.layout;
    absent_axis.jitter = 0;
    for (std::size_t col = 0; col < absent_axis.columns; ++col)
        absent_axis.missing.push_back(col);
    const auto no_row = make_panel(absent_axis);
    rejects<std::invalid_argument>([&] { detect(no_row, raster(no_row)); }, "ambiguous");
    absent_axis.missing.clear();
    for (std::size_t row = 0; row < absent_axis.rows; ++row)
        absent_axis.missing.push_back(row * absent_axis.columns + absent_axis.columns - 1);
    const auto no_column = make_panel(absent_axis);
    rejects<std::invalid_argument>([&] { detect(no_column, raster(no_column)); }, "ambiguous");

    auto invalid_alpha = rotated;
    const auto p = skewed.centers[14];
    for (int y = p.y - skewed.layout.ry - 2; y < p.y + skewed.layout.ry + 2; ++y)
        for (int x = p.x - skewed.layout.rx - 2; x < p.x + skewed.layout.rx + 2; ++x)
            write_pixel(invalid_alpha, x, y, 255, 0);
    rejects<std::invalid_argument>([&] { detect(skewed, invalid_alpha); }, "no valid support");
    std::cout << "TMA 5x6 rotated/skewed error " << max_skew_error
              << " px, 6x8 missing-corners error " << max_edge_error
              << " px, exact jittered centers and axis/distortion refusals\n";
}

class PanelServer final : public ImageServer {
public:
    explicit PanelServer(PixelBuffer image) : image_(std::move(image)) {
        info_.width = image_.width() * 2;
        info_.height = image_.height() * 2;
        info_.pixel_width_um = .5;
        info_.pixel_height_um = .25;
        info_.levels = {{info_.width, info_.height, 1}, {image_.width(), image_.height(), 2}};
    }
    const ImageMetadata& metadata() const override { return info_; }
    PixelBuffer read_region(const RegionRequest& request) const override {
        CHECK(request.x == 0 && request.y == 0 && request.level == 1);
        CHECK(request.width == image_.width() && request.height == image_.height());
        ++reads;
        if (cancel_on_read) cancel_on_read->store(true);
        return image_;
    }
    void close() override { closed_ = true; }
    bool closed() const override { return closed_; }
    mutable std::size_t reads = 0;
    std::atomic<bool>* cancel_on_read = nullptr;

private:
    PixelBuffer image_;
    ImageMetadata info_;
    bool closed_ = false;
};

using Proposal = std::shared_ptr<const TmaDearrayResult>;

Proposal scale_panel(PanelServer& server, const Panel& panel, TmaPreviewWindow window) {
    const auto& meta = server.metadata();
    const auto width = meta.levels[1].width;
    const auto height = meta.levels[1].height;
    auto options = options_for(panel);
    options.preview_window = window;
    options.core_units = TmaCoreUnits::Micrometers;
    options.core_width *= 2 * *meta.pixel_width_um;
    options.core_height *= 2 * *meta.pixel_height_um;
    options.thumbnail.max_width = static_cast<std::int32_t>(width);
    options.thumbnail.max_height = static_cast<std::int32_t>(height);
    const auto slots = panel.centers.size();
    options.pair_checks = slots * (slots - 1) / 2;
    const auto preview_bytes = tma_dearray_work_bytes(width, height, options);
    options.work_bytes = preview_bytes + static_cast<std::size_t>(width * height) * 4;

    const auto reads_before = server.reads;
    const auto result = detect_tma_grid(server, options);
    CHECK(server.reads == reads_before + 1 && result->estimated_work_bytes == options.work_bytes);
    CHECK(result->thumbnail_plan && result->thumbnail_plan->level == 1);
    CHECK(result->thumbnail_plan->downsample_x == 2 && result->thumbnail_plan->downsample_y == 2);
    CHECK(result->core_size.calibration_from_reader && result->core_size.units == TmaCoreUnits::Micrometers);
    CHECK(result->core_size.width_pixels == 4. * panel.layout.rx && result->core_size.height_pixels == 4. * panel.layout.ry);
    CHECK(result->core_size.pixel_width_um == meta.pixel_width_um && result->core_size.pixel_height_um == meta.pixel_height_um);
    const auto repeated = detect_tma_grid(server, options);
    CHECK(repeated->input_sha256 == result->input_sha256 && repeated->recipe_sha256 == result->recipe_sha256);
    const auto max_error = verify_grid(panel, *result, window.x, window.y, 2);

    const auto exact_reads = server.reads;
    auto capped = options;
    --capped.work_bytes;
    rejects<std::length_error>([&] { detect_tma_grid(server, capped); }, "payload budget");
    CHECK(server.reads == exact_reads);
    capped = options;
    --capped.pair_checks;
    rejects<std::length_error>([&] { detect_tma_grid(server, capped); }, "pair-work");
    CHECK(server.reads == exact_reads);
    capped = options;
    capped.max_candidates = result->candidates;
    CHECK(detect_tma_grid(server, capped)->candidates == result->candidates);
    --capped.max_candidates;
    rejects<std::length_error>([&] { detect_tma_grid(server, capped); }, "candidate count");

    std::atomic<bool> cancelled{true};
    const auto before_cancel = server.reads;
    rejects<std::runtime_error>([&] { detect_tma_grid(server, options, &cancelled); }, "cancelled");
    CHECK(server.reads == before_cancel);
    cancelled = false;
    server.cancel_on_read = &cancelled;
    rejects<std::runtime_error>([&] { detect_tma_grid(server, options, &cancelled); }, "cancelled");
    CHECK(server.reads == before_cancel + 1);
    server.cancel_on_read = nullptr;
    std::cout << "TMA " << slots << "-slot panel max level-zero center error " << max_error << " px\n";
    return result;
}

std::pair<Proposal, Proposal> scale_panels() {
    const auto first = make_panel({8, 12, 7., 1.75, 1.5, 0, 10, 14, {0, 9, 24, 47, 57, 91}});
    const auto second = make_panel({10, 14, -6., -1.5, -1.75, 0, 11, 14, {4, 13, 28, 55, 80, 95, 126, 136}});
    const int gutter = 16;
    const TmaPreviewWindow a{gutter, gutter, first.width, first.height};
    const TmaPreviewWindow b{2 * gutter + first.width, 2 * gutter, second.width, second.height};
    PixelBuffer image(b.x + b.width + gutter, std::max(a.y + a.height, b.y + b.height) + gutter);
    paint(image, first, a.x, a.y);
    paint(image, second, b.x, b.y);
    PanelServer server(std::move(image));
    const auto pa = scale_panel(server, first, a);
    const auto pb = scale_panel(server, second, b);
    CHECK(pa->input_sha256 == pb->input_sha256 && pa->recipe_sha256 != pb->recipe_sha256);
    return {pa, pb};
}

using Fields = std::map<std::string_view, std::string_view>;

std::vector<std::string_view> columns(std::string_view line) {
    std::vector<std::string_view> out;
    do {
        const auto comma = line.find(',');
        auto field = line.substr(0, comma);
        if (field.size() >= 2 && field.front() == '"' && field.back() == '"')
            field = field.substr(1, field.size() - 2);
        out.push_back(field);
        if (comma == std::string_view::npos) break;
        line.remove_prefix(comma + 1);
    } while (true);
    return out;
}

// The generated case names and schema contain no quoted commas or newlines.
std::vector<Fields> csv_rows(std::string_view text) {
    auto line = [&] {
        const auto end = text.find("\r\n");
        CHECK(end != std::string_view::npos);
        const auto result = text.substr(0, end);
        text.remove_prefix(end + 2);
        return result;
    };
    const auto header = columns(line());
    std::vector<Fields> output;
    while (!text.empty()) {
        const auto fields = columns(line());
        CHECK(fields.size() == header.size());
        auto& row = output.emplace_back();
        for (std::size_t i = 0; i < header.size(); ++i) row.emplace(header[i], fields[i]);
    }
    return output;
}

template<class Number>
Number parsed(const Fields& row, const char* column) {
    const auto text = row.at(column);
    Number result{};
    const auto read = std::from_chars(text.data(), text.data() + text.size(), result);
    CHECK(read.ec == std::errc{} && read.ptr == text.data() + text.size());
    return result;
}

struct Totals {
    std::size_t cores = 0, missing = 0, rows = 0, ignored = 0, grids = 0;
    std::int64_t values = 0, weights = 0, weighted = 0;

    void add(std::int64_t value, std::int64_t weight, bool absent) {
        if (absent) {
            ++ignored;
            return;
        }
        ++rows;
        values += value;
        weights += weight;
        weighted += value * weight;
    }
};
using Cases = std::map<std::string, Totals>;

struct PoolInput {
    std::shared_ptr<const TmaGrid> grid;
    std::string table = "source_object_id,source_object_revision,Value,Weight\r\n";
    Cases expected;
};

PoolInput measurements(const TmaDearrayResult& proposal, std::uint64_t image, std::string& cohort_table,
    Cases& cohort_expected) {
    auto reader = std::make_shared<PanelServer>(PixelBuffer(proposal.preview_width, proposal.preview_height));
    Document doc(reader);
    CHECK(doc.metadata().width == proposal.image_width && doc.metadata().height == proposal.image_height);
    const auto ids = import_qptma(doc, proposal.grid, "Scale protocol");
    CHECK(ids.size() == proposal.grid.cores.size());
    std::map<std::uint64_t, std::string> labels;
    std::size_t compensated = 0;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (compensated < 2 && proposal.cores[i].observed) {
            labels.emplace(ids[i], "Compensated");
            ++compensated;
        } else {
            labels.emplace(ids[i], "Case" + std::to_string(i % 11));
        }
    }
    CHECK(compensated == 2);
    doc.set_tma_case_ids(labels);
    PoolInput out;
    out.grid = doc.tma_grid();
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto& core = out.grid->core(i / proposal.grid.columns, i % proposal.grid.columns);
        CHECK(core && core->id == ids[i]);
        const auto absent = proposal.grid.cores[i].missing;
        CHECK(core->tma_core->missing() == absent);
        const auto& name = labels.at(ids[i]);
        auto& one = out.expected[name];
        auto& all = cohort_expected[name];
        ++one.cores;
        ++all.cores;
        if (absent) {
            ++one.missing;
            ++all.missing;
        }
        const auto selectors = std::to_string(core->id) + ',' + std::to_string(core->revision) + ',';
        auto row = [&](std::int64_t value, std::int64_t weight) {
            const auto text = selectors + std::to_string(value) + ',' + std::to_string(weight) + "\r\n";
            out.table += text;
            cohort_table += std::to_string(image) + ',' + text;
            one.add(value, weight, absent);
            all.add(value, weight, absent);
        };
        if (name == "Compensated") {
            row(10000000000000000LL, 2);
            row(3, 2);
            row(-10000000000000000LL, 2);
        } else {
            for (int rep = 0; rep < 32; ++rep) {
                const auto value = absent ? 900001 : 10 + static_cast<std::int64_t>(i % 13) +
                    static_cast<std::int64_t>(image) + rep % 3;
                row(value, 1 + rep % 5);
            }
        }
    }
    for (const auto& item : out.expected) ++cohort_expected.at(item.first).grids;
    CHECK(reader->reads == 0);
    return out;
}

void verify_cases(const std::string& csv, const Cases& cases, std::size_t slots, bool cohort,
    const std::string& manifest_digest = {}) {
    const auto rows = csv_rows(csv);
    CHECK(rows.size() == cases.size());
    std::size_t matched = 0;
    for (const auto& row : rows) {
        const auto name = std::string(row.at("case_id"));
        const auto& expected = cases.at(name);
        if (cohort) {
            CHECK(parsed<std::size_t>(row, "cohort_grids") == 2 && parsed<std::size_t>(row, "cohort_slots") == slots);
            CHECK(parsed<std::size_t>(row, "cohort_vacant_slots") == 0 && parsed<std::size_t>(row, "grids") == expected.grids);
            CHECK(row.at("source_manifest_sha256") == manifest_digest);
        } else {
            CHECK(parsed<std::size_t>(row, "grid_slots") == slots && parsed<std::size_t>(row, "grid_vacant_slots") == 0);
        }
        CHECK(parsed<std::size_t>(row, "cores") == expected.cores);
        CHECK(parsed<std::size_t>(row, "missing_cores") == expected.missing);
        CHECK(parsed<std::size_t>(row, "present_cores") == expected.cores - expected.missing);
        CHECK(parsed<std::size_t>(row, "measured_cores") == expected.cores - expected.missing);
        CHECK(parsed<std::size_t>(row, "measurement_rows") == expected.rows);
        CHECK(parsed<std::size_t>(row, "ignored_missing_rows") == expected.ignored);
        CHECK(row.at("measurement_revision_status") == "verified");
        CHECK(parsed<double>(row, "value_sum") == static_cast<double>(expected.values));
        CHECK(parsed<double>(row, "weight_sum") == static_cast<double>(expected.weights));
        CHECK(parsed<double>(row, "weighted_sum") == static_cast<double>(expected.weighted));
        CHECK(parsed<double>(row, "mean") == static_cast<double>(expected.values) / static_cast<double>(expected.rows));
        CHECK(parsed<double>(row, "weighted_mean") == static_cast<double>(expected.weighted) / static_cast<double>(expected.weights));
        if (name == "Compensated") CHECK(parsed<double>(row, "mean") == 1 && parsed<double>(row, "weighted_mean") == 1);
        ++matched;
    }
    CHECK(matched == cases.size());
}

std::string digest(std::string_view value) {
    Sha256 hash;
    hash.update(value.data(), value.size());
    return hash.finish();
}

void pooling(const Proposal& p96, const Proposal& p140) {
    Cases expected;
    std::string table = "image_id,source_object_id,source_object_revision,Value,Weight\r\n";
    const auto a = measurements(*p96, 47, table, expected);
    const auto b = measurements(*p140, 12, table, expected);
    CHECK(a.grid->cores().front().id == b.grid->cores().front().id && table.size() > 65536);
    const TmaCohort cohort{{47, a.grid}, {12, b.grid}};
    std::atomic<bool> cancelled{true};

    for (const auto* input : {&a, &b}) {
        const auto single = tma_case_summary_csv(*input->grid, input->table, "Value", "Weight");
        verify_cases(single, input->expected, input->grid->cores().size(), false);
        const auto exact = std::max(single.size(), input->table.size());
        CHECK(tma_case_summary_csv(*input->grid, input->table, "Value", "Weight", exact) == single);
        rejects<std::length_error>([&] {
            tma_case_summary_csv(*input->grid, input->table, "Value", "Weight", exact - 1);
        }, "byte limit");
        rejects<std::runtime_error>([&] {
            tma_case_summary_csv(*input->grid, input->table, "Value", "Weight", csv_limit, false, &cancelled);
        }, "cancelled");
    }

    const auto manifest = tma_cohort_manifest_csv(cohort);
    const auto entries = csv_rows(manifest);
    CHECK(entries.size() == 2);
    CHECK(parsed<std::uint64_t>(entries[0], "image_id") == 12 && parsed<std::uint64_t>(entries[1], "image_id") == 47);
    CHECK(parsed<std::size_t>(entries[0], "grid_slots") == 140 && parsed<std::size_t>(entries[1], "grid_slots") == 96);
    CHECK(entries[0].at("metadata_csv_sha256") == digest(tma_metadata_csv(*b.grid)));
    CHECK(entries[1].at("metadata_csv_sha256") == digest(tma_metadata_csv(*a.grid)));
    const auto captures = a.grid->payload_bytes() + b.grid->payload_bytes();
    const auto manifest_budget = std::max({captures, manifest.size(), tma_metadata_csv(*a.grid).size(),
        tma_metadata_csv(*b.grid).size()});
    CHECK(tma_cohort_manifest_csv({{12, b.grid}, {47, a.grid}}, manifest_budget) == manifest);
    rejects<std::length_error>([&] { tma_cohort_manifest_csv(cohort, manifest_budget - 1); }, "byte limit");
    rejects<std::runtime_error>([&] { tma_cohort_manifest_csv(cohort, csv_limit, &cancelled); }, "cancelled");

    const auto csv = tma_cohort_case_summary_csv(cohort, table, "Value", "Weight");
    verify_cases(csv, expected, 96 + 140, true, digest(manifest));
    const auto budget = std::max({manifest_budget, table.size(), csv.size()});
    CHECK(tma_cohort_case_summary_csv({{12, b.grid}, {47, a.grid}}, table, "Value", "Weight", budget) == csv);
    rejects<std::length_error>([&] {
        tma_cohort_case_summary_csv(cohort, table, "Value", "Weight", budget - 1);
    }, "byte limit");
    rejects<std::runtime_error>([&] {
        tma_cohort_case_summary_csv(cohort, table, "Value", "Weight", csv_limit, false, &cancelled);
    }, "cancelled");
    std::cout << "TMA 236-slot multi-slide case/cohort pooling, missing exclusions, weighted sums and byte limits passed\n";
}
} // namespace

int main() {
    try {
        harder_layouts();
        const auto proposals = scale_panels();
        pooling(proposals.first, proposals.second);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

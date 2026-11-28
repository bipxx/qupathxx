#include "qupathxx/label_workflow.hpp"
#include "qupathxx/project.hpp"
#include "qupathxx/object_properties.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace qpx;
namespace fs = std::filesystem;

namespace {
constexpr unsigned side = 144;
constexpr unsigned pad = 8;
constexpr std::array centers{std::pair{31, 32}, std::pair{96, 36},
                             std::pair{34, 95}, std::pair{91, 92}};

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void write_tiff(const fs::path& path) {
    const std::string xml =
        "<OME xmlns=\"http://www.openmicroscopy.org/Schemas/OME/2016-06\"><Image ID=\"Image:0\">"
        "<Pixels ID=\"Pixels:0\" DimensionOrder=\"XYCZT\" Type=\"uint16\" SizeX=\"144\" SizeY=\"144\" "
        "SizeC=\"1\" SizeZ=\"1\" SizeT=\"1\" PhysicalSizeX=\"0.5\" PhysicalSizeY=\"0.5\" "
        "PhysicalSizeXUnit=\"um\" PhysicalSizeYUnit=\"um\">"
        "<Channel ID=\"Channel:0\" Name=\"Nuclei\" SamplesPerPixel=\"1\"/><TiffData IFD=\"0\" PlaneCount=\"1\"/>"
        "</Pixels></Image></OME>";
    constexpr unsigned description = 8 + 150;
    const auto payload = unsigned(description + xml.size() + 2) & ~1u;
    std::vector<char> bytes(payload + side * side * 2);
    auto put = [&](unsigned at, unsigned value, unsigned size) {
        for (unsigned i = 0; i < size; ++i) bytes[at + i] = char((value >> (i * 8)) & 255);
    };
    bytes[0] = bytes[1] = 'I';
    put(2, 42, 2);
    put(4, 8, 4);
    put(8, 12, 2);
    unsigned at = 10;
    auto tag = [&](unsigned id, unsigned type, unsigned count, unsigned value) {
        put(at, id, 2); put(at + 2, type, 2); put(at + 4, count, 4); put(at + 8, value, 4);
        at += 12;
    };
    tag(256, 4, 1, side); tag(257, 4, 1, side); tag(258, 3, 1, 16);
    tag(259, 3, 1, 1); tag(262, 3, 1, 1); tag(270, 2, unsigned(xml.size() + 1), description);
    tag(273, 4, 1, payload); tag(277, 3, 1, 1); tag(278, 4, 1, side);
    tag(279, 4, 1, side * side * 2); tag(284, 3, 1, 1); tag(339, 3, 1, 1);
    std::copy(xml.begin(), xml.end(), bytes.begin() + description);
    for (unsigned y = 0; y < side; ++y) {
        for (unsigned x = 0; x < side; ++x) {
            double value = 40.0 + 2.0 * ((13 * y + 7 * x) % 19);
            for (const auto& [cx, cy] : centers) {
                const int dx = int(x) - int(pad) - cx, dy = int(y) - int(pad) - cy;
                value += 4000.0 * std::exp(-double(dx * dx + dy * dy) / 98.0);
            }
            put(payload + (y * side + x) * 2, unsigned(std::round(value)), 2);
        }
    }
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), std::streamsize(bytes.size()));
    out.close();
    check(bool(out), "Could not write the independent OME-TIFF fixture");
}

void seed(const fs::path& root) {
    const auto source = root / "nuclei.ome.tif";
    write_tiff(source);
    Project project;
    const auto id = project.add_tiff_image(source.u8string(), {});
    const auto doc = project.document(id);
    check(doc->pixel_width_um() == 0.5 && doc->pixel_height_um() == 0.5, "Fixture calibration differs");
    doc->add_rectangle({pad, pad, 128, 128}, "Nuclear crop");
    doc->add_rectangle({pad + 0.5, pad, 128, 128}, "Fractional crop");
    project.save_new((root / "input.qpx").u8string());
}

void verify(const fs::path& root) {
    const auto project = Project::open_without_journal_recovery((root / "result.qpx").u8string());
    const auto doc = project->document(1);
    const auto record = label_analysis_ids(*doc).at(0);
    const auto raster = open_label_raster((root / "result.qpl").u8string());
    check(raster.width() == 128 && raster.height() == 128 && raster.regions().size() == 4,
          "Wrong crop size or nuclear count");
    check(raster.labels().front() == 0 && raster.labels().back() == 0, "Foreground at the crop corners");
    std::array<bool, 5> seen{};
    for (const auto& [x, y] : centers) {
        const auto label = raster.labels()[y * 128 + x];
        check(label > 0 && label < seen.size() && !seen[label], "Nuclear center does not map to its own label");
        seen[label] = true;
    }
    check(doc->object_count() == 6, "Published project has incomplete objects");
    for (const auto& object : doc->annotations()) {
        if (object.id <= 2) continue;
        const auto& metadata = object.properties->metadata();
        check(metadata.at("qpx.label-analysis.run/1") == record &&
              metadata.at("qpx.label-analysis.raster/1") == raster.sha256() &&
              metadata.at("qpx.instanseg.runtime/1").size() == 64 && object.parent_id == 1,
              "Published native identity or hierarchy differs");
        bool covers_nucleus = false;
        for (const auto& [x, y] : centers)
            covers_nucleus |= object.geometry.contains({double(x + pad) + 0.5, double(y + pad) + 0.5});
        check(covers_nucleus, "Published contours do not map back to the image frame");
    }
    std::cout << record << ' ' << raster.sha256() << ' ' << raster.foreground_pixels() << '\n';
}
}

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::invalid_argument("Usage: instanseg_workflow_tests seed|verify DIRECTORY");
        const auto root = fs::absolute(fs::u8path(argv[2]));
        const std::string command = argv[1];
        if (command == "seed") seed(root);
        else if (command == "verify") verify(root);
        else throw std::invalid_argument("Unknown InstanSeg test command");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

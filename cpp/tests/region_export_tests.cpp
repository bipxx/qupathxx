// SPDX-License-Identifier: AGPL-3.0-only
#include "qupathxx/region_export.hpp"
#include "qupathxx/workflow.hpp"
#include "fluorescence_fixture.hpp"
#include "../filesystem_access.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace qpx;
namespace fs = std::filesystem;
namespace {
void check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
template <class E = std::exception, class F> void refuses(F action) {
    try {
        action();
    } catch (const E&) {
        return;
    }
    throw std::runtime_error("Expected raw export refusal");
}
std::string bytes(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

void check_writer_options() {
    const RawRegionExportOptions defaults;
    auto writer = defaults;
    writer.image_writer = "org.qupathxx.tiff-rgba-writer";
    writer.validate();
    const auto rejects = [](RawRegionExportOptions options, auto change, const char* name) {
        change(options);
        try {
            options.validate();
        } catch (const std::invalid_argument&) {
            return;
        }
        throw std::runtime_error(std::string("Raw export accepted ") + name);
    };
    rejects(writer, [](auto& o) { o.with_validity = true; }, "image writer with validity wrapper");
    rejects(writer, [](auto& o) { o.bundle = true; }, "image writer with ZIP wrapper");
    rejects(writer, [](auto& o) { o.request.channels = 65; }, "image writer with 65 channels");
    auto stored_level = writer;
    stored_level.request.region.level = 1;
    stored_level.validate();
    rejects(stored_level, [](auto& o) { o.reader = "org.qupathxx.png"; }, "image writer with PNG level 1");
    rejects(defaults, [](auto& o) { o.z_count = 2; }, "Z stack without image writer");
    rejects(defaults, [](auto& o) { o.time_count = 2; }, "time stack without image writer");
    rejects(writer, [](auto& o) { o.z_count = 0; }, "empty Z range");
    rejects(writer, [](auto& o) { o.z_count = 255; o.time_count = 257; }, "stack above 65534 planes");
    rejects(defaults, [](auto& o) { o.writer_max_bytes = 1024; }, "byte budget without image writer");
    rejects(writer, [](auto& o) { o.writer_max_bytes = 0; }, "zero byte budget");
    rejects(writer, [](auto& o) { o.writer_max_bytes = 8ull * 1024 * 1024 * 1024 + 1; }, "byte budget above 8 GiB");
    rejects(writer, [](auto& o) { o.pyramid_levels = 0; }, "zero pyramid levels");
    rejects(writer, [](auto& o) { o.pyramid_levels = 33; }, "33 pyramid levels");
    rejects(defaults, [](auto& o) { o.pyramid_levels = 2; }, "pyramid without image writer");
    rejects(writer, [](auto& o) { o.pyramid_grid = RawPyramidGrid::CropNearest; }, "one crop-nearest level");
    auto pyramid = writer;
    pyramid.pyramid_levels = 2;
    rejects(pyramid, [](auto& o) { o.pyramid_factor = 2; }, "factor for stored-grid pyramid");
    pyramid.pyramid_grid = RawPyramidGrid::CropNearest;
    pyramid.validate();
    rejects(pyramid, [](auto& o) { o.pyramid_factor = 1; }, "crop-nearest factor below two");
}

std::string check_bundle(const fs::path& source, const fs::path& archive, const fs::path& extracted,
                         const fs::path& reference, RawRegionExportOptions options) {
    options.bundle = true;
    const auto report = export_raw_region(source.u8string(), archive.u8string(), options);
    check(report.with_validity == options.with_validity, "Raw bundle lost its array layout");
    const auto receipt = verify_raw_region_bundle(archive.u8string());
    check(receipt.find("\"schema\":\"qpx.raw-region-bundle/2\"") != std::string::npos,
          "Raw bundle receipt schema changed");
    check(extract_raw_region_bundle(archive.u8string(), extracted.u8string()) == receipt,
          "Raw bundle extraction returned a different receipt");
    const auto expected = bytes(reference);
    check(!expected.empty() && bytes(extracted) == expected, "Extracted raw bundle changed NPY bytes");
    refuses<WorkflowOutputExists>([&] { extract_raw_region_bundle(archive.u8string(), extracted.u8string()); });
    check(bytes(extracted) == expected, "Existing-output refusal changed extracted NPY bytes");
    return receipt;
}

void check_tampered_bundle(const fs::path& archive, const fs::path& output,
                           std::string data, std::size_t offset) {
    data.at(offset) = static_cast<char>(static_cast<unsigned char>(data.at(offset)) ^ 1u);
    std::ofstream file(archive, std::ios::binary);
    file.write(data.data(), static_cast<std::streamsize>(data.size()));
    file.close();
    check(bool(file), "Could not write tampered raw bundle fixture");
    refuses<std::invalid_argument>([&] { verify_raw_region_bundle(archive.u8string()); });
    refuses<std::invalid_argument>([&] { extract_raw_region_bundle(archive.u8string(), output.u8string()); });
    check(!fs::exists(output), "Tampered raw bundle published an array");
}
} // namespace
int main() {
    try {
        RawRegionExportOptions p;
        p.validate();
        p.reader = "auto";
        refuses<std::invalid_argument>([&] { p.validate(); });
        p = {};
        p.level_coordinates = true;
        refuses<std::invalid_argument>([&] { p.validate(); });
        p.reader = "ome-zarr";
        p.validate();
        p = {};
        p.reader = "org.qupathxx.qoi";
        p.tiff.cache_bytes = 0;
        refuses<std::invalid_argument>([&] { p.validate(); });
        p = {};
        p.reader_plugin_options = "{}";
        refuses<std::invalid_argument>([&] { p.validate(); });
        p.reader = "org.qupathxx.fits";
        p.reader_plugin_options = "";
        refuses<std::invalid_argument>([&] { p.validate(); });
        p.reader_plugin_options = "{}";
        p.validate();
        p = {};
        p.request.channels = 0;
        refuses<std::invalid_argument>([&] { p.validate(); });
        p = {};
        p.full_width = false;
        p.request.region.width = 0;
        refuses<std::invalid_argument>([&] { p.validate(); });
        check_writer_options();
        p = {};
        if (!has_tiff()) {
            std::cout << "Raw file export: optional TIFF disabled\n";
            return 77;
        }
        const auto root =
            fs::current_path() /
            ("raw-export-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        check(fs::create_directory(root), "Cannot create raw export test directory");
        const auto source = root / "source.ome.tif", output = root / "raw.npy";
        qpx_test::fluorescence_fixture(source, false);
        const auto before = bytes(source);
        p.request.channels = 3;
        p.full_width = p.full_height = false;
        p.request.region = {0, 0, 0, 2, 2};
        const auto result = export_raw_region(source.u8string(), output.u8string(), p);
        check(result.reader == "tiff" && result.metadata->sample_type == SampleType::UInt16 &&
                  result.request.channels == 3 && result.valid_pixels == 4 && result.source &&
                  result.reader_snapshot_json.empty(),
              "Native TIFF export report lost its exact domain");
        const auto server = open_tiff(source.u8string());
        const auto reference = root / "reference.npy";
        save_raw_numpy(server->read_raw(p.request), reference.u8string());
        check(bytes(output) == bytes(reference), "Shared export changed native NumPy samples");
        auto padded = p;
        padded.request.region.x = -1;
        const auto padded_file = root / "padded.npy",
                   padded_reference = root / "padded-reference.npy";
        const auto padding = export_raw_region(source.u8string(), padded_file.u8string(), padded);
        save_raw_numpy(server->read_raw(padded.request), padded_reference.u8string());
        check(padding.valid_pixels == 2 && bytes(padded_file) == bytes(padded_reference),
              "Legacy TIFF zero padding/validity changed");
        const auto json = raw_region_export_report_json(result);
        check(json.find("\"schema\":\"qpx.raw-region/1\"") != std::string::npos,
              "Legacy TIFF report schema changed");
        refuses<WorkflowOutputExists>(
            [&] { export_raw_region(source.u8string(), output.u8string(), p); });
        refuses([&] { export_raw_region(source.u8string(), source.u8string(), p); });
        std::atomic<bool> cancelled{true};
        const auto cancelled_file = root / "cancelled.npy";
        refuses<WorkflowCancelled>([&] {
            export_raw_region(source.u8string(), cancelled_file.u8string(), p, &cancelled);
        });
        auto structured = padded;
        structured.with_validity = true;
        const auto structured_file = root / "structured.npy";
        refuses<WorkflowCancelled>([&] {
            export_raw_region(source.u8string(), structured_file.u8string(), structured, &cancelled);
        });
        check(!fs::exists(cancelled_file) && !fs::exists(structured_file) && bytes(source) == before,
              "Raw export changed inputs or published cancelled data");
        auto bundle = structured;
        bundle.bundle = true;
        const auto cancelled_bundle = root / "cancelled.zip";
        refuses<WorkflowCancelled>([&] {
            export_raw_region(source.u8string(), cancelled_bundle.u8string(), bundle, &cancelled);
        });
        refuses<WorkflowCancelled>([&] {
            verify_raw_region_bundle(cancelled_bundle.u8string(), &cancelled);
        });
        const auto cancelled_extraction = root / "cancelled-extract.npy";
        refuses<WorkflowCancelled>([&] {
            extract_raw_region_bundle(cancelled_bundle.u8string(), cancelled_extraction.u8string(), &cancelled);
        });
        check(!fs::exists(cancelled_bundle), "Cancelled raw bundle published an archive");
        check(!fs::exists(cancelled_extraction), "Cancelled extraction published an array");
        const auto structured_report = export_raw_region(source.u8string(), structured_file.u8string(),
                                                          structured);
        const auto structured_json = raw_region_export_report_json(structured_report);
        check(structured_report.valid_pixels == 2 &&
                  structured_json.find("\"schema\":\"qpx.raw-region/3\"") != std::string::npos &&
                  structured_json.find("\"array_layout\":\"values-valid\"") != std::string::npos,
              "Structured TIFF report lost its layout or validity count");
        const auto plain_archive = root / "plain.zip";
        const auto plain_receipt = check_bundle(source, plain_archive, root / "plain-extracted.npy", reference, p);
        check_bundle(source, root / "structured.zip", root / "structured-extracted.npy", structured_file,
                     structured);
        const auto archive_bytes = bytes(plain_archive);
        const auto reference_bytes = bytes(reference);
        // Locate the actual stored member contents so only the payload changes.
        const auto raw_offset = archive_bytes.find(reference_bytes);
        const auto receipt_offset = archive_bytes.find(plain_receipt);
        check(raw_offset != std::string::npos && receipt_offset != std::string::npos &&
                  raw_offset + reference_bytes.size() <= receipt_offset,
              "Cannot locate raw bundle member payloads");
        check_tampered_bundle(root / "tampered-raw.zip", root / "tampered-raw.npy", archive_bytes,
                              raw_offset + reference_bytes.size() - 1);
        check_tampered_bundle(root / "tampered-receipt.zip", root / "tampered-receipt.npy", archive_bytes,
                              receipt_offset + plain_receipt.size() - 1);
        p.request.channels = 4;
        const auto bad = root / "bad-channel.npy";
        refuses<std::out_of_range>(
            [&] { export_raw_region(source.u8string(), bad.u8string(), p); });
        check(!fs::exists(bad), "Invalid native channel selection published an array");
        const auto pam = root / "display.pam";
        const auto display = server->read_region({0, 0, 0, 2, 2});
        save_region_pam(display, pam.u8string(), server->reader_source());
        const auto encoded = bytes(pam);
        const auto header_end = encoded.find("ENDHDR\n");
        check(header_end != std::string::npos && encoded.substr(header_end + 7) ==
                                  std::string(reinterpret_cast<const char*>(display.bytes().data()),
                                              display.bytes().size()),
              "Shared PAM export changed display pixels");
        refuses<WorkflowOutputExists>(
            [&] { save_region_pam(display, pam.u8string(), server->reader_source()); });
        refuses([&] { save_region_pam(display, source.u8string(), server->reader_source()); });
        const auto alias = root / "source-alias.pam";
        fs::create_hard_link(source, alias);
        refuses([&] { save_region_pam(display, alias.u8string(), server->reader_source()); });
        check(bytes(source) == before, "PAM export changed a hard-linked source");
        const auto cancelled_pam = root / "cancelled.pam";
        refuses<WorkflowCancelled>([&] {
            save_region_pam(display, cancelled_pam.u8string(), server->reader_source(), &cancelled);
        });
        check(!fs::exists(cancelled_pam), "Cancelled PAM export left output");
        server->close();
        fs::remove_all(detail::access_path(root, true));
        std::cout << "Native raw-file export: typed validation, exact TIFF array/schema, "
                     "new-only/protected inputs and cancel refusals pass\n";
        std::cout << "Native PAM export: exact pixels, atomic/new-only, protected hard links and "
                     "cancellation pass\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/label_writer_plugin.h>
#include "../format-common/reader_input.hpp"
#include <array>
#include <cmath>
#include <numeric>
#include <vector>

namespace {
using namespace qpx_binary;
using Request = qpx_label_writer_request_v1;
constexpr std::uint64_t output_limit = 512u * 1024 * 1024;
constexpr std::size_t description_limit = 512u * 1024;
constexpr std::size_t page_size = 8192;

struct Rational {
    std::uint32_t numerator, denominator;
};

Rational pixels_per_centimetre(double pitch) {
    const double value = 10000.0 / pitch;
    require(std::isfinite(value) && value > 0 && value <= UINT32_MAX, "TIFF resolution is out of range");
    const auto denominator = std::uint32_t(std::min<double>(UINT32_MAX, std::floor(UINT32_MAX / value)));
    const auto numerator = std::llround(value * denominator);
    require(numerator > 0 && numerator <= UINT32_MAX &&
            std::abs(double(numerator) / denominator - value) <= value * 1e-8,
            "TIFF resolution cannot represent the supplied calibration");
    const auto divisor = std::gcd(std::uint32_t(numerator), denominator);
    return {std::uint32_t(numerator) / divisor, denominator / divisor};
}

void little(char* out, std::uint64_t value, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) out[i] = char((value >> (8 * i)) & 0xff);
}

void append(std::vector<char>& bytes, std::uint32_t value, std::size_t count) {
    const auto first = bytes.size();
    bytes.resize(first + count);
    little(bytes.data() + first, value, count);
}

std::vector<char> header(const Request& request, std::uint32_t pixels) {
    require(request.description.data && request.description.size >= 2 &&
            request.description.size <= description_limit, "Invalid TIFF label description length");
    const std::string_view description(request.description.data, std::size_t(request.description.size));
    require(description.front() == '{' && description.back() == '}', "TIFF label description must be an ASCII JSON object");
    for (std::size_t i = 0; i < description.size(); ++i) {
        if ((i % 4096) == 0) poll(request.cancel);
        const auto value = static_cast<unsigned char>(description[i]);
        require(value >= 0x20 && value <= 0x7e, "TIFF label description must be printable ASCII");
    }
    const bool calibrated = request.pitch_x != 0 || request.pitch_y != 0;
    if (calibrated) require(request.pitch_x > 0 && request.pitch_y > 0, "TIFF requires both calibration axes");
    const auto tags = calibrated ? 15u : 12u;
    const auto description_offset = 8u + 2u + 12u * tags + 4u;
    const auto description_size = std::uint32_t(description.size()) + 1u;
    const auto resolution_offset = (description_offset + description_size + 1u) & ~1u;
    const auto pixel_offset = (resolution_offset + (calibrated ? 16u : 0u) + 7u) & ~7u;
    require(std::uint64_t(pixel_offset) + pixels <= std::min(request.max_output_bytes, output_limit),
            "TIFF label export exceeds its byte limit");
    std::vector<char> bytes{'I','I'};
    bytes.reserve(pixel_offset);
    append(bytes, 42, 2);
    append(bytes, 8, 4);
    append(bytes, tags, 2);
    const auto tag = [&](std::uint16_t id, std::uint16_t type, std::uint32_t count, std::uint32_t field) {
        append(bytes, id, 2); append(bytes, type, 2); append(bytes, count, 4); append(bytes, field, 4);
    };
    tag(256, 4, 1, std::uint32_t(request.width));          // ImageWidth
    tag(257, 4, 1, std::uint32_t(request.height));         // ImageLength
    tag(258, 3, 1, request.bits_per_sample);
    tag(259, 3, 1, 1);                                    // No compression
    tag(262, 3, 1, 1);                                    // Min-is-black
    auto description_field = description_offset;
    if (description_size <= 4) {
        description_field = 0;
        for (std::size_t i = 0; i < description.size(); ++i)
            description_field |= std::uint32_t(static_cast<unsigned char>(description[i])) << (8 * i);
    }
    tag(270, 2, description_size, description_field);
    tag(273, 4, 1, pixel_offset);
    tag(274, 3, 1, 1);                                    // Top-left
    tag(277, 3, 1, 1);                                    // SamplesPerPixel
    tag(278, 4, 1, std::uint32_t(request.height));         // RowsPerStrip
    tag(279, 4, 1, pixels);
    if (calibrated) {
        tag(282, 5, 1, resolution_offset);
        tag(283, 5, 1, resolution_offset + 8);
        tag(296, 3, 1, 3);                                // Centimetre
    }
    tag(339, 3, 1, request.signed_samples ? 2u : 1u);
    append(bytes, 0, 4);                                 // No next IFD
    bytes.insert(bytes.end(), description.begin(), description.end());
    bytes.resize(resolution_offset, 0);
    if (calibrated) {
        for (auto pitch : {request.pitch_x, request.pitch_y}) {
            const auto resolution = pixels_per_centimetre(pitch);
            append(bytes, resolution.numerator, 4);
            append(bytes, resolution.denominator, 4);
        }
    }
    bytes.resize(pixel_offset, 0);
    return bytes;
}

qpx_reader_status_v1 QPX_FORMAT_CALL encode(const Request* request, qpx_reader_text_v1* error) {
    return boundary(error, [&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size == sizeof(*request) && !request->reserved &&
                request->signed_samples <= 1 && request->sink && request->samples &&
                (request->bits_per_sample == 32 || request->bits_per_sample == 64) &&
                request->width && request->width <= UINT32_MAX &&
                request->height && request->height <= UINT32_MAX, "Invalid TIFF label writer request");
        const auto samples = request->width * request->height;
        const auto sample_bytes = std::size_t(request->bits_per_sample / 8);
        require(samples <= std::min(request->max_output_bytes, output_limit) / sample_bytes,
                "TIFF label raster exceeds its byte limit");
        poll(request->cancel);
        const auto main = header(*request, std::uint32_t(samples * sample_bytes));
        const auto emit = [&](const char* data, std::size_t bytes) {
            const auto result = request->sink(request->context, data, bytes);
            if (result != QPX_READER_OK) fail("TIFF label output sink refused", result);
        };
        emit(main.data(), main.size());
        std::array<std::uint64_t, page_size> values{};
        std::array<char, 8 * page_size> bytes{};
        const std::uint64_t minimum_int32 = UINT64_MAX - INT32_MAX;
        for (std::uint64_t first = 0; first < samples;) {
            poll(request->cancel);
            const auto count = std::min<std::uint64_t>(page_size, samples - first);
            const auto result = request->samples(request->context, first, count, values.data());
            if (result != QPX_READER_OK) fail("TIFF label source refused", result);
            for (std::size_t i = 0; i < count; ++i) {
                if (sample_bytes == 4) {
                    require(request->signed_samples ? values[i] <= INT32_MAX || values[i] >= minimum_int32 :
                            values[i] <= UINT32_MAX, "TIFF label sample does not fit its declared integer type");
                }
                little(bytes.data() + i * sample_bytes, values[i], sample_bytes);
            }
            emit(bytes.data(), std::size_t(count) * sample_bytes);
            first += count;
        }
        poll(request->cancel);
        return QPX_READER_OK;
    });
}

qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out, qpx_reader_text_v1* error) {
    return boundary(error, [&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size == sizeof(*out), "Invalid TIFF label writer descriptor");
        out->abi_version = QPX_LABEL_WRITER_ABI_V1;
        out->domain = QPX_FORMAT_LABEL_WRITER;
        out->reserved = 0;
        bool fit = text(out->provider_id, "org.qupathxx.tiff-label-writer");
        fit = text(out->format_id, "tiff-label") && fit;
        fit = text(out->display_name, "TIFF label writer") && fit;
        fit = text(out->version, "1.0.0") && fit;
        fit = text(out->contract, "tiff-single-plane-integer-labels/1") && fit;
        fit = text(out->profile, "windows-x64-msvc1944-release-md") && fit;
        return fit ? QPX_READER_OK : QPX_READER_BUFFER_TOO_SMALL;
    });
}
}

extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_label_writer_entry_v1(std::uint32_t abi, qpx_label_writer_api_v1* out, qpx_reader_text_v1* error) {
    return boundary(error, [&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size == sizeof(*out), "Invalid label writer table");
        if (abi != QPX_LABEL_WRITER_ABI_V1) return QPX_READER_UNSUPPORTED;
        *out = {sizeof(*out), QPX_LABEL_WRITER_ABI_V1, describe, encode};
        return QPX_READER_OK;
    });
}

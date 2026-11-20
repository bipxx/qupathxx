// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/annotation_writer_plugin.h>
#include "../../format-common/reader_input.hpp"
#include "../../../cpp/stored_zip_write.hpp"
#include <set>

namespace {
using namespace qpx_binary;
namespace zip = qpx::detail::stored_zip;
using Shape = qpx_annotation_writer_shape_v1;
constexpr std::uint64_t archive_limit = 64u * 1024 * 1024;
constexpr double max_coordinate = 32767;

void big(std::vector<char>& bytes, std::size_t at, std::uint32_t value, unsigned count) {
    for (unsigned i = 0; i < count; ++i)
        bytes[at + i] = static_cast<char>(static_cast<unsigned char>(value >> (8 * (count - 1 - i))));
}

void real(std::vector<char>& bytes, std::size_t at, double value) {
    const auto encoded = static_cast<float>(value);
    require(double(encoded) == value, "ImageJ cannot represent the coordinate exactly as binary32");
    std::uint32_t bits;
    std::memcpy(&bits, &encoded, sizeof(bits));
    big(bytes, at, bits, 4);
}

std::wstring name_text(qpx_reader_string_v1 value, qpx_reader_cancel_v1 cancel) {
    require(value.size <= 4096 && (!value.size || value.data), "Invalid ImageJ ROI name");
    if (!value.size) return {};
    utf8(std::string_view(value.data, std::size_t(value.size)), cancel, true);
    const auto units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data, int(value.size), nullptr, 0);
    require(units > 0, "Invalid ImageJ ROI UTF-8 name");
    std::wstring result(std::size_t(units), L'\0');
    require(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data, int(value.size), result.data(), units) == units,
            "Cannot encode ImageJ ROI name");
    return result;
}

struct Layout {
    unsigned type;
    bool vertices;
    std::uint64_t minimum, maximum;
};

Layout layout(unsigned kind) {
    switch (kind) {
    case QPX_WRITER_POINT: return {10,true,1,1};
    case QPX_WRITER_LINE: return {3,false,2,2};
    case QPX_WRITER_RECTANGLE: return {1,false,2,2};
    case QPX_WRITER_ELLIPSE: return {2,false,2,2};
    case QPX_WRITER_POLYGON: return {0,true,3,65535};
    case QPX_WRITER_POLYLINE: return {5,true,2,65535};
    default: fail("Unsupported ImageJ ROI geometry", QPX_READER_UNSUPPORTED);
    }
}

std::vector<char> roi(const Shape& shape, qpx_reader_cancel_v1 cancel) {
    require(shape.struct_size == sizeof(shape) && !shape.reserved && shape.id && shape.xy &&
            !(shape.flags & ~(QPX_ANNOTATION_OBJECT_COLOR_RGB | QPX_ANNOTATION_OBJECT_LOCKED)) &&
            shape.rgb <= 0xffffff, "Invalid ImageJ writer shape descriptor");
    require(!(shape.flags & QPX_ANNOTATION_OBJECT_LOCKED), "ImageJ ROI cannot preserve a locked object");
    for (auto plane : {shape.c, shape.z, shape.t})
        require(plane >= -1 && plane <= 65535, "ImageJ ROI plane is outside its supported range");
    const auto format = layout(shape.kind);
    const auto n = std::size_t(shape.points);
    require(n >= format.minimum && n <= format.maximum, "Invalid ImageJ ROI point count");
    const auto name = name_text(shape.name, cancel);
    const bool area_bounds = format.type == 1 || format.type == 2;
    double left = max_coordinate, top = max_coordinate, right = 0, bottom = 0;
    bool subpixel = false;
    const auto bounds = [&](double x, double y) {
        require(x >= 0 && x <= max_coordinate && y >= 0 && y <= max_coordinate,
                "ImageJ ROI coordinates exceed the supported positive short bounds");
        left = std::min(left,x); top = std::min(top,y);
        right = std::max(right,x); bottom = std::max(bottom,y);
    };
    double x = 0, y = 0, width = 0, height = 0;
    if (area_bounds) {
        const bool oval = format.type == 2;
        x = shape.xy[0] - (oval ? shape.xy[2] : 0);
        y = shape.xy[1] - (oval ? shape.xy[3] : 0);
        width = shape.xy[2] * (oval ? 2 : 1);
        height = shape.xy[3] * (oval ? 2 : 1);
        require(width > 0 && height > 0, "ImageJ ROI has nonpositive dimensions");
        bounds(x,y); bounds(x+width,y+height);
        subpixel = std::floor(x) != x || std::floor(y) != y ||
                   std::floor(width) != width || std::floor(height) != height;
    } else {
        for (std::size_t i = 0; i < n; ++i) {
            if ((i & 1023) == 0) poll(cancel);
            const auto a = shape.xy[2*i], b = shape.xy[2*i+1];
            bounds(a,b);
            subpixel = subpixel || std::floor(a) != a || std::floor(b) != b;
        }
    }
    const auto header2 = 64 + (format.vertices ? n * (subpixel ? 12 : 4) : 0);
    std::vector<char> bytes(header2 + 64 + name.size()*2);
    std::memcpy(bytes.data(), "Iout", 4);
    big(bytes,4,229,2);
    big(bytes,6,format.type,1);
    big(bytes,8,std::uint32_t(std::floor(top)),2);
    big(bytes,10,std::uint32_t(std::floor(left)),2);
    big(bytes,12,std::uint32_t(std::ceil(bottom)),2);
    big(bytes,14,std::uint32_t(std::ceil(right)),2);
    if (shape.flags & QPX_ANNOTATION_OBJECT_COLOR_RGB) big(bytes,40,0xff000000u | shape.rgb,4);
    if (subpixel) big(bytes,50,128,2);
    if (format.vertices) {
        big(bytes,16,std::uint32_t(n),2);
        for (std::size_t i = 0; i < n; ++i) {
            if ((i & 1023) == 0) poll(cancel);
            const auto a = shape.xy[2*i], b = shape.xy[2*i+1];
            big(bytes,64 + 2*i,std::uint32_t(std::floor(a) - std::floor(left)),2);
            big(bytes,64 + 2*(n+i),std::uint32_t(std::floor(b) - std::floor(top)),2);
            if (subpixel) {
                real(bytes,64 + 4*(n+i),a);
                real(bytes,64 + 4*(2*n+i),b);
            }
        }
    } else if (format.type == 3) {
        for (std::size_t i = 0; i < 4; ++i) real(bytes,18+4*i,shape.xy[i]);
    } else if (subpixel) {
        real(bytes,18,x); real(bytes,22,y);
        real(bytes,26,width); real(bytes,30,height);
    }
    big(bytes,60,std::uint32_t(header2),4);
    big(bytes,header2+4,std::uint32_t(shape.c+1),4);
    big(bytes,header2+8,std::uint32_t(shape.z+1),4);
    big(bytes,header2+12,std::uint32_t(shape.t+1),4);
    if (!name.empty()) {
        big(bytes,header2+16,std::uint32_t(header2+64),4);
        big(bytes,header2+20,std::uint32_t(name.size()),4);
        for (std::size_t i = 0; i < name.size(); ++i)
            big(bytes,header2+64+2*i,std::uint32_t(name[i]),2);
    }
    return bytes;
}

qpx_reader_status_v1 QPX_FORMAT_CALL encode(const qpx_annotation_writer_request_v1* request,
                                            qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size == sizeof(*request) && !request->reserved &&
                request->shapes && request->sink && request->count && request->count < 65535 &&
                request->max_output_bytes && request->max_output_bytes <= archive_limit,
                "Invalid ImageJ ZIP writer request or archive limits");
        std::uint32_t total = 0;
        const auto emit = [&](const char* data, std::size_t bytes) {
            poll(request->cancel);
            require(bytes <= request->max_output_bytes - total, "ImageJ ROI ZIP exceeds its byte limit");
            const auto status = request->sink(request->sink_context,data,bytes);
            if (status != QPX_READER_OK) fail("ImageJ ZIP output sink refused",status);
            total += std::uint32_t(bytes);
        };
        std::vector<std::string> filenames;
        std::vector<zip::Member> members;
        filenames.reserve(std::size_t(request->count));
        members.reserve(std::size_t(request->count));
        std::set<std::uint64_t> selected;
        std::uint64_t points = 0;
        for (std::size_t i = 0; i < request->count; ++i) {
            poll(request->cancel);
            const auto& shape = request->shapes[i];
            require(selected.insert(shape.id).second, "Duplicate ImageJ writer object ID");
            require(shape.points <= 1000000 - points, "ImageJ writer exceeds its point limit");
            points += shape.points;
            auto payload = roi(shape,request->cancel);
            std::uint32_t crc = 0xffffffffu;
            for (std::size_t at = 0; at < payload.size(); ++at) {
                if ((at & 4095) == 0) poll(request->cancel);
                crc = (crc >> 8) ^ zip::crc_values[(crc ^ static_cast<unsigned char>(payload[at])) & 255];
            }
            const auto& name = filenames.emplace_back("roi-" + std::to_string(shape.id) + ".roi");
            const auto& member = members.emplace_back(zip::Member{name,total,std::uint32_t(payload.size()),~crc});
            const auto local = zip::local_header(member);
            emit(local.data(),local.size());
            emit(name.data(),name.size());
            emit(payload.data(),payload.size());
        }
        const auto start = total;
        for (const auto& member : members) {
            const auto central = zip::central_header(member);
            emit(central.data(),central.size());
            emit(member.name.data(),member.name.size());
        }
        const auto end = zip::end_record(static_cast<unsigned>(members.size()),start,total-start);
        emit(end.data(),end.size());
        return QPX_READER_OK;
    });
}

qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out, qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size == sizeof(*out),"Invalid ImageJ writer descriptor");
        out->abi_version = QPX_ANNOTATION_WRITER_ABI_V1;
        out->domain = QPX_FORMAT_ANNOTATION_WRITER;
        out->reserved = 0;
        bool fit = text(out->provider_id,"org.qupathxx.imagej-roi-writer");
        fit = text(out->format_id,"imagej-roi-zip") && fit;
        fit = text(out->display_name,"ImageJ ROI ZIP writer") && fit;
        fit = text(out->version,"1.0.0") && fit;
        fit = text(out->contract,"imagej-pixel-roi-zip-writer/1") && fit;
        fit = text(out->profile,"windows-x64-msvc1944-release-md") && fit;
        return fit ? QPX_READER_OK : QPX_READER_BUFFER_TOO_SMALL;
    });
}
}

extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_annotation_writer_entry_v1(std::uint32_t abi, qpx_annotation_writer_api_v1* out, qpx_reader_text_v1* error) {
    return boundary(error,[&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size == sizeof(*out),"Invalid annotation writer table");
        if (abi != QPX_ANNOTATION_WRITER_ABI_V1) return QPX_READER_UNSUPPORTED;
        *out = {sizeof(*out),QPX_ANNOTATION_WRITER_ABI_V1,describe,encode};
        return QPX_READER_OK;
    });
}

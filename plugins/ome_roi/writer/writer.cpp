// SPDX-License-Identifier: AGPL-3.0-only
#include <qupathxx/annotation_writer_plugin.h>
#include "../../format-common/reader_input.hpp"
#include <charconv>
#include <limits>
#include <set>

namespace {
using qpx_binary::boundary;
using qpx_binary::fail;
using qpx_binary::poll;
using qpx_binary::require;
using qpx_binary::text;

constexpr std::uint64_t max_shapes = 100000;
constexpr std::uint64_t max_points = 1000000;
constexpr std::uint64_t max_bytes = 64 * 1024 * 1024;

struct ShapeKind {
    const char* element;
    std::uint64_t minimum, maximum;
};

ShapeKind shape_kind(std::uint32_t kind) {
    switch (kind) {
        case QPX_WRITER_POINT: return {"Point", 1, 1};
        case QPX_WRITER_LINE: return {"Line", 2, 2};
        case QPX_WRITER_RECTANGLE: return {"Rectangle", 2, 2};
        case QPX_WRITER_ELLIPSE: return {"Ellipse", 2, 2};
        case QPX_WRITER_POLYGON: return {"Polygon", 3, max_points};
        case QPX_WRITER_POLYLINE: return {"Polyline", 2, max_points};
        default: fail("Unsupported OME ROI writer shape kind", QPX_READER_UNSUPPORTED);
    }
}

std::string_view name_text(const qpx_annotation_writer_shape_v1& shape) {
    return shape.name.size ? std::string_view(shape.name.data, std::size_t(shape.name.size)) : std::string_view{};
}

void validate_name(std::string_view name, qpx_reader_cancel_v1 cancel) {
    qpx_binary::utf8(name, cancel, true);
    for (unsigned char byte : name)
        require(byte >= 32 || byte == '\t' || byte == '\n' || byte == '\r',
                "OME ROI name contains a forbidden XML control");
    require(name.find("\xef\xbf\xbe") == std::string_view::npos &&
            name.find("\xef\xbf\xbf") == std::string_view::npos,
            "OME ROI name contains a forbidden XML code point");
}

void validate_shape(const qpx_annotation_writer_shape_v1& shape, qpx_reader_cancel_v1 cancel) {
    require(shape.struct_size == sizeof(shape) && !shape.reserved && shape.id &&
            (shape.flags & ~(QPX_ANNOTATION_OBJECT_COLOR_RGB | QPX_ANNOTATION_OBJECT_LOCKED)) == 0 &&
            shape.rgb <= 0xffffff && ((shape.flags & QPX_ANNOTATION_OBJECT_COLOR_RGB) || !shape.rgb) &&
            shape.c >= -1 && shape.z >= -1 && shape.t >= -1 &&
            shape.name.size <= 4096 && (!shape.name.size || shape.name.data),
            "Invalid OME ROI shape descriptor");
    validate_name(name_text(shape), cancel);
    const auto kind = shape_kind(shape.kind);
    require(shape.xy && shape.points >= kind.minimum && shape.points <= kind.maximum,
            "Invalid OME ROI point count");
    for (std::uint64_t i = 0; i < 2 * shape.points; ++i) {
        if ((i & 1023) == 0)
            poll(cancel);
        require(std::isfinite(shape.xy[i]) && shape.xy[i] >= 0 &&
                shape.xy[i] <= std::numeric_limits<float>::max(),
                "OME ROI coordinate is outside the finite nonnegative image-pixel range");
    }
    if (shape.kind == QPX_WRITER_RECTANGLE || shape.kind == QPX_WRITER_ELLIPSE)
        require(shape.xy[2] > 0 && shape.xy[3] > 0, "OME ROI extent or radius must be positive");
    if (shape.kind == QPX_WRITER_ELLIPSE)
        require(shape.xy[2] <= shape.xy[0] && shape.xy[3] <= shape.xy[1],
                "OME ROI ellipse extends before the image origin");
    if (shape.kind == QPX_WRITER_POLYGON) {
        const auto last = 2 * (shape.points - 1);
        require(shape.xy[0] != shape.xy[last] || shape.xy[1] != shape.xy[last + 1],
                "OME ROI polygon row expects an unclosed shell");
    }
}

class XmlOutput {
    const qpx_annotation_writer_request_v1& request_;
    std::string buffer_;
    std::uint64_t total_ = 0;
public:
    explicit XmlOutput(const qpx_annotation_writer_request_v1& request) : request_(request) {
        buffer_.reserve(4096);
    }
    void flush() {
        if (buffer_.empty())
            return;
        poll(request_.cancel);
        const auto status = request_.sink(request_.sink_context, buffer_.data(), buffer_.size());
        if (status != QPX_READER_OK)
            fail("OME ROI output sink rejected the XML stream", status);
        buffer_.clear();
    }
    void append(std::string_view value) {
        require(value.size() <= request_.max_output_bytes - total_, "OME ROI XML exceeds the output limit");
        total_ += value.size();
        while (!value.empty()) {
            const auto amount = std::min(value.size(), 4096 - buffer_.size());
            buffer_.append(value.data(), amount);
            value.remove_prefix(amount);
            if (buffer_.size() == 4096)
                flush();
        }
    }
    template<class T> void number(T value) {
        char bytes[32];
        const auto encoded = std::to_chars(bytes, bytes + sizeof(bytes), value);
        require(encoded.ec == std::errc{}, "Cannot encode an OME ROI coordinate or identifier");
        append(std::string_view(bytes, std::size_t(encoded.ptr - bytes)));
    }
    template<class T> void numeric_attribute(const char* key, T value) {
        append(" ");
        append(key);
        append("=\"");
        number(value);
        append("\"");
    }
    void visible_name(std::string_view name) {
        if (name.empty())
            return;
        append(" Name=\"");
        for (const char& byte : name) {
            switch (byte) {
                case '&': append("&amp;"); break;
                case '<': append("&lt;"); break;
                case '>': append("&gt;"); break;
                case '"': append("&quot;"); break;
                case '\t': append("&#9;"); break;
                case '\r': append("&#13;"); break;
                case '\n': append("&#10;"); break;
                default: append(std::string_view(&byte, 1)); break;
            }
        }
        append("\"");
    }
};

void emit_geometry(XmlOutput& xml, const qpx_annotation_writer_shape_v1& shape) {
    const auto* xy = shape.xy;
    if (shape.kind == QPX_WRITER_POLYGON || shape.kind == QPX_WRITER_POLYLINE) {
        xml.append(" Points=\"");
        for (std::uint64_t i = 0; i < shape.points; ++i) {
            if (i)
                xml.append(" ");
            xml.number(xy[2 * i]);
            xml.append(",");
            xml.number(xy[2 * i + 1]);
        }
        xml.append("\"");
        return;
    }
    if (shape.kind == QPX_WRITER_LINE) {
        xml.numeric_attribute("X1", xy[0]);
        xml.numeric_attribute("Y1", xy[1]);
        xml.numeric_attribute("X2", xy[2]);
        xml.numeric_attribute("Y2", xy[3]);
        return;
    }
    xml.numeric_attribute("X", xy[0]);
    xml.numeric_attribute("Y", xy[1]);
    if (shape.kind == QPX_WRITER_RECTANGLE || shape.kind == QPX_WRITER_ELLIPSE) {
        const bool rectangle = shape.kind == QPX_WRITER_RECTANGLE;
        xml.numeric_attribute(rectangle ? "Width" : "RadiusX", xy[2]);
        xml.numeric_attribute(rectangle ? "Height" : "RadiusY", xy[3]);
    }
}

void emit_shape(XmlOutput& xml, const qpx_annotation_writer_shape_v1& shape) {
    xml.append("  <ROI ID=\"ROI:");
    xml.number(shape.id);
    xml.append("\"");
    xml.visible_name(name_text(shape));
    xml.append("><Union><");
    xml.append(shape_kind(shape.kind).element);
    xml.append(" ID=\"Shape:");
    xml.number(shape.id);
    xml.append("\"");
    if (shape.flags & QPX_ANNOTATION_OBJECT_LOCKED)
        xml.append(" Locked=\"true\"");
    if (shape.flags & QPX_ANNOTATION_OBJECT_COLOR_RGB) {
        const auto rgba = (std::uint64_t(shape.rgb) << 8) | 255;
        const auto signed_value = std::int64_t(rgba) - (rgba > INT32_MAX ? INT64_C(0x100000000) : 0);
        xml.numeric_attribute("StrokeColor", signed_value);
    }
    if (shape.c >= 0)
        xml.numeric_attribute("TheC", shape.c);
    if (shape.z >= 0)
        xml.numeric_attribute("TheZ", shape.z);
    if (shape.t >= 0)
        xml.numeric_attribute("TheT", shape.t);
    emit_geometry(xml, shape);
    xml.append("/></Union></ROI>\n");
}

qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out, qpx_reader_text_v1* error) {
    return boundary(error, [&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size == sizeof(*out), "Invalid OME ROI writer descriptor");
        out->abi_version = QPX_ANNOTATION_WRITER_ABI_V1;
        out->domain = QPX_FORMAT_ANNOTATION;
        out->reserved = 0;
        bool fit = text(out->provider_id, "org.qupathxx.ome-roi-writer");
        fit = text(out->format_id, "ome-roi-xml") && fit;
        fit = text(out->display_name, "OME ROI XML writer") && fit;
        fit = text(out->version, "1.0.0") && fit;
        fit = text(out->contract, "ome-2016-06-vector-roi-writer/1") && fit;
        // The native host will supply admission and a package profile.
        fit = text(out->profile, "source-validation") && fit;
        return fit ? QPX_READER_OK : QPX_READER_BUFFER_TOO_SMALL;
    });
}

qpx_reader_status_v1 QPX_FORMAT_CALL encode(const qpx_annotation_writer_request_v1* request,
                                            qpx_reader_text_v1* error) {
    return boundary(error, [&]() -> qpx_reader_status_v1 {
        require(request && request->struct_size == sizeof(*request) && !request->reserved &&
                request->sink && request->shapes && request->count && request->count <= max_shapes &&
                request->max_output_bytes && request->max_output_bytes <= max_bytes,
                "Invalid OME ROI writer request");
        std::set<std::uint64_t> ids;
        std::uint64_t total_points = 0;
        for (std::uint64_t i = 0; i < request->count; ++i) {
            poll(request->cancel);
            const auto& shape = request->shapes[i];
            validate_shape(shape, request->cancel);
            require(ids.insert(shape.id).second, "Duplicate OME ROI writer object ID");
            require(shape.points <= max_points - total_points, "OME ROI point budget exceeded");
            total_points += shape.points;
        }
        XmlOutput xml(*request);
        xml.append("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
        xml.append("<OME xmlns=\"http://www.openmicroscopy.org/Schemas/OME/2016-06\">\n");
        for (std::uint64_t i = 0; i < request->count; ++i)
            emit_shape(xml, request->shapes[i]);
        xml.append("</OME>\n");
        xml.flush();
        return QPX_READER_OK;
    });
}
}

extern "C" QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_annotation_writer_entry_v1(std::uint32_t requested_abi, qpx_annotation_writer_api_v1* out,
                               qpx_reader_text_v1* error) {
    return boundary(error, [&]() -> qpx_reader_status_v1 {
        require(out && out->struct_size == sizeof(*out), "Invalid annotation writer table");
        if (requested_abi != QPX_ANNOTATION_WRITER_ABI_V1)
            return QPX_READER_UNSUPPORTED;
        *out = {sizeof(*out), QPX_ANNOTATION_WRITER_ABI_V1, describe, encode};
        return QPX_READER_OK;
    });
}

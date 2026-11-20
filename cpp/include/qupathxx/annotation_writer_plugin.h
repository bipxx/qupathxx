#ifndef QUPATHXX_ANNOTATION_WRITER_PLUGIN_H
#define QUPATHXX_ANNOTATION_WRITER_PLUGIN_H
/* Optional annotation writer entry, independent of the import v1-v6 tables. */
#include <qupathxx/format_plugin.h>

#define QPX_ANNOTATION_WRITER_ABI_V1 1u
#define QPX_ANNOTATION_WRITER_ABI_V2 2u
#define QPX_ANNOTATION_WRITER_ABI_V3 3u
#define QPX_FORMAT_ANNOTATION_WRITER 3u
#define QPX_WRITER_POINT 1u
#define QPX_WRITER_LINE 2u
#define QPX_WRITER_RECTANGLE 3u
#define QPX_WRITER_ELLIPSE 4u
#define QPX_WRITER_POLYGON 5u
#define QPX_WRITER_POLYLINE 6u

#ifdef __cplusplus
extern "C" {
#endif

typedef struct qpx_annotation_writer_shape_v1 {
    uint32_t struct_size,kind,flags,rgb;
    uint64_t id;
    int32_t c,z,t; /* -1 means unspecified; all other positions are zero-based. */
    uint32_t reserved;
    qpx_reader_string_v1 name;
    /* Interleaved binary64 XY. Rectangle pairs are origin and extent;
     * ellipse pairs are center and radii. Polygon carries one unclosed shell. */
    const double* xy;
    uint64_t points;
} qpx_annotation_writer_shape_v1;

typedef qpx_reader_status_v1 (QPX_FORMAT_CALL *qpx_annotation_writer_sink_v1)(
    void* context,const char* bytes,uint64_t count);

typedef struct qpx_annotation_writer_request_v1 {
    uint32_t struct_size,reserved;
    const qpx_annotation_writer_shape_v1* shapes;
    uint64_t count,max_output_bytes;
    qpx_reader_cancel_v1 cancel;
    qpx_annotation_writer_sink_v1 sink;
    void* sink_context;
    /* Inputs remain immutable during this synchronous call. The writer may
     * stream partial output on failure. The caller owns temporary storage and
     * may only publish it after success. The sink copies each borrowed span
     * before returning, returns a reader status and must never throw. */
} qpx_annotation_writer_request_v1;

typedef struct qpx_annotation_writer_api_v1 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_annotation_writer_request_v1*,qpx_reader_text_v1*);
} qpx_annotation_writer_api_v1;

QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_annotation_writer_entry_v1(uint32_t requested_abi,qpx_annotation_writer_api_v1*,qpx_reader_text_v1*);

typedef struct qpx_annotation_writer_request_v2 {
    uint32_t struct_size,reserved;
    uint64_t canvas_width,canvas_height; /* Level-zero pixels, top-left origin. */
    qpx_annotation_writer_request_v1 vectors; /* Identical row and sink contract. */
} qpx_annotation_writer_request_v2;

typedef struct qpx_annotation_writer_api_v2 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_annotation_writer_request_v2*,qpx_reader_text_v1*);
} qpx_annotation_writer_api_v2;

QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_annotation_writer_entry_v2(uint32_t requested_abi,qpx_annotation_writer_api_v2*,qpx_reader_text_v1*);

typedef struct qpx_annotation_geometry_writer_request_v3 {
    uint32_t struct_size,reserved;
    uint64_t canvas_width,canvas_height;
    /* Ordered borrowed QRO1 Polygon or MultiPolygon values, including holes.
     * The host admits object metadata losses before this geometry-only call. */
    const qpx_reader_string_v1* geometries;
    uint64_t count,max_output_bytes;
    qpx_reader_cancel_v1 cancel;
    qpx_annotation_writer_sink_v1 sink;
    void* sink_context;
} qpx_annotation_geometry_writer_request_v3;

typedef struct qpx_annotation_geometry_writer_api_v3 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_annotation_geometry_writer_request_v3*,qpx_reader_text_v1*);
} qpx_annotation_geometry_writer_api_v3;

QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_annotation_writer_entry_v3(uint32_t requested_abi,qpx_annotation_geometry_writer_api_v3*,qpx_reader_text_v1*);

#ifdef __cplusplus
}
#endif
#endif

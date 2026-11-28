#ifndef QUPATHXX_IMAGE_WRITER_PLUGIN_H
#define QUPATHXX_IMAGE_WRITER_PLUGIN_H
#include <qupathxx/format_plugin.h>

#define QPX_IMAGE_WRITER_ABI_V1 1u
#define QPX_IMAGE_WRITER_ABI_V2 2u
#define QPX_IMAGE_WRITER_ABI_V3 3u
#define QPX_IMAGE_WRITER_ABI_V4 4u
#define QPX_IMAGE_WRITER_ABI_V5 5u
#define QPX_IMAGE_WRITER_ABI_V6 6u
#define QPX_IMAGE_WRITER_ABI_V7 7u
#define QPX_IMAGE_WRITER_ABI_V8 8u
#define QPX_IMAGE_WRITER_ABI_V9 9u
#define QPX_IMAGE_WRITER_ABI_V10 10u
#define QPX_FORMAT_IMAGE_WRITER 6u

#ifdef __cplusplus
extern "C" {
#endif

typedef struct qpx_image_writer_request_v1 {
    uint32_t struct_size,sample_type,channels,reserved;
    uint64_t width,height,max_output_bytes;
    /* Per-axis micrometres per pixel, or zero for an unknown axis. */
    double pitch_x,pitch_y;
    /* One UTF-8 descriptor per ordered channel. Bytes are caller-owned. */
    const qpx_reader_string_v1* channel_names;
    qpx_reader_string_v1 provenance_json;
    qpx_reader_cancel_v1 cancel;
    void* context;
    /* Request 1..8192 channel samples per call, starting at zero for each
     * channel and covering the complete region in row-major order. Fill
     * count packed little-endian samples with the exact source bits.
     * Caller admits only complete, valid regions before supplying pages. */
    qpx_reader_status_v1 (QPX_FORMAT_CALL *samples)(void*,uint32_t channel,
        uint64_t first,uint64_t count,char* bytes);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *sink)(void*,const char*,uint64_t count);
    /* Call synchronously on the encode thread. Do not retain buffers or
     * callbacks. Caller owns staging and publishes only after success. */
} qpx_image_writer_request_v1;

typedef struct qpx_image_writer_api_v1 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_image_writer_request_v1*,qpx_reader_text_v1*);
} qpx_image_writer_api_v1;

typedef struct qpx_image_directory_request_v2 {
    uint32_t struct_size,reserved;
    /* Same samples and provenance as ABI1. The byte-stream sink is null. */
    qpx_image_writer_request_v1 image;
    /* Emit one complete member of at most 1 MiB. The host owns the directory
     * and publication. Keys are portable lowercase slash-separated names. */
    qpx_reader_status_v1 (QPX_FORMAT_CALL *member)(void*,qpx_reader_string_v1,
        const char*,uint64_t count);
} qpx_image_directory_request_v2;

typedef struct qpx_image_directory_api_v2 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_image_directory_request_v2*,qpx_reader_text_v1*);
} qpx_image_directory_api_v2;

typedef struct qpx_image_stack_request_v3 {
    uint32_t struct_size,reserved,z_count,time_count;
    /* Regular spacing in micrometres and seconds, or zero when unknown. */
    double pitch_z,time_interval;
    /* Both single-plane sample and byte-stream sink callbacks are null. */
    qpx_image_directory_request_v2 directory;
    /* Zero-based indices within the requested stack. Consume complete planes
     * in time, Z, then channel order. All other v1 sample rules apply. */
    qpx_reader_status_v1 (QPX_FORMAT_CALL *samples)(void*,uint32_t time,uint32_t z,
        uint32_t channel,uint64_t first,uint64_t count,char* bytes);
} qpx_image_stack_request_v3;

typedef struct qpx_image_stack_api_v3 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_image_stack_request_v3*,qpx_reader_text_v1*);
} qpx_image_stack_api_v3;

typedef struct qpx_image_file_stack_request_v4 {
    uint32_t struct_size,reserved,z_count,time_count;
    /* Regular spacing in micrometres and seconds, or zero when unknown. */
    double pitch_z,time_interval;
    /* The v1 byte-stream sink is present. Its single-plane samples are null. */
    qpx_image_writer_request_v1 image;
    /* Consume complete planes in time, Z, then channel order, as in ABI3. */
    qpx_reader_status_v1 (QPX_FORMAT_CALL *samples)(void*,uint32_t time,uint32_t z,
        uint32_t channel,uint64_t first,uint64_t count,char* bytes);
} qpx_image_file_stack_request_v4;

typedef struct qpx_image_file_stack_api_v4 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_image_file_stack_request_v4*,qpx_reader_text_v1*);
} qpx_image_file_stack_api_v4;

typedef struct qpx_image_timed_stack_request_v5 {
    uint32_t struct_size,reserved;
    qpx_image_file_stack_request_v4 stack;
    /* Optional time_count finite acquisition times in seconds, in source order.
     * If supplied, stack.time_interval is zero. Borrowed for this encode call. */
    const double* timepoints_seconds;
} qpx_image_timed_stack_request_v5;

typedef struct qpx_image_timed_stack_api_v5 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_image_timed_stack_request_v5*,qpx_reader_text_v1*);
} qpx_image_timed_stack_api_v5;

typedef struct qpx_image_timed_directory_request_v6 {
    uint32_t struct_size,reserved;
    qpx_image_stack_request_v3 stack;
    /* Same explicit time coordinate contract as the file stack ABI5. */
    const double* timepoints_seconds;
} qpx_image_timed_directory_request_v6;

typedef struct qpx_image_timed_directory_api_v6 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_image_timed_directory_request_v6*,qpx_reader_text_v1*);
} qpx_image_timed_directory_api_v6;

typedef struct qpx_image_pyramid_level_v7 {
    uint64_t width,height;
    uint32_t downsample,reserved;
} qpx_image_pyramid_level_v7;

typedef struct qpx_image_pyramid_request_v7 {
    uint32_t struct_size,level_count;
    qpx_image_timed_directory_request_v6 directory;
    /* Level zero first. Its dimensions match directory.stack.directory.image.
     * Levels are crop-local and have increasing positive integer scales. */
    const qpx_image_pyramid_level_v7* levels;
    /* Complete each level in ABI3 sample order before advancing. The nested
     * stack's sample callback is null. */
    qpx_reader_status_v1 (QPX_FORMAT_CALL *samples)(void*,uint32_t level,uint32_t time,uint32_t z,
        uint32_t channel,uint64_t first,uint64_t count,char* bytes);
} qpx_image_pyramid_request_v7;

typedef struct qpx_image_pyramid_api_v7 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_image_pyramid_request_v7*,qpx_reader_text_v1*);
} qpx_image_pyramid_api_v7;

/* Optional ABI7 extension, with a complete finite T,Z,C table in seconds.
 * Nested uniform timestamps and time_interval must be absent. */
typedef struct qpx_image_directory_plane_times_request_v1 {
    uint32_t struct_size,reserved;
    qpx_image_pyramid_request_v7 pyramid;
    const double* plane_times_seconds;
    uint64_t plane_count;
} qpx_image_directory_plane_times_request_v1;

/* Optional ABI7 extension for centered binary-fraction XY scales. The scale
 * table contains level_count entries. Integral levels retain their v7 scale;
 * fractional levels use zero in the v7 downsample field. */
typedef struct qpx_image_directory_scaled_pyramid_request_v1 {
    uint32_t struct_size,reserved;
    qpx_image_pyramid_request_v7 pyramid;
    const double* scales;
    const double* plane_times_seconds;
    uint64_t plane_count;
} qpx_image_directory_scaled_pyramid_request_v1;

typedef struct qpx_image_file_pyramid_request_v8 {
    uint32_t struct_size,level_count;
    qpx_image_timed_stack_request_v5 file;
    const qpx_image_pyramid_level_v7* levels;
    /* Same level and sample order as ABI7. The nested stack samples are null. */
    qpx_reader_status_v1 (QPX_FORMAT_CALL *samples)(void*,uint32_t level,uint32_t time,uint32_t z,
        uint32_t channel,uint64_t first,uint64_t count,char* bytes);
} qpx_image_file_pyramid_request_v8;

typedef struct qpx_image_file_pyramid_api_v8 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_image_file_pyramid_request_v8*,qpx_reader_text_v1*);
} qpx_image_file_pyramid_api_v8;

/* Optional ABI8 extension. Borrow a complete finite seconds table in T,Z,C
 * order for the selected level-zero planes. Nested uniform timestamps and
 * time_interval must be absent. Reduced levels share the same plane timing. */
typedef struct qpx_image_file_plane_times_request_v1 {
    uint32_t struct_size,reserved;
    qpx_image_file_pyramid_request_v8 pyramid;
    const double* plane_times_seconds;
    uint64_t plane_count;
} qpx_image_file_plane_times_request_v1;

typedef struct qpx_image_color_request_v9 {
    uint32_t struct_size,icc_layout;
    qpx_image_writer_request_v1 image;
    /* Original ICC bytes borrowed for this call, at most QPX_READER_ICC_MAX_BYTES.
     * icc_layout is QPX_READER_ICC_RGB or QPX_READER_ICC_STRAIGHT_RGBA.
     * The image contains every native channel in its original order. */
    const uint8_t* icc_profile;
    uint64_t icc_profile_bytes;
} qpx_image_color_request_v9;

typedef struct qpx_image_color_api_v9 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_image_color_request_v9*,qpx_reader_text_v1*);
} qpx_image_color_api_v9;

typedef struct qpx_image_preview_request_v10 {
    uint32_t struct_size,reserved;
    uint64_t width,height,max_output_bytes;
    /* Output-level micrometres per pixel, or zero for an unknown axis. */
    double pitch_x,pitch_y;
    /* Packed RGBA8 display snapshot. Every pixel must be opaque. The bytes
     * are display codes, independent of the reader's native sample types. */
    const uint8_t* rgba;
    uint64_t rgba_bytes;
    qpx_reader_cancel_v1 cancel;
    void* context;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *sink)(void*,const char*,uint64_t count);
    /* Use borrowed buffers and callbacks only on the encode thread. */
} qpx_image_preview_request_v10;

typedef struct qpx_image_preview_api_v10 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_image_preview_request_v10*,qpx_reader_text_v1*);
} qpx_image_preview_api_v10;

QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_writer_entry_v1(uint32_t requested_abi,qpx_image_writer_api_v1*,qpx_reader_text_v1*);
QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_directory_entry_v2(uint32_t requested_abi,qpx_image_directory_api_v2*,qpx_reader_text_v1*);
QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_stack_entry_v3(uint32_t requested_abi,qpx_image_stack_api_v3*,qpx_reader_text_v1*);
QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_file_stack_entry_v4(uint32_t requested_abi,qpx_image_file_stack_api_v4*,qpx_reader_text_v1*);
QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_timed_stack_entry_v5(uint32_t requested_abi,qpx_image_timed_stack_api_v5*,qpx_reader_text_v1*);
QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_timed_directory_entry_v6(uint32_t requested_abi,qpx_image_timed_directory_api_v6*,qpx_reader_text_v1*);
QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_pyramid_entry_v7(uint32_t requested_abi,qpx_image_pyramid_api_v7*,qpx_reader_text_v1*);
QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_directory_plane_times_encode_v1(const qpx_image_directory_plane_times_request_v1*,qpx_reader_text_v1*);
QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_directory_scaled_pyramid_encode_v1(const qpx_image_directory_scaled_pyramid_request_v1*,qpx_reader_text_v1*);
QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_file_pyramid_entry_v8(uint32_t requested_abi,qpx_image_file_pyramid_api_v8*,qpx_reader_text_v1*);
QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_file_plane_times_encode_v1(const qpx_image_file_plane_times_request_v1*,qpx_reader_text_v1*);
QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_color_entry_v9(uint32_t requested_abi,qpx_image_color_api_v9*,qpx_reader_text_v1*);
QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_image_preview_entry_v10(uint32_t requested_abi,qpx_image_preview_api_v10*,qpx_reader_text_v1*);

#ifdef __cplusplus
}
#endif
#endif

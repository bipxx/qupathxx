// SPDX-License-Identifier: AGPL-3.0-only
#ifndef QUPATHXX_MATRIX_SPATIAL_PLUGIN_H
#define QUPATHXX_MATRIX_SPATIAL_PLUGIN_H
#include "format_plugin.h"

#ifdef __cplusplus
extern "C" {
#endif

// Optional ABI5 extension. The module exports qpx_matrix_spatial_entry_v1.
// Use the same matrix handle, lease, cancellation and observation-axis order.
#define QPX_MATRIX_SPATIAL_ABI_V1 1u
#define QPX_MATRIX_SPATIAL_FRAME_BYTES_V1 4096u
#define QPX_MATRIX_SPATIAL_PAGE_V1 64u

typedef struct qpx_matrix_position_v1 {
    double x, y;
} qpx_matrix_position_v1;

typedef struct qpx_matrix_position_buffer_v1 {
    uint32_t struct_size, reserved;
    qpx_matrix_position_v1* positions;
    uint64_t capacity, written;
} qpx_matrix_position_buffer_v1;

typedef struct qpx_matrix_spatial_api_v1 {
    uint32_t struct_size, abi_version;
    // Copy the native canonical frame JSON into the caller-owned text buffer.
    qpx_reader_status_v1 (QPX_FORMAT_CALL *frame)(void*, qpx_reader_text_v1*,
        qpx_reader_cancel_v1, qpx_reader_text_v1*);
    // Fill a contiguous page of finite binary64 XY positions by observation index.
    qpx_reader_status_v1 (QPX_FORMAT_CALL *positions)(void*, const qpx_matrix_values_request_v1*,
        qpx_matrix_position_buffer_v1*, qpx_reader_cancel_v1, qpx_reader_text_v1*);
} qpx_matrix_spatial_api_v1;

typedef qpx_reader_status_v1 (QPX_FORMAT_CALL *qpx_matrix_spatial_entry_fn_v1)(
    uint32_t, qpx_matrix_spatial_api_v1*, qpx_reader_text_v1*);

#ifdef __cplusplus
}
#endif
#endif

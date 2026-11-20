// SPDX-License-Identifier: AGPL-3.0-only
#ifndef QUPATHXX_MATRIX_LINK_PLUGIN_H
#define QUPATHXX_MATRIX_LINK_PLUGIN_H
#include "format_plugin.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Optional directory matrix ABI4 extension. Links follow the observation
 * axis and are scoped to the same open handle and guarded directory source. */
#define QPX_MATRIX_LINK_ABI_V1 1u
#define QPX_MATRIX_LINK_ABI_V2 2u
#define QPX_MATRIX_LINK_PAGE_V1 64u
#define QPX_MATRIX_LINK_REGION_BYTES_V1 256u
#define QPX_MATRIX_LINK_UNSIGNED_V1 1u
#define QPX_MATRIX_LINK_SIGNED_V1 2u
#define QPX_MATRIX_LINK_UTF8_V2 3u
#define QPX_MATRIX_LINK_INSTANCE_BYTES_V2 256u

typedef struct qpx_matrix_link_v1 {
    uint64_t index,region_offset,region_size,instance_bits;
    uint32_t instance_type,reserved;
    /* Signed instances use the two's complement int64 representation. */
} qpx_matrix_link_v1;

typedef struct qpx_matrix_link_buffer_v1 {
    uint32_t struct_size,reserved;
    qpx_matrix_link_v1* rows;
    uint64_t capacity,written;
    qpx_reader_text_v1 text;
    /* Nonempty UTF-8 region IDs are packed in row order. On BUFFER_TOO_SMALL
     * return the required counts without writing rows or region text. */
} qpx_matrix_link_buffer_v1;

typedef struct qpx_matrix_link_api_v1 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *links)(void*,const qpx_matrix_values_request_v1*,
        qpx_matrix_link_buffer_v1*,qpx_reader_cancel_v1,qpx_reader_text_v1*);
} qpx_matrix_link_api_v1;

typedef qpx_reader_status_v1 (QPX_FORMAT_CALL *qpx_matrix_link_entry_fn_v1)(
    uint32_t,qpx_matrix_link_api_v1*,qpx_reader_text_v1*);

/* qpx_matrix_link_entry_v2 uses the same table and buffer layouts. Numeric
 * rows keep the original representation. For UTF8 rows, instance_bits is the
 * nonzero byte count of the instance text immediately after that row's region
 * text. The next region follows it with no padding. */
typedef qpx_matrix_link_entry_fn_v1 qpx_matrix_link_entry_fn_v2;

#ifdef __cplusplus
}
#endif
#endif

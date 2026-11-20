#ifndef QUPATHXX_MATRIX_WRITER_PLUGIN_H
#define QUPATHXX_MATRIX_WRITER_PLUGIN_H
#include <qupathxx/format_plugin.h>

#define QPX_MATRIX_WRITER_ABI_V1 1u

#ifdef __cplusplus
extern "C" {
#endif

typedef struct qpx_matrix_writer_axis_v1 {
    qpx_reader_string_v1 id,name,type;
} qpx_matrix_writer_axis_v1;

typedef struct qpx_matrix_writer_stored_v1 {
    uint64_t observation,feature;
    /* Exact UInt64 count or finite IEEE-754 binary64 bits. */
    uint64_t value;
} qpx_matrix_writer_stored_v1;

typedef struct qpx_matrix_writer_request_v1 {
    uint32_t struct_size,value_type;
    uint64_t observations,features,entries;
    qpx_reader_string_v1 staging_path,continuous_domain;
    qpx_reader_cancel_v1 cancel;
    void* context;
    /* Each callback fills exactly count host rows. Axis text remains borrowed
     * until the next axis callback and is consumed before the next page.
     * Entries are ordered strictly by observation then feature. */
    qpx_reader_status_v1 (QPX_FORMAT_CALL *axis)(void*,uint32_t axis,uint64_t first,
        uint64_t count,qpx_matrix_writer_axis_v1* rows);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *stored)(void*,uint64_t first,
        uint64_t count,qpx_matrix_writer_stored_v1* rows);
    /* Optional paged spatial XY pairs in observation order. */
    qpx_reader_status_v1 (QPX_FORMAT_CALL *spatial)(void*,uint64_t first,
        uint64_t count,double* interleaved_xy);
    /* Caller owns staging and publication. The writer creates only a new
     * staging file. Failed calls may leave that staging file incomplete. */
} qpx_matrix_writer_request_v1;

typedef struct qpx_matrix_writer_api_v1 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_matrix_writer_request_v1*,qpx_reader_text_v1*);
} qpx_matrix_writer_api_v1;

QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_matrix_writer_entry_v1(uint32_t requested_abi,qpx_matrix_writer_api_v1*,qpx_reader_text_v1*);

#ifdef __cplusplus
}
#endif
#endif

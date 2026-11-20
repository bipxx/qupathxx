#ifndef QUPATHXX_LABEL_WRITER_PLUGIN_H
#define QUPATHXX_LABEL_WRITER_PLUGIN_H
#include <qupathxx/format_plugin.h>

#define QPX_LABEL_WRITER_ABI_V1 1u
#define QPX_FORMAT_LABEL_WRITER 5u

#ifdef __cplusplus
extern "C" {
#endif

typedef struct qpx_label_writer_request_v1 {
    uint32_t struct_size,bits_per_sample,signed_samples,reserved;
    uint64_t width,height,max_output_bytes;
    /* Both zero when uncalibrated, otherwise positive micrometres per pixel. */
    double pitch_x,pitch_y;
    /* Bounded ASCII JSON describing the exact host frame and interpretation. */
    qpx_reader_string_v1 description;
    qpx_reader_cancel_v1 cancel;
    void* context;
    /* Consecutive row-major pages of 1..8192 samples, starting at zero.
     * Signed samples carry sign-extended two's-complement bits. */
    qpx_reader_status_v1 (QPX_FORMAT_CALL *samples)(void*,uint64_t first,
        uint64_t count,uint64_t* values);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *sink)(void*,const char*,uint64_t count);
    /* Call synchronously from the encode thread and consume borrowed data
     * before returning. Host commits only after successful encoding. */
} qpx_label_writer_request_v1;

typedef struct qpx_label_writer_api_v1 {
    uint32_t struct_size,abi_version;
    qpx_reader_status_v1 (QPX_FORMAT_CALL *describe)(qpx_format_info_v1*,qpx_reader_text_v1*);
    qpx_reader_status_v1 (QPX_FORMAT_CALL *encode)(const qpx_label_writer_request_v1*,qpx_reader_text_v1*);
} qpx_label_writer_api_v1;

QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL
qpx_label_writer_entry_v1(uint32_t requested_abi,qpx_label_writer_api_v1*,qpx_reader_text_v1*);

#ifdef __cplusplus
}
#endif
#endif

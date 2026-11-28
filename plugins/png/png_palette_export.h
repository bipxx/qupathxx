/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef QUPATHXX_PNG_PALETTE_EXPORT_H
#define QUPATHXX_PNG_PALETTE_EXPORT_H
#include <qupathxx/reader_plugin.h>

/* Optional PNG reader callback. The complete PLTE and tRNS payloads are
 * copied into caller-owned storage from the decoded native source handle.
 * A non-indexed source has zero counts and depth. */
typedef struct qpx_png_palette_v1 {
    uint32_t struct_size, bit_depth, color_count, alpha_count;
    uint8_t rgb[3 * 256], alpha[256];
} qpx_png_palette_v1;

typedef qpx_reader_status_v1 (QPX_READER_CALL *qpx_reader_png_palette_fn_v1)(
    void*, qpx_png_palette_v1*, qpx_reader_cancel_v1, qpx_reader_text_v1*);
#endif

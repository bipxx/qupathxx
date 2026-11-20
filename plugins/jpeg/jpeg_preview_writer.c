/* SPDX-License-Identifier: AGPL-3.0-only */
#include <qupathxx/image_writer_plugin.h>
#include "jpeg_memory_backend.h"
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define JPEG_INTERNALS
#include <jpeglib.h>

typedef struct Encode {
    qpx_jpeg_memory memory;
    struct jpeg_compress_struct jpeg;
    struct jpeg_error_mgr errors;
    struct jpeg_destination_mgr destination;
    jmp_buf jump;
    const qpx_image_preview_request_v10* request;
    uint64_t bytes;
    JOCTET buffer[16384];
} Encode;

static int copy_text(qpx_reader_text_v1* out, const char* text) {
    const size_t size = strlen(text);
    out->size = size;
    if (size > out->capacity || (size && !out->data)) return 0;
    if (size) memcpy(out->data, text, size);
    return 1;
}

static qpx_reader_status_v1 report(qpx_reader_text_v1* error, qpx_reader_status_v1 status, const char* text) {
    return error && !copy_text(error, text) ? QPX_READER_BUFFER_TOO_SMALL : status;
}

static void fail(Encode* e, qpx_reader_status_v1 status, const char* text) {
    qpx_jpeg_memory_error(&e->memory, status, text);
    longjmp(e->jump, 1);
}

static void error_exit(j_common_ptr common) {
    Encode* e = (Encode*)common->client_data;
    if (e->memory.status == QPX_READER_OK) {
        char text[JMSG_LENGTH_MAX];
        (*common->err->format_message)(common, text);
        qpx_jpeg_memory_error(&e->memory, QPX_READER_IO_ERROR, text);
    }
    longjmp(e->jump, 1);
}

static void emit_message(j_common_ptr common, int level) {
    if (level < 0) error_exit(common);
}

static void checkpoint(Encode* e) {
    const qpx_reader_cancel_v1 cancel = e->request->cancel;
    if (cancel.is_cancelled && cancel.is_cancelled(cancel.context))
        fail(e, QPX_READER_CANCELLED, "JPEG preview cancelled");
}

static void write_bytes(Encode* e, size_t count) {
    qpx_reader_status_v1 status;
    if (!count) return;
    checkpoint(e);
    if (count > e->request->max_output_bytes - e->bytes)
        fail(e, QPX_READER_INVALID_REQUEST, "JPEG preview exceeds the output byte limit");
    status = e->request->sink(e->request->context, (const char*)e->buffer, count);
    if (status != QPX_READER_OK) fail(e, status, "JPEG preview output sink refused");
    e->bytes += count;
}

static void destination_init(j_compress_ptr jpeg) {
    Encode* e = (Encode*)jpeg->client_data;
    e->destination.next_output_byte = e->buffer;
    e->destination.free_in_buffer = sizeof e->buffer;
}

static boolean destination_flush(j_compress_ptr jpeg) {
    Encode* e = (Encode*)jpeg->client_data;
    write_bytes(e, sizeof e->buffer);
    destination_init(jpeg);
    return TRUE;
}

static void destination_finish(j_compress_ptr jpeg) {
    Encode* e = (Encode*)jpeg->client_data;
    write_bytes(e, sizeof e->buffer - e->destination.free_in_buffer);
}

static UINT16 density(double pitch) {
    double rounded;
    if (!pitch) return 0;
    rounded = round(10000 / pitch);
    if (rounded < 1 || rounded > UINT16_MAX || fabs(10000 / rounded / pitch - 1) > 1e-4) return 0;
    return (UINT16)rounded;
}

static void set_density(j_compress_ptr jpeg, double pitch_x, double pitch_y) {
    const UINT16 x = density(pitch_x), y = density(pitch_y);
    double ratio;
    UINT16 numerator, denominator;
    if (x && y) {
        jpeg->density_unit = 2; /* Pixels per centimetre. */
        jpeg->X_density = x;
        jpeg->Y_density = y;
        return;
    }
    if (!pitch_x || !pitch_y) return;
    ratio = pitch_x < pitch_y ? pitch_y / pitch_x : pitch_x / pitch_y;
    if (ratio > UINT16_MAX) return;
    /* Preserve known pixel aspect when absolute density cannot fit JFIF. */
    denominator = (UINT16)floor(UINT16_MAX / ratio);
    numerator = (UINT16)round(ratio * denominator);
    jpeg->X_density = pitch_x < pitch_y ? numerator : denominator;
    jpeg->Y_density = pitch_x < pitch_y ? denominator : numerator;
}

static void encode_pixels(Encode* e) {
    const qpx_image_preview_request_v10* request = e->request;
    int component;
    e->jpeg.err = jpeg_std_error(&e->errors);
    e->errors.error_exit = error_exit;
    e->errors.emit_message = emit_message;
    e->jpeg.client_data = e;
    checkpoint(e);
    jpeg_create_compress(&e->jpeg);
    e->destination.init_destination = destination_init;
    e->destination.empty_output_buffer = destination_flush;
    e->destination.term_destination = destination_finish;
    e->jpeg.dest = &e->destination;
    e->jpeg.image_width = (JDIMENSION)request->width;
    e->jpeg.image_height = (JDIMENSION)request->height;
    e->jpeg.input_components = 4;
    e->jpeg.in_color_space = JCS_EXT_RGBA;
    jpeg_set_defaults(&e->jpeg);
    jpeg_set_quality(&e->jpeg, 95, TRUE);
    for (component = 0; component < e->jpeg.num_components; ++component) {
        e->jpeg.comp_info[component].h_samp_factor = 1;
        e->jpeg.comp_info[component].v_samp_factor = 1;
    }
    set_density(&e->jpeg, request->pitch_x, request->pitch_y);
    jpeg_start_compress(&e->jpeg, TRUE);
    while (e->jpeg.next_scanline < e->jpeg.image_height) {
        const uint8_t* row = request->rgba + (uint64_t)e->jpeg.next_scanline * request->width * 4;
        JSAMPROW input = (JSAMPROW)row; /* libjpeg reads the borrowed scanline. */
        uint64_t x;
        checkpoint(e);
        for (x = 0; x < request->width; ++x)
            if (row[x * 4 + 3] != 255)
                fail(e, QPX_READER_INVALID_REQUEST, "JPEG preview requires an opaque crop without padding");
        if (jpeg_write_scanlines(&e->jpeg, &input, 1) != 1)
            fail(e, QPX_READER_IO_ERROR, "JPEG preview scanline did not finish");
    }
    jpeg_finish_compress(&e->jpeg);
    checkpoint(e);
}

static qpx_reader_status_v1 QPX_FORMAT_CALL encode(const qpx_image_preview_request_v10* request,
                                                    qpx_reader_text_v1* error) {
    Encode* e;
    qpx_reader_status_v1 status;
    if (!request || request->struct_size != sizeof(*request) || request->reserved || !request->sink || !request->rgba ||
        !request->width || !request->height || request->width > JPEG_MAX_DIMENSION || request->height > JPEG_MAX_DIMENSION ||
        request->rgba_bytes != request->width * request->height * 4 || request->rgba_bytes > UINT64_C(256) * 1024 * 1024 ||
        !request->max_output_bytes || request->max_output_bytes > UINT64_C(512) * 1024 * 1024 ||
        !isfinite(request->pitch_x) || request->pitch_x < 0 || !isfinite(request->pitch_y) || request->pitch_y < 0)
        return report(error, QPX_READER_INVALID_REQUEST, "Invalid JPEG preview writer request");
    e = (Encode*)calloc(1, sizeof(*e));
    if (!e) return report(error, QPX_READER_INTERNAL_ERROR, "JPEG preview allocation failed");
    e->request = request;
    e->memory.limit = UINT64_C(64) * 1024 * 1024;
    e->memory.used = sizeof(*e);
    /* Keep all mutable state on the heap and catch codec jumps inside C. */
    if (setjmp(e->jump) == 0) encode_pixels(e);
    if (e->jpeg.mem) jpeg_destroy_compress(&e->jpeg);
    status = report(error, e->memory.status, e->memory.error);
    free(e);
    return status;
}

static qpx_reader_status_v1 QPX_FORMAT_CALL describe(qpx_format_info_v1* out,qpx_reader_text_v1* error) {
    int complete;
    if (!out || out->struct_size != sizeof(*out))
        return report(error, QPX_READER_INVALID_REQUEST, "Invalid JPEG preview writer descriptor");
    out->abi_version = QPX_IMAGE_WRITER_ABI_V10;
    out->domain = QPX_FORMAT_IMAGE_WRITER;
    out->reserved = 0;
    complete = copy_text(&out->provider_id, "org.qupathxx.jpeg-preview-writer");
    complete &= copy_text(&out->format_id, "jpeg-preview");
    complete &= copy_text(&out->display_name, "JPEG review crop writer");
    complete &= copy_text(&out->version, "1.0.0");
    complete &= copy_text(&out->contract, "jpeg-jfif-rgb8-preview/1");
    complete &= copy_text(&out->profile, "windows-x64-msvc1944-release-md");
    return report(error, complete ? QPX_READER_OK : QPX_READER_BUFFER_TOO_SMALL, "");
}

QPX_FORMAT_EXPORT qpx_reader_status_v1 QPX_FORMAT_CALL qpx_image_preview_entry_v10(
    uint32_t abi, qpx_image_preview_api_v10* out, qpx_reader_text_v1* error) {
    if (abi != QPX_IMAGE_WRITER_ABI_V10)
        return report(error, QPX_READER_UNSUPPORTED, "Unsupported JPEG preview writer ABI");
    if (!out || out->struct_size != sizeof(*out))
        return report(error, QPX_READER_INVALID_REQUEST, "Invalid JPEG preview writer API table");
    out->abi_version = abi;
    out->describe = describe;
    out->encode = encode;
    return report(error, QPX_READER_OK, "");
}

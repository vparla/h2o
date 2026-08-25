/*
 * Copyright (c) 2026 Vinny Parla
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to
 * deal in the Software without restriction, including without limitation the
 * rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
 * sell copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 * IN THE SOFTWARE.
 */
#ifndef h2o__capsule_h
#define h2o__capsule_h

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define H2O_CAPSULE_HEADER_MAX_SIZE 16
#define H2O_CAPSULE_MAX_VALUE (UINT64_C(4611686018427387903))

typedef enum en_h2o_capsule_parser_callback_result_t {
    H2O_CAPSULE_PARSER_CALLBACK_PROCESS,
    H2O_CAPSULE_PARSER_CALLBACK_SKIP,
    H2O_CAPSULE_PARSER_CALLBACK_PAUSE,
    H2O_CAPSULE_PARSER_CALLBACK_ERROR
} h2o_capsule_parser_callback_result_t;

typedef enum en_h2o_capsule_parser_result_t {
    /** All available input was consumed without reaching a pause or error. */
    H2O_CAPSULE_PARSER_OK,
    /** A callback paused the parser after accepting the current callback event. */
    H2O_CAPSULE_PARSER_BACKPRESSURE,
    /** The parser arguments or callback table are invalid. */
    H2O_CAPSULE_PARSER_MALFORMED,
    /** End of stream was reached in the middle of a Capsule type, length, or payload. */
    H2O_CAPSULE_PARSER_TRUNCATED,
    /** A callback rejected the Capsule; the parser remains failed. */
    H2O_CAPSULE_PARSER_CALLBACK_FAILURE
} h2o_capsule_parser_result_t;

typedef struct st_h2o_capsule_parser_callbacks_t {
    h2o_capsule_parser_callback_result_t (*on_start)(void *ctx, uint64_t type, uint64_t length);
    h2o_capsule_parser_callback_result_t (*on_data)(void *ctx, uint64_t type, const uint8_t *src, size_t len);
    h2o_capsule_parser_callback_result_t (*on_end)(void *ctx, uint64_t type);
} h2o_capsule_parser_callbacks_t;

typedef struct st_h2o_capsule_parser_t {
    const h2o_capsule_parser_callbacks_t *callbacks;
    void *callback_ctx;
    uint64_t type;
    uint64_t length;
    uint64_t remaining;
    uint8_t varint[8];
    uint8_t varint_size;
    uint8_t varint_expected;
    uint8_t state;
    unsigned skip : 1;
} h2o_capsule_parser_t;

/**
 * Initializes a constant-memory Capsule parser. The parser does not allocate storage for Capsule payloads. The callback table must
 * remain valid for the lifetime of the parser.
 */
void h2o_capsule_parser_init(h2o_capsule_parser_t *parser, const h2o_capsule_parser_callbacks_t *callbacks, void *callback_ctx);

/**
 * Consumes Capsule Protocol bytes from `*src` through `end`, advancing `*src` for every accepted byte. `is_end_stream` indicates
 * that no additional bytes will follow. A callback can skip the remainder of the current Capsule without buffering it, pause after
 * accepting the current event, or fail the parser. Once callback failure is returned, the parser remains failed.
 */
h2o_capsule_parser_result_t h2o_capsule_parser_feed(h2o_capsule_parser_t *parser, const uint8_t **src, const uint8_t *end,
                                                    int is_end_stream);

/**
 * Encodes a Capsule Type and Capsule Length using QUIC variable-length integers.
 * Returns the number of bytes written, or zero if either value is greater than 2^62 - 1.
 */
size_t h2o_capsule_encode_header(uint8_t *dst, uint64_t type, uint64_t length);

#ifdef __cplusplus
}
#endif

#endif

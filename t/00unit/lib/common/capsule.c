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
#include <stdint.h>
#include <string.h>
#include "../../test.h"

struct parser_test_ctx {
    size_t start_count;
    size_t data_count;
    size_t end_count;
    uint64_t type;
    uint64_t length;
    uint8_t data[32];
    size_t data_size;
    h2o_capsule_parser_callback_result_t start_result;
    h2o_capsule_parser_callback_result_t data_result;
    h2o_capsule_parser_callback_result_t end_result;
};

static h2o_capsule_parser_callback_result_t on_start(void *_ctx, uint64_t type, uint64_t length)
{
    struct parser_test_ctx *ctx = _ctx;
    ++ctx->start_count;
    ctx->type = type;
    ctx->length = length;
    return ctx->start_result;
}

static h2o_capsule_parser_callback_result_t on_data(void *_ctx, uint64_t type, const uint8_t *src, size_t len)
{
    struct parser_test_ctx *ctx = _ctx;
    ok(type == ctx->type);
    assert(ctx->data_size + len <= sizeof(ctx->data));
    memcpy(ctx->data + ctx->data_size, src, len);
    ctx->data_size += len;
    ++ctx->data_count;
    return ctx->data_result;
}

static h2o_capsule_parser_callback_result_t on_end(void *_ctx, uint64_t type)
{
    struct parser_test_ctx *ctx = _ctx;
    ok(type == ctx->type);
    ++ctx->end_count;
    return ctx->end_result;
}

static const h2o_capsule_parser_callbacks_t parser_callbacks = {on_start, on_data, on_end};

static void test_encode_header(void)
{
    static const struct {
        uint64_t type;
        uint64_t length;
        uint8_t encoded[H2O_CAPSULE_HEADER_MAX_SIZE];
        size_t encoded_length;
    } cases[] = {
        {0, 0, {0x00, 0x00}, 2},
        {63, 63, {0x3f, 0x3f}, 2},
        {64, 16383, {0x40, 0x40, 0x7f, 0xff}, 4},
        {16384, 1073741823, {0x80, 0x00, 0x40, 0x00, 0xbf, 0xff, 0xff, 0xff}, 8},
        {1073741824, UINT64_C(4611686018427387903),
         {0xc0, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}, 16},
    };

    for (size_t i = 0; i != PTLS_ELEMENTSOF(cases); ++i) {
        uint8_t encoded[H2O_CAPSULE_HEADER_MAX_SIZE];
        memset(encoded, 0xa5, sizeof(encoded));
        size_t encoded_length = h2o_capsule_encode_header(encoded, cases[i].type, cases[i].length);
        ok(encoded_length == cases[i].encoded_length);
        ok(memcmp(encoded, cases[i].encoded, cases[i].encoded_length) == 0);
    }

    uint8_t encoded[H2O_CAPSULE_HEADER_MAX_SIZE];
    memset(encoded, 0xa5, sizeof(encoded));
    ok(h2o_capsule_encode_header(NULL, 0, 0) == 0);
    ok(h2o_capsule_encode_header(encoded, UINT64_C(4611686018427387904), 0) == 0);
    ok(h2o_capsule_encode_header(encoded, 0, UINT64_C(4611686018427387904)) == 0);
}

static void test_parse_fragmented(void)
{
    uint8_t encoded[H2O_CAPSULE_HEADER_MAX_SIZE + 3];
    size_t encoded_length = h2o_capsule_encode_header(encoded, 64, 3);
    memcpy(encoded + encoded_length, "abc", 3);
    encoded_length += 3;

    struct parser_test_ctx ctx = {};
    h2o_capsule_parser_t parser;
    h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);

    for (size_t i = 0; i != encoded_length; ++i) {
        const uint8_t *src = encoded + i;
        const uint8_t *end = src + 1;
        ok(h2o_capsule_parser_feed(&parser, &src, end, i + 1 == encoded_length) == H2O_CAPSULE_PARSER_OK);
        ok(src == end);
    }

    ok(ctx.start_count == 1);
    ok(ctx.data_count == 3);
    ok(ctx.end_count == 1);
    ok(ctx.type == 64);
    ok(ctx.length == 3);
    ok(ctx.data_size == 3);
    ok(memcmp(ctx.data, "abc", 3) == 0);
}

static void test_empty_and_concatenated(void)
{
    uint8_t encoded[H2O_CAPSULE_HEADER_MAX_SIZE * 2 + 3];
    size_t encoded_length = h2o_capsule_encode_header(encoded, 1, 0);
    encoded_length += h2o_capsule_encode_header(encoded + encoded_length, 64, 3);
    memcpy(encoded + encoded_length, "abc", 3);
    encoded_length += 3;

    struct parser_test_ctx ctx = {};
    h2o_capsule_parser_t parser;
    h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
    const uint8_t *src = encoded;

    ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 1) == H2O_CAPSULE_PARSER_OK);
    ok(src == encoded + encoded_length);
    ok(ctx.start_count == 2);
    ok(ctx.data_count == 1);
    ok(ctx.end_count == 2);
    ok(ctx.data_size == 3);
    ok(memcmp(ctx.data, "abc", 3) == 0);
}

static void test_terminal_results(void)
{
    static const struct {
        uint8_t encoded[4];
        size_t size;
        h2o_capsule_parser_result_t expected;
    } cases[] = {
        {{0x40}, 1, H2O_CAPSULE_PARSER_TRUNCATED},
        {{0x00, 0x40}, 2, H2O_CAPSULE_PARSER_TRUNCATED},
        {{0x00, 0x03, 'a', 'b'}, 4, H2O_CAPSULE_PARSER_TRUNCATED},
    };

    for (size_t i = 0; i != PTLS_ELEMENTSOF(cases); ++i) {
        struct parser_test_ctx ctx = {};
        h2o_capsule_parser_t parser;
        h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
        const uint8_t *src = cases[i].encoded;
        ok(h2o_capsule_parser_feed(&parser, &src, cases[i].encoded + cases[i].size, 1) == cases[i].expected);
        ok(src == cases[i].encoded + cases[i].size);
    }

    struct parser_test_ctx ctx = {};
    h2o_capsule_parser_t parser;
    h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
    ok(h2o_capsule_parser_feed(&parser, NULL, NULL, 0) == H2O_CAPSULE_PARSER_MALFORMED);
}

static void test_skip(void)
{
    uint8_t encoded[H2O_CAPSULE_HEADER_MAX_SIZE + 4];
    size_t encoded_length = h2o_capsule_encode_header(encoded, H2O_CAPSULE_MAX_VALUE, H2O_CAPSULE_MAX_VALUE);
    memcpy(encoded + encoded_length, "abcd", 4);
    encoded_length += 4;

    struct parser_test_ctx ctx = {.start_result = H2O_CAPSULE_PARSER_CALLBACK_SKIP};
    h2o_capsule_parser_t parser;
    h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
    const uint8_t *src = encoded;
    ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 0) == H2O_CAPSULE_PARSER_OK);
    ok(src == encoded + encoded_length);
    ok(ctx.start_count == 1);
    ok(ctx.data_count == 0);
    ok(ctx.end_count == 0);
    ok(parser.remaining == H2O_CAPSULE_MAX_VALUE - 4);
    ok(sizeof(parser) <= 128);

    encoded_length = h2o_capsule_encode_header(encoded, 7, 3);
    memcpy(encoded + encoded_length, "abc", 3);
    encoded_length += 3;
    ctx = (struct parser_test_ctx){.data_result = H2O_CAPSULE_PARSER_CALLBACK_SKIP};
    h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
    src = encoded;
    const uint8_t *first_end = encoded + encoded_length - 2;
    ok(h2o_capsule_parser_feed(&parser, &src, first_end, 0) == H2O_CAPSULE_PARSER_OK);
    ok(src == first_end);
    ok(ctx.data_count == 1);
    ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 1) == H2O_CAPSULE_PARSER_OK);
    ok(src == encoded + encoded_length);
    ok(ctx.data_count == 1);
    ok(ctx.end_count == 0);
}

static void test_pause(void)
{
    uint8_t encoded[H2O_CAPSULE_HEADER_MAX_SIZE + 3];
    size_t encoded_length = h2o_capsule_encode_header(encoded, 7, 3);
    memcpy(encoded + encoded_length, "abc", 3);
    encoded_length += 3;

    struct parser_test_ctx ctx = {.start_result = H2O_CAPSULE_PARSER_CALLBACK_PAUSE};
    h2o_capsule_parser_t parser;
    h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
    const uint8_t *src = encoded;
    ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 1) == H2O_CAPSULE_PARSER_BACKPRESSURE);
    ok(src > encoded && src < encoded + encoded_length);
    ctx.start_result = H2O_CAPSULE_PARSER_CALLBACK_PROCESS;
    ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 1) == H2O_CAPSULE_PARSER_OK);
    ok(ctx.start_count == 1);
    ok(ctx.data_count == 1);
    ok(ctx.end_count == 1);

    ctx = (struct parser_test_ctx){.data_result = H2O_CAPSULE_PARSER_CALLBACK_PAUSE};
    h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
    src = encoded;
    ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 1) == H2O_CAPSULE_PARSER_BACKPRESSURE);
    ok(src == encoded + encoded_length);
    ctx.data_result = H2O_CAPSULE_PARSER_CALLBACK_PROCESS;
    ok(h2o_capsule_parser_feed(&parser, &src, src, 1) == H2O_CAPSULE_PARSER_OK);
    ok(ctx.data_count == 1);
    ok(ctx.end_count == 1);

    encoded_length = h2o_capsule_encode_header(encoded, 7, 0);
    encoded_length += h2o_capsule_encode_header(encoded + encoded_length, 8, 0);
    ctx = (struct parser_test_ctx){.end_result = H2O_CAPSULE_PARSER_CALLBACK_PAUSE};
    h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
    src = encoded;
    ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 1) == H2O_CAPSULE_PARSER_BACKPRESSURE);
    ok(src > encoded && src < encoded + encoded_length);
    ctx.end_result = H2O_CAPSULE_PARSER_CALLBACK_PROCESS;
    ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 1) == H2O_CAPSULE_PARSER_OK);
    ok(ctx.start_count == 2);
    ok(ctx.end_count == 2);
}

static void test_callback_failure(void)
{
    uint8_t encoded[H2O_CAPSULE_HEADER_MAX_SIZE + 1];
    size_t encoded_length = h2o_capsule_encode_header(encoded, 7, 1);
    encoded[encoded_length++] = 'a';

    for (size_t callback_index = 0; callback_index != 4; ++callback_index) {
        struct parser_test_ctx ctx = {};
        if (callback_index == 0)
            ctx.start_result = H2O_CAPSULE_PARSER_CALLBACK_ERROR;
        else if (callback_index == 1)
            ctx.data_result = H2O_CAPSULE_PARSER_CALLBACK_ERROR;
        else if (callback_index == 2)
            ctx.end_result = H2O_CAPSULE_PARSER_CALLBACK_ERROR;
        else
            ctx.start_result = (h2o_capsule_parser_callback_result_t)99;
        h2o_capsule_parser_t parser;
        h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
        const uint8_t *src = encoded;
        ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 1) == H2O_CAPSULE_PARSER_CALLBACK_FAILURE);
        ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 1) == H2O_CAPSULE_PARSER_CALLBACK_FAILURE);
    }
}

static void encode_quicint_with_width(uint8_t *dst, uint64_t value, size_t width)
{
    for (size_t i = width; i != 0; --i) {
        dst[i - 1] = value;
        value >>= 8;
    }
    switch (width) {
    case 1:
        break;
    case 2:
        dst[0] |= 0x40;
        break;
    case 4:
        dst[0] |= 0x80;
        break;
    case 8:
        dst[0] |= 0xc0;
        break;
    default:
        assert(!"invalid QUIC variable-length integer width");
    }
}

static void test_varint_widths_and_fragmentation(void)
{
    static const uint64_t values[] = {0,
                                      63,
                                      64,
                                      16383,
                                      16384,
                                      UINT64_C(1073741823),
                                      UINT64_C(1073741824),
                                      H2O_CAPSULE_MAX_VALUE};

    for (size_t i = 0; i != PTLS_ELEMENTSOF(values); ++i) {
        uint8_t encoded[H2O_CAPSULE_HEADER_MAX_SIZE];
        size_t encoded_length = h2o_capsule_encode_header(encoded, values[i], values[i]);
        struct parser_test_ctx ctx = {.start_result = H2O_CAPSULE_PARSER_CALLBACK_SKIP};
        h2o_capsule_parser_t parser;
        h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
        for (size_t off = 0; off != encoded_length; ++off) {
            const uint8_t *src = encoded + off;
            ok(h2o_capsule_parser_feed(&parser, &src, src + 1, 0) == H2O_CAPSULE_PARSER_OK);
            ok(src == encoded + off + 1);
        }
        ok(ctx.start_count == 1);
        ok(ctx.type == values[i]);
        ok(ctx.length == values[i]);
        ok(parser.remaining == values[i]);
    }

    static const size_t widths[] = {1, 2, 4, 8};
    for (size_t ti = 0; ti != PTLS_ELEMENTSOF(widths); ++ti) {
        for (size_t li = 0; li != PTLS_ELEMENTSOF(widths); ++li) {
            uint8_t encoded[H2O_CAPSULE_HEADER_MAX_SIZE];
            encode_quicint_with_width(encoded, 0, widths[ti]);
            encode_quicint_with_width(encoded + widths[ti], 0, widths[li]);
            size_t encoded_length = widths[ti] + widths[li];
            struct parser_test_ctx ctx = {};
            h2o_capsule_parser_t parser;
            h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
            const uint8_t *src = encoded;
            ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 1) == H2O_CAPSULE_PARSER_OK);
            ok(src == encoded + encoded_length);
            ok(ctx.start_count == 1);
            ok(ctx.end_count == 1);
            ok(ctx.type == 0);
            ok(ctx.length == 0);
        }
    }
}

static void test_payload_fragmentation(void)
{
    uint8_t encoded[H2O_CAPSULE_HEADER_MAX_SIZE + 8];
    size_t header_length = h2o_capsule_encode_header(encoded, 7, 8);
    memcpy(encoded + header_length, "abcdefgh", 8);
    size_t encoded_length = header_length + 8;

    for (size_t split = header_length; split <= encoded_length; ++split) {
        struct parser_test_ctx ctx = {};
        h2o_capsule_parser_t parser;
        h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
        const uint8_t *src = encoded;
        ok(h2o_capsule_parser_feed(&parser, &src, encoded + split, 0) == H2O_CAPSULE_PARSER_OK);
        ok(src == encoded + split);
        ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 1) == H2O_CAPSULE_PARSER_OK);
        ok(src == encoded + encoded_length);
        ok(ctx.start_count == 1);
        ok(ctx.end_count == 1);
        ok(ctx.data_size == 8);
        ok(memcmp(ctx.data, "abcdefgh", 8) == 0);
    }
}

static void test_round_trip(void)
{
    uint64_t value = UINT64_C(0x123456789abcdef);
    for (size_t i = 0; i != 128; ++i) {
        value ^= value << 13;
        value ^= value >> 7;
        value ^= value << 17;
        uint64_t type = value & H2O_CAPSULE_MAX_VALUE;
        uint64_t length = (value * UINT64_C(0x9e3779b97f4a7c15)) & H2O_CAPSULE_MAX_VALUE;
        uint8_t encoded[H2O_CAPSULE_HEADER_MAX_SIZE];
        size_t encoded_length = h2o_capsule_encode_header(encoded, type, length);
        struct parser_test_ctx ctx = {.start_result = H2O_CAPSULE_PARSER_CALLBACK_SKIP};
        h2o_capsule_parser_t parser;
        h2o_capsule_parser_init(&parser, &parser_callbacks, &ctx);
        const uint8_t *src = encoded;
        ok(h2o_capsule_parser_feed(&parser, &src, encoded + encoded_length, 0) == H2O_CAPSULE_PARSER_OK);
        ok(src == encoded + encoded_length);
        ok(ctx.start_count == 1);
        ok(ctx.type == type);
        ok(ctx.length == length);
    }
}

void test_lib__common__capsule_c(void)
{
    subtest("encode_header", test_encode_header);
    subtest("parse_fragmented", test_parse_fragmented);
    subtest("empty_and_concatenated", test_empty_and_concatenated);
    subtest("terminal_results", test_terminal_results);
    subtest("skip", test_skip);
    subtest("pause", test_pause);
    subtest("callback_failure", test_callback_failure);
    subtest("varint_widths_and_fragmentation", test_varint_widths_and_fragmentation);
    subtest("payload_fragmentation", test_payload_fragmentation);
    subtest("round_trip", test_round_trip);
}

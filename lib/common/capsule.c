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
#include "picotls.h"
#include "h2o/capsule.h"

enum parser_state { PARSER_STATE_TYPE, PARSER_STATE_LENGTH, PARSER_STATE_DATA, PARSER_STATE_ERROR };

void h2o_capsule_parser_init(h2o_capsule_parser_t *parser, const h2o_capsule_parser_callbacks_t *callbacks, void *callback_ctx)
{
    if (parser == NULL)
        return;
    *parser = (h2o_capsule_parser_t){.callbacks = callbacks, .callback_ctx = callback_ctx};
}

static int decode_varint(h2o_capsule_parser_t *parser, const uint8_t **src, const uint8_t *end, uint64_t *value)
{
    while (*src != end && (parser->varint_size == 0 || parser->varint_size != parser->varint_expected)) {
        uint8_t octet = *(*src)++;
        if (parser->varint_size == 0)
            parser->varint_expected = 1 << (octet >> 6);
        parser->varint[parser->varint_size++] = octet;
    }

    if (parser->varint_size == 0 || parser->varint_size != parser->varint_expected)
        return 0;

    *value = parser->varint[0] & 0x3f;
    for (size_t i = 1; i != parser->varint_size; ++i)
        *value = *value << 8 | parser->varint[i];
    parser->varint_size = 0;
    parser->varint_expected = 0;
    return 1;
}

h2o_capsule_parser_result_t h2o_capsule_parser_feed(h2o_capsule_parser_t *parser, const uint8_t **src, const uint8_t *end,
                                                    int is_end_stream)
{
    if (parser == NULL || src == NULL || *src == NULL || end == NULL || *src > end || parser->callbacks == NULL ||
        parser->callbacks->on_start == NULL || parser->callbacks->on_data == NULL || parser->callbacks->on_end == NULL)
        return H2O_CAPSULE_PARSER_MALFORMED;
    if (parser->state == PARSER_STATE_ERROR)
        return H2O_CAPSULE_PARSER_CALLBACK_FAILURE;

    while (*src != end || (parser->state == PARSER_STATE_DATA && parser->remaining == 0)) {
        switch (parser->state) {
        case PARSER_STATE_TYPE:
            if (!decode_varint(parser, src, end, &parser->type))
                goto Complete;
            parser->state = PARSER_STATE_LENGTH;
            break;
        case PARSER_STATE_LENGTH: {
            if (!decode_varint(parser, src, end, &parser->length))
                goto Complete;
            parser->remaining = parser->length;
            parser->state = PARSER_STATE_DATA;
            switch (parser->callbacks->on_start(parser->callback_ctx, parser->type, parser->length)) {
            case H2O_CAPSULE_PARSER_CALLBACK_PROCESS:
                break;
            case H2O_CAPSULE_PARSER_CALLBACK_SKIP:
                parser->skip = 1;
                break;
            case H2O_CAPSULE_PARSER_CALLBACK_PAUSE:
                return H2O_CAPSULE_PARSER_BACKPRESSURE;
            case H2O_CAPSULE_PARSER_CALLBACK_ERROR:
            default:
                goto CallbackError;
            }
        } break;
        case PARSER_STATE_DATA:
            if (parser->remaining != 0) {
                size_t len = end - *src;
                if (len > parser->remaining)
                    len = parser->remaining;
                if (len == 0)
                    goto Complete;
                const uint8_t *data = *src;
                *src += len;
                parser->remaining -= len;
                if (!parser->skip) {
                    switch (parser->callbacks->on_data(parser->callback_ctx, parser->type, data, len)) {
                    case H2O_CAPSULE_PARSER_CALLBACK_PROCESS:
                        break;
                    case H2O_CAPSULE_PARSER_CALLBACK_SKIP:
                        parser->skip = 1;
                        break;
                    case H2O_CAPSULE_PARSER_CALLBACK_PAUSE:
                        return H2O_CAPSULE_PARSER_BACKPRESSURE;
                    case H2O_CAPSULE_PARSER_CALLBACK_ERROR:
                    default:
                        goto CallbackError;
                    }
                }
            }
            if (parser->remaining == 0) {
                if (parser->skip) {
                    parser->skip = 0;
                    parser->state = PARSER_STATE_TYPE;
                    break;
                }
                switch (parser->callbacks->on_end(parser->callback_ctx, parser->type)) {
                case H2O_CAPSULE_PARSER_CALLBACK_PROCESS:
                case H2O_CAPSULE_PARSER_CALLBACK_SKIP:
                    parser->state = PARSER_STATE_TYPE;
                    break;
                case H2O_CAPSULE_PARSER_CALLBACK_PAUSE:
                    parser->state = PARSER_STATE_TYPE;
                    return H2O_CAPSULE_PARSER_BACKPRESSURE;
                case H2O_CAPSULE_PARSER_CALLBACK_ERROR:
                default:
                    goto CallbackError;
                }
            }
            break;
        default:
            goto CallbackError;
        }
    }

Complete:
    if (!is_end_stream)
        return H2O_CAPSULE_PARSER_OK;
    if (parser->state == PARSER_STATE_TYPE && parser->varint_size == 0)
        return H2O_CAPSULE_PARSER_OK;
    return H2O_CAPSULE_PARSER_TRUNCATED;

CallbackError:
    parser->state = PARSER_STATE_ERROR;
    return H2O_CAPSULE_PARSER_CALLBACK_FAILURE;
}

size_t h2o_capsule_encode_header(uint8_t *dst, uint64_t type, uint64_t length)
{
    if (dst == NULL || type > H2O_CAPSULE_MAX_VALUE || length > H2O_CAPSULE_MAX_VALUE)
        return 0;

    uint8_t *p = ptls_encode_quicint(dst, type);
    p = ptls_encode_quicint(p, length);
    return p - dst;
}

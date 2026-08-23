#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "h2o/capsule.h"

struct callback_ctx {
    size_t payload_bytes;
};

static void check(bool condition)
{
    if (!condition)
        abort();
}

static h2o_capsule_parser_callback_result_t on_start(void *, uint64_t type, uint64_t)
{
    return (type & 1) != 0 ? H2O_CAPSULE_PARSER_CALLBACK_SKIP : H2O_CAPSULE_PARSER_CALLBACK_PROCESS;
}

static h2o_capsule_parser_callback_result_t on_data(void *_ctx, uint64_t, const uint8_t *, size_t len)
{
    callback_ctx *ctx = static_cast<callback_ctx *>(_ctx);
    check(len != 0);
    ctx->payload_bytes += len;
    return H2O_CAPSULE_PARSER_CALLBACK_PROCESS;
}

static h2o_capsule_parser_callback_result_t on_end(void *, uint64_t)
{
    return H2O_CAPSULE_PARSER_CALLBACK_PROCESS;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const h2o_capsule_parser_callbacks_t callbacks = {on_start, on_data, on_end};
    callback_ctx ctx = {};
    h2o_capsule_parser_t parser;
    h2o_capsule_parser_init(&parser, &callbacks, &ctx);

    if (size == 0) {
        const uint8_t empty = 0;
        const uint8_t *src = &empty;
        check(h2o_capsule_parser_feed(&parser, &src, src, 1) == H2O_CAPSULE_PARSER_OK);
        return 0;
    }

    for (size_t off = 0; off != size; ++off) {
        const uint8_t *src = data + off;
        const uint8_t *end = src + 1;
        h2o_capsule_parser_result_t result = h2o_capsule_parser_feed(&parser, &src, end, off + 1 == size);
        check(src == end);
        if (off + 1 == size) {
            check(result == H2O_CAPSULE_PARSER_OK || result == H2O_CAPSULE_PARSER_TRUNCATED ||
                  result == H2O_CAPSULE_PARSER_MALFORMED);
        } else {
            check(result == H2O_CAPSULE_PARSER_OK);
        }
    }

    check(ctx.payload_bytes <= size);
    return 0;
}

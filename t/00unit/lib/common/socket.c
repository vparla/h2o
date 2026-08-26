/*
 * Copyright (c) 2015 DeNA Co., Ltd.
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
#include <stdlib.h>
#include "../../test.h"
#include "../../../../lib/common/socket.c"

static void test_on_alpn_select(void)
{
    static const h2o_iovec_t protocols[] = {{H2O_STRLIT("h2")}, {H2O_STRLIT("h2-16")}, {H2O_STRLIT("h2-14")}, {NULL}};
    const unsigned char *out;
    unsigned char outlen;
    int ret;

    ret = on_alpn_select(NULL, &out, &outlen, (const unsigned char *)H2O_STRLIT("\3foo"), (void *)protocols);
    ok(ret == SSL_TLSEXT_ERR_NOACK);

    ret = on_alpn_select(NULL, &out, &outlen, (const unsigned char *)H2O_STRLIT("\2h2"), (void *)protocols);
    ok(ret == SSL_TLSEXT_ERR_OK);
    ok(h2o_memis(out, outlen, H2O_STRLIT("h2")));

    ret = on_alpn_select(NULL, &out, &outlen, (const unsigned char *)H2O_STRLIT("\5h2-14\5h2-16\2h2"), (void *)protocols);
    ok(ret == SSL_TLSEXT_ERR_OK);
    ok(h2o_memis(out, outlen, H2O_STRLIT("h2")));

    ret = on_alpn_select(NULL, &out, &outlen, (const unsigned char *)H2O_STRLIT("\5h2-14\5h2-16"), (void *)protocols);
    ok(ret == SSL_TLSEXT_ERR_OK);
    ok(h2o_memis(out, outlen, H2O_STRLIT("h2-16")));
}

static void test_sliding_counter(void)
{
    h2o_sliding_counter_t counter = {0};
    size_t i;

    h2o_sliding_counter_start(&counter, 100);
    h2o_sliding_counter_stop(&counter, 80 + 100);
    ok(counter.average == 10);

    for (i = 0; i != 7; ++i) {
        h2o_sliding_counter_start(&counter, 1);
        h2o_sliding_counter_stop(&counter, 81);
    }
    ok(counter.average == 80);

    h2o_sliding_counter_start(&counter, 1000);
    h2o_sliding_counter_stop(&counter, 1000 + 1000 * 8 - 80 * 7);
    ok(counter.average == 1000);

    for (i = 0; i != 8; ++i) {
        h2o_sliding_counter_start(&counter, 1);
        h2o_sliding_counter_stop(&counter, 11);
    }
    ok(counter.average == 10);
}

static struct {
    struct {
        int ret;
    } fetch_tcp_info;
    struct {
        int ret;
        unsigned cur;
        size_t call_cnt;
    } minimize_notsent_lowat;
    struct {
        unsigned long ret;
    } get_cipher;
} cb_ret_vars;

static int test_adjust_notsent_lowat(h2o_socket_t *sock, unsigned notsent_lowat)
{
    cb_ret_vars.minimize_notsent_lowat.cur = notsent_lowat;
    ++cb_ret_vars.minimize_notsent_lowat.call_cnt;
    return cb_ret_vars.minimize_notsent_lowat.ret;
}

static void test_prepare_for_latency_optimization(void)
{
    struct st_h2o_socket_ssl_t sock_ssl = {.record_overhead = 5 + 8 + 16 /* GCM overhead */};
    h2o_socket_t sock = {NULL, &sock_ssl};
    h2o_socket_latency_optimization_conditions_t cond = {UINT_MAX, 10, 65535};

    /* option disabled, or if rtt is too small */
    memset(&sock._latency_optimization, 0, sizeof(sock._latency_optimization));
    memset(&cb_ret_vars, 0, sizeof(cb_ret_vars));
    cb_ret_vars.fetch_tcp_info.ret = 0;
    cb_ret_vars.get_cipher.ret = TLS1_CK_RSA_WITH_AES_128_GCM_SHA256;
    prepare_for_latency_optimized_write(&sock, &cond, 50000 /* rtt */, 1400 /* mss */, 10 /* cwnd_size */, 6 /* cwnd_avail */, 4,
                                        test_adjust_notsent_lowat);
    ok(sock._latency_optimization.state == H2O_SOCKET_LATENCY_OPTIMIZATION_STATE_DISABLED);
    ok(sock._latency_optimization.suggested_tls_payload_size == SIZE_MAX);
    ok(sock._latency_optimization.suggested_write_size == SIZE_MAX);
    ok(cb_ret_vars.minimize_notsent_lowat.call_cnt == 0);

    /* trigger optimiziation */
    memset(&sock._latency_optimization, 0, sizeof(sock._latency_optimization));
    cond.min_rtt = 25; /* 25 ms */
    prepare_for_latency_optimized_write(&sock, &cond, 50000 /* rtt */, 1400 /* mss */, 10 /* cwnd_size */, 6 /* cwnd_avail */, 4,
                                        test_adjust_notsent_lowat);
    ok(sock._latency_optimization.state == H2O_SOCKET_LATENCY_OPTIMIZATION_STATE_DETERMINED);
    ok(sock._latency_optimization.suggested_tls_payload_size == 1400 - (5 + 8 + 16));
    ok(sock._latency_optimization.suggested_write_size == (1400 - (5 + 8 + 16)) * (10 - 5 + 1));
    ok(cb_ret_vars.minimize_notsent_lowat.call_cnt == 1);
    ok(cb_ret_vars.minimize_notsent_lowat.cur == 1);

    /* recalculate with an updated cwnd,unacked */
    sock._latency_optimization.state = H2O_SOCKET_LATENCY_OPTIMIZATION_STATE_NEEDS_UPDATE;
    prepare_for_latency_optimized_write(&sock, &cond, 50000 /* rtt */, 1400 /* mss */, 14 /* cwnd_size */, 12 /* cwnd_avail */, 4,
                                        test_adjust_notsent_lowat);
    ok(sock._latency_optimization.state == H2O_SOCKET_LATENCY_OPTIMIZATION_STATE_DETERMINED);
    ok(sock._latency_optimization.suggested_tls_payload_size == 1400 - (5 + 8 + 16));
    ok(sock._latency_optimization.suggested_write_size == (1400 - (5 + 8 + 16)) * (14 - 3 + 1));
    ok(cb_ret_vars.minimize_notsent_lowat.call_cnt == 1);
    ok(cb_ret_vars.minimize_notsent_lowat.cur == 1);

    /* switches to B/W optimization when CWND becomes greater */
    sock._latency_optimization.state = H2O_SOCKET_LATENCY_OPTIMIZATION_STATE_NEEDS_UPDATE;
    prepare_for_latency_optimized_write(&sock, &cond, 50000 /* rtt */, 1400 /* mss */, (65535 / 1400) + 1 /* cwnd_size */,
                                        (65535 / 1400) + 1 /* cwnd_avail */, 4, test_adjust_notsent_lowat);
    ok(sock._latency_optimization.state == H2O_SOCKET_LATENCY_OPTIMIZATION_STATE_DETERMINED);
    ok(sock._latency_optimization.suggested_tls_payload_size == SIZE_MAX);
    ok(sock._latency_optimization.suggested_write_size == SIZE_MAX);
    ok(cb_ret_vars.minimize_notsent_lowat.call_cnt == 2);
    ok(cb_ret_vars.minimize_notsent_lowat.cur == 0);

    /* switches back to latency optimization when CWND becomes small */
    sock._latency_optimization.state = H2O_SOCKET_LATENCY_OPTIMIZATION_STATE_NEEDS_UPDATE;
    prepare_for_latency_optimized_write(&sock, &cond, 50000 /* rtt */, 1400 /* mss */, 8 /* cwnd_size */, 6 /* cwnd_avail */, 4,
                                        test_adjust_notsent_lowat);
    ok(sock._latency_optimization.state == H2O_SOCKET_LATENCY_OPTIMIZATION_STATE_DETERMINED);
    ok(sock._latency_optimization.suggested_tls_payload_size == 1400 - (5 + 8 + 16));
    ok(sock._latency_optimization.suggested_write_size == (1400 - (5 + 8 + 16)) * (8 - 3 + 1));
    ok(cb_ret_vars.minimize_notsent_lowat.call_cnt == 3);
    ok(cb_ret_vars.minimize_notsent_lowat.cur == 1);

    /* switches back to B/W optimization when loop time becomes greater than threshold */
    sock._latency_optimization.state = H2O_SOCKET_LATENCY_OPTIMIZATION_STATE_NEEDS_UPDATE;
    prepare_for_latency_optimized_write(&sock, &cond, 50000 /* rtt */, 1400 /* mss */, 8 /* cwnd_size */, 6 /* cwnd_avail */, 6,
                                        test_adjust_notsent_lowat);
    ok(sock._latency_optimization.state == H2O_SOCKET_LATENCY_OPTIMIZATION_STATE_DISABLED);
    ok(sock._latency_optimization.suggested_tls_payload_size == SIZE_MAX);
    ok(sock._latency_optimization.suggested_write_size == SIZE_MAX);
    ok(cb_ret_vars.minimize_notsent_lowat.call_cnt == 4);
    ok(cb_ret_vars.minimize_notsent_lowat.cur == 0);
}

static void test_zerocopy_buffers(void)
{
    struct st_h2o_socket_zerocopy_buffers_t buffers = {};

    /* push and release in-order */
    ok(zerocopy_buffers_is_empty(&buffers));
    for (uintptr_t i = 0; i < 100; ++i)
        zerocopy_buffers_push(&buffers, (void *)(i + 1));
    for (uintptr_t i = 0; i < 100; ++i) {
        ok(!zerocopy_buffers_is_empty(&buffers));
        ok(zerocopy_buffers_release(&buffers, i) == (void *)(i + 1));
    }
    ok(zerocopy_buffers_is_empty(&buffers));

    /* push 2, release 1 in-order */
    uintptr_t push = 100, release = 100;
    for (int i = 0; i < 100; ++i) {
        zerocopy_buffers_push(&buffers, (void *)push++);
        zerocopy_buffers_push(&buffers, (void *)push++);
        ok(zerocopy_buffers_release(&buffers, release) == (void *)release);
        ++release;
    }

    /* gaps */
    ok(zerocopy_buffers_release(&buffers, release + 1) == (void *)(release + 1));
    ok(zerocopy_buffers_release(&buffers, release + 2) == (void *)(release + 2));
    ok(buffers.first_counter == release);
    ok(zerocopy_buffers_release(&buffers, release) == (void *)release);
    ok(buffers.first_counter == release + 3);
    release += 3;

    while (!zerocopy_buffers_is_empty(&buffers)) {
        ok(zerocopy_buffers_release(&buffers, release) == (void *)release);
        ++release;
    }

    ok(push == release);

    zerocopy_buffers_dispose(&buffers);
}

static void test_zerocopy_buffers_random(void)
{
    struct st_h2o_socket_zerocopy_buffers_t buffers = {};

    int rseed = 13;
#define RAND() (rseed = (rseed * 1103515245 + 12345) & 255)

    /* push 1000 entries, repeating each of them at 25% probability */
    for (uintptr_t i = 0; i < 1000; ++i) {
        do {
            zerocopy_buffers_push(&buffers, (void *)(i + 100000));
        } while (RAND() >= 192);
    }

    uint8_t freed[1000] = {0};
    while (!zerocopy_buffers_is_empty(&buffers)) {
        uint64_t c = buffers.first_counter + RAND() % (buffers.last - buffers.first);
        if (buffers.bufs[c - buffers.first_counter + buffers.first] != NULL) {
            uintptr_t p = (uintptr_t)zerocopy_buffers_release(&buffers, c);
            if (p) {
                assert(!freed[p - 100000]);
                freed[p - 100000] = 1;
            }
        }
    }

    for (size_t i = 0; i < PTLS_ELEMENTSOF(freed); ++i)
        assert(freed[i]);

#undef RAND
}

struct socket_lifecycle_test_ctx {
    size_t write_count;
    size_t shutdown_count;
    size_t rejected_write_count;
    size_t read_count;
    const char *write_error;
    const char *shutdown_error;
    uint8_t data[32];
    size_t data_size;
};

static void socket_lifecycle_on_write(h2o_socket_t *sock, const char *err)
{
    struct socket_lifecycle_test_ctx *ctx = sock->data;
    ++ctx->write_count;
    ctx->write_error = err;
}

static void socket_lifecycle_on_shutdown(h2o_socket_t *sock, const char *err)
{
    struct socket_lifecycle_test_ctx *ctx = sock->data;
    ++ctx->shutdown_count;
    ctx->shutdown_error = err;
}

static void socket_lifecycle_on_rejected_write(h2o_socket_t *sock, const char *err)
{
    struct socket_lifecycle_test_ctx *ctx = sock->data;
    ++ctx->rejected_write_count;
}

static void socket_lifecycle_on_read(h2o_socket_t *sock, const char *err)
{
    struct socket_lifecycle_test_ctx *ctx = sock->data;
    ++ctx->read_count;
    if (err == NULL && sock->input->size != 0) {
        assert(sock->input->size <= sizeof(ctx->data));
        memcpy(ctx->data, sock->input->bytes, sock->input->size);
        ctx->data_size = sock->input->size;
        h2o_socket_read_stop(sock);
    }
}

static h2o_loop_t *socket_lifecycle_create_loop(void)
{
#if H2O_USE_LIBUV
    h2o_loop_t *loop = h2o_mem_alloc(sizeof(*loop));
    ok(uv_loop_init(loop) == 0);
    return loop;
#else
    return h2o_evloop_create();
#endif
}

static void socket_lifecycle_run_loop(h2o_loop_t *loop)
{
#if H2O_USE_LIBUV
    uv_run(loop, UV_RUN_ONCE);
#else
    h2o_evloop_run(loop, 10);
#endif
}

static void socket_lifecycle_destroy_loop(h2o_loop_t *loop)
{
#if H2O_USE_LIBUV
    while (uv_run(loop, UV_RUN_NOWAIT) != 0)
        ;
    ok(uv_loop_close(loop) == 0);
    free(loop);
#else
    h2o_evloop_destroy(loop);
#endif
}

static void socket_lifecycle_create_tcp_pair(int *h2o_fd, int *peer_fd)
{
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    int ret;
    assert(listener != -1);
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    ret = bind(listener, (struct sockaddr *)&address, sizeof(address));
    assert(ret == 0);
    ret = listen(listener, 1);
    assert(ret == 0);
    socklen_t address_length = sizeof(address);
    ret = getsockname(listener, (struct sockaddr *)&address, &address_length);
    assert(ret == 0);
    *h2o_fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(*h2o_fd != -1);
    ret = connect(*h2o_fd, (struct sockaddr *)&address, sizeof(address));
    assert(ret == 0);
    *peer_fd = accept(listener, NULL, NULL);
    assert(*peer_fd != -1);
    close(listener);
    struct timeval timeout = {.tv_sec = 1};
    ret = setsockopt(*peer_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    assert(ret == 0);
}

static h2o_socket_t *socket_lifecycle_import(h2o_loop_t *loop, int fd)
{
    h2o_socket_export_t info = {.fd = fd};
    h2o_buffer_init(&info.input, &h2o_socket_buffer_prototype);
    h2o_socket_t *sock = h2o_socket_import(loop, &info);
    assert(sock != NULL);
    return sock;
}

static int socket_lifecycle_export_and_dispose(h2o_socket_t *sock)
{
    h2o_socket_export_t info = {.fd = -1};
    int ret = h2o_socket_export(sock, &info);
    if (ret == 0)
        h2o_socket_dispose_export(&info);
    else
        h2o_socket_close(sock);
    return ret;
}

static void test_shutdown_write_and_reset(void)
{
    ok(h2o_socket_shutdown_write(NULL, socket_lifecycle_on_shutdown) == -1);

    h2o_loop_t *loop = socket_lifecycle_create_loop();
    int fd, peer_fd;

    /* A queued write leaves shutdown pending; export must reject before its write assertion. */
    socket_lifecycle_create_tcp_pair(&fd, &peer_fd);
    h2o_socket_t *pending_sock = socket_lifecycle_import(loop, fd);
    struct socket_lifecycle_test_ctx pending_ctx = {};
    pending_sock->data = &pending_ctx;
    h2o_iovec_t pending_payload = h2o_iovec_init(H2O_STRLIT("queued"));
    ok(h2o_socket_write(pending_sock, &pending_payload, 1, socket_lifecycle_on_write) == 0);
    ok(h2o_socket_shutdown_write(pending_sock, socket_lifecycle_on_shutdown) == 0);
    ok(socket_lifecycle_export_and_dispose(pending_sock) == -1);
    close(peer_fd);
    socket_lifecycle_run_loop(loop);

    socket_lifecycle_create_tcp_pair(&fd, &peer_fd);
    h2o_socket_t *sock = socket_lifecycle_import(loop, fd);
    struct socket_lifecycle_test_ctx ctx = {};
    sock->data = &ctx;
    h2o_socket_read_start(sock, socket_lifecycle_on_read);

    h2o_iovec_t payload = h2o_iovec_init(H2O_STRLIT("hello"));
    ok(h2o_socket_write(sock, &payload, 1, socket_lifecycle_on_write) == 0);
    ok(h2o_socket_shutdown_write(sock, socket_lifecycle_on_shutdown) == 0);
    ok(h2o_socket_shutdown_write(sock, socket_lifecycle_on_shutdown) == -1);
    h2o_iovec_t rejected = h2o_iovec_init(H2O_STRLIT("late"));
    ok(h2o_socket_write(sock, &rejected, 1, socket_lifecycle_on_rejected_write) == -1);
    h2o_sendvec_t rejected_vec;
    h2o_sendvec_init_raw(&rejected_vec, H2O_STRLIT("late"));
    ok(h2o_socket_sendvec(sock, &rejected_vec, 1, 0, socket_lifecycle_on_rejected_write) == -1);

    for (size_t i = 0; i != 100 && (ctx.write_count == 0 || ctx.shutdown_count == 0); ++i)
        socket_lifecycle_run_loop(loop);
    ok(ctx.write_count == 1);
    ok(ctx.write_error == NULL);
    ok(ctx.shutdown_count == 1);
    ok(ctx.shutdown_error == NULL);
    ok(ctx.rejected_write_count == 0);
    ok(h2o_socket_shutdown_write(sock, socket_lifecycle_on_shutdown) == -1);

    uint8_t received[8];
    ok(recv(peer_fd, received, 5, MSG_WAITALL) == 5);
    ok(memcmp(received, "hello", 5) == 0);
    ok(recv(peer_fd, received, 1, 0) == 0);
    ok(send(peer_fd, "response", 8, 0) == 8);
    for (size_t i = 0; i != 100 && ctx.data_size == 0; ++i)
        socket_lifecycle_run_loop(loop);
    ok(ctx.data_size == 8);
    ok(memcmp(ctx.data, "response", 8) == 0);

    h2o_socket_read_stop(sock);
    ok(socket_lifecycle_export_and_dispose(sock) == -1);
    close(peer_fd);
    socket_lifecycle_run_loop(loop);

    /* With no queued write, shutdown is in flight until the asynchronous callback runs. */
    socket_lifecycle_create_tcp_pair(&fd, &peer_fd);
    h2o_socket_t *inflight_sock = socket_lifecycle_import(loop, fd);
    struct socket_lifecycle_test_ctx inflight_ctx = {};
    inflight_sock->data = &inflight_ctx;
    ok(h2o_socket_shutdown_write(inflight_sock, socket_lifecycle_on_shutdown) == 0);
    ok(socket_lifecycle_export_and_dispose(inflight_sock) == -1);
    close(peer_fd);
    socket_lifecycle_run_loop(loop);

    socket_lifecycle_create_tcp_pair(&fd, &peer_fd);
    sock = socket_lifecycle_import(loop, fd);
    ok(send(peer_fd, "unread", 6, 0) == 6);
    h2o_socket_close_reset(sock);
    socket_lifecycle_run_loop(loop);
    errno = 0;
    ok(recv(peer_fd, received, sizeof(received), 0) == -1);
    ok(errno == ECONNRESET);
    close(peer_fd);

    socket_lifecycle_destroy_loop(loop);
}

void test_lib__common__socket_c(void)
{
    subtest("on_alpn_select", test_on_alpn_select);
    subtest("sliding_counter", test_sliding_counter);
    subtest("prepare_for_latency_optimization", test_prepare_for_latency_optimization);
    subtest("zerocopy_buffers", test_zerocopy_buffers);
    subtest("zerocopy_buffers_random", test_zerocopy_buffers_random);
    subtest("shutdown_write_and_reset", test_shutdown_write_and_reset);
}

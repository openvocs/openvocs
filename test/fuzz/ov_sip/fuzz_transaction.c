/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 Spacecomms GmbH

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                http://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. https://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           fuzz_transaction.c
        @brief          Stateful fuzz target for ov_sip_transactions (RFC 3261
                        section 17 & RFC 6026 client/server transaction FSMs).
*/
#include "fuzz.h"

#include <ov_sip/ov_sip_transaction.h>

typedef struct {
    ov_sip_transactions *txns;
    uint8_t mode;
    size_t sent;
} FuzzTxnCtx;

static bool mock_send(void *userdata, const ov_sip_message *msg,
                      ov_sip_peer *peer) {

    FuzzTxnCtx *ctx = userdata;
    FUZZ_CHECK(NULL != msg);
    FUZZ_CHECK(NULL != peer);
    ctx->sent++;
    /* Occasionally simulate transport failure based on fuzzer mode */
    if ((ctx->mode & 0x80) && (0 == (ctx->sent % 7)))
        return false;
    return true;
}

static void mock_tu_request(void *userdata, uint64_t transaction,
                            const ov_sip_message *request,
                            const ov_sip_peer *source) {

    (void)source;
    FuzzTxnCtx *ctx = userdata;
    if (0 == transaction)
        return;

    if (ov_sip_message_method_is(request, OV_SIP_METHOD_CANCEL)) {
        uint64_t target =
            ov_sip_transactions_find_cancelled(ctx->txns, request);
        if (0 != target) {
            const ov_sip_message *orig =
                ov_sip_transactions_get_request(ctx->txns, target);
            if (orig && ov_sip_transactions_is_pending(ctx->txns, target)) {
                ov_sip_message *r487 =
                    ov_sip_message_create_response(orig, 487, NULL, "ftag");
                if (r487) {
                    r487 = ov_sip_message_finish(r487, NULL,
                                                 (ov_memory_pointer){0});
                    if (r487)
                        ov_sip_transactions_respond(ctx->txns, target, r487);
                    ov_sip_message_free(r487);
                }
            }
        }
    }

    /* Respond with a fuzzer-chosen provisional or final status code */
    static const uint16_t codes[] = {180, 200, 401, 486, 500, 603};
    uint16_t code = codes[(ctx->mode + transaction) %
                          (sizeof(codes) / sizeof(codes[0]))];

    ov_sip_message *resp =
        ov_sip_message_create_response(request, code, NULL, "ftag");
    if (resp) {
        resp = ov_sip_message_finish(resp, NULL, (ov_memory_pointer){0});
        if (resp)
            ov_sip_transactions_respond(ctx->txns, transaction, resp);
        ov_sip_message_free(resp);
    }
}

static void mock_tu_response(void *userdata, uint64_t transaction, void *context,
                             const ov_sip_message *response,
                             const ov_sip_peer *source) {

    (void)userdata;
    (void)transaction;
    (void)context;
    (void)response;
    (void)source;
}

static void mock_tu_error(void *userdata, uint64_t transaction, void *context,
                          bool client, ov_sip_transaction_error error) {

    (void)userdata;
    (void)transaction;
    (void)context;
    (void)client;
    (void)error;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if ((size < 2) || (size > 8192))
        return 0;

    static ov_event_loop *loop = NULL;
    if (!loop) {
        loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 32, .max.timers = 512});
        FUZZ_CHECK(NULL != loop);
    }

    FuzzTxnCtx ctx = {.mode = data[0]};

    ctx.txns = ov_sip_transactions_create((ov_sip_transactions_config){
        .loop = loop,
        .timer = {.t1_usec = 1000,
                  .t2_usec = 4000,
                  .t4_usec = 5000,
                  .d_usec = 5000},
        .max = 16,
        .transport = {.userdata = &ctx, .send = mock_send},
        .tu = {.userdata = &ctx,
               .request = mock_tu_request,
               .response = mock_tu_response,
               .error = mock_tu_error},
    });
    FUZZ_CHECK(NULL != ctx.txns);

    ov_sip_message_config cfg = {
        .header.capacity = 32,
        .header.max_bytes_method_name = 32,
        .header.max_bytes_line = 2048,
        .buffer.default_size = 512,
        .buffer.max_size = 8192,
    };

    /* Split remaining bytes on NUL into up to 8 messages */
    size_t pos = 1;
    size_t step = 0;

    while ((pos < size) && (step < 8)) {
        size_t end = pos;
        while ((end < size) && (0 != data[end]))
            end++;

        size_t len = end - pos;
        if (len > 0) {
            uint8_t *copy = fuzz_copy(data + pos, len);
            ov_sip_message *msg = ov_sip_parse_datagram(copy, len, cfg);
            free(copy);

            if (msg) {
                ov_sip_peer peer = {
                    .transport = ((data[0] + step) & 1)
                                     ? OV_SIP_TRANSPORT_TCP
                                     : OV_SIP_TRANSPORT_UDP,
                    .host = "127.0.0.1",
                    .port = 5060,
                    .socket = 10,
                    .connection = 1,
                };

                if (ov_sip_message_validate(msg, NULL)) {
                    /* First valid request with even mode starts a client txn;
                     * all others are fed as incoming network messages */
                    if (!ov_sip_message_is_response(msg) &&
                        (0 == (step % 3)) && (0 == (data[0] & 0x04))) {
                        uint64_t tid = ov_sip_transactions_request(
                            ctx.txns, msg, &peer, (void *)(uintptr_t)(step + 1));
                        if (0 != tid) {
                            (void)ov_sip_transactions_state(ctx.txns, tid);
                            ov_sip_peer out_peer = {0};
                            (void)ov_sip_transactions_get_peer(ctx.txns, tid,
                                                               &out_peer);
                        }
                    } else {
                        (void)ov_sip_transactions_receive(ctx.txns, msg, &peer);
                    }
                }

                ov_sip_message_free(msg);
            }
        }

        if (3 == step) {
            ov_sip_peer closed = {.transport = OV_SIP_TRANSPORT_TCP,
                                  .host = "127.0.0.1",
                                  .port = 5060,
                                  .socket = 10,
                                  .connection = 1};
            ov_sip_transactions_peer_closed(ctx.txns, &closed);
        }

        loop->run(loop, OV_RUN_ONCE);
        pos = end + 1;
        step++;
    }

    (void)ov_sip_transactions_count(ctx.txns);
    ctx.txns = ov_sip_transactions_free(ctx.txns);
    FUZZ_CHECK(NULL == ctx.txns);

    return 0;
}

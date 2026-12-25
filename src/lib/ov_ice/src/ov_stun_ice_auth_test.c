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
        @file           ov_stun_ice_auth_test.c
        @author         Markus Töpfer

        @ingroup        ov_ice

        @brief          Unit tests for shared ICE STUN authentication & wire
                        encoding (ov_stun_ice_auth).

        ------------------------------------------------------------------------
*/
#include "ov_stun_ice_auth.c"
#include <ov_test/testrun.h>

typedef struct test_creds {
    const char *expected_ufrag;
    ov_stun_ice_auth_credentials creds;
} test_creds;

static bool lookup_cb(void *userdata, const char *ufrag, size_t ufrag_len,
                      ov_stun_ice_auth_credentials *out) {

    const test_creds *tc = userdata;
    if (!tc || !tc->expected_ufrag)
        return false;

    if (strlen(tc->expected_ufrag) != ufrag_len)
        return false;

    if (0 != memcmp(tc->expected_ufrag, ufrag, ufrag_len))
        return false;

    *out = tc->creds;
    return true;
}

/*----------------------------------------------------------------------------*/

static int test_binding_request_roundtrip_and_roles(void) {

    uint8_t buf[512] = {0};
    uint8_t txid[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};

    /* Reject empty password or missing params */
    testrun(0 == ov_stun_ice_encode_binding_request(
                     buf, sizeof(buf), txid, "loc", "rem", "", 1000, true, 42,
                     false));

    size_t len = ov_stun_ice_encode_binding_request(
        buf, sizeof(buf), txid, "peerU", "localU", "secret-pass-123",
        0x12345678, true, 500, true);
    testrun(len >= 20);
    testrun(ov_stun_frame_is_valid(buf, len));

    uint8_t *attr[32] = {0};
    testrun(ov_stun_frame_slice(buf, len, attr, 32));
    testrun(ov_stun_check_fingerprint(buf, len, attr, 32, true));

    /* Happy path: local is controlled, peer is controlling */
    test_creds tc = {
        .expected_ufrag = "localU",
        .creds = {.local_pass = "secret-pass-123",
                  .controlling = false,
                  .tiebreaker = 100},
    };
    ov_stun_ice_auth_request req = {0};
    testrun(OV_STUN_ICE_AUTH_OK ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                            &tc, &req));
    testrun(req.priority == 0x12345678);
    testrun(req.use_candidate == true);
    testrun(req.role_change_needed == false);
    testrun(0 == strcmp(req.local_pass, "secret-pass-123"));

    /* Role conflict: both controlling, local tiebreaker >= peer -> 487 */
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, 32));
    tc.creds.controlling = true;
    tc.creds.tiebreaker = 500;
    testrun(OV_STUN_ICE_AUTH_ROLE_CONFLICT ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                            &tc, &req));

    /* Role switch: both controlling, local tiebreaker < peer -> OK + switch */
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, 32));
    tc.creds.tiebreaker = 499;
    testrun(OV_STUN_ICE_AUTH_OK ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                            &tc, &req));
    testrun(req.role_change_needed == true);
    testrun(req.peer_tiebreaker == 500);

    /* Wrong password -> 401 */
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, 32));
    tc.creds.local_pass = "wrong-pass";
    testrun(OV_STUN_ICE_AUTH_UNAUTHORIZED ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                            &tc, &req));

    /* Empty password -> 401 */
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, 32));
    tc.creds.local_pass = "";
    testrun(OV_STUN_ICE_AUTH_UNAUTHORIZED ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                            &tc, &req));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_post_integrity_smuggling_ignored(void) {

    uint8_t buf[512] = {0};
    uint8_t txid[12] = {9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 1, 2};

    /* Encode WITHOUT USE-CANDIDATE */
    size_t len = ov_stun_ice_encode_binding_request(
        buf, sizeof(buf), txid, "peerU", "localU", "pass-xyz", 777, true, 10,
        false);
    testrun(len > 28);

    /* Strip FINGERPRINT (last 8 bytes), append forged USE-CANDIDATE after
     * MESSAGE-INTEGRITY, and re-add FINGERPRINT (only a CRC32!). */
    uint8_t *pos = buf + (len - 8);
    testrun(ov_stun_ice_use_candidate_encode(pos, sizeof(buf) - (len - 8),
                                             &pos));
    testrun(ov_stun_add_fingerprint(buf, sizeof(buf), pos, &pos));
    size_t forged_len = (size_t)(pos - buf);

    uint8_t *attr[32] = {0};
    testrun(ov_stun_frame_slice(buf, forged_len, attr, 32));
    testrun(ov_stun_check_fingerprint(buf, forged_len, attr, 32, true));

    test_creds tc = {
        .expected_ufrag = "localU",
        .creds = {.local_pass = "pass-xyz",
                  .controlling = false,
                  .tiebreaker = 1},
    };
    ov_stun_ice_auth_request req = {0};
    testrun(OV_STUN_ICE_AUTH_OK ==
            ov_stun_ice_auth_verify_request(buf, forged_len, attr, 32, true,
                                            lookup_cb, &tc, &req));
    /* Smuggled USE-CANDIDATE after MESSAGE-INTEGRITY MUST be ignored! */
    testrun(false == req.use_candidate);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_response_encode_and_verify(void) {

    uint8_t req[512] = {0};
    uint8_t rsp[512] = {0};
    uint8_t txid[12] = {1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6};

    size_t req_len = ov_stun_ice_encode_binding_request(
        req, sizeof(req), txid, "peerU", "localU", "peer-secret", 42, true, 1,
        false);
    testrun(req_len > 20);

    struct sockaddr_storage sa = {0};
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "192.0.2.10", 54321));

    size_t rsp_len = ov_stun_ice_encode_success_response(
        rsp, sizeof(rsp), req, req_len, &sa, "peer-secret");
    testrun(rsp_len > 20);
    testrun(ov_stun_frame_is_valid(rsp, rsp_len));
    testrun(ov_stun_frame_class_is_success_response(rsp, rsp_len));

    uint8_t *attr[32] = {0};
    testrun(ov_stun_frame_slice(rsp, rsp_len, attr, 32));
    testrun(ov_stun_check_fingerprint(rsp, rsp_len, attr, 32, true));

    /* Reject empty or wrong peer password */
    testrun(!ov_stun_ice_auth_verify_response(rsp, rsp_len, attr, 32, "",
                                              true));
    testrun(!ov_stun_ice_auth_verify_response(rsp, rsp_len, attr, 32, "wrong",
                                              true));

    /* Accept valid peer password */
    testrun(ov_stun_ice_auth_verify_response(rsp, rsp_len, attr, 32,
                                             "peer-secret", true));

    ov_socket_data mapped = {0};
    uint32_t prio = 99;
    testrun(ov_stun_ice_auth_decode_success_attrs(rsp, rsp_len, attr, 32,
                                                  &mapped, &prio));
    testrun(0 == strcmp(mapped.host, "192.0.2.10"));
    testrun(54321 == mapped.port);
    testrun(0 == prio);

    /* Unauthenticated error response (NULL pass) MUST fail verify_response */
    size_t err_len = ov_stun_ice_encode_error_response(
        rsp, sizeof(rsp), req, req_len, OV_STUN_ICE_AUTH_UNAUTHORIZED, NULL);
    testrun(err_len > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(rsp, err_len, attr, 32));
    testrun(ov_stun_check_fingerprint(rsp, err_len, attr, 32, true));
    testrun(!ov_stun_ice_auth_verify_response(rsp, err_len, attr, 32,
                                              "peer-secret", true));

    /* Authenticated 487 Role Conflict error response MUST pass verify_response */
    err_len = ov_stun_ice_encode_error_response(
        rsp, sizeof(rsp), req, req_len, OV_STUN_ICE_AUTH_ROLE_CONFLICT,
        "peer-secret");
    testrun(err_len > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(rsp, err_len, attr, 32));
    testrun(ov_stun_check_fingerprint(rsp, err_len, attr, 32, true));
    testrun(ov_stun_ice_auth_verify_response(rsp, err_len, attr, 32,
                                             "peer-secret", true));

    uint16_t code = 0;
    testrun(ov_stun_ice_auth_decode_error_code(rsp, err_len, attr, 32, &code));
    testrun(487 == code);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct test_item {
    uint16_t type;
    const uint8_t *content;
    size_t length;
} test_item;

/* Build a Binding request out of attributes, some of them in front of the
 * MESSAGE-INTEGRITY (covered by the HMAC) and some behind it. */
static size_t build_request(uint8_t *buf, size_t size, const test_item *pre,
                            size_t npre, const char *pass,
                            const test_item *post, size_t npost,
                            bool fingerprint) {

    static const uint8_t txid[12] = {7, 7, 7, 7, 8, 8, 8, 8, 9, 9, 9, 9};

    memset(buf, 0, size);

    if (!ov_stun_frame_set_request(buf, size) ||
        !ov_stun_frame_set_method(buf, size, STUN_BINDING) ||
        !ov_stun_frame_set_magic_cookie(buf, size) ||
        !ov_stun_frame_set_transaction_id(buf, size, txid))
        return 0;

    uint8_t *ptr = buf + 20;

    for (size_t i = 0; i < npre; i++) {
        if (!ov_stun_attribute_encode(ptr, size - (size_t)(ptr - buf), &ptr,
                                      pre[i].type, pre[i].content,
                                      pre[i].length))
            return 0;
    }

    if (pass) {
        if (!ov_stun_add_message_integrity(buf, size, ptr, &ptr,
                                           (const uint8_t *)pass, strlen(pass)))
            return 0;
    }

    for (size_t i = 0; i < npost; i++) {
        if (!ov_stun_attribute_encode(ptr, size - (size_t)(ptr - buf), &ptr,
                                      post[i].type, post[i].content,
                                      post[i].length))
            return 0;
    }

    if (!ov_stun_frame_set_length(buf, size, (uint16_t)((ptr - buf) - 20)))
        return 0;

    if (fingerprint) {
        if (!ov_stun_add_fingerprint(buf, size, ptr, &ptr))
            return 0;
    }

    return (size_t)(ptr - buf);
}

/*----------------------------------------------------------------------------*/

static const uint8_t item_tiebreaker[8] = {0, 0, 0, 0, 0, 0, 0x01, 0xF4}; // 500
static const uint8_t item_priority[4] = {0x00, 0x00, 0x03, 0xE8};        // 1000

#define ITEM_CONTROLLING {ICE_CONTROLLING, item_tiebreaker, 8}
#define ITEM_CONTROLLED {ICE_CONTROLLED, item_tiebreaker, 8}
#define ITEM_PRIORITY {ICE_PRIORITY, item_priority, 4}
#define ITEM_USERNAME {STUN_USERNAME, (const uint8_t *)"localU:peerU", 12}
#define ITEM_USE_CANDIDATE {ICE_USE_CANDIDATE, NULL, 0}

/* Slice and verify a request built of items */
static ov_stun_ice_auth_status verify_items(const test_item *pre, size_t npre,
                                            const test_item *post,
                                            size_t npost, test_creds *tc,
                                            ov_stun_ice_auth_request *req) {

    uint8_t buf[512] = {0};
    uint8_t *attr[32] = {0};

    size_t len =
        build_request(buf, sizeof(buf), pre, npre, "pass", post, npost, true);

    if (0 == len)
        return OV_STUN_ICE_AUTH_ERROR;

    if (!ov_stun_frame_is_valid(buf, len))
        return OV_STUN_ICE_AUTH_ERROR;

    if (!ov_stun_frame_slice(buf, len, attr, 32))
        return OV_STUN_ICE_AUTH_ERROR;

    return ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                           tc, req);
}

/*----------------------------------------------------------------------------*/

static int test_verify_request_input(void) {

    uint8_t buf[512] = {0};
    uint8_t txid[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    uint8_t *attr[32] = {0};

    size_t len = ov_stun_ice_encode_binding_request(
        buf, sizeof(buf), txid, "peerU", "localU", "pass", 1000, true, 500,
        false);
    testrun(len > 20);
    testrun(ov_stun_frame_slice(buf, len, attr, 32));

    test_creds tc = {
        .expected_ufrag = "localU",
        .creds = {.local_pass = "pass", .controlling = false, .tiebreaker = 1},
    };

    ov_stun_ice_auth_request req = {0};

    testrun(OV_STUN_ICE_AUTH_ERROR ==
            ov_stun_ice_auth_verify_request(NULL, len, attr, 32, true,
                                            lookup_cb, &tc, &req));
    testrun(OV_STUN_ICE_AUTH_ERROR ==
            ov_stun_ice_auth_verify_request(buf, 19, attr, 32, true, lookup_cb,
                                            &tc, &req));
    testrun(OV_STUN_ICE_AUTH_ERROR ==
            ov_stun_ice_auth_verify_request(buf, len, NULL, 32, true,
                                            lookup_cb, &tc, &req));
    testrun(OV_STUN_ICE_AUTH_ERROR ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 0, true, lookup_cb,
                                            &tc, &req));
    testrun(OV_STUN_ICE_AUTH_ERROR ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, NULL, &tc,
                                            &req));
    testrun(OV_STUN_ICE_AUTH_ERROR ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                            &tc, NULL));

    /* out is cleared, whatever was in there */

    req.priority = 77;
    req.use_candidate = true;
    req.role_change_needed = true;
    req.peer_tiebreaker = 99;
    req.local_pass = "old";

    testrun(OV_STUN_ICE_AUTH_OK ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                            &tc, &req));
    testrun(1000 == req.priority);
    testrun(!req.use_candidate);
    testrun(!req.role_change_needed);
    testrun(0 == req.peer_tiebreaker);
    testrun(0 == strcmp("pass", req.local_pass));

    /* unknown ufrag: the lookup fails */

    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, 32));
    tc.expected_ufrag = "someone";
    req.local_pass = "old";
    testrun(OV_STUN_ICE_AUTH_UNAUTHORIZED ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                            &tc, &req));
    testrun(NULL == req.local_pass);

    /* the lookup knows the ufrag, but has no password */

    tc.expected_ufrag = "localU";
    tc.creds.local_pass = NULL;
    testrun(OV_STUN_ICE_AUTH_UNAUTHORIZED ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                            &tc, &req));
    testrun(NULL == req.local_pass);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_verify_request_attributes(void) {

    test_creds tc = {
        .expected_ufrag = "localU",
        .creds = {.local_pass = "pass", .controlling = false, .tiebreaker = 1},
    };

    ov_stun_ice_auth_request req = {0};

    /* complete request, written by hand */

    test_item ok[] = {ITEM_CONTROLLING, ITEM_USE_CANDIDATE, ITEM_PRIORITY,
                      ITEM_USERNAME};
    testrun(OV_STUN_ICE_AUTH_OK == verify_items(ok, 4, NULL, 0, &tc, &req));
    testrun(1000 == req.priority);
    testrun(req.use_candidate);
    testrun(!req.role_change_needed);

    /* no USERNAME, no PRIORITY, no role */

    test_item no_user[] = {ITEM_CONTROLLING, ITEM_PRIORITY};
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            verify_items(no_user, 2, NULL, 0, &tc, &req));

    test_item no_prio[] = {ITEM_CONTROLLING, ITEM_USERNAME};
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            verify_items(no_prio, 2, NULL, 0, &tc, &req));

    test_item no_role[] = {ITEM_PRIORITY, ITEM_USERNAME};
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            verify_items(no_role, 2, NULL, 0, &tc, &req));

    /* both roles */

    test_item both[] = {ITEM_CONTROLLING, ITEM_CONTROLLED, ITEM_PRIORITY,
                        ITEM_USERNAME};
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            verify_items(both, 4, NULL, 0, &tc, &req));

    /* PRIORITY of 8 bytes */

    test_item long_prio[] = {ITEM_CONTROLLING,
                             {ICE_PRIORITY, item_tiebreaker, 8},
                             ITEM_USERNAME};
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            verify_items(long_prio, 3, NULL, 0, &tc, &req));

    /* USERNAME not UTF-8 */

    uint8_t invalid_utf8[] = {'l', 0xFF, ':', 'p'};
    test_item bad_user[] = {ITEM_CONTROLLING, ITEM_PRIORITY,
                            {STUN_USERNAME, invalid_utf8, 4}};
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            verify_items(bad_user, 3, NULL, 0, &tc, &req));

    /* USERNAME without colon is not of ICE, without ufrag is malformed */

    test_item no_colon[] = {ITEM_CONTROLLING, ITEM_PRIORITY,
                            {STUN_USERNAME, (const uint8_t *)"localU", 6}};
    testrun(OV_STUN_ICE_AUTH_UNAUTHORIZED ==
            verify_items(no_colon, 3, NULL, 0, &tc, &req));

    test_item no_ufrag[] = {ITEM_CONTROLLING, ITEM_PRIORITY,
                            {STUN_USERNAME, (const uint8_t *)":peerU", 6}};
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            verify_items(no_ufrag, 3, NULL, 0, &tc, &req));

    /* the ufrag is the part in front of the FIRST colon */

    test_item two_colon[] = {ITEM_CONTROLLING, ITEM_PRIORITY,
                             {STUN_USERNAME, (const uint8_t *)"localU:a:b", 10}};
    testrun(OV_STUN_ICE_AUTH_OK ==
            verify_items(two_colon, 3, NULL, 0, &tc, &req));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_verify_request_unprotected_attributes(void) {

    /* Attributes behind the MESSAGE-INTEGRITY are not covered by the HMAC,
     * a request MUST NOT be accepted by them. */

    test_creds tc = {
        .expected_ufrag = "localU",
        .creds = {.local_pass = "pass", .controlling = false, .tiebreaker = 1},
    };

    ov_stun_ice_auth_request req = {0};

    /* PRIORITY behind the MESSAGE-INTEGRITY */

    test_item pre_a[] = {ITEM_CONTROLLING, ITEM_USERNAME};
    test_item post_a[] = {ITEM_PRIORITY};
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            verify_items(pre_a, 2, post_a, 1, &tc, &req));
    // authenticated, an error response may be signed
    testrun(req.local_pass && (0 == strcmp("pass", req.local_pass)));
    testrun(0 == req.priority);

    /* role behind the MESSAGE-INTEGRITY */

    test_item pre_b[] = {ITEM_PRIORITY, ITEM_USERNAME};
    test_item post_b[] = {ITEM_CONTROLLING};
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            verify_items(pre_b, 2, post_b, 1, &tc, &req));

    test_item post_c[] = {ITEM_CONTROLLED};
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            verify_items(pre_b, 2, post_c, 1, &tc, &req));

    /* A second role behind the MESSAGE-INTEGRITY is ignored: the signed
     * role counts. We are controlling with the higher tiebreaker, the
     * signed role of the peer is controlled: no conflict, whatever the
     * unsigned ICE-CONTROLLING says. */

    tc.creds.controlling = true;
    tc.creds.tiebreaker = 1000;

    test_item pre_d[] = {ITEM_CONTROLLED, ITEM_PRIORITY, ITEM_USERNAME};
    test_item post_d[] = {ITEM_USE_CANDIDATE};
    testrun(OV_STUN_ICE_AUTH_OK ==
            verify_items(pre_d, 3, post_d, 1, &tc, &req));
    testrun(!req.use_candidate);
    testrun(!req.role_change_needed);
    testrun(0 == req.peer_tiebreaker);
    testrun(1000 == req.priority);

    /* USERNAME behind the MESSAGE-INTEGRITY: the password was looked up by
     * a name nobody signed */

    test_item pre_e[] = {ITEM_CONTROLLED, ITEM_PRIORITY};
    test_item post_e[] = {ITEM_USERNAME};
    testrun(OV_STUN_ICE_AUTH_UNAUTHORIZED ==
            verify_items(pre_e, 2, post_e, 1, &tc, &req));
    testrun(NULL == req.local_pass);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_verify_request_role_conflict(void) {

    test_creds tc = {
        .expected_ufrag = "localU",
        .creds = {.local_pass = "pass", .controlling = false, .tiebreaker = 1},
    };

    ov_stun_ice_auth_request req = {0};

    test_item controlled[] = {ITEM_CONTROLLED, ITEM_PRIORITY, ITEM_USERNAME};
    test_item controlling[] = {ITEM_CONTROLLING, ITEM_PRIORITY, ITEM_USERNAME};

    /* both controlled (peer tiebreaker 500): the agent with the smaller
     * tiebreaker stays controlled, so we answer 487 with the smaller one */

    tc.creds.tiebreaker = 499;
    testrun(OV_STUN_ICE_AUTH_ROLE_CONFLICT ==
            verify_items(controlled, 3, NULL, 0, &tc, &req));
    testrun(req.local_pass && (0 == strcmp("pass", req.local_pass)));
    testrun(!req.role_change_needed);

    /* equal or larger: we switch to controlling */

    tc.creds.tiebreaker = 500;
    testrun(OV_STUN_ICE_AUTH_OK ==
            verify_items(controlled, 3, NULL, 0, &tc, &req));
    testrun(req.role_change_needed);
    testrun(500 == req.peer_tiebreaker);
    testrun(1000 == req.priority);

    tc.creds.tiebreaker = 501;
    testrun(OV_STUN_ICE_AUTH_OK ==
            verify_items(controlled, 3, NULL, 0, &tc, &req));
    testrun(req.role_change_needed);

    /* no conflict: we are controlled, the peer is controlling */

    testrun(OV_STUN_ICE_AUTH_OK ==
            verify_items(controlling, 3, NULL, 0, &tc, &req));
    testrun(!req.role_change_needed);
    testrun(0 == req.peer_tiebreaker);

    /* both controlling: equal tiebreaker is a conflict, 487 */

    tc.creds.controlling = true;
    tc.creds.tiebreaker = 500;
    testrun(OV_STUN_ICE_AUTH_ROLE_CONFLICT ==
            verify_items(controlling, 3, NULL, 0, &tc, &req));

    /* ICE-CONTROLLING / ICE-CONTROLLED of 4 bytes cannot be decoded */

    test_item short_controlling[] = {{ICE_CONTROLLING, item_priority, 4},
                                     ITEM_PRIORITY,
                                     ITEM_USERNAME};
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            verify_items(short_controlling, 3, NULL, 0, &tc, &req));

    tc.creds.controlling = false;
    test_item short_controlled[] = {{ICE_CONTROLLED, item_priority, 4},
                                    ITEM_PRIORITY,
                                    ITEM_USERNAME};
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            verify_items(short_controlled, 3, NULL, 0, &tc, &req));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_verify_request_fingerprint(void) {

    uint8_t buf[512] = {0};
    uint8_t *attr[32] = {0};

    test_creds tc = {
        .expected_ufrag = "localU",
        .creds = {.local_pass = "pass", .controlling = false, .tiebreaker = 1},
    };

    ov_stun_ice_auth_request req = {0};

    test_item items[] = {ITEM_CONTROLLING, ITEM_PRIORITY, ITEM_USERNAME};

    size_t len =
        build_request(buf, sizeof(buf), items, 3, "pass", NULL, 0, false);
    testrun(len > 20);
    testrun(ov_stun_frame_is_valid(buf, len));

    /* without FINGERPRINT: refused if required, accepted if not */

    testrun(ov_stun_frame_slice(buf, len, attr, 32));
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                            &tc, &req));
    testrun(NULL == req.local_pass);

    testrun(OV_STUN_ICE_AUTH_OK ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, false,
                                            lookup_cb, &tc, &req));
    testrun(1000 == req.priority);

    /* without MESSAGE-INTEGRITY */

    len = build_request(buf, sizeof(buf), items, 3, NULL, NULL, 0, true);
    testrun(len > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, 32));
    testrun(OV_STUN_ICE_AUTH_BAD_REQUEST ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                            &tc, &req));

    /* a single changed bit of the signed part is found */

    len = build_request(buf, sizeof(buf), items, 3, "pass", NULL, 0, true);
    testrun(len > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, 32));
    uint8_t *prio = ov_stun_attributes_get_type(attr, 32, ICE_PRIORITY);
    testrun(prio);
    prio[7] ^= 0x01;
    testrun(OV_STUN_ICE_AUTH_UNAUTHORIZED ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, false,
                                            lookup_cb, &tc, &req));
    testrun(NULL == req.local_pass);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_verify_response_input(void) {

    uint8_t req[512] = {0};
    uint8_t rsp[512] = {0};
    uint8_t txid[12] = {1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6};
    uint8_t *attr[32] = {0};

    size_t req_len = ov_stun_ice_encode_binding_request(
        req, sizeof(req), txid, "peerU", "localU", "pass", 42, true, 1, false);
    testrun(req_len > 20);

    struct sockaddr_storage sa = {0};
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "192.0.2.10", 54321));

    size_t len = ov_stun_ice_encode_success_response(rsp, sizeof(rsp), req,
                                                     req_len, &sa, "pass");
    testrun(len > 20);
    testrun(ov_stun_frame_slice(rsp, len, attr, 32));

    testrun(!ov_stun_ice_auth_verify_response(NULL, len, attr, 32, "pass",
                                              true));
    testrun(!ov_stun_ice_auth_verify_response(rsp, 19, attr, 32, "pass", true));
    testrun(!ov_stun_ice_auth_verify_response(rsp, len, NULL, 32, "pass",
                                              true));
    testrun(!ov_stun_ice_auth_verify_response(rsp, len, attr, 0, "pass", true));
    testrun(!ov_stun_ice_auth_verify_response(rsp, len, attr, 32, NULL, true));

    /* the response has the transaction id of the request */

    testrun(0 == memcmp(txid, ov_stun_frame_get_transaction_id(rsp, len), 12));
    testrun(STUN_BINDING == ov_stun_frame_get_method(rsp, len));

    /* response without FINGERPRINT: refused if required */

    size_t short_len = len - 8;
    uint8_t copy[512] = {0};
    memcpy(copy, rsp, short_len);
    testrun(ov_stun_frame_set_length(copy, short_len,
                                     (uint16_t)(short_len - 20)));
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(copy, short_len, attr, 32));
    testrun(NULL == ov_stun_attributes_get_type(attr, 32, STUN_FINGERPRINT));
    testrun(!ov_stun_ice_auth_verify_response(copy, short_len, attr, 32, "pass",
                                              true));
    testrun(ov_stun_ice_auth_verify_response(copy, short_len, attr, 32, "pass",
                                             false));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_decode_success_attrs(void) {

    uint8_t req[512] = {0};
    uint8_t rsp[512] = {0};
    uint8_t txid[12] = {1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6};
    uint8_t *attr[32] = {0};

    size_t req_len = ov_stun_ice_encode_binding_request(
        req, sizeof(req), txid, "peerU", "localU", "pass", 42, true, 1, false);
    testrun(req_len > 20);

    /* IPv6 XOR-MAPPED-ADDRESS */

    struct sockaddr_storage sa = {0};
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET6, "2001:db8::7", 4711));

    size_t len = ov_stun_ice_encode_success_response(rsp, sizeof(rsp), req,
                                                     req_len, &sa, "pass");
    testrun(len > 20);
    testrun(ov_stun_frame_slice(rsp, len, attr, 32));

    ov_socket_data mapped = {0};
    uint32_t prio = 99;

    testrun(!ov_stun_ice_auth_decode_success_attrs(NULL, len, attr, 32, &mapped,
                                                   &prio));
    testrun(!ov_stun_ice_auth_decode_success_attrs(rsp, 19, attr, 32, &mapped,
                                                   &prio));
    testrun(!ov_stun_ice_auth_decode_success_attrs(rsp, len, NULL, 32, &mapped,
                                                   &prio));
    testrun(!ov_stun_ice_auth_decode_success_attrs(rsp, len, attr, 0, &mapped,
                                                   &prio));
    testrun(!ov_stun_ice_auth_decode_success_attrs(rsp, len, attr, 32, NULL,
                                                   &prio));
    testrun(99 == prio);
    testrun(0 == mapped.port);

    /* priority is optional */

    testrun(ov_stun_ice_auth_decode_success_attrs(rsp, len, attr, 32, &mapped,
                                                  NULL));
    testrun(0 == strcmp(mapped.host, "2001:db8::7"));
    testrun(4711 == mapped.port);

    /* the request has no XOR-MAPPED-ADDRESS, but a PRIORITY */

    memset(&mapped, 0, sizeof(mapped));
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(req, req_len, attr, 32));
    testrun(!ov_stun_ice_auth_decode_success_attrs(req, req_len, attr, 32,
                                                   &mapped, &prio));
    testrun(99 == prio);
    testrun(0 == mapped.port);

    /* response with XOR-MAPPED-ADDRESS and PRIORITY */

    uint8_t xmap[8] = {0x00, 0x01, 0xD4, 0x23 ^ 0x12, 192 ^ 0x21, 0 ^ 0x12,
                       2 ^ 0xA4, 10 ^ 0x42};
    xmap[2] = (uint8_t)((54321 >> 8) ^ 0x21);
    xmap[3] = (uint8_t)((54321 & 0xFF) ^ 0x12);

    test_item with_prio[] = {{STUN_XOR_MAPPED_ADDRESS, xmap, 8}, ITEM_PRIORITY};
    len = build_request(rsp, sizeof(rsp), with_prio, 2, "pass", NULL, 0, true);
    testrun(len > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(rsp, len, attr, 32));
    testrun(ov_stun_ice_auth_decode_success_attrs(rsp, len, attr, 32, &mapped,
                                                  &prio));
    testrun(0 == strcmp(mapped.host, "192.0.2.10"));
    testrun(54321 == mapped.port);
    testrun(1000 == prio);

    /* PRIORITY of 8 bytes: nothing is set */

    test_item bad_prio[] = {{STUN_XOR_MAPPED_ADDRESS, xmap, 8},
                            {ICE_PRIORITY, item_tiebreaker, 8}};
    len = build_request(rsp, sizeof(rsp), bad_prio, 2, "pass", NULL, 0, true);
    testrun(len > 20);
    memset(attr, 0, sizeof(attr));
    memset(&mapped, 0, sizeof(mapped));
    prio = 99;
    testrun(ov_stun_frame_slice(rsp, len, attr, 32));
    testrun(!ov_stun_ice_auth_decode_success_attrs(rsp, len, attr, 32, &mapped,
                                                   &prio));
    testrun(99 == prio);
    testrun(0 == mapped.port);

    /* XOR-MAPPED-ADDRESS of an unknown address family */

    xmap[1] = 0x03;
    test_item bad_family[] = {{STUN_XOR_MAPPED_ADDRESS, xmap, 8}};
    len = build_request(rsp, sizeof(rsp), bad_family, 1, "pass", NULL, 0, true);
    testrun(len > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(rsp, len, attr, 32));
    testrun(!ov_stun_ice_auth_decode_success_attrs(rsp, len, attr, 32, &mapped,
                                                   &prio));
    testrun(0 == mapped.port);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_decode_error_code(void) {

    uint8_t req[512] = {0};
    uint8_t rsp[512] = {0};
    uint8_t txid[12] = {1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6};
    uint8_t *attr[32] = {0};
    uint16_t code = 1;

    size_t req_len = ov_stun_ice_encode_binding_request(
        req, sizeof(req), txid, "peerU", "localU", "pass", 42, true, 1, false);
    testrun(req_len > 20);

    struct {
        ov_stun_ice_auth_status status;
        uint16_t code;
    } expect[] = {{OV_STUN_ICE_AUTH_BAD_REQUEST, 400},
                  {OV_STUN_ICE_AUTH_UNAUTHORIZED, 401},
                  {OV_STUN_ICE_AUTH_ROLE_CONFLICT, 487}};

    for (size_t i = 0; i < 3; i++) {

        size_t len = ov_stun_ice_encode_error_response(
            rsp, sizeof(rsp), req, req_len, expect[i].status, "pass");
        testrun(len > 20);
        testrun(ov_stun_frame_is_valid(rsp, len));
        testrun(ov_stun_frame_class_is_error_response(rsp, len));
        testrun(STUN_BINDING == ov_stun_frame_get_method(rsp, len));
        testrun(0 ==
                memcmp(txid, ov_stun_frame_get_transaction_id(rsp, len), 12));

        memset(attr, 0, sizeof(attr));
        testrun(ov_stun_frame_slice(rsp, len, attr, 32));
        testrun(ov_stun_check_fingerprint(rsp, len, attr, 32, true));

        code = 1;
        testrun(ov_stun_ice_auth_decode_error_code(rsp, len, attr, 32, &code));
        testrun(expect[i].code == code);

        testrun(!ov_stun_ice_auth_decode_error_code(NULL, len, attr, 32, &code));
        testrun(!ov_stun_ice_auth_decode_error_code(rsp, 19, attr, 32, &code));
        testrun(!ov_stun_ice_auth_decode_error_code(rsp, len, NULL, 32, &code));
        testrun(!ov_stun_ice_auth_decode_error_code(rsp, len, attr, 0, &code));
        testrun(!ov_stun_ice_auth_decode_error_code(rsp, len, attr, 32, NULL));
        testrun(expect[i].code == code);
    }

    /* empty password: not signed, same as no password */

    size_t len = ov_stun_ice_encode_error_response(
        rsp, sizeof(rsp), req, req_len, OV_STUN_ICE_AUTH_BAD_REQUEST, "");
    testrun(len > 20);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(rsp, len, attr, 32));
    testrun(NULL ==
            ov_stun_attributes_get_type(attr, 32, STUN_MESSAGE_INTEGRITY));
    testrun(NULL != ov_stun_attributes_get_type(attr, 32, STUN_FINGERPRINT));

    /* a status which is no error has no error response */

    memset(rsp, 0xAA, sizeof(rsp));
    testrun(0 == ov_stun_ice_encode_error_response(rsp, sizeof(rsp), req,
                                                   req_len, OV_STUN_ICE_AUTH_OK,
                                                   "pass"));
    testrun(0 == ov_stun_ice_encode_error_response(
                     rsp, sizeof(rsp), req, req_len, OV_STUN_ICE_AUTH_ERROR,
                     "pass"));
    testrun(0xAA == rsp[0]);

    testrun(0 == ov_stun_ice_encode_error_response(
                     NULL, sizeof(rsp), req, req_len,
                     OV_STUN_ICE_AUTH_BAD_REQUEST, "pass"));
    testrun(0 == ov_stun_ice_encode_error_response(
                     rsp, 19, req, req_len, OV_STUN_ICE_AUTH_BAD_REQUEST,
                     "pass"));
    testrun(0 == ov_stun_ice_encode_error_response(
                     rsp, sizeof(rsp), NULL, req_len,
                     OV_STUN_ICE_AUTH_BAD_REQUEST, "pass"));
    testrun(0 == ov_stun_ice_encode_error_response(
                     rsp, sizeof(rsp), req, 19, OV_STUN_ICE_AUTH_BAD_REQUEST,
                     "pass"));

    /* buffer too small for the error code, the MESSAGE-INTEGRITY, the
     * FINGERPRINT */

    len = ov_stun_ice_encode_error_response(
        rsp, sizeof(rsp), req, req_len, OV_STUN_ICE_AUTH_ROLE_CONFLICT, "pass");
    testrun(len > 20 + 24 + 8);

    testrun(0 == ov_stun_ice_encode_error_response(
                     rsp, 24, req, req_len, OV_STUN_ICE_AUTH_ROLE_CONFLICT,
                     "pass"));
    testrun(0 == ov_stun_ice_encode_error_response(
                     rsp, len - 9, req, req_len, OV_STUN_ICE_AUTH_ROLE_CONFLICT,
                     "pass"));
    testrun(0 == ov_stun_ice_encode_error_response(
                     rsp, len - 1, req, req_len, OV_STUN_ICE_AUTH_ROLE_CONFLICT,
                     "pass"));
    testrun(len == ov_stun_ice_encode_error_response(
                       rsp, len, req, req_len, OV_STUN_ICE_AUTH_ROLE_CONFLICT,
                       "pass"));

    /* a success response has no error code, an error code of class 0 is
     * none */

    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(req, req_len, attr, 32));
    code = 1;
    testrun(!ov_stun_ice_auth_decode_error_code(req, req_len, attr, 32, &code));

    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(rsp, len, attr, 32));
    uint8_t *err = ov_stun_attributes_get_type(attr, 32, STUN_ERROR_CODE);
    testrun(err);
    err[6] = 0;
    testrun(!ov_stun_ice_auth_decode_error_code(rsp, len, attr, 32, &code));
    testrun(0 == code);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_encode_binding_request_input(void) {

    uint8_t buf[1024] = {0};
    uint8_t txid[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    uint8_t *attr[32] = {0};

    testrun(0 == ov_stun_ice_encode_binding_request(NULL, sizeof(buf), txid,
                                                    "loc", "rem", "pass", 1,
                                                    true, 42, false));
    testrun(0 == ov_stun_ice_encode_binding_request(buf, 19, txid, "loc", "rem",
                                                    "pass", 1, true, 42,
                                                    false));
    testrun(0 == ov_stun_ice_encode_binding_request(buf, sizeof(buf), NULL,
                                                    "loc", "rem", "pass", 1,
                                                    true, 42, false));
    testrun(0 == ov_stun_ice_encode_binding_request(buf, sizeof(buf), txid,
                                                    NULL, "rem", "pass", 1,
                                                    true, 42, false));
    testrun(0 == ov_stun_ice_encode_binding_request(buf, sizeof(buf), txid, "",
                                                    "rem", "pass", 1, true, 42,
                                                    false));
    testrun(0 == ov_stun_ice_encode_binding_request(buf, sizeof(buf), txid,
                                                    "loc", NULL, "pass", 1,
                                                    true, 42, false));
    testrun(0 == ov_stun_ice_encode_binding_request(buf, sizeof(buf), txid,
                                                    "loc", "", "pass", 1, true,
                                                    42, false));
    testrun(0 == ov_stun_ice_encode_binding_request(buf, sizeof(buf), txid,
                                                    "loc", "rem", NULL, 1, true,
                                                    42, false));

    /* username "remote:local" of more than 512 bytes */

    char ufrag[300] = {0};
    memset(ufrag, 'u', sizeof(ufrag) - 1);
    testrun(0 == ov_stun_ice_encode_binding_request(buf, sizeof(buf), txid,
                                                    ufrag, ufrag, "pass", 1,
                                                    true, 42, false));

    /* two ufrags of the most of 256 characters: 513 bytes, which a
     * USERNAME may have (the buffer had no room for the zero) */

    char max_ufrag[257] = {0};
    memset(max_ufrag, 'm', 256);
    uint8_t large[1024] = {0};
    size_t max_len = ov_stun_ice_encode_binding_request(
        large, sizeof(large), txid, max_ufrag, max_ufrag, "pass", 1, true, 42,
        false);
    testrun(0 < max_len);
    testrun(ov_stun_frame_is_valid(large, max_len));

    // one more is refused
    char over[258] = {0};
    memset(over, 'o', 257);
    testrun(0 == ov_stun_ice_encode_binding_request(large, sizeof(large), txid,
                                                    over, max_ufrag, "pass", 1,
                                                    true, 42, false));

    /* controlled, without USE-CANDIDATE:
     * header 20, ICE-CONTROLLED 12, PRIORITY 8, USERNAME 4 + 7 + 1,
     * MESSAGE-INTEGRITY 24, FINGERPRINT 8 */

    size_t expect = 20 + 12 + 8 + 12 + 24 + 8;

    size_t len = ov_stun_ice_encode_binding_request(
        buf, sizeof(buf), txid, "loc", "rem", "pass", 0x01020304, false,
        0x1122334455667788, false);
    testrun(expect == len);
    testrun(ov_stun_frame_is_valid(buf, len));
    testrun(ov_stun_frame_class_is_request(buf, len));
    testrun(STUN_BINDING == ov_stun_frame_get_method(buf, len));
    testrun(0 == memcmp(txid, ov_stun_frame_get_transaction_id(buf, len), 12));

    testrun(ov_stun_frame_slice(buf, len, attr, 32));
    testrun(ICE_CONTROLLED == ov_stun_attribute_get_type(attr[0], 4));
    testrun(ICE_PRIORITY == ov_stun_attribute_get_type(attr[1], 4));
    testrun(STUN_USERNAME == ov_stun_attribute_get_type(attr[2], 4));
    testrun(STUN_MESSAGE_INTEGRITY == ov_stun_attribute_get_type(attr[3], 4));
    testrun(STUN_FINGERPRINT == ov_stun_attribute_get_type(attr[4], 4));
    testrun(NULL == attr[5]);

    uint8_t tiebreaker[8] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
    uint8_t priority[4] = {0x01, 0x02, 0x03, 0x04};
    testrun(0 == memcmp(attr[0] + 4, tiebreaker, 8));
    testrun(0 == memcmp(attr[1] + 4, priority, 4));

    // the username is remote:local
    testrun(7 == ov_stun_attribute_get_length(attr[2], 4));
    testrun(0 == memcmp(attr[2] + 4, "rem:loc", 7));

    testrun(ov_stun_check_fingerprint(buf, len, attr, 32, true));
    testrun(ov_stun_check_message_integrity(buf, len, attr, 32,
                                            (uint8_t *)"pass", 4, true));

    /* a buffer of exactly the size is enough, one byte less is not */

    uint8_t exact[128] = {0};
    testrun(0 == ov_stun_ice_encode_binding_request(
                     exact, expect - 1, txid, "loc", "rem", "pass", 0x01020304,
                     false, 0x1122334455667788, false));
    testrun(expect == ov_stun_ice_encode_binding_request(
                          exact, expect, txid, "loc", "rem", "pass", 0x01020304,
                          false, 0x1122334455667788, false));
    testrun(0 == memcmp(exact, buf, expect));

    /* USE-CANDIDATE adds 4 bytes, behind the role */

    len = ov_stun_ice_encode_binding_request(
        buf, sizeof(buf), txid, "loc", "rem", "pass", 0x01020304, false,
        0x1122334455667788, true);
    testrun(expect + 4 == len);
    memset(attr, 0, sizeof(attr));
    testrun(ov_stun_frame_slice(buf, len, attr, 32));
    testrun(ICE_CONTROLLED == ov_stun_attribute_get_type(attr[0], 4));
    testrun(ICE_USE_CANDIDATE == ov_stun_attribute_get_type(attr[1], 4));
    testrun(ICE_PRIORITY == ov_stun_attribute_get_type(attr[2], 4));

    testrun(0 == ov_stun_ice_encode_binding_request(
                     exact, expect + 3, txid, "loc", "rem", "pass", 0x01020304,
                     false, 0x1122334455667788, true));

    /* the request written as controlled is verified as of a controlled
     * peer */

    test_creds tc = {
        .expected_ufrag = "rem",
        .creds = {.local_pass = "pass", .controlling = true, .tiebreaker = 1},
    };
    ov_stun_ice_auth_request req = {0};
    testrun(OV_STUN_ICE_AUTH_OK ==
            ov_stun_ice_auth_verify_request(buf, len, attr, 32, true, lookup_cb,
                                            &tc, &req));
    testrun(0x01020304 == req.priority);
    testrun(req.use_candidate);
    testrun(!req.role_change_needed);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_encode_success_response_input(void) {

    uint8_t req[512] = {0};
    uint8_t rsp[512] = {0};
    uint8_t txid[12] = {1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6};

    size_t req_len = ov_stun_ice_encode_binding_request(
        req, sizeof(req), txid, "peerU", "localU", "pass", 42, true, 1, false);
    testrun(req_len > 20);

    struct sockaddr_storage sa = {0};
    testrun(ov_socket_fill_sockaddr_storage(&sa, AF_INET, "192.0.2.10", 54321));

    testrun(0 == ov_stun_ice_encode_success_response(NULL, sizeof(rsp), req,
                                                     req_len, &sa, "pass"));
    testrun(0 == ov_stun_ice_encode_success_response(rsp, 19, req, req_len, &sa,
                                                     "pass"));
    testrun(0 == ov_stun_ice_encode_success_response(rsp, sizeof(rsp), NULL,
                                                     req_len, &sa, "pass"));
    testrun(0 == ov_stun_ice_encode_success_response(rsp, sizeof(rsp), req, 19,
                                                     &sa, "pass"));
    testrun(0 == ov_stun_ice_encode_success_response(rsp, sizeof(rsp), req,
                                                     req_len, NULL, "pass"));
    testrun(0 == ov_stun_ice_encode_success_response(rsp, sizeof(rsp), req,
                                                     req_len, &sa, NULL));
    testrun(0 == ov_stun_ice_encode_success_response(rsp, sizeof(rsp), req,
                                                     req_len, &sa, ""));

    /* an address of no family cannot be mapped */

    struct sockaddr_storage none = {0};
    testrun(0 == ov_stun_ice_encode_success_response(rsp, sizeof(rsp), req,
                                                     req_len, &none, "pass"));

    /* header 20, XOR-MAPPED-ADDRESS 12, MESSAGE-INTEGRITY 24,
     * FINGERPRINT 8 */

    size_t len = ov_stun_ice_encode_success_response(rsp, sizeof(rsp), req,
                                                     req_len, &sa, "pass");
    testrun(20 + 12 + 24 + 8 == len);

    // XOR-MAPPED-ADDRESS: 192.0.2.10:54321 xor the magic cookie
    uint8_t xmap[12] = {0x00,
                        0x20,
                        0x00,
                        0x08,
                        0x00,
                        0x01,
                        (uint8_t)((54321 >> 8) ^ 0x21),
                        (uint8_t)((54321 & 0xFF) ^ 0x12),
                        192 ^ 0x21,
                        0 ^ 0x12,
                        2 ^ 0xA4,
                        10 ^ 0x42};
    testrun(0 == memcmp(rsp + 20, xmap, 12));

    /* buffer too small for the address, the MESSAGE-INTEGRITY, the
     * FINGERPRINT */

    uint8_t small[128] = {0};
    testrun(0 == ov_stun_ice_encode_success_response(small, 31, req, req_len,
                                                     &sa, "pass"));
    testrun(0 == ov_stun_ice_encode_success_response(small, 55, req, req_len,
                                                     &sa, "pass"));
    testrun(0 == ov_stun_ice_encode_success_response(small, 63, req, req_len,
                                                     &sa, "pass"));
    testrun(64 == ov_stun_ice_encode_success_response(small, 64, req, req_len,
                                                      &sa, "pass"));
    testrun(0 == memcmp(small, rsp, 64));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int all_tests(void) {

    testrun_init();
    testrun_test(test_binding_request_roundtrip_and_roles);
    testrun_test(test_post_integrity_smuggling_ignored);
    testrun_test(test_response_encode_and_verify);
    testrun_test(test_verify_request_input);
    testrun_test(test_verify_request_attributes);
    testrun_test(test_verify_request_unprotected_attributes);
    testrun_test(test_verify_request_role_conflict);
    testrun_test(test_verify_request_fingerprint);
    testrun_test(test_verify_response_input);
    testrun_test(test_decode_success_attrs);
    testrun_test(test_decode_error_code);
    testrun_test(test_encode_binding_request_input);
    testrun_test(test_encode_success_response_input);
    return testrun_counter;
}

testrun_run(all_tests);

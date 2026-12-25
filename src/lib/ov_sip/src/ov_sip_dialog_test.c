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
        @file           ov_sip_dialog_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        @brief          Unit tests for ov_sip_dialog and ov_sip_compose.

        ------------------------------------------------------------------------
*/
#include "ov_sip_dialog.c"
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static ov_sip_message *parse_raw(const char *raw) {

    return ov_sip_parse_datagram((const uint8_t *)raw, strlen(raw),
                                 (ov_sip_message_config){0});
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_dialog_create_uac(void) {

    const char *raw_inv =
        "INVITE sips:bob@example.com SIP/2.0\r\n"
        "Via: SIP/2.0/TLS 127.0.0.1:5061;branch=z9hG4bK111\r\n"
        "From: \"Alice\" <sips:alice@example.com>;tag=atag1\r\n"
        "To: <sips:bob@example.com>\r\n"
        "Call-ID: cid-uac-1@example.com\r\n"
        "CSeq: 42 INVITE\r\n"
        "Contact: <sips:alice@127.0.0.1:5061>\r\n"
        "Content-Length: 0\r\n\r\n";

    const char *raw_ok =
        "SIP/2.0 200 OK\r\n"
        "Via: SIP/2.0/TLS 127.0.0.1:5061;branch=z9hG4bK111\r\n"
        "Record-Route: <sip:p1.example.com;lr>, <sip:p2.example.com;lr>\r\n"
        "From: \"Alice\" <sips:alice@example.com>;tag=atag1\r\n"
        "To: <sips:bob@example.com>;tag=btag2\r\n"
        "Call-ID: cid-uac-1@example.com\r\n"
        "CSeq: 42 INVITE\r\n"
        "Contact: <sips:bob@10.0.0.2:5061>\r\n"
        "Content-Length: 0\r\n\r\n";

    ov_sip_message *inv = parse_raw(raw_inv);
    ov_sip_message *ok = parse_raw(raw_ok);
    testrun(inv && ok);

    /* Invalid inputs */
    testrun(NULL == ov_sip_dialog_create_uac(NULL, ok));
    testrun(NULL == ov_sip_dialog_create_uac(inv, NULL));
    testrun(NULL == ov_sip_dialog_create_uac(ok, ok));
    testrun(NULL == ov_sip_dialog_create_uac(inv, inv));

    ov_sip_dialog *dlg = ov_sip_dialog_create_uac(inv, ok);
    testrun(NULL != dlg);

    testrun(0 == strcmp(dlg->call_id, "cid-uac-1@example.com"));
    testrun(0 == strcmp(dlg->local_tag, "atag1"));
    testrun(0 == strcmp(dlg->remote_tag, "btag2"));
    testrun(0 == strcmp(dlg->remote_target, "sips:bob@10.0.0.2:5061"));
    testrun(42 == dlg->local_cseq);
    testrun(!dlg->remote_cseq_set);
    testrun(dlg->secure);

    /* UAC route set is reversed Record-Route order (RFC 3261 12.1.2) */
    testrun(2 == dlg->routes);
    testrun(0 == strcmp(dlg->route[0], "<sip:p2.example.com;lr>"));
    testrun(0 == strcmp(dlg->route[1], "<sip:p1.example.com;lr>"));

    testrun(NULL == ov_sip_dialog_free(dlg));
    testrun(NULL == ov_sip_dialog_free(NULL));

    /* Missing Contact or wildcard Contact must fail */
    const char *raw_ok_nocontact =
        "SIP/2.0 200 OK\r\n"
        "Via: SIP/2.0/TLS 127.0.0.1:5061;branch=z9hG4bK111\r\n"
        "From: <sips:alice@example.com>;tag=atag1\r\n"
        "To: <sips:bob@example.com>;tag=btag2\r\n"
        "Call-ID: cid-uac-1@example.com\r\n"
        "CSeq: 42 INVITE\r\n"
        "Content-Length: 0\r\n\r\n";
    ov_sip_message *ok_nc = parse_raw(raw_ok_nocontact);
    testrun(NULL != ok_nc);
    testrun(NULL == ov_sip_dialog_create_uac(inv, ok_nc));
    ov_sip_message_free(ok_nc);

    const char *raw_ok_wild =
        "SIP/2.0 200 OK\r\n"
        "Via: SIP/2.0/TLS 127.0.0.1:5061;branch=z9hG4bK111\r\n"
        "From: <sips:alice@example.com>;tag=atag1\r\n"
        "To: <sips:bob@example.com>;tag=btag2\r\n"
        "Call-ID: cid-uac-1@example.com\r\n"
        "CSeq: 42 INVITE\r\n"
        "Contact: *\r\n"
        "Content-Length: 0\r\n\r\n";
    ov_sip_message *ok_w = parse_raw(raw_ok_wild);
    testrun(NULL != ok_w);
    testrun(NULL == ov_sip_dialog_create_uac(inv, ok_w));
    ov_sip_message_free(ok_w);

    /* RFC 2543 response without To tag yields empty remote_tag */
    const char *raw_ok_2543 =
        "SIP/2.0 200 OK\r\n"
        "Via: SIP/2.0/TLS 127.0.0.1:5061;branch=z9hG4bK111\r\n"
        "From: <sips:alice@example.com>;tag=atag1\r\n"
        "To: <sips:bob@example.com>\r\n"
        "Call-ID: cid-uac-1@example.com\r\n"
        "CSeq: 42 INVITE\r\n"
        "Contact: <sip:bob@10.0.0.2:5060>\r\n"
        "Content-Length: 0\r\n\r\n";
    ov_sip_message *ok_2543 = parse_raw(raw_ok_2543);
    testrun(NULL != ok_2543);
    dlg = ov_sip_dialog_create_uac(inv, ok_2543);
    testrun(NULL != dlg);
    testrun(0 == strcmp(dlg->remote_tag, ""));
    ov_sip_dialog_free(dlg);
    ov_sip_message_free(ok_2543);

    ov_sip_message_free(inv);
    ov_sip_message_free(ok);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_dialog_create_uas(void) {

    const char *raw_inv =
        "INVITE sip:bob@example.com SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK222\r\n"
        "Record-Route: <sip:p1.example.com;lr>\r\n"
        "Record-Route: <sip:p2.example.com;lr>\r\n"
        "From: <sip:alice@example.com>;tag=atag1\r\n"
        "To: <sip:bob@example.com>\r\n"
        "Call-ID: cid-uas-1@example.com\r\n"
        "CSeq: 7 INVITE\r\n"
        "Contact: <sip:alice@10.0.0.1:5060>\r\n"
        "Content-Length: 0\r\n\r\n";

    ov_sip_message *inv = parse_raw(raw_inv);
    testrun(NULL != inv);

    testrun(NULL == ov_sip_dialog_create_uas(NULL, "btag"));
    testrun(NULL == ov_sip_dialog_create_uas(inv, NULL));
    testrun(NULL == ov_sip_dialog_create_uas(inv, ""));

    ov_sip_dialog *dlg = ov_sip_dialog_create_uas(inv, "btag9");
    testrun(NULL != dlg);

    testrun(0 == strcmp(dlg->call_id, "cid-uas-1@example.com"));
    testrun(0 == strcmp(dlg->local_tag, "btag9"));
    testrun(0 == strcmp(dlg->remote_tag, "atag1"));
    testrun(0 == strcmp(dlg->local, "<sip:bob@example.com>;tag=btag9"));
    testrun(0 == strcmp(dlg->remote, "<sip:alice@example.com>;tag=atag1"));
    testrun(0 == strcmp(dlg->remote_target, "sip:alice@10.0.0.1:5060"));
    testrun(0 == dlg->local_cseq);
    testrun(dlg->remote_cseq_set);
    testrun(7 == dlg->remote_cseq);
    testrun(!dlg->secure);

    /* UAS route set preserves Record-Route order (RFC 3261 12.1.1) */
    testrun(2 == dlg->routes);
    testrun(0 == strcmp(dlg->route[0], "<sip:p1.example.com;lr>"));
    testrun(0 == strcmp(dlg->route[1], "<sip:p2.example.com;lr>"));

    ov_sip_dialog_free(dlg);
    ov_sip_message_free(inv);

    /* Existing To tag in request is preserved */
    const char *raw_inv_tagged =
        "INVITE sip:bob@example.com SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK223\r\n"
        "From: <sip:alice@example.com>;tag=atag1\r\n"
        "To: <sip:bob@example.com>;tag=existing\r\n"
        "Call-ID: cid-uas-2@example.com\r\n"
        "CSeq: 1 INVITE\r\n"
        "Contact: <sip:alice@10.0.0.1:5060>\r\n"
        "Content-Length: 0\r\n\r\n";
    inv = parse_raw(raw_inv_tagged);
    testrun(NULL != inv);
    dlg = ov_sip_dialog_create_uas(inv, "ignored");
    testrun(NULL != dlg);
    testrun(0 == strcmp(dlg->local_tag, "existing"));
    testrun(0 == strcmp(dlg->local, "<sip:bob@example.com>;tag=existing"));
    ov_sip_dialog_free(dlg);
    ov_sip_message_free(inv);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_dialog_matches_and_check_request(void) {

    const char *raw_inv =
        "INVITE sip:bob@example.com SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK300\r\n"
        "From: <sip:alice@example.com>;tag=a1\r\n"
        "To: <sip:bob@example.com>\r\n"
        "Call-ID: cid-match@example.com\r\n"
        "CSeq: 10 INVITE\r\n"
        "Contact: <sip:alice@10.0.0.1:5060>\r\n"
        "Content-Length: 0\r\n\r\n";

    ov_sip_message *inv = parse_raw(raw_inv);
    testrun(NULL != inv);

    ov_sip_dialog *uas = ov_sip_dialog_create_uas(inv, "b2");
    testrun(NULL != uas);

    /* Incoming in-dialog BYE from Alice -> To has local_tag, From has remote_tag */
    const char *raw_bye =
        "BYE sip:bob@10.0.0.2:5060 SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK301\r\n"
        "From: <sip:alice@example.com>;tag=a1\r\n"
        "To: <sip:bob@example.com>;tag=b2\r\n"
        "Call-ID: cid-match@example.com\r\n"
        "CSeq: 11 BYE\r\n"
        "Contact: <sip:should-not-refresh@10.0.0.9:5060>\r\n"
        "Content-Length: 0\r\n\r\n";
    ov_sip_message *bye = parse_raw(raw_bye);
    testrun(NULL != bye);

    testrun(!ov_sip_dialog_matches(NULL, bye));
    testrun(!ov_sip_dialog_matches(uas, NULL));
    testrun(ov_sip_dialog_matches(uas, bye));

    /* Swapped tags or wrong Call-ID must not match */
    const char *raw_wrong_tag =
        "BYE sip:bob@10.0.0.2:5060 SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK302\r\n"
        "From: <sip:alice@example.com>;tag=b2\r\n"
        "To: <sip:bob@example.com>;tag=a1\r\n"
        "Call-ID: cid-match@example.com\r\n"
        "CSeq: 11 BYE\r\n"
        "Content-Length: 0\r\n\r\n";
    ov_sip_message *wrong = parse_raw(raw_wrong_tag);
    testrun(NULL != wrong);
    testrun(!ov_sip_dialog_matches(uas, wrong));
    ov_sip_message_free(wrong);

    /* Response to a UAS-originated request: From has local_tag, To has remote_tag */
    const char *raw_resp =
        "SIP/2.0 200 OK\r\n"
        "Via: SIP/2.0/UDP 10.0.0.2:5060;branch=z9hG4bK303\r\n"
        "From: <sip:bob@example.com>;tag=b2\r\n"
        "To: <sip:alice@example.com>;tag=a1\r\n"
        "Call-ID: cid-match@example.com\r\n"
        "CSeq: 1 BYE\r\n"
        "Content-Length: 0\r\n\r\n";
    ov_sip_message *resp = parse_raw(raw_resp);
    testrun(NULL != resp);
    testrun(ov_sip_dialog_matches(uas, resp));
    ov_sip_message_free(resp);

    /* CSeq ordering and target refresh checks */
    uint16_t code = 999;
    testrun(!ov_sip_dialog_check_request(NULL, bye, &code));
    testrun(400 == code);

    /* Out-of-order CSeq (9 < 10) -> 500 */
    const char *raw_old =
        "BYE sip:bob@10.0.0.2:5060 SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK304\r\n"
        "From: <sip:alice@example.com>;tag=a1\r\n"
        "To: <sip:bob@example.com>;tag=b2\r\n"
        "Call-ID: cid-match@example.com\r\n"
        "CSeq: 9 BYE\r\n"
        "Content-Length: 0\r\n\r\n";
    ov_sip_message *old = parse_raw(raw_old);
    testrun(NULL != old);
    testrun(!ov_sip_dialog_check_request(uas, old, &code));
    testrun(500 == code);
    testrun(10 == uas->remote_cseq);
    ov_sip_message_free(old);

    /* Valid BYE advances remote_cseq but does NOT refresh remote_target */
    testrun(ov_sip_dialog_check_request(uas, bye, &code));
    testrun(0 == code);
    testrun(11 == uas->remote_cseq);
    testrun(0 == strcmp(uas->remote_target, "sip:alice@10.0.0.1:5060"));

    /* Duplicate CSeq (11 == 11) for non-ACK must be rejected with 500 (RFC 3261 §12.2.2) */
    testrun(!ov_sip_dialog_check_request(uas, bye, &code));
    testrun(500 == code);
    testrun(11 == uas->remote_cseq);

    /* Duplicate CSeq for ACK is allowed */
    const char *raw_ack =
        "ACK sip:bob@10.0.0.2:5060 SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK304b\r\n"
        "From: <sip:alice@example.com>;tag=a1\r\n"
        "To: <sip:bob@example.com>;tag=b2\r\n"
        "Call-ID: cid-match@example.com\r\n"
        "CSeq: 11 ACK\r\n"
        "Content-Length: 0\r\n\r\n";
    ov_sip_message *ack_same = parse_raw(raw_ack);
    testrun(NULL != ack_same);
    testrun(ov_sip_dialog_check_request(uas, ack_same, &code));
    testrun(0 == code);
    ov_sip_message_free(ack_same);

    /* re-INVITE advances remote_cseq AND refreshes remote_target */
    const char *raw_reinv =
        "INVITE sip:bob@10.0.0.2:5060 SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK305\r\n"
        "From: <sip:alice@example.com>;tag=a1\r\n"
        "To: <sip:bob@example.com>;tag=b2\r\n"
        "Call-ID: cid-match@example.com\r\n"
        "CSeq: 12 INVITE\r\n"
        "Contact: <sip:alice@10.0.0.99:5070>\r\n"
        "Content-Length: 0\r\n\r\n";
    ov_sip_message *reinv = parse_raw(raw_reinv);
    testrun(NULL != reinv);
    testrun(ov_sip_dialog_check_request(uas, reinv, &code));
    testrun(0 == code);
    testrun(12 == uas->remote_cseq);
    testrun(0 == strcmp(uas->remote_target, "sip:alice@10.0.0.99:5070"));

    ov_sip_message_free(reinv);
    ov_sip_message_free(bye);
    ov_sip_dialog_free(uas);
    ov_sip_message_free(inv);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_dialog_routing_and_headers(void) {

    /* 1. Strict router first, loose router second (RFC 3261 12.2.1.1) */
    const char *raw_inv =
        "INVITE sip:bob@example.com SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK400\r\n"
        "Record-Route: <sip:strict.example.com>, <sip:loose.example.com;lr>\r\n"
        "From: <sip:alice@example.com>;tag=a1\r\n"
        "To: <sip:bob@example.com>\r\n"
        "Call-ID: cid-route@example.com\r\n"
        "CSeq: 1 INVITE\r\n"
        "Contact: <sip:alice@10.0.0.1:5060>\r\n"
        "Content-Length: 0\r\n\r\n";

    ov_sip_message *inv = parse_raw(raw_inv);
    testrun(NULL != inv);
    ov_sip_dialog *dlg = ov_sip_dialog_create_uas(inv, "b1");
    testrun(NULL != dlg);

    char *ruri = ov_sip_dialog_request_uri(dlg);
    char *hop = ov_sip_dialog_next_hop(dlg);
    testrun(ruri && hop);
    testrun(0 == strcmp(ruri, "sip:strict.example.com"));
    testrun(0 == strcmp(hop, "sip:strict.example.com"));

    ov_sip_message *req = ov_sip_create_request((ov_sip_message_config){0},
                                                OV_SIP_VERSION, OV_SIP_METHOD_BYE,
                                                ruri);
    testrun(NULL != req);
    testrun(ov_sip_message_add_header(req, OV_SIP_VIA,
                                      "SIP/2.0/UDP 10.0.0.2:5060;branch=z9hG4bK401"));
    uint32_t cseq = 0;
    testrun(ov_sip_dialog_add_header(dlg, req, OV_SIP_METHOD_BYE, &cseq));
    testrun(1 == cseq);
    testrun(1 == dlg->local_cseq);
    req = ov_sip_message_finish(req, NULL, (ov_memory_pointer){0});
    testrun(NULL != req);

    /* Route headers: remaining route (<sip:loose...;lr>) + remote target last */
    ov_sip_value_iterator it = {0};
    ov_memory_pointer val = {0};
    testrun(ov_sip_message_value_next(req, OV_SIP_ROUTE, &it, &val));
    testrun(ov_sip_pointer_equals(val, "<sip:loose.example.com;lr>"));
    testrun(ov_sip_message_value_next(req, OV_SIP_ROUTE, &it, &val));
    testrun(ov_sip_pointer_equals(val, "<sip:alice@10.0.0.1:5060>"));
    testrun(!ov_sip_message_value_next(req, OV_SIP_ROUTE, &it, &val));

    /* Explicit CSeq (e.g. ACK) does not advance local_cseq */
    ov_sip_message *ack = ov_sip_create_request((ov_sip_message_config){0},
                                                OV_SIP_VERSION, OV_SIP_METHOD_ACK,
                                                ruri);
    uint32_t fixed = 99;
    testrun(ov_sip_dialog_add_header(dlg, ack, OV_SIP_METHOD_ACK, &fixed));
    testrun(99 == fixed);
    testrun(1 == dlg->local_cseq);
    ov_sip_message_free(ack);

    /* CSeq overflow guard (>= 2^31 - 1) */
    dlg->local_cseq = 0x7fffffff;
    ov_sip_message *ovf = ov_sip_create_request((ov_sip_message_config){0},
                                                OV_SIP_VERSION, OV_SIP_METHOD_BYE,
                                                ruri);
    cseq = 0;
    testrun(!ov_sip_dialog_add_header(dlg, ovf, OV_SIP_METHOD_BYE, &cseq));
    ov_sip_message_free(ovf);

    free(ruri);
    free(hop);
    ov_sip_message_free(req);
    ov_sip_dialog_free(dlg);
    ov_sip_message_free(inv);

    /* 2. Loose router first: Request-URI is remote_target, next_hop is proxy */
    const char *raw_loose =
        "INVITE sip:bob@example.com SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK410\r\n"
        "Record-Route: <sip:loose1.example.com;lr>\r\n"
        "From: <sip:alice@example.com>;tag=a1\r\n"
        "To: <sip:bob@example.com>\r\n"
        "Call-ID: cid-loose@example.com\r\n"
        "CSeq: 1 INVITE\r\n"
        "Contact: <sip:alice@10.0.0.1:5060>\r\n"
        "Content-Length: 0\r\n\r\n";
    inv = parse_raw(raw_loose);
    testrun(NULL != inv);
    dlg = ov_sip_dialog_create_uas(inv, "b2");
    testrun(NULL != dlg);

    ruri = ov_sip_dialog_request_uri(dlg);
    hop = ov_sip_dialog_next_hop(dlg);
    testrun(0 == strcmp(ruri, "sip:alice@10.0.0.1:5060"));
    testrun(0 == strcmp(hop, "sip:loose1.example.com;lr"));

    free(ruri);
    free(hop);
    ov_sip_dialog_free(dlg);
    ov_sip_message_free(inv);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_compose_helpers(void) {

    testrun(0 == strcmp(ov_sip_reason_phrase(100), "Trying"));
    testrun(0 == strcmp(ov_sip_reason_phrase(180), "Ringing"));
    testrun(0 == strcmp(ov_sip_reason_phrase(200), "OK"));
    testrun(0 == strcmp(ov_sip_reason_phrase(423), "Interval Too Brief"));
    testrun(0 == strcmp(ov_sip_reason_phrase(491), "Request Pending"));
    testrun(0 == strcmp(ov_sip_reason_phrase(603), "Decline"));
    /* Unknown codes fall back to class phrase */
    testrun(0 == strcmp(ov_sip_reason_phrase(299), "OK"));
    testrun(0 == strcmp(ov_sip_reason_phrase(499), "Bad Request"));
    testrun(0 == strcmp(ov_sip_reason_phrase(999), "Unknown"));

    const char *raw_req =
        "INVITE sip:bob@example.com SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK500\r\n"
        "From: <sip:alice@example.com>;tag=a1\r\n"
        "To: <sip:bob@example.com>\r\n"
        "Call-ID: cid-compose@example.com\r\n"
        "CSeq: 1 INVITE\r\n"
        "Timestamp: 54\r\n"
        "Content-Length: 0\r\n\r\n";

    ov_sip_message *req = parse_raw(raw_req);
    testrun(NULL != req);

    /* Invalid response codes rejected */
    testrun(NULL == ov_sip_message_create_response(req, 99, NULL, "t"));
    testrun(NULL == ov_sip_message_create_response(req, 700, NULL, "t"));

    /* 100 Trying copies Timestamp and does NOT add To tag */
    ov_sip_message *r100 = ov_sip_message_create_response(req, 100, NULL, "t1");
    testrun(NULL != r100);
    r100 = ov_sip_message_finish(r100, NULL, (ov_memory_pointer){0});
    testrun(NULL != r100);
    ov_sip_address to = {0};
    testrun(ov_sip_message_get_to(r100, &to));
    testrun(NULL == ov_sip_params_get(&to.params, "tag"));
    testrun(NULL != ov_sip_message_header(r100, OV_SIP_TIMESTAMP));
    ov_sip_message_free(r100);

    /* 200 OK adds To tag and body with Content-Type/Content-Length */
    ov_sip_message *r200 = ov_sip_message_create_response(req, 200, NULL, "t2");
    testrun(NULL != r200);
    const char *sdp = "v=0\r\n";
    ov_memory_pointer body = {.start = (uint8_t *)sdp, .length = strlen(sdp)};
    r200 = ov_sip_message_finish(r200, "application/sdp", body);
    testrun(NULL != r200);
    testrun(ov_sip_message_get_to(r200, &to));
    const ov_sip_param *tag = ov_sip_params_get(&to.params, "tag");
    testrun(tag && ov_sip_pointer_equals(tag->value, "t2"));
    testrun(r200->body.length == strlen(sdp));
    testrun(0 == memcmp(r200->body.start, sdp, strlen(sdp)));
    ov_sip_message_free(r200);

    /* Body without Content-Type must fail and free msg */
    ov_sip_message *bad = ov_sip_message_create_response(req, 200, NULL, "t3");
    testrun(NULL != bad);
    testrun(NULL == ov_sip_message_finish(bad, NULL, body));

    ov_sip_message_free(req);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An INVITE with whatever is given as lines of its own */
static ov_sip_message *invite_with(const char *uri, const char *to_params,
                                   const char *from_params,
                                   const char *lines) {

    char raw[2048] = {0};

    snprintf(raw, sizeof(raw),
             "INVITE %s SIP/2.0\r\n"
             "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK900\r\n"
             "From: <sip:alice@example.com>%s\r\n"
             "To: <sip:bob@example.com>%s\r\n"
             "Call-ID: cid-edge@example.com\r\n"
             "CSeq: 5 INVITE\r\n"
             "%s"
             "Content-Length: 0\r\n\r\n",
             uri, from_params, to_params, lines);

    return parse_raw(raw);
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *in_dialog(const char *method, uint32_t cseq,
                                 const char *from_params,
                                 const char *lines) {

    char raw[2048] = {0};

    snprintf(raw, sizeof(raw),
             "%s sip:bob@10.0.0.2 SIP/2.0\r\n"
             "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK901\r\n"
             "From: <sip:alice@example.com>%s\r\n"
             "To: <sip:bob@example.com>;tag=b1\r\n"
             "Call-ID: cid-edge@example.com\r\n"
             "CSeq: %u %s\r\n"
             "%s"
             "Content-Length: 0\r\n\r\n",
             method, from_params, cseq, method, lines);

    return parse_raw(raw);
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_dialog_create_edges(void) {

    const char *contact = "Contact: <sip:alice@10.0.0.1:5060>\r\n";

    /* no tag to become the local one, a response */

    ov_sip_message *inv =
        invite_with("sip:bob@example.com", "", ";tag=a1", contact);
    testrun(inv);

    testrun(NULL == ov_sip_dialog_create_uas(inv, NULL));
    testrun(NULL == ov_sip_dialog_create_uas(inv, ""));
    testrun(NULL == ov_sip_dialog_create_uas(NULL, "b1"));

    ov_sip_message *res = parse_raw(
        "SIP/2.0 200 OK\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK900\r\n"
        "From: <sip:alice@example.com>;tag=a1\r\n"
        "To: <sip:bob@example.com>;tag=b1\r\n"
        "Call-ID: cid-edge@example.com\r\n"
        "CSeq: 5 INVITE\r\n"
        "Contact: <sip:bob@10.0.0.2>\r\n"
        "Content-Length: 0\r\n\r\n");
    testrun(res);
    testrun(NULL == ov_sip_dialog_create_uas(res, "b1"));

    /* The dialog: not secure, as the Request-URI is no SIPS one */

    ov_sip_dialog *dlg = ov_sip_dialog_create_uas(inv, "b1");
    testrun(dlg);
    testrun(!dlg->secure);
    testrun(0 == dlg->routes);
    testrun(NULL == dlg->route);
    testrun(0 == strcmp(dlg->local, "<sip:bob@example.com>;tag=b1"));
    testrun(0 == strcmp(dlg->remote, "<sip:alice@example.com>;tag=a1"));
    testrun(5 == dlg->remote_cseq);
    testrun(dlg->remote_cseq_set);
    testrun(0 == dlg->local_cseq);
    dlg = ov_sip_dialog_free(dlg);

    /* header of a message, copied */

    char *value = header_dup(inv, OV_SIP_CALL_ID);
    testrun(value);
    testrun(0 == strcmp(value, "cid-edge@example.com"));
    free(value);
    testrun(NULL == header_dup(inv, "X-Not-There"));

    inv = ov_sip_message_free(inv);

    /* A Request-URI which is no SIP URI at all: not secure */

    inv = invite_with("tel:+1234", "", ";tag=a1", contact);
    testrun(inv);
    testrun(!is_secure(inv));
    dlg = ov_sip_dialog_create_uas(inv, "b1");
    testrun(dlg);
    testrun(!dlg->secure);
    dlg = ov_sip_dialog_free(dlg);
    inv = ov_sip_message_free(inv);

    inv = invite_with("sips:bob@example.com", "", ";tag=a1", contact);
    testrun(inv);
    testrun(is_secure(inv));
    dlg = ov_sip_dialog_create_uas(inv, "b1");
    testrun(dlg);
    testrun(dlg->secure);
    dlg = ov_sip_dialog_free(dlg);
    inv = ov_sip_message_free(inv);

    /* A From without tag, or with a tag without value: a peer of
     * RFC 2543, whose tag is the empty one */

    inv = invite_with("sip:bob@example.com", "", "", contact);
    testrun(inv);
    dlg = ov_sip_dialog_create_uas(inv, "b1");
    testrun(dlg);
    testrun(0 == strcmp(dlg->remote_tag, ""));
    testrun(0 == strcmp(dlg->local_tag, "b1"));

    /* ... which matches requests without From tag only */

    ov_sip_message *bye = in_dialog("BYE", 6, "", "");
    testrun(bye);
    testrun(ov_sip_dialog_matches(dlg, bye));
    bye = ov_sip_message_free(bye);

    bye = in_dialog("BYE", 6, ";tag", "");
    testrun(bye);
    testrun(ov_sip_dialog_matches(dlg, bye));
    bye = ov_sip_message_free(bye);

    bye = in_dialog("BYE", 6, ";tag=a1", "");
    testrun(bye);
    testrun(!ov_sip_dialog_matches(dlg, bye));
    bye = ov_sip_message_free(bye);

    dlg = ov_sip_dialog_free(dlg);
    inv = ov_sip_message_free(inv);

    inv = invite_with("sip:bob@example.com", "", ";tag", contact);
    testrun(inv);
    dlg = ov_sip_dialog_create_uas(inv, "b1");
    testrun(dlg);
    testrun(0 == strcmp(dlg->remote_tag, ""));
    dlg = ov_sip_dialog_free(dlg);
    inv = ov_sip_message_free(inv);

    /* A To with a tag already (a request within some dialog): that tag
     * is the local one, the To is used as it is */

    inv = invite_with("sip:bob@example.com", ";tag=old", ";tag=a1", contact);
    testrun(inv);
    dlg = ov_sip_dialog_create_uas(inv, "b1");
    testrun(dlg);
    testrun(0 == strcmp(dlg->local_tag, "old"));
    testrun(0 == strcmp(dlg->local, "<sip:bob@example.com>;tag=old"));
    dlg = ov_sip_dialog_free(dlg);
    inv = ov_sip_message_free(inv);

    /* The Contact: a SIP or SIPS URI */

    inv = invite_with("sip:bob@example.com", "", ";tag=a1",
                      "Contact: <tel:+1234>\r\n");
    testrun(inv);
    testrun(NULL == contact_dup(inv));
    testrun(NULL == ov_sip_dialog_create_uas(inv, "b1"));
    inv = ov_sip_message_free(inv);

    inv = invite_with("sip:bob@example.com", "", ";tag=a1",
                      "Contact: <sip:al ice@10.0.0.1>\r\n");
    testrun(inv);
    testrun(NULL == contact_dup(inv));
    testrun(NULL == ov_sip_dialog_create_uas(inv, "b1"));
    inv = ov_sip_message_free(inv);

    inv = invite_with("sip:bob@example.com", "", ";tag=a1", "Contact: *\r\n");
    testrun(inv);
    testrun(NULL == contact_dup(inv));
    testrun(NULL == ov_sip_dialog_create_uas(inv, "b1"));
    inv = ov_sip_message_free(inv);

    inv = invite_with("sip:bob@example.com", "", ";tag=a1",
                      "Contact: \"Alice\" <sips:alice@10.0.0.1>;expires=5\r\n");
    testrun(inv);
    value = contact_dup(inv);
    testrun(value);
    testrun(0 == strcmp(value, "sips:alice@10.0.0.1"));
    free(value);
    inv = ov_sip_message_free(inv);

    /* The route set: each item an address */

    char lines[512] = {0};

    snprintf(lines, sizeof(lines), "%sRecord-Route: <sip:p1.example.com;lr>, *\r\n",
             contact);
    inv = invite_with("sip:bob@example.com", "", ";tag=a1", lines);
    testrun(inv);
    testrun(NULL == ov_sip_dialog_create_uas(inv, "b1"));
    inv = ov_sip_message_free(inv);

    snprintf(lines, sizeof(lines),
             "%sRecord-Route: <sip:p1.example.com;lr>\r\n"
             "Record-Route: sip:p 2.example.com\r\n",
             contact);
    inv = invite_with("sip:bob@example.com", "", ";tag=a1", lines);
    testrun(inv);
    testrun(NULL == ov_sip_dialog_create_uas(inv, "b1"));
    inv = ov_sip_message_free(inv);

    /* a malformed Record-Route is no route set without it (it was skipped,
     * the dialog had the route set of the others) */

    snprintf(lines, sizeof(lines),
             "%sRecord-Route: <sip:p1.example.com;lr>>\r\n"
             "Record-Route: <sip:p2.example.com;lr>\r\n",
             contact);
    inv = invite_with("sip:bob@example.com", "", ";tag=a1", lines);
    testrun(inv);
    testrun(NULL == ov_sip_dialog_create_uas(inv, "b1"));
    inv = ov_sip_message_free(inv);

    snprintf(lines, sizeof(lines),
             "%sRecord-Route: <sip:p1.example.com;lr>\r\n"
             "Record-Route: \"x <sip:p2.example.com;lr>\r\n",
             contact);
    inv = invite_with("sip:bob@example.com", "", ";tag=a1", lines);
    testrun(inv);
    testrun(NULL == ov_sip_dialog_create_uas(inv, "b1"));
    inv = ov_sip_message_free(inv);

    /* ... of each Record-Route, in the order of the request */

    snprintf(lines, sizeof(lines),
             "%sRecord-Route: <sip:p1.example.com;lr>\r\n"
             "Record-Route: <sip:p2.example.com>, <sip:p3.example.com;lr>\r\n",
             contact);
    inv = invite_with("sip:bob@example.com", "", ";tag=a1", lines);
    testrun(inv);
    dlg = ov_sip_dialog_create_uas(inv, "b1");
    testrun(dlg);
    testrun(3 == dlg->routes);
    testrun(0 == strcmp(dlg->route[0], "<sip:p1.example.com;lr>"));
    testrun(0 == strcmp(dlg->route[1], "<sip:p2.example.com>"));
    testrun(0 == strcmp(dlg->route[2], "<sip:p3.example.com;lr>"));
    dlg = ov_sip_dialog_free(dlg);
    inv = ov_sip_message_free(inv);

    /* UAC: what a dialog cannot be without */

    inv = parse_raw("INVITE sip:bob@example.com SIP/2.0\r\n"
                    "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK900\r\n"
                    "From: <sip:alice@example.com>;tag=a1\r\n"
                    "To: <sip:bob@example.com>\r\n"
                    "Call-ID: cid-edge@example.com\r\n"
                    "Content-Length: 0\r\n\r\n");
    testrun(inv);
    testrun(NULL == ov_sip_dialog_create_uac(inv, res));
    testrun(NULL == ov_sip_dialog_create_uas(inv, "b1"));
    inv = ov_sip_message_free(inv);

    inv = parse_raw("INVITE sip:bob@example.com SIP/2.0\r\n"
                    "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK900\r\n"
                    "From: <sip:alice@example.com>;tag=a1\r\n"
                    "To: <sip:bob@example.com>\r\n"
                    "CSeq: 5 INVITE\r\n"
                    "Content-Length: 0\r\n\r\n");
    testrun(inv);
    testrun(NULL == ov_sip_dialog_create_uac(inv, res));
    testrun(NULL == ov_sip_dialog_create_uas(inv, "b1"));
    inv = ov_sip_message_free(inv);

    res = ov_sip_message_free(res);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_dialog_verify_and_accept(void) {

    ov_sip_message *inv = invite_with("sip:bob@example.com", "", ";tag=a1",
                                      "Contact: <sip:alice@10.0.0.1:5060>\r\n");
    testrun(inv);

    ov_sip_dialog *dlg = ov_sip_dialog_create_uas(inv, "b1");
    testrun(dlg);
    inv = ov_sip_message_free(inv);
    testrun(5 == dlg->remote_cseq);

    uint16_t code = 17;

    testrun(!ov_sip_dialog_verify_request(NULL, NULL, &code));
    testrun(400 == code);
    testrun(!ov_sip_dialog_accept_request(NULL, NULL));
    testrun(!ov_sip_dialog_accept_request(dlg, NULL));

    /* A request of anybody who knows the Call-ID and the tags, with the
     * highest number there is: checked, but nothing is taken. The other
     * side goes on with its own numbers. */

    ov_sip_message *last = in_dialog("INVITE", 2147483647, ";tag=a1",
                                     "Contact: <sip:evil@192.0.2.66>\r\n");
    testrun(last);
    testrun(ov_sip_dialog_verify_request(dlg, last, &code));
    testrun(0 == code);
    testrun(5 == dlg->remote_cseq);
    testrun(0 == strcmp(dlg->remote_target, "sip:alice@10.0.0.1:5060"));

    ov_sip_message *bye = in_dialog("BYE", 6, ";tag=a1", "");
    testrun(bye);
    testrun(ov_sip_dialog_verify_request(dlg, bye, &code));
    testrun(ov_sip_dialog_accept_request(dlg, bye));
    testrun(6 == dlg->remote_cseq);

    ov_sip_message *same = in_dialog("INFO", 6, ";tag=a1", "");
    testrun(same);
    testrun(!ov_sip_dialog_verify_request(dlg, same, &code));
    testrun(500 == code);

    /* accepted in another order than received: never lower */

    ov_sip_message *older = in_dialog("INFO", 3, ";tag=a1", "");
    testrun(older);
    testrun(ov_sip_dialog_accept_request(dlg, older));
    testrun(6 == dlg->remote_cseq);

    ov_sip_message_free(last);
    ov_sip_message_free(bye);
    ov_sip_message_free(same);
    ov_sip_message_free(older);
    ov_sip_dialog_free(dlg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_dialog_request_edges(void) {

    ov_sip_message *inv = invite_with(
        "sip:bob@example.com", "", ";tag=a1",
        "Contact: <sip:alice@10.0.0.1:5060>\r\n"
        "Record-Route: <sip:p1.example.com;lr>, <sip:p2.example.com;lr>\r\n");
    testrun(inv);

    ov_sip_dialog *dlg = ov_sip_dialog_create_uas(inv, "b1");
    testrun(dlg);
    testrun(2 == dlg->routes);

    inv = ov_sip_message_free(inv);

    uint16_t code = 17;

    /* check: nothing to check */

    ov_sip_message *req = in_dialog("BYE", 6, ";tag=a1", "");
    testrun(req);

    testrun(!ov_sip_dialog_check_request(NULL, req, &code));
    testrun(400 == code);
    testrun(!ov_sip_dialog_check_request(NULL, req, NULL));

    code = 17;
    testrun(!ov_sip_dialog_check_request(dlg, NULL, &code));
    testrun(400 == code);
    testrun(5 == dlg->remote_cseq);

    /* ACK and CANCEL have the number of their INVITE, anything else a
     * higher one */

    ov_sip_message *ack = in_dialog("ACK", 5, ";tag=a1", "");
    ov_sip_message *cancel = in_dialog("CANCEL", 5, ";tag=a1", "");
    ov_sip_message *old_ack = in_dialog("ACK", 4, ";tag=a1", "");
    ov_sip_message *same = in_dialog("BYE", 5, ";tag=a1", "");
    testrun(ack && cancel && old_ack && same);

    testrun(ov_sip_dialog_check_request(dlg, ack, &code));
    testrun(0 == code);
    testrun(ov_sip_dialog_check_request(dlg, cancel, NULL));
    testrun(5 == dlg->remote_cseq);

    testrun(!ov_sip_dialog_check_request(dlg, old_ack, &code));
    testrun(500 == code);
    testrun(!ov_sip_dialog_check_request(dlg, same, &code));
    testrun(500 == code);
    testrun(!ov_sip_dialog_check_request(dlg, same, NULL));
    testrun(5 == dlg->remote_cseq);

    testrun(ov_sip_dialog_check_request(dlg, req, &code));
    testrun(0 == code);
    testrun(6 == dlg->remote_cseq);

    testrun(!ov_sip_dialog_check_request(dlg, ack, &code));
    testrun(500 == code);
    testrun(!ov_sip_dialog_check_request(dlg, cancel, &code));
    testrun(500 == code);

    /* without any number of the peer yet each one is fine */

    dlg->remote_cseq_set = false;
    testrun(ov_sip_dialog_check_request(dlg, old_ack, &code));
    testrun(0 == code);
    testrun(4 == dlg->remote_cseq);
    testrun(dlg->remote_cseq_set);

    ack = ov_sip_message_free(ack);
    cancel = ov_sip_message_free(cancel);
    old_ack = ov_sip_message_free(old_ack);
    same = ov_sip_message_free(same);
    req = ov_sip_message_free(req);

    /* a request without CSeq */

    req = parse_raw("BYE sip:bob@10.0.0.2 SIP/2.0\r\n"
                    "Via: SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK901\r\n"
                    "From: <sip:alice@example.com>;tag=a1\r\n"
                    "To: <sip:bob@example.com>;tag=b1\r\n"
                    "Call-ID: cid-edge@example.com\r\n"
                    "Content-Length: 0\r\n\r\n");
    testrun(req);
    testrun(!ov_sip_dialog_check_request(dlg, req, &code));
    testrun(400 == code);
    testrun(4 == dlg->remote_cseq);
    req = ov_sip_message_free(req);

    /* An INVITE sets the target, if it has a Contact which is one */

    req = in_dialog("INVITE", 10, ";tag=a1", "Contact: <tel:+1234>\r\n");
    testrun(req);
    testrun(ov_sip_dialog_check_request(dlg, req, &code));
    testrun(10 == dlg->remote_cseq);
    testrun(0 == strcmp(dlg->remote_target, "sip:alice@10.0.0.1:5060"));
    testrun(!ov_sip_dialog_update_target(dlg, req));
    testrun(!ov_sip_dialog_update_target(dlg, NULL));
    testrun(!ov_sip_dialog_update_target(NULL, req));
    req = ov_sip_message_free(req);

    req = in_dialog("INVITE", 11, ";tag=a1",
                    "Contact: <sip:alice@10.0.0.9>\r\n");
    testrun(req);
    testrun(ov_sip_dialog_check_request(dlg, req, &code));
    testrun(0 == strcmp(dlg->remote_target, "sip:alice@10.0.0.9"));
    req = ov_sip_message_free(req);

    /* any other request does not */

    req = in_dialog("OPTIONS", 12, ";tag=a1",
                    "Contact: <sip:alice@10.0.0.77>\r\n");
    testrun(req);
    testrun(ov_sip_dialog_check_request(dlg, req, &code));
    testrun(12 == dlg->remote_cseq);
    testrun(0 == strcmp(dlg->remote_target, "sip:alice@10.0.0.9"));
    req = ov_sip_message_free(req);

    /* Loose routers: all of the route set is Route, the target is the
     * Request-URI */

    char *uri = ov_sip_dialog_request_uri(dlg);
    char *hop = ov_sip_dialog_next_hop(dlg);
    testrun(uri && hop);
    testrun(0 == strcmp(uri, "sip:alice@10.0.0.9"));
    testrun(0 == strcmp(hop, "sip:p1.example.com;lr"));

    req = ov_sip_create_request((ov_sip_message_config){0}, OV_SIP_VERSION,
                                OV_SIP_METHOD_BYE, uri);
    testrun(req);
    testrun(ov_sip_message_add_header(
        req, OV_SIP_VIA, "SIP/2.0/UDP 10.0.0.2:5060;branch=z9hG4bK902"));

    uint32_t cseq = 0;

    testrun(!ov_sip_dialog_add_header(NULL, req, OV_SIP_METHOD_BYE, &cseq));
    testrun(!ov_sip_dialog_add_header(dlg, NULL, OV_SIP_METHOD_BYE, &cseq));
    testrun(!ov_sip_dialog_add_header(dlg, req, NULL, &cseq));
    testrun(!ov_sip_dialog_add_header(dlg, req, OV_SIP_METHOD_BYE, NULL));
    testrun(0 == cseq);
    testrun(0 == dlg->local_cseq);

    testrun(ov_sip_dialog_add_header(dlg, req, OV_SIP_METHOD_BYE, &cseq));
    testrun(1 == cseq);
    testrun(1 == dlg->local_cseq);

    req = ov_sip_message_finish(req, NULL, (ov_memory_pointer){0});
    testrun(req);

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};

    testrun(ov_sip_message_value_next(req, OV_SIP_ROUTE, &iter, &item));
    testrun(ov_sip_pointer_equals(item, "<sip:p1.example.com;lr>"));
    testrun(ov_sip_message_value_next(req, OV_SIP_ROUTE, &iter, &item));
    testrun(ov_sip_pointer_equals(item, "<sip:p2.example.com;lr>"));
    testrun(!ov_sip_message_value_next(req, OV_SIP_ROUTE, &iter, &item));

    const ov_sip_header *header = ov_sip_message_header(req, OV_SIP_FROM);
    testrun(header);
    testrun(ov_sip_pointer_equals(header->value,
                                  "<sip:bob@example.com>;tag=b1"));

    header = ov_sip_message_header(req, OV_SIP_TO);
    testrun(header);
    testrun(ov_sip_pointer_equals(header->value,
                                  "<sip:alice@example.com>;tag=a1"));

    header = ov_sip_message_header(req, OV_SIP_CALL_ID);
    testrun(header);
    testrun(ov_sip_pointer_equals(header->value, "cid-edge@example.com"));

    header = ov_sip_message_header(req, OV_SIP_CSEQ);
    testrun(header);
    testrun(ov_sip_pointer_equals(header->value, "1 BYE"));

    /* the request is one of the dialog of the peer */

    testrun(ov_sip_message_method_is(req, OV_SIP_METHOD_BYE));
    testrun(ov_sip_pointer_equals(req->request.uri, "sip:alice@10.0.0.9"));

    req = ov_sip_message_free(req);

    /* the last number of a dialog */

    dlg->local_cseq = 0x7ffffffe;

    req = ov_sip_create_request((ov_sip_message_config){0}, OV_SIP_VERSION,
                                OV_SIP_METHOD_BYE, uri);
    testrun(req);

    cseq = 0;
    testrun(ov_sip_dialog_add_header(dlg, req, OV_SIP_METHOD_BYE, &cseq));
    testrun(0x7fffffff == cseq);
    testrun(0x7fffffff == dlg->local_cseq);

    cseq = 0;
    testrun(!ov_sip_dialog_add_header(dlg, req, OV_SIP_METHOD_BYE, &cseq));
    testrun(0 == cseq);
    testrun(0x7fffffff == dlg->local_cseq);

    req = ov_sip_message_free(req);

    free(uri);
    free(hop);

    /* A route which is no address (any more): no Request-URI, no next
     * hop, no header */

    free(dlg->route[0]);
    dlg->route[0] = strdup("<sip:p 1.example.com;lr>");
    testrun(dlg->route[0]);

    dlg->local_cseq = 3;

    testrun(NULL == ov_sip_dialog_request_uri(dlg));
    testrun(NULL == ov_sip_dialog_next_hop(dlg));

    req = ov_sip_create_request((ov_sip_message_config){0}, OV_SIP_VERSION,
                                OV_SIP_METHOD_BYE, "sip:alice@10.0.0.9");
    testrun(req);

    cseq = 0;
    testrun(!ov_sip_dialog_add_header(dlg, req, OV_SIP_METHOD_BYE, &cseq));
    testrun(0 == cseq);
    testrun(3 == dlg->local_cseq);

    free(dlg->route[0]);
    dlg->route[0] = strdup("\"unfinished <sip:p1.example.com;lr>");
    testrun(dlg->route[0]);

    testrun(NULL == ov_sip_dialog_request_uri(dlg));
    testrun(NULL == ov_sip_dialog_next_hop(dlg));
    testrun(!ov_sip_dialog_add_header(dlg, req, OV_SIP_METHOD_BYE, &cseq));
    testrun(3 == dlg->local_cseq);

    req = ov_sip_message_free(req);

    /* a route without angle brackets: its parameters are those of the
     * header, so it is a strict router */

    free(dlg->route[0]);
    dlg->route[0] = strdup("sip:p1.example.com;lr");
    testrun(dlg->route[0]);

    uri = ov_sip_dialog_request_uri(dlg);
    hop = ov_sip_dialog_next_hop(dlg);
    testrun(uri && hop);
    testrun(0 == strcmp(uri, "sip:p1.example.com"));
    testrun(0 == strcmp(hop, "sip:p1.example.com"));
    free(uri);
    free(hop);

    /* no dialog, no target */

    testrun(NULL == ov_sip_dialog_request_uri(NULL));
    testrun(NULL == ov_sip_dialog_next_hop(NULL));

    char *target = dlg->remote_target;
    dlg->remote_target = NULL;
    testrun(NULL == ov_sip_dialog_request_uri(dlg));
    testrun(NULL == ov_sip_dialog_next_hop(dlg));
    dlg->remote_target = target;

    dlg = ov_sip_dialog_free(dlg);

    /* Without any route the target is all of it */

    inv = invite_with("sip:bob@example.com", "", ";tag=a1",
                      "Contact: <sip:alice@10.0.0.1:5060>\r\n");
    testrun(inv);
    dlg = ov_sip_dialog_create_uas(inv, "b1");
    testrun(dlg);
    inv = ov_sip_message_free(inv);

    uri = ov_sip_dialog_request_uri(dlg);
    hop = ov_sip_dialog_next_hop(dlg);
    testrun(uri && hop);
    testrun(0 == strcmp(uri, "sip:alice@10.0.0.1:5060"));
    testrun(0 == strcmp(hop, "sip:alice@10.0.0.1:5060"));

    req = ov_sip_create_request((ov_sip_message_config){0}, OV_SIP_VERSION,
                                OV_SIP_METHOD_BYE, uri);
    testrun(req);
    testrun(ov_sip_message_add_header(
        req, OV_SIP_VIA, "SIP/2.0/UDP 10.0.0.2:5060;branch=z9hG4bK903"));

    cseq = 77;
    testrun(ov_sip_dialog_add_header(dlg, req, OV_SIP_METHOD_BYE, &cseq));
    testrun(77 == cseq);
    testrun(0 == dlg->local_cseq);

    req = ov_sip_message_finish(req, NULL, (ov_memory_pointer){0});
    testrun(req);
    testrun(NULL == ov_sip_message_header(req, OV_SIP_ROUTE));

    header = ov_sip_message_header(req, OV_SIP_CSEQ);
    testrun(header);
    testrun(ov_sip_pointer_equals(header->value, "77 BYE"));

    req = ov_sip_message_free(req);
    free(uri);
    free(hop);

    dlg = ov_sip_dialog_free(dlg);

    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_sip_dialog_create_uac);
    testrun_test(test_ov_sip_dialog_create_uas);
    testrun_test(test_ov_sip_dialog_matches_and_check_request);
    testrun_test(test_ov_sip_dialog_verify_and_accept);
    testrun_test(test_ov_sip_dialog_routing_and_headers);
    testrun_test(test_ov_sip_compose_helpers);
    testrun_test(test_ov_sip_dialog_create_edges);
    testrun_test(test_ov_sip_dialog_request_edges);

    return testrun_counter;
}

testrun_run(all_tests);

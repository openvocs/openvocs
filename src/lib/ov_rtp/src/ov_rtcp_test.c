/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include <ov_base/ov_string.h>
#include "ov_rtcp.c"
#include <math.h>
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

static int test_ov_rtcp_message_free(void) {

    testrun(0 == ov_rtcp_message_free(0));

    ov_rtcp_message *sdes = ov_rtcp_message_sdes("aquaplaning", 123);
    testrun(0 != sdes);

    sdes = ov_rtcp_message_free(sdes);
    testrun(0 == sdes);

    // Not an RTCP object - must not be freed
    uint32_t not_rtcp[8] = {0};
    testrun((ov_rtcp_message *)not_rtcp ==
            ov_rtcp_message_free((ov_rtcp_message *)not_rtcp));

    // Every decoded message type must be freeable, including receiver
    // reports and unsupported types (decoded as OV_RTCP_INVALID)
    uint8_t const compound[] = {
        // SR, no report blocks
        0x80, 0xc8, 0x00, 0x06, 0x11, 0x22, 0x33, 0x44, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
        // RR, no report blocks
        0x80, 0xc9, 0x00, 0x01, 0x11, 0x22, 0x33, 0x44,
        // APP (unsupported)
        0x80, 0xcc, 0x00, 0x02, 0x11, 0x22, 0x33, 0x44, 'n', 'a', 'm', 'e',
        // BYE
        0x81, 0xcb, 0x00, 0x01, 0x11, 0x22, 0x33, 0x44};

    ov_rtcp_type const expected[] = {
        OV_RTCP_SENDER_REPORT,
        OV_RTCP_RECEIVER_REPORT,
        OV_RTCP_INVALID,
        OV_RTCP_BYE,
    };

    uint8_t const *buf = compound;
    size_t len = sizeof(compound);

    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {

        ov_rtcp_message *msg = ov_rtcp_message_decode(&buf, &len);
        testrun(0 != msg);
        testrun(expected[i] == ov_rtcp_message_type(msg));
        testrun(0 == ov_rtcp_message_free(msg));
    }

    testrun(0 == len);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool check_message(ov_rtcp_message const *msg, ov_rtcp_type type,
                          uint8_t const *original_in, size_t original_len,
                          uint8_t const *remainder, size_t remainder_len) {

    const size_t msglen = ov_rtcp_message_len_octets(msg);

    if (remainder_len + msglen != original_len) {

        testrun_log_error(
            "Lengths do not match, RTCP message length is %zu, but consumed "
            "length is %zu(original data length was %zu, remaining length is "
            "%zu) ",
            msglen, original_len - remainder_len, original_len, remainder_len);

        return false;

    } else if (original_in > remainder) {

        testrun_log_error(
            "Data pointer %p violates expection, should be bigger than "
            "original pointer %p, but is not",
            remainder, original_in);
        return false;

    } else if (msglen + original_in != remainder) {

        testrun_log_error(
            "Data pointer %p violates expectation - should be %zu apart from "
            "%p, but is only %zu apart",
            remainder, msglen, original_in, remainder - original_in);
        return false;

    } else if (type != ov_rtcp_message_type(msg)) {
        testrun_log_error("RTCP message has wrong type, Expected %s, got %s",
                          ov_rtcp_type_to_string(type),
                          ov_rtcp_type_to_string(ov_rtcp_message_type(msg)));
        return false;
    } else {
        return true;
    }
}

/*----------------------------------------------------------------------------*/

static bool next_message_is(uint8_t const **in, size_t *in_len,
                            ov_rtcp_type type, ov_rtcp_message **target) {

    size_t olen = *in_len;
    uint8_t const *oin = *in;

    ov_rtcp_message *msg = ov_rtcp_message_decode(in, in_len);

    if (0 == msg) {

        testrun_log_error("Could not parse to RTCP message");
        return false;

    } else if (!check_message(msg, type, oin, olen, *in, *in_len)) {

        msg = ov_rtcp_message_free(msg);
        return false;

    } else if (0 != target) {

        *target = msg;
        return true;

    } else {

        msg = ov_rtcp_message_free(msg);
        return true;
    }
}

/*----------------------------------------------------------------------------*/

static int test_ov_rtcp_message_decode(void) {

    testrun(0 == ov_rtcp_message_decode(0, 0));

    uint8_t sdes_message_raw[] = {
        0x81, 0xca, 0x00, 0x20, 0x5a, 0xd5, 0xb6, 0x7d, 0x01, 0x18, 0x73, 0x69,
        0x70, 0x3a, 0x34, 0x31, 0x30, 0x31, 0x40, 0x31, 0x39, 0x32, 0x2e, 0x31,
        0x36, 0x38, 0x2e, 0x31, 0x30, 0x30, 0x2e, 0x32, 0x30, 0x35, 0x06, 0x5d,
        0x4c, 0x69, 0x6e, 0x70, 0x68, 0x6f, 0x6e, 0x65, 0x20, 0x44, 0x65, 0x73,
        0x6b, 0x74, 0x6f, 0x70, 0x2f, 0x34, 0x2e, 0x34, 0x2e, 0x31, 0x30, 0x20,
        0x28, 0x6d, 0x75, 0x73, 0x70, 0x65, 0x6c, 0x29, 0x20, 0x44, 0x65, 0x62,
        0x69, 0x61, 0x6e, 0x20, 0x47, 0x4e, 0x55, 0x2f, 0x4c, 0x69, 0x6e, 0x75,
        0x78, 0x20, 0x62, 0x6f, 0x6f, 0x6b, 0x77, 0x6f, 0x72, 0x6d, 0x2f, 0x73,
        0x69, 0x64, 0x2c, 0x20, 0x51, 0x74, 0x20, 0x35, 0x2e, 0x31, 0x35, 0x2e,
        0x38, 0x20, 0x4c, 0x69, 0x6e, 0x70, 0x68, 0x6f, 0x6e, 0x65, 0x43, 0x6f,
        0x72, 0x65, 0x2f, 0x35, 0x2e, 0x31, 0x2e, 0x36, 0x35, 0x00, 0x00, 0x00};

    uint8_t const *in = sdes_message_raw;
    size_t in_len = sizeof(sdes_message_raw);

    ov_rtcp_message *msg = 0;

    testrun(next_message_is(&in, &in_len, OV_RTCP_SOURCE_DESC, &msg));

    testrun(0x5ad5b67d == ov_rtcp_message_sdes_ssrc(msg, 0));

    testrun(0 == ov_string_compare(ov_rtcp_message_sdes_cname(msg, 0),
                                   "sip:4101@192.168.100.205"));

    msg = ov_rtcp_message_free(msg);
    testrun(0 == msg);

    uint8_t sender_report[] = {0x80, 0xc8, 0x00, 0x06, 0x5a, 0xd5, 0xb6,
                               0x7d, 0xe7, 0xa1, 0xa2, 0xa0, 0xd8, 0x21,
                               0xc0, 0x44, 0x57, 0x49, 0x68, 0xf6, 0x00,
                               0x00, 0x00, 0x48, 0x00, 0x00, 0x2d, 0x00};

    in = sender_report;
    in_len = sizeof(sender_report);

    testrun(next_message_is(&in, &in_len, OV_RTCP_SENDER_REPORT, 0));

    uint8_t combined_sender_report_sdes[] = {
        0x80, 0xc8, 0x00, 0x06, 0x5a, 0xd5, 0xb6, 0x7d, 0xe7, 0xa1, 0xa2, 0xa0,
        0xd8, 0x21, 0xc0, 0x44, 0x57, 0x49, 0x68, 0xf6, 0x00, 0x00, 0x00, 0x48,
        0x00, 0x00, 0x2d, 0x00, 0x81, 0xca, 0x00, 0x20, 0x5a, 0xd5, 0xb6, 0x7d,
        0x01, 0x18, 0x73, 0x69, 0x70, 0x3a, 0x34, 0x31, 0x30, 0x31, 0x40, 0x31,
        0x39, 0x32, 0x2e, 0x31, 0x36, 0x38, 0x2e, 0x31, 0x30, 0x30, 0x2e, 0x32,
        0x30, 0x35, 0x06, 0x5d, 0x4c, 0x69, 0x6e, 0x70, 0x68, 0x6f, 0x6e, 0x65,
        0x20, 0x44, 0x65, 0x73, 0x6b, 0x74, 0x6f, 0x70, 0x2f, 0x34, 0x2e, 0x34,
        0x2e, 0x31, 0x30, 0x20, 0x28, 0x6d, 0x75, 0x73, 0x70, 0x65, 0x6c, 0x29,
        0x20, 0x44, 0x65, 0x62, 0x69, 0x61, 0x6e, 0x20, 0x47, 0x4e, 0x55, 0x2f,
        0x4c, 0x69, 0x6e, 0x75, 0x78, 0x20, 0x62, 0x6f, 0x6f, 0x6b, 0x77, 0x6f,
        0x72, 0x6d, 0x2f, 0x73, 0x69, 0x64, 0x2c, 0x20, 0x51, 0x74, 0x20, 0x35,
        0x2e, 0x31, 0x35, 0x2e, 0x38, 0x20, 0x4c, 0x69, 0x6e, 0x70, 0x68, 0x6f,
        0x6e, 0x65, 0x43, 0x6f, 0x72, 0x65, 0x2f, 0x35, 0x2e, 0x31, 0x2e, 0x36,
        0x35, 0x00, 0x00, 0x00};

    in = combined_sender_report_sdes;
    in_len = sizeof(combined_sender_report_sdes);

    testrun(next_message_is(&in, &in_len, OV_RTCP_SENDER_REPORT, 0));
    testrun(next_message_is(&in, &in_len, OV_RTCP_SOURCE_DESC, &msg));

    testrun(0x5ad5b67d == ov_rtcp_message_sdes_ssrc(msg, 0));

    testrun(0 == ov_string_compare(ov_rtcp_message_sdes_cname(msg, 0),
                                   "sip:4101@192.168.100.205"));

    msg = ov_rtcp_message_free(msg);
    testrun(0 == msg);

    return testrun_log_success();
}

/*****************************************************************************
                                     encode
 ****************************************************************************/

static bool sdes_messages_equal(ov_rtcp_message const *m1,
                                ov_rtcp_message const *m2) {

    uint32_t ssrc1 = ov_rtcp_message_sdes_ssrc(m1, 0);
    uint32_t ssrc2 = ov_rtcp_message_sdes_ssrc(m2, 0);

    char const *cname1 = ov_rtcp_message_sdes_cname(m1, 0);
    char const *cname2 = ov_rtcp_message_sdes_cname(m2, 0);

    if (OV_RTCP_SOURCE_DESC != ov_rtcp_message_type(m1)) {

        testrun_log_error("Cannot compare: Message 1 Not a SDES message");
        return false;

    } else if (OV_RTCP_SOURCE_DESC != ov_rtcp_message_type(m2)) {

        testrun_log_error("Cannot compare: Message 2 Not a SDES message");
        return false;

    } else if (ssrc1 != ssrc2) {

        testrun_log_error("Messages differ: Message 1 has SSRC %" PRIu32
                          " Message 2 has SSRC %" PRIu32,
                          ssrc1, ssrc2);
        return false;

    } else if (0 != ov_string_compare(cname1, cname2)) {

        testrun_log_error("Messages differ: Message 1 has CNAME %s"
                          " Message 2 has CNAME %s",
                          ov_string_sanitize(cname1),
                          ov_string_sanitize(cname2));

        return false;

    } else {

        return true;
    }
}

/*----------------------------------------------------------------------------*/

static bool messages_equal(ov_rtcp_message const *m1,
                           ov_rtcp_message const *m2) {

    if (0 == m1) {
        testrun_log_error("Messages do not equal - message 1 is 0");
        return false;
    } else if (0 == m2) {
        testrun_log_error("Messages do not equal - message 2 is 0");
        return false;
    } else {

        switch (ov_rtcp_message_type(m1)) {

        case OV_RTCP_SOURCE_DESC:

            return sdes_messages_equal(m1, m2);

        default:

            if (ov_rtcp_message_type(m1) != ov_rtcp_message_type(m2)) {

                testrun_log_error(
                    "Messages do not equal - types differ: %s vs %s",
                    ov_rtcp_type_to_string(ov_rtcp_message_type(m1)),
                    ov_rtcp_type_to_string(ov_rtcp_message_type(m2)));

                return false;

            } else {

                return true;
            }
            return false;
        };
    }
}

/*----------------------------------------------------------------------------*/

static bool check_encoding(ov_rtcp_message const *msg) {

    ov_buffer *encoded = ov_rtcp_message_encode(msg);

    if (0 == encoded) {

        testrun_log_error("Could not encode message");
        return false;

    } else {

        uint8_t const *edata = encoded->start;
        size_t len = encoded->length;

        ov_rtcp_message *dmsg = ov_rtcp_message_decode(&edata, &len);
        encoded = ov_buffer_free(encoded);

        bool ok = messages_equal(msg, dmsg);

        dmsg = ov_rtcp_message_free(dmsg);

        if (0 != dmsg) {

            testrun_log_error("Could not free message");
            return false;

        } else {

            return ok;
        }
    }
}

/*----------------------------------------------------------------------------*/

static int test_ov_rtcp_message_encode(void) {

    testrun(0 == ov_rtcp_message_encode(0));

    ov_rtcp_message *msg = ov_rtcp_message_sdes("alberg", 4122);
    testrun(0 != msg);

    // header 4 + SSRC 4 + item 2 + 6 + null terminator 1, padded to 20
    testrun(20 == ov_rtcp_message_len_octets(msg));

    testrun(check_encoding(msg));

    msg = ov_rtcp_message_free(msg);
    testrun(0 == msg);

    msg = ov_rtcp_message_sdes("albergt", 1922222);
    testrun(0 != msg);

    testrun(20 == ov_rtcp_message_len_octets(msg));

    testrun(check_encoding(msg));

    ov_rtcp_message *msg2 = ov_rtcp_message_sdes("belbert", 3);
    testrun(0 != msg2);

    ov_buffer *buf = ov_rtcp_message_encode(msg, msg2);
    testrun(0 != buf);

    uint8_t const *read_ptr = buf->start;
    size_t len = buf->length;

    ov_rtcp_message *dmsg = ov_rtcp_message_decode(&read_ptr, &len);
    testrun(0 != dmsg);

    testrun(messages_equal(msg, dmsg));
    dmsg = ov_rtcp_message_free(dmsg);

    msg = ov_rtcp_message_free(msg);
    testrun(0 == msg);

    dmsg = ov_rtcp_message_decode(&read_ptr, &len);
    testrun(0 != dmsg);

    testrun(messages_equal(msg2, dmsg));
    dmsg = ov_rtcp_message_free(dmsg);

    msg2 = ov_rtcp_message_free(msg2);
    testrun(0 == msg2);

    testrun(read_ptr == buf->start + buf->length);
    testrun(0 == len);

    buf = ov_buffer_free(buf);
    testrun(0 == buf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_rtcp_message_sdes(void) {

    ov_rtcp_message *msg = ov_rtcp_message_sdes(0, 0);

    testrun(0 != msg);
    testrun(0 == ov_rtcp_message_sdes_ssrc(msg, 0));
    testrun(0 == ov_rtcp_message_sdes_ssrc(msg, 1));
    testrun(0 == ov_rtcp_message_sdes_cname(msg, 0));
    testrun(0 == ov_rtcp_message_sdes_cname(msg, 1));

    msg = ov_rtcp_message_free(msg);

    msg = ov_rtcp_message_sdes("rUdOlF", 31);
    testrun(0 != msg);
    testrun(0 ==
            ov_string_compare("rUdOlF", ov_rtcp_message_sdes_cname(msg, 0)));
    testrun(31 == ov_rtcp_message_sdes_ssrc(msg, 0));
    testrun(20 == ov_rtcp_message_len_octets(msg));

    testrun(0 == ov_rtcp_message_sdes_ssrc(msg, 1));
    testrun(0 == ov_rtcp_message_sdes_cname(msg, 1));

    testrun(20 == ov_rtcp_message_len_octets(msg));

    msg = ov_rtcp_message_free(msg);
    testrun(0 == msg);

    msg = ov_rtcp_message_sdes("rUodOlF", 32);
    testrun(0 != msg);
    testrun(0 ==
            ov_string_compare("rUodOlF", ov_rtcp_message_sdes_cname(msg, 0)));
    testrun(32 == ov_rtcp_message_sdes_ssrc(msg, 0));

    testrun(0 == ov_rtcp_message_sdes_ssrc(msg, 1));
    testrun(0 == ov_rtcp_message_sdes_cname(msg, 1));

    testrun(20 == ov_rtcp_message_len_octets(msg));

    msg = ov_rtcp_message_free(msg);
    testrun(0 == msg);

    // RTCP SDES message from 'the wild'

    uint8_t const rtcp_sdes_message_from_the_wild[] = {
        0x81, 0xc8, 0x00, 0x0c, 0x63, 0x9e, 0xda, 0x7b, 0xe8, 0x40, 0x07, 0x5b,
        0x1c, 0xc5, 0x64, 0x80, 0x00, 0x0e, 0x7e, 0xd0, 0x00, 0x00, 0x03, 0xde,
        0x00, 0x01, 0xb0, 0x52, 0x07, 0x5b, 0xcd, 0x15, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x1c, 0x28, 0x00, 0x00, 0x00, 0x2e, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x81, 0xca, 0x00, 0x0b, 0x63, 0x9e, 0xda, 0x7b,
        0x01, 0x24, 0x34, 0x65, 0x34, 0x35, 0x33, 0x39, 0x33, 0x33, 0x2d, 0x65,
        0x38, 0x33, 0x62, 0x2d, 0x34, 0x65, 0x35, 0x64, 0x2d, 0x62, 0x36, 0x61,
        0x34, 0x2d, 0x34, 0x65, 0x33, 0x36, 0x32, 0x36, 0x31, 0x64, 0x35, 0x32,
        0x39, 0x35, 0x00, 0x00};

    uint8_t const *buf = rtcp_sdes_message_from_the_wild;
    size_t len = sizeof(rtcp_sdes_message_from_the_wild);

    msg = ov_rtcp_message_decode(&buf, &len);

    testrun(0 != msg);
    testrun(OV_RTCP_SENDER_REPORT == ov_rtcp_message_type(msg));

    msg = ov_rtcp_message_free(msg);

    msg = ov_rtcp_message_decode(&buf, &len);

    testrun(0 != msg);
    testrun(OV_RTCP_SOURCE_DESC == ov_rtcp_message_type(msg));
    testrun(0x639eda7b == ov_rtcp_message_sdes_ssrc(msg, 0));

    msg = ov_rtcp_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_rtcp_message_sdes_cname(void) {

    for (size_t i = 0; i < 1000; ++i) {
        testrun(0 == ov_rtcp_message_sdes_cname(0, i));
    }

    ov_rtcp_message *msg = ov_rtcp_message_sdes("abc", 132);
    testrun(0 != msg);

    testrun(0 == ov_string_compare("abc", ov_rtcp_message_sdes_cname(msg, 0)));

    for (size_t i = 1; i < 1000; ++i) {
        testrun(0 == ov_rtcp_message_sdes_cname(msg, i));
    }

    msg = ov_rtcp_message_free(msg);
    testrun(0 == msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_rtcp_message_sdes_ssrc(void) {

    for (size_t i = 0; i < 1000; ++i) {
        testrun(0 == ov_rtcp_message_sdes_ssrc(0, i));
    }

    ov_rtcp_message *msg = ov_rtcp_message_sdes("abc", 132);
    testrun(0 != msg);

    testrun(132 == ov_rtcp_message_sdes_ssrc(msg, 0));

    for (size_t i = 1; i < 1000; ++i) {
        testrun(0 == ov_rtcp_message_sdes_ssrc(msg, i));
    }

    msg = ov_rtcp_message_free(msg);
    testrun(0 == msg);

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

static int test_ov_rtcp_message_decode_sdes_bounds(void) {

    ov_rtcp_message *msg = 0;
    uint8_t const *buf = 0;
    size_t len = 0;

    // Item length exceeds the packet (body 8 octets: SSRC + 4)
    uint8_t const item_too_long[] = {
        0x81, 0xca, 0x00, 0x02, 0x11, 0x22, 0x33, 0x44,
        0x01, 0x05, 'a',  'b',
    };

    buf = item_too_long;
    len = sizeof(item_too_long);
    testrun(0 == ov_rtcp_message_decode(&buf, &len));
    // packet is skipped nevertheless
    testrun(buf == item_too_long + sizeof(item_too_long));
    testrun(0 == len);

    // Item runs into the following packet of a compound packet
    uint8_t const item_into_next_packet[] = {
        0x81, 0xca, 0x00, 0x02, 0x11, 0x22, 0x33, 0x44, 0x01, 0x06, 'a',
        'b',  0x80, 0xc8, 0x00, 0x01, 'c',  'd',  0x00, 0x00,
    };

    buf = item_into_next_packet;
    len = sizeof(item_into_next_packet);
    testrun(0 == ov_rtcp_message_decode(&buf, &len));
    testrun(buf == item_into_next_packet + 12);
    testrun(8 == len);

    // Missing null terminator
    uint8_t const no_terminator[] = {
        0x81, 0xca, 0x00, 0x02, 0x11, 0x22, 0x33, 0x44,
        0x01, 0x02, 'x',  'y',
    };

    buf = no_terminator;
    len = sizeof(no_terminator);
    testrun(0 == ov_rtcp_message_decode(&buf, &len));

    // Two chunks, both padded to a 32 bit boundary
    uint8_t const two_chunks[] = {
        0x82, 0xca, 0x00, 0x06,
        // chunk 1: SSRC, CNAME "abc", null, 2 octets padding
        0x11, 0x22, 0x33, 0x44, 0x01, 0x03, 'a', 'b', 'c', 0x00, 0x00, 0x00,
        // chunk 2: SSRC, CNAME "xy", null, 3 octets padding
        0x55, 0x66, 0x77, 0x88, 0x01, 0x02, 'x', 'y', 0x00, 0x00, 0x00, 0x00,
    };

    buf = two_chunks;
    len = sizeof(two_chunks);
    msg = ov_rtcp_message_decode(&buf, &len);
    testrun(0 != msg);
    testrun(0 == len);
    testrun(0x11223344 == ov_rtcp_message_sdes_ssrc(msg, 0));
    testrun(0x55667788 == ov_rtcp_message_sdes_ssrc(msg, 1));
    testrun(0 == ov_string_compare(ov_rtcp_message_sdes_cname(msg, 0), "abc"));
    testrun(0 == ov_string_compare(ov_rtcp_message_sdes_cname(msg, 1), "xy"));
    msg = ov_rtcp_message_free(msg);

    // Second chunk announced, but missing
    uint8_t const missing_chunk[] = {
        0x82, 0xca, 0x00, 0x03, 0x11, 0x22, 0x33, 0x44,
        0x01, 0x03, 'a',  'b',  'c',  0x00, 0x00, 0x00,
    };

    buf = missing_chunk;
    len = sizeof(missing_chunk);
    testrun(0 == ov_rtcp_message_decode(&buf, &len));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_compound_and_sdes_chunks(void) {

    /* ------------------------------------------------------------------
     * A message without content: a BYE without sources, 4 octets. It was
     * not decoded and not skipped - whatever followed it in a compound
     * packet was lost.
     * ------------------------------------------------------------------ */

    uint8_t compound[] = {
        // BYE, no source
        0x80, 0xcb, 0x00, 0x00,
        // SDES, 1 chunk: SSRC 7, CNAME "a"
        0x81, 0xca, 0x00, 0x02, 0x00, 0x00, 0x00, 0x07, 0x01, 0x01, 'a', 0x00};

    uint8_t const *in = compound;
    size_t len = sizeof(compound);

    ov_rtcp_message *msg = ov_rtcp_message_decode(&in, &len);
    testrun(msg);
    testrun(OV_RTCP_BYE == ov_rtcp_message_type(msg));
    testrun(in == compound + 4);
    testrun(sizeof(compound) - 4 == len);
    msg = ov_rtcp_message_free(msg);

    msg = ov_rtcp_message_decode(&in, &len);
    testrun(msg);
    testrun(OV_RTCP_SOURCE_DESC == ov_rtcp_message_type(msg));
    testrun(7 == ov_rtcp_message_sdes_ssrc(msg, 0));
    testrun(0 == strcmp("a", ov_rtcp_message_sdes_cname(msg, 0)));
    testrun(0 == len);
    msg = ov_rtcp_message_free(msg);

    // nothing left, and no header: nothing consumed
    testrun(0 == ov_rtcp_message_decode(&in, &len));
    testrun(in == compound + sizeof(compound));

    uint8_t wrong_version[] = {0x40, 0xcb, 0x00, 0x00};
    in = wrong_version;
    len = sizeof(wrong_version);
    testrun(0 == ov_rtcp_message_decode(&in, &len));
    testrun(in == wrong_version);
    testrun(sizeof(wrong_version) == len);

    /* ------------------------------------------------------------------
     * A chunk without CNAME (a NAME item only) is a valid one. It failed
     * the message.
     * ------------------------------------------------------------------ */

    uint8_t name_only[] = {0x81, 0xca, 0x00, 0x03, 0x00, 0x00, 0x00, 0x01,
                           0x02, 0x02, 'a',  'b',  0x00, 0x00, 0x00, 0x00};

    in = name_only;
    len = sizeof(name_only);

    msg = ov_rtcp_message_decode(&in, &len);
    testrun(msg);
    testrun(OV_RTCP_SOURCE_DESC == ov_rtcp_message_type(msg));
    testrun(1 == ov_rtcp_message_sdes_ssrc(msg, 0));
    testrun(0 == ov_rtcp_message_sdes_cname(msg, 0));
    testrun(0 == len);

    // ... and is encoded as a chunk without items
    ov_rtcp_message const *one[] = {msg, 0};
    ov_buffer *encoded = ov_rtcp_messages_encode(one);
    testrun(encoded);

    uint8_t no_item[] = {0x81, 0xca, 0x00, 0x02, 0x00, 0x00,
                         0x00, 0x01, 0x00, 0x00, 0x00, 0x00};

    testrun(sizeof(no_item) == encoded->length);
    testrun(0 == memcmp(no_item, encoded->start, sizeof(no_item)));

    encoded = ov_buffer_free(encoded);
    msg = ov_rtcp_message_free(msg);

    /* ------------------------------------------------------------------
     * Two chunks, decoded and encoded again: one chunk was written, with
     * the length of two in the header.
     * ------------------------------------------------------------------ */

    uint8_t two_chunks[] = {
        0x82, 0xca, 0x00, 0x05,
        // SSRC 1, CNAME "a"
        0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 'a', 0x00,
        // SSRC 2, CNAME "bc"
        0x00, 0x00, 0x00, 0x02, 0x01, 0x02, 'b', 'c', 0x00, 0x00, 0x00, 0x00};

    /* From an odd address: 16 and 32 bit values were loaded as if they
     * were aligned. */
    uint8_t shifted[1 + sizeof(two_chunks)] = {0};
    memcpy(shifted + 1, two_chunks, sizeof(two_chunks));

    in = shifted + 1;
    len = sizeof(two_chunks);

    msg = ov_rtcp_message_decode(&in, &len);
    testrun(msg);
    testrun(0 == len);
    testrun(1 == ov_rtcp_message_sdes_ssrc(msg, 0));
    testrun(2 == ov_rtcp_message_sdes_ssrc(msg, 1));
    testrun(0 == strcmp("a", ov_rtcp_message_sdes_cname(msg, 0)));
    testrun(0 == strcmp("bc", ov_rtcp_message_sdes_cname(msg, 1)));

    one[0] = msg;
    encoded = ov_rtcp_messages_encode(one);
    testrun(encoded);
    testrun(sizeof(two_chunks) == encoded->length);
    testrun(0 == memcmp(two_chunks, encoded->start, sizeof(two_chunks)));

    encoded = ov_buffer_free(encoded);
    msg = ov_rtcp_message_free(msg);

    /* A message which is not SDES is not encoded - nor as the header of
     * an SDES message, which was written in front of the error. */

    in = compound;
    len = sizeof(compound);
    msg = ov_rtcp_message_decode(&in, &len);
    testrun(OV_RTCP_BYE == ov_rtcp_message_type(msg));

    one[0] = msg;
    testrun(0 == ov_rtcp_messages_encode(one));

    // also next to an SDES message, and no room is counted for it
    ov_rtcp_message *sdes = ov_rtcp_message_sdes("abc", 17);
    testrun(sdes);
    ov_rtcp_message const *mixed[] = {sdes, msg, 0};
    testrun(0 == calc_required_octets(mixed));
    testrun(0 == ov_rtcp_messages_encode(mixed));
    mixed[1] = 0;
    testrun(16 == calc_required_octets(mixed));
    sdes = ov_rtcp_message_free(sdes);

    msg = ov_rtcp_message_free(msg);

    // a message created is one chunk
    msg = ov_rtcp_message_sdes("abc", 17);
    testrun(msg);

    one[0] = msg;
    encoded = ov_rtcp_messages_encode(one);
    testrun(encoded);

    uint8_t created[] = {0x81, 0xca, 0x00, 0x03, 0x00, 0x00, 0x00, 0x11,
                         0x01, 0x03, 'a',  'b',  'c',  0x00, 0x00, 0x00};

    testrun(sizeof(created) == encoded->length);
    testrun(0 == memcmp(created, encoded->start, sizeof(created)));

    encoded = ov_buffer_free(encoded);
    msg = ov_rtcp_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_padding_cache_and_bounds(void) {

    // 1. P=1 with valid 4-byte padding on SDES
    // Header: V=2, P=1, SC=1 (0xA1), PT=202 (0xCA), length=4 (16 body bytes:
    // 12-byte SDES chunk + 4-byte padding ending in 0x04)
    uint8_t padded_sdes[] = {
        0xa1, 0xca, 0x00, 0x04,
        0x00, 0x00, 0x00, 0x11, // SSRC 17
        0x01, 0x03, 'a',  'b',  'c', 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x04, // 4 octets of padding
    };
    uint8_t const *in = padded_sdes;
    size_t len = sizeof(padded_sdes);
    ov_rtcp_message *msg = ov_rtcp_message_decode(&in, &len);
    testrun(msg);
    testrun(OV_RTCP_SOURCE_DESC == ov_rtcp_message_type(msg));
    testrun(17 == ov_rtcp_message_sdes_ssrc(msg, 0));
    testrun(0 == strcmp("abc", ov_rtcp_message_sdes_cname(msg, 0)));
    testrun(0 == ov_rtcp_message_sdes_ssrc(msg, 1));
    testrun(NULL == ov_rtcp_message_sdes_cname(msg, 1));
    testrun(0 == len);
    msg = ov_rtcp_message_free(msg);

    // 2. P=1 with pad==0 or pad > payload rejected (and packet skipped)
    uint8_t bad_pad0[] = {0xa0, 0xc8, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00};
    in = bad_pad0;
    len = sizeof(bad_pad0);
    testrun(0 == ov_rtcp_message_decode(&in, &len));
    testrun(0 == len);

    uint8_t bad_pad_big[] = {0xa0, 0xc8, 0x00, 0x01, 0x00, 0x00, 0x00, 0x05};
    in = bad_pad_big;
    len = sizeof(bad_pad_big);
    testrun(0 == ov_rtcp_message_decode(&in, &len));
    testrun(0 == len);

    uint8_t bad_pad_empty[] = {0xa0, 0xc8, 0x00, 0x00};
    in = bad_pad_empty;
    len = sizeof(bad_pad_empty);
    testrun(0 == ov_rtcp_message_decode(&in, &len));
    testrun(0 == len);

    // 3. NULL array to ov_rtcp_messages_encode must not crash
    testrun(0 == ov_rtcp_messages_encode(NULL));

    // 4. SDES caching round-trip & clean teardown
    ov_rtcp_enable_caching(4);
    msg = ov_rtcp_message_sdes("cached", 99);
    testrun(msg);
    msg = ov_rtcp_message_free(msg);
    testrun(0 == msg);
    ov_registered_cache_free_all();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_decode_next_goes_on_behind_skipped_packet(void) {

    /* ov_rtcp_message_decode returns 0 for a packet it skipped as well as
     * for "nothing consumed": a loop which ends at 0 lost the packets
     * behind one with a bad padding count. */

    uint8_t const compound[] = {
        // RR, P=1, 1 word, padding count 0: skipped
        0xa0, 0xc9, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
        // SDES, SSRC 17, CNAME "abc"
        0x81, 0xca, 0x00, 0x03, 0x00, 0x00, 0x00, 0x11,
        0x01, 0x03, 'a',  'b',  'c',  0x00, 0x00, 0x00,
        // BYE without sources
        0x80, 0xcb, 0x00, 0x00,
        // no RTCP: 3 octets are no header
        0x80, 0xcb, 0x00,
    };

    uint8_t const *in = compound;
    size_t len = sizeof(compound);
    ov_rtcp_message *msg = (ov_rtcp_message *)compound; // must be reset

    testrun(!ov_rtcp_message_decode_next(0, &len, &msg));
    testrun(0 == msg);
    testrun(!ov_rtcp_message_decode_next(&in, 0, &msg));
    testrun(!ov_rtcp_message_decode_next(&in, &len, 0));
    testrun(sizeof(compound) == len);
    testrun(compound == in);

    // skipped: consumed, no message
    testrun(ov_rtcp_message_decode_next(&in, &len, &msg));
    testrun(0 == msg);
    testrun(sizeof(compound) - 8 == len);
    testrun(compound + 8 == in);

    testrun(ov_rtcp_message_decode_next(&in, &len, &msg));
    testrun(0 != msg);
    testrun(OV_RTCP_SOURCE_DESC == ov_rtcp_message_type(msg));
    testrun(17 == ov_rtcp_message_sdes_ssrc(msg, 0));
    msg = ov_rtcp_message_free(msg);
    testrun(7 == len);

    testrun(ov_rtcp_message_decode_next(&in, &len, &msg));
    testrun(0 != msg);
    testrun(OV_RTCP_BYE == ov_rtcp_message_type(msg));
    msg = ov_rtcp_message_free(msg);
    testrun(3 == len);

    // what is left is no packet: nothing consumed
    testrun(!ov_rtcp_message_decode_next(&in, &len, &msg));
    testrun(0 == msg);
    testrun(3 == len);
    testrun(compound + sizeof(compound) - 3 == in);

    // a packet longer than what is there by one octet: nothing consumed
    in = compound + 8;
    len = 15;
    testrun(!ov_rtcp_message_decode_next(&in, &len, &msg));
    testrun(15 == len);
    len = 16;
    testrun(ov_rtcp_message_decode_next(&in, &len, &msg));
    testrun(0 != msg);
    testrun(0 == len);
    msg = ov_rtcp_message_free(msg);

    // the end of the data
    testrun(!ov_rtcp_message_decode_next(&in, &len, &msg));
    testrun(0 == msg);

    // the loop of the header: 2 of 3 packets reach the caller
    in = compound;
    len = sizeof(compound);
    size_t decoded = 0;
    size_t rounds = 0;

    while (ov_rtcp_message_decode_next(&in, &len, &msg)) {
        rounds++;
        if (0 != msg) {
            decoded++;
            msg = ov_rtcp_message_free(msg);
        }
    }

    testrun(3 == rounds);
    testrun(2 == decoded);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_decode_helpers_reject_invalid_input(void) {

    /* ------------------------------------------------------------------
     * No input at all
     * ------------------------------------------------------------------ */

    uint8_t const bye[] = {0x80, 0xcb, 0x00, 0x00};
    uint8_t const *in = bye;
    uint8_t const *none = 0;
    size_t len = sizeof(bye);

    testrun(0 == ov_rtcp_message_decode(0, &len));
    testrun(sizeof(bye) == len);
    testrun(0 == ov_rtcp_message_decode(&none, &len));
    testrun(0 == none);
    testrun(sizeof(bye) == len);
    testrun(0 == ov_rtcp_message_decode(&in, 0));
    testrun(in == bye);

    testrun(!init_message(0, OV_RTCP_BYE, 0));

    ov_rtcp_message plain = {0};
    testrun(init_message(&plain, OV_RTCP_BYE, 8));
    testrun(MAGIC_BYTES == plain.magic_bytes);
    testrun(OV_RTCP_BYE == plain.type);
    testrun(12 == plain.len_octets);

    struct rtcp_header header = decode_header(0);
    testrun(!header.valid);
    testrun(OV_RTCP_INVALID == header.type);

    // 3 octets are no header
    struct data short_data = {.ptr = bye, .length = 3};
    header = decode_header(&short_data);
    testrun(!header.valid);
    testrun(bye == short_data.ptr);
    testrun(3 == short_data.length);

    /* ------------------------------------------------------------------
     * copy_text
     * ------------------------------------------------------------------ */

    char target[4] = {'x', 'x', 'x', 'x'};
    uint8_t const text[] = {'a', 'b', 'c', 'd'};

    testrun(!copy_text(0, 4, text, 3));
    // no room for the terminating 0
    testrun(!copy_text(target, 4, text, 4));
    testrun('x' == target[0]);
    testrun(copy_text(target, 4, text, 3));
    testrun(0 == strcmp("abc", target));
    testrun(copy_text(target, 4, text, 0));
    testrun(0 == target[0]);

    /* ------------------------------------------------------------------
     * get_item
     * ------------------------------------------------------------------ */

    char cname[16] = {0};
    uint8_t const items[] = {0x02, 0x01, 'n', 0x01, 0x02, 'h',
                             'i',  0x00, 0x00, 0x00, 0x00, 0x00};

    uint8_t const *item_ptr = items;
    size_t item_len = sizeof(items);

    testrun(!get_item(0, &item_len, 1, cname, sizeof(cname)));
    testrun(!get_item(&none, &item_len, 1, cname, sizeof(cname)));
    testrun(!get_item(&item_ptr, 0, 1, cname, sizeof(cname)));

    // nothing left: not even the end of the items
    item_len = 0;
    testrun(!get_item(&item_ptr, &item_len, 1, cname, sizeof(cname)));
    testrun(item_ptr == items);

    // an item type without its length
    item_len = 1;
    testrun(!get_item(&item_ptr, &item_len, 1, cname, sizeof(cname)));

    // the end of the items requires 4 octets here (SSRC + 1, aligned),
    // but there is only one
    uint8_t const end_only[] = {0x00, 0x00, 0x00, 0x00};
    item_ptr = end_only;
    item_len = 1;
    testrun(!get_item(&item_ptr, &item_len, 1, cname, sizeof(cname)));
    testrun(item_ptr == end_only);
    testrun(1 == item_len);

    item_len = 4;
    testrun(get_item(&item_ptr, &item_len, 1, cname, sizeof(cname)));
    testrun(item_ptr == end_only + 4);
    testrun(0 == item_len);
    testrun(0 == cname[0]);

    // the item looked for is the second one. SSRC (4) + 3 + 4 + 1 are 12:
    // no padding
    item_ptr = items;
    item_len = sizeof(items);
    testrun(get_item(&item_ptr, &item_len, 1, cname, sizeof(cname)));
    testrun(0 == strcmp("hi", cname));
    testrun(item_ptr == items + 8);
    testrun(4 == item_len);

    // the item does not fit into the target: the chunk is valid
    // nevertheless, the target untouched
    char tiny[2] = {'x', 0};
    item_ptr = items;
    item_len = sizeof(items);
    testrun(get_item(&item_ptr, &item_len, 1, tiny, sizeof(tiny)));
    testrun('x' == tiny[0]);
    testrun(item_ptr == items + 8);

    /* ------------------------------------------------------------------
     * parse_chunk / parse_chunks
     * ------------------------------------------------------------------ */

    sdes_message *sdes = new_sdes_message(12);
    testrun(sdes);
    testrun(OV_RTCP_SOURCE_DESC == ov_rtcp_message_type(&sdes->general));
    testrun(16 == ov_rtcp_message_len_octets(&sdes->general));

    uint8_t const chunk[] = {0x00, 0x00, 0x01, 0x02, 0x01, 0x02,
                             'h',  'i',  0x00, 0x00, 0x00, 0x00};

    uint8_t const *chunk_ptr = chunk;
    size_t chunk_len = sizeof(chunk);

    testrun(!parse_chunk(0, &chunk_len, 0, sdes));
    testrun(!parse_chunk(&chunk_ptr, 0, 0, sdes));
    testrun(!parse_chunk(&chunk_ptr, &chunk_len, 0, 0));
    testrun(!parse_chunk(&chunk_ptr, &chunk_len, MAX_NUM_CHUNKS, sdes));

    // no room for the SSRC
    chunk_len = 3;
    testrun(!parse_chunk(&chunk_ptr, &chunk_len, 0, sdes));
    testrun(0 == sdes->num_chunks);
    testrun(chunk_ptr == chunk);

    // the last chunk possible
    chunk_len = sizeof(chunk);
    testrun(parse_chunk(&chunk_ptr, &chunk_len, MAX_NUM_CHUNKS - 1, sdes));
    testrun(MAX_NUM_CHUNKS == sdes->num_chunks);
    testrun(0x0102 == sdes->chunks[MAX_NUM_CHUNKS - 1].ssrc);
    testrun(0 == strcmp("hi", sdes->chunks[MAX_NUM_CHUNKS - 1].cname));
    testrun(chunk_ptr == chunk + sizeof(chunk));
    testrun(0 == chunk_len);

    testrun(!parse_chunks(0, sizeof(chunk), 1, sdes));
    testrun(!parse_chunks(chunk, sizeof(chunk), 1, 0));
    // no chunk to parse: nothing is read
    testrun(parse_chunks(chunk, 0, 0, sdes));

    testrun(0 == ov_rtcp_message_free(&sdes->general));

    /* ------------------------------------------------------------------
     * An SDES message without chunks is one, and encoded as such
     * ------------------------------------------------------------------ */

    uint8_t const no_chunks[] = {0x80, 0xca, 0x00, 0x00};
    in = no_chunks;
    len = sizeof(no_chunks);

    ov_rtcp_message *msg = ov_rtcp_message_decode(&in, &len);
    testrun(msg);
    testrun(OV_RTCP_SOURCE_DESC == ov_rtcp_message_type(msg));
    testrun(4 == ov_rtcp_message_len_octets(msg));
    testrun(0 == len);
    testrun(0 == ov_rtcp_message_sdes_cname(msg, 0));
    testrun(0 == ov_rtcp_message_sdes_ssrc(msg, 0));

    ov_rtcp_message const *one[] = {msg, 0};
    ov_buffer *encoded = ov_rtcp_messages_encode(one);
    testrun(encoded);
    testrun(sizeof(no_chunks) == encoded->length);
    testrun(0 == memcmp(no_chunks, encoded->start, sizeof(no_chunks)));
    encoded = ov_buffer_free(encoded);

    msg = ov_rtcp_message_free(msg);
    testrun(0 == msg);

    // 32 chunks announced are one more than a message holds
    uint8_t too_many[4 + 32 * 8] = {0x9f, 0xca, 0x00, 62};
    in = too_many;
    len = 4 + 31 * 8;
    msg = ov_rtcp_message_decode(&in, &len);
    testrun(msg);
    testrun(0 == ov_rtcp_message_sdes_ssrc(msg, 30));
    testrun(0 == ov_rtcp_message_sdes_cname(msg, 30));
    testrun(0 == ov_rtcp_message_sdes_cname(msg, 31));
    msg = ov_rtcp_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_encode_helpers_reject_invalid_input(void) {

    uint8_t buffer[32] = {0};
    uint8_t *out = buffer;
    uint8_t *none = 0;
    size_t len = sizeof(buffer);

    ov_rtcp_message *sdes = ov_rtcp_message_sdes("abc", 0x01020304);
    testrun(sdes);

    uint8_t const bye_bytes[] = {0x80, 0xcb, 0x00, 0x00};
    uint8_t const *in = bye_bytes;
    size_t in_len = sizeof(bye_bytes);
    ov_rtcp_message *bye = ov_rtcp_message_decode(&in, &in_len);
    testrun(bye);

    /* ------------------------------------------------------------------
     * encode_header
     * ------------------------------------------------------------------ */

    testrun(!encode_header(0, &out, &len));
    testrun(!encode_header(sdes, 0, &len));
    testrun(!encode_header(sdes, &none, &len));
    testrun(!encode_header(sdes, &out, 0));

    len = 3;
    testrun(!encode_header(sdes, &out, &len));
    testrun(out == buffer);
    testrun(3 == len);

    // only SDES messages are encoded
    len = sizeof(buffer);
    testrun(!encode_header(bye, &out, &len));
    testrun(!encode_message(bye, &out, &len));
    testrun(out == buffer);
    testrun(sizeof(buffer) == len);
    testrun(0 == buffer[0]);

    testrun(encode_header(sdes, &out, &len));
    testrun(out == buffer + 4);
    testrun(sizeof(buffer) - 4 == len);
    // 1 chunk, SDES, 3 words of payload
    testrun(0x81 == buffer[0]);
    testrun(202 == buffer[1]);
    testrun(0 == buffer[2]);
    testrun(3 == buffer[3]);

    /* ------------------------------------------------------------------
     * encode_ssrc
     * ------------------------------------------------------------------ */

    memset(buffer, 0xff, sizeof(buffer));
    out = buffer;
    len = sizeof(buffer);

    testrun(!encode_ssrc(1, 0, &len));
    testrun(!encode_ssrc(1, &none, &len));
    testrun(!encode_ssrc(1, &out, 0));

    len = 3;
    testrun(!encode_ssrc(1, &out, &len));
    testrun(out == buffer);
    testrun(0xff == buffer[0]);

    len = 4;
    testrun(encode_ssrc(0x01020304, &out, &len));
    testrun(out == buffer + 4);
    testrun(0 == len);
    testrun(1 == buffer[0]);
    testrun(2 == buffer[1]);
    testrun(3 == buffer[2]);
    testrun(4 == buffer[3]);
    testrun(0xff == buffer[4]);

    /* ------------------------------------------------------------------
     * encode_cname_entry
     * ------------------------------------------------------------------ */

    memset(buffer, 0xff, sizeof(buffer));
    out = buffer;
    len = sizeof(buffer);

    testrun(!encode_cname_entry(0, &out, &len));
    testrun(!encode_cname_entry("abc", 0, &len));
    testrun(!encode_cname_entry("abc", &none, &len));
    testrun(!encode_cname_entry("abc", &out, 0));

    char too_long[257] = {0};
    memset(too_long, 'a', 256);

    uint8_t big[300] = {0};
    uint8_t *big_out = big;
    size_t big_len = sizeof(big);

    testrun(!encode_cname_entry(too_long, &big_out, &big_len));
    testrun(big_out == big);
    testrun(sizeof(big) == big_len);

    // 255 octets are the most an item holds
    too_long[255] = 0;
    testrun(encode_cname_entry(too_long, &big_out, &big_len));
    testrun(big_out == big + 257);
    testrun(sizeof(big) - 257 == big_len);
    testrun(CNAME_TYPE == big[0]);
    testrun(255 == big[1]);
    testrun('a' == big[2]);
    testrun('a' == big[256]);
    testrun(0 == big[257]);

    // type, length and 3 octets do not fit into 4
    len = 4;
    testrun(!encode_cname_entry("abc", &out, &len));
    testrun(out == buffer);
    testrun(0xff == buffer[0]);

    len = 5;
    testrun(encode_cname_entry("abc", &out, &len));
    testrun(out == buffer + 5);
    testrun(0 == len);
    testrun(CNAME_TYPE == buffer[0]);
    testrun(3 == buffer[1]);
    testrun(0 == memcmp("abc", buffer + 2, 3));
    testrun(0xff == buffer[5]);

    /* ------------------------------------------------------------------
     * terminate_item_list / align_to_32_bit_boundary
     * ------------------------------------------------------------------ */

    memset(buffer, 0xff, sizeof(buffer));
    out = buffer;
    len = sizeof(buffer);

    testrun(!terminate_item_list(0, &len));
    testrun(!terminate_item_list(&none, &len));
    testrun(!terminate_item_list(&out, 0));

    len = 0;
    testrun(!terminate_item_list(&out, &len));
    testrun(0xff == buffer[0]);

    len = 1;
    testrun(terminate_item_list(&out, &len));
    testrun(out == buffer + 1);
    testrun(0 == len);
    testrun(0 == buffer[0]);
    testrun(0xff == buffer[1]);

    testrun(!align_to_32_bit_boundary(0, &len, 5));
    testrun(!align_to_32_bit_boundary(&none, &len, 5));
    testrun(!align_to_32_bit_boundary(&out, 0, 5));

    // 5 octets require 3 more
    len = 2;
    testrun(!align_to_32_bit_boundary(&out, &len, 5));
    testrun(out == buffer + 1);
    testrun(0xff == buffer[1]);

    len = 3;
    testrun(align_to_32_bit_boundary(&out, &len, 5));
    testrun(out == buffer + 4);
    testrun(0 == len);
    testrun(0 == buffer[1]);
    testrun(0 == buffer[2]);
    testrun(0 == buffer[3]);
    testrun(0xff == buffer[4]);

    // aligned already: nothing is written, even without room
    testrun(align_to_32_bit_boundary(&out, &len, 8));
    testrun(out == buffer + 4);
    testrun(0xff == buffer[4]);

    /* ------------------------------------------------------------------
     * encode_sdes: SSRC (4), CNAME item (5), end of items (1), padding (2)
     * ------------------------------------------------------------------ */

    out = buffer;
    len = sizeof(buffer);

    testrun(!encode_sdes(0, &out, &len));
    testrun(!encode_sdes(sdes, 0, &len));
    testrun(!encode_sdes(sdes, &none, &len));
    testrun(!encode_sdes(sdes, &out, 0));

    size_t const too_small[] = {3, 8, 9, 11};

    for (size_t i = 0; i < sizeof(too_small) / sizeof(too_small[0]); ++i) {

        out = buffer;
        len = too_small[i];
        testrun(!encode_sdes(sdes, &out, &len));
    }

    memset(buffer, 0xff, sizeof(buffer));
    out = buffer;
    len = 12;
    testrun(encode_sdes(sdes, &out, &len));
    testrun(out == buffer + 12);
    testrun(0 == len);

    uint8_t const expected_chunk[] = {0x01, 0x02, 0x03, 0x04, 0x01, 0x03,
                                      'a',  'b',  'c',  0x00, 0x00, 0x00};

    testrun(0 == memcmp(expected_chunk, buffer, sizeof(expected_chunk)));
    testrun(0xff == buffer[12]);

    /* ------------------------------------------------------------------
     * Messages which cannot be encoded fail all of them
     * ------------------------------------------------------------------ */

    // something which is no message at all has no length
    ov_rtcp_message no_message = {0};
    ov_rtcp_message const *with_invalid[] = {sdes, &no_message, 0};

    testrun(0 == calc_required_octets(0));
    testrun(0 == calc_required_octets(with_invalid));
    testrun(0 == ov_rtcp_messages_encode(with_invalid));

    // the octets required do not fit into a size_t
    ov_rtcp_message huge = {0};
    testrun(init_message(&huge, OV_RTCP_BYE, SIZE_MAX - 8));
    testrun(SIZE_MAX - 4 == ov_rtcp_message_len_octets(&huge));

    ov_rtcp_message const *with_huge[] = {sdes, &huge, 0};
    testrun(0 == calc_required_octets(with_huge));
    testrun(0 == ov_rtcp_messages_encode(with_huge));

    ov_rtcp_message const *two[] = {sdes, sdes, 0};
    testrun(32 == calc_required_octets(two));

    ov_buffer *encoded = ov_rtcp_messages_encode(two);
    testrun(encoded);
    testrun(32 == encoded->length);
    testrun(0 == memcmp(encoded->start, encoded->start + 16, 16));
    testrun(0 == memcmp(expected_chunk, encoded->start + 4, 12));
    encoded = ov_buffer_free(encoded);

    /* ------------------------------------------------------------------
     * CNAME: 255 octets at most
     * ------------------------------------------------------------------ */

    too_long[255] = 'a';
    testrun(0 == ov_rtcp_message_sdes(too_long, 1));

    too_long[255] = 0;
    ov_rtcp_message *longest = ov_rtcp_message_sdes(too_long, 0xa1b2c3d4);
    testrun(longest);
    testrun(0 == strcmp(too_long, ov_rtcp_message_sdes_cname(longest, 0)));

    ov_rtcp_message const *one[] = {longest, 0};
    encoded = ov_rtcp_messages_encode(one);
    testrun(encoded);
    // header, SSRC, type and length, 255 octets, end, 1 octet of padding
    testrun(4 + 4 + 2 + 255 + 1 + 2 == encoded->length);

    in = encoded->start;
    in_len = encoded->length;
    ov_rtcp_message *decoded = ov_rtcp_message_decode(&in, &in_len);
    testrun(decoded);
    testrun(0 == in_len);
    testrun(0xa1b2c3d4 == ov_rtcp_message_sdes_ssrc(decoded, 0));
    testrun(0 == strcmp(too_long, ov_rtcp_message_sdes_cname(decoded, 0)));

    decoded = ov_rtcp_message_free(decoded);
    encoded = ov_buffer_free(encoded);
    longest = ov_rtcp_message_free(longest);

    testrun(0 == canonize_cname(0));
    testrun(0 == canonize_cname(""));
    testrun(0 == strcmp("a", canonize_cname("a")));

    // not an SDES message: neither SSRC nor CNAME
    testrun(0 == ov_rtcp_message_sdes_ssrc(bye, 0));
    testrun(0 == ov_rtcp_message_sdes_cname(bye, 0));
    testrun(0 == ov_rtcp_message_sdes_ssrc(0, 0));
    testrun(0 == ov_rtcp_message_len_octets(0));
    testrun(OV_RTCP_INVALID == ov_rtcp_message_type(&no_message));

    testrun(0 == ov_rtcp_message_free(bye));
    testrun(0 == ov_rtcp_message_free(sdes));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_cached_messages_are_reset(void) {

    /* The free of the cache is not ov_rtcp_message_free */

    uint32_t not_rtcp[8] = {0};
    testrun(not_rtcp == rtcp_free(not_rtcp));
    testrun(0 == rtcp_free(0));

    ov_rtcp_message *plain = calloc(1, sizeof(ov_rtcp_message));
    testrun(plain);
    testrun(init_message(plain, OV_RTCP_BYE, 0));
    testrun(0 == rtcp_free(plain));

    ov_rtcp_enable_caching(1);
    testrun(g_sdes_cache);

    ov_rtcp_message *msg = ov_rtcp_message_sdes("first", 11);
    testrun(msg);
    testrun(0 == ov_rtcp_message_free(msg));

    // the message from the cache is the one freed, without its content
    ov_rtcp_message *again = ov_rtcp_message_sdes("2nd", 22);
    testrun(again == msg);
    testrun(OV_RTCP_SOURCE_DESC == ov_rtcp_message_type(again));
    testrun(22 == ov_rtcp_message_sdes_ssrc(again, 0));
    testrun(0 == strcmp("2nd", ov_rtcp_message_sdes_cname(again, 0)));
    testrun(0 == ov_rtcp_message_sdes_cname(again, 1));
    testrun(4 + 12 == ov_rtcp_message_len_octets(again));

    // the cache holds one message: a second one is freed for real
    ov_rtcp_message *other = ov_rtcp_message_sdes("other", 33);
    testrun(other);
    testrun(other != again);

    testrun(0 == ov_rtcp_message_free(again));
    testrun(0 == ov_rtcp_message_free(other));

    // decoding takes the message of the cache as well: no chunk is left
    uint8_t const no_chunks[] = {0x80, 0xca, 0x00, 0x00};
    uint8_t const *in = no_chunks;
    size_t len = sizeof(no_chunks);

    ov_rtcp_message *decoded = ov_rtcp_message_decode(&in, &len);
    testrun(decoded == msg);
    testrun(0 == ((sdes_message *)decoded)->num_chunks);
    testrun(0 == ov_rtcp_message_sdes_ssrc(decoded, 0));
    testrun(0 == ov_rtcp_message_sdes_cname(decoded, 0));
    testrun(4 == ov_rtcp_message_len_octets(decoded));

    testrun(0 == ov_rtcp_message_free(decoded));

    ov_registered_cache_free_all();
    g_sdes_cache = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_double_free_with_cache(void) {

    /* The magic bytes were cleared only if the message was not cached: a
     * second free put the same message into the cache again, and two
     * messages made later were the same object. */

    ov_rtcp_enable_caching(4);

    ov_rtcp_message *msg = ov_rtcp_message_sdes("twice", 1);
    testrun(0 != msg);

    testrun(0 == ov_rtcp_message_free(msg));
    testrun(msg == ov_rtcp_message_free(msg));

    ov_rtcp_message *a = ov_rtcp_message_sdes("a", 2);
    ov_rtcp_message *b = ov_rtcp_message_sdes("b", 3);

    testrun(0 != a);
    testrun(0 != b);
    testrun(a != b);
    testrun(2 == ov_rtcp_message_sdes_ssrc(a, 0));
    testrun(3 == ov_rtcp_message_sdes_ssrc(b, 0));

    testrun(0 == ov_rtcp_message_free(a));
    testrun(0 == ov_rtcp_message_free(b));

    ov_registered_cache_free_all();
    g_sdes_cache = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_rtcp", test_ov_rtcp_message_free, test_ov_rtcp_message_decode,
            test_ov_rtcp_message_decode_sdes_bounds,
            test_ov_rtcp_message_encode, test_ov_rtcp_message_sdes,
            test_ov_rtcp_message_sdes_cname, test_ov_rtcp_message_sdes_ssrc,
            check_compound_and_sdes_chunks,
            check_decode_helpers_reject_invalid_input,
            check_encode_helpers_reject_invalid_input,
            check_padding_cache_and_bounds, check_cached_messages_are_reset,
            check_decode_next_goes_on_behind_skipped_packet,
            check_double_free_with_cache);

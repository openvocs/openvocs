/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
#include "ov_format_ethernet.c"

#include <ov_test/ov_test.h>

#include <pthread.h>

#include "../include/ov_format_ethernet.h"
#include "../include/ov_format_ipv4.h"
#include "../include/ov_format_ipv6.h"
#include "../include/ov_format_linux_sll.h"
#include "../include/ov_format_pcap.h"
#include "../include/ov_format_rtp.h"
#include "../include/ov_format_udp.h"

/*----------------------------------------------------------------------------*/

char const *TEST_PCAP_FILE = "resources/pcap/test_ipv4_tcp.pcap";
char const *TEST_IP_PCAP_FILE = "resources/pcap/"
                                "test_ethernet_ipv4_ipv6_udp.pcap";

/*----------------------------------------------------------------------------*/

static const unsigned char ref_dst_mac[OV_FORMAT_ETHERNET_MAC_LEN_OCTETS] = "Fr"
                                                                            "ey"
                                                                            "r";
static const unsigned char ref_src_mac[OV_FORMAT_ETHERNET_MAC_LEN_OCTETS] = "Yn"
                                                                            "gv"
                                                                            "i";

static const uint16_t ref_ethertype = 1636;

static const unsigned char ref_payload[] = "1234567890";
static const size_t ref_payload_len = sizeof(ref_payload);

/* ref_crc32 as on the wire: least significant octet first */
static const uint8_t ref_payload_crc32[] = {0xb2, 0xd0, 0x35, 0x01};

static const uint32_t ref_crc32 = 20304050;

static ov_buffer *get_ethernet_frame(uint8_t const *dst_mac, /* 6 octets */
                                     uint8_t const *src_mac, /* 6 octets */
                                     uint16_t ethertype, uint8_t const *payload,
                                     size_t payload_len, uint32_t crc32) {

    if (0 == dst_mac) {

        dst_mac = ref_dst_mac;
    }

    if (0 == src_mac) {

        src_mac = ref_src_mac;
    }

    if (0 == ethertype) {

        ethertype = ref_ethertype;
    }

    if (0 == payload) {
        payload = ref_payload;
        payload_len = sizeof(ref_payload);
    }

    if (0 == crc32) {

        crc32 = ref_crc32;
    }

    size_t len = OV_FORMAT_ETHERNET_MAC_LEN_OCTETS +
                 OV_FORMAT_ETHERNET_MAC_LEN_OCTETS + sizeof(uint16_t) +
                 payload_len + sizeof(crc32);

    ov_buffer *frame = ov_buffer_create(len);
    OV_ASSERT(len <= frame->capacity);
    frame->length = len;

    uint8_t *write_ptr = frame->start;

    memcpy(write_ptr, dst_mac, OV_FORMAT_ETHERNET_MAC_LEN_OCTETS);
    write_ptr += OV_FORMAT_ETHERNET_MAC_LEN_OCTETS;

    memcpy(write_ptr, src_mac, OV_FORMAT_ETHERNET_MAC_LEN_OCTETS);
    write_ptr += OV_FORMAT_ETHERNET_MAC_LEN_OCTETS;

    uint16_t ethertype_be = htons(ethertype);

    memcpy(write_ptr, &ethertype_be, sizeof(ethertype_be));
    write_ptr += 2;

    memcpy(write_ptr, payload, payload_len);
    write_ptr += payload_len;

    /* The FCS goes least significant octet first, as on the wire, not in
     * network byte order. */

    write_ptr[0] = crc32 & 0xff;
    write_ptr[1] = (crc32 >> 8) & 0xff;
    write_ptr[2] = (crc32 >> 16) & 0xff;
    write_ptr[3] = (crc32 >> 24) & 0xff;

    return frame;
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ethernet_install(void) {

    ov_buffer *frame = get_ethernet_frame(0, 0, 0, 0, 0, 0);

    ov_format *fmt =
        ov_format_from_memory(frame->start, frame->length, OV_READ);
    testrun(0 != fmt);

    ov_format *ethernet_fmt = ov_format_as(fmt, "ethernet", 0, 0);
    testrun(0 == ethernet_fmt);

    ov_format_ethernet_install(0);

    ethernet_fmt = ov_format_as(fmt, "ethernet", 0, 0);
    testrun(0 != ethernet_fmt);

    fmt = 0;

    ethernet_fmt = ov_format_close(ethernet_fmt);
    testrun(0 == ethernet_fmt);

    frame = ov_buffer_free(frame);
    testrun(0 == frame);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_impl_next_chunk(void) {

    ov_buffer *ethernet_frame = get_ethernet_frame(0, 0, 0, 0, 0, 0);

    ov_format *mem_fmt = ov_format_from_memory(ethernet_frame->start,
                                               ethernet_frame->length, OV_READ);

    testrun(0 != mem_fmt);

    testrun(0 == ov_format_as(mem_fmt, "ethernet", 0, 0));

    testrun(ov_format_ethernet_install(0));

    ov_format *ethernet_fmt = ov_format_as(mem_fmt, "ethernet", 0, 0);
    testrun(0 != ethernet_fmt);

    mem_fmt = 0;

    /*************************************************************************
                               Test single frame
     ************************************************************************/

    ov_buffer buf = ov_format_payload_read_chunk_nocopy(ethernet_fmt, 0);

    testrun(buf.length == ref_payload_len);
    testrun(0 == memcmp(buf.start, ref_payload, buf.length));
    testrun(ref_crc32 == ov_format_ethernet_get_crc32(ethernet_fmt));

    ethernet_fmt = ov_format_close(ethernet_fmt);

    testrun(0 == ethernet_fmt);

    ethernet_frame = ov_buffer_free(ethernet_frame);
    testrun(0 == ethernet_frame);

    /*************************************************************************
                               Test single frame - no crc
     ************************************************************************/

    ethernet_frame = get_ethernet_frame(0, 0, 0, 0, 0, 0);

    mem_fmt = ov_format_from_memory(ethernet_frame->start,
                                    ethernet_frame->length, OV_READ);

    testrun(0 != mem_fmt);

    ov_format_option_ethernet fo_ether = {

        .crc_present = false,

    };

    ethernet_fmt = ov_format_as(mem_fmt, "ethernet", &fo_ether, 0);
    testrun(0 != ethernet_fmt);

    mem_fmt = 0;
    buf = ov_format_payload_read_chunk_nocopy(ethernet_fmt, 0);

    /* Since checksum is not treated as checksum, it becomes part of the payload
     * and thus we get 4 additional paylaod bytes...
     */
    testrun(buf.length == ref_payload_len + 4);
    testrun(0 == memcmp(buf.start, ref_payload, buf.length - 4));
    testrun(0 == memcmp(buf.start + ref_payload_len, ref_payload_crc32, 4));
    testrun(0 == ov_format_ethernet_get_crc32(ethernet_fmt));

    ethernet_fmt = ov_format_close(ethernet_fmt);

    testrun(0 == ethernet_fmt);

    ethernet_frame = ov_buffer_free(ethernet_frame);
    testrun(0 == ethernet_frame);

    /*************************************************************************
                   Test with several frames in PCAP container
     ************************************************************************/

    char *test_pcap_file_path = ov_test_get_resource_path(TEST_PCAP_FILE);
    testrun(0 != test_pcap_file_path);

    ov_format *file_fmt = ov_format_open(test_pcap_file_path, OV_READ);
    testrun(0 != file_fmt);

    free(test_pcap_file_path);
    test_pcap_file_path = 0;

    ov_format_pcap_install(0);
    ov_format *pcap_fmt = ov_format_as(file_fmt, "pcap", 0, 0);
    testrun(0 != pcap_fmt);

    file_fmt = 0;

    ethernet_fmt = ov_format_as(pcap_fmt, "ethernet", 0, 0);
    testrun(0 != ethernet_fmt);

    pcap_fmt = 0;

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(ethernet_fmt, 0);

    while (0 != payload.start) {

        ov_format_ethernet_header hdr = {0};

        testrun(ov_format_ethernet_get_header(ethernet_fmt, &hdr));
        uint32_t crc32 = ov_format_ethernet_get_crc32(ethernet_fmt);

        uint32_t crc32_calc = ov_format_ethernet_calculate_crc32(ethernet_fmt);

        testrun_log("Got another frame: src mac: %s dst_mad: %s, CRC32: "
                    "%" PRIu32 ", calculated %" PRIu32 " ethertype: %i"
                    "\n ",
                    ov_format_ethernet_mac_to_string(hdr.src_mac, 0, 0),
                    ov_format_ethernet_mac_to_string(hdr.dst_mac, 0, 0), crc32,
                    crc32_calc, hdr.type_set ? hdr.type : hdr.length);

        payload = ov_format_payload_read_chunk_nocopy(ethernet_fmt, 0);
    };

    ethernet_fmt = ov_format_close(ethernet_fmt);

    testrun(0 == ethernet_fmt);

    /*************************************************************************
                                    Cleanup
     ************************************************************************/

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ethernet_get_header(void) {

    const uint8_t empty_mac[OV_FORMAT_ETHERNET_MAC_LEN_OCTETS] = {0};

    ov_format_ethernet_header hdr = {0};

    testrun(!ov_format_ethernet_get_header(0, &hdr));
    testrun(0 == hdr.length);
    testrun(0 == hdr.type);
    testrun(!hdr.type_set);
    testrun(0 ==
            memcmp(empty_mac, hdr.dst_mac, OV_FORMAT_ETHERNET_MAC_LEN_OCTETS));
    testrun(0 ==
            memcmp(empty_mac, hdr.src_mac, OV_FORMAT_ETHERNET_MAC_LEN_OCTETS));

    ov_buffer *frame = get_ethernet_frame(0, 0, 0, 0, 0, 0);

    ov_format *fmt =
        ov_format_from_memory(frame->start, frame->length, OV_READ);
    testrun(0 != fmt);

    ov_format_ethernet_install(0);

    ov_format *ethernet_fmt = ov_format_as(fmt, "ethernet", 0, 0);
    testrun(0 != ethernet_fmt);

    fmt = 0;

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(ethernet_fmt, 0);
    testrun(0 != payload.start);
    testrun(ref_payload_len == payload.length);
    testrun(0 == memcmp(ref_payload, payload.start, ref_payload_len));

    testrun(ov_format_ethernet_get_header(ethernet_fmt, &hdr));
    testrun(0 == hdr.length);
    testrun(ref_ethertype == hdr.type);
    testrun(hdr.type_set);
    testrun(0 == memcmp(ref_dst_mac, hdr.dst_mac,
                        OV_FORMAT_ETHERNET_MAC_LEN_OCTETS));
    testrun(0 == memcmp(ref_src_mac, hdr.src_mac,
                        OV_FORMAT_ETHERNET_MAC_LEN_OCTETS));

    testrun(ref_crc32 == ov_format_ethernet_get_crc32(ethernet_fmt));

    ethernet_fmt = ov_format_close(ethernet_fmt);
    testrun(0 == ethernet_fmt);

    frame = ov_buffer_free(frame);
    testrun(0 == frame);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ethernet_get_crc32_checksum(void) {

    testrun(0 == ov_format_ethernet_get_crc32(0));

    ov_buffer *frame = get_ethernet_frame(0, 0, 0, 0, 0, 0);

    ov_format *fmt =
        ov_format_from_memory(frame->start, frame->length, OV_READ);
    testrun(0 != fmt);

    ov_format_ethernet_install(0);

    ov_format *ethernet_fmt = ov_format_as(fmt, "ethernet", 0, 0);
    testrun(0 != ethernet_fmt);

    fmt = 0;

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(ethernet_fmt, 0);
    testrun(0 != payload.start);
    testrun(ref_payload_len == payload.length);
    testrun(0 == memcmp(ref_payload, payload.start, ref_payload_len));

    testrun(ref_crc32 == ov_format_ethernet_get_crc32(ethernet_fmt));

    ethernet_fmt = ov_format_close(ethernet_fmt);
    testrun(0 == ethernet_fmt);

    frame = ov_buffer_free(frame);
    testrun(0 == frame);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ethernet_calculate_crc32(void) {

    testrun(0 == ov_format_ethernet_calculate_crc32(0));

    ov_buffer *frame = get_ethernet_frame(0, 0, 0, 0, 0, 0);

    uint32_t expected_crc32 = ov_crc32_zlib(0, frame->start, frame->length - 4);

    ov_format *fmt =
        ov_format_from_memory(frame->start, frame->length, OV_READ);
    testrun(0 != fmt);

    ov_format_ethernet_install(0);

    ov_format *ethernet_fmt = ov_format_as(fmt, "ethernet", 0, 0);
    testrun(0 != ethernet_fmt);

    fmt = 0;

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(ethernet_fmt, 0);
    testrun(0 != payload.start);
    testrun(ref_payload_len == payload.length);
    testrun(0 == memcmp(ref_payload, payload.start, ref_payload_len));

    testrun(expected_crc32 == ov_format_ethernet_calculate_crc32(ethernet_fmt));

    ethernet_fmt = ov_format_close(ethernet_fmt);
    testrun(0 == ethernet_fmt);

    frame = ov_buffer_free(frame);
    testrun(0 == frame);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void *mac_string_of_thread(void *mac) {

    return ov_format_ethernet_mac_to_string(mac, 0, 0);
}

/*----------------------------------------------------------------------------*/

int test_ov_format_ethernet_mac_to_string(void) {

    testrun(0 == ov_format_ethernet_mac_to_string(0, 0, 0));

    char const ref_mac[] = "Egill";

    // 2 digits each: the last octet is "00", not "0"
    char const ref_mac_str[] = "45:67:69:6c:6c:00";

    char *mac_str = ov_format_ethernet_mac_to_string((uint8_t *)ref_mac, 0, 0);
    testrun(0 == strcmp(ref_mac_str, mac_str));

    char const ref_mac2[] = "Hymir";
    char mac_str2[3 * OV_FORMAT_ETHERNET_MAC_LEN_OCTETS] = {0};

    char ref_mac_str2[] = "48:79:6d:69:72:00";

    testrun(mac_str2 == ov_format_ethernet_mac_to_string(
                            (uint8_t *)ref_mac2, mac_str2, sizeof(mac_str2)));

    testrun(0 == strcmp(ref_mac_str2, mac_str2));

    testrun(mac_str != mac_str2);

    /* Without buffer one of the calling thread: all threads shared one */

    pthread_t thread;
    void *other = 0;

    testrun(0 ==
            pthread_create(&thread, 0, mac_string_of_thread, (void *)ref_mac2));
    testrun(0 == pthread_join(thread, &other));

    testrun(0 != other);
    testrun(mac_str != other);
    testrun(0 == strcmp(ref_mac_str, mac_str));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char const *ref_payload_dispatcher_test[] = {

    "adfsdafsdf\n", "crucial\n", "renowned\n", "Pimping\n", "noodle\n",
    "dump\n",       "cooker\n",  "in\n",       "the\n",     "fields\n"};

static int test_ov_format_ethernet_dispatcher_install(void) {

    ov_buffer *frame = get_ethernet_frame(0, 0, 0, 0, 0, 0);

    ov_format *fmt =
        ov_format_from_memory(frame->start, frame->length, OV_READ);

    testrun(0 != fmt);

    testrun(0 ==
            ov_format_as(fmt, OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING, 0, 0));

    /* Won't work because we require ipv4 and ipv6 installed ... */
    testrun(ov_format_ethernet_dispatcher_install(0));

    ov_format *dispatcher =
        ov_format_as(fmt, OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING, 0, 0);

    testrun(0 == dispatcher);

    fmt = ov_format_close(fmt);
    testrun(0 == fmt);
    frame = ov_buffer_free(frame);
    testrun(0 == frame);

    /* Check mixed IP version reading */

    testrun(ov_format_pcap_install(0));
    testrun(ov_format_ethernet_install(0));
    testrun(ov_format_ipv4_install(0));
    testrun(ov_format_ipv6_install(0));
    testrun(ov_format_udp_install(0));

    char *test_ip_pcap = ov_test_get_resource_path(TEST_IP_PCAP_FILE);
    testrun(0 != test_ip_pcap);

    fmt = ov_format_open(test_ip_pcap, OV_READ);
    testrun(0 != fmt);

    free(test_ip_pcap);
    test_ip_pcap = 0;

    fmt = ov_format_as(fmt, "pcap", 0, 0);
    testrun(0 != fmt);

    ov_format_option_ethernet fo_ether = {

        .crc_present = false,

    };

    dispatcher = ov_format_as(fmt, OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING,
                              &fo_ether, 0);
    fmt = 0;

    testrun(0 != dispatcher);

    ov_format *udp = ov_format_as(dispatcher, "udp", 0, 0);
    testrun(0 != udp);

    dispatcher = 0;

    size_t num_ipv4_frames_seen = 0;
    size_t num_ipv6_frames_seen = 0;

    size_t num_frame = 0;

    while (ov_format_has_more_data(udp)) {

        ov_buffer chunk = ov_format_payload_read_chunk_nocopy(udp, 0);

        bool ipv4 = false;

        testrun(chunk.length == strlen(ref_payload_dispatcher_test[num_frame]));

        testrun(0 == memcmp(ref_payload_dispatcher_test[num_frame++],
                            chunk.start, chunk.length));

        if (0 != ov_format_get(udp, "ipv4")) {
            ipv4 = true;
            ++num_ipv4_frames_seen;
        }

        if (0 != ov_format_get(udp, "ipv6")) {
            ++num_ipv6_frames_seen;
            testrun(!ipv4);
        }
    };

    testrun_log("IPv4 seen: %zu     IPv6 seen: %zu\n", num_ipv4_frames_seen,
                num_ipv6_frames_seen);

    testrun(6 == num_ipv4_frames_seen);
    testrun(4 == num_ipv6_frames_seen);

    udp = ov_format_close(udp);

    testrun(0 == udp);
    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_vlan_and_alignment(void) {

    testrun(ov_format_ethernet_install(0));

    ov_format_option_ethernet options = {.crc_present = false};

    /* A frame with a VLAN tag at an odd address: the type is read octet by
     * octet, not through a pointer to uint16_t, and the tag is skipped. */

    uint8_t memory[1 + 14 + 4 + 5] = {
        0xff, 1,    2,    3,    4,    5,    6,    11,  12,  13,  14,  15,
        16,   0x81, 0x00, 0x20, 0x07, 0x08, 0x00, 'h', 'e', 'l', 'l', 'o'};

    ov_format *mem =
        ov_format_from_memory(memory + 1, sizeof(memory) - 1, OV_READ);
    ov_format *ethernet = ov_format_as(mem, "ethernet", &options, 0);
    testrun(0 != ethernet);

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(ethernet, 0);
    testrun(5 == payload.length);
    testrun(0 == memcmp(payload.start, "hello", 5));

    ov_format_ethernet_header hdr = {0};
    testrun(ov_format_ethernet_get_header(ethernet, &hdr));
    testrun(hdr.type_set);
    testrun(0x0800 == hdr.type);
    testrun(11 == hdr.src_mac[0]);

    ethernet = ov_format_close(ethernet);

    // the frame ends within the tag
    mem = ov_format_from_memory(memory + 1, 14 + 2, OV_READ);
    ethernet = ov_format_as(mem, "ethernet", &options, 0);
    testrun(0 != ethernet);

    payload = ov_format_payload_read_chunk_nocopy(ethernet, 0);
    testrun(0 == payload.start);

    ethernet = ov_format_close(ethernet);

    /* A buffer of 0 octets: its octet -1 was written */

    char guarded[2] = {'a', 'b'};
    uint8_t mac[] = {1, 2, 3, 4, 5, 6};

    testrun(0 == ov_format_ethernet_mac_to_string(mac, guarded + 1, 0));
    testrun('a' == guarded[0]);
    testrun('b' == guarded[1]);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_crc32_byte_order(void) {

    testrun(ov_format_ethernet_install(0));

    /* A frame with its real FCS: on the wire least significant octet first,
     * not in network byte order. It matches the CRC calculated. */

    uint8_t frame[14 + 46 + 4] = {1, 2, 3,  4,  5,  6,    7,
                                  8, 9, 10, 11, 12, 0x88, 0xb5};

    for (size_t i = 14; i < 14 + 46; ++i) {
        frame[i] = (uint8_t)i;
    }

    uint32_t crc = ov_crc32_zlib(0, frame, 14 + 46);

    frame[60] = crc & 0xff;
    frame[61] = (crc >> 8) & 0xff;
    frame[62] = (crc >> 16) & 0xff;
    frame[63] = (crc >> 24) & 0xff;

    ov_format *ethernet = ov_format_as(
        ov_format_from_memory(frame, sizeof(frame), OV_READ), "ethernet", 0, 0);
    testrun(0 != ethernet);

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(ethernet, 0);
    testrun(46 == payload.length);

    testrun(crc == ov_format_ethernet_get_crc32(ethernet));
    testrun(crc == ov_format_ethernet_calculate_crc32(ethernet));

    ethernet = ov_format_close(ethernet);

    /* Without FCS (as in a pcap file) over all of the frame: the last 4
     * octets of the payload are kept */

    ov_format_option_ethernet no_crc = {.crc_present = false};

    ethernet = ov_format_as(ov_format_from_memory(frame, 14 + 46, OV_READ),
                            "ethernet", &no_crc, 0);
    testrun(0 != ethernet);

    payload = ov_format_payload_read_chunk_nocopy(ethernet, 0);
    testrun(46 == payload.length);

    testrun(0 == ov_format_ethernet_get_crc32(ethernet));
    testrun(crc == ov_format_ethernet_calculate_crc32(ethernet));

    ethernet = ov_format_close(ethernet);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_state_after_failed_read(void) {

    testrun(ov_format_ethernet_install(0));

    /* A frame, then one too short: the header of the first one is not
     * handed out after the second one */

    uint8_t frames[14 + 4 + 10] = {1,  2,  3,  4,    5,    6,   7,   8,   9,
                                   10, 11, 12, 0x08, 0x00, 'a', 'b', 'c', 'd'};

    ov_format_option_ethernet no_crc = {.crc_present = false};

    ov_format *mem = ov_format_from_memory(frames, 18, OV_READ);
    ov_format *ethernet = ov_format_as(mem, "ethernet", &no_crc, 0);
    testrun(0 != ethernet);

    ov_format_ethernet_header hdr = {0};

    // nothing read yet
    testrun(!ov_format_ethernet_get_header(ethernet, &hdr));

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(ethernet, 0);
    testrun(4 == payload.length);
    testrun(ov_format_ethernet_get_header(ethernet, &hdr));
    testrun(0x0800 == hdr.type);
    testrun(0 != ov_format_ethernet_calculate_crc32(ethernet));

    // nothing more there
    payload = ov_format_payload_read_chunk_nocopy(ethernet, 0);
    testrun(0 == payload.start);
    testrun(!ov_format_ethernet_get_header(ethernet, &hdr));
    testrun(0 == ov_format_ethernet_calculate_crc32(ethernet));

    ethernet = ov_format_close(ethernet);

    /* The dispatcher: an IPv4 frame, then a frame of IPv4 which is no IPv4
     * packet. ipv4 is not found with the header of the frame before. */

    testrun(ov_format_registry_register_default(0));

    uint8_t ipv4_frames[2 * (14 + 20 + 2)] = {
        1,    2,    3,    4, 5, 6,  7,  8, 9, 10, 11,  12,
        0x08, 0x00, 0x45, 0, 0, 22, 0,  0, 0, 0,  64,  17,
        0,    0,    10,   0, 0, 1,  10, 0, 0, 2,  'h', 'i'};

    memcpy(ipv4_frames + 36, ipv4_frames, 36);
    // version 5
    ipv4_frames[36 + 14] = 0x55;

    ov_format *buffered = ov_format_buffered(ipv4_frames, 36);
    ov_format *dispatcher = ov_format_as(
        buffered, OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING, &no_crc, 0);
    testrun(0 != dispatcher);

    payload = ov_format_payload_read_chunk_nocopy(dispatcher, 0);
    testrun(2 == payload.length);

    ov_format const *ipv4 =
        ov_format_ethernet_dispatcher_get_network_layer(dispatcher);
    testrun(0 != ipv4);

    ov_format_ipv4_header ip_hdr = {0};
    testrun(ov_format_ipv4_get_header(ipv4, &ip_hdr));
    testrun(17 == ip_hdr.protocol);

    testrun(ov_format_buffered_update(buffered, ipv4_frames + 36, 36));

    payload = ov_format_payload_read_chunk_nocopy(dispatcher, 0);
    testrun(0 == payload.start);
    testrun(!ov_format_ipv4_get_header(ipv4, &ip_hdr));
    testrun(
        !ov_format_ipv4_get_header(ov_format_get(dispatcher, "ipv4"), &ip_hdr));

    // the ethernet frame was read: its header is there
    testrun(ov_format_ethernet_get_header(ov_format_get(dispatcher, "ethernet"),
                                          &hdr));

    dispatcher = ov_format_close(dispatcher);

    /* The frame is no IP at all: the IP format of the frame before is not
     * found */

    uint8_t arp[14 + 28] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0x08, 0x06};

    buffered = ov_format_buffered(ipv4_frames, 36);
    dispatcher = ov_format_as(
        buffered, OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING, &no_crc, 0);
    testrun(0 != dispatcher);

    payload = ov_format_payload_read_chunk_nocopy(dispatcher, 0);
    testrun(2 == payload.length);
    testrun(0 != ov_format_ethernet_dispatcher_get_network_layer(dispatcher));

    testrun(ov_format_buffered_update(buffered, arp, sizeof(arp)));

    payload = ov_format_payload_read_chunk_nocopy(dispatcher, 0);
    testrun(0 == payload.start);
    testrun(0 == ov_format_ethernet_dispatcher_get_network_layer(dispatcher));

    dispatcher = ov_format_close(dispatcher);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_dispatcher_ethernet_reachable(void) {

    testrun(ov_format_registry_register_default(0));

    uint8_t frame[14 + 20 + 2 + 4] = {
        1,    2, 3,  4,  5, 6, 7,   8,   9,  10, 11, 12, 0x08, 0x00,
        0x45, 0, 0,  22, 0, 0, 0,   0,   64, 17, 0,  0,  10,   0,
        0,    1, 10, 0,  0, 2, 'h', 'i', 0,  0,  0,  0};

    uint32_t crc = ov_crc32_zlib(0, frame, 36);
    frame[36] = crc & 0xff;
    frame[37] = (crc >> 8) & 0xff;
    frame[38] = (crc >> 16) & 0xff;
    frame[39] = (crc >> 24) & 0xff;

    ov_format *dispatcher =
        ov_format_as(ov_format_from_memory(frame, sizeof(frame), OV_READ),
                     OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING, 0, 0);
    testrun(0 != dispatcher);

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(dispatcher, 0);
    testrun(2 == payload.length);

    /* The ethernet format within is found: header and CRC can be
     * reached */

    ov_format const *ethernet = ov_format_get(dispatcher, "ethernet");
    testrun(0 != ethernet);

    ov_format_ethernet_header hdr = {0};
    testrun(ov_format_ethernet_get_header(ethernet, &hdr));
    testrun(0x0800 == hdr.type);
    testrun(7 == hdr.src_mac[0]);

    testrun(crc == ov_format_ethernet_get_crc32(ethernet));
    testrun(crc == ov_format_ethernet_calculate_crc32(ethernet));

    testrun(0 != ov_format_get(dispatcher, "ipv4"));

    dispatcher = ov_format_close(dispatcher);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_format *format_with_packet(char const *type, uint8_t *data,
                                     size_t length) {

    ov_format *f =
        ov_format_as(ov_format_from_memory(data, length, OV_READ), type, 0, 0);

    if (0 == f)
        return 0;

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(f, 0);

    if (0 == payload.start) {
        return ov_format_close(f);
    }

    return f;
}

/*----------------------------------------------------------------------------*/

static int check_getters_refuse_other_formats(void) {

    testrun(ov_format_registry_register_default(0));

    /* ethernet, linux_sll, ipv4 and rtp have magic bytes of their own: the
     * getter of one must not take another of them for its own and read its
     * (smaller) data - behind it */

    uint8_t ethernet[14 + 4 + 4] = {1,   2,   3,   4,   5,    6,    7,   8,
                                    9,   10,  11,  12,  0x08, 0x00, 'a', 'b',
                                    'c', 'd', 0xa, 0xb, 0xc,  0xd};

    uint8_t sll[16 + 4] = {0, 0, 0, 1, 0,    6,    1,   2,   3,   4,
                           5, 6, 0, 0, 0x08, 0x00, 'a', 'b', 'c', 'd'};

    uint8_t ipv4[20 + 4] = {0x45, 0, 0, 24, 0,  0, 0, 0, 64,  17,  0,   0,
                            10,   0, 0, 1,  10, 0, 0, 2, 'a', 'b', 'c', 'd'};

    uint8_t ipv6[40 + 4] = {0x60, 0, 0, 0, 0, 4, 17, 64};
    memcpy(ipv6 + 40, "abcd", 4);

    uint8_t udp[8 + 4] = {0, 1, 0, 2, 0, 12, 0, 0, 'a', 'b', 'c', 'd'};

    // an extension header without payload, "ab", padding of 2
    uint8_t rtp_padded[12 + 4 + 2 + 2] = {0xb0, 96, 0,   1,   0, 0,    0,
                                          2,    0,  0,   0,   3, 0xbe, 0xde,
                                          0,    0,  'a', 'b', 0, 2};

    uint8_t pcap[24 + 16 + 4] = {
        0xd4, 0xc3, 0xb2, 0xa1, 2, 0, 4, 0, 0, 0, 0,   0,   0,   0,  0,
        0,    0xff, 0xff, 0,    0, 1, 0, 0, 0, 1, 0,   0,   0,   0,  0,
        0,    0,    4,    0,    0, 0, 4, 0, 0, 0, 'a', 'b', 'c', 'd'};

    ov_format *formats[] = {
        format_with_packet("ethernet", ethernet, sizeof(ethernet)),
        format_with_packet("linux_sll", sll, sizeof(sll)),
        format_with_packet("ipv4", ipv4, sizeof(ipv4)),
        format_with_packet("ipv6", ipv6, sizeof(ipv6)),
        format_with_packet("udp", udp, sizeof(udp)),
        format_with_packet("rtp", rtp_padded, sizeof(rtp_padded)),
        format_with_packet("pcap", pcap, sizeof(pcap)),
    };

    size_t num_formats = sizeof(formats) / sizeof(formats[0]);

    for (size_t i = 0; i < num_formats; ++i) {
        testrun(0 != formats[i]);
    }

    for (size_t i = 0; i < num_formats; ++i) {

        ov_format *f = formats[i];
        char const *type = f->type;

        ov_format_ethernet_header ethernet_hdr = {0};
        ov_format_linux_sll_header sll_hdr = {0};
        ov_format_ipv4_header ipv4_hdr = {0};
        ov_format_ipv6_header ipv6_hdr = {0};
        ov_format_udp_header udp_hdr = {0};
        ov_format_rtp_header rtp_hdr = {0};
        ov_format_rtp_contributing_sources csrcs = {0};
        ov_format_rtp_extension_header ext = {0};
        ov_buffer padding = {0};
        ov_format_pcap_global_header global = {0};
        ov_format_pcap_packet_header packet = {0};

        bool is = (0 == strcmp(type, "ethernet"));
        testrun(is == ov_format_ethernet_get_header(f, &ethernet_hdr));
        testrun(is == (0 != ov_format_ethernet_get_crc32(f)));
        testrun(is == (0 != ov_format_ethernet_calculate_crc32(f)));

        is = (0 == strcmp(type, "linux_sll"));
        testrun(is == ov_format_linux_sll_get_header(f, &sll_hdr));

        is = (0 == strcmp(type, "ipv4"));
        testrun(is == ov_format_ipv4_get_header(f, &ipv4_hdr));

        is = (0 == strcmp(type, "ipv6"));
        testrun(is == ov_format_ipv6_get_header(f, &ipv6_hdr));

        is = (0 == strcmp(type, "udp"));
        testrun(is == ov_format_udp_get_header(f, &udp_hdr));
        // no IP below: nothing to check against
        testrun(!ov_format_udp_checksum_valid(f));

        is = (0 == strcmp(type, "rtp"));
        testrun(is == ov_format_rtp_get_header(f, &rtp_hdr));
        testrun(is == ov_format_rtp_get_contributing_sources(f, &csrcs));
        testrun(is == ov_format_rtp_get_extension_header(f, &ext));
        testrun(is == ov_format_rtp_get_padding(f, &padding));

        is = (0 == strcmp(type, "pcap"));
        testrun(is == ov_format_pcap_get_global_header(f, &global));
        testrun(is == ov_format_pcap_get_current_packet_header(f, &packet));

        /* All of them are read only */

        ov_buffer chunk = {.start = ethernet, .length = sizeof(ethernet)};
        testrun(0 > ov_format_payload_write_chunk(f, &chunk));
    }

    /* Created for writing: writing fails (pcap can not be created, as it
     * reads its header first) */

    char const *types[] = {"ethernet", "linux_sll", "ipv4",       "ipv6",
                           "udp",      "rtp",       "ethernet_ip"};

    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {

        ov_format *out = ov_format_as(ov_format_from_memory(0, 100, OV_WRITE),
                                      types[i], 0, 0);
        testrun(0 != out);

        ov_buffer chunk = {.start = ethernet, .length = sizeof(ethernet)};
        testrun(0 > ov_format_payload_write_chunk(out, &chunk));

        out = ov_format_close(out);
    }

    for (size_t i = 0; i < num_formats; ++i) {
        formats[i] = ov_format_close(formats[i]);
    }

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_format_ethernet", check_vlan_and_alignment,
            check_crc32_byte_order, check_state_after_failed_read,
            check_dispatcher_ethernet_reachable,
            check_getters_refuse_other_formats, test_ov_format_ethernet_install,
            test_impl_next_chunk, test_ov_format_ethernet_get_header,
            test_ov_format_ethernet_get_crc32_checksum,
            test_ov_format_ethernet_calculate_crc32,
            test_ov_format_ethernet_mac_to_string,
            test_ov_format_ethernet_dispatcher_install);

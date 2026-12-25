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
#include "ov_format_ipv4.c"

#include <ov_test/ov_test.h>

#include <pthread.h>

#include "../include/ov_format_ethernet.h"
#include "../include/ov_format_ipv4.h"
#include "../include/ov_format_pcap.h"

/*----------------------------------------------------------------------------*/

static char const *TEST_PCAP_FILE = "resources/pcap/test_ipv4_tcp.pcap";

static uint8_t ref_ipv4_frame_min[] = {0x45, // Version & IHL
                                       0x00, // ignored
                                       0x00, // total length octets
                                       0x14, // total length octets
                                       0x00, // ignored
                                       0x00, 0x00, 0x00,
                                       0x02, // ttl
                                       0x04, // Protocol
                                       0x14, // header checksum
                                       0x12, // SRC IP
                                       0x01, 0x02, 0x03, 0x04,
                                       0x08, // DST IP
                                       0x07, 0x06, 0x05};

/*----------------------------------------------------------------------------*/

static uint8_t ref_ipv4_frame_payload[] = {0x45, // Version & IHL
                                           0x00, // ignored
                                           0x00, // total length octets
                                           0x19, // total length octets
                                           0x00, // ignored
                                           0x00, 0x00, 0x00,
                                           0x02, // ttl
                                           0x04, // Protocol
                                           0x14, // header checksum
                                           0x12,
                                           0x01, // SRC IP
                                           0x02, 0x03, 0x04,
                                           0x08, // DST IP
                                           0x07, 0x06, 0x05,
                                           'a', // Payload
                                           'b',  'c',  'd',  'e'};

static const uint8_t *ref_payload = ref_ipv4_frame_payload + 20;
static const size_t ref_payload_length = 5;

/*----------------------------------------------------------------------------*/

static void print_header(FILE *out, ov_format_ipv4_header hdr) {

    // uint8_t src_ip[4];
    // uint8_t dst_ip[4];

    // size_t header_length_octets;
    // uint16_t total_length_octets;
    // uint8_t protocol;
    // uint8_t time_to_live;

    // uint16_t header_checksum;

    OV_ASSERT(0 != out);

    fprintf(out,
            "SRC IP: %s  DST IP: %s\n"
            "Header Length: %zu    Total length: %" PRIu16 "\n"
            "protocol %" PRIu8 "   TTL: %" PRIu8 "\n",
            ov_format_ipv4_ip_to_string(hdr.src_ip, 0, 0),
            ov_format_ipv4_ip_to_string(hdr.dst_ip, 0, 0),
            hdr.header_length_octets, hdr.total_length_octets, hdr.protocol,
            hdr.time_to_live);
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ipv4_install(void) {

    ov_format *fmt = ov_format_from_memory(ref_ipv4_frame_min,
                                           sizeof(ref_ipv4_frame_min), OV_READ);
    testrun(0 != fmt);
    ov_format *ipv4_fmt = ov_format_as(fmt, "ipv4", 0, 0);
    testrun(0 == ipv4_fmt);

    ov_format_ipv4_install(0);

    ipv4_fmt = ov_format_as(fmt, "ipv4", 0, 0);
    testrun(0 != ipv4_fmt);

    fmt = 0;

    ipv4_fmt = ov_format_close(ipv4_fmt);
    testrun(0 == ipv4_fmt);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_impl_next_chunk(void) {

    ov_format *mem_fmt = ov_format_from_memory(
        ref_ipv4_frame_min, sizeof(ref_ipv4_frame_min), OV_READ);

    testrun(0 != mem_fmt);

    testrun(0 == ov_format_as(mem_fmt, "ipv4", 0, 0));

    testrun(ov_format_ipv4_install(0));

    ov_format *ipv4_fmt = ov_format_as(mem_fmt, "ipv4", 0, 0);
    testrun(0 != ipv4_fmt);

    mem_fmt = 0;

    /*************************************************************************
                               Test single frame - header only
     ************************************************************************/

    ov_buffer buf = ov_format_payload_read_chunk_nocopy(ipv4_fmt, 0);

    testrun(buf.length == 0);

    ipv4_fmt = ov_format_close(ipv4_fmt);

    testrun(0 == ipv4_fmt);

    /*************************************************************************
                               Test single frame - with payload
     ************************************************************************/

    mem_fmt = ov_format_from_memory(ref_ipv4_frame_payload,
                                    sizeof(ref_ipv4_frame_payload), OV_READ);

    testrun(0 != mem_fmt);

    ipv4_fmt = ov_format_as(mem_fmt, "ipv4", 0, 0);
    testrun(0 != ipv4_fmt);

    mem_fmt = 0;

    buf = ov_format_payload_read_chunk_nocopy(ipv4_fmt, 0);

    testrun(buf.length == ref_payload_length);
    testrun(0 == memcmp(buf.start, ref_payload, buf.length));

    ipv4_fmt = ov_format_close(ipv4_fmt);

    testrun(0 == ipv4_fmt);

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
    ov_format_ethernet_install(0);

    ov_format *pcap_fmt = ov_format_as(file_fmt, "pcap", 0, 0);
    testrun(0 != pcap_fmt);

    file_fmt = 0;

    ov_format_option_ethernet fo_ethernet = {
        .crc_present = false,
    };

    ov_format *ethernet_fmt =
        ov_format_as(pcap_fmt, "ethernet", &fo_ethernet, 0);

    testrun(0 != ethernet_fmt);

    pcap_fmt = 0;

    ipv4_fmt = ov_format_as(ethernet_fmt, "ipv4", 0, 0);
    testrun(0 != ipv4_fmt);

    ethernet_fmt = 0;

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(ipv4_fmt, 0);

    while (0 != payload.start) {

        ov_format_ipv4_header hdr = {0};

        testrun(ov_format_ipv4_get_header(ipv4_fmt, &hdr));

        testrun(hdr.header_length_octets + payload.length ==
                hdr.total_length_octets);

        print_header(stderr, hdr);

        testrun_log("Read payload octets: %zu", payload.length);

        payload = ov_format_payload_read_chunk_nocopy(ipv4_fmt, 0);
    };

    ipv4_fmt = ov_format_close(ipv4_fmt);

    testrun(0 == ipv4_fmt);

    /*************************************************************************
                                    Cleanup
     ************************************************************************/

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ipv4_get_header(void) {

    // const uint8_t empty_mac[OV_FORMAT_IPV4_MAC_LEN_OCTETS] = {0};

    // ov_format_ipv4_header hdr = {0};

    // testrun(!ov_format_ipv4_get_header(0, &hdr));
    // testrun(0 == hdr.length);
    // testrun(0 == hdr.type);
    // testrun(!hdr.type_set);
    // testrun(0 == memcmp(empty_mac, hdr.dst_mac,
    // OV_FORMAT_IPV4_MAC_LEN_OCTETS)); testrun(0 == memcmp(empty_mac,
    // hdr.src_mac, OV_FORMAT_IPV4_MAC_LEN_OCTETS));

    // ov_buffer *frame = get_ipv4_frame(0, 0, 0, 0, 0, 0);

    // ov_format *fmt =
    //    ov_format_from_memory(frame->start, frame->length, OV_READ);
    // testrun(0 != fmt);

    // ov_format_ipv4_install(0);

    // ov_format *ipv4_fmt = ov_format_as(fmt, "ipv4", 0, 0);
    // testrun(0 != ipv4_fmt);

    // fmt = 0;

    // ov_buffer payload = ov_format_payload_read_chunk_nocopy(ipv4_fmt, 0);
    // testrun(0 != payload.start);
    // testrun(ref_payload_len == payload.length);
    // testrun(0 == memcmp(ref_payload, payload.start, ref_payload_len));

    // testrun(ov_format_ipv4_get_header(ipv4_fmt, &hdr));
    // testrun(0 == hdr.length);
    // testrun(ref_ethertype == hdr.type);
    // testrun(hdr.type_set);
    // testrun(0 ==
    //        memcmp(ref_dst_mac, hdr.dst_mac,
    //        OV_FORMAT_IPV4_MAC_LEN_OCTETS));
    // testrun(0 ==
    //        memcmp(ref_src_mac, hdr.src_mac,
    //        OV_FORMAT_IPV4_MAC_LEN_OCTETS));

    // testrun(ref_crc32 == ov_format_ipv4_get_crc32(ipv4_fmt));

    // ipv4_fmt = ov_format_close(ipv4_fmt);
    // testrun(0 == ipv4_fmt);

    // frame = ov_buffer_free(frame);
    // testrun(0 == frame);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A copy with exactly as many octets as the frame has: what is read behind
 * it is seen by the address sanitizer */
static uint8_t *exact_copy(uint8_t const *frame, size_t length) {

    uint8_t *copy = malloc(length);
    memcpy(copy, frame, length);
    return copy;
}

/*----------------------------------------------------------------------------*/

static ov_buffer ipv4_payload_of(uint8_t const *packet, size_t length) {

    uint8_t *copy = exact_copy(packet, length);

    ov_format *mem = ov_format_from_memory(copy, length, OV_READ);
    ov_format *ipv4 = ov_format_as(mem, "ipv4", 0, 0);

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(ipv4, 0);

    if (0 != payload.start) {
        payload.capacity = (size_t)(payload.start - copy);
    }

    ov_format_close(ipv4);
    free(copy);

    return payload;
}

/*----------------------------------------------------------------------------*/

static int check_lengths_and_fragments(void) {

    testrun(ov_format_ipv4_install(0));

    /* 20 octets of header, 4 of payload, 10 of padding as an ethernet
     * frame has it: the packet is not "corrupt" */

    uint8_t packet[34] = {0x45, 0, 0, 24, 0,  1, 0, 0, 64,  17,  0,   0,
                          10,   0, 0, 1,  10, 0, 0, 2, 'a', 'b', 'c', 'd'};

    ov_buffer payload = ipv4_payload_of(packet, sizeof(packet));
    testrun(0 != payload.start);
    testrun(4 == payload.length);
    testrun(20 == payload.capacity);

    // without padding
    payload = ipv4_payload_of(packet, 24);
    testrun(4 == payload.length);

    // less than the packet
    payload = ipv4_payload_of(packet, 23);
    testrun(0 == payload.start);

    /* A header of 60 octets in a packet of 20 */

    uint8_t long_header[20] = {0x4f, 0, 0, 60, 0, 1, 0, 0, 64, 17};

    payload = ipv4_payload_of(long_header, sizeof(long_header));
    testrun(0 == payload.start);
    testrun(0 == payload.length);

    /* Fragments: "more fragments" set, and an offset */

    packet[6] = 0x20;
    payload = ipv4_payload_of(packet, 24);
    testrun(0 == payload.start);

    packet[6] = 0x00;
    packet[7] = 0x01;
    payload = ipv4_payload_of(packet, 24);
    testrun(0 == payload.start);

    // "don't fragment" is no fragment
    packet[6] = 0x40;
    packet[7] = 0x00;
    payload = ipv4_payload_of(packet, 24);
    testrun(4 == payload.length);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_total_length_zero(void) {

    testrun(ov_format_ipv4_install(0));

    /* Total length 0, as captures of packets segmented (TSO) or merged
     * (LRO/GRO) by the network card show: refused, as header longer than the
     * packet. The packet is all there is. */

    uint8_t packet[24] = {0x45, 0, 0, 0, 0,  1, 0, 0, 64,  17,  0,   0,
                          10,   0, 0, 1, 10, 0, 0, 2, 'a', 'b', 'c', 'd'};

    ov_buffer payload = ipv4_payload_of(packet, sizeof(packet));
    testrun(4 == payload.length);
    testrun(20 == payload.capacity);

    // a header only
    payload = ipv4_payload_of(packet, 20);
    testrun(0 == payload.start);

    // total length less than the header: still corrupt
    packet[3] = 19;
    payload = ipv4_payload_of(packet, sizeof(packet));
    testrun(0 == payload.start);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_checksum(void) {

    testrun(ov_format_ipv4_install(0));

    testrun(!ov_format_ipv4_checksum_valid(0));

    // 115 octets, header checksum 0xb861
    uint8_t packet[115] = {0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40,
                           0x00, 0x40, 0x11, 0xb8, 0x61, 0xc0, 0xa8,
                           0x00, 0x01, 0xc0, 0xa8, 0x00, 0xc7};

    ov_format *buffered = ov_format_buffered(packet, sizeof(packet));
    ov_format *ipv4 = ov_format_as(buffered, "ipv4", 0, 0);
    testrun(0 != ipv4);

    // nothing read yet
    testrun(!ov_format_ipv4_checksum_valid(ipv4));

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(ipv4, 0);
    testrun(95 == payload.length);
    testrun(ov_format_ipv4_checksum_valid(ipv4));

    // the same with a wrong checksum: read anyway (offload)
    packet[11] = 0x62;

    payload = ov_format_payload_read_chunk_nocopy(ipv4, 0);
    testrun(95 == payload.length);
    testrun(!ov_format_ipv4_checksum_valid(ipv4));

    // with options (IHL 6), checksum over all 24 octets
    uint8_t with_options[24] = {0x46, 0, 0, 24, 0,  0, 0, 0, 64, 17, 0, 0,
                                10,   0, 0, 1,  10, 0, 0, 2, 1,  2,  3, 4};

    uint32_t sum = 0;

    for (size_t i = 0; i < 24; i += 2) {
        sum += ((uint32_t)with_options[i] << 8) + with_options[i + 1];
    }

    while (sum > 0xffff) {
        sum = (sum & 0xffff) + (sum >> 16);
    }

    with_options[10] = (~sum >> 8) & 0xff;
    with_options[11] = ~sum & 0xff;

    testrun(ov_format_buffered_update(buffered, with_options, 24));

    // no payload
    payload = ov_format_payload_read_chunk_nocopy(ipv4, 0);
    testrun(0 == payload.start);
    testrun(ov_format_ipv4_checksum_valid(ipv4));

    /* The buffer is replaced and freed, nothing is read since: it was read
     * again for the checksum */
    uint8_t *gone = malloc(24);
    testrun(gone);
    memcpy(gone, with_options, 24);
    testrun(ov_format_buffered_update(buffered, gone, 24));
    payload = ov_format_payload_read_chunk_nocopy(ipv4, 0);
    testrun(ov_format_buffered_update(buffered, with_options, 24));
    memset(gone, 0, 24);
    free(gone);
    testrun(ov_format_ipv4_checksum_valid(ipv4));

    with_options[21] = 9;
    payload = ov_format_payload_read_chunk_nocopy(ipv4, 0);
    testrun(!ov_format_ipv4_checksum_valid(ipv4));

    ipv4 = ov_format_close(ipv4);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_state_after_failed_read(void) {

    testrun(ov_format_ipv4_install(0));

    uint8_t packet[24] = {0x45, 0, 0, 24, 0,  1, 0, 0, 64,  17,  0,   0,
                          10,   0, 0, 1,  10, 0, 0, 2, 'a', 'b', 'c', 'd'};

    uint8_t version_6[24] = {0x65};

    ov_format *buffered = ov_format_buffered(packet, sizeof(packet));
    ov_format *ipv4 = ov_format_as(buffered, "ipv4", 0, 0);
    testrun(0 != ipv4);

    ov_format_ipv4_header hdr = {0};

    // nothing read yet
    testrun(!ov_format_ipv4_get_header(ipv4, &hdr));

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(ipv4, 0);
    testrun(4 == payload.length);
    testrun(ov_format_ipv4_get_header(ipv4, &hdr));
    testrun(17 == hdr.protocol);

    /* The header of the packet before is not handed out after a packet
     * which could not be read */

    testrun(ov_format_buffered_update(buffered, version_6, sizeof(version_6)));

    payload = ov_format_payload_read_chunk_nocopy(ipv4, 0);
    testrun(0 == payload.start);

    hdr = (ov_format_ipv4_header){0};
    testrun(!ov_format_ipv4_get_header(ipv4, &hdr));
    testrun(0 == hdr.protocol);
    testrun(!ov_format_ipv4_checksum_valid(ipv4));

    ipv4 = ov_format_close(ipv4);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void *ip_string_of_thread(void *ip) {

    return ov_format_ipv4_ip_to_string(ip, 0, 0);
}

/*----------------------------------------------------------------------------*/

static int check_ip_to_string(void) {

    uint8_t ip[] = {192, 168, 0, 1};

    char text[16] = {0};

    testrun(text == ov_format_ipv4_ip_to_string(ip, text, sizeof(text)));
    testrun(0 == strcmp("192.168.0.1", text));

    /* A buffer of 0 octets: refused, not handed back without a
     * terminating 0 */

    char guarded[2] = {'a', 'b'};
    testrun(0 == ov_format_ipv4_ip_to_string(ip, guarded + 1, 0));
    testrun('a' == guarded[0]);
    testrun('b' == guarded[1]);

    // cut off, but terminated
    testrun(text == ov_format_ipv4_ip_to_string(ip, text, 4));
    testrun(0 == strcmp("192", text));

    /* Without buffer one of the calling thread: all threads shared one */

    char *own = ov_format_ipv4_ip_to_string(ip, 0, 0);
    testrun(0 == strcmp("192.168.0.1", own));

    pthread_t thread;
    void *other = 0;

    testrun(0 == pthread_create(&thread, 0, ip_string_of_thread, ip));
    testrun(0 == pthread_join(thread, &other));

    testrun(0 != other);
    testrun(own != other);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_format_ipv4", check_lengths_and_fragments,
            check_total_length_zero, check_checksum,
            check_state_after_failed_read, check_ip_to_string,
            test_ov_format_ipv4_install, test_impl_next_chunk,
            test_ov_format_ipv4_get_header);

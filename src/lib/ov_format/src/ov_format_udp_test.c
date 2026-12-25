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
#include "ov_format_udp.c"

#include <ov_test/ov_test.h>

#include "../include/ov_format_ethernet.h"
#include "../include/ov_format_ipv4.h"
#include "../include/ov_format_pcap.h"

/*----------------------------------------------------------------------------*/

static char const *TEST_PCAP_FILE = "resources/pcap/test_ipv4_udp.pcap";

static uint8_t ref_udp_frame_min[8] = {0x01, // Src port
                                       0x02,
                                       0x08, // Dest port
                                       0x07,
                                       0x00, // Total datagram length in octets
                                       0x08,
                                       0x12, // Checksum dummy
                                       0x34};

/*----------------------------------------------------------------------------*/

static uint8_t ref_udp_frame_payload[] = {
    0x01, // Src port
    0x02,
    0x08, // Dest port
    0x07,
    0x00, // Total datagram length in octets
    0x0d,
    0x12, // Checksum dummy
    0x34,
    'y', // payload
    'm',  'i', 'r', 0x00};

_Static_assert(sizeof(ref_udp_frame_payload) >= 8,
               "UDP frame must be at least 8 bytes");

static uint8_t *ref_payload = ref_udp_frame_payload + 8;

static size_t ref_payload_length = sizeof(ref_udp_frame_payload) - 8;

/*----------------------------------------------------------------------------*/

static void print_header(FILE *out, ov_format_udp_header hdr) {

    OV_ASSERT(0 != out);

    fprintf(out,
            "SRC Port: %" PRIu16 "   DST Port: %" PRIu16
            " Total Length: %" PRIu16 " Checksum: %" PRIu16 "\n",
            hdr.source_port, hdr.destination_port, hdr.length_octets,
            hdr.checksum);
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_udp_install(void) {

    ov_format *fmt = ov_format_from_memory(ref_udp_frame_min,
                                           sizeof(ref_udp_frame_min), OV_READ);
    testrun(0 != fmt);
    ov_format *udp_fmt = ov_format_as(fmt, "udp", 0, 0);
    testrun(0 == udp_fmt);

    ov_format_udp_install(0);

    udp_fmt = ov_format_as(fmt, "udp", 0, 0);
    testrun(0 != udp_fmt);

    fmt = 0;

    udp_fmt = ov_format_close(udp_fmt);
    testrun(0 == udp_fmt);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_impl_next_chunk(void) {

    ov_format *mem_fmt = ov_format_from_memory(
        ref_udp_frame_min, sizeof(ref_udp_frame_min), OV_READ);

    testrun(0 != mem_fmt);

    testrun(0 == ov_format_as(mem_fmt, "udp", 0, 0));

    testrun(ov_format_udp_install(0));

    ov_format *udp_fmt = ov_format_as(mem_fmt, "udp", 0, 0);
    testrun(0 != udp_fmt);

    mem_fmt = 0;

    /*************************************************************************
                               Test single frame - header only
     ************************************************************************/

    ov_buffer buf = ov_format_payload_read_chunk_nocopy(udp_fmt, 0);

    testrun(buf.length == 0);

    ov_format_udp_header hdr = {0};

    testrun(ov_format_udp_get_header(udp_fmt, &hdr));
    testrun(0x1234 == hdr.checksum);
    testrun(8 == hdr.length_octets);
    testrun(0x0102 == hdr.source_port);
    testrun(0x0807 == hdr.destination_port);

    udp_fmt = ov_format_close(udp_fmt);

    testrun(0 == udp_fmt);

    /*************************************************************************
                               Test single frame - with payload
     ************************************************************************/

    mem_fmt = ov_format_from_memory(ref_udp_frame_payload,
                                    sizeof(ref_udp_frame_payload), OV_READ);

    testrun(0 != mem_fmt);

    udp_fmt = ov_format_as(mem_fmt, "udp", 0, 0);
    testrun(0 != udp_fmt);

    mem_fmt = 0;

    buf = ov_format_payload_read_chunk_nocopy(udp_fmt, 0);

    testrun(buf.length == ref_payload_length);
    testrun(0 == memcmp(buf.start, ref_payload, buf.length));

    hdr = (ov_format_udp_header){0};

    testrun(ov_format_udp_get_header(udp_fmt, &hdr));
    testrun(0x1234 == hdr.checksum);
    testrun(sizeof(ref_udp_frame_payload) == hdr.length_octets);
    testrun(0x0102 == hdr.source_port);
    testrun(0x0807 == hdr.destination_port);

    udp_fmt = ov_format_close(udp_fmt);

    testrun(0 == udp_fmt);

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
    ov_format_ipv4_install(0);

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

    ov_format *ipv4_fmt = ov_format_as(ethernet_fmt, "ipv4", 0, 0);
    testrun(0 != ipv4_fmt);

    ethernet_fmt = 0;

    udp_fmt = ov_format_as(ipv4_fmt, "udp", 0, 0);

    testrun(0 != udp_fmt);

    ipv4_fmt = 0;

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(udp_fmt, 0);

    while (0 != payload.start) {

        ov_format_udp_header hdr = {0};

        testrun(ov_format_udp_get_header(udp_fmt, &hdr));

        testrun(INT_HEADER_LENGTH + payload.length == hdr.length_octets);

        print_header(stderr, hdr);

        testrun_log("Read payload octets: %zu", payload.length);

        payload = ov_format_payload_read_chunk_nocopy(udp_fmt, 0);
    };

    udp_fmt = ov_format_close(udp_fmt);

    testrun(0 == udp_fmt);

    /*************************************************************************
                                    Cleanup
     ************************************************************************/

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_udp_get_header(void) {

    /* Tested in test_impl_next_chunk */

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* IPv4 10.0.0.1 > 10.0.0.2, UDP 1 > 2 "hi!" with its checksum 0x6269 */
static uint8_t ipv4_udp[20 + 8 + 3] = {
    0x45, 0, 0, 31, 0, 0, 0, 0, 64, 17, 0,    0,    10,  0,   0,  1,
    10,   0, 0, 2,  0, 1, 0, 2, 0,  11, 0x62, 0x69, 'h', 'i', '!'};

/* IPv6 ::1 > ::2, UDP 1 > 2 "hi!" with its checksum 0x7669 */
static uint8_t ipv6_udp[40 + 8 + 3] = {
    0x60, 0, 0, 0, 0, 11, 17, 64, 0, 0, 0, 0,  0,    0,    0,   0,   0,
    0,    0, 0, 0, 0, 0,  1,  0,  0, 0, 0, 0,  0,    0,    0,   0,   0,
    0,    0, 0, 0, 0, 2,  0,  1,  0, 2, 0, 11, 0x76, 0x69, 'h', 'i', '!'};

/*----------------------------------------------------------------------------*/

static ov_format *udp_over(char const *ip_type, uint8_t *packet,
                           size_t length) {

    ov_format *ip = ov_format_as(ov_format_from_memory(packet, length, OV_READ),
                                 ip_type, 0, 0);

    if (0 == ip)
        return 0;

    ov_format *udp = ov_format_as(ip, "udp", 0, 0);

    if (0 == udp)
        ov_format_close(ip);

    return udp;
}

/*----------------------------------------------------------------------------*/

static int check_udp_over_other_protocols(void) {

    testrun(ov_format_registry_register_default(0));

    /* TCP (protocol 6) with octets 4-5 equal to its length: taken for UDP */

    uint8_t tcp[sizeof(ipv4_udp)] = {0};
    memcpy(tcp, ipv4_udp, sizeof(tcp));
    tcp[9] = 6;

    ov_format *udp = udp_over("ipv4", tcp, sizeof(tcp));
    testrun(0 != udp);

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(0 == payload.start);

    ov_format_udp_header hdr = {0};
    testrun(!ov_format_udp_get_header(udp, &hdr));

    udp = ov_format_close(udp);

    udp = udp_over("ipv4", ipv4_udp, sizeof(ipv4_udp));
    testrun(0 != udp);

    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);
    testrun(ov_format_udp_get_header(udp, &hdr));
    testrun(2 == hdr.destination_port);

    udp = ov_format_close(udp);

    /* A capture of TSO: IPv4 total length 0, the frame is padded. The
     * padding is not taken for UDP, the datagram is read. */

    uint8_t tso[sizeof(ipv4_udp) + 6] = {0};
    memcpy(tso, ipv4_udp, sizeof(ipv4_udp));
    tso[2] = 0;
    tso[3] = 0;

    for (size_t padding = 0; padding <= 6; padding += 6) {

        udp = udp_over("ipv4", tso, sizeof(ipv4_udp) + padding);
        testrun(0 != udp);
        payload = ov_format_payload_read_chunk_nocopy(udp, 0);
        testrun(3 == payload.length);
        testrun(0 == memcmp("hi!", payload.start, 3));
        testrun(ov_format_udp_get_header(udp, &hdr));
        testrun(11 == hdr.length_octets);
        udp = ov_format_close(udp);
    }

    // UDP length: one more than there is, less than its header
    uint8_t const lengths[] = {12, 7};
    for (size_t i = 0; i < sizeof(lengths); ++i) {
        tso[25] = lengths[i];
        udp = udp_over("ipv4", tso, sizeof(ipv4_udp));
        testrun(0 != udp);
        testrun(0 == ov_format_payload_read_chunk_nocopy(udp, 0).start);
        udp = ov_format_close(udp);
    }
    tso[25] = 11;

    /* IPv6: next header 6 */

    uint8_t tcp6[sizeof(ipv6_udp)] = {0};
    memcpy(tcp6, ipv6_udp, sizeof(tcp6));
    tcp6[6] = 6;

    udp = udp_over("ipv6", tcp6, sizeof(tcp6));
    testrun(0 != udp);

    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(0 == payload.start);

    udp = ov_format_close(udp);

    udp = udp_over("ipv6", ipv6_udp, sizeof(ipv6_udp));
    testrun(0 != udp);

    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);

    udp = ov_format_close(udp);

    /* Over the ethernet dispatcher */

    uint8_t frame[14 + sizeof(ipv4_udp)] = {1, 2, 3,  4,  5,  6,    7,
                                            8, 9, 10, 11, 12, 0x08, 0x00};

    memcpy(frame + 14, tcp, sizeof(tcp));

    ov_format_option_ethernet no_crc = {.crc_present = false};

    ov_format *dispatcher =
        ov_format_as(ov_format_from_memory(frame, sizeof(frame), OV_READ),
                     OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING, &no_crc, 0);
    testrun(0 != dispatcher);

    udp = ov_format_as(dispatcher, "udp", 0, 0);
    testrun(0 != udp);

    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(0 == payload.start);

    udp = ov_format_close(udp);

    memcpy(frame + 14, ipv4_udp, sizeof(ipv4_udp));

    dispatcher =
        ov_format_as(ov_format_from_memory(frame, sizeof(frame), OV_READ),
                     OV_FORMAT_ETHERNET_DISPATCHER_TYPE_STRING, &no_crc, 0);
    udp = ov_format_as(dispatcher, "udp", 0, 0);
    testrun(0 != udp);

    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);
    testrun(ov_format_udp_checksum_valid(udp));

    udp = ov_format_close(udp);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_checksum(void) {

    testrun(ov_format_registry_register_default(0));

    testrun(!ov_format_udp_checksum_valid(0));

    uint8_t packet[sizeof(ipv6_udp)] = {0};

    /* IPv4 */

    memcpy(packet, ipv4_udp, sizeof(ipv4_udp));

    ov_format *udp = udp_over("ipv4", packet, sizeof(ipv4_udp));
    testrun(0 != udp);

    // nothing read yet
    testrun(!ov_format_udp_checksum_valid(udp));

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);
    testrun(ov_format_udp_checksum_valid(udp));

    udp = ov_format_close(udp);

    // a wrong one is read anyway (offload)
    packet[20 + 7] ^= 1;

    udp = udp_over("ipv4", packet, sizeof(ipv4_udp));
    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);
    testrun(!ov_format_udp_checksum_valid(udp));

    udp = ov_format_close(udp);

    // the buffer is changed, replaced and freed: it was read for the checksum
    uint8_t *gone = malloc(sizeof(ipv4_udp));
    testrun(gone);
    memcpy(gone, ipv4_udp, sizeof(ipv4_udp));
    ov_format *buffered = ov_format_buffered(gone, sizeof(ipv4_udp));
    udp = ov_format_as(ov_format_as(buffered, "ipv4", 0, 0), "udp", 0, 0);
    testrun(0 != udp);
    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);
    testrun(ov_format_buffered_update(buffered, packet, sizeof(ipv4_udp)));
    memset(gone, 0, sizeof(ipv4_udp));
    free(gone);
    testrun(ov_format_udp_checksum_valid(udp));

    // ... and the wrong one of the next datagram
    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);
    testrun(!ov_format_udp_checksum_valid(udp));
    udp = ov_format_close(udp);

    // another address is another pseudo header
    packet[20 + 7] ^= 1;
    packet[15] = 3;

    udp = udp_over("ipv4", packet, sizeof(ipv4_udp));
    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);
    testrun(!ov_format_udp_checksum_valid(udp));

    udp = ov_format_close(udp);

    // 0 is "none" over IPv4
    packet[20 + 6] = 0;
    packet[20 + 7] = 0;

    udp = udp_over("ipv4", packet, sizeof(ipv4_udp));
    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);
    testrun(ov_format_udp_checksum_valid(udp));

    udp = ov_format_close(udp);

    /* IPv6 */

    memcpy(packet, ipv6_udp, sizeof(ipv6_udp));

    udp = udp_over("ipv6", packet, sizeof(ipv6_udp));
    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);
    testrun(ov_format_udp_checksum_valid(udp));

    udp = ov_format_close(udp);

    packet[40 + 3 + 8 - 1] = '?';

    udp = udp_over("ipv6", packet, sizeof(ipv6_udp));
    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);
    testrun(!ov_format_udp_checksum_valid(udp));

    udp = ov_format_close(udp);

    // 0 is no checksum over IPv6
    packet[40 + 6] = 0;
    packet[40 + 7] = 0;

    udp = udp_over("ipv6", packet, sizeof(ipv6_udp));
    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);
    testrun(!ov_format_udp_checksum_valid(udp));

    udp = ov_format_close(udp);

    /* No IP below: nothing to check against */

    udp = ov_format_as(ov_format_from_memory(ipv4_udp + 20, 11, OV_READ), "udp",
                       0, 0);
    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(3 == payload.length);
    testrun(!ov_format_udp_checksum_valid(udp));

    udp = ov_format_close(udp);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_state_after_failed_read(void) {

    testrun(ov_format_udp_install(0));

    uint8_t wrong_length[8] = {0, 1, 0, 2, 0, 9, 0, 0};

    ov_format *buffered = ov_format_buffered(ref_udp_frame_payload,
                                             sizeof(ref_udp_frame_payload));
    ov_format *udp = ov_format_as(buffered, "udp", 0, 0);
    testrun(0 != udp);

    ov_format_udp_header hdr = {0};

    // nothing read yet
    testrun(!ov_format_udp_get_header(udp, &hdr));

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(ref_payload_length == payload.length);
    testrun(ov_format_udp_get_header(udp, &hdr));
    testrun(0x0807 == hdr.destination_port);

    /* The header of the datagram before is not handed out after a
     * datagram which could not be read */

    testrun(ov_format_buffered_update(buffered, wrong_length,
                                      sizeof(wrong_length)));

    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(0 == payload.start);

    hdr = (ov_format_udp_header){0};
    testrun(!ov_format_udp_get_header(udp, &hdr));
    testrun(0 == hdr.destination_port);

    udp = ov_format_close(udp);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_format_udp", check_udp_over_other_protocols, check_checksum,
            check_state_after_failed_read, test_ov_format_udp_install,
            test_impl_next_chunk, test_ov_format_udp_get_header);

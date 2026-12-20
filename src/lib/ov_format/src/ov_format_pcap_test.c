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

#include "ov_format_pcap.c"

#include "../include/ov_format_linux_sll.h"

#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

char const *TEST_PCAP_FILE = "resources/pcap/test_ipv4_tcp.pcap";

/*----------------------------------------------------------------------------*/

static int test_ov_format_pcap_install(void) {

    testrun(ov_format_pcap_install(0));

    TODO("Test whether we can acutally create a 'pcap' format");

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_impl_next_chunk(void) {

    char *test_pcap_file_path = ov_test_get_resource_path(TEST_PCAP_FILE);
    testrun(0 != test_pcap_file_path);

    ov_format *fmt = ov_format_open(test_pcap_file_path, OV_READ);
    testrun(0 != fmt);

    ov_format_pcap_install(0);

    ov_format *pcap_fmt = ov_format_as(fmt, "pcap", 0, 0);
    fmt = 0;

    ov_buffer *buffer = ov_format_payload_read_chunk(pcap_fmt, 0);

    /* Expect at least  1 packet */
    testrun(0 != buffer);

    while (0 != buffer) {

        ov_format_pcap_packet_header phdr = {0};

        testrun(ov_format_pcap_get_current_packet_header(pcap_fmt, &phdr));

        ov_log_info("packet length acc. to packet header: %" PRIu32 ", got "
                    "%zu\n",
                    phdr.length_stored_bytes, buffer->length);

        testrun(phdr.length_stored_bytes == buffer->length);

        buffer = ov_buffer_free(buffer);
        testrun(0 == buffer);

        buffer = ov_format_payload_read_chunk(pcap_fmt, 0);
    };

    testrun(0 == buffer);

    /*************************************************************************
                                    Cleanup
     ************************************************************************/

    pcap_fmt = ov_format_close(pcap_fmt);
    testrun(0 == pcap_fmt);

    free(test_pcap_file_path);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_pcap_get_global_header(void) {

    char *test_pcap_file_path = ov_test_get_resource_path(TEST_PCAP_FILE);
    testrun(0 != test_pcap_file_path);

    ov_format *fmt = ov_format_open(test_pcap_file_path, OV_READ);
    testrun(0 != fmt);

    ov_format_pcap_global_header ghdr = {0};

    testrun(!ov_format_pcap_get_global_header(fmt, &ghdr));

    ov_format_pcap_install(0);

    ov_format *pcap_fmt = ov_format_as(fmt, "pcap", 0, 0);
    fmt = 0;

    testrun(!ov_format_pcap_get_global_header(pcap_fmt, 0));
    testrun(ov_format_pcap_get_global_header(pcap_fmt, &ghdr));

    pcap_fmt = ov_format_close(pcap_fmt);
    testrun(0 == pcap_fmt);

    free(test_pcap_file_path);

    ov_format_registry_clear(0);

    ov_format_pcap_print_global_header(stderr, &ghdr);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_format_pcap_get_current_packet_header(void) {

    testrun(!ov_format_pcap_get_current_packet_header(0, 0));

    ov_format_pcap_packet_header phdr = {0};

    testrun(!ov_format_pcap_get_current_packet_header(0, &phdr));

    testrun(0 == phdr.timestamp_secs);
    testrun(0 == phdr.timestamp_usecs);
    testrun(0 == phdr.length_origin_bytes);
    testrun(0 == phdr.length_stored_bytes);

    char *test_pcap_file_path = ov_test_get_resource_path(TEST_PCAP_FILE);
    testrun(0 != test_pcap_file_path);

    ov_format_pcap_install(0);

    ov_format *fmt = ov_format_open(test_pcap_file_path, OV_READ);
    testrun(0 != fmt);

    testrun(!ov_format_pcap_get_current_packet_header(fmt, &phdr));

    testrun(0 == phdr.timestamp_secs);
    testrun(0 == phdr.timestamp_usecs);
    testrun(0 == phdr.length_origin_bytes);
    testrun(0 == phdr.length_stored_bytes);

    ov_format *pcap_fmt = ov_format_as(fmt, "pcap", 0, 0);
    fmt = 0;

    testrun(!ov_format_pcap_get_current_packet_header(pcap_fmt, 0));

    testrun(0 == phdr.timestamp_secs);
    testrun(0 == phdr.timestamp_usecs);
    testrun(0 == phdr.length_origin_bytes);
    testrun(0 == phdr.length_stored_bytes);

    // nothing read yet: no packet, no header
    testrun(!ov_format_pcap_get_current_packet_header(pcap_fmt, &phdr));

    testrun(0 == phdr.timestamp_secs);
    testrun(0 == phdr.timestamp_usecs);
    testrun(0 == phdr.length_origin_bytes);
    testrun(0 == phdr.length_stored_bytes);

    ov_buffer *chunk = ov_format_payload_read_chunk(pcap_fmt, 1);
    testrun(0 != chunk);

    testrun(ov_format_pcap_get_current_packet_header(pcap_fmt, &phdr));

    testrun(0 != phdr.length_origin_bytes);
    testrun(chunk->length == phdr.length_stored_bytes);

    chunk = ov_buffer_free(chunk);
    testrun(0 == chunk);

    pcap_fmt = ov_format_close(pcap_fmt);
    testrun(0 == pcap_fmt);

    free(test_pcap_file_path);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_packet_lengths(void) {

    testrun(ov_format_pcap_install(0));

    /* Global header, a packet without content, a packet of 8 octets. To
     * read 0 octets is to read all there is: the first packet is skipped,
     * it is not the remainder of the file, the header of the second one
     * included. */

    uint8_t file[24 + 16 + 16 + 8] = {0xd4, 0xc3, 0xb2, 0xa1, 2, 0, 4, 0,
                                      0,    0,    0,    0,    0, 0, 0, 0,
                                      0xff, 0xff, 0,    0,    1, 0, 0, 0};

    file[24 + 16 + 8] = 8;
    file[24 + 16 + 12] = 8;
    memcpy(file + 24 + 16 + 16, "12345678", 8);

    ov_format *mem = ov_format_from_memory(file, sizeof(file), OV_READ);
    ov_format *pcap = ov_format_as(mem, "pcap", 0, 0);
    testrun(0 != pcap);

    ov_buffer packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(8 == packet.length);
    testrun(0 == memcmp(packet.start, "12345678", 8));

    ov_format_pcap_packet_header hdr = {0};
    testrun(ov_format_pcap_get_current_packet_header(pcap, &hdr));
    testrun(8 == hdr.length_stored_bytes);

    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(0 == packet.start);

    pcap = ov_format_close(pcap);

    /* The file ends within a packet: what is there is no packet */

    mem = ov_format_from_memory(file, sizeof(file) - 3, OV_READ);
    pcap = ov_format_as(mem, "pcap", 0, 0);
    testrun(0 != pcap);

    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(0 == packet.start);
    testrun(0 == packet.length);

    pcap = ov_format_close(pcap);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t write_global_header(uint8_t *out, uint32_t magic,
                                  uint16_t version_major,
                                  uint16_t version_minor, uint32_t snaplen,
                                  uint32_t link_type) {

    // in host byte order: not swapped
    memcpy(out, &magic, 4);
    memcpy(out + 4, &version_major, 2);
    memcpy(out + 6, &version_minor, 2);
    memset(out + 8, 0, 8);
    memcpy(out + 16, &snaplen, 4);
    memcpy(out + 20, &link_type, 4);

    return 24;
}

/*----------------------------------------------------------------------------*/

/* data_len octets of data (stored might be swapped) */
static size_t write_record_data(uint8_t *out, uint32_t secs, uint32_t fraction,
                                uint32_t stored, uint32_t orig,
                                uint8_t const *data, size_t data_len) {

    memcpy(out, &secs, 4);
    memcpy(out + 4, &fraction, 4);
    memcpy(out + 8, &stored, 4);
    memcpy(out + 12, &orig, 4);

    if (0 != data) {
        memcpy(out + 16, data, data_len);
    }

    return 16 + data_len;
}

/*----------------------------------------------------------------------------*/

static size_t write_record(uint8_t *out, uint32_t secs, uint32_t fraction,
                           uint32_t stored, uint32_t orig,
                           uint8_t const *data) {

    return write_record_data(out, secs, fraction, stored, orig, data, stored);
}

/*----------------------------------------------------------------------------*/

static int check_timestamps_and_versions(void) {

    testrun(ov_format_pcap_install(0));

    uint8_t file[24 + 16 + 4] = {0};

    /* Nanoseconds: not taken for microseconds */

    size_t len = write_global_header(file, 0xa1b23c4d, 2, 4, 0xffff, 1);
    len += write_record(file + len, 7, 123456789, 4, 4, (uint8_t *)"abcd");

    ov_format *pcap = ov_format_as(
        ov_format_from_memory(file, sizeof(file), OV_READ), "pcap", 0, 0);
    testrun(0 != pcap);

    ov_format_pcap_global_header global = {0};
    testrun(ov_format_pcap_get_global_header(pcap, &global));
    testrun(global.nanoseconds);
    testrun(!global.bytes_swapped);

    ov_buffer packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(4 == packet.length);

    ov_format_pcap_packet_header hdr = {0};
    testrun(ov_format_pcap_get_current_packet_header(pcap, &hdr));
    testrun(7 == hdr.timestamp_secs);
    testrun(123456 == hdr.timestamp_usecs);
    testrun(123456789 == hdr.timestamp_nsecs);

    pcap = ov_format_close(pcap);

    /* Microseconds, swapped */

    len = write_global_header(file, 0xd4c3b2a1, 0x0200, 0x0400, 0xffff0000,
                              0x01000000);
    len += write_record_data(file + len, 0x07000000, 0x40e20100, 0x04000000,
                             0x04000000, (uint8_t *)"abcd", 4);

    pcap = ov_format_as(ov_format_from_memory(file, sizeof(file), OV_READ),
                        "pcap", 0, 0);
    testrun(0 != pcap);

    testrun(ov_format_pcap_get_global_header(pcap, &global));
    testrun(!global.nanoseconds);
    testrun(global.bytes_swapped);
    testrun(1 == global.data_link_type);

    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(4 == packet.length);

    testrun(ov_format_pcap_get_current_packet_header(pcap, &hdr));
    testrun(7 == hdr.timestamp_secs);
    testrun(123456 == hdr.timestamp_usecs);
    testrun(123456000 == hdr.timestamp_nsecs);

    pcap = ov_format_close(pcap);

    /* Other versions than 2.0 - 2.4 are other formats */

    uint16_t versions[][2] = {{1, 0}, {3, 0}, {2, 5}, {0, 4}};

    for (size_t i = 0; i < sizeof(versions) / sizeof(versions[0]); ++i) {

        write_global_header(file, 0xa1b2c3d4, versions[i][0], versions[i][1],
                            0xffff, 1);

        ov_format *mem = ov_format_from_memory(file, sizeof(file), OV_READ);
        testrun(0 == ov_format_as(mem, "pcap", 0, 0));
        mem = ov_format_close(mem);
    }

    write_global_header(file, 0xa1b2c3d4, 2, 0, 0xffff, 1);

    pcap = ov_format_as(ov_format_from_memory(file, sizeof(file), OV_READ),
                        "pcap", 0, 0);
    testrun(0 != pcap);
    pcap = ov_format_close(pcap);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_record_lengths(void) {

    testrun(ov_format_pcap_install(0));

    uint8_t file[24 + 3 * (16 + 8)] = {0};

    /* More stored than snaplen, more stored than the packet had, a valid
     * one. The invalid ones are refused, the one behind is read. */

    size_t len = write_global_header(file, 0xa1b2c3d4, 2, 4, 6, 1);
    len += write_record(file + len, 1, 0, 8, 8, (uint8_t *)"11111111");
    len += write_record(file + len, 2, 0, 6, 5, (uint8_t *)"222222");
    len += write_record(file + len, 3, 0, 6, 100, (uint8_t *)"333333");

    ov_format *pcap =
        ov_format_as(ov_format_from_memory(file, len, OV_READ), "pcap", 0, 0);
    testrun(0 != pcap);

    ov_format_pcap_packet_header hdr = {0};

    ov_buffer packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(0 == packet.start);
    testrun(!ov_format_pcap_get_current_packet_header(pcap, &hdr));

    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(0 == packet.start);
    testrun(!ov_format_pcap_get_current_packet_header(pcap, &hdr));

    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(6 == packet.length);
    testrun(0 == memcmp("333333", packet.start, 6));
    testrun(ov_format_pcap_get_current_packet_header(pcap, &hdr));
    testrun(3 == hdr.timestamp_secs);

    // the end: the header of the packet before is gone
    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(0 == packet.start);
    testrun(!ov_format_pcap_get_current_packet_header(pcap, &hdr));

    pcap = ov_format_close(pcap);

    /* snaplen 0 is no limit */

    len = write_global_header(file, 0xa1b2c3d4, 2, 4, 0, 1);
    len += write_record(file + len, 1, 0, 8, 8, (uint8_t *)"11111111");

    pcap =
        ov_format_as(ov_format_from_memory(file, len, OV_READ), "pcap", 0, 0);
    testrun(0 != pcap);

    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(8 == packet.length);

    pcap = ov_format_close(pcap);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_end_of_file(void) {

    testrun(ov_format_pcap_install(0));

    uint8_t file[24 + 3 * (16 + 8)] = {0};

    /* The end of the file is no error like a corrupt record, neither for
     * the log nor for whoever reads. */

    size_t len = write_global_header(file, 0xa1b2c3d4, 2, 4, 0, 1);
    len += write_record(file + len, 1, 0, 8, 8, (uint8_t *)"11111111");
    len += write_record(file + len, 2, 0, 6, 5, (uint8_t *)"222222");
    len += write_record(file + len, 3, 0, 8, 8, (uint8_t *)"33333333");

    ov_format *pcap =
        ov_format_as(ov_format_from_memory(file, len, OV_READ), "pcap", 0, 0);
    testrun(0 != pcap);

    testrun(!ov_format_pcap_end_reached(0));
    testrun(!ov_format_pcap_end_reached(pcap));

    ov_buffer packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(8 == packet.length);
    testrun(!ov_format_pcap_end_reached(pcap));

    // a corrupt record: no packet, but not the end
    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(0 == packet.start);
    testrun(!ov_format_pcap_end_reached(pcap));

    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(8 == packet.length);
    testrun(!ov_format_pcap_end_reached(pcap));

    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(0 == packet.start);
    testrun(ov_format_pcap_end_reached(pcap));

    // and it stays the end
    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(0 == packet.start);
    testrun(ov_format_pcap_end_reached(pcap));

    pcap = ov_format_close(pcap);

    /* A file which ends within a record header (1 octet of it, 15, all of
     * it without content) or within the content is not at its end. */

    size_t one = 24 + 16 + 8;
    size_t cuts[] = {one + 1, one + 15, one + 16, one + 16 + 7};

    for (size_t i = 0; i < sizeof(cuts) / sizeof(cuts[0]); ++i) {

        pcap = ov_format_as(ov_format_from_memory(file, cuts[i], OV_READ),
                            "pcap", 0, 0);
        testrun(0 != pcap);

        packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
        testrun(8 == packet.length);

        packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
        testrun(0 == packet.start);
        testrun(!ov_format_pcap_end_reached(pcap));

        pcap = ov_format_close(pcap);
    }

    // a file of records without content only: the end, not an error
    len = write_global_header(file, 0xa1b2c3d4, 2, 4, 0, 1);
    len += write_record(file + len, 1, 0, 0, 0, (uint8_t *)"");

    pcap =
        ov_format_as(ov_format_from_memory(file, len, OV_READ), "pcap", 0, 0);
    testrun(0 != pcap);

    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(0 == packet.start);
    testrun(ov_format_pcap_end_reached(pcap));

    pcap = ov_format_close(pcap);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_record_bad_timestamp(void) {

    testrun(ov_format_pcap_install(0));

    /* A fraction of a second out of range: the record is refused. Its
     * content is skipped, not read as the header of the next record. */

    uint8_t file[24 + 3 * (16 + 20)] = {0};

    uint8_t content[20] = {0};
    memset(content, 0x01, sizeof(content));

    size_t len = write_global_header(file, 0xa1b2c3d4, 2, 4, 0xffff, 1);
    len += write_record(file + len, 1, 1000000, 20, 20, content);
    len += write_record(file + len, 2, 999999, 6, 6, (uint8_t *)"222222");
    // without content, and refused
    len += write_record(file + len, 3, 1000000, 0, 0, 0);
    len += write_record(file + len, 4, 5, 6, 6, (uint8_t *)"444444");

    ov_format *pcap =
        ov_format_as(ov_format_from_memory(file, len, OV_READ), "pcap", 0, 0);
    testrun(0 != pcap);

    ov_format_pcap_packet_header hdr = {0};

    ov_buffer packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(0 == packet.start);
    testrun(!ov_format_pcap_get_current_packet_header(pcap, &hdr));

    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(6 == packet.length);
    testrun(0 == memcmp("222222", packet.start, 6));
    testrun(ov_format_pcap_get_current_packet_header(pcap, &hdr));
    testrun(2 == hdr.timestamp_secs);
    testrun(999999 == hdr.timestamp_usecs);

    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(0 == packet.start);

    packet = ov_format_payload_read_chunk_nocopy(pcap, 0);
    testrun(6 == packet.length);
    testrun(0 == memcmp("444444", packet.start, 6));
    testrun(ov_format_pcap_get_current_packet_header(pcap, &hdr));
    testrun(4 == hdr.timestamp_secs);

    pcap = ov_format_close(pcap);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_read_only(void) {

    testrun(ov_format_pcap_install(0));

    /* Read only: refused for writing, no header is read from the file to
     * be written */

    ov_format *mem = ov_format_from_memory(0, 100, OV_WRITE);
    testrun(0 != mem);

    testrun(0 == ov_format_as(mem, "pcap", 0, 0));

    mem = ov_format_close(mem);

    uint8_t file[24] = {0};
    write_global_header(file, 0xa1b2c3d4, 2, 4, 0xffff, 1);

    ov_format *pcap = ov_format_as(
        ov_format_from_memory(file, sizeof(file), OV_READ), "pcap", 0, 0);
    testrun(0 != pcap);

    ov_buffer chunk = {.start = file, .length = 4};
    testrun(0 > ov_format_payload_write_chunk(pcap, &chunk));

    pcap = ov_format_close(pcap);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_network_layer_linux_sll(void) {

    testrun(ov_format_registry_register_default(0));

    /* SLL frames of IPv4 and IPv6, each with UDP: the network layer of SLL
     * is the one the frame names, not always ipv4 */

    uint8_t ipv4[16 + 20 + 8 + 2] = {
        0, 0, 0, 1, 0, 6, 1, 2, 3, 4, 5, 6, 0, 0, 0x08, 0x00,
        // IPv4
        0x45, 0, 0, 30, 0, 0, 0, 0, 64, 17, 0, 0, 10, 0, 0, 1, 10, 0, 0, 2,
        // UDP
        0, 1, 0, 2, 0, 10, 0, 0, 'v', '4'};

    uint8_t ipv6[16 + 40 + 8 + 2] = {
        0, 0, 0, 1, 0, 6, 1, 2, 3, 4, 5, 6, 0, 0, 0x86, 0xdd,
        // IPv6
        0x60, 0, 0, 0, 0, 10, 17, 64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2,
        // UDP
        0, 1, 0, 2, 0, 10, 0, 0, 'v', '6'};

    uint8_t file[24 + 16 + sizeof(ipv4) + 16 + sizeof(ipv6)] = {0};

    size_t len = write_global_header(file, 0xa1b2c3d4, 2, 4, 0xffff,
                                     OV_FORMAT_PCAP_LINKTYPE_LINUX_SLL);
    len += write_record(file + len, 1, 0, sizeof(ipv4), sizeof(ipv4), ipv4);
    len += write_record(file + len, 2, 0, sizeof(ipv6), sizeof(ipv6), ipv6);

    ov_format *pcap =
        ov_format_as(ov_format_from_memory(file, len, OV_READ), "pcap", 0, 0);
    testrun(0 != pcap);

    ov_format *network = ov_format_pcap_create_network_layer_format(pcap);
    testrun(0 != network);

    ov_format *udp = ov_format_as(network, "udp", 0, 0);
    testrun(0 != udp);

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(2 == payload.length);
    testrun(0 == memcmp("v4", payload.start, 2));
    testrun(0 != ov_format_get(udp, "ipv4"));
    testrun(0 != ov_format_get(udp, "linux_sll"));

    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(2 == payload.length);
    testrun(0 == memcmp("v6", payload.start, 2));
    testrun(0 != ov_format_get(udp, "ipv6"));

    ov_format_linux_sll_header sll = {0};
    testrun(
        ov_format_linux_sll_get_header(ov_format_get(udp, "linux_sll"), &sll));
    testrun(0x86dd == sll.protocol_type);

    udp = ov_format_close(udp);

    /* SLL2: protocol type first, 20 octets */

    uint8_t sll2[20 + 40 + 8 + 2] = {0x86, 0xdd, 0, 0, 0, 0, 0, 3, 0, 1,
                                     0,    6,    1, 2, 3, 4, 5, 6, 0, 0};

    memcpy(sll2 + 20, ipv6 + 16, sizeof(ipv6) - 16);

    len = write_global_header(file, 0xa1b2c3d4, 2, 4, 0xffff,
                              OV_FORMAT_PCAP_LINKTYPE_LINUX_SLL2);
    len += write_record(file + len, 1, 0, sizeof(sll2), sizeof(sll2), sll2);

    pcap =
        ov_format_as(ov_format_from_memory(file, len, OV_READ), "pcap", 0, 0);
    testrun(0 != pcap);

    network = ov_format_pcap_create_network_layer_format(pcap);
    testrun(0 != network);

    udp = ov_format_as(network, "udp", 0, 0);
    testrun(0 != udp);

    payload = ov_format_payload_read_chunk_nocopy(udp, 0);
    testrun(2 == payload.length);
    testrun(0 == memcmp("v6", payload.start, 2));

    testrun(
        ov_format_linux_sll_get_header(ov_format_get(udp, "linux_sll"), &sll));
    testrun(0x86dd == sll.protocol_type);
    testrun(3 == sll.interface_index);
    testrun(6 == sll.link_layer_address_length);

    udp = ov_format_close(udp);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_format_pcap", check_end_of_file, check_packet_lengths,
            check_timestamps_and_versions, check_record_lengths,
            check_record_bad_timestamp,
            check_read_only, check_network_layer_linux_sll,
            test_ov_format_pcap_install, test_impl_next_chunk,
            test_ov_format_pcap_get_global_header,
            test_ov_format_pcap_get_current_packet_header);

/*----------------------------------------------------------------------------*/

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
        @file           fuzz_frame.c

        One frame, without a pcap file around it. The first octet of the
        input selects the layers:

            0   ethernet (with CRC), then as far as the frame goes
            1   ethernet/IP dispatcher (no CRC) - UDP - RTP
            2   linux SLL - IPv4 - UDP - RTP
            3   IPv4 - UDP - RTP
            4   IPv6 - UDP - RTP
            5   UDP - RTP
            6   RTP

        Whatever is handed out as payload lies within the frame.

        ------------------------------------------------------------------------
*/
#include "fuzz_format.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_format_setup();

    if (2 > size)
        return 0;

    uint8_t layers = data[0] % 7;

    size -= 1;
    uint8_t *input = fuzz_copy(data + 1, size);

    ov_format_option_ethernet no_crc = {.crc_present = false};

    ov_format *top = ov_format_from_memory(input, size, OV_READ);
    FUZZ_CHECK(0 != top);

    ov_format *ethernet = 0;

    switch (layers) {

    case 0:
        top = fuzz_wrap(top, "ethernet", 0);
        ethernet = top;
        break;

    case 1:
        top = fuzz_wrap(top, "ethernet_ip", &no_crc);
        top = fuzz_wrap(top, "udp", 0);
        break;

    case 2:
        top = fuzz_wrap(top, "linux_sll", 0);
        top = fuzz_wrap(top, "ipv4", 0);
        top = fuzz_wrap(top, "udp", 0);
        break;

    case 3:
        top = fuzz_wrap(top, "ipv4", 0);
        top = fuzz_wrap(top, "udp", 0);
        break;

    case 4:
        top = fuzz_wrap(top, "ipv6", 0);
        top = fuzz_wrap(top, "udp", 0);
        break;

    case 5:
        top = fuzz_wrap(top, "udp", 0);
        break;

    default:
        break;
    }

    if (0 != layers)
        top = fuzz_wrap(top, "rtp", 0);

    FUZZ_CHECK(0 != top);

    volatile uint32_t used = 0;

    ov_buffer payload = ov_format_payload_read_chunk_nocopy(top, 0);

    fuzz_check_within(payload, input, size);
    used += fuzz_consume(payload);

    if (0 != ethernet) {

        /* The header is there if the frame could be read: payload or not */

        ov_format_ethernet_header header = {0};
        bool have_header = ov_format_ethernet_get_header(ethernet, &header);

        if (0 != payload.start) {
            FUZZ_CHECK(have_header);
        }

        used += ov_format_ethernet_get_crc32(ethernet);

        // the CRC is behind the payload, within the frame
        if (have_header) {
            FUZZ_CHECK(4 <= size);
            used += ov_format_ethernet_calculate_crc32(ethernet);
        }

        char mac[3 * OV_FORMAT_ETHERNET_MAC_LEN_OCTETS] = {0};
        FUZZ_CHECK(mac == ov_format_ethernet_mac_to_string(header.src_mac, mac,
                                                           sizeof(mac)));
    }

    // the same once more: nothing is left of one frame
    payload = ov_format_payload_read_chunk_nocopy(top, 0);
    FUZZ_CHECK(0 == payload.start);

    (void)used;

    ov_format_close(top);
    free(input);

    return 0;
}

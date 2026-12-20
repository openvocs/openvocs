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
        @file           fuzz_pcap.c

        A pcap file, read as the pcap analyser reads it: pcap, the link
        layer its header names (ethernet or linux SLL), IP, UDP, RTP.

        Whatever is handed out as payload of a packet lies within the file,
        and all of it is readable. All headers can be asked for at any time.

        ------------------------------------------------------------------------
*/
#include "fuzz_format.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_format_setup();

    if (0 == size)
        return 0;

    uint8_t *input = fuzz_copy(data, size);

    ov_format *pcap =
        fuzz_wrap(ov_format_from_memory(input, size, OV_READ), "pcap", 0);

    ov_format *top = pcap;

    if (0 != pcap) {

        ov_format_pcap_global_header global = {0};
        FUZZ_CHECK(ov_format_pcap_get_global_header(pcap, &global));

        ov_format *network = ov_format_pcap_create_network_layer_format(pcap);

        if (0 != network) {

            top = network;

            ov_format *udp = ov_format_as(network, "udp", 0, 0);
            FUZZ_CHECK(0 != udp);

            ov_format *rtp = ov_format_as(udp, "rtp", 0, 0);
            FUZZ_CHECK(0 != rtp);

            top = rtp;

            volatile uint32_t used = 0;

            /* A packet which is refused is "no chunk", as the end of the
             * file is. The next read is the next packet. Each packet takes
             * 16 octets of the file at least. */

            for (size_t i = 0; i <= size / 16; i++) {

                ov_buffer payload = ov_format_payload_read_chunk_nocopy(rtp, 0);

                fuzz_check_within(payload, input, size);
                used += fuzz_consume(payload);

                ov_format_pcap_packet_header packet = {0};
                ov_format_udp_header udp_header = {0};
                ov_format_rtp_header rtp_header = {0};
                ov_format_rtp_contributing_sources csrcs = {0};
                ov_format_rtp_extension_header extension = {0};
                ov_format_ipv4_header ipv4_header = {0};
                ov_format_ipv6_header ipv6_header = {0};

                ov_format_pcap_get_current_packet_header(pcap, &packet);
                ov_format_udp_get_header(udp, &udp_header);
                ov_format_rtp_get_header(rtp, &rtp_header);
                ov_format_rtp_get_contributing_sources(rtp, &csrcs);

                ov_format const *ip = ov_format_get(rtp, "ipv4");

                if (0 != ip)
                    ov_format_ipv4_get_header(ip, &ipv4_header);

                ip = ov_format_get(rtp, "ipv6");

                if (0 != ip)
                    ov_format_ipv6_get_header(ip, &ipv6_header);

                /* A frame which could not be read leaves nothing of
                 * itself or the frame before */

                if (0 == payload.start) {

                    if (!ov_format_rtp_get_header(rtp, &rtp_header)) {
                        FUZZ_CHECK(!ov_format_rtp_get_extension_header(
                            rtp, &extension));
                    }

                    continue;
                }

                FUZZ_CHECK(ov_format_rtp_get_header(rtp, &rtp_header));
                FUZZ_CHECK(ov_format_udp_get_header(udp, &udp_header));
                FUZZ_CHECK(
                    ov_format_pcap_get_current_packet_header(pcap, &packet));

                // all of RTP, not RTCP
                FUZZ_CHECK(2 == rtp_header.version);
                FUZZ_CHECK(!(rtp_header.marker &&
                             (64 <= rtp_header.payload_type) &&
                             (95 >= rtp_header.payload_type)));

                FUZZ_CHECK(packet.length_stored_bytes <=
                           packet.length_origin_bytes);

                used += ov_format_udp_checksum_valid(udp);

                ip = ov_format_get(rtp, "ipv4");

                if (0 != ip) {
                    used += ov_format_ipv4_checksum_valid(ip);
                }

                /* What belongs to the packet which was read */

                if (ov_format_rtp_get_extension_header(rtp, &extension)) {

                    FUZZ_CHECK(extension.length_octets ==
                               4 * (size_t)extension.length_4_octets);

                    ov_buffer ext = {
                        .start = (uint8_t *)extension.payload,
                        .length = extension.length_octets,
                    };

                    fuzz_check_within(ext, input, size);
                    used += fuzz_consume(ext);
                }

                ov_buffer padding = {0};

                if (ov_format_rtp_get_padding(rtp, &padding)) {

                    FUZZ_CHECK(0 < padding.length);
                    fuzz_check_within(padding, input, size);
                    used += fuzz_consume(padding);
                }
            }

            (void)used;
        }
    }

    ov_format_close(top);
    free(input);

    return 0;
}

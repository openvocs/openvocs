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
*/
/**
        @file           fuzz_packet.c

        Datagrams of two merged groups: which ones are forwarded. The input is
        a list of

            1 octet     bit 0: the group it arrived at, bits 4 to 6: its
                        source (3 and 4: the core itself), bit 3: some time
                        went by before
            1 octet     its length
            n octets    the datagram
*/
#include "fuzz.h"

#include "../../../src/lib/ov_merge/src/ov_merge_core.c"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    static Merge merge;
    memset(&merge, 0, sizeof(merge));
    merge.id = "fuzz";

    struct sockaddr_in source[8] = {0};
    for (size_t i = 0; i < 8; i++) {
        source[i].sin_family = AF_INET;
        source[i].sin_port = htons((uint16_t)(5000 + i));
        source[i].sin_addr.s_addr = htonl(0x0a000001);
    }

    for (size_t i = 0; i < 2; i++) {
        merge.side[i] = (Side){.merge = &merge, .index = i};
        merge.side[i].source = source[3 + i];
    }

    uint64_t now = 1000000000;
    size_t pos = 0;

    while (pos + 2 <= size) {

        const uint8_t what = data[pos];
        size_t length = data[pos + 1];
        pos += 2;
        if (length > size - pos) length = size - pos;

        const size_t from = (what >> 4) & 7;
        if (what & 8) now += (uint64_t)(what >> 4) * 700000;
        now += 1000;

        uint8_t *copy = fuzz_copy(data + pos, length);
        Side *side = &merge.side[what & 1];
        pos += length;

        const uint64_t before = merge.stats.repeated + merge.stats.both;
        const bool ok = is_to_forward(side, copy, length, &source[from], now);

        // nothing of our own, nothing but RTP
        FUZZ_CHECK(!ok || ((3 != from) && (4 != from)));
        FUZZ_CHECK(!ok || ((RTP_HEADER <= length) && (2 == (copy[0] >> 6))));

        if (ok) {

            // never twice, whoever sends it and wherever it arrives
            FUZZ_CHECK(before == merge.stats.repeated + merge.stats.both);

            for (size_t i = 0; i < 8; i++)
                for (size_t k = 0; k < 2; k++)
                    FUZZ_CHECK(!is_to_forward(&merge.side[k], copy, length,
                                              &source[i], now));

            // (the two sides were used: forget it)
            for (size_t i = 0; i < OV_MERGE_CORE_MAX_TALKERS; i++)
                memset(merge.talker[i].direct, 0,
                       sizeof(merge.talker[i].direct));
        }

        free(copy);
    }

    return 0;
}

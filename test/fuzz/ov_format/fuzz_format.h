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
        @file           fuzz_format.h

        Shared by the fuzz targets of ov_format.

        ------------------------------------------------------------------------
*/
#ifndef ov_format_fuzz_h
#define ov_format_fuzz_h

#include "fuzz.h"

#include <ov_base/ov_crc32.h>
#include "../../../src/lib/ov_format/include/ov_format.h"
#include "../../../src/lib/ov_format/include/ov_format_ethernet.h"
#include "../../../src/lib/ov_format/include/ov_format_ipv4.h"
#include "../../../src/lib/ov_format/include/ov_format_ipv6.h"
#include "../../../src/lib/ov_format/include/ov_format_linux_sll.h"
#include "../../../src/lib/ov_format/include/ov_format_ogg.h"
#include "../../../src/lib/ov_format/include/ov_format_ogg_opus.h"
#include "../../../src/lib/ov_format/include/ov_format_pcap.h"
#include "../../../src/lib/ov_format/include/ov_format_registry.h"
#include "../../../src/lib/ov_format/include/ov_format_rtp.h"
#include "../../../src/lib/ov_format/include/ov_format_udp.h"
#include "../../../src/lib/ov_format/include/ov_format_wav.h"

/** Mute the logs, install all formats in the global registry (once) */
static inline void fuzz_format_setup(void) {

    static bool done = false;

    fuzz_setup();

    if (!done) {

        FUZZ_CHECK(ov_format_registry_register_default(0));
        FUZZ_CHECK(ov_format_wav_install(0));
        FUZZ_CHECK(ov_format_ogg_install(0));
        FUZZ_CHECK(ov_format_ogg_opus_install(0));

        done = true;
    }
}

/**
 * Read each octet of a chunk: a chunk which is not within the memory it was
 * read from is reported by the sanitizer.
 */
static inline uint32_t fuzz_consume(ov_buffer chunk) {

    uint32_t sum = 0;

    for (size_t i = 0; i < chunk.length; i++)
        sum += chunk.start[i];

    return sum;
}

/**
 * A chunk a format handed out lies within [memory, memory + size), if the
 * format hands out pointers into what it reads.
 */
static inline void fuzz_check_within(ov_buffer chunk, const uint8_t *memory,
                                     size_t size) {

    if (0 == chunk.start)
        return;

    FUZZ_CHECK(chunk.start >= memory);
    FUZZ_CHECK(chunk.length <= size);
    FUZZ_CHECK((size_t)(chunk.start - memory) <= size - chunk.length);
}

/**
 * Set the checksum of each OGG page found in `file`: a fuzzer does not
 * guess a CRC, without this nothing behind the check of the checksum is
 * reached. Pages are taken where they start: behind the page before.
 * What is no page ends the walk, the rest is left as it is.
 */
static inline void fuzz_ogg_set_checksums(uint8_t *file, size_t size) {

    size_t pos = 0;

    while ((size >= 27) && (pos <= size - 27)) {

        uint8_t *page = file + pos;

        if (0 != memcmp(page, "OggS", 4))
            break;

        size_t octets = 27 + (size_t)page[26];

        if (octets > size - pos)
            break;

        for (size_t i = 0; i < page[26]; ++i)
            octets += page[27 + i];

        if (octets > size - pos)
            break;

        memset(page + 22, 0, 4);

        uint32_t crc = ov_crc32_ogg(0, page, octets);

        page[22] = (uint8_t)crc;
        page[23] = (uint8_t)(crc >> 8);
        page[24] = (uint8_t)(crc >> 16);
        page[25] = (uint8_t)(crc >> 24);

        pos += octets;
    }
}

/**
 * Wrap `lower` as `type`. If that fails, `lower` is closed: it still is of
 * the caller then.
 */
static inline ov_format *fuzz_wrap(ov_format *lower, char const *type,
                                   void *options) {

    if (0 == lower)
        return 0;

    ov_format *upper = ov_format_as(lower, type, options, 0);

    if (0 == upper)
        ov_format_close(lower);

    return upper;
}

#endif /* ov_format_fuzz_h */

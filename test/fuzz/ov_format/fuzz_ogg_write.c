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
        @file           fuzz_ogg_write.c

        Chunks written as OGG and read again are the chunks which were
        written.

        The input is a sequence of commands, one octet each, most of them
        followed by content:

            0 .. 239    a chunk of that many octets + 1 follows
            240 .. 247  a chunk of (n - 239) * 255 octets follows
                        (the lengths at which a chunk fills its segments)
            248 .. 251  a chunk of 256 * (n - 247) + 3 octets follows
            252, 253    start a new page
            254, 255    nothing

        A chunk for which the input has not enough octets ends the input.

        ------------------------------------------------------------------------
*/
#include "fuzz_format.h"

#define MAX_CHUNKS 512

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_format_setup();

    struct {
        const uint8_t *start;
        size_t length;
    } written[MAX_CHUNKS];

    size_t num_written = 0;

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 0x1234,
    };

    ov_format *mem = ov_format_from_memory(0, 256, OV_WRITE);
    FUZZ_CHECK(0 != mem);

    ov_format *ogg = ov_format_as(mem, "ogg", &options, 0);
    FUZZ_CHECK(0 != ogg);

    size_t pos = 0;

    while ((pos < size) && (num_written < MAX_CHUNKS)) {

        uint8_t command = data[pos++];
        size_t length = 0;

        if (command < 240) {

            length = (size_t)command + 1;

        } else if (command < 248) {

            length = (size_t)(command - 239) * 255;

        } else if (command < 252) {

            length = 256 * (size_t)(command - 247) + 3;

        } else if (command < 254) {

            FUZZ_CHECK(ov_format_ogg_new_page(ogg, 960 * num_written));
            continue;

        } else {

            continue;
        }

        if (length > size - pos)
            break;

        ov_buffer chunk = {
            .start = (uint8_t *)data + pos,
            .length = length,
        };

        FUZZ_CHECK((ssize_t)length ==
                   ov_format_payload_write_chunk(ogg, &chunk));

        written[num_written].start = data + pos;
        written[num_written].length = length;
        ++num_written;

        pos += length;
    }

    // the last page is written when the format is closed
    ov_format_close_non_recursive(ogg);

    ov_buffer stream = ov_format_get_memory(mem);
    FUZZ_CHECK(0 != stream.start);

    /* A stream nothing was written to is not written: no page */

    if (0 == stream.length) {

        FUZZ_CHECK(0 == num_written);
        ov_format_close(mem);
        return 0;
    }

    uint8_t *file = fuzz_copy(stream.start, stream.length);
    size_t file_size = stream.length;

    ov_format_close(mem);

    ogg = fuzz_wrap(ov_format_from_memory(file, file_size, OV_READ), "ogg",
                    &options);
    FUZZ_CHECK(0 != ogg);

    for (size_t i = 0; i < num_written; i++) {

        ov_buffer chunk = ov_format_payload_read_chunk_nocopy(ogg, 0);

        FUZZ_CHECK(0 != chunk.start);
        FUZZ_CHECK(written[i].length == chunk.length);
        FUZZ_CHECK(0 == memcmp(written[i].start, chunk.start, chunk.length));
    }

    ov_buffer chunk = ov_format_payload_read_chunk_nocopy(ogg, 0);
    FUZZ_CHECK(0 == chunk.start);

    ov_format_close(ogg);
    free(file);

    return 0;
}

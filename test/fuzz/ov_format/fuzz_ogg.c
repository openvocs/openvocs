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
        @file           fuzz_ogg.c

        An OGG file. The first octet of the input selects which stream is
        read: 0 the stream of the first page (options without serial), 1
        the stream of the first page as well (no options; this was the
        stream with the default serial of writing), 2 the stream with serial
        0 (select_stream), anything else up to 127 the stream with that
        serial number.

        The checksums of the pages are set before the file is read, a fuzzer
        does not guess them. If the first octet is 128 or more they are left
        as they are, and the stream is selected by the octet - 128.

        The chunks of a file are not larger than the file. The same file read
        through the copying and through the non-copying interface gives the
        same chunks.

        ------------------------------------------------------------------------
*/
#include "fuzz_format.h"

static ov_format *open_ogg(uint8_t *input, size_t size, uint8_t stream) {

    ov_format_ogg_options options = {.stream_serial = stream};

    if (2 == stream) {
        options = (ov_format_ogg_options){.select_stream = true};
    }

    return fuzz_wrap(ov_format_from_memory(input, size, OV_READ), "ogg",
                     (1 == stream) ? 0 : &options);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_format_setup();

    if (2 > size)
        return 0;

    uint8_t stream = data[0] & 0x7f;

    size -= 1;
    uint8_t *input = fuzz_copy(data + 1, size);

    if (0 == (data[0] & 0x80))
        fuzz_ogg_set_checksums(input, size);

    ov_format *ogg = open_ogg(input, size, stream);
    ov_format *copying = open_ogg(input, size, stream);

    FUZZ_CHECK(0 != ogg);
    FUZZ_CHECK(0 != copying);

    volatile uint32_t used = 0;
    size_t total = 0;

    /* Each chunk takes a segment of a page at least: there are not more
     * chunks than octets. */

    for (size_t i = 0; i <= size; i++) {

        ov_buffer chunk = ov_format_payload_read_chunk_nocopy(ogg, 0);
        ov_buffer *copy = ov_format_payload_read_chunk(copying, 0);

        FUZZ_CHECK((0 == chunk.start) == (0 == copy));

        if (0 == chunk.start) {

            /* A page which is refused ends the reading for both */
            break;
        }

        FUZZ_CHECK(0 < chunk.length);
        FUZZ_CHECK(chunk.length == copy->length);
        FUZZ_CHECK(0 == memcmp(chunk.start, copy->start, chunk.length));

        used += fuzz_consume(chunk);

        total += chunk.length;
        FUZZ_CHECK(total <= size);

        ov_buffer page = ov_format_ogg_read_page(ogg);
        used += fuzz_consume(page);

        ov_buffer_free(copy);
    }

    (void)used;

    ov_format_close(ogg);
    ov_format_close(copying);
    free(input);

    return 0;
}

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
        @file           fuzz_ogg_opus.c

        An OGG Opus file: the ID header and the comment header are read when
        the format is created, the chunks behind them are the audio.

        The checksums of the pages are set before the file is read, a fuzzer
        does not guess them.

        ------------------------------------------------------------------------
*/
#include "fuzz_format.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_format_setup();

    if (0 == size)
        return 0;

    uint8_t *input = fuzz_copy(data, size);

    fuzz_ogg_set_checksums(input, size);

    ov_format *mem = ov_format_from_memory(input, size, OV_READ);
    FUZZ_CHECK(0 != mem);

    ov_format *opus = ov_format_ogg_opus_create(mem, 0);

    if (0 == opus) {

        // what was not wrapped still is ours
        ov_format_close(mem);

    } else {

        volatile uint32_t used = 0;

        static char const *keys[] = {"title", "TITLE", "a", "", "ENCODER"};

        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {

            char const *value = ov_format_ogg_opus_comment(opus, keys[i]);

            if (0 != value)
                used += strlen(value);
        }

        // a format which is read takes no comments
        ov_format_ogg_opus_comment_set(opus, "key", "value");

        size_t total = 0;

        for (size_t i = 0; i <= size; i++) {

            ov_buffer chunk = ov_format_payload_read_chunk_nocopy(opus, 0);

            if (0 == chunk.start)
                break;

            used += fuzz_consume(chunk);

            total += chunk.length;
            FUZZ_CHECK(total <= size);
        }

        (void)used;

        ov_format_close(opus);
    }

    free(input);

    return 0;
}

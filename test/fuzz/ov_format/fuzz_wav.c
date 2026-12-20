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
        @file           fuzz_wav.c

        A WAV file. The first octet of the input is the number of octets
        which are requested with each read (0: all there is).

        Audio lies within the file, and there is not more of it than the
        file has behind its headers.

        ------------------------------------------------------------------------
*/
#include "fuzz_format.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_format_setup();

    if (2 > size)
        return 0;

    size_t requested = data[0];

    size -= 1;
    uint8_t *input = fuzz_copy(data + 1, size);

    ov_format *wav =
        fuzz_wrap(ov_format_from_memory(input, size, OV_READ), "wav", 0);

    if (0 != wav) {

        ov_format_wav_options options = {0};
        FUZZ_CHECK(ov_format_wav_get_header(wav, &options));

        volatile uint32_t used = 0;
        size_t total = 0;

        // RIFF header, fmt chunk and the header of the data chunk
        FUZZ_CHECK(12 + 8 + 16 + 8 <= size);

        for (size_t i = 0; i <= size; i++) {

            ov_buffer audio =
                ov_format_payload_read_chunk_nocopy(wav, requested);

            if (0 == audio.start)
                break;

            FUZZ_CHECK((0 == requested) || (audio.length <= requested));

            fuzz_check_within(audio, input, size);
            used += fuzz_consume(audio);

            total += audio.length;
            FUZZ_CHECK(total <= size - (12 + 8 + 16 + 8));
        }

        // nothing behind the end
        ov_buffer audio = ov_format_payload_read_chunk_nocopy(wav, requested);
        FUZZ_CHECK(0 == audio.start);

        (void)used;
    }

    ov_format_close(wav);
    free(input);

    return 0;
}

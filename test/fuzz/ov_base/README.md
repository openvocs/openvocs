# Fuzzers for parsers of ov_base, ov_sdp and ov_rtp

The directory is named after ov_base, where all of these parsers once were:
URI, base64, UTF-8, the STUN grammar and the conversions still are, SDP
(`fuzz_sdp`) is within ov_sdp now, RTP and RTCP (`fuzz_rtp`, `fuzz_rtcp`)
within ov_rtp. The other libraries (XML: `../ov_xml`) have fuzzers of their
own in the directories next to this one.

One fuzz target per parser. Each feeds its input to the parser and checks,
beyond "it does not crash", what must hold for whatever was accepted:

| Target | Entry points | Checked |
|---|---|---|
| `fuzz_sdp` | `ov_sdp_validate`, `ov_sdp_parse` | version 0 which is parsed is valid; parsed → written → parsed again gives the same text; JSON form is read again |
| `fuzz_value` (of ov_sdp) | `ov_sdp_from_value`, `ov_sdp_session_from_value` | whatever JSON is accepted is written as valid SDP; its JSON form is accepted again and stays the same |
| `fuzz_uri` | `ov_uri_string_is_valid`, `ov_uri_from_string`, `ov_uri_path_remove_dot_segments` | both agree on what an URI is; parsed → written → parsed again |
| `fuzz_rtp` | `ov_rtp_frame_decode` | all a frame points to is readable after the input is freed; copy; encode → decode |
| `fuzz_rtcp` | `ov_rtcp_message_decode` | each message of a compound packet makes progress within the buffer; encode |
| `fuzz_base64` | `ov_base64_decode`, `ov_base64_url_decode` | decoded → encoded → decoded gives the same bytes |
| `fuzz_utf8` | `ov_utf8_validate_sequence`, `ov_utf8_last_valid`, `ov_utf8_decode_code_point` | the three agree on what is valid |
| `fuzz_stun_grammar` | `ov_stun_grammar_*` | exact-buffer bounds safety and cross-validator invariants |
| `fuzz_convert` | `ov_convert_string_to_*`, `ov_convert_hex_to_binary`, `ov_convert_binary_to_hex` | exact-buffer bounds safety and numeric/hex round-trips |

The input is copied to a heap buffer of exactly its size, so a read behind the
input is reported by AddressSanitizer. Undefined behaviour stops the fuzzer as
well.

## Use

The libraries must have been built once (`make` in the root), the fuzzers
use the headers in `build/include`. Needs clang with libFuzzer.

    cd test/fuzz/ov_base
    make                          # build
    make run                      # each fuzzer for 60 s
    make run-sdp FUZZ_SECONDS=600 # one fuzzer, longer
    make run FUZZ_JOBS=4          # 4 processes per fuzzer
    make replay                   # seeds and corpus once, as regression test
    make FUZZ_CC=clang-18         # another compiler

Without libFuzzer (e.g. gcc or Apple Clang on macOS), `FUZZ_ENGINE`
automatically selects `standalone`, which supports both corpus replay and
deterministic mutation smoke-fuzzing under AddressSanitizer + UBSan:

    make replay                   # replay all seeds and corpus under ASan+UBSan
    make smoke FUZZ_MUTATE=5000   # replay + 5000 mutated inputs per target

Everything which is built or found is below `build/fuzz/ov_base/`:

* `corpus/<target>/` grows with each run and is used by the next one,
* `libfuzzer/findings/<target>/crash-*` are the inputs of failed runs.

To look at a finding run the fuzzer with the file:

    ../../../build/fuzz/ov_base/libfuzzer/bin/fuzz_sdp <file>

## After a finding

1. Fix the parser, or the target if what it checks does not hold by design
   (say so in a comment of the target).
2. Add a regression test to the test of the parser.
3. Copy the input to `seeds/<target>/found_<what>`.

## Files

* `fuzz_<target>.c` the targets, `fuzz.h` what they share
* `standalone.c` runs a target with files instead of a fuzzer
* `seeds/<target>/` inputs to start with, and the inputs of former findings
* `dict/<target>.dict` tokens of the text formats

# Fuzzers for the formats of ov_format

Each target reads its input through a stack of formats, as the tools do
(`ov_pcap_analyser`, `ov_ogg`, `ov_wav_to_pcm`), and checks, beyond "it does
not crash", what must hold for whatever was accepted:

| Target | Formats | Checked |
|---|---|---|
| `fuzz_pcap` | pcap - ethernet or linux SLL - IPv4/IPv6 - UDP - RTP, as the header of the file selects | the payload of each packet lies within the file; headers, RTP extension and padding can be read after each packet |
| `fuzz_frame` | one frame through ethernet, ethernet/IP, linux SLL, IPv4, IPv6, UDP or RTP (first octet of the input) | the payload lies within the frame; one frame is read once |
| `fuzz_wav` | WAV, read in pieces of the size the first octet gives | audio lies within the file and is not more than the file holds behind its headers; nothing is read behind the end |
| `fuzz_ogg` | OGG, stream selected by the first octet | the chunks are not larger than the file; reading with and without copy gives the same chunks |
| `fuzz_ogg_opus` | OGG Opus: ID header, comment header, audio | comments can be asked for; the chunks are not larger than the file |
| `fuzz_ogg_write` | chunks written as OGG and read again | what is read is what was written, chunk by chunk |

The input is copied to a heap buffer of exactly its size, so a read behind the
input is reported by AddressSanitizer. Undefined behaviour stops the fuzzer as
well.

A fuzzer does not guess a CRC: `fuzz_ogg` and `fuzz_ogg_opus` set the
checksum of each page before the file is read. `fuzz_ogg` leaves them as they
are if the first octet of the input is 128 or more.

`ov_format_codec` is not part of the build: it needs `ov_codec` and the
libraries of the codecs.

## Use

As for the fuzzers of ov_base, see `../ov_base/README.md`: `fuzz.h` and
`standalone.c` are shared with them.

    cd test/fuzz/ov_format
    make                           # build
    make run                       # each fuzzer for 60 s
    make run-pcap FUZZ_SECONDS=600 # one fuzzer, longer
    make replay                    # seeds and corpus once, as regression test
    make FUZZ_ENGINE=standalone replay # without libFuzzer, e.g. with gcc

Everything which is built or found is below `build/fuzz/ov_format/`.
`scripts/ci.sh fuzz` runs the fuzzers of each directory below `test/fuzz`.

## After a finding

1. Fix the format, or the target if what it checks does not hold by design.
2. Add a regression test to the test of the format.
3. Copy the input to `seeds/<target>/found_<what>`.

## Seeds

* `seeds/pcap/` are the pcap files of `src/lib/ov_format/resources/test/pcap`,
  `seeds/frame/` their first packets with the octet which selects the layers
  in front.
* The WAV and OGG seeds are small files made for this purpose: a `fmt ` chunk
  of 18 octets, chunks around the data chunk, chunks which fill their
  segments, a chunk continued on the next page, two streams in one file.
* `found_*` are the inputs of former findings.

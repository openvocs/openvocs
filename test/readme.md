# test

This directory contains what is used to test openvocs beyond the unit tests
(`*_test.c` next to the sources, built to `build/test/<library>/*.run`) and
the steps of `scripts/ci.sh`.

## fuzz

Fuzz targets, one directory per library, see `fuzz/ov_base/README.md` for
how to build and run them (`scripts/ci.sh fuzz`).

## fault

`ov_fault_alloc.c`: lets allocations fail, one after the other, used by
`scripts/ci.sh fault`.

## e2e

Used by `scripts/ci.sh e2e` and `smoke`: `ov_e2e_media_client.c`, the audio of
a client instead of a browser, and `ov_e2e_password_dir.c`, which gives the
services another directory for their password files.

## js

`voice_client_test.mjs`: tests of the voice client (`scripts/ci.sh js`, needs
node or jsc).

## certificate

`ov_test_certificate.c` is linked to each unit test: it copies the test
certificates for the user who runs it.

## conformance

The TOML and YAML parsers of ov_value against toml-test and
yaml-test-suite, see `conformance/README.md` (`scripts/ci.sh conformance`).

## benchmark

`benchmark/json`: the JSON parser of ov_value against other parsers, see
`benchmark/json/README.md`.

## audio_samples

Like the name says.
The audio samples are produced using `espeak(1)` and `mplayer(1)`.

Type

```
make
```

to build actual audio files (needs `build/bin/ov_wav_to_pcm`, so build
openvocs first).

You can just drop WAVE or Text files into the folder, they will be converted to
RAW PCM suited for being read by ov_rtp_cli or otherwise fed directly into the
backend.

## ogg

`sample1.opus`, and `ogg.py` to compute the checksum of an OGG page.

## opus_channels

Behaviour of the OPUS reference implementation regarding channels during
encoding / decoding, see `opus_channels/README.md`.

## various

`monitor_cpu_load.py` logs the CPU load of processes.

## db_openvocs.sql

A dump of a PostgreSQL database of openvocs.

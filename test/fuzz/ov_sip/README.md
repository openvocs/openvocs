# ov_sip Fuzzers

Fuzz harnesses for the RFC 3261 SIP stack (`ov_sip`), compiled with
AddressSanitizer + UndefinedBehaviorSanitizer (and libFuzzer when available).

## Targets

- `fuzz_header`: SIP/SIPS URI parsing & equivalence, Via/Address/CSeq/number/list
  parsers, datagram parsing, RFC 3261 message validation, and response composition.
- `fuzz_auth`: HTTP Digest challenge & credentials parsing (RFC 3261 / 7616 / 8760),
  response generation/verification round-trips, and stateless HMAC nonce validation.
- `fuzz_dialog`: UAC/UAS dialog creation (RFC 3261 §12), dialog matching, in-dialog
  CSeq ordering & target refresh, and loose/strict `Record-Route` / `Route` routing.
- `fuzz_transaction`: Stateful RFC 3261 §17 + RFC 6026 client/server INVITE and
  non-INVITE transaction FSMs driven by fuzzed packet streams (in-memory mock transport).
- `fuzz_stream`: Streaming framing via `ov_sip_io_buffer` (chunked pushes, RFC 5626
  keep-alives, pipelining, `Content-Length` edge cases), `ov_sip_message_pop`, and copy.
- `fuzz_message`: one datagram through `ov_sip_message_pop`, and the same one
  through `ov_sip_io_buffer` at once and in chunks.

## Usage

```sh
make -C test/fuzz/ov_sip          # build all targets
make -C test/fuzz/ov_sip replay   # replay seed corpora
make -C test/fuzz/ov_sip smoke    # bounded ASan+UBSan mutation fuzzing
make -C test/fuzz/ov_sip run      # libFuzzer run (FUZZ_SECONDS=60)
```

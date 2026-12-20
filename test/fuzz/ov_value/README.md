# Fuzzers for ov_value

Dedicated libFuzzer / standalone ASan+UBSan fuzz targets for every codec in `ov_value`:

| Target | Entry points | Checked |
|---|---|---|
| `fuzz_json` | `ov_value_json_parse`, `ov_value_json_encode`, `ov_value_json_encode_pretty`, `ov_value_pointer_get` | compact & pretty round-trip equality, CBOR equivalence, clone/equals, JSON Pointer bounds |
| `fuzz_json_io` | `ov_value_io_json_buffer_push`, `ov_value_io_json_buffer_drop` | single-shot and chunked framing (`objects_only` false/true), re-encoding delivered values |
| `fuzz_yaml` | `ov_value_yaml_parse`, `ov_value_yaml_parse_stream`, `ov_value_yaml_encode`, `ov_value_yaml_encode_flow` | block & flow round-trip equality, JSON & CBOR equivalence, anchors/aliases/merge keys |
| `fuzz_cbor` | `ov_value_cbor_parse`, `ov_value_cbor_encode`, `ov_value_cbor_encode_to_buffer` | strict & `allow_int_map_keys` (COSE) parsing, exact & undersized fixed-buffer encoding, round-trip equality |
| `fuzz_toml` | `ov_value_toml_parse`, `ov_value_toml_encode` | top-level object invariant, TOML round-trip equality, JSON & CBOR equivalence |
| `fuzz_roundtrip` | `ov_value_{json,yaml,toml,cbor}_encode` and their parsers | a value built from the input (any type, strings with what the text formats quote or escape) survives each encoder and its own parser: equal to the value as the format represents it (bytes as base64 text, NaN/inf as JSON/YAML null) |
| `fuzz_value_api` | `ov_value_api_get_*`, `ov_value_api_create_success_response`, `ov_value_api_create_error_response` | messages of any shape are read and answered |

## Use

```sh
cd test/fuzz/ov_value
make              # build all 7 fuzzers
make replay       # run seed corpora under ASan+UBSan
make smoke        # standalone mutation smoke fuzzing
make run-toml     # run a single fuzzer with libFuzzer
```

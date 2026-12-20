# Conformance of the `ov_value` and `ov_xml` parsers

`test/conformance/run.sh` runs both the external upstream suites (TOML 1.0.0 and
YAML 1.2) and the built-in offline suites (JSON RFC 8259, CBOR RFC 8949, and
XML 1.0 + XXE security vectors). `scripts/ci.sh conformance` runs the same
entrypoint. It also runs the codecs `ov_mp3` and `ov_amr_wb` against other
implementations (`run.sh mp3 amr_wb`): see [README_codecs.md](README_codecs.md).

| suite | version / standard | cases | passed | lenient-invalid |
|---|---|---:|---:|---:|
| [toml-test](https://github.com/toml-lang/toml-test) | v1.6.0, TOML 1.0.0 | 556 | 555 (99.8%) | 0 |
| [yaml-test-suite](https://github.com/yaml/yaml-test-suite) | data-2022-01-17, YAML 1.2 | 402 | 337 (83.8%) | 0 |
| Built-in JSON (`check_builtin.py`) | RFC 8259 | 89 | 89 (100%) | 0 |
| Built-in CBOR (`check_builtin.py`) | RFC 8949 Appendix A | 90 | 90 (100%) | 0 |
| Built-in XML (`check_builtin.py`) | W3C XML 1.0 + XXE | 73 | 73 (100%) | 0 |

A valid case passes if the parser decodes the expected value (with strict type
equality and, for XML, well-formed idempotent round-trip plus entity/CRLF
checks); an invalid case passes only if the parser refuses it. Unimplemented
valid features are listed with their reason in `known_failures_toml.txt` and
`known_failures_yaml.txt`; the run fails on any unlisted failure and on any
listed failure that starts passing.

## What `ov_value` does not support

TOML:

- U+0000 in a key (`"\u0000" = 1`): keys are C strings of the API
  (`ov_value_object_for_each`), so `"a\u0000b"` would truncate to `"a"`.
  In string values U+0000 is preserved.
- Dates and times are normalized strings (`ov_value` has no native datetime type).

YAML (1.2, core schema):

- Explicit keys (`? key`) and complex keys (a sequence or mapping as key).
- Non-core tags (`!foo`, `%TAG` handles, `!!set`, `!!omap`, `!!binary`).
- Tags and anchors on keys of flow mappings.
- Certain multi-line flow collection and tab-indentation edge cases.

All 65 known YAML failures are clean refusals (`refused:`) on valid YAML 1.2
features not implemented by `ov_value`. **0/94** invalid YAML 1.2 inputs are
accepted (`0` lenient-invalid cases).

## Files

| file | purpose |
|---|---|
| `run.sh` | clones upstream TOML/YAML suites to `build/conformance`, builds the driver, runs all 5 format suites |
| `ov_value_conformance.c` | C driver supporting `toml`, `yaml`, `json`, `cbor`, and `xml` |
| `compare.py` | runs upstream TOML/YAML suites, checks strict type equality and known-failure ratchets |
| `check_builtin.py` | offline RFC 8259 JSON, RFC 8949 CBOR, and W3C XML 1.0 + XXE conformance checks |
| `ov_codec_interop.c`, `codec_interop.py`, `known_failures_codec.txt` | `ov_mp3` and `ov_amr_wb` against other implementations, see [README_codecs.md](README_codecs.md) |

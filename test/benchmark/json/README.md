# Benchmark of the JSON parser of `ov_value`

`test/benchmark/json/run.sh [runs]` compares `ov_value` with
[cJSON](https://github.com/DaveGamble/cJSON),
[Parson](https://github.com/kgabis/parson),
[Jansson](https://github.com/akheron/jansson) and
[yyjson](https://github.com/ibireme/yyjson): the time to parse and to encode,
and the heap of the parsed tree. It needs a release build (`make`, without
`DEBUG` or sanitizers) and a network for the first run. It is no step of
`scripts/ci.sh`: times of a shared machine say little.

| file | content |
|---|---|
| `ov_message.json` | a short message of a client (made by `make_data.py`) |
| `ov_demo.json` | `src/HTML/lib/data/demoCOL2.json` |
| `twitter.json` | Unicode texts |
| `citm_catalog.json` | many objects, indented |
| `canada.json` | floating point numbers |
| `escapes.json` | strings full of escapes (made by `make_data.py`) |

`twitter`, `citm_catalog` and `canada` are from
[nativejson-benchmark](https://github.com/miloyip/nativejson-benchmark).

## Speed compared with `ov_value`

Parsing, Apple M6, macOS 27, December 2026. Above 1 is faster than `ov_value`:

| file | ov_value MB/s | cJSON | Parson | Jansson | yyjson |
|---|---:|---:|---:|---:|---:|
| `ov_message.json` | 559 | 1.31 | 0.77 | 0.30 | 5.61 |
| `ov_demo.json` | 927 | 1.31 | 0.70 | 0.22 | 6.00 |
| `twitter.json` | 830 | 1.29 | 0.74 | 0.24 | 5.77 |
| `citm_catalog.json` | 1324 | 1.04 | 0.70 | 0.19 | 4.13 |
| `canada.json` | 504 | 0.91 | 0.98 | 0.27 | 4.09 |
| `escapes.json` | 418 | 2.05 | 1.31 | 0.46 | 8.64 |

## How to read it

- Compare the factors, not the MB/s: these differ by up to 50% between runs on
  a machine which does something else as well.
- The libraries do not check the same. `ov_value` refuses duplicate keys and
  invalid UTF-8, cJSON takes both, and text behind the value, too.
- `max_nodes` is raised for `ov_value`: `canada.json` is above the default
  (`OV_VALUE_DEFAULT_MAX_NODES`) and would be refused.
- All libraries are compiled with the flags of a release build of openvocs.

## Files

| file | purpose |
|---|---|
| `run.sh` | fetches libraries and data to `build/benchmark/json`, builds, runs |
| `json_bench.c` | measures one file with all libraries |
| `make_data.py` | writes the generated JSON files |
| `report.py` | prints the tables |

The results of the last run are kept in `build/benchmark/json/times.csv`
(nanoseconds) and `heap.csv`.

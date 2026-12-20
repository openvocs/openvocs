#!/usr/bin/env bash
#
#       ------------------------------------------------------------------------
#
#       Copyright 2026 German Aerospace Center DLR e.V. (GSOC)
#
#       Licensed under the Apache License, Version 2.0 (the "License");
#       you may not use this file except in compliance with the License.
#       You may obtain a copy of the License at
#
#               http://www.apache.org/licenses/LICENSE-2.0
#
#       Unless required by applicable law or agreed to in writing, software
#       distributed under the License is distributed on an "AS IS" BASIS,
#       WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#       See the License for the specific language governing permissions and
#       limitations under the License.
#
#       This file is part of the openvocs project. http://openvocs.org
#
#
#       Compares the JSON parser and encoder of ov_value with other libraries:
#
#       test/benchmark/json/run.sh [runs]       (default: 5)
#
#       The other libraries and the JSON files are fetched once, at the
#       versions below, to build/benchmark/json. Needs a release build
#       (make, without DEBUG or sanitizers), whose libraries are measured.
#
#       ------------------------------------------------------------------------

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
HERE="$ROOT/test/benchmark/json"
OUT="$ROOT/build/benchmark/json"
CC="${CC:-cc}"
RUNS="${1:-5}"

CJSON_URL="https://github.com/DaveGamble/cJSON.git"
CJSON_COMMIT="c859b25da02955fef659d658b8f324b5cde87be3" # v1.7.19
YYJSON_URL="https://github.com/ibireme/yyjson.git"
YYJSON_COMMIT="6447536015f3d600f3d65323b10976103b337ca7" # 0.13.0
PARSON_URL="https://github.com/kgabis/parson.git"
PARSON_COMMIT="ec53fb6528b45811df9db0db22cab96a94a96a11" # 1.5.4

# (the repository has no configure, the release has)
JANSSON_URL="https://github.com/akheron/jansson/releases/download/v2.15.1/jansson-2.15.1.tar.gz"
JANSSON_SHA256="0c7114dc0b2d22a670724a1f95922029d7077c19dbf79a584cb8084d2f267f2f"

DATA_URL="https://raw.githubusercontent.com/miloyip/nativejson-benchmark/478d5727c2a4048e835a29c65adecc7d795360d5/data"
DATA_SHA256="
canada.json f83b3b354030d5dd58740c68ac4fecef64cb730a0d12a90362a7f23077f50d78
citm_catalog.json a73e7a883f6ea8de113dff59702975e60119b4b58d451d518a929f31c92e2059
twitter.json a08b769f32b95f426cbc3abafcec65c1a19d3eb544d4ddf320eae142c99efc5d
"

# The flags of a release build (makefiles/makefile_const.mk), for all
FLAGS=(-O2 -g -fPIC -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3
    -fstack-protector-strong -fno-strict-overflow
    -fno-delete-null-pointer-checks -ftrivial-auto-var-init=zero
    -fstrict-aliasing)

#------------------------------------------------------------------------------

function fail() {
    echo "[BENCH  ] $*" >&2
    exit 1
}

function clone() {

    local dir="$OUT/$1" url="$2" commit="$3"

    [ "$(git -C "$dir" rev-parse HEAD 2> /dev/null)" = "$commit" ] &&
        [ -e "$dir/.git" ] && return

    echo "[BENCH  ] fetching $1"
    rm -rf "$dir"
    git init -q "$dir" &&
        git -C "$dir" fetch -q --depth 1 "$url" "$commit" &&
        git -C "$dir" -c advice.detachedHead=false checkout -q FETCH_HEAD ||
        fail "could not fetch $url"
}

function sha256() {
    if command -v sha256sum > /dev/null; then
        sha256sum "$1" | cut -d ' ' -f 1
    else
        shasum -a 256 "$1" | cut -d ' ' -f 1
    fi
}

function download() {

    local file="$1" url="$2" sum="$3"

    if [ ! -e "$file" ]; then
        echo "[BENCH  ] fetching $(basename "$file")"
        curl -sfL -o "$file" "$url" || fail "could not fetch $url"
    fi

    [ "$(sha256 "$file")" = "$sum" ] ||
        fail "$file is not the expected one: remove it to fetch it again"
}

#------------------------------------------------------------------------------

function fetch() {

    mkdir -p "$OUT/data" "$OUT/obj"

    clone cjson "$CJSON_URL" "$CJSON_COMMIT"
    clone yyjson "$YYJSON_URL" "$YYJSON_COMMIT"
    clone parson "$PARSON_URL" "$PARSON_COMMIT"

    download "$OUT/jansson.tar.gz" "$JANSSON_URL" "$JANSSON_SHA256"

    if [ ! -e "$OUT/jansson/jansson_private_config.h" ]; then
        rm -rf "$OUT/jansson"
        mkdir "$OUT/jansson"
        tar xzf "$OUT/jansson.tar.gz" -C "$OUT/jansson" --strip-components 1 &&
            (cd "$OUT/jansson" && ./configure CC="$CC" --disable-shared) \
                > "$OUT/jansson.log" 2>&1 ||
            fail "configure of jansson fails, see $OUT/jansson.log"
    fi

    local name sum
    while read -r name sum; do
        [ -n "$name" ] && download "$OUT/data/$name" "$DATA_URL/$name" "$sum"
    done <<< "$DATA_SHA256"

    cp "$ROOT/src/HTML/lib/data/demoCOL2.json" "$OUT/data/ov_demo.json"
    python3 "$HERE/make_data.py" "$OUT/data" || exit 1
}

#------------------------------------------------------------------------------

# parson and jansson have functions of the same name: all public ones of
# parson get another one, and are called by functions of their own
function wrap_parson() {

    grep -oE '\bjson_[a-z_0-9]+ *\(' "$OUT/parson/parson.h" | tr -d ' (' |
        sort -u | sed 's/.*/#define & parson_&/'

    cat << 'EOF'
#include "parson.c"
void *bench_parson_parse(const char *text);
void bench_parson_free(void *value);
char *bench_parson_encode(void *value);
void *bench_parson_parse(const char *text) { return json_parse_string(text); }
void bench_parson_free(void *value) { json_value_free(value); }
char *bench_parson_encode(void *value) { return json_serialize_to_string(value); }
EOF
}

function build() {

    local libs=() objects=() extra=() name lib source

    for name in ov_value ov_base ov_log ov_arch; do
        lib="$(ls "$ROOT"/build/lib/lib${name}*.a 2> /dev/null | head -n 1)"
        [ -n "$lib" ] ||
            fail "$ROOT/build/lib/lib$name*.a missing: build first (make)"
        libs+=("$lib")
    done

    wrap_parson > "$OUT/parson_wrapped.c"

    for source in "$OUT/cjson/cJSON.c" "$OUT/yyjson/src/yyjson.c" \
        "$OUT/parson_wrapped.c" "$OUT"/jansson/src/*.c; do
        lib="$OUT/obj/$(basename "$source" .c).o"
        "$CC" "${FLAGS[@]}" -w -DHAVE_CONFIG_H -I"$OUT/parson" \
            -I"$OUT/jansson" -I"$OUT/jansson/src" -c "$source" -o "$lib" ||
            fail "could not compile $source"
        objects+=("$lib")
    done

    [ "$(uname)" = "Linux" ] && extra=(-lsystemd -ldl)

    "$CC" -std=c11 "${FLAGS[@]}" -Wall -Wextra -Werror \
        -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809 -D_DARWIN_C_SOURCE \
        -I"$ROOT/build/include" -isystem "$OUT/cjson" \
        -isystem "$OUT/jansson/src" -isystem "$OUT/yyjson/src" \
        "$HERE/json_bench.c" "${objects[@]}" "${libs[@]}" -lm -pthread \
        ${extra[@]+"${extra[@]}"} -o "$OUT/json_bench" ||
        fail "could not build json_bench"
}

#------------------------------------------------------------------------------

case "$RUNS" in
    '' | *[!0-9]* | 0)
        echo "usage: $0 [runs]"
        exit 2
        ;;
esac

fetch
build

FILES=(ov_message ov_demo twitter citm_catalog canada escapes)

: > "$OUT/times.csv"
: > "$OUT/heap.csv"

for ((run = 1; run <= RUNS; run++)); do
    echo "[BENCH  ] run $run of $RUNS"
    for file in "${FILES[@]}"; do
        "$OUT/json_bench" time "$OUT/data/$file.json" >> "$OUT/times.csv" ||
            fail "json_bench fails with $file.json"
    done
done

for file in "${FILES[@]}"; do
    "$OUT/json_bench" mem "$OUT/data/$file.json" >> "$OUT/heap.csv" ||
        fail "json_bench fails with $file.json"
done

python3 "$HERE/report.py" "$OUT/times.csv" "$OUT/heap.csv"

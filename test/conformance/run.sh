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
#       ------------------------------------------------------------------------
#
#       Runs the official conformance suites through the parsers of ov_value,
#       and the codecs ov_mp3 and ov_amr_wb against other implementations:
#
#       test/conformance/run.sh [toml|yaml|json|cbor|xml|mp3|amr_wb]
#                                               (default: all)
#
#       toml-test         TOML 1.0.0, valid and invalid documents
#       yaml-test-suite   YAML 1.2, documents with their JSON or an error
#       mp3               ov_mp3 against lame and mpg123 (programs)
#       amr_wb            ov_amr_wb against vo-amrwbenc and opencore-amrwb
#                         (libraries, found by pkg-config)
#
#       The suites are cloned once, at the versions below, to
#       build/conformance, and only used at the commits named with them (to
#       update: git ls-remote URL, the line VERSION^{} if there is one). Needs a
#       build (headers and libraries in build/).
#       OV_TOML_TEST_URL and OV_YAML_TEST_SUITE_URL name other repositories, e.g.
#       mirrors: with the same tags, the commits have to be the same.
#       Fails for a case which fails and is not listed in
#       known_failures_<format>.txt (the codecs: known_failures_codec.txt),
#       and for a listed case which passes.
#
#       A codec whose other implementation is not installed is skipped, which
#       is said. With CONFORM_REQUIRE_CODECS=1 that fails instead (the CI).
#       What was measured is written to build/conformance/codec_<codec>.txt,
#       see README_codecs.md.
#
#       ------------------------------------------------------------------------

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
HERE="$ROOT/test/conformance"
OUT="$ROOT/build/conformance"

TOML_TEST_URL="${OV_TOML_TEST_URL:-https://github.com/toml-lang/toml-test.git}"
TOML_TEST_VERSION="v1.6.0"
TOML_TEST_COMMIT="369cc3ae275fd76b6e21780ebf87609e5b2a951a"
YAML_TEST_SUITE_URL="${OV_YAML_TEST_SUITE_URL:-https://github.com/yaml/yaml-test-suite.git}"
YAML_TEST_SUITE_VERSION="data-2022-01-17"
YAML_TEST_SUITE_COMMIT="6e6c296ae9c9d2d5c4134b4b64d01b29ac19ff6f"

#------------------------------------------------------------------------------

function fetch() {

    local dir="$1" url="$2" version="$3" commit="$4"
    local head

    if [ ! -d "$OUT/$dir/.git" ]; then
        echo "[CONFORM] cloning $dir $version"
        rm -rf "${OUT:?}/$dir"
        git clone -q --depth 1 --branch "$version" "$url" "$OUT/$dir" \
            2> /dev/null || {
            echo "[CONFORM] could not clone $url"
            return 1
        }
    fi

    # whoever owns the repository may move its tag: only the commit it had
    # when this was written is used. (its own .git: not the repository above)
    head="$(git --git-dir="$OUT/$dir/.git" rev-parse --verify -q \
        "HEAD^{commit}")" || head="unknown"
    if [ "$head" != "$commit" ]; then
        echo "[CONFORM] $dir $version is commit $head, expected $commit:"
        echo "[CONFORM] not used. Was the tag moved? Remove $OUT/$dir to clone again"
        return 1
    fi
    # nor a clone which was changed since
    if ! git --git-dir="$OUT/$dir/.git" --work-tree="$OUT/$dir" \
        diff --quiet HEAD --; then
        echo "[CONFORM] $OUT/$dir differs from its commit: remove it to clone again"
        return 1
    fi
}

#------------------------------------------------------------------------------

function build_driver() {

    local lib="$ROOT/build/lib"
    local libs=()
    local srcs=()
    local san_flags=()
    local name

    if [ "${CONFORM_SANITIZE:-1}" != "0" ]; then
        san_flags=(-g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined)
        for name in ov_xml ov_value; do
            local f
            for f in "$ROOT/src/lib/$name/src"/*.c; do
                case "$f" in
                    *_test.c) continue ;;
                esac
                srcs+=("$f")
            done
        done
        for name in ov_base ov_log ov_arch; do
            local a
            a="$(ls "$lib"/lib${name}*.a 2> /dev/null | head -n 1)"
            if [ -z "$a" ]; then
                echo "[CONFORM] $lib/lib$name*.a missing: build first (make)"
                return 1
            fi
            libs+=("$a")
        done
    else
        for name in ov_xml ov_value ov_base ov_log ov_arch; do
            local a
            a="$(ls "$lib"/lib${name}*.a 2> /dev/null | head -n 1)"
            if [ -z "$a" ]; then
                echo "[CONFORM] $lib/lib$name*.a missing: build first (make)"
                return 1
            fi
            libs+=("$a")
        done
    fi

    local extra=()
    [ "$(uname)" = "Linux" ] && extra=(-lsystemd -ldl)

    "${CC:-cc}" -std=c11 -O1 -Wall -Wextra -Werror \
        ${san_flags[@]+"${san_flags[@]}"} \
        -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809 \
        -D_DARWIN_C_SOURCE -I"$ROOT/build/include" \
        "$HERE/ov_value_conformance.c" ${srcs[@]+"${srcs[@]}"} \
        "${libs[@]}" -lm -pthread \
        ${extra[@]+"${extra[@]}"} -o "$OUT/ov_value_conformance"
}

#------------------------------------------------------------------------------

# The tool of the codecs, with the other AMR-WB implementations if they are
# there. The codecs need no other library of openvocs.
function build_codec_driver() {

    local lib="$ROOT/build/lib"
    local srcs=()
    local libs=()
    local san_flags=()
    local amr_flags=()
    local amr_libs=()
    local name f a

    if [ "${CONFORM_SANITIZE:-1}" != "0" ]; then
        san_flags=(-g "-fsanitize=address,undefined" -fno-sanitize-recover=undefined)
        for name in ov_mp3 ov_amr_wb; do
            for f in "$ROOT/src/lib/$name/src"/*.c; do
                case "$f" in
                    *_test.c) continue ;;
                esac
                srcs+=("$f")
            done
        done
    else
        for name in ov_mp3 ov_amr_wb; do
            a="$(ls "$lib"/lib${name}*.a 2> /dev/null | head -n 1)"
            if [ -z "$a" ]; then
                echo "[CONFORM] $lib/lib$name*.a missing: build first (make)"
                return 1
            fi
            libs+=("$a")
        done
    fi

    if pkg-config --exists opencore-amrwb vo-amrwbenc 2> /dev/null; then
        # shellcheck disable=SC2207
        amr_flags=(-DOV_INTEROP_AMR_REF
            $(pkg-config --cflags opencore-amrwb vo-amrwbenc))
        # shellcheck disable=SC2207
        amr_libs=($(pkg-config --libs opencore-amrwb vo-amrwbenc))
    fi

    "${CC:-cc}" -std=c11 -O1 -Wall -Wextra -Werror \
        ${san_flags[@]+"${san_flags[@]}"} \
        -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809 \
        -D_DARWIN_C_SOURCE -I"$ROOT/build/include" \
        ${amr_flags[@]+"${amr_flags[@]}"} \
        "$HERE/ov_codec_interop.c" ${srcs[@]+"${srcs[@]}"} \
        ${libs[@]+"${libs[@]}"} ${amr_libs[@]+"${amr_libs[@]}"} \
        -lm -pthread -o "$OUT/ov_codec_interop"
}

#------------------------------------------------------------------------------

#------------------------------------------------------------------------------

# Older ASan runtimes (e.g. gcc 12 of Debian 12) hang at the start of a
# program, now and then, on a kernel with more randomness of the mmap bases
# (vm.mmap_rnd_bits 32): each check would end in a timeout. A small program
# is started some times; does one of them not end, the drivers are built
# without sanitizers.
function sanitizers_work() {

    local probe="$OUT/asan_probe"
    printf 'int main(void) { return 0; }\n' > "$probe.c"
    if ! "${CC:-cc}" -fsanitize=address,undefined "$probe.c" -o "$probe" \
        2> /dev/null; then
        rm -f "$probe" "$probe.c"
        return 2
    fi

    local _ rc=0
    for _ in $(seq 1 30); do
        timeout 5 "$probe" > /dev/null 2>&1 || { rc=$?; break; }
    done
    rm -f "$probe" "$probe.c"
    return "$rc"
}

FORMATS="${*:-toml yaml json cbor xml mp3 amr_wb}"

mkdir -p "$OUT"

if [ "${CONFORM_SANITIZE:-1}" != "0" ] && command -v timeout > /dev/null; then
    probe_rc=0
    sanitizers_work || probe_rc=$?
    if [ "$probe_rc" -eq 124 ]; then
        echo "[CONFORM] the sanitizers of ${CC:-cc} hang at startup here:" \
            "drivers built without (CONFORM_SANITIZE=0)"
        CONFORM_SANITIZE=0
    elif [ "$probe_rc" -ne 0 ] && [ -z "${CI:-}" ]; then
        echo "[CONFORM] the sanitizers of ${CC:-cc} are unavailable here:" \
            "drivers built without (CONFORM_SANITIZE=0)"
        CONFORM_SANITIZE=0
    elif [ "$probe_rc" -ne 0 ]; then
        echo "[CONFORM] ERROR: sanitizer probe failed in CI (rc=$probe_rc)" >&2
        exit 1
    fi
fi

case " $FORMATS " in
    *" toml "* | *" yaml "* | *" json "* | *" cbor "* | *" xml "*)
        build_driver || exit 1
        ;;
esac

case " $FORMATS " in
    *" mp3 "* | *" amr_wb "*)
        build_codec_driver || exit 1
        ;;
esac

if [ "${CONFORM_SANITIZE:-1}" != "0" ]; then
    export ASAN_OPTIONS="${ASAN_OPTIONS:+${ASAN_OPTIONS}:}exitcode=42"
    export UBSAN_OPTIONS="${UBSAN_OPTIONS:+${UBSAN_OPTIONS}:}exitcode=42"
fi

failed=0

for fmt in $FORMATS; do

    case "$fmt" in
        toml)
            fetch toml-test "$TOML_TEST_URL" "$TOML_TEST_VERSION" \
                "$TOML_TEST_COMMIT" || exit 1
            suite="$OUT/toml-test"
            python3 "$HERE/compare.py" "$fmt" "$OUT/ov_value_conformance" \
                "$suite" "$HERE/known_failures_$fmt.txt" || failed=1
            ;;
        yaml)
            fetch yaml-test-suite "$YAML_TEST_SUITE_URL" \
                "$YAML_TEST_SUITE_VERSION" "$YAML_TEST_SUITE_COMMIT" || exit 1
            suite="$OUT/yaml-test-suite"
            python3 "$HERE/compare.py" "$fmt" "$OUT/ov_value_conformance" \
                "$suite" "$HERE/known_failures_$fmt.txt" || failed=1
            ;;
        json|cbor|xml)
            python3 "$HERE/check_builtin.py" "$fmt" \
                "$OUT/ov_value_conformance" || failed=1
            ;;
        mp3|amr_wb)
            python3 "$HERE/codec_interop.py" --self-test || failed=1
            python3 "$HERE/codec_interop.py" "$fmt" "$OUT/ov_codec_interop" \
                "$ROOT/test/audio_samples" "$OUT/codec_interop" \
                "$HERE/known_failures_codec.txt" "$OUT/codec_$fmt.txt" ||
                failed=1
            ;;
        *)
            echo "usage: $0 [toml|yaml|json|cbor|xml|mp3|amr_wb]"
            exit 2
            ;;
    esac
done

exit $failed

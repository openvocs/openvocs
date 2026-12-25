#!/usr/bin/env bash
#
#       ------------------------------------------------------------------------
#
#       Copyright (c) 2026 Spacecomms GmbH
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
#       This file is part of the openvocs project. https://openvocs.org
#
#       ------------------------------------------------------------------------
#
#       ABI stability and symbol-visibility gate for LTS releases.
#
#       Commands:
#         scripts/check_abi.sh visibility [options]
#             Audit exported symbols of all built libov_*.so libraries
#             (verifies -fvisibility=hidden is active and no unintended
#             internal symbols leak into the dynamic symbol table).
#
#         scripts/check_abi.sh baseline [options]
#             Snapshot the ABI of all built libov_*.so libraries into
#             BASELINE_DIR/<architecture>:
#               - <lib>.abi   (libabigail XML via abidw, when installed)
#               - <lib>.syms  (sorted exported symbol list via nm)
#               - types.abi   (the layout of all types of the public headers)
#               - api.txt     (macros, values of enums, names of types, functions
#                              and variables, inline functions and includes of the
#                              public headers, api_names.py)
#               - BASELINE    (version, distribution and tool it was made with)
#             A baseline which is there is not overwritten: git rm it before.
#             What is for tests only (libov_test, the headers which are not
#             installed) is no part of it, nor is libov_source_file, the
#             library of a tool for the development.
#
#         scripts/check_abi.sh check [options]
#             Run visibility audit and compare built libov_*.so libraries
#             against BASELINE_DIR/<architecture> using abidiff (when
#             available) and exported symbol diffing. Each change of what is
#             there fails. A new function, variable or library is none, but in
#             a line with long term support (abi/lts_lines): there it fails as
#             well, and so does whatever is new, changed or gone in api.txt: a
#             macro or its condition, a value of an enum, a type, a prototype, the
#             body of an inline function, an include. The baseline is the one of X.Y.0, whatever the patch.
#             The baseline of another minor release is compared as well, but
#             only told: a minor release may change the ABI.
#
#       Options:
#         --lib-dir DIR          Directory with built libov_*.so (default: build/lib)
#         --headers-dir DIR      Public header directory (default: build/include)
#         --baseline-dir DIR     ABI baseline directory (default: abi)
#         --suppression FILE     abidiff suppression file (default: abi/abignore)
#         --version X.Y.Z        Version of the libraries (default: the one of
#                                makefiles/makefile_version.mk)
#         --strict               Fail on compatible ABI additions too, as
#                                in a line with long term support
#         --require-baseline     Fail if there is no complete baseline of this
#                                minor release for this architecture, or no
#                                abidiff to compare with it
#
#       How it is compared: abidw writes the ABI of the libraries just built with
#       the same options as the baseline, and abidiff compares these two files. A
#       baseline compared to the library itself with "--drop-private-types
#       --headers-dir2" took the types of the baseline, which has no locations
#       of the declarations, for private ones: a struct passed by value could grow
#       and nothing was told. abidiff sets bit 8 only for a few kinds of
#       incompatible changes (e.g. a function which is gone), a changed struct
#       or parameter is bit 4: each exit code but 0 fails here.
#
#       Why types.abi: the .abi of a library has the types its functions use, and
#       these only. The struct a plugin fills (ov_app_plugin), or one a header
#       gives for the payload of a void pointer, is in none of them. types.abi is
#       the one of a library made here, with a function for each type of the public
#       headers; a type which is missing there is an error. The headers are
#       compiled with $CC (default: gcc) and the flags of pkg-config for openssl,
#       opus and libsrtp2. OV_ABI_CFLAGS adds others, e.g. for a module.
#
#       Why an addition fails in such a line: a package of a module built with
#       X.Y.3 is installed with X.Y.0 as well (makefile_module_version.mk). It
#       would not start there if it used a function X.Y.3 added. Additions are
#       told by nm, of which abi/abignore allows some, each with a reason.
#
#       ------------------------------------------------------------------------

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

CMD="${1:-}"
if [ -z "$CMD" ]; then
    echo "usage: $0 visibility|baseline|check [options]" >&2
    exit 2
fi
shift

LIB_DIR="$ROOT/build/lib"
HEADERS_DIR="$ROOT/build/include"
BASELINE_DIR="$ROOT/abi"
SUPPRESSION_FILE="$ROOT/abi/abignore"
VERSION=""
STRICT=0
REQUIRE_BASELINE=0

while [ $# -gt 0 ]; do
    case "$1" in
        --lib-dir)
            LIB_DIR="$2"
            shift 2
            ;;
        --headers-dir)
            HEADERS_DIR="$2"
            shift 2
            ;;
        --baseline-dir)
            BASELINE_DIR="$2"
            shift 2
            ;;
        --suppression)
            SUPPRESSION_FILE="$2"
            shift 2
            ;;
        --version)
            VERSION="$2"
            shift 2
            ;;
        --strict)
            STRICT=1
            shift
            ;;
        --require-baseline)
            REQUIRE_BASELINE=1
            shift
            ;;
        *)
            echo "unknown option: $1" >&2
            exit 2
            ;;
    esac
done

UNAME="$(uname -s)"

if [ -z "$VERSION" ]; then
    VERSION="$(awk '/^OV_VERSION_(MAJOR|MINOR|PATCH) / { v = v s $3; s = "." }
        END { print v }' "$ROOT/makefiles/makefile_version.mk")"
fi

# The layout of a struct depends on the architecture: a baseline for each one
BASELINE_DIR="$BASELINE_DIR/$(uname -m)"

# Extract sorted exported symbol names from a shared library.
# Normalizes macOS leading underscores and ignores linker/runtime boilerplate.
export_symbols() {
    local so="$1"
    if [ "$UNAME" = "Darwin" ]; then
        nm -gU "$so" 2>/dev/null \
            | awk '$2 ~ /^[TDBRS]$/ { sub(/^_/, "", $3); print $3 }' \
            | grep -Ev '^(dyld_stub_binder|__mh_)' \
            | LC_ALL=C sort -u
    else
        nm -D --defined-only "$so" 2>/dev/null \
            | awk '$2 ~ /^[TDBGRSWVi]$/ { print $3 }' \
            | grep -Ev '^(__OV_LD_|__[A-Z0-9_]+_LD_(VERSION|EDITION)$|_fini$|_init$|__bss_start$|_edata$|_end$|__gcov_|__asan_|__ubsan_|__tsan_|__lsan_|__sanitizer_|__sancov_|__llvm_profile_)' \
            | LC_ALL=C sort -u
    fi
}

# Collect canonical libov_*.so files (linker-name *.so, excluding *.so.<ver>).
# "abi": without the helpers of the tests and the library of the tool ov_source,
# which are in no package
collect_libs() {
    local dir="$1"
    local f
    if [ ! -d "$dir" ]; then
        echo "[ABI    ] ERROR: library directory not found: $dir" >&2
        return 1
    fi
    for f in "$dir"/libov_*.so; do
        [ -e "$f" ] || continue
        if [ "${2:-}" = abi ]; then
            case "$(basename "$f" .so)" in
                libov_test | libov_test[0-9]*) continue ;;
                libov_source_file | libov_source_file[0-9]*) continue ;;
            esac
        fi
        printf '%s\n' "$f"
    done | LC_ALL=C sort
}

# Audit exported symbol hygiene across all shared libraries.
check_visibility() {
    local libs=()
    local so base syms total=0 bad=0 lib_count=0

    while IFS= read -r so; do
        [ -n "$so" ] && libs+=("$so")
    done < <(collect_libs "$LIB_DIR")

    if [ "${#libs[@]}" -eq 0 ]; then
        echo "[ABI    ] ERROR: no libov_*.so found in $LIB_DIR" >&2
        return 1
    fi

    for so in "${libs[@]}"; do
        base="$(basename "$so" .so)"
        syms="$(export_symbols "$so" || true)"
        local count=0
        if [ -n "$syms" ]; then
            count="$(printf '%s\n' "$syms" | wc -l | tr -d ' ')"
        fi
        total=$((total + count))
        lib_count=$((lib_count + 1))

        # Flag any exported symbol that does not belong to the OpenVOCS namespace
        # (allowlist the two documented legacy public constants).
        local leaked=""
        if [ -n "$syms" ]; then
            leaked="$(printf '%s\n' "$syms" \
                | grep -Ev '^(ov_|OV_|openvocs_|testrun_|VERSION_REQUEST_ONLY$|RTP_HEADER_MIN_LENGTH$)' || true)"
        fi
        if [ -n "$leaked" ]; then
            echo "[ABI    ] FAIL: $base exports non-public/unprefixed symbols:" >&2
            printf '%s\n' "$leaked" | sed 's/^/           /' >&2
            bad=1
        fi
    done

    if [ "$bad" -ne 0 ]; then
        return 1
    fi

    # (as if nm failed for each of them)
    if [ "$total" -eq 0 ]; then
        echo "[ABI    ] ERROR: no exported symbol found in $lib_count libraries of $LIB_DIR" >&2
        return 1
    fi

    echo "[ABI    ] visibility OK: $lib_count libraries, $total exported symbols (0 namespace leaks)"
    return 0
}

# is VERSION one of a line with long term support? (OV_LTS_LINES names another
# list, e.g. for the versions of a module)
is_lts() {
    bash "$ROOT/scripts/lts_line.sh" "$VERSION"
}

# write_abi LIBRARY FILE: its ABI, without the types no public header declares
write_abi() {

    abidw --drop-private-types --no-show-locs --headers-dir "$WORK/headers" \
        --out-file "$2" "$1" || return 1

    # of a library without debug information abidw knows the symbols only
    if grep -q "<elf-function-symbols>" "$2" &&
        ! grep -q "<function-decl " "$2"; then
        echo "[ABI    ] ERROR: $1 has no debug information (stripped?)" >&2
        return 1
    fi
}

# prepare: WORK, with the public headers in WORK/headers
prepare() {
    WORK="$(mktemp -d "${TMPDIR:-/tmp}/ov_abi.XXXXXX")" || return 1
    trap 'rm -rf -- "${WORK:?}"' EXIT
    mkdir "$WORK/headers" || return 1
    if [ ! -d "$HEADERS_DIR" ]; then
        echo "[ABI    ] ERROR: header directory not found: $HEADERS_DIR" >&2
        return 1
    fi
    python3 -I "$ROOT/scripts/api_names.py" --headers "$WORK/headers" \
        "$HEADERS_DIR"
}

# write_types FILE: the ABI of all types of the public headers
write_types() {

    local cc="${CC:-gcc}" probe="$WORK/probe" source package
    local flags=(-std=c11 -w -g -O0 -fPIC -fno-lto
        -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809 -D_XOPEN_SOURCE=500
        -DOV_VERSION=0 -DOV_VERSION_BUILD_ID=0 -DOV_VERSION_COMMIT_ID=0
        -DOV_VERSION_BUILD_DATE=0 -DOV_VERSION_COMPILER=0
        "-I$HEADERS_DIR" "-I$ROOT/build/include")

    for package in openssl opus libsrtp2; do
        # shellcheck disable=SC2207
        flags+=($(pkg-config --cflags "$package" 2> /dev/null || true))
    done
    # shellcheck disable=SC2206
    flags+=(${OV_ABI_CFLAGS:-})

    rm -rf "$probe"
    mkdir "$probe" || return 1
    python3 -I "$ROOT/scripts/api_names.py" --probe "$probe" "$HEADERS_DIR" ||
        return 1

    for source in "$probe"/*.c; do
        # shellcheck disable=SC2086
        if ! $cc "${flags[@]}" -c "$source" -o "${source%.c}.o"; then
            echo "[ABI    ] ERROR: the public headers do not compile:" >&2
            grep '^#include' "$source" | sed 's/^/           /' >&2
            return 1
        fi
    done

    # shellcheck disable=SC2086
    $cc -shared -Wl,-soname,types -o "$probe/types.so" "$probe"/*.o || return 1
    write_abi "$probe/types.so" "$1" || return 1
    python3 -I "$ROOT/scripts/api_names.py" --verify "$1" "$HEADERS_DIR"
}

# distribution of this system, for BASELINE
distribution() {
    if [ -r /etc/os-release ]; then
        # shellcheck disable=SC1091
        (. /etc/os-release && echo "$ID-${VERSION_ID:-}")
    else
        echo "$UNAME"
    fi
}

# baseline_value KEY: of the file BASELINE
baseline_value() {
    sed -n "s/^$1: //p" "$BASELINE_DIR/BASELINE" 2> /dev/null || true
}

cmd_baseline() {
    local libs=()
    local so base abidw_available=0

    while IFS= read -r so; do
        [ -n "$so" ] && libs+=("$so")
    done < <(collect_libs "$LIB_DIR" abi)

    if [ "${#libs[@]}" -eq 0 ]; then
        echo "[ABI    ] ERROR: no libov_*.so found in $LIB_DIR" >&2
        return 1
    fi

    if is_lts && [ "${VERSION##*.}" != 0 ]; then
        echo "[ABI    ] ERROR: $VERSION is a patch of an LTS line: its baseline is the one of ${VERSION%.*}.0, and never made anew" >&2
        return 1
    fi

    # (it may have a library which is gone since)
    if compgen -G "$BASELINE_DIR/*" > /dev/null 2>&1; then
        echo "[ABI    ] ERROR: there is a baseline in $BASELINE_DIR, of" \
            "$(baseline_value version): remove it first (git rm -r)" >&2
        return 1
    fi

    if command -v abidw >/dev/null 2>&1; then
        abidw_available=1
    elif [ "$REQUIRE_BASELINE" -eq 1 ]; then
        echo "[ABI    ] ERROR: abidw is not installed (abigail-tools)" >&2
        return 1
    fi

    prepare || return 1
    # (all of it or nothing: half a baseline is not overwritten either)
    local out="$WORK/baseline"
    mkdir "$out" || return 1

    local count=0
    for so in "${libs[@]}"; do
        base="$(basename "$so" .so)"
        export_symbols "$so" > "$out/$base.syms"
        if [ "$abidw_available" -eq 1 ]; then
            write_abi "$so" "$out/$base.abi" || return 1
        fi
        count=$((count + 1))
    done
    if [ "$abidw_available" -eq 1 ]; then
        write_types "$out/types.abi" || return 1
    fi

    python3 -I "$ROOT/scripts/api_names.py" "$HEADERS_DIR" \
        > "$out/api.txt" || return 1
    python3 -I "$ROOT/scripts/api_names.py" --library-only "$HEADERS_DIR" \
        > "$out/library_only.txt" || return 1

    {
        echo "version: $VERSION"
        echo "distribution: $(distribution)"
        if [ "$abidw_available" -eq 1 ]; then
            echo "tool: $(abidw --version 2>&1 | head -n 1)"
        fi
    } > "$out/BASELINE"

    mkdir -p "$BASELINE_DIR" && cp "$out"/* "$BASELINE_DIR/" || return 1

    if [ "$abidw_available" -eq 1 ]; then
        echo "[ABI    ] baseline written: $count libraries (.abi + .syms) in $BASELINE_DIR"
    else
        echo "[ABI    ] baseline written: $count libraries (.syms only; install abigail-tools for .abi XML) in $BASELINE_DIR"
    fi
}

# The suppressions of abi/abignore, each with the reason (label). Of a type, for
# one struct by its name, one of
# - reserved room was used: the size stays, "reserved" gets shorter
# - the same within a struct without a name which is a member of it, as the table of
#   callbacks (section allow_nested): abidiff has no form for it
# - the struct grew at its end, only if nobody but the library allocates it
# Of an addition (change_kind = added-function, added-variable): one name, or a
# pattern for names which no public header declares. Of a change of api.txt but an
# added function or variable (section allow_api): one name. Written to WORK/allowed:
# "function NAME", "variable NAME", "symbols REGEXP", "api NAME", "room STRUCT" and
# "nested STRUCT MEMBER", each one allows what it is for only, see not_allowed,
# compare_api and compare_abi.
check_suppressions() {

    : > "$WORK/allowed"
    [ -f "$SUPPRESSION_FILE" ] || return 0

    python3 -I - "$SUPPRESSION_FILE" "$BASELINE_DIR" "$WORK/allowed" << 'PYEOF'
import glob, os, sys
import xml.etree.ElementTree as ET

sections = []
for line in open(sys.argv[1], encoding="utf-8"):
    line = line.strip()
    if not line or line[0] in "#;":
        continue
    if line[0] == "[":
        sections.append((line.strip("[] "), {}))
    elif "=" in line and sections:
        key, value = line.split("=", 1)
        sections[-1][1][key.strip()] = value.strip()

RESERVED = {"label", "type_kind", "name", "has_data_member_inserted_between"}
GROWS = {"label", "type_kind", "name", "has_data_member_inserted_at",
         "has_size_change"}
failed = False
names = set()


def fail(text):
    global failed
    failed = True
    sys.stderr.write("[ABI    ] FAIL: %s: %s\n" % (sys.argv[1], text))


# Its reserved room never gets another meaning: later members go behind it, and
# its size tells which there are (ov_app_plugin.h)
SIZED = {"ov_app_plugin_host"}
# (as the headers of the .0 release say it: written with the baseline)
library_only = set()
listed = os.path.join(sys.argv[2], "library_only.txt")
if os.path.exists(listed):
    with open(listed, encoding="utf-8") as file:
        library_only = set(file.read().split())

allowed = open(sys.argv[3], "w", encoding="utf-8")
# (the only ones without label and change_kind: what the compiler adds)
INSTRUMENTATION = {
    ("suppress_function", "^(__asan_|__ubsan_|__tsan_|__lsan_|__sanitizer_|"
     "__sancov_|__gcov_|__llvm_profile_)"),
    ("suppress_variable", "^(__[A-Z0-9_]+_LD_(VERSION|EDITION)|__asan_|"
     "__ubsan_|__tsan_|__gcov_)"),
}
for kind, has in sections:
    added = {"suppress_function": "added-function",
             "suppress_variable": "added-variable"}.get(kind)
    if kind == "allow_api" or (added and "change_kind" in has):
        what = "%s %s" % (kind, has.get("name") or has.get("name_regexp"))
        if len(has.get("label", "")) < 10:
            fail("%s has no label with the reason" % what)
        elif added and has["change_kind"] != added:
            fail("%s: change_kind is not %s" % (what, added))
        elif "name" in has:
            allowed.write("%s %s\n" % (
                added.split("-")[1] if added else "api", has["name"]))
        elif added and "name_regexp" in has:
            allowed.write("symbols %s\n" % has["name_regexp"])
        else:
            fail("%s: which one?" % what)
        continue
    if kind == "allow_nested":
        if len(has.get("label", "")) < 10:
            fail("allow_nested %s has no label with the reason" % has.get("name"))
        elif set(has) != {"label", "name", "member"}:
            fail("allow_nested %s: label, name and member, see abi/abignore" %
                 has.get("name"))
        else:
            allowed.write("nested %s %s\n" % (has["name"], has["member"]))
        continue
    if kind != "suppress_type":
        if set(has) != {"name_regexp"} or \
                (kind, has["name_regexp"]) not in INSTRUMENTATION:
            fail("[%s] %s: a form which is not known, it might hide anything" %
                 (kind, has.get("name") or has.get("name_regexp") or
                  ", ".join(sorted(has))))
        continue
    name = has.get("name", "?")
    reserved = "".join(has.get("has_data_member_inserted_between", "").split())
    if len(has.get("label", "")) < 10:
        fail("suppress_type %s has no label with the reason" % name)
    if name != "?" and reserved == "{offset_of(reserved),end}" and \
            not set(has) - RESERVED:
        if name in SIZED:
            fail("suppress_type %s: its reserved room stays, a member goes "
                 "behind it" % name)
        allowed.write("room %s\n" % name)
        continue
    names.add(name)
    if name == "?" or has.get("has_data_member_inserted_at") != "end" or \
            set(has) - GROWS:
        fail("suppress_type %s: neither the use of reserved room nor a "
             "growth at the end, see abi/abignore" % name)
    # one a caller has on its stack is written to behind its end
    elif name not in SIZED and name not in library_only:
        fail("suppress_type %s: no public header of the .0 release says that it "
             "is allocated by the library only, it cannot grow" % name)

# passed by value, or part of another type: others know its size
files = sorted(glob.glob(os.path.join(sys.argv[2], "*.abi"))) if names else []
for path in files:
    root = ET.parse(path).getroot()
    ids = {}
    for e in root.iter():
        if e.tag in ("class-decl", "union-decl", "typedef-decl") and \
                e.get("name") in names:
            ids[e.get("id")] = e.get("name")
    grown = True
    while grown:
        grown = False
        for e in root.iter():
            if e.tag in ("typedef-decl", "qualified-type-def") and \
                    e.get("type-id") in ids and e.get("id") not in ids:
                ids[e.get("id")] = ids[e.get("type-id")]
                grown = True
    for e in root.iter():
        if e.tag in ("parameter", "return", "var-decl", "array-type-def") and \
                e.get("type-id") in ids:
            fail("%s is passed by value or embedded (%s, %s): it cannot grow"
                 % (ids[e.get("type-id")], os.path.basename(path), e.tag))
sys.exit(1 if failed else 0)
PYEOF
}

# compare_abi: the .abi files of the baseline to the libraries. Sets CHECKED_ABI
compare_abi() {

    local failed=0
    local ref base so

    # (compare_syms tells what was added)
    local args=(--no-added-syms)
    if [ -f "$SUPPRESSION_FILE" ]; then
        args+=(--suppressions "$SUPPRESSION_FILE")
    fi

    if [ ! -e "$BASELINE_DIR/types.abi" ]; then
        echo "[ABI    ] FAIL: no types.abi in $BASELINE_DIR" >&2
        failed=1
    fi

    for ref in "$BASELINE_DIR"/*.abi; do
        base="$(basename "$ref" .abi)"
        if [ "$base" = types ]; then
            write_types "$WORK/types.abi" || { failed=1; continue; }
            python3 -I "$ROOT/scripts/api_names.py" --members "$ref" \
                "$WORK/types.abi" || failed=1
        else
            so="$LIB_DIR/$base.so"
            # (told by compare_syms)
            [ -e "$so" ] || continue

            CHECKED_ABI=$((CHECKED_ABI + 1))

            if ! write_abi "$so" "$WORK/$base.abi"; then
                failed=1
                continue
            fi
        fi

        # room of the callbacks within a struct was used: it is looked at here,
        # abidiff gets the names of those which did not change otherwise
        local nested="" name
        nested="$(python3 -I "$ROOT/scripts/api_names.py" --nested \
            "$WORK/allowed" "$ref" "$WORK/$base.abi")" || failed=1
        for name in $nested; do
            printf '[suppress_type]\n  type_kind = struct\n  name = %s\n' "$name"
        done > "$WORK/nested"

        local rc=0
        local out=""
        out="$(abidiff ${args[@]+"${args[@]}"} \
            ${nested:+--suppressions "$WORK/nested"} \
            "$ref" "$WORK/$base.abi" 2>&1)" || rc=$?

        # (bitmask: 1 error, 2 usage error, 4 ABI change, 8 ABI change which
        # is known to be incompatible)
        if [ "$rc" -ne 0 ]; then
            echo "[ABI    ] FAIL: ABI change in $base (abidiff: $rc):" >&2
            printf '%s\n' "$out" >&2
            failed=1
        fi
    done

    return "$failed"
}

# not_allowed: of the added symbols on stdin those abi/abignore does not allow. A
# pattern is for internal symbols: a name a public header has is not allowed by one
not_allowed() {
    python3 -I -c '
import os, re, sys
names, patterns, public = set(), [], set()
for line in open(sys.argv[1], encoding="utf-8"):
    kind, value = line.rstrip("\n").split(" ", 1)
    if kind in ("function", "variable"):
        names.add(value)
    elif kind == "symbols":
        patterns.append(re.compile(value))
for directory, _, files in os.walk(sys.argv[2]):
    for name in files:
        if name.endswith(".h"):
            with open(os.path.join(directory, name), encoding="utf-8",
                      errors="replace") as header:
                public.update(re.findall(r"\w+", header.read()))
for name in sys.stdin.read().split():
    if name not in names and (
            name in public or not any(p.search(name) for p in patterns)):
        print(name)
' "$WORK/allowed" "$WORK/headers"
}

# compare_api: macros, enums, names of types, prototypes, inline functions and
# includes of the public headers, in a line with long term support only: a new minor
# release may add and change them. What abi/abignore allows:
# - a new function or variable: its entry for the symbol (suppress_function,
#   suppress_variable), and no other one
# - anything else which is new, and what is there with another text (the value of a
#   macro, the body of an inline function, the includes of a header): allow_api
# - a name which is gone altogether: nothing, as a module does not compile any more
compare_api() {

    if [ ! -e "$BASELINE_DIR/api.txt" ]; then
        echo "[ABI    ] FAIL: no api.txt in $BASELINE_DIR" >&2
        return 1
    fi

    python3 -I "$ROOT/scripts/api_names.py" "$HEADERS_DIR" > "$WORK/api.txt" ||
        return 1

    python3 -I - "$BASELINE_DIR/api.txt" "$WORK/api.txt" "$WORK/allowed" << 'PYEOF'
import sys


def read(path):
    """{(kind, name): lines}"""
    found = {}
    with open(path, encoding="utf-8") as file:
        for line in file.read().splitlines():
            kind, name = line.split(" ", 2)[:2]
            # (a function stays one if its body goes to the header, or leaves it)
            kind = {"inline": "function"}.get(kind, kind)
            found.setdefault((kind, name), set()).add(line)
    return found


old, new = read(sys.argv[1]), read(sys.argv[2])
with open(sys.argv[3], encoding="utf-8") as file:
    allowed = {tuple(line.rstrip("\n").split(" ", 1)) for line in file}

gone, changed = [], []
for key in sorted(set(old) | set(new)):
    kind, name = key
    before, now = old.get(key, set()), new.get(key, set())
    if before == now:
        continue
    if not now:
        gone += sorted(before)
        continue
    # (an inline function has no symbol which abidiff could tell)
    symbol = not before and any(line.startswith(("function ", "variable "))
                                for line in now)
    if (kind if symbol else "api", name) not in allowed:
        changed += ["- " + line for line in sorted(before - now)]
        changed += ["+ " + line for line in sorted(now - before)]

if gone:
    sys.stderr.write("[ABI    ] FAIL: gone from the public headers, which no "
                     "entry of abi/abignore allows:\n")
    sys.stderr.writelines("           - %s\n" % line for line in gone)
if changed:
    sys.stderr.write("[ABI    ] FAIL: the public headers changed (- before, + "
                     "now), see abi/abignore:\n")
    sys.stderr.writelines("           %s\n" % line for line in changed)
sys.exit(1 if gone or changed else 0)
PYEOF
}

# compare_syms: the exported symbols, on each system. Sets CHECKED_SYMS
compare_syms() {

    local failed=0
    local ref base so removed added

    for ref in "$BASELINE_DIR"/*.syms; do
        base="$(basename "$ref" .syms)"
        so="$LIB_DIR/$base.so"
        if [ ! -e "$so" ]; then
            echo "[ABI    ] FAIL: baseline library removed: $base.so" >&2
            failed=1
            continue
        fi

        export_symbols "$so" > "$WORK/$base.syms"
        removed="$(comm -23 "$ref" "$WORK/$base.syms")"
        added="$(comm -13 "$ref" "$WORK/$base.syms" | not_allowed)"
        CHECKED_SYMS=$((CHECKED_SYMS + 1))

        if [ -n "$removed" ]; then
            echo "[ABI    ] FAIL: removed exported symbols in $base:" >&2
            printf '%s\n' "$removed" | sed 's/^/           - /' >&2
            failed=1
        fi
        if [ -n "$added" ]; then
            if [ "$STRICT" -eq 1 ]; then
                echo "[ABI    ] FAIL: added exported symbols in $base, which a module may use, and does not start with an earlier patch then:" >&2
                printf '%s\n' "$added" | sed 's/^/           + /' >&2
                failed=1
            else
                echo "[ABI    ] INFO: added exported symbols in $base:"
                printf '%s\n' "$added" | sed 's/^/           + /'
            fi
        fi
    done

    while IFS= read -r so; do
        base="$(basename "$so" .so)"
        [ ! -e "$BASELINE_DIR/$base.syms" ] || continue
        if [ "$STRICT" -eq 1 ]; then
            echo "[ABI    ] FAIL: added library: $base.so" >&2
            failed=1
        else
            echo "[ABI    ] INFO: added library: $base.so"
        fi
    done < <(collect_libs "$LIB_DIR" abi)

    return "$failed"
}

cmd_check() {
    check_visibility || return 1

    if ! compgen -G "$BASELINE_DIR/*.syms" > /dev/null 2>&1; then
        if [ "$REQUIRE_BASELINE" -eq 1 ]; then
            echo "[ABI    ] FAIL: no ABI baseline found in $BASELINE_DIR (--require-baseline)" >&2
            return 1
        fi
        echo "[ABI    ] NOTE: no baseline in $BASELINE_DIR yet (run 'make abi-baseline' when an LTS line is cut, see RELEASE_POLICY.md)"
        return 0
    fi

    local of with_abi=0 same_line=1
    of="$(baseline_value version)"
    if [ "${of%.*}" != "${VERSION%.*}" ]; then
        same_line=0
    fi
    if compgen -G "$BASELINE_DIR/*.abi" > /dev/null 2>&1 &&
        command -v abidiff > /dev/null 2>&1; then
        with_abi=1
    fi

    # a line with long term support: nothing is added by a patch release
    if [ "$same_line" -eq 1 ] && is_lts; then
        STRICT=1
        if [ "$of" != "${VERSION%.*}.0" ]; then
            echo "[ABI    ] FAIL: the baseline of an LTS line is the one of ${VERSION%.*}.0, not of ${of:-?}" >&2
            return 1
        fi
    fi

    if [ "$REQUIRE_BASELINE" -eq 1 ]; then
        if [ "$same_line" -eq 0 ]; then
            echo "[ABI    ] FAIL: the baseline is the one of ${of:-?}, not of ${VERSION%.*} (--require-baseline)" >&2
            return 1
        fi
        if [ "$with_abi" -eq 0 ]; then
            echo "[ABI    ] FAIL: no .abi files in $BASELINE_DIR, or no abidiff (abigail-tools): the types are not compared (--require-baseline)" >&2
            return 1
        fi
    fi

    local distro
    distro="$(baseline_value distribution)"
    if [ "$distro" != "$(distribution)" ]; then
        echo "[ABI    ] NOTE: baseline made on $distro: a type of another library (OpenSSL, libsrtp2) may differ here"
    fi

    prepare || return 1

    local failed=0
    CHECKED_ABI=0
    CHECKED_SYMS=0

    check_suppressions || failed=1
    compare_syms || failed=1
    if [ "$STRICT" -eq 1 ]; then
        compare_api || failed=1
    fi
    if [ "$with_abi" -eq 1 ]; then
        compare_abi || failed=1
    else
        echo "[ABI    ] NOTE: no .abi files or no abidiff: only the symbols are compared"
    fi

    if [ "$failed" -ne 0 ]; then
        if [ "$same_line" -eq 0 ]; then
            echo "[ABI    ] NOTE: the ABI is not the one of ${of:-?}: fine for $VERSION, another minor release"
            return 0
        fi
        return 1
    fi

    echo "[ABI    ] check OK (abidiff: $CHECKED_ABI, syms: $CHECKED_SYMS)"
    return 0
}

case "$CMD" in
    visibility)
        check_visibility
        ;;
    baseline)
        cmd_baseline
        ;;
    check)
        cmd_check
        ;;
    *)
        echo "usage: $0 visibility|baseline|check [options]" >&2
        exit 2
        ;;
esac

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
#       Tests scripts/check_abi.sh: tiny libraries, changed as a patch release
#       must not (a struct which grows, a member inserted, a parameter added, a
#       function removed) and as it may (a function added, a struct nobody else
#       sees), with types only a plugin uses, and with the helpers of tests. Run
#       by scripts/ci.sh abi and lint, by hand: scripts/test_abi.sh
#
#       Needs abidw and abidiff (abigail-tools): without them, or not on Linux,
#       only what the text of the headers and the symbols tell is tested, the rest
#       is skipped, but not in the CI (CI=true).
#
#       ------------------------------------------------------------------------

set -u

SOURCE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CHECK="${OV_CHECK_ABI:-$SOURCE/check_abi.sh}"

TMP="$(mktemp -d "${TMPDIR:-/tmp}/ov_test_abi.XXXXXX")"
trap 'rm -rf -- "${TMP:?}"' EXIT
cd "$TMP" || exit 1

# 4.7 of the tests is no line with long term support, 5.7 is one
echo 5.7 > "$TMP/lts_lines"
export OV_LTS_LINES="$TMP/lts_lines"

failed=0

SONAME=-Wl,-soname,libov_x2.so.4
[ "$(uname -s)" = Linux ] || SONAME=""

# library DIRECTORY HEADER SOURCE: libov_x2.so, with a public header
function library() {

    mkdir -p "$1/include" "$1/lib"
    printf '#pragma GCC visibility push(default)\n%s\n#pragma GCC visibility pop\n' \
        "$2" > "$1/include/ov_x.h"
    printf '#include "ov_x.h"\n%s\n' "$3" > "$1/ov_x.c"
    "${CC:-gcc}" ${FLAGS--g} -fPIC -shared -fvisibility=hidden \
        -I"$1/include" "$1/ov_x.c" ${SONAME:+"$SONAME"} \
        -o "$1/lib/libov_x2.so"
}

# abi COMMAND DIRECTORY OPTIONS...
function abi() {
    local COMMAND="$1" DIRECTORY="$2"
    shift 2
    bash "$CHECK" "$COMMAND" --lib-dir "$DIRECTORY/lib" \
        --headers-dir "$DIRECTORY/include" --baseline-dir "$TMP/$N/abi" \
        --suppression "$TMP/$N/abignore" --version 4.7.0 \
        "$@" > "$TMP/$N/log" 2>&1
}

N=0

# old HEADER SOURCE: the library of the baseline, of a new case
function old() {
    N=$((N + 1))
    mkdir "$TMP/$N"
    library "$TMP/$N/old" "$1" "$2"
    abi baseline "$TMP/$N/old" || expect 0 1 "the baseline is written"
}

function new() {
    library "$TMP/$N/new" "$1" "$2"
}

function expect() {
    if [ "$1" != "$2" ]; then
        echo "[TEST   ] FAIL: check_abi.sh: $3 (exit code $2)" >&2
        sed 's/^/          /' "$TMP/$N/log" >&2
        failed=1
    fi
}

# check EXIT_CODE WHAT OPTIONS...
function check() {
    local EXPECTED="$1" WHAT="$2" RC=0
    shift 2
    abi check "$TMP/$N/new" --version 4.7.1 "$@" || RC=1
    expect "$EXPECTED" "$RC" "$WHAT"
}

# told TEXT WHAT: in the last log
function told() {
    grep -qF -- "$1" "$TMP/$N/log" || expect 0 1 "$2: not told '$1'"
}

#-------------------------------------------------------------------------------

# What the text of the headers and the symbols tell, in a line with long term
# support. Without abidiff as well

# lts_text EXIT_CODE WHAT HEADER SOURCE
function lts_text() {
    new "$3" "$4"
    check "$1" "LTS line: $2" --version 5.7.3
}

# allow_nothing, allow_api NAME, allow_symbol function|variable NAME: abignore
function allow_nothing() {
    echo "# nothing" > "$TMP/$N/abignore"
}

function allow_api() {
    printf '[allow_api]\n  label = 5.7.3: tested, with a reason\n  name = %s\n' \
        "$1" > "$TMP/$N/abignore"
}

function allow_symbol() {
    printf '[suppress_%s]\n  label = 5.7.3: tested, with a reason\n  name = %s\n  change_kind = added-%s\n' \
        "$1" "$2" "$1" > "$TMP/$N/abignore"
}

TEXT='#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct ov_x_item { int a; };
#define OV_X_LIMIT 16
#ifdef OV_X_SMALL
#define OV_X_ROOM 1
#else
#define OV_X_ROOM 2
#endif
/* the size; of a } brace */
static inline size_t ov_x_size(size_t size) {
#if OV_X_LIMIT > 8
    if (size > OV_X_LIMIT) { /* "too" large */
#else
    if (size) {
#endif
        return OV_X_LIMIT;
    }
    return size + sizeof("{ /* text */");
}
int ov_x_get(void);
void (*ov_x_handler(int (*callback)(int a)))(int);
int ov_x_call(int (*callback)(int a), int b);
extern const int ov_x_count;
#ifdef __cplusplus
}
#endif'
# (exported, whatever the header has)
EXPORTED='__attribute__((visibility("default")))'
TEXT_C="$EXPORTED int ov_x_get(void);
$EXPORTED int ov_x_call(int (*callback)(int a), int b);
$EXPORTED extern const int ov_x_count;
int ov_x_get(void) { return 1; }
void (*ov_x_handler(int (*callback)(int a)))(int) { (void)callback; return 0; }
int ov_x_call(int (*callback)(int a), int b) { return callback(b); }
const int ov_x_count = 3;"

N=$((N + 1))
mkdir "$TMP/$N"
library "$TMP/$N/old" "$TEXT" "$TEXT_C"
RC=0
abi baseline "$TMP/$N/old" --version 5.7.0 || RC=1
expect 0 "$RC" "the baseline of the text of the headers"

lts_text 0 "nothing changed, inline functions and prototypes" "$TEXT" "$TEXT_C"
lts_text 0 "comments and whitespace of an inline function" \
    "$(sed -e 's,/\* "too" large \*/,// } large,' -e 's/^    return/  return/' \
        -e 's/(size_t size)/( size_t  size )/' -e 's/^#if OV_X/#  if  OV_X/' \
        <<< "$TEXT")" "$TEXT_C"

# text_changed OLD_TEXT NEW_TEXT NAME WHAT: refused, but for a reason
function text_changed() {
    [ "${TEXT/"$1"/$2}" != "$TEXT" ] || expect 0 1 "$4: there is no $1"
    allow_nothing
    lts_text 1 "$4" "${TEXT/"$1"/$2}" "$TEXT_C"
    told "$3" "$4"
    allow_api ov_x_other
    check 1 "LTS line: $4, the reason is for another name" --version 5.7.3
    allow_api "$3"
    check 0 "LTS line: $4, with the reason" --version 5.7.3
}
text_changed 'return size +' 'return size -' ov_x_size \
    "the body of an inline function changed"
text_changed '{ /* text */' '{ /* test */' ov_x_size \
    "a string within an inline function changed"
text_changed '#if OV_X_LIMIT > 8' '#if OV_X_LIMIT > 9' ov_x_size \
    "an #if within an inline function changed"
text_changed 'ov_x_size(size_t' 'ov_x_size(unsigned long' ov_x_size \
    "the parameter of an inline function changed"
text_changed '#define OV_X_LIMIT 16' \
    $'#ifndef OV_X_SMALL\n#define OV_X_LIMIT 16\n#endif' OV_X_LIMIT \
    "a macro moved into an #ifdef"
text_changed '#ifdef OV_X_SMALL' '#ifndef OV_X_SMALL' OV_X_ROOM \
    "the condition of a macro changed"
text_changed 'int ov_x_get(void);' $'#ifndef OV_X_SMALL\nint ov_x_get(void);\n#endif' \
    ov_x_get "a prototype moved into an #ifdef"
text_changed '#include <stdint.h>' '' ov_x.h "an include removed"
text_changed '#include <stdint.h>' $'#include <stdint.h>\n#include <errno.h>' ov_x.h \
    "an include added"
text_changed 'int ov_x_get(void);' \
    $'int ov_x_get(void);\nstatic inline int ov_x_two(void) { return 2; }' ov_x_two \
    "an inline function added"

# text_gone TEXT NAME WHAT: no reason is enough. The symbols are still there
function text_gone() {
    allow_nothing
    lts_text 1 "$3" "${TEXT/"$1"/}" "$TEXT_C"
    told "gone from the public headers" "$3"
    allow_api "$2"
    check 1 "LTS line: $3, with allow_api" --version 5.7.3
    told "gone from the public headers" "$3, with allow_api"
    allow_symbol function "$2"
    check 1 "LTS line: $3, with suppress_function" --version 5.7.3
}
text_gone 'int ov_x_get(void);' ov_x_get "a prototype removed"
text_gone 'int ov_x_call(int (*callback)(int a), int b);' ov_x_call \
    "a prototype with a callback removed"
text_gone 'extern const int ov_x_count;' ov_x_count \
    "the declaration of a variable removed"
text_gone "$(sed -n '/^static inline/,/^}/p' <<< "$TEXT")" ov_x_size \
    "an inline function removed"
allow_api OV_X_ROOM
lts_text 1 "a macro removed, with allow_api" \
    "$(grep -v 'define OV_X_ROOM' <<< "$TEXT")" "$TEXT_C"
told "gone from the public headers" "a macro removed, with allow_api"

# a symbol which is gone, one which is new
allow_api ov_x_get
lts_text 1 "a function removed, with allow_api" "${TEXT/int ov_x_get(void);/}" \
    "$(grep -v 'ov_x_get' <<< "$TEXT_C")"
told "removed exported symbols" "a function removed, with allow_api"
MORE_TEXT="$TEXT"$'\nint ov_x_more(void);'
MORE_TEXT_C="$TEXT_C int ov_x_more(void) { return 1; }"
allow_api ov_x_more
lts_text 1 "a function added, with allow_api" "$MORE_TEXT" "$MORE_TEXT_C"
told "added exported symbols" "the symbol of a function, with allow_api"
told "+ function ov_x_more" "the prototype of a function, with allow_api"
lts_text 1 "a symbol of no header added, with allow_api" "$TEXT" \
    "$TEXT_C $EXPORTED int ov_x_more(void); int ov_x_more(void) { return 1; }"
told "added exported symbols" "a symbol of no header, with allow_api"
allow_symbol function ov_x_more
lts_text 0 "a function added, one entry for symbol and prototype" \
    "$MORE_TEXT" "$MORE_TEXT_C"
allow_symbol variable ov_x_more
check 1 "LTS line: a function added, with the entry of a variable" --version 5.7.3
allow_symbol variable ov_x_total
lts_text 0 "a variable added, one entry for symbol and declaration" \
    "$TEXT"$'\nextern int ov_x_total;' "$TEXT_C int ov_x_total = 1;"
allow_symbol function ov_x_size
lts_text 1 "an inline function changed, with suppress_function" \
    "${TEXT/return size +/return size -}" "$TEXT_C"

# api_names.py --nested: room of the callbacks within a config, and nothing else.
# abi_of FIRST CALLBACKS LAST: a file as abidw writes it, with these members
function abi_of() {
    cat << EOF_ABI
<abi-corpus><abi-instr>
<type-decl name='int' size-in-bits='32' id='int'/>
<type-decl name='void' id='void'/>
<function-type size-in-bits='64' id='f'><return type-id='void'/></function-type>
<function-type size-in-bits='64' id='g'><parameter type-id='int'/><return type-id='void'/></function-type>
<pointer-type-def type-id='f' size-in-bits='64' id='pf'/>
<pointer-type-def type-id='g' size-in-bits='64' id='pg'/>
<array-type-def dimensions='1' type-id='pf' size-in-bits='256' id='room4'/>
<array-type-def dimensions='1' type-id='pf' size-in-bits='192' id='room3'/>
<array-type-def dimensions='1' type-id='int' size-in-bits='128' id='ints4'/>
<array-type-def dimensions='1' type-id='int' size-in-bits='96' id='ints3'/>
<class-decl name='__anonymous_struct__' size-in-bits='${4:-320}' is-struct='yes' is-anonymous='yes' id='cb'>$2</class-decl>
<class-decl name='ov_x_config' size-in-bits='512' is-struct='yes' naming-typedef-id='t' id='c'>
$1$(member 64 callbacks cb)$3
</class-decl>
<typedef-decl name='ov_x_config' type-id='c' id='t'/>
</abi-instr></abi-corpus>
EOF_ABI
}

# member OFFSET NAME TYPE
function member() {
    printf "<data-member access='public' layout-offset-in-bits='%s'><var-decl name='%s' type-id='%s' visibility='default'/></data-member>" "$@"
}

# room EXIT_CODE WHAT FIRST CALLBACKS LAST [SIZE]: allowed by $ENTRY
function room() {
    local EXPECTED="$1" WHAT="$2" RC=0
    shift 2
    abi_of "$@" > "$TMP/$N/new.abi"
    printf '%s\n' "$ENTRY" > "$TMP/$N/entries"
    python3 -I "$SOURCE/api_names.py" --nested "$TMP/$N/entries" \
        "$TMP/$N/old.abi" "$TMP/$N/new.abi" > "$TMP/$N/log" 2>&1 || RC=1
    expect "$EXPECTED" "$RC" "$WHAT"
    [ "$RC" != 0 ] || [ "$(cat "$TMP/$N/log")" = ov_x_config ] ||
        expect 0 1 "$WHAT: the struct is not named"
}
A="$(member 0 a int)"
ROOM="$(member 384 reserved ints4)"
START="$(member 0 start pf)"
STOP="$(member 64 stop pg)"
abi_of "$A" "$START$(member 64 reserved room4)" "$ROOM" > "$TMP/$N/old.abi"
ENTRY="nested ov_x_config callbacks"
room 0 "nothing changed" "$A" "$START$(member 64 reserved room4)" "$ROOM"
USED="$START$STOP$(member 128 reserved room3)"
room 0 "room of the callbacks is used" "$A" "$USED" "$ROOM"
room 1 "another member has another name" "$(member 0 b int)" "$USED" "$ROOM"
room 1 "another member has another type" "$(member 0 a pf)" "$USED" "$ROOM"
room 1 "a callback has another parameter" "$A" \
    "$(member 0 start pg)$STOP$(member 128 reserved room3)" "$ROOM"
room 1 "a callback moved" "$A" \
    "$(member 0 stop pg)$(member 64 start pf)$(member 128 reserved room3)" "$ROOM"
room 1 "the callbacks grew" "$A" "$START$STOP$(member 128 reserved room4)" \
    "$(member 448 reserved ints4)" 384
USED_BOTH="$(member 384 more int)$(member 416 reserved ints3)"
room 1 "room of the config is used as well" "$A" "$USED" "$USED_BOTH"
ENTRY="nested ov_x_config callbacks
room ov_x_config"
room 0 "room of the config is used as well, with its reason" "$A" "$USED" "$USED_BOTH"
ENTRY="nested ov_x_config other"
room 1 "the reason is for another member" "$A" "$USED" "$ROOM"

# the layouts of a baseline: a type which is only declared has none, and the
# length of an array is one
python3 -I - "$SOURCE" "$TMP" << 'EOF' || expect 0 1 "layouts of a baseline"
import importlib.util, sys
spec = importlib.util.spec_from_file_location("api_names", sys.argv[1] + "/api_names.py")
api_names = importlib.util.module_from_spec(spec)
sys.dont_write_bytecode = True
spec.loader.exec_module(api_names)


def layouts(length, declared):
    with open(sys.argv[2] + "/layout.abi", "w", encoding="utf-8") as file:
        file.write("""<abi-corpus>
<class-decl name='ov_a' is-declaration-only='yes' id='d1'/>
<class-decl name='ov_a' size-in-bits='256' id='c1'><data-member access='public'
 layout-offset-in-bits='0'><var-decl name='name' type-id='t1'/></data-member></class-decl>
<type-decl name='char' size-in-bits='8' id='b1'/>
<array-type-def dimensions='1' type-id='b1' id='t1'><subrange length='%s'
 type-id='b1' id='s1'/></array-type-def>
<typedef-decl name='ov_a_t' type-id='%s' id='n1'/>
</abi-corpus>""" % (length, declared))
    return api_names.layouts(sys.argv[2] + "/layout.abi")


assert layouts(32, "c1") != layouts(16, "c1"), "the length of an array"
assert "ov_a_t" not in layouts(32, "d1"), "a type which is only declared"
assert layouts(32, "d1")["ov_a"][0] == "256", "its definition"
EOF

if [ "$(uname -s)" != Linux ] || ! command -v abidiff > /dev/null 2>&1 ||
    ! command -v abidw > /dev/null 2>&1; then
    [ "$failed" != 0 ] ||
        echo "[TEST   ] PASS: check_abi.sh: what the text of the headers and the symbols tell"
    echo "[TEST   ] SKIPPED: check_abi.sh: the types, no abidiff here (abigail-tools)"
    [ "${CI:-}" != "true" ] || exit 1
    exit "$failed"
fi

#-------------------------------------------------------------------------------

CONFIG='typedef struct { int a; int b; } ov_x_config;'
BY_VALUE='int ov_x_create(ov_x_config c);'
BY_VALUE_C='int ov_x_create(ov_x_config c) { return c.a + c.b; }'
BY_POINTER='int ov_x_use(ov_x_config *c);'
BY_POINTER_C='int ov_x_use(ov_x_config *c) { return c->a + c->b; }'

old "$CONFIG $BY_VALUE" "$BY_VALUE_C"
new "$CONFIG $BY_VALUE" "$BY_VALUE_C"
check 0 "nothing changed"
check 0 "nothing changed, strict" --strict --require-baseline

abi baseline "$TMP/$N/old" && RC=0 || RC=1
expect 1 "$RC" "a baseline which is there is not overwritten"

new "$CONFIG $BY_VALUE int ov_x_more(void);" \
    "$BY_VALUE_C int ov_x_more(void) { return 1; }"
check 0 "a function added" --require-baseline
check 1 "a function added, strict" --strict

for FIELD in 'int c;' 'char path[4096];'; do
    new "typedef struct { int a; int b; $FIELD } ov_x_config; $BY_VALUE" \
        "$BY_VALUE_C"
    check 1 "a member ($FIELD) appended to a struct passed by value"
done

old "$CONFIG $BY_POINTER" "$BY_POINTER_C"
new "typedef struct { int a; int b; int c; } ov_x_config; $BY_POINTER" \
    "$BY_POINTER_C"
check 1 "a member appended to a struct the caller allocates"
new "typedef struct { long z; int a; int b; } ov_x_config; $BY_POINTER" \
    "$BY_POINTER_C"
check 1 "a member inserted"
RC=0
abi check "$TMP/$N/new" --version 4.8.0 || RC=1
expect 0 "$RC" "a member inserted, in the next minor release"
RC=0
abi check "$TMP/$N/new" --version 4.8.0 --require-baseline || RC=1
expect 1 "$RC" "the baseline of another minor release is none"
new "$CONFIG int ov_x_use(ov_x_config *c, int more);" \
    'int ov_x_use(ov_x_config *c, int more) { return c->a + c->b + more; }'
check 1 "a parameter added"
new "$CONFIG long ov_x_use(ov_x_config *c);" \
    'long ov_x_use(ov_x_config *c) { return c->a + c->b; }'
check 1 "another type returned"
new "$CONFIG int ov_x_other(ov_x_config *c);" \
    'int ov_x_other(ov_x_config *c) { return c->a; }'
check 1 "a function removed"
new "$CONFIG $BY_POINTER" "$BY_POINTER_C"
rm "$TMP/$N/new/lib/libov_x2.so"
library "$TMP/$N/new" "$CONFIG $BY_POINTER" "$BY_POINTER_C"
mv "$TMP/$N/new/lib/libov_x2.so" "$TMP/$N/new/lib/libov_y2.so"
check 1 "a library removed"
rm "$TMP/$N/new/lib/libov_y2.so"
FLAGS="" new "typedef struct { long z; int a; int b; } ov_x_config; $BY_POINTER" \
    "$BY_POINTER_C"
check 1 "a library without debug information, nothing can be compared"

# room which was reserved, used by a later version
old "typedef struct { int a; int b; long reserved[8]; } ov_x_config; $BY_VALUE" \
    "$BY_VALUE_C"
new "typedef struct { int a; int b; long c; long reserved[7]; } ov_x_config; $BY_VALUE" \
    "$BY_VALUE_C"
check 1 "reserved room is used, without a reason"
cat > "$TMP/$N/abignore" << 'EOF'
[suppress_type]
  label = 4.7.1 uses reserved[0] for c, 0 is the former behaviour
  type_kind = struct
  name = ov_x_config
  has_data_member_inserted_between = {offset_of(reserved), end}
EOF
check 0 "reserved room is used, with the reason"
new "typedef struct { int a; int b; long c; int d; int e; long reserved[6]; } ov_x_config; $BY_VALUE" \
    "$BY_VALUE_C"
check 0 "three members of reserved room are used, with the reason"
new "typedef struct { int a; int b; long c; long reserved[8]; } ov_x_config; $BY_VALUE" \
    "$BY_VALUE_C"
check 1 "a member is added before reserved room which stays as it is"
new "typedef struct { int a; long c; int b; long reserved[7]; } ov_x_config; $BY_VALUE" \
    "$BY_VALUE_C"
check 1 "a member is inserted, and reserved room is used"

# room of the callbacks, a struct without a name within the config, which has room
# of its own (as ov_merge_core_config)
# nested CALLBACKS ROOM: the header, CALLBACKS are the last members of the callbacks
function nested() {
    printf '#include <stdint.h>\ntypedef struct { int a; struct { void *userdata; int (*start)(void *userdata); %s } callbacks; %s } ov_x_config; int ov_x_use(ov_x_config *c);' \
        "$1" "$2"
}
NESTED_C='int ov_x_use(ov_x_config *c) { return c->a; }'
STOP='void (*stop)(void *userdata);'
ROOM='uint64_t reserved[8];'
old "$(nested 'void (*reserved[4])(void);' "$ROOM")" "$NESTED_C"
new "$(nested 'void (*reserved[4])(void);' "$ROOM")" "$NESTED_C"
check 0 "nothing changed, reserved room of callbacks"
new "$(nested "$STOP void (*reserved[3])(void);" "$ROOM")" "$NESTED_C"
check 1 "reserved room of callbacks is used, without a reason"
printf '[allow_nested]\n  label = 4.7.1: callbacks.stop, NULL is the former behaviour\n  name = ov_x_config\n  member = callbacks\n' \
    > "$TMP/$N/abignore"
check 0 "reserved room of callbacks is used, with the reason"
new "$(nested "$STOP void (*reserved[4])(void);" "$ROOM")" "$NESTED_C"
check 1 "callbacks grow, their reserved room stays as it is"
new "$(nested "$STOP void (*reserved[4])(void);" 'uint64_t reserved[7];')" "$NESTED_C"
check 1 "callbacks grow into the reserved room of the config"
new "$(nested "$STOP void (*reserved[3])(void);" 'long c; uint64_t reserved[7];')" \
    "$NESTED_C"
check 1 "both reserved rooms are used, the reason is for the one of the callbacks"
cat >> "$TMP/$N/abignore" << 'EOF_ENTRY'
[suppress_type]
  label = 4.7.1 uses reserved[0] for c, 0 is the former behaviour
  type_kind = struct
  name = ov_x_config
  has_data_member_inserted_between = {offset_of(reserved), end}
EOF_ENTRY
check 0 "both reserved rooms are used, with the reasons"

# a struct which others know by its name only
OPAQUE='typedef struct ov_x ov_x; int ov_x_get(ov_x *x);'
old "$OPAQUE" 'struct ov_x { int a; }; int ov_x_get(ov_x *x) { return x->a; }'
new "$OPAQUE" \
    'struct ov_x { long b; int a; }; int ov_x_get(ov_x *x) { return x->a; }'
check 0 "a member of a private struct inserted"

# a struct which only the library allocates, which is told by abignore
STATE='typedef struct { int a; } ov_x_state;'
GET='const ov_x_state *ov_x_get(void);'
GET_C='static ov_x_state state; const ov_x_state *ov_x_get(void) { return &state; }'
GROWN='typedef struct { int a; long b; } ov_x_state;'
old "$STATE /* Allocated by the
 * library only: members are appended. */ $GET" "$GET_C"
new "$GROWN $GET" "$GET_C"
check 1 "a struct of the library grows, without a reason"

# allow NAME LABEL POSITION
function allow() {
    printf '[suppress_type]\n  label = %s\n  type_kind = struct\n' "$2"
    printf '  name = %s\n  has_data_member_inserted_at = %s\n' "$1" "$3"
    printf '  has_size_change = yes\n'
}
allow ov_x_state "allocated by the library only" end > "$TMP/$N/abignore"
check 0 "a struct of the library grows, with the reason"
allow ov_x_state "" end > "$TMP/$N/abignore"
check 1 "a suppression without a reason"
allow ov_x_state "allocated by the library only" 0 > "$TMP/$N/abignore"
check 1 "a suppression of a member which is not at the end"
allow ov_x_state "allocated by the library only" end > "$TMP/$N/abignore"
new "typedef struct { long b; int a; } ov_x_state; $GET" "$GET_C"
check 1 "a member inserted, the suppression is for the end only"
# grows EXIT_CODE WHAT HEADER: with the header of the .0 release given
function grows() {
    old "$3 $GET" "$GET_C"
    new "/* Allocated by the library only */ $GROWN $GET" "$GET_C"
    allow ov_x_state "allocated by the library only" end > "$TMP/$N/abignore"
    check "$1" "$2"
}
grows 0 "a struct of the library grows, its comment is before it" \
    "/* Allocated by the library only */ $STATE"
grows 1 "a struct grows, the patch says that nobody else allocates it" "$STATE"
grows 1 "a struct grows, the comment is the one of another struct" \
    "/* Allocated by the library only */ struct ov_x_other { int a; }; $STATE"
grows 1 "a struct grows, the comment is the one of the next struct" "$STATE

/** Allocated by the library only */
struct ov_x_other { int a; };"

old "$CONFIG $BY_VALUE" "$BY_VALUE_C"
new "typedef struct { int a; int b; int c; } ov_x_config; $BY_VALUE" \
    "$BY_VALUE_C"
allow ov_x_config "allocated by the library only" end > "$TMP/$N/abignore"
check 1 "a suppression of a struct which is passed by value"

# a line with long term support: a patch adds nothing a module could use, as a
# module built with it is installed with X.Y.0 as well
ENUM=$'enum ov_x_state { OV_X_ON, OV_X_OFF };\n#define OV_X_LIMIT (1 << 4) /* bytes */\nint ov_x_state(enum ov_x_state s);'
ENUM_C='int ov_x_state(enum ov_x_state s) { return (int)s + OV_X_LIMIT; }'
N=$((N + 1))
mkdir "$TMP/$N"
library "$TMP/$N/old" "$ENUM" "$ENUM_C"
RC=0
abi baseline "$TMP/$N/old" --version 5.7.3 || RC=1
expect 1 "$RC" "a baseline of a patch release of an LTS line"
RC=0
abi baseline "$TMP/$N/old" --version 5.7.0 || RC=1
expect 0 "$RC" "the baseline of an LTS line"

# lts EXIT_CODE WHAT HEADER SOURCE
function lts() {
    new "$3" "$4"
    check "$1" "LTS line: $2" --version 5.7.3 --require-baseline
}
lts 0 "nothing changed" "$ENUM" "$ENUM_C"
lts 0 "a comment changed" "${ENUM/bytes/octets}" "$ENUM_C"
MORE='int ov_x_more(void);'
MORE_C='int ov_x_more(void) { return 1; }'
lts 1 "a function added" "$ENUM $MORE" "$ENUM_C $MORE_C"
check 0 "a function added, in the next minor release" --version 5.8.0
lts 1 "a variable added" "$ENUM extern int ov_x_count;" \
    "$ENUM_C int ov_x_count = 1;"
lts 1 "a value of an enum added" "${ENUM/OV_X_OFF/OV_X_OFF, OV_X_LOST}" "$ENUM_C"
lts 1 "a macro added" "$ENUM"$'\n#define OV_X_NEW 1\n' "$ENUM_C"
lts 1 "a macro changed" "${ENUM/<< 4/<< 5}" "$ENUM_C"
printf '[allow_api]\n  label = 5.7.3: a module has no use for it\n  name = OV_X_LIMIT\n' \
    > "$TMP/$N/abignore"
check 0 "LTS line: a macro changed, with the reason" --version 5.7.3
lts 0 "nothing changed, with a reason nobody needs" "$ENUM" "$ENUM_C"
cp "$TMP/$N/new/lib/libov_x2.so" "$TMP/$N/new/lib/libov_y2.so"
check 1 "LTS line: a library added" --version 5.7.3
check 0 "a library added, in the next minor release" --version 5.8.0
rm "$TMP/$N/new/lib/libov_y2.so"
check 0 "nothing changed, before the forms which are not known" --version 5.7.3
for FORM in '[suppress_function]\n  name = ov_x_more' \
    '[suppress_file]\n  file_name_regexp = .*' \
    '[suppress_function]\n  name_regexp = .*'; do
    printf "$FORM\n" > "$TMP/$N/abignore"
    check 1 "a suppression of a form which is not known" --version 5.7.3
done

# added KEY VALUE LABEL
function added() {
    printf '[suppress_function]\n  label = %s\n  %s = %s\n  change_kind = added-function\n' \
        "$3" "$1" "$2" > "$TMP/$N/abignore"
}
added name ov_x_more "5.7.3: needed by a test only"
lts 0 "a function added, with the reason" "$ENUM $MORE" "$ENUM_C $MORE_C"
added name ov_x_more ""
check 1 "LTS line: a function added, without a reason" --version 5.7.3
added name ov_x_mor "5.7.3: needed by a test only"
check 1 "LTS line: another function added than the one with a reason" \
    --version 5.7.3
cp "$SOURCE/../abi/abignore" "$TMP/$N/abignore"
check 1 "LTS line: a function added, with the abignore of openvocs" \
    --version 5.7.3
INTERNAL='__attribute__((visibility("default"))) int ov_x_internal_get(void);'
INTERNAL_C='int ov_x_internal_get(void) { return 1; }'
lts 0 "an internal function added, in no public header" "$ENUM" \
    "$ENUM_C $INTERNAL $INTERNAL_C"
lts 1 "an internal function added to a public header" "$ENUM $INTERNAL" \
    "$ENUM_C $INTERNAL_C"

# types no function of the library uses: what a plugin fills, or a payload
PLUGIN='typedef struct { int size; int (*start)(int a); } ov_x_plugin; union ov_x_value { int number; void *pointer; }; struct ov_x_mixed { int kind; union { int small; long large; } as; };'
PAYLOAD='/* Allocated by the library only */ struct ov_x_payload { int a; int b; }; enum ov_x_kind { OV_X_A, OV_X_B };'
SINK='int ov_x_send(void *payload);'
SINK_C='int ov_x_send(void *payload) { return payload != 0; }'
N=$((N + 1))
mkdir "$TMP/$N"
library "$TMP/$N/old" "$PLUGIN $PAYLOAD $ENUM $SINK" "$ENUM_C $SINK_C"
RC=0
abi baseline "$TMP/$N/old" --version 5.7.0 || RC=1
expect 0 "$RC" "the baseline with types no function uses"
for TYPE in 'typedef-decl name=.ov_x_plugin.' 'class-decl name=.ov_x_payload.'; do
    grep -q "$TYPE" "$TMP/$N/abi/$(uname -m)/types.abi" && RC=0 || RC=1
    expect 0 "$RC" "a type no function uses is in the baseline ($TYPE)"
done
lts 0 "nothing changed, types no function uses" \
    "$PLUGIN $PAYLOAD $ENUM $SINK" "$ENUM_C $SINK_C"
# changed OLD_TEXT NEW_TEXT WHAT: in the headers. By a patch, of any line
function changed() {
    local HEADER="$PLUGIN $PAYLOAD $ENUM $SINK"
    lts 1 "$3" "${HEADER/"$1"/$2}" "$ENUM_C $SINK_C"
    sed -i 's/^version: .*/version: 4.7.0/' "$TMP/$N/abi/$(uname -m)/BASELINE"
    check 1 "$3, no LTS line"
    sed -i 's/^version: .*/version: 5.7.0/' "$TMP/$N/abi/$(uname -m)/BASELINE"
}
changed 'int size;' 'int size; int more;' "a member inserted into the struct of a plugin"
changed 'int size;' 'int bytes;' "a member with another name"
changed 'int number;' 'int number; float real;' "a member added to a union"
changed 'int small;' 'int small; float middle;' "a member added to a union within a struct"
changed '(int a); }' '(int a); int (*stop)(void); }' \
    "a member appended to the struct of a plugin"
changed '(*start)(int a)' '(*start)(int a, int b)' \
    "a parameter added to a function of a plugin"
changed 'OV_X_A, OV_X_B' 'OV_X_B, OV_X_A' "values of an enum no function uses swapped"
changed 'int a; int b; };' 'int b; int a; };' "members of a payload swapped"
changed "$PAYLOAD" '' "a type removed"
changed 'OV_X_ON, OV_X_OFF' 'OV_X_OFF, OV_X_ON' "the values of an enum swapped"
changed 'OV_X_ON, ' 'OV_X_ON = 3, ' "the value of an enum changed"
lts 0 "the same value of an enum, written another way" \
    "$PLUGIN $PAYLOAD ${ENUM/OV_X_ON, OV_X_OFF/OV_X_ON = 0x0, OV_X_OFF = (1 << 0)} $SINK" \
    "$ENUM_C $SINK_C"
lts 1 "a type added" "$PLUGIN $PAYLOAD $ENUM $SINK typedef long ov_x_new;" \
    "$ENUM_C $SINK_C"
printf '[suppress_type]\n  label = 5.7.3: only the library allocates it\n  type_kind = struct\n  name = ov_x_payload\n  has_data_member_inserted_at = end\n  has_size_change = yes\n' \
    > "$TMP/$N/abignore"
lts 0 "a type no function uses grows, with the reason" \
    "$PLUGIN ${PAYLOAD/int b;/int b; long c;} $ENUM $SINK" "$ENUM_C $SINK_C"
rm "$TMP/$N/abignore"
new "$PLUGIN $PAYLOAD $ENUM $SINK" "$ENUM_C $SINK_C"
echo 'typedef struct { ov_x_unknown a; } ov_x_broken;' >> "$TMP/$N/new/include/ov_x.h"
check 1 "a public header which does not compile" --version 5.7.3
mv "$TMP/$N/abi/$(uname -m)/types.abi" "$TMP/$N/types.abi"
lts 1 "a baseline without the types" "$PLUGIN $PAYLOAD $ENUM $SINK" \
    "$ENUM_C $SINK_C"
mv "$TMP/$N/types.abi" "$TMP/$N/abi/$(uname -m)/types.abi"

# a type which is not in the file is told
python3 -I - "$TMP/$N/abi/$(uname -m)/types.abi" "$TMP/$N/less.abi" << 'EOF'
import sys
text = open(sys.argv[1]).read()
open(sys.argv[2], "w").write(text.replace("ov_x_payload", "ov_x_other"))
EOF
python3 -I "$SOURCE/api_names.py" --verify "$TMP/$N/less.abi" \
    "$TMP/$N/old/include" 2> "$TMP/$N/log" && RC=0 || RC=1
expect 1 "$RC" "a type is missing in the baseline"
grep -q "struct ov_x_payload of a public header is not in" "$TMP/$N/log" ||
    expect 0 1 "the missing type is named"

# what is for tests or the development only: neither its library nor its headers
rm -rf "$TMP/$N/new"
new "$PLUGIN $PAYLOAD $ENUM $SINK" "$ENUM_C $SINK_C"
echo '#define OV_X_HELPER 1' > "$TMP/$N/new/include/ov_test_x.h"
echo 'struct ov_y { int a; };' > "$TMP/$N/new/include/ov_y_test_interface.h"
mkdir "$TMP/$N/new/include/ov_test"
echo '#define OV_X_RUN 1' > "$TMP/$N/new/include/ov_test/ov_test.h"
cp "$TMP/$N/new/lib/libov_x2.so" "$TMP/$N/new/lib/libov_test2.so"
mkdir "$TMP/$N/new/include/ov_source_file"
echo '#define OV_X_SOURCE 1' > "$TMP/$N/new/include/ov_source_file/ov_source_file.h"
cp "$TMP/$N/new/lib/libov_x2.so" "$TMP/$N/new/lib/libov_source_file2.so"
check 0 "LTS line: helpers of tests added" --version 5.7.3
rm -rf "$TMP/$N/abi"
abi baseline "$TMP/$N/new" --version 5.7.0
grep -rlE "OV_X_HELPER|OV_X_RUN|OV_X_SOURCE|ov_y" "$TMP/$N/abi" > "$TMP/$N/log"
find "$TMP/$N/abi" -name '*test*' -o -name '*source_file*' >> "$TMP/$N/log"
[ -e "$TMP/$N/abi/$(uname -m)/libov_x2.abi" ] || expect 0 1 "the baseline is there"
[ ! -s "$TMP/$N/log" ] || expect 0 1 "helpers of tests are in the baseline"

# the headers of openvocs: those which are left out are the ones which are not
# installed
sed -n 's/^[[:space:]]*\(testrun\.h|.*\.h\)) continue ;;.*/\1/p' \
    "$SOURCE/../makefiles/makefile_lib.mk" > "$TMP/not_installed"
[ -s "$TMP/not_installed" ] || expect 0 1 "the headers which are not installed"
N=$((N + 1))
mkdir -p "$TMP/$N/headers"
: > "$TMP/$N/log"
for DIRECTORY in "$SOURCE"/../src/lib/ov_*/include; do
    LIB="$(basename "$(dirname "$DIRECTORY")")"
    [ "$LIB" != ov_test ] || continue
    ln -s "$DIRECTORY" "$TMP/$N/headers/$LIB"
    for HEADER in "$DIRECTORY"/*.h; do
        # (the pattern of a case)
        eval "case \"\$(basename \"\$HEADER\")\" in $(cat "$TMP/not_installed")) ;;
            *) echo \"\$LIB/\$(basename \"\$HEADER\")\" ;; esac"
    done
done | LC_ALL=C sort > "$TMP/$N/installed"
[ -s "$TMP/$N/installed" ] || expect 0 1 "there are headers"
python3 -I "$SOURCE/api_names.py" --headers "$TMP/$N/public" "$TMP/$N/headers"
(cd "$TMP/$N/public" && find . -name '*.h' | sed 's,^\./,,') | LC_ALL=C sort |
    diff "$TMP/$N/installed" - > "$TMP/$N/log" 2>&1 ||
    expect 0 1 "the public headers are the ones which are installed"

# no baseline
N=$((N + 1))
mkdir "$TMP/$N"
new "$CONFIG $BY_VALUE" "$BY_VALUE_C"
check 0 "no baseline"
check 1 "no baseline, but it is required" --require-baseline

[ "$failed" = 0 ] && echo "[TEST   ] PASS: check_abi.sh: what is a change of the ABI, and what is none"
exit "$failed"

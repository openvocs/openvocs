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
#       A module is built once for a line with long term support: built with
#       X.Y.0 it runs with a later patch release, and built with a later one it
#       runs with X.Y.0. Another minor release may have other structs: with its
#       libraries the module does not start, and says which one is missing.
#
#           scripts/test_module_line.sh     (after make, by scripts/ci.sh abi)
#
#       The libraries are linked of the objects of build/, as X.Y.0, as
#       X.Y.<patch + 3> and as X.(Y+1).0, by the makefiles, with this line in abi/lts_lines. A
#       module (library, program, plugin of ov_app) is built with each of them
#       by the makefiles for modules, and run with the others. It finds what else ties a
#       module to one patch: names of files, versions within a library, the
#       bounds of the package. (That the libraries themselves stay the
#       same is up to scripts/check_abi.sh.)
#
#       ------------------------------------------------------------------------

set -euo pipefail

# plugins are loaded from directories only which nobody else may write to
umask 022
# (of scripts/ci.sh: the libraries of build/ would be found)
unset LD_LIBRARY_PATH DYLD_LIBRARY_PATH

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

if ! compgen -G "$ROOT/build/obj/ov_app/*.o" > /dev/null; then
    echo "[TEST   ] FAIL: test_module_line.sh: nothing is built, make first" >&2
    exit 1
fi

# A plugin is loaded only if nobody else may write to any directory above it:
# not below /tmp, nor below a checkout of the runner (umask 0)
BASE="$(python3 -I - "$ROOT/build" "$HOME" << 'EOF'
import os, sys

def trusted(path):
    while True:
        st = os.lstat(path)
        if st.st_mode & 0o022 or st.st_uid not in (0, os.geteuid()):
            return False
        if path == "/":
            return True
        path = os.path.dirname(path)

print(next((p for p in map(os.path.realpath, sys.argv[1:])
            if os.path.isdir(p) and trusted(p)), ""))
EOF
)"
if [ -z "$BASE" ]; then
    echo "[TEST   ] FAIL: test_module_line.sh: others may write to $ROOT/build and to $HOME, no plugin is loaded there" >&2
    exit 1
fi
TMP="$(mktemp -d "$BASE/ov_module_line.XXXXXX")"
trap 'rm -rf -- "${TMP:?}"' EXIT
chmod 0755 "$TMP"

VERSION="$(awk '/^OV_VERSION_(MAJOR|MINOR|PATCH) / { v = v s $3; s = "." }
    END { print v }' "$ROOT/makefiles/makefile_version.mk")"
LINE="${VERSION%.*}"
FIRST="$LINE.0"
LATER="$LINE.$((${VERSION##*.} + 3))"
NEXT="${LINE%.*}.$((${LINE#*.} + 1)).0"

# community VERSION: $TMP/VERSION/community, with the objects of build/
function community() {
    local TREE="$TMP/$1/community" LIB MINOR="${1#*.}"
    mkdir -p "$TREE/build/lib" "$TREE/abi"
    cp -R "$ROOT/makefiles" "$ROOT/scripts" "$TREE/"
    ln -s "$ROOT/src" "$ROOT/test" "$ROOT/resources" "$TREE/"
    ln -s "$ROOT/build/obj" "$ROOT/build/include" "$TREE/build/"
    echo "$LINE" > "$TREE/abi/lts_lines"
    echo 1 > "$TREE/.ov_build_id.txt"
    sed -e "s/^\(OV_VERSION_MINOR .*= *\)[0-9]*/\1${MINOR%.*}/" \
        -e "s/^\(OV_VERSION_PATCH .*= *\)[0-9]*/\1${1##*.}/" \
        "$ROOT/makefiles/makefile_version.mk" > "$TREE/makefiles/makefile_version.mk"
    for LIB in $LIBS; do
        make -s -C "$ROOT/src/lib/$LIB" OPENVOCS_ROOT="$TREE" \
            target_sources > "$TMP/log" 2>&1 || { cat "$TMP/log" >&2; return 1; }
    done
}

# module VERSION: $TMP/VERSION/module, built with this community
function module() {
    local MODULE="$TMP/$1/module" TARGET
    mkdir -p "$MODULE/makefiles" "$MODULE/ov_xmod/src" "$MODULE/ov_xmod/include"
    ln -s "../community" "$MODULE/community"

    cat > "$MODULE/makefiles/makefile_version.mk" << 'EOF'
OV_X_EDITION       := 1
OV_X_VERSION_MAJOR := 1
OV_X_VERSION_MINOR := 0
OV_X_VERSION_PATCH := 0
OV_VER_PREFIX      := OV_X
OV_VER_ROOT        := $(OV_X_ROOT)
include $(OPENVOCS_ROOT)/makefiles/makefile_module_version.mk
EOF
    cat > "$MODULE/ov_xmod/makefile" << 'EOF'
OV_MOD_PREFIX := OV_X
OV_MOD_ROOT   := $(OV_X_ROOT)
include $(OPENVOCS_ROOT)/makefiles/makefile_module_const.mk
OV_X_LIBS = -l ov_app$(OV_EDITION) -l ov_vocs_db$(OV_EDITION) \
    -l ov_net$(OV_EDITION) -l ov_value$(OV_EDITION) -l ov_base$(OV_EDITION) \
    -l ov_log$(OV_EDITION) -l ov_arch$(OV_EDITION)
include $(OPENVOCS_ROOT)/makefiles/makefile_module_targets.mk
bounds: ; @echo "$(OV_X_COMMUNITY) $(OV_X_COMMUNITY_NEXT)"
ifeq ($(shell uname), Linux)
RPATH_LINK = -Wl,-rpath-link,$(OPENVOCS_ROOT)/build/lib
endif
# the plugin is the shared library, as in the modules
program: $(OV_X_LIBDIR)/$(OV_X_SHARED_REAL)
	mkdir -p $(OV_X_PLUGINDIR)
	cp $< $(OV_X_PLUGINDIR)/ov_xmod.so
	chmod 0755 $(OV_X_PLUGINDIR) $(OV_X_PLUGINDIR)/ov_xmod.so
	$(CC) $(BUILD_DEFINITIONS) $(CFLAGS) -o $(OV_X_BUILDDIR)/ov_xprogram \
		../ov_xprogram.c $(LFLAGS) $(RPATH_LINK) -l ov_xmod1 -l ov_io$(OV_EDITION) $(OV_X_LIBS)
EOF
    cat > "$MODULE/ov_xmod/include/ov_xmod.h" << 'EOF'
#pragma GCC visibility push(default)
int ov_xmod_number(const char *json);
#pragma GCC visibility pop
EOF
    cat > "$MODULE/ov_xmod/src/ov_xmod.c" << 'EOF'
#include "../include/ov_xmod.h"

#include <ov_app/ov_app_plugin.h>
#include <ov_value/ov_value.h>

int ov_xmod_number(const char *json) {

    ov_value *value = ov_value_json_decode(json);
    int number = (int)ov_value_get_number(ov_value_pointer_get(value, "/n"));
    ov_value_free(value);
    return number;
}

static int created = 0;

static void *create(const ov_app_plugin_host *host, const ov_value *config) {

    return (host && config && (3 == ov_xmod_number("{\"n\":3}"))) ? &created
                                                                 : NULL;
}

static void destroy(void *self) { (void)self; }

const ov_app_plugin OV_APP_PLUGIN_SYMBOL = {
    .version = OV_APP_PLUGIN_VERSION, .create = create, .free = destroy};
EOF
    cat > "$MODULE/ov_xprogram.c" << 'EOF'
#include <ov_app/ov_app_plugins.h>
#include <ov_io/ov_io.h>
#include <ov_value/ov_value.h>
#include <stdio.h>
#include <string.h>

int ov_xmod_number(const char *json);

/* ov_xprogram DIRECTORY_OF_THE_PLUGIN DIRECTORY_FOR_SESSIONS */
int main(int argc, char **argv) {

    if ((3 != argc) || (7 != ov_xmod_number("{\"n\":7}"))) return 1;

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 32, .max.timers = 32});
    ov_io *io = ov_io_create((ov_io_config){.loop = loop});
    ov_app_config config = {
        .loop = loop, .io = io, .name = "x", .events_in_loop = true};
    snprintf(config.session, sizeof(config.session), "%s", argv[2]);
    ov_app *app = ov_app_create(config);
    if (!app) return 2;

    ov_value *load = ov_value_json_decode("{\"ov_xmod\":{}}");
    ov_app_plugins_config plugins = {.load = load};
    snprintf(plugins.path, sizeof(plugins.path), "%s", argv[1]);
    ov_app_plugins *loaded = ov_app_plugins_create(
        plugins, OV_APP_PLUGIN_SERVICE_VOCS, app, NULL, loop, NULL, NULL);
    size_t count = ov_app_plugins_count(loaded);

    ov_app_plugins_stop(loaded);
    ov_app_free(app);
    ov_app_plugins_free(loaded);
    ov_value_free(load);
    ov_io_free(io);
    ov_event_loop_free(loop);

    return 1 == count ? 0 : 3;
}
EOF
    for TARGET in all program; do
        make -s -C "$MODULE/ov_xmod" OPENVOCS_ROOT="$TMP/$1/community" \
            OV_X_ROOT="$MODULE" OV_NO_RPATH=1 "$TARGET" > "$TMP/log" 2>&1 ||
            { cat "$TMP/log" >&2; return 1; }
    done
}

# the libraries up to ov_app, in the order they are built
LIBS=""
for LIB in $(sed -n 's/^OV_LIB_DIRS *+*= *\([a-zA-Z0-9_]*\) *$/\1/p' "$ROOT/src/lib/makefile"); do
    if compgen -G "$ROOT/build/obj/$LIB/*.o" > /dev/null; then
        LIBS="$LIBS $LIB"
    fi
    [ "$LIB" != ov_app ] || break
done

failed=0

for V in "$FIRST" "$LATER" "$NEXT"; do
    community "$V"
    module "$V"
done

for V in "$FIRST" "$LATER"; do
    BOUNDS="$(make -s -C "$TMP/$V/module/ov_xmod" \
        OPENVOCS_ROOT="$TMP/$V/community" OV_X_ROOT="$TMP/$V/module" bounds 2> /dev/null)"
    if [ "$BOUNDS" != "$FIRST ${NEXT%.*}" ]; then
        echo "[TEST   ] FAIL: a module built with $V requires $BOUNDS" >&2
        failed=1
    fi
done

# a patch is no part of what the loader looks for
if [ "$(uname -s)" = Linux ]; then
    for FILE in "$TMP"/*/module/build/lib/*.so "$TMP"/*/module/build/ov_xprogram; do
        if readelf -d "$FILE" | grep -E "NEEDED|RPATH|RUNPATH" |
            grep -E "\.so\.[0-9]+\.[0-9]+\.|community"; then
            echo "[TEST   ] FAIL: ${FILE#"$TMP"/} needs one patch release" >&2
            failed=1
        fi
    done
fi

mkdir "$TMP/sessions"

# run PROGRAM PLUGIN WITH: program and plugin of the module built with these
# versions, only the libraries of WITH are installed: the path of the other ones,
# which libraries of macOS have, leads nowhere. Sets RC
function run() {
    local V PATHS="$TMP/$3/community/build/lib:$TMP/$1/module/build/lib"
    for V in "$FIRST" "$LATER" "$NEXT"; do
        [ "$V" = "$3" ] ||
            mv "$TMP/$V/community/build/lib" "$TMP/$V/community/build/away"
    done
    RC=0
    (
        ulimit -c 0
        export LD_LIBRARY_PATH="$PATHS" DYLD_LIBRARY_PATH="$PATHS"
        exec "$TMP/$1/module/build/ov_xprogram" "$TMP/$2/module/build/plugins" \
            "$TMP/sessions"
    ) > "$TMP/log" 2>&1 || RC=$?
    for V in "$FIRST" "$LATER" "$NEXT"; do
        [ "$V" = "$3" ] ||
            mv "$TMP/$V/community/build/away" "$TMP/$V/community/build/lib"
    done
}

function fail() {
    echo "[TEST   ] FAIL: $1 (exit code $RC):" >&2
    tail -n 15 "$TMP/log" >&2
    failed=1
}

for BUILT in "$FIRST" "$LATER"; do
    for WITH in "$FIRST" "$LATER"; do
        run "$BUILT" "$BUILT" "$WITH"
        [ "$RC" -eq 0 ] || fail "module built with $BUILT, run with $WITH"
    done
done

# another minor release: refused by the loader, not run with other structs
MISSING="libov_[a-z_]*[0-9]*\.so\.${LINE//./\\.}"
run "$FIRST" "$FIRST" "$NEXT" 2> /dev/null
{ [ "$RC" -ne 0 ] && grep -q "$MISSING" "$TMP/log"; } ||
    fail "program built with $FIRST is not refused by $NEXT"
run "$NEXT" "$NEXT" "$NEXT"
[ "$RC" -eq 0 ] || fail "module built with $NEXT, run with it"
run "$NEXT" "$FIRST" "$NEXT"
{ [ "$RC" -eq 3 ] && grep -q "not loaded.*$MISSING" "$TMP/log"; } ||
    fail "plugin built with $FIRST is not refused by a service of $NEXT"

[ "$failed" -eq 0 ] || exit 1
echo "[TEST   ] PASS: a module built with $FIRST runs with $LATER, and the other way round, not with $NEXT"

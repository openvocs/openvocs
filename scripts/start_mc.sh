#!/usr/bin/env bash
#------------------------------------------------------------------------------
#
# Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#         http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# This file is part of the openvocs project. https://openvocs.org
#
#------------------------------------------------------------------------------
#
# @author Michael J. Beer, DLR/GSOC
# @copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)
#
#------------------------------------------------------------------------------

CONFDIR=/opt/openvocs/config

function start_mixers() {
    for _ in $(seq 20); do
        "$OPENVOCS_ROOT/build/bin/ov_cc_mixer" -c "$CONFDIR/config.json" &
    done
}

if [ -z "${OPENVOCS_ROOT:-}" ]; then
    echo "OPENVOCS_ROOT is not set (source env.sh)" >&2
    exit 1
fi

"$OPENVOCS_ROOT/build/bin/ov_cc" -c "$CONFDIR/ov_cc/config.json" &
"$OPENVOCS_ROOT/build/bin/ov_cc_vocs" -c "$CONFDIR/config.json" &
"$OPENVOCS_ROOT/build/bin/ov_cc_ice_proxy" -c "$CONFDIR/config.json" &
"$OPENVOCS_ROOT/build/bin/ov_cc_vad" -c "$CONFDIR/config.json" &
"$OPENVOCS_ROOT/build/bin/ov_cc_merge" -c "$CONFDIR/config.json" &
start_mixers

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
#       Is this a release line with long term support (abi/lts_lines)?
#
#       scripts/lts_line.sh X.Y.Z | vX.Y.Z | X.Y | support/X.Y
#
#       Exit code 0 if it is one, 1 if not. OV_LTS_LINES names another file.
#
#       ------------------------------------------------------------------------

set -eu

LINES_FILE="${OV_LTS_LINES:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)/abi/lts_lines}"

NAME="${1:-}"
NAME="${NAME#support/}"
NAME="${NAME#v}"

[[ "$NAME" =~ ^([0-9]+\.[0-9]+)([.-].*)?$ ]] || exit 1

grep -qxF -- "${BASH_REMATCH[1]}" "$LINES_FILE" 2> /dev/null

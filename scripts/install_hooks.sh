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
#       Makes git use the hooks of scripts/hooks for this clone:
#
#       pre-commit      whitespace, size of a commit, no build/ files
#       pre-push        scripts/ci.sh plain on each pushed commit
#
#       scripts/install_hooks.sh --remove switches them off again.
#
#       ------------------------------------------------------------------------

set -eu

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

if [ "${1:-}" = "--remove" ]; then
    git config --unset core.hooksPath || true
    echo "hooks of scripts/hooks switched off"
    exit 0
fi

chmod +x scripts/hooks/*
git config core.hooksPath scripts/hooks
echo "git uses the hooks of scripts/hooks:"
ls scripts/hooks | sed 's/^/    /'

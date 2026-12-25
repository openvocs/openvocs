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
#       Uploads the packages of a release tag to the package registry of the
#       GitLab project (generic packages): openvocs/<version>/<distribution>/...
#       The job "publish" of .gitlab-ci.yml, started by hand.
#
#       scripts/publish_packages.sh [DIST]     default: dist, what the jobs
#                                              package-release made
#
#       - Only for a tag, whose version is the one of the packages.
#       - Only what is signed: each directory needs SHA256SUMS and its signature,
#         which is checked against OV_RELEASE_KEYRING (the published public key)
#         and the files. Without that variable nothing is published.
#       - A file which is there already stays if it is the same, else it fails: a
#         released file is never replaced.
#
#       Uses the token of the job (CI_JOB_TOKEN), no other one. It is given to
#       curl by a file of a private directory, not as an argument, and sent to
#       GitLab only, not to where it redirects to.
#
#       ------------------------------------------------------------------------

set -euo pipefail

DIST="${1:-dist}"
CURL="${OV_CURL:-curl}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

function refuse() {
    echo "[PUBLISH] ERROR: $*" >&2
    exit 1
}

for NAME in CI_COMMIT_TAG CI_API_V4_URL CI_PROJECT_ID CI_JOB_TOKEN; do
    [ -n "${!NAME:-}" ] || refuse "$NAME is not set: only for the pipeline of a tag"
done
[[ "$CI_COMMIT_TAG" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] ||
    refuse "$CI_COMMIT_TAG is no tag of a release (candidates are not published)"
[ -s "${OV_RELEASE_KEYRING:-}" ] ||
    refuse "OV_RELEASE_KEYRING names no file with the public release key"

VERSION="${CI_COMMIT_TAG#v}"
CORE="${VERSION%%-*}"
URL="$CI_API_V4_URL/projects/$CI_PROJECT_ID/packages/generic/openvocs/$VERSION"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/ov_publish.XXXXXX")"
trap 'rm -rf -- "${WORK:?}"' EXIT
chmod 0700 "$WORK"
( umask 077; printf 'header = "JOB-TOKEN: %s"\n' "$CI_JOB_TOKEN" > "$WORK/curl" )

# --- everything is checked before the first file is uploaded

DIRECTORIES=()
for DIRECTORY in "$DIST"/*/; do
    [ -d "$DIRECTORY" ] && DIRECTORIES+=("${DIRECTORY%/}")
done
[ "${#DIRECTORIES[@]}" -gt 0 ] || refuse "no packages in $DIST"

for DIRECTORY in "${DIRECTORIES[@]}"; do

    [ -s "$DIRECTORY/SHA256SUMS.asc" ] ||
        refuse "$DIRECTORY is not signed: no SHA256SUMS.asc"

    PACKAGES=0
    for FILE in "$DIRECTORY"/*.deb "$DIRECTORY"/*.rpm; do
        [ -f "$FILE" ] || continue
        PACKAGES=$((PACKAGES + 1))
        case "$(basename "$FILE")" in
            *"_$CORE-"* | *"-$CORE-"*) ;;
            *) refuse "$FILE is not of $CORE" ;;
        esac
        grep -qF "  $(basename "$FILE")" "$DIRECTORY/SHA256SUMS" ||
            refuse "$FILE is not in SHA256SUMS"
    done
    [ "$PACKAGES" -gt 0 ] || refuse "no packages in $DIRECTORY"

    bash "$SCRIPT_DIR/sign_packages.sh" verify-sums \
        --keyring "$OV_RELEASE_KEYRING" "$DIRECTORY/SHA256SUMS" ||
        refuse "$DIRECTORY: the signature or a file is not right"
done

# --- upload

# status FILE_FOR_THE_ANSWER CURL_ARGUMENTS...: the HTTP status, 000 for none
function status() {
    local OUT="$1"
    shift
    "$CURL" --config "$WORK/curl" --silent --show-error --output "$OUT" \
        --write-out '%{http_code}' "$@" || true
}

# download FILE URL: the HTTP status. GitLab may answer with a redirect to its
# object storage, on another host, whose URL is signed: it is followed without the
# token, which curl --location would send there as well (it withholds the headers
# Authorization and Cookie only)
function download() {
    local ANSWER CODE
    ANSWER="$("$CURL" --config "$WORK/curl" --silent --show-error \
        --output "$1" --write-out '%{http_code} %{redirect_url}' "$2" || true)"
    CODE="${ANSWER%% *}"
    case "$CODE" in
        301 | 302 | 303 | 307 | 308)
            "$CURL" --silent --show-error --location --output "$1" \
                --write-out '%{http_code}' "${ANSWER#* }" || true
            ;;
        *) printf '%s' "$CODE" ;;
    esac
}

COUNT=0
for DIRECTORY in "${DIRECTORIES[@]}"; do
    for FILE in "$DIRECTORY"/*; do

        [ -f "$FILE" ] || continue
        TARGET="$URL/$(basename "$DIRECTORY")/$(basename "$FILE")"

        CODE="$(download "$WORK/there" "$TARGET")"
        case "$CODE" in
            200)
                cmp -s "$WORK/there" "$FILE" ||
                    refuse "$TARGET is there already, and is not the same"
                echo "[PUBLISH] there already: $(basename "$FILE")"
                continue
                ;;
            404) ;;
            *) refuse "$TARGET: HTTP status $CODE" ;;
        esac

        CODE="$(status "$WORK/answer" --upload-file "$FILE" "$TARGET")"
        case "$CODE" in
            200 | 201) echo "[PUBLISH] $(basename "$FILE")" ;;
            *) refuse "$TARGET: not uploaded, HTTP status $CODE" ;;
        esac
        COUNT=$((COUNT + 1))
    done
done

echo "[PUBLISH] $COUNT files of $CI_COMMIT_TAG uploaded to the package registry"

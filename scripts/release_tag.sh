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
#       Creates and verifies signed Semantic Versioning Git tags (vMAJOR.MINOR.PATCH)
#       for OPENVOCS releases. See RELEASE_POLICY.md for the full policy.
#
#       Commands:
#         scripts/release_tag.sh check [--tag vX.Y.Z] [--repo DIR] [--allow-dirty]
#             - Validates SemVer tag format against makefiles/makefile_version.mk,
#               changelog.md, README.md, and clean git working tree.
#             - A release of a line with long term support (abi/lts_lines) needs
#               the committed baseline of its ABI (abi/x86_64, see
#               RELEASE_POLICY.md, section 7). Checked by verify as well. For a
#               patch release it has to be the one of the tag vX.Y.0, which is
#               fetched from origin if it is not here.
#
#         scripts/release_tag.sh create [vX.Y.Z] [options]
#             - Runs check, creates a signed annotated tag (SSH or OpenPGP), and
#               immediately verifies the signature.
#             Options:
#               --message TEXT          Tag annotation message
#               --format ssh|openpgp    Override git gpg.format
#               --key PATH_OR_KEYID     Override git user.signingkey
#               --allowed-signers FILE  Allowed signers file for SSH verification
#               --repo DIR              Repository root (default: script parent)
#               --allow-dirty           Allow dirty working tree (testing only)
#               --force                 Tag although the pipeline of HEAD on
#                                       GitLab is not known to be green (warns)
#             Refuses to tag unless the latest GitLab pipeline of HEAD
#             succeeded (glab api; glab must be installed and logged in). The
#             nightly one does not count, whose jobs are others (fuzz, package
#             and update are not among them): it is told if it failed.
#             X.Y.0 of a line with long term support needs a signed release
#             candidate vX.Y.0-rc.N before it, whose job soak-release
#             succeeded, and after which only documentation and the baseline
#             of the ABI changed (RELEASE_POLICY.md, section 7).
#             OV_RELEASE_GLAB names the glab command (default: glab).
#             OV_RELEASE_PROJECT names the GitLab project whose pipeline is
#             read (default: openvocs/community/backend), not the one glab
#             would take from one of several remotes.
#
#         scripts/release_tag.sh verify <vX.Y.Z> [--allowed-signers FILE] [--repo DIR]
#             - Verifies that the tag is an annotated SemVer tag, matches
#               makefiles/makefile_version.mk at the tagged commit, and carries a
#               valid cryptographic signature (SSH via .allowed_signers or GPG).
#
#       ------------------------------------------------------------------------

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DEFAULT_REPO="$(cd "$SCRIPT_DIR/.." && pwd)"

SEMVER_TAG_RE='^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(-[0-9A-Za-z-]+(\.[0-9A-Za-z-]+)*)?$'

usage() {
    cat >&2 <<'EOF'
usage:
  scripts/release_tag.sh check [--tag vX.Y.Z] [--repo DIR] [--allow-dirty]
  scripts/release_tag.sh create [vX.Y.Z] [--message TEXT] [--format ssh|openpgp]
                                [--key PATH_OR_KEYID] [--allowed-signers FILE]
                                [--repo DIR] [--allow-dirty] [--force]
  scripts/release_tag.sh verify <vX.Y.Z> [--allowed-signers FILE] [--repo DIR]
EOF
    exit 2
}

CMD="${1:-}"
if [ -z "$CMD" ]; then
    usage
fi
shift

REPO="$DEFAULT_REPO"
TAG=""
MESSAGE=""
SIGN_FORMAT=""
SIGN_KEY=""
ALLOWED_SIGNERS=""
ALLOW_DIRTY=0
FORCE=0

while [ $# -gt 0 ]; do
    case "$1" in
        --tag)
            [ $# -ge 2 ] || usage
            TAG="$2"
            shift 2
            ;;
        --repo)
            [ $# -ge 2 ] || usage
            REPO="$2"
            shift 2
            ;;
        --message|-m)
            [ $# -ge 2 ] || usage
            MESSAGE="$2"
            shift 2
            ;;
        --format)
            [ $# -ge 2 ] || usage
            SIGN_FORMAT="$2"
            shift 2
            ;;
        --key)
            [ $# -ge 2 ] || usage
            SIGN_KEY="$2"
            shift 2
            ;;
        --allowed-signers)
            [ $# -ge 2 ] || usage
            ALLOWED_SIGNERS="$2"
            shift 2
            ;;
        --allow-dirty)
            ALLOW_DIRTY=1
            shift
            ;;
        --force)
            FORCE=1
            shift
            ;;
        -h|--help)
            usage
            ;;
        -*)
            echo "[TAG    ] ERROR: unknown option: $1" >&2
            exit 2
            ;;
        *)
            if [ -z "$TAG" ]; then
                TAG="$1"
                shift
            else
                echo "[TAG    ] ERROR: unexpected argument: $1" >&2
                exit 2
            fi
            ;;
    esac
done

if ! git -C "$REPO" rev-parse --git-dir >/dev/null 2>&1; then
    echo "[TAG    ] ERROR: not a git repository: $REPO" >&2
    exit 1
fi

if [ -z "$ALLOWED_SIGNERS" ]; then
    ALLOWED_SIGNERS="$REPO/.allowed_signers"
fi

# Extract MAJOR.MINOR.PATCH from a makefile_version.mk stream on stdin.
parse_version_mk() {
    awk '
        /^[A-Z0-9_]*VERSION_MAJOR[[:space:]]*:?=/ { major = $NF }
        /^[A-Z0-9_]*VERSION_MINOR[[:space:]]*:?=/ { minor = $NF }
        /^[A-Z0-9_]*VERSION_PATCH[[:space:]]*:?=/ { patch = $NF }
        END {
            if (major != "" && minor != "" && patch != "") {
                printf "%s.%s.%s\n", major, minor, patch
            }
        }
    '
}

read_worktree_version() {
    local mk="$REPO/makefiles/makefile_version.mk"
    if [ ! -f "$mk" ]; then
        echo "[TAG    ] ERROR: missing $mk" >&2
        exit 1
    fi
    local ver
    ver="$(parse_version_mk < "$mk")"
    if [ -z "$ver" ]; then
        echo "[TAG    ] ERROR: could not parse VERSION_{MAJOR,MINOR,PATCH} from $mk" >&2
        exit 1
    fi
    printf '%s\n' "$ver"
}

validate_semver_tag() {
    local tag="$1"
    if [[ ! "$tag" =~ $SEMVER_TAG_RE ]]; then
        echo "[TAG    ] ERROR: tag '$tag' does not match SemVer format vMAJOR.MINOR.PATCH[-prerelease]" >&2
        return 1
    fi
}

# Strip leading 'v' and optional '-prerelease' suffix -> MAJOR.MINOR.PATCH
tag_core_version() {
    local core="${1#v}"
    printf '%s\n' "${core%%-*}"
}

tag_is_prerelease() {
    [[ "$1" == *-* ]]
}

# A candidate with another name, e.g. -rc1, is not found by check_candidate: the
# 72 hours of soak-release were for nothing
validate_candidate_name() {
    if tag_is_prerelease "$1" && [[ ! "$1" =~ ^[^-]*-rc\.[1-9][0-9]*$ ]]; then
        echo "[TAG    ] ERROR: a release candidate is named v$(tag_core_version "$1")-rc.N, not '$1'" >&2
        return 1
    fi
}

# The ABI of a release of an LTS line is compared with a baseline: refused
# without one of this line at COMMIT. (x86_64: the one the CI compares with)
check_baseline() {
    local commit="$1"
    local core_ver="$2"
    local lines of files depth

    lines="$(git -C "$REPO" show "$commit:abi/lts_lines" 2>/dev/null)" || return 0
    if ! OV_LTS_LINES=/dev/stdin bash "$SCRIPT_DIR/lts_line.sh" "$core_ver" \
        <<< "$lines"; then
        if [ "${core_ver##*.}" = 0 ]; then
            echo "[TAG    ] NOTE: ${core_ver%.*} is no line with long term support" \
                "(abi/lts_lines), and cannot become one later: packages of" \
                "modules built with $core_ver are installed with it only," \
                "each patch release needs new ones"
        fi
        return 0
    fi

    of="$(git -C "$REPO" show "$commit:abi/x86_64/BASELINE" 2>/dev/null |
        sed -n 's/^version: //p')" || of=""
    files="$(git -C "$REPO" ls-tree --name-only "$commit" abi/x86_64/)" || files=""
    if [ "$of" != "${core_ver%.*}.0" ] ||
        ! grep -q '/types\.abi$' <<< "$files" ||
        ! grep -q '/libov_[^/]*\.abi$' <<< "$files"; then
        echo "[TAG    ] ERROR: ${core_ver%.*} is a line with long term support" \
            "(abi/lts_lines), and has no baseline of its ABI (abi/x86_64," \
            "version: ${of:-none}): make abi-baseline, see RELEASE_POLICY.md" >&2
        return 1
    fi
    # (the clone of a job has the tag it is for only. --depth would cut the
    # history of a clone which has all of it)
    if [ "${core_ver##*.}" != 0 ] &&
        ! git -C "$REPO" rev-parse -q --verify "refs/tags/v$of" > /dev/null; then
        depth=()
        [ "$(git -C "$REPO" rev-parse --is-shallow-repository)" != true ] ||
            depth=(--depth 1)
        git -C "$REPO" fetch -q ${depth[@]+"${depth[@]}"} origin \
            "refs/tags/v$of:refs/tags/v$of" 2> /dev/null || true
        if ! git -C "$REPO" rev-parse -q --verify "refs/tags/v$of" > /dev/null; then
            echo "[TAG    ] ERROR: there is no tag v$of here, nor can it be fetched" \
                "from origin: nothing tells that abi/x86_64 is its baseline" >&2
            return 1
        fi
    fi
    # it is never made anew: a change of the ABI would pass
    if git -C "$REPO" rev-parse -q --verify "refs/tags/v$of" > /dev/null &&
        ! git -C "$REPO" diff --quiet "v$of^{commit}" "$commit" -- abi/x86_64; then
        echo "[TAG    ] ERROR: abi/x86_64 is not the baseline of v$of any more:" \
            "git checkout v$of -- abi/x86_64" >&2
        return 1
    fi
    echo "[TAG    ] OK: baseline of the ABI of ${core_ver%.*} (made of $of)"
}

run_check() {
    local mk_ver
    mk_ver="$(read_worktree_version)"

    if [ -z "$TAG" ]; then
        TAG="v${mk_ver}"
    fi

    validate_semver_tag "$TAG"
    validate_candidate_name "$TAG"

    local core_ver
    core_ver="$(tag_core_version "$TAG")"
    if [ "$core_ver" != "$mk_ver" ]; then
        echo "[TAG    ] ERROR: tag '$TAG' ($core_ver) does not match makefiles/makefile_version.mk ($mk_ver)" >&2
        exit 1
    fi

    if [ "$ALLOW_DIRTY" -eq 0 ]; then
        if [ -n "$(git -C "$REPO" status --porcelain --untracked-files=no)" ]; then
            echo "[TAG    ] ERROR: working tree has uncommitted tracked changes (commit first or pass --allow-dirty)" >&2
            exit 1
        fi
    fi

    # (of a candidate as well: it has the version of the release)
    local changelog="$REPO/changelog.md"
    if [ -f "$changelog" ]; then
        if ! grep -Eq "^## Version ${core_ver}([[:space:]]|$)" "$changelog"; then
            echo "[TAG    ] ERROR: changelog.md is missing heading '## Version ${core_ver}'" >&2
            exit 1
        fi
    fi

    local readme="$REPO/README.md"
    if [ -f "$readme" ] && grep -q 'OPENVOCS® [0-9]\+\.[0-9]\+\.[0-9]\+' "$readme"; then
        if ! grep -q "OPENVOCS® ${core_ver}" "$readme"; then
            echo "[TAG    ] ERROR: README.md header does not match version ${core_ver}" >&2
            exit 1
        fi
    fi

    if ! tag_is_prerelease "$TAG"; then
        check_baseline HEAD "$core_ver" || exit 1
    fi

    echo "[TAG    ] OK: release metadata verified for $TAG (makefile_version.mk=$mk_ver)"
}

run_verify() {
    local tag="$1"
    if [ -z "$tag" ]; then
        echo "[TAG    ] ERROR: verify requires a tag name (e.g. v4.6.1)" >&2
        exit 2
    fi

    validate_semver_tag "$tag"
    validate_candidate_name "$tag"

    if ! git -C "$REPO" rev-parse --verify --quiet "refs/tags/$tag" >/dev/null; then
        echo "[TAG    ] ERROR: tag '$tag' does not exist" >&2
        exit 1
    fi

    local obj_type
    obj_type="$(git -C "$REPO" cat-file -t "refs/tags/$tag")"
    if [ "$obj_type" != "tag" ]; then
        echo "[TAG    ] ERROR: tag '$tag' is a lightweight tag (type=$obj_type); annotated signed tags are required" >&2
        exit 1
    fi

    # Verify version consistency at the tagged commit itself.
    local commit_mk
    if commit_mk="$(git -C "$REPO" show "${tag}^{commit}:makefiles/makefile_version.mk" 2>/dev/null)"; then
        local commit_ver core_ver
        commit_ver="$(printf '%s\n' "$commit_mk" | parse_version_mk)"
        core_ver="$(tag_core_version "$tag")"
        if [ -n "$commit_ver" ] && [ "$commit_ver" != "$core_ver" ]; then
            echo "[TAG    ] ERROR: tag '$tag' ($core_ver) does not match tagged commit's makefiles/makefile_version.mk ($commit_ver)" >&2
            exit 1
        fi
    fi

    if ! tag_is_prerelease "$tag"; then
        check_baseline "${tag}^{commit}" "$(tag_core_version "$tag")" || exit 1
    fi

    local tag_payload
    tag_payload="$(git -C "$REPO" cat-file tag "refs/tags/$tag")"

    if grep -q -- '-----BEGIN SSH SIGNATURE-----' <<< "$tag_payload"; then
        if [ ! -s "$ALLOWED_SIGNERS" ]; then
            echo "[TAG    ] ERROR: SSH-signed tag '$tag' cannot be verified; missing or empty allowed signers file: $ALLOWED_SIGNERS" >&2
            exit 1
        fi
        git -C "$REPO" \
            -c gpg.format=ssh \
            -c "gpg.ssh.allowedSignersFile=$ALLOWED_SIGNERS" \
            tag -v "$tag"
        echo "[TAG    ] OK: verified SSH-signed SemVer tag $tag"
    elif grep -q -- '-----BEGIN PGP SIGNATURE-----' <<< "$tag_payload"; then
        if ! command -v gpg >/dev/null 2>&1; then
            echo "[TAG    ] ERROR: OpenPGP-signed tag '$tag' requires gpg to verify" >&2
            exit 1
        fi
        git -C "$REPO" -c gpg.format=openpgp tag -v "$tag"
        echo "[TAG    ] OK: verified OpenPGP-signed SemVer tag $tag"
    else
        echo "[TAG    ] ERROR: tag '$tag' is unsigned (no SSH or OpenPGP signature block found)" >&2
        exit 1
    fi
}

# TEXT URL-encoded (all but the unreserved characters of RFC 3986)
url_encode() {
    local text="$1" out="" c i
    for ((i = 0; i < ${#text}; i++)); do
        c="${text:i:1}"
        case "$c" in
            [A-Za-z0-9._~-]) out+="$c" ;;
            *) out+="$(printf '%%%02X' "'$c")" ;;
        esac
    done
    printf '%s' "$out"
}

# glab_api PATH: of the project OV_RELEASE_PROJECT (not :id, which glab resolves
# from one of the remotes, maybe another project's)
glab_api() {
    local glab="${OV_RELEASE_GLAB:-glab}"
    local project="${OV_RELEASE_PROJECT:-openvocs/community/backend}"

    (cd "$REPO" && "$glab" api "projects/$(url_encode "$project")/$1")
}

# The pipelines of the commit sha, the latest first: "<id> <source> <status>"
pipelines_of() {
    local json
    json="$(glab_api "pipelines?sha=$1&order_by=id&sort=desc&per_page=100")" ||
        return 1
    printf '%s' "$json" | python3 -I -c '
import json, sys
data = json.load(sys.stdin)
if not isinstance(data, list):
    sys.exit(1)
for p in data:
    print(p.get("id"), p.get("source") or "-", p.get("status") or "-")'
}

# The status of the job NAME of the pipeline ID, empty if it has none
job_status_of() {
    local json
    json="$(glab_api "pipelines/$1/jobs?per_page=100")" || return 1
    printf '%s' "$json" | python3 -I -c '
import json, sys
data = json.load(sys.stdin)
if not isinstance(data, list):
    sys.exit(1)
print(next((j.get("status") or "" for j in data
            if j.get("name") == sys.argv[1]), ""))' "$2"
}

# not_without_force REASON: no tag, or a warning with --force
not_without_force() {

    if [ "$FORCE" -eq 1 ]; then
        echo "[TAG    ] WARNING: $1 - tagging anyway (--force)" >&2
        return 0
    fi

    echo "[TAG    ] ERROR: $1. Refusing to tag (--force overrides)." >&2
    exit 1
}

# A release is tagged on a commit whose pipeline passed: refused otherwise,
# unless --force (with a warning).
check_pipeline() {
    local sha
    sha="$(git -C "$REPO" rev-parse HEAD)"

    local reason="" pipelines="" status nightly
    local glab="${OV_RELEASE_GLAB:-glab}"

    if ! command -v "$glab" >/dev/null 2>&1; then
        reason="glab is not installed: the pipeline of HEAD ($sha) cannot be checked (install glab and run 'glab auth login')"
    elif ! command -v python3 >/dev/null 2>&1; then
        reason="python3 is not installed: it is needed to read the pipeline of HEAD ($sha)"
    elif ! pipelines="$(pipelines_of "$sha")"; then
        reason="the pipeline of HEAD ($sha) could not be read from GitLab project '${OV_RELEASE_PROJECT:-openvocs/community/backend}' (glab api failed: logged in? a remote of GitLab? OV_RELEASE_PROJECT?)"
    else
        # (the nightly pipeline of the same commit has other jobs: a green one
        # says nothing about packages, a red one hides nothing)
        status="$(awk '$2 != "schedule" { print $3; exit }' <<< "$pipelines")"
        nightly="$(awk '$2 == "schedule" { print $3; exit }' <<< "$pipelines")"
        if [ "$nightly" = failed ]; then
            echo "[TAG    ] WARNING: the latest nightly pipeline of HEAD ($sha) failed: see why before the release is published" >&2
        fi
        if [ -z "$status" ]; then
            reason="no GitLab pipeline for HEAD ($sha)${nightly:+ but the nightly one}: push it and wait for its pipeline"
        elif [ "$status" != "success" ]; then
            reason="the GitLab pipeline of HEAD ($sha) is '$status', not 'success'"
        else
            echo "[TAG    ] OK: GitLab pipeline of HEAD ($sha) succeeded"
            return 0
        fi
    fi

    not_without_force "$reason"
}

# X.Y.0 of a line with long term support: is it what was tested for days, as the
# release candidate? The 72 hours of soak-release cannot be of the commit which
# is tagged, as the baseline of the ABI is committed after it.
check_candidate() {
    local core_ver lines candidate changed pipelines="" id status=""

    core_ver="$(tag_core_version "$TAG")"
    if tag_is_prerelease "$TAG" || [ "${core_ver##*.}" != 0 ]; then
        return 0
    fi
    lines="$(git -C "$REPO" show "HEAD:abi/lts_lines" 2>/dev/null)" || return 0
    OV_LTS_LINES=/dev/stdin bash "$SCRIPT_DIR/lts_line.sh" "$core_ver" \
        <<< "$lines" || return 0

    candidate="$(git -C "$REPO" tag --list "v$core_ver-rc.*" --merged HEAD \
        --sort=-v:refname | sed -n 1p)"
    if [ -z "$candidate" ]; then
        not_without_force "$core_ver begins a line with long term support, and there is no release candidate v$core_ver-rc.N before HEAD"
        return 0
    fi

    # (another process: "set -e" does not end a function which is a condition)
    if ! bash "${BASH_SOURCE[0]}" verify "$candidate" --repo "$REPO" \
        --allowed-signers "$ALLOWED_SIGNERS" > /dev/null 2>&1; then
        not_without_force "the release candidate $candidate is not signed by a key of .allowed_signers"
    fi

    # (paths which are in no package, or text)
    changed="$(git -C "$REPO" diff --name-only "$candidate^{commit}" HEAD |
        grep -vE '^(abi|docs)/|\.md$' || true)"
    if [ -n "$changed" ]; then
        not_without_force "more than documentation and abi/ changed since $candidate, which needs another candidate: $(tr '\n' ' ' <<< "$changed")"
    fi

    # (of any pipeline of this commit: its tag, or development)
    if ! pipelines="$(pipelines_of "$(git -C "$REPO" rev-parse "$candidate^{commit}")")"; then
        not_without_force "the pipelines of $candidate could not be read"
        return 0
    fi
    # (one which was never started is "manual")
    while read -r id _; do
        [ -n "$id" ] || continue
        if ! status="$(job_status_of "$id" soak-release < /dev/null)"; then
            not_without_force "the jobs of the pipeline $id of $candidate could not be read"
            return 0
        fi
        case "$status" in
            "" | manual | created | skipped) ;;
            *) break ;;
        esac
    done <<< "$pipelines"
    if [ "$status" != success ]; then
        not_without_force "the job soak-release of $candidate (72 hours, started by hand) is '${status:-not there}', not 'success'"
        return 0
    fi
    echo "[TAG    ] OK: $candidate ran for the 72 hours of soak-release, and only documentation and abi/ changed since"
}

run_create() {
    run_check
    check_pipeline
    check_candidate

    if git -C "$REPO" rev-parse --verify --quiet "refs/tags/$TAG" >/dev/null; then
        echo "[TAG    ] ERROR: tag '$TAG' already exists (refusing to overwrite)" >&2
        exit 1
    fi

    local fmt="$SIGN_FORMAT"
    if [ -z "$fmt" ]; then
        fmt="$(git -C "$REPO" config --get gpg.format 2>/dev/null || true)"
    fi
    if [ -z "$fmt" ]; then
        fmt="ssh"
    fi

    local key="$SIGN_KEY"
    if [ -z "$key" ]; then
        key="$(git -C "$REPO" config --get user.signingkey 2>/dev/null || true)"
    fi
    if [ -z "$key" ]; then
        echo "[TAG    ] ERROR: no signing key configured. Pass --key or run:" >&2
        echo "          git config gpg.format $fmt" >&2
        echo "          git config user.signingkey <path-to-key-or-keyid>" >&2
        exit 1
    fi

    if [ -z "$MESSAGE" ]; then
        local core_ver
        core_ver="$(tag_core_version "$TAG")"
        MESSAGE="OPENVOCS community release ${TAG} (version ${core_ver})"
    fi

    local git_args=(-c "gpg.format=$fmt" -c "user.signingkey=$key")
    if [ "$fmt" = "ssh" ] && [ -s "$ALLOWED_SIGNERS" ]; then
        git_args+=(-c "gpg.ssh.allowedSignersFile=$ALLOWED_SIGNERS")
    fi

    git -C "$REPO" "${git_args[@]}" tag -s "$TAG" -m "$MESSAGE"
    echo "[TAG    ] created signed tag $TAG (format=$fmt)"

    run_verify "$TAG"
}

case "$CMD" in
    check)
        run_check
        ;;
    create)
        run_create
        ;;
    verify)
        run_verify "$TAG"
        ;;
    *)
        usage
        ;;
esac

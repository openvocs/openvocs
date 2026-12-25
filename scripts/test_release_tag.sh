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
#       Self-test for scripts/release_tag.sh:
#       1. Creates an isolated temporary Git repository with makefile_version.mk,
#          changelog.md, README.md, and an ephemeral Ed25519 SSH signing key.
#       2. Creates and verifies a signed SemVer tag (v4.6.1) via release_tag.sh.
#          create needs the GitLab pipeline of HEAD to be green: a fake glab
#          (OV_RELEASE_GLAB) answers it, failed/running/missing/glab errors and
#          a missing glab are refused, --force tags with a warning. The
#          project is named (OV_RELEASE_PROJECT, URL-encoded), not :id.
#       3. Confirms negative cases are rejected:
#          - lightweight tag
#          - unsigned annotated tag
#          - non-SemVer tag name
#          - version mismatch with makefile_version.mk
#          - SSH tag signed by an unauthorized key
#       4. A release of an LTS line (abi/lts_lines) needs the baseline of its ABI,
#          a patch release the one of its .0 tag, also in a shallow clone.
#
#       ------------------------------------------------------------------------

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
RELEASE_TAG="$SCRIPT_DIR/release_tag.sh"

if ! command -v ssh-keygen >/dev/null 2>&1; then
    echo "[TEST   ] ERROR: ssh-keygen is required" >&2
    exit 1
fi

TMP="$(mktemp -d)"
chmod 0700 "$TMP"
cleanup() {
    rm -rf "$TMP"
}
trap cleanup EXIT

REPO="$TMP/repo"
mkdir -p "$REPO/makefiles"

git -C "$REPO" init -q -b development
git -C "$REPO" config user.name "OpenVOCS Release Test"
git -C "$REPO" config user.email "release-test@openvocs.org"

cat > "$REPO/makefiles/makefile_version.mk" <<'EOF'
OV_VERSION_MAJOR := 4
OV_VERSION_MINOR := 6
OV_VERSION_PATCH := 1
EOF

cat > "$REPO/changelog.md" <<'EOF'
# Changelog

## Version 4.6.1 - 2026-12-20

### FIXED
- Self-test release entry.
EOF

cat > "$REPO/README.md" <<'EOF'
# OPENVOCS®
##### Last Update 2026-12-20 - OPENVOCS® 4.6.1
EOF

ssh-keygen -q -t ed25519 -N "" -C "release-test@openvocs.org" -f "$TMP/id_allowed"
ssh-keygen -q -t ed25519 -N "" -C "rogue@example.com" -f "$TMP/id_rogue"

ALLOWED_PUB="$(awk '{print $1, $2}' "$TMP/id_allowed.pub")"
printf 'release-test@openvocs.org namespaces="git" %s\n' "$ALLOWED_PUB" > "$REPO/.allowed_signers"

git -C "$REPO" add makefiles/makefile_version.mk changelog.md README.md .allowed_signers
git -C "$REPO" commit -q -m "Release 4.6.1"

# A glab of the test: answers the pipelines of the commit with the status in
# $TMP/pipeline_status ("none": no pipeline, "fail": glab api fails)
mkdir -p "$TMP/bin"
cat > "$TMP/bin/glab" <<GLAB
#!/usr/bin/env bash
[ "\$1" = "api" ] || exit 2
# the project is named, URL-encoded (not :id of one of the remotes)
echo "\$2" >> "$TMP/glab_calls"
case "\$2" in
    "projects/\$(cat "$TMP/project")/pipelines?sha="*) ;;
    "projects/\$(cat "$TMP/project")/pipelines/"*"/jobs?"*)
        cat "$TMP/jobs"
        exit 0
        ;;
    *) exit 2 ;;
esac
answer="\$(cat "$TMP/pipeline_status")"
case "\$answer" in
    fail) exit 1 ;;
    none) echo '[]' ;;
    \[*) echo "\$answer" ;;
    *) printf '[{"id":1,"sha":"x","source":"push","status":"%s"}]\n' "\$answer" ;;
esac
GLAB
chmod 0755 "$TMP/bin/glab"
export OV_RELEASE_GLAB="$TMP/bin/glab"
printf 'openvocs%%2Fcommunity%%2Fbackend' > "$TMP/project"

create_v461() {
    bash "$RELEASE_TAG" create v4.6.1 --repo "$REPO" \
        --format ssh --key "$TMP/id_allowed" \
        --allowed-signers "$REPO/.allowed_signers" "$@"
}

# 0. The pipeline of HEAD gates create: refused unless it succeeded
for answer in failed running none fail; do
    echo "$answer" > "$TMP/pipeline_status"
    if create_v461 2>/dev/null; then
        echo "[TEST   ] FAIL: tag created with pipeline '$answer'" >&2
        exit 1
    fi
    if git -C "$REPO" rev-parse --verify --quiet refs/tags/v4.6.1 >/dev/null; then
        echo "[TEST   ] FAIL: tag left with pipeline '$answer'" >&2
        exit 1
    fi
done

# the nightly pipeline of the same commit is another one: whatever it says, the
# one of the push counts
# nightly STATUS_OF_THE_NIGHTLY STATUS_OF_THE_PUSH
nightly() {
    printf '[{"id":9,"source":"schedule","status":"%s"},{"id":8,"source":"schedule","status":"failed"},{"id":7,"source":"push","status":"%s"}]\n' \
        "$1" "$2" > "$TMP/pipeline_status"
}
for answer in failed running canceled; do
    nightly success "$answer"
    if create_v461 2> /dev/null; then
        echo "[TEST   ] FAIL: tag created: nightly pipeline green, the other '$answer'" >&2
        exit 1
    fi
done
echo '[{"id":9,"source":"schedule","status":"success"}]' > "$TMP/pipeline_status"
if create_v461 2> "$TMP/err" || ! grep -q "but the nightly one" "$TMP/err"; then
    echo "[TEST   ] FAIL: a nightly pipeline is enough for a tag" >&2
    exit 1
fi
for answer in success running failed; do
    nightly "$answer" success
    create_v461 2> "$TMP/err" || {
        echo "[TEST   ] FAIL: green pipeline, nightly one '$answer': refused" >&2
        exit 1
    }
    git -C "$REPO" tag -d v4.6.1 > /dev/null
done
grep -q "nightly pipeline of HEAD .* failed" "$TMP/err" || {
    echo "[TEST   ] FAIL: not told that the nightly pipeline failed" >&2
    exit 1
}

# glab missing: refused with a clear error
if OV_RELEASE_GLAB="$TMP/bin/no_glab" create_v461 2> "$TMP/err"; then
    echo "[TEST   ] FAIL: tag created without glab" >&2
    exit 1
fi
grep -q "glab is not installed" "$TMP/err" || {
    echo "[TEST   ] FAIL: no clear error without glab" >&2
    exit 1
}

# --force tags anyway, with a warning
echo failed > "$TMP/pipeline_status"
create_v461 --force 2> "$TMP/err"
grep -q "WARNING" "$TMP/err" || {
    echo "[TEST   ] FAIL: --force without a warning" >&2
    exit 1
}
git -C "$REPO" tag -d v4.6.1 >/dev/null

# another project, named by OV_RELEASE_PROJECT, URL-encoded
echo success > "$TMP/pipeline_status"
printf 'group%%2Fsub%%20x%%2Fother' > "$TMP/project"
OV_RELEASE_PROJECT="group/sub x/other" create_v461 2> /dev/null || {
    echo "[TEST   ] FAIL: OV_RELEASE_PROJECT not used" >&2
    exit 1
}
git -C "$REPO" tag -d v4.6.1 >/dev/null
# ... and the default one is not taken from a remote
printf 'openvocs%%2Fcommunity%%2Fbackend' > "$TMP/project"
git -C "$REPO" remote add other "https://gitlab.example.com/someone/else.git"
create_v461 2> /dev/null || {
    echo "[TEST   ] FAIL: the default project is not used" >&2
    exit 1
}
git -C "$REPO" tag -d v4.6.1 >/dev/null
git -C "$REPO" remote remove other
if grep -q ':id' "$TMP/glab_calls"; then
    echo "[TEST   ] FAIL: glab asked for :id" >&2
    exit 1
fi

# 1. Positive test: check, create, and verify signed SemVer tag v4.6.1
echo success > "$TMP/pipeline_status"
bash "$RELEASE_TAG" check --repo "$REPO" --tag v4.6.1
create_v461
bash "$RELEASE_TAG" verify v4.6.1 --repo "$REPO" \
    --allowed-signers "$REPO/.allowed_signers"

# 1b. Negative test: a candidate with another name, tagged by hand
git -C "$REPO" tag v4.6.1-rc1 v4.6.1^{}
bash "$RELEASE_TAG" verify v4.6.1-rc1 --repo "$REPO" \
    --allowed-signers "$REPO/.allowed_signers" 2> "$TMP/err" || true
if ! grep -q "is named v4.6.1-rc.N" "$TMP/err"; then
    echo "[TEST   ] FAIL: candidate v4.6.1-rc1 was not rejected by its name" >&2
    exit 1
fi
git -C "$REPO" tag -d v4.6.1-rc1 > /dev/null

# 2. Negative test: lightweight tag must be rejected
git -C "$REPO" tag v4.6.1-rc.1
if bash "$RELEASE_TAG" verify v4.6.1-rc.1 --repo "$REPO" \
    --allowed-signers "$REPO/.allowed_signers" 2>/dev/null; then
    echo "[TEST   ] FAIL: lightweight tag was not rejected" >&2
    exit 1
fi

# 3. Negative test: unsigned annotated tag must be rejected
git -C "$REPO" -c tag.gpgSign=false tag -a v4.6.1-rc.2 -m "unsigned"
if bash "$RELEASE_TAG" verify v4.6.1-rc.2 --repo "$REPO" \
    --allowed-signers "$REPO/.allowed_signers" 2>/dev/null; then
    echo "[TEST   ] FAIL: unsigned annotated tag was not rejected" >&2
    exit 1
fi

# 4. Negative test: non-SemVer tag must be rejected
git -C "$REPO" -c gpg.format=ssh -c "user.signingkey=$TMP/id_allowed" \
    tag -s release4.6.1 -m "non-semver"
if bash "$RELEASE_TAG" verify release4.6.1 --repo "$REPO" \
    --allowed-signers "$REPO/.allowed_signers" 2>/dev/null; then
    echo "[TEST   ] FAIL: non-SemVer tag was not rejected" >&2
    exit 1
fi

# 5. Negative test: version mismatch with makefile_version.mk must be rejected
git -C "$REPO" -c gpg.format=ssh -c "user.signingkey=$TMP/id_allowed" \
    tag -s v4.6.2 -m "wrong version"
if bash "$RELEASE_TAG" verify v4.6.2 --repo "$REPO" \
    --allowed-signers "$REPO/.allowed_signers" 2>/dev/null; then
    echo "[TEST   ] FAIL: version-mismatched tag was not rejected" >&2
    exit 1
fi

# 6. Negative test: tag signed by unauthorized SSH key must be rejected
git -C "$REPO" -c gpg.format=ssh -c "user.signingkey=$TMP/id_rogue" \
    tag -s v4.6.1-rc.3 -m "rogue key"
if bash "$RELEASE_TAG" verify v4.6.1-rc.3 --repo "$REPO" \
    --allowed-signers "$REPO/.allowed_signers" 2>/dev/null; then
    echo "[TEST   ] FAIL: tag signed by unauthorized key was not rejected" >&2
    exit 1
fi

# 7. A line with long term support: no tag without the baseline of its ABI
check_v470() {
    bash "$RELEASE_TAG" check --repo "$REPO" --tag "${1:-v4.7.0}" > "$TMP/err" 2>&1
}
fail_v470() {
    echo "[TEST   ] FAIL: $1" >&2
    cat "$TMP/err" >&2
    exit 1
}
cat > "$REPO/makefiles/makefile_version.mk" <<'EOF'
OV_VERSION_MAJOR := 4
OV_VERSION_MINOR := 7
OV_VERSION_PATCH := 0
EOF
printf '\n## Version 4.7.0 - 2027-01-20\n' >> "$REPO/changelog.md"
printf '# OPENVOCS\n##### OPENVOCS® 4.7.0\n' > "$REPO/README.md"
mkdir -p "$REPO/abi/x86_64"
printf '# lines\n4.5\n' > "$REPO/abi/lts_lines"
git -C "$REPO" add makefiles changelog.md README.md abi/lts_lines
git -C "$REPO" commit -q -m "Release 4.7.0"
check_v470 || fail_v470 "4.7 is no LTS line, and refused without a baseline"
grep -q "no line with long term support" "$TMP/err" ||
    fail_v470 "not told that a .0 release is of no LTS line"
printf '# lines\n4.7\n' > "$REPO/abi/lts_lines"
git -C "$REPO" commit -q -m "4.7 is an LTS line" abi/lts_lines
check_v470 && fail_v470 "LTS release without a baseline was not refused"
check_v470 v4.7.0-rc.1 || fail_v470 "release candidate without a baseline refused"
for NAME in rc1 rc.01 rc.0 rc beta.1 rc.1.2; do
    check_v470 "v4.7.0-$NAME" && fail_v470 "accepted as a candidate: $NAME"
done
sed -i.bak 's/OPENVOCS® 4.7.0/OPENVOCS® 4.6.9/' "$REPO/README.md"
git -C "$REPO" commit -q -m "README of another version" README.md
check_v470 v4.7.0-rc.1 && fail_v470 "a candidate with the README of another version"
mv "$REPO/README.md.bak" "$REPO/README.md"
git -C "$REPO" commit -q -m "README of 4.7.0" README.md
echo "version: 4.7.0" > "$REPO/abi/x86_64/BASELINE"
echo "<abi-corpus/>" > "$REPO/abi/x86_64/libov_x2.abi"
echo "<abi-corpus/>" > "$REPO/abi/x86_64/types.abi"
check_v470 && fail_v470 "a baseline which is not committed was accepted"
git -C "$REPO" add abi
git -C "$REPO" commit -q -m "Baseline of 4.7.0"
check_v470 || fail_v470 "LTS release with its baseline was refused"
git -C "$REPO" rm -q abi/x86_64/types.abi
git -C "$REPO" commit -q -m "No types"
check_v470 && fail_v470 "a baseline without types.abi was accepted"
git -C "$REPO" reset -q --hard HEAD^
! grep -q "no line with long term support" "$TMP/err" ||
    fail_v470 "4.7 is an LTS line, and told to be none"

# X.Y.0 of such a line: what soak-release tested, a signed release candidate
echo success > "$TMP/pipeline_status"
create_v470() {
    bash "$RELEASE_TAG" create "${1:-v4.7.0}" --repo "$REPO" \
        --format ssh --key "$TMP/id_allowed" \
        --allowed-signers "$REPO/.allowed_signers" ${2:+"$2"} > "$TMP/err" 2>&1
}
# refused_v470 TEXT WHAT
refused_v470() {
    create_v470 && fail_v470 "tag created: $2"
    grep -q "$1" "$TMP/err" || fail_v470 "not told: $2"
}
soak() {
    printf '[{"name":"plain","status":"success"},{"name":"soak-release","status":"%s"}]\n' \
        "$1" > "$TMP/jobs"
}
soak success
refused_v470 "no release candidate" "no release candidate"
git -C "$REPO" -c tag.gpgSign=false tag -a v4.7.0-rc.1 -m "unsigned" HEAD^
refused_v470 "is not signed" "the release candidate is not signed"
git -C "$REPO" tag -d v4.7.0-rc.1 > /dev/null
git -C "$REPO" checkout -q HEAD^
create_v470 v4.7.0-rc.1 || fail_v470 "a release candidate needs no candidate before"
git -C "$REPO" checkout -q -
echo '[{"name":"plain","status":"success"}]' > "$TMP/jobs"
refused_v470 "'not there'" "no job soak-release"
for answer in failed manual running canceled; do
    soak "$answer"
    refused_v470 "'$answer'" "soak-release is $answer"
done
create_v470 v4.7.0 --force || fail_v470 "--force did not tag"
grep -q "WARNING: the job soak-release" "$TMP/err" || fail_v470 "--force: no warning"
git -C "$REPO" tag -d v4.7.0 > /dev/null
soak success
create_v470 || fail_v470 "refused with a tested release candidate"
git -C "$REPO" tag -d v4.7.0 > /dev/null
echo "int x;" > "$REPO/x.c"
git -C "$REPO" add x.c
git -C "$REPO" commit -q -m "A change after the release candidate"
refused_v470 "changed since v4.7.0-rc.1.*x.c" "sources changed after the candidate"
git -C "$REPO" reset -q --hard HEAD^

git -C "$REPO" tag v4.7.0
echo "<abi-corpus new='yes'/>" > "$REPO/abi/x86_64/libov_x2.abi"
git -C "$REPO" commit -q -m "The baseline made anew" abi
check_v470 && fail_v470 "a baseline which is not the one of the .0 release was accepted"
git -C "$REPO" tag -d v4.7.0 > /dev/null
echo "version: 4.7.1" > "$REPO/abi/x86_64/BASELINE"
git -C "$REPO" commit -q -m "The baseline of a patch" abi/x86_64/BASELINE
check_v470 && fail_v470 "the baseline of a patch release was accepted"
echo "version: 4.6.0" > "$REPO/abi/x86_64/BASELINE"
git -C "$REPO" commit -q -m "Another baseline" abi/x86_64/BASELINE
check_v470 && fail_v470 "the baseline of another line was accepted"
git -C "$REPO" -c gpg.format=ssh -c "user.signingkey=$TMP/id_allowed" \
    tag -s v4.7.0 -m "LTS release without its baseline"
if bash "$RELEASE_TAG" verify v4.7.0 --repo "$REPO" \
    --allowed-signers "$REPO/.allowed_signers" > "$TMP/err" 2>&1; then
    fail_v470 "verify accepted an LTS release without its baseline"
fi

# 8. A patch release: its baseline is the one of the .0 tag, which a clone of a
# job does not have. A tag which cannot be had is an error, not a comparison less
git -C "$REPO" tag -d v4.7.0 > /dev/null
echo "version: 4.7.0" > "$REPO/abi/x86_64/BASELINE"
git -C "$REPO" commit -q -m "The baseline of 4.7.0 again" abi/x86_64/BASELINE
git -C "$REPO" tag v4.7.0
sed -i.bak 's/PATCH := 0/PATCH := 1/' "$REPO/makefiles/makefile_version.mk"
printf '\n## Version 4.7.1 - 2027-02-20\n' >> "$REPO/changelog.md"
printf '# OPENVOCS\n##### OPENVOCS® 4.7.1\n' > "$REPO/README.md"
git -C "$REPO" commit -q -m "Release 4.7.1" makefiles/makefile_version.mk \
    changelog.md README.md
check_v470 v4.7.1 || fail_v470 "a patch release with the baseline of its line was refused"
# shallow NAME: a clone of the last commit, without tags
shallow() {
    git clone -q --depth 1 --no-tags "file://$REPO" "$TMP/$1"
}
check_clone() {
    bash "$RELEASE_TAG" check --repo "$TMP/$1" --tag v4.7.1 > "$TMP/err" 2>&1
}
shallow same
check_clone same || fail_v470 "the tag v4.7.0 was not fetched"
git -C "$TMP/same" rev-parse -q --verify refs/tags/v4.7.0 > /dev/null ||
    fail_v470 "the tag v4.7.0 was not fetched, and not told"
shallow gone
git -C "$TMP/gone" remote set-url origin "file://$TMP/nowhere"
check_clone gone && fail_v470 "a patch release without the tag of its line was accepted"
grep -q "there is no tag v4.7.0" "$TMP/err" || fail_v470 "not told that the tag is missing"
# (a clone with all commits keeps them)
git clone -q --no-tags "file://$REPO" "$TMP/full"
check_clone full || fail_v470 "the tag v4.7.0 was not fetched to a full clone"
[ "$(git -C "$TMP/full" rev-parse --is-shallow-repository)" = false ] ||
    fail_v470 "the history of a clone was cut"
echo "<abi-corpus new='yes'/>" >> "$REPO/abi/x86_64/libov_x2.abi"
git -C "$REPO" commit -q -m "Another baseline in a patch release" abi
shallow other
check_clone other && fail_v470 "another baseline was accepted in a shallow clone"
grep -q "is not the baseline of v4.7.0 any more" "$TMP/err" ||
    fail_v470 "not told that the baseline is another one"

echo "[TEST   ] PASS: SemVer tag creation, SSH signature verification & negative checks"

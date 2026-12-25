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
#       Builds and verifies signed APT (Debian/Ubuntu) and RPM (SUSE/RHEL)
#       package repositories from built .deb / .rpm packages.
#
#       Commands:
#         scripts/build_repo.sh apt [options]
#             --in DIR            Directory containing *.deb packages
#             --out DIR           Output APT repository root
#             --codename NAME     Distribution codename (default: stable)
#             --suite NAME        Suite name (default: stable)
#             --component NAME    Component name (default: main)
#             --origin NAME       Origin field (default: OpenVOCS)
#             --label NAME        Label field (default: OpenVOCS)
#             --url URL           Address the repository is served at, for
#                                 openvocs.sources: URL/apt. Without it a
#                                 placeholder is written, and told.
#                                 The packages are at pool/<codename>/<component>:
#                                 one repository may have several distributions,
#                                 each one lists its own packages only.
#             --key KEY_ID        GPG key ID (or OV_GPG_KEY_ID / OV_GPG_PRIVATE_KEY)
#
#         scripts/build_repo.sh rpm [options]
#             --in DIR            Directory containing *.rpm packages
#             --out DIR           Output RPM repository root
#             --name ID           Repo ID (default: openvocs)
#             --label NAME        Repo display name (default: OpenVOCS)
#             --url URL           The same for openvocs.repo: URL/rpm
#             --key KEY_ID        GPG key ID (or OV_GPG_KEY_ID / OV_GPG_PRIVATE_KEY)
#
#         scripts/build_repo.sh verify-apt --repo DIR [--codename stable] [--keyring FILE]
#         scripts/build_repo.sh verify-rpm --repo DIR [--keyring FILE]
#
#       ------------------------------------------------------------------------

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

CMD="${1:-}"
if [ -z "$CMD" ]; then
    echo "usage: $0 apt|rpm|verify-apt|verify-rpm [options]" >&2
    exit 2
fi
shift

IN_DIR=""
OUT_DIR=""
REPO_DIR=""
CODENAME="stable"
SUITE="stable"
COMPONENT="main"
ORIGIN="OpenVOCS"
LABEL="OpenVOCS"
REPO_NAME="openvocs"
# (there is no public repository: a name which resolves nowhere, RFC 2606)
NO_URL="https://enter-the-address-of-this-repository.invalid"
PUBLIC_URL="$NO_URL"
KEY_ID="${OV_GPG_KEY_ID:-}"
KEYRING_OVERRIDE=""

while [ $# -gt 0 ]; do
    case "$1" in
        --in) IN_DIR="$2"; shift 2 ;;
        --out) OUT_DIR="$2"; shift 2 ;;
        --repo) REPO_DIR="$2"; shift 2 ;;
        --codename) CODENAME="$2"; shift 2 ;;
        --suite) SUITE="$2"; shift 2 ;;
        --component) COMPONENT="$2"; shift 2 ;;
        --origin) ORIGIN="$2"; shift 2 ;;
        --label) LABEL="$2"; shift 2 ;;
        --name) REPO_NAME="$2"; shift 2 ;;
        --url) PUBLIC_URL="$2"; shift 2 ;;
        --key) KEY_ID="$2"; shift 2 ;;
        --keyring) KEYRING_OVERRIDE="$2"; shift 2 ;;
        *)
            echo "unknown option: $1" >&2
            exit 2
            ;;
    esac
done

TMP_WORK="$(mktemp -d)"
chmod 0700 "$TMP_WORK"
cleanup() {
    rm -rf "$TMP_WORK"
}
trap cleanup EXIT

# tell_no_url FILE: it has the placeholder
tell_no_url() {
    [ "$PUBLIC_URL" != "$NO_URL" ] ||
        echo "[REPO   ] NOTE: no --url (OV_REPO_URL): enter the address in $1"
}

PASS_FILE=""
setup_signing() {
    if [ -n "${OV_GPG_PRIVATE_KEY:-}" ]; then
        export GNUPGHOME="$TMP_WORK/gnupg"
        mkdir -p "$GNUPGHOME"
        chmod 0700 "$GNUPGHOME"

        local keyfile="$TMP_WORK/import.key"
        (
            umask 077
            case "$OV_GPG_PRIVATE_KEY" in
                *"BEGIN PGP PRIVATE KEY BLOCK"*)
                    printf '%s\n' "$OV_GPG_PRIVATE_KEY" > "$keyfile"
                    ;;
                *)
                    printf '%s' "$OV_GPG_PRIVATE_KEY" | base64 -d > "$keyfile"
                    ;;
            esac
        )
        chmod 0600 "$keyfile"
        gpg --batch --quiet --import "$keyfile"
        rm -f "$keyfile"

        if [ -z "$KEY_ID" ]; then
            KEY_ID="$(gpg --batch --with-colons --list-secret-keys \
                | awk -F: '$1 == "fpr" { print $10; exit }')"
        fi
    fi

    if [ -n "${OV_GPG_PASSPHRASE_FILE:-}" ]; then
        PASS_FILE="$OV_GPG_PASSPHRASE_FILE"
    elif [ -n "${OV_GPG_PASSPHRASE:-}" ]; then
        PASS_FILE="$TMP_WORK/passphrase"
        (
            umask 077
            printf '%s' "$OV_GPG_PASSPHRASE" > "$PASS_FILE"
        )
        chmod 0600 "$PASS_FILE"
    fi
}

gpg_detach() {
    local target="$1"
    local out="$2"
    local args=(--batch --yes --armor --detach-sign --digest-algo SHA512
        --local-user "$KEY_ID" --output "$out")
    if [ -n "$PASS_FILE" ]; then
        args+=(--pinentry-mode loopback --passphrase-file "$PASS_FILE")
    fi
    gpg "${args[@]}" "$target"
}

gpg_clearsign() {
    local target="$1"
    local out="$2"
    local args=(--batch --yes --clearsign --digest-algo SHA512
        --local-user "$KEY_ID" --output "$out")
    if [ -n "$PASS_FILE" ]; then
        args+=(--pinentry-mode loopback --passphrase-file "$PASS_FILE")
    fi
    gpg "${args[@]}" "$target"
}

# Build APT Packages index and Release file using standard dpkg/apt tools when
# available, with a self-contained Python fallback so repo generation & tests
# work on minimal containers and macOS as well.
generate_apt_metadata() {
    local repo_root="$1"
    local dist_dir="$repo_root/dists/$CODENAME"

    python3 - "$repo_root" "$dist_dir" "$CODENAME" "$SUITE" "$COMPONENT" "$ORIGIN" "$LABEL" <<'PYEOF'
import email.utils
import gzip
import hashlib
import io
import lzma
import os
import subprocess
import sys
import tarfile
import time

repo_root, dist_dir, codename, suite, component, origin, label = sys.argv[1:8]
pool_dir = os.path.join(repo_root, "pool", codename, component)
debs = sorted(f for f in os.listdir(pool_dir) if f.endswith(".deb"))
if not debs:
    sys.stderr.write(f"[REPO   ] ERROR: no .deb packages in {pool_dir}\n")
    sys.exit(1)

def read_deb_control(deb_path):
    """Extract control file text from a .deb (ar archive) via dpkg-deb or pure Python."""
    try:
        res = subprocess.run(
            ["dpkg-deb", "-f", deb_path],
            check=True, capture_output=True, text=True
        )
        return res.stdout
    except (OSError, subprocess.CalledProcessError):
        pass

    with open(deb_path, "rb") as f:
        magic = f.read(8)
        if magic != b"!<arch>\n":
            raise RuntimeError(f"Not an ar archive: {deb_path}")
        while True:
            hdr = f.read(60)
            if len(hdr) < 60:
                break
            name = hdr[:16].decode("ascii", errors="replace").strip().rstrip("/")
            size = int(hdr[48:58].decode("ascii").strip())
            data = f.read(size)
            if size % 2 == 1:
                f.read(1)
            if name.startswith("control.tar"):
                mode = "r:*"
                with tarfile.open(fileobj=io.BytesIO(data), mode=mode) as tf:
                    for m in tf.getmembers():
                        if m.name in ("./control", "control"):
                            return tf.extractfile(m).read().decode("utf-8")
    raise RuntimeError(f"No control file found in {deb_path}")

def file_hashes(path):
    with open(path, "rb") as f:
        data = f.read()
    return (
        len(data),
        hashlib.md5(data).hexdigest(),
        hashlib.sha1(data).hexdigest(),
        hashlib.sha256(data).hexdigest(),
        hashlib.sha512(data).hexdigest(),
    )

by_arch = {}
for deb in debs:
    full = os.path.join(pool_dir, deb)
    rel = os.path.join("pool", codename, component, deb)
    ctrl = read_deb_control(full).strip()
    arch = None
    for line in ctrl.splitlines():
        if line.startswith("Architecture:"):
            arch = line.split(":", 1)[1].strip()
            break
    if not arch:
        raise RuntimeError(f"Missing Architecture field in {deb}")
    size, md5, sha1, sha256, sha512 = file_hashes(full)
    stanza = (
        f"{ctrl}\n"
        f"Filename: {rel}\n"
        f"Size: {size}\n"
        f"MD5sum: {md5}\n"
        f"SHA1: {sha1}\n"
        f"SHA256: {sha256}\n"
        f"SHA512: {sha512}\n"
    )
    by_arch.setdefault(arch, []).append(stanza)

# Architecture: all packages belong in every binary architecture index
all_stanzas = by_arch.pop("all", [])
if not by_arch:
    by_arch["all"] = all_stanzas
else:
    for arch in by_arch:
        by_arch[arch].extend(all_stanzas)

arches = sorted(by_arch.keys())
release_entries = []

for arch in arches:
    bdir = os.path.join(dist_dir, component, f"binary-{arch}")
    os.makedirs(bdir, exist_ok=True)
    pkg_text = ("\n".join(by_arch[arch]) + "\n").encode("utf-8")

    pkg_path = os.path.join(bdir, "Packages")
    with open(pkg_path, "wb") as f:
        f.write(pkg_text)

    gz_path = os.path.join(bdir, "Packages.gz")
    with open(gz_path, "wb") as raw_gz:
        with gzip.GzipFile(filename="", mode="wb", fileobj=raw_gz, mtime=0) as gz:
            gz.write(pkg_text)

    xz_path = os.path.join(bdir, "Packages.xz")
    with open(xz_path, "wb") as f:
        f.write(lzma.compress(pkg_text))

    for p in (pkg_path, gz_path, xz_path):
        rel = os.path.relpath(p, dist_dir)
        release_entries.append((rel, *file_hashes(p)))

epoch = int(os.environ.get("SOURCE_DATE_EPOCH", str(int(time.time()))))
date_str = email.utils.formatdate(epoch, usegmt=True)

lines = [
    f"Origin: {origin}",
    f"Label: {label}",
    f"Suite: {suite}",
    f"Codename: {codename}",
    f"Date: {date_str}",
    f"Architectures: {' '.join(arches)}",
    f"Components: {component}",
    f"Description: {label} APT repository",
]

for header, idx in (("MD5Sum", 2), ("SHA1", 3), ("SHA256", 4), ("SHA512", 5)):
    lines.append(f"{header}:")
    for entry in sorted(release_entries):
        lines.append(f" {entry[idx]} {entry[1]:16d} {entry[0]}")

release_path = os.path.join(dist_dir, "Release")
with open(release_path, "w", encoding="utf-8") as f:
    f.write("\n".join(lines) + "\n")

print(f"[REPO   ] APT metadata generated: {len(debs)} packages, arches={' '.join(arches)}")
PYEOF
}

cmd_apt() {
    if [ -z "$IN_DIR" ] || [ -z "$OUT_DIR" ]; then
        echo "[REPO   ] ERROR: --in DIR and --out DIR are required" >&2
        exit 2
    fi

    local debs=()
    local f
    for f in "$IN_DIR"/*.deb; do
        [ -f "$f" ] && debs+=("$f")
    done
    if [ "${#debs[@]}" -eq 0 ]; then
        echo "[REPO   ] ERROR: no .deb files found in $IN_DIR" >&2
        exit 1
    fi

    setup_signing

    mkdir -p "$OUT_DIR/pool/$CODENAME/$COMPONENT" "$OUT_DIR/dists/$CODENAME"
    for f in "${debs[@]}"; do
        cp -f "$f" "$OUT_DIR/pool/$CODENAME/$COMPONENT/"
    done

    generate_apt_metadata "$OUT_DIR"

    local release="$OUT_DIR/dists/$CODENAME/Release"
    if [ -n "$KEY_ID" ]; then
        if ! command -v gpg >/dev/null 2>&1; then
            echo "[REPO   ] ERROR: gpg required to sign APT Release" >&2
            exit 1
        fi
        gpg_detach "$release" "$OUT_DIR/dists/$CODENAME/Release.gpg"
        gpg_clearsign "$release" "$OUT_DIR/dists/$CODENAME/InRelease"
        gpg --batch --yes --armor --export "$KEY_ID" \
            > "$OUT_DIR/openvocs-archive-keyring.asc"
        gpg --batch --yes --export "$KEY_ID" \
            > "$OUT_DIR/openvocs-archive-keyring.gpg"
        echo "[REPO   ] signed Release.gpg + InRelease and exported keyring"
    else
        echo "[REPO   ] WARN: no GPG key configured; APT repository is UNSIGNED" >&2
    fi

    cat > "$OUT_DIR/openvocs.sources" <<EOF
Types: deb
URIs: ${PUBLIC_URL%/}/apt
Suites: ${CODENAME}
Components: ${COMPONENT}
Signed-By: /usr/share/keyrings/openvocs-archive-keyring.gpg
EOF

    tell_no_url "$OUT_DIR/openvocs.sources"
    echo "[REPO   ] APT repository ready in $OUT_DIR"
}

cmd_rpm() {
    if [ -z "$IN_DIR" ] || [ -z "$OUT_DIR" ]; then
        echo "[REPO   ] ERROR: --in DIR and --out DIR are required" >&2
        exit 2
    fi

    local rpms=()
    local f
    for f in "$IN_DIR"/*.rpm; do
        [ -f "$f" ] && rpms+=("$f")
    done
    if [ "${#rpms[@]}" -eq 0 ]; then
        echo "[REPO   ] ERROR: no .rpm files found in $IN_DIR" >&2
        exit 1
    fi

    setup_signing

    mkdir -p "$OUT_DIR/packages"
    for f in "${rpms[@]}"; do
        cp -f "$f" "$OUT_DIR/packages/"
    done

    if [ -n "$KEY_ID" ]; then
        bash "$SCRIPT_DIR/sign_packages.sh" sign --key "$KEY_ID" \
            --export-key "$OUT_DIR" "$OUT_DIR"/packages/*.rpm
        cp -f "$OUT_DIR/openvocs-archive-keyring.asc" "$OUT_DIR/openvocs-rpm-key.asc"
    fi

    if command -v createrepo_c >/dev/null 2>&1; then
        createrepo_c --quiet --checksum sha256 "$OUT_DIR"
    elif command -v createrepo >/dev/null 2>&1; then
        createrepo --quiet --checksum sha256 "$OUT_DIR"
    else
        echo "[REPO   ] ERROR: createrepo_c (or createrepo) is required to build RPM repodata" >&2
        exit 1
    fi

    if [ -n "$KEY_ID" ]; then
        gpg_detach "$OUT_DIR/repodata/repomd.xml" "$OUT_DIR/repodata/repomd.xml.asc"
        cp -f "$OUT_DIR/openvocs-rpm-key.asc" "$OUT_DIR/repodata/repomd.xml.key"
        echo "[REPO   ] signed repodata/repomd.xml.asc"
    else
        echo "[REPO   ] WARN: no GPG key configured; RPM repository is UNSIGNED" >&2
    fi

    cat > "$OUT_DIR/${REPO_NAME}.repo" <<EOF
[${REPO_NAME}]
name=${LABEL}
baseurl=${PUBLIC_URL%/}/rpm
enabled=1
gpgcheck=1
repo_gpgcheck=1
gpgkey=${PUBLIC_URL%/}/rpm/openvocs-rpm-key.asc
EOF

    tell_no_url "$OUT_DIR/${REPO_NAME}.repo"
    echo "[REPO   ] RPM repository ready in $OUT_DIR"
}

cmd_verify_apt() {
    if [ -z "$REPO_DIR" ] || [ ! -d "$REPO_DIR" ]; then
        echo "[VERIFY ] ERROR: --repo DIR is required" >&2
        exit 2
    fi
    local dist_dir="$REPO_DIR/dists/$CODENAME"
    local keyring="${KEYRING_OVERRIDE:-$REPO_DIR/openvocs-archive-keyring.asc}"

    if [ -f "$dist_dir/Release.gpg" ] || [ -f "$dist_dir/InRelease" ]; then
        if [ ! -f "$keyring" ]; then
            echo "[VERIFY ] FAIL: missing $keyring" >&2
            exit 1
        fi
        local vhome="$TMP_WORK/verify_apt_gpg"
        mkdir -p "$vhome"
        chmod 0700 "$vhome"
        gpg --homedir "$vhome" --batch --quiet --import "$keyring"
        gpg --homedir "$vhome" --batch --quiet --verify \
            "$dist_dir/Release.gpg" "$dist_dir/Release"
        local inrel_plain="$TMP_WORK/InRelease.plain"
        gpg --homedir "$vhome" --batch --quiet --output "$inrel_plain" \
            --decrypt "$dist_dir/InRelease"
        if ! cmp -s "$inrel_plain" "$dist_dir/Release"; then
            echo "[VERIFY ] FAIL: InRelease signed payload differs from Release" >&2
            exit 1
        fi
        echo "[VERIFY ] OK GPG signatures (Release.gpg + InRelease)"
    else
        echo "[VERIFY ] FAIL: APT repository is unsigned (missing Release.gpg / InRelease)" >&2
        exit 1
    fi

    # Verify every SHA256 digest in Release and every .deb SHA256 in Packages.
    python3 - "$REPO_DIR" "$dist_dir" <<'PYEOF'
import hashlib
import os
import sys

repo_root, dist_dir = sys.argv[1:3]
release = os.path.join(dist_dir, "Release")

def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()

in_sha256 = False
checked_meta = 0
packages_files = []
with open(release, "r", encoding="utf-8") as f:
    for line in f:
        if line.startswith("SHA256:"):
            in_sha256 = True
            continue
        if in_sha256:
            if not line.startswith(" "):
                in_sha256 = False
                continue
            digest, size_s, rel = line.strip().split()
            full = os.path.join(dist_dir, rel)
            if not os.path.isfile(full):
                sys.exit(f"[VERIFY ] FAIL: missing metadata file {full}")
            if os.path.getsize(full) != int(size_s):
                sys.exit(f"[VERIFY ] FAIL: size mismatch on {rel}")
            if sha256(full) != digest:
                sys.exit(f"[VERIFY ] FAIL: sha256 mismatch on {rel}")
            checked_meta += 1
            if rel.endswith("/Packages"):
                packages_files.append(full)

checked_debs = 0
for pf in packages_files:
    fname = expected_sha = None
    with open(pf, "r", encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("Filename: "):
                fname = line.split(": ", 1)[1]
            elif line.startswith("SHA256: "):
                expected_sha = line.split(": ", 1)[1]
            elif line == "" and fname and expected_sha:
                full = os.path.join(repo_root, fname)
                if sha256(full) != expected_sha:
                    sys.exit(f"[VERIFY ] FAIL: sha256 mismatch on {fname}")
                checked_debs += 1
                fname = expected_sha = None
        if fname and expected_sha:
            full = os.path.join(repo_root, fname)
            if sha256(full) != expected_sha:
                sys.exit(f"[VERIFY ] FAIL: sha256 mismatch on {fname}")
            checked_debs += 1

if checked_meta == 0 or checked_debs == 0:
    sys.exit("[VERIFY ] FAIL: no metadata or .deb packages verified")

print(f"[VERIFY ] OK APT checksums ({checked_meta} metadata files, {checked_debs} .deb packages)")
PYEOF
}

cmd_verify_rpm() {
    if [ -z "$REPO_DIR" ] || [ ! -d "$REPO_DIR" ]; then
        echo "[VERIFY ] ERROR: --repo DIR is required" >&2
        exit 2
    fi
    local keyring="${KEYRING_OVERRIDE:-$REPO_DIR/openvocs-rpm-key.asc}"
    local repomd="$REPO_DIR/repodata/repomd.xml"
    local sig="$REPO_DIR/repodata/repomd.xml.asc"

    if [ ! -f "$keyring" ] || [ ! -f "$repomd" ] || [ ! -f "$sig" ]; then
        echo "[VERIFY ] FAIL: missing RPM repo signature or keyring" >&2
        exit 1
    fi

    local vhome="$TMP_WORK/verify_rpm_gpg"
    mkdir -p "$vhome"
    chmod 0700 "$vhome"
    gpg --homedir "$vhome" --batch --quiet --import "$keyring"
    gpg --homedir "$vhome" --batch --quiet --verify "$sig" "$repomd"
    echo "[VERIFY ] OK repodata/repomd.xml.asc"

    bash "$SCRIPT_DIR/sign_packages.sh" verify --keyring "$keyring" \
        "$REPO_DIR"/packages/*.rpm
}

case "$CMD" in
    apt) cmd_apt ;;
    rpm) cmd_rpm ;;
    verify-apt) cmd_verify_apt ;;
    verify-rpm) cmd_verify_rpm ;;
    *)
        echo "usage: $0 apt|rpm|verify-apt|verify-rpm [options]" >&2
        exit 2
        ;;
esac

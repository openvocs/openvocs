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
#       Self-test for sign_packages.sh and build_repo.sh:
#       1. Builds a valid synthetic .deb archive (ar + debian-binary +
#          control.tar.gz + data.tar.gz).
#       2. When gpg is installed, generates an ephemeral Ed25519/RSA test key,
#          signs the package with sign_packages.sh, verifies signatures and
#          SHA256SUMS, builds a signed APT repo with build_repo.sh apt,
#          verifies it with verify-apt, and confirms tamper detection rejects
#          both modified .deb payloads and modified Release files.
#       3. When gpg is absent, verifies unsigned APT metadata generation and
#          confirms verify-apt properly rejects unsigned repositories.
#
#       4. SHA256SUMS with and without a key, and what publish_packages.sh uploads
#          (a curl of the test takes it): nothing unsigned, changed, of another
#          version, and no file twice.
#
#       ------------------------------------------------------------------------

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# The test signs with a key of its own. The one of the release is there in the
# jobs of a protected branch or tag, and sign_packages.sh took it instead.
unset OV_GPG_KEY_ID OV_GPG_PRIVATE_KEY OV_GPG_PASSPHRASE OV_GPG_PASSPHRASE_FILE

TMP="$(mktemp -d)"
chmod 0700 "$TMP"
cleanup() {
    rm -rf "$TMP"
}
trap cleanup EXIT

PKG_DIR="$TMP/pkgs"
REPO_DIR="$TMP/repo"
mkdir -p "$PKG_DIR"

# Create a standards-compliant .deb archive in pure Python (works on Linux & macOS).
python3 - "$PKG_DIR/openvocs-test_1.0.0-1_amd64.deb" <<'PYEOF'
import io
import sys
import tarfile

out_path = sys.argv[1]

def make_ar_entry(name, data):
    header = (
        f"{name:<16}"
        f"{0:<12}"
        f"{0:<6}"
        f"{0:<6}"
        f"{'100644':<8}"
        f"{len(data):<10}"
        "`\n"
    ).encode("ascii")
    assert len(header) == 60
    pad = b"\n" if len(data) % 2 == 1 else b""
    return header + data + pad

ctrl_buf = io.BytesIO()
with tarfile.open(fileobj=ctrl_buf, mode="w:gz") as tf:
    ctrl = (
        "Package: openvocs-test\n"
        "Version: 1.0.0-1\n"
        "Architecture: amd64\n"
        "Maintainer: OpenVOCS Release <release@openvocs.org>\n"
        "Description: Synthetic OpenVOCS signing test package\n"
    ).encode("utf-8")
    ti = tarfile.TarInfo("./control")
    ti.size = len(ctrl)
    tf.addfile(ti, io.BytesIO(ctrl))

data_buf = io.BytesIO()
with tarfile.open(fileobj=data_buf, mode="w:gz") as tf:
    payload = b"openvocs-lts-signing-selftest\n"
    ti = tarfile.TarInfo("./usr/share/openvocs/selftest")
    ti.size = len(payload)
    tf.addfile(ti, io.BytesIO(payload))

with open(out_path, "wb") as f:
    f.write(b"!<arch>\n")
    f.write(make_ar_entry("debian-binary", b"2.0\n"))
    f.write(make_ar_entry("control.tar.gz", ctrl_buf.getvalue()))
    f.write(make_ar_entry("data.tar.gz", data_buf.getvalue()))
PYEOF

DEB="$PKG_DIR/openvocs-test_1.0.0-1_amd64.deb"

# SHA256SUMS without a key: there, and told that it is not signed
mkdir "$TMP/unsigned"
cp "$DEB" "$TMP/unsigned/"
echo old > "$TMP/unsigned/SHA256SUMS.asc"
env -u OV_GPG_KEY_ID -u OV_GPG_PRIVATE_KEY bash "$SCRIPT_DIR/sign_packages.sh" \
    sums "$TMP/unsigned/$(basename "$DEB")" 2> "$TMP/err"
if ! grep -q "UNSIGNED" "$TMP/err" || [ -e "$TMP/unsigned/SHA256SUMS.asc" ] ||
    ! grep -q "  $(basename "$DEB")\$" "$TMP/unsigned/SHA256SUMS"; then
    echo "[TEST   ] FAIL: SHA256SUMS without a key" >&2
    exit 1
fi

if command -v gpg >/dev/null 2>&1; then
    export GNUPGHOME="$TMP/gnupg"
    mkdir -p "$GNUPGHOME"
    chmod 0700 "$GNUPGHOME"

    gpg --batch --quiet --passphrase '' --quick-generate-key \
        "OpenVOCS Test Signer <test@openvocs.org>" default default never
    KEY_ID="$(gpg --batch --with-colons --list-secret-keys \
        | awk -F: '$1 == "fpr" { print $10; exit }')"

    # 1. Sign and verify standalone .deb + SHA256SUMS
    bash "$SCRIPT_DIR/sign_packages.sh" sign --key "$KEY_ID" \
        --export-key "$PKG_DIR" "$DEB"
    bash "$SCRIPT_DIR/sign_packages.sh" verify \
        --keyring "$PKG_DIR/openvocs-archive-keyring.asc" "$DEB"

    # 1b. publish_packages.sh, with a curl which keeps the files at $TMP/registry
    mkdir -p "$TMP/dist/debian13" "$TMP/bin" "$TMP/registry"
    cp "$DEB" "$TMP/dist/debian13/"
    echo '{}' > "$TMP/dist/debian13/openvocs.cdx.json"
    bash "$SCRIPT_DIR/sign_packages.sh" sums --key "$KEY_ID" "$TMP"/dist/debian13/*
    cat > "$TMP/bin/curl" <<CURL
#!/usr/bin/env bash
out=/dev/null
put=""
while [ \$# -gt 0 ]; do
    case "\$1" in
        --config) grep -q "JOB-TOKEN: secret-token" "\$2" || exit 2; shift 2 ;;
        --output) out="\$2"; shift 2 ;;
        --upload-file) put="\$2"; shift 2 ;;
        --write-out) shift 2 ;;
        *secret-token*) exit 2 ;;
        --*) shift ;;
        *) url="\$1"; shift ;;
    esac
done
file="$TMP/registry/\$(echo "\$url" | sed 's|^https://||; s|/|_|g')"
if [ -n "\$put" ]; then cp "\$put" "\$file"; printf 201
elif [ -e "\$file" ]; then cp "\$file" "\$out"; printf 200
else printf 404; fi
CURL
    chmod 0755 "$TMP/bin/curl"
    publish() {
        env OV_CURL="$TMP/bin/curl" CI_COMMIT_TAG="${1:-v1.0.0}" \
            CI_API_V4_URL=https://gitlab.example.com/api/v4 CI_PROJECT_ID=7 \
            CI_JOB_TOKEN=secret-token \
            OV_RELEASE_KEYRING="$PKG_DIR/openvocs-archive-keyring.asc" \
            bash "$SCRIPT_DIR/publish_packages.sh" "$TMP/dist" > "$TMP/out" 2>&1
    }
    published() { find "$TMP/registry" -type f | wc -l | tr -d ' '; }
    publish_fails() {
        echo "[TEST   ] FAIL: publish_packages.sh: $1" >&2
        cat "$TMP/out" >&2
        exit 1
    }
    publish v1.0.1 && publish_fails "another version published"
    publish 1.0.0 && publish_fails "published without a tag"
    publish v1.0.0-rc.1 && publish_fails "a release candidate published"
    mv "$TMP/dist/debian13/SHA256SUMS.asc" "$TMP/sums.asc"
    publish && publish_fails "unsigned files published"
    mv "$TMP/sums.asc" "$TMP/dist/debian13/SHA256SUMS.asc"
    cp "$DEB" "$TMP/orig.deb"
    printf 'tamper' >> "$TMP/dist/debian13/$(basename "$DEB")"
    publish && publish_fails "a changed file published"
    cp "$TMP/orig.deb" "$TMP/dist/debian13/$(basename "$DEB")"
    [ "$(published)" = 0 ] || publish_fails "refused, but files uploaded"
    publish || publish_fails "not published"
    [ "$(published)" = 4 ] || publish_fails "$(published) files, not 4"
    publish || publish_fails "again, with the same files"
    for f in "$TMP"/registry/*.deb; do echo other > "$f"; done
    publish && publish_fails "a file which is there was replaced"

    # 1c. The registry redirects to a storage on another host, with a real curl:
    # the token stays with the registry
    if command -v curl > /dev/null 2>&1; then
        cat > "$TMP/registry.py" <<'PYEOF'
import http.server, os, sys, threading
dist, work = sys.argv[1:3]


class Storage(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        with open(os.path.join(work, "storage_headers"), "a") as out:
            out.write(str(self.headers))
        with open(os.path.join(dist, os.path.basename(self.path)), "rb") as f:
            data = f.read()
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *args):
        pass


class Registry(Storage):
    def do_GET(self):
        ok = self.headers.get("JOB-TOKEN") == "secret-token"
        self.send_response(302 if ok else 401)
        self.send_header("Location", "http://localhost:%i/%s" % (
            storage.server_port, os.path.basename(self.path)))
        self.send_header("Content-Length", "0")
        self.end_headers()


storage = http.server.HTTPServer(("127.0.0.1", 0), Storage)
registry = http.server.HTTPServer(("127.0.0.1", 0), Registry)
threading.Thread(target=storage.serve_forever, daemon=True).start()
with open(os.path.join(work, "port.tmp"), "w") as out:
    out.write(str(registry.server_port))
os.rename(os.path.join(work, "port.tmp"), os.path.join(work, "port"))
registry.serve_forever()
PYEOF
        python3 -I "$TMP/registry.py" "$TMP/dist/debian13" "$TMP" &
        REGISTRY=$!
        for _ in $(seq 100); do
            [ ! -e "$TMP/port" ] || break
            sleep 0.1
        done
        RC=0
        env no_proxy='*' CI_COMMIT_TAG=v1.0.0 CI_PROJECT_ID=7 \
            CI_API_V4_URL="http://127.0.0.1:$(cat "$TMP/port")/api/v4" \
            CI_JOB_TOKEN=secret-token \
            OV_RELEASE_KEYRING="$PKG_DIR/openvocs-archive-keyring.asc" \
            bash "$SCRIPT_DIR/publish_packages.sh" "$TMP/dist" \
            > "$TMP/out" 2>&1 || RC=1
        kill "$REGISTRY"
        wait "$REGISTRY" 2> /dev/null || true
        [ "$RC" = 0 ] && grep -q " 0 files of v1.0.0 uploaded" "$TMP/out" ||
            publish_fails "a redirect of the registry is not followed"
        [ -s "$TMP/storage_headers" ] || publish_fails "nothing asked of the storage"
        ! grep -q "secret-token" "$TMP/storage_headers" ||
            publish_fails "the token of the job was sent to another host"
    fi

    # 2. Build and verify signed APT repository
    bash "$SCRIPT_DIR/build_repo.sh" apt \
        --in "$PKG_DIR" --out "$REPO_DIR/apt" \
        --codename stable --suite stable --key "$KEY_ID"
    bash "$SCRIPT_DIR/build_repo.sh" verify-apt \
        --repo "$REPO_DIR/apt" --codename stable

    test -f "$REPO_DIR/apt/openvocs.sources"
    test -f "$REPO_DIR/apt/openvocs-archive-keyring.gpg"
    test -f "$REPO_DIR/apt/dists/stable/InRelease"
    test -f "$REPO_DIR/apt/dists/stable/Release.gpg"

    # 3. Negative test: tamper with .deb in pool -> verify-apt MUST fail
    cp "$REPO_DIR/apt/pool/stable/main/openvocs-test_1.0.0-1_amd64.deb" "$TMP/orig.deb"
    printf 'tamper' >> "$REPO_DIR/apt/pool/stable/main/openvocs-test_1.0.0-1_amd64.deb"
    if bash "$SCRIPT_DIR/build_repo.sh" verify-apt \
        --repo "$REPO_DIR/apt" --codename stable 2>/dev/null; then
        echo "[TEST   ] FAIL: tampered .deb was not rejected" >&2
        exit 1
    fi
    mv "$TMP/orig.deb" "$REPO_DIR/apt/pool/stable/main/openvocs-test_1.0.0-1_amd64.deb"

    # 4. Negative test: tamper with Release -> GPG verify MUST fail
    printf '\n' >> "$REPO_DIR/apt/dists/stable/Release"
    if bash "$SCRIPT_DIR/build_repo.sh" verify-apt \
        --repo "$REPO_DIR/apt" --codename stable 2>/dev/null; then
        echo "[TEST   ] FAIL: tampered Release was not rejected" >&2
        exit 1
    fi

    echo "[TEST   ] PASS: full GPG package signing, APT repo generation, verification & tamper detection"
else
    # Fallback when gpg is not installed: verify APT metadata generation and
    # confirm verify-apt rejects unsigned repositories.
    bash "$SCRIPT_DIR/build_repo.sh" apt \
        --in "$PKG_DIR" --out "$REPO_DIR/apt" \
        --codename stable --suite stable
    test -f "$REPO_DIR/apt/dists/stable/Release"
    test -f "$REPO_DIR/apt/dists/stable/main/binary-amd64/Packages.gz"
    test -f "$REPO_DIR/apt/dists/stable/main/binary-amd64/Packages.xz"
    test -f "$REPO_DIR/apt/openvocs.sources"

    if bash "$SCRIPT_DIR/build_repo.sh" verify-apt \
        --repo "$REPO_DIR/apt" --codename stable 2>/dev/null; then
        echo "[TEST   ] FAIL: unsigned APT repo was not rejected" >&2
        exit 1
    fi

    echo "[TEST   ] PASS: APT metadata generation & unsigned-repo rejection (gpg not installed locally)"
fi

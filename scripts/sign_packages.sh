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
#       Signs and verifies OpenVOCS .deb and .rpm packages using GPG (SHA-512).
#
#       Commands:
#         scripts/sign_packages.sh sign [options] <package...>
#             - Signs .rpm files in-place via rpmsign (when installed) and
#               writes detached .rpm.asc signatures.
#             - Signs .deb files via dpkg-sig (when installed) and writes
#               detached .deb.asc signatures.
#             - Writes SHA256SUMS and SHA256SUMS.asc in the target directory.
#             - Optionally exports public keys (openvocs-archive-keyring.asc
#               and .gpg) when --export-key DIR is given.
#
#         scripts/sign_packages.sh verify --keyring FILE <package...>
#             - Verifies detached .asc signatures, SHA256SUMS.asc + SHA256SUMS
#               (if present), and rpm --checksig on .rpm files.
#
#         scripts/sign_packages.sh sums <file...>
#             - Writes SHA256SUMS of these files (of one directory) next to
#               them, and SHA256SUMS.asc if there is a key. Without a key it
#               tells that nothing is signed. Unlike sign and verify it works
#               without gpg then.
#
#         scripts/sign_packages.sh verify-sums --keyring FILE <SHA256SUMS>
#             - Verifies SHA256SUMS.asc and the files SHA256SUMS lists.
#
#       Environment:
#         OV_GPG_KEY_ID           GPG key ID / fingerprint to sign with
#         OV_GPG_PRIVATE_KEY      Optional ASCII-armored (or base64-encoded
#                                 armored) private key imported into an
#                                 ephemeral GNUPGHOME (for CI/release runners)
#         OV_GPG_PASSPHRASE       Optional passphrase (passed via 0600 file,
#                                 never on argv)
#         OV_GPG_PASSPHRASE_FILE  Optional path to passphrase file
#
#       ------------------------------------------------------------------------

set -euo pipefail

CMD="${1:-}"
if [ -z "$CMD" ]; then
    echo "usage: $0 sign|verify|sums|verify-sums [options] <package...>" >&2
    exit 2
fi
shift

KEY_ID="${OV_GPG_KEY_ID:-}"
EXPORT_KEY_DIR=""
KEYRING=""
FILES=()

while [ $# -gt 0 ]; do
    case "$1" in
        --key)
            KEY_ID="$2"
            shift 2
            ;;
        --export-key)
            EXPORT_KEY_DIR="$2"
            shift 2
            ;;
        --keyring)
            KEYRING="$2"
            shift 2
            ;;
        --)
            shift
            while [ $# -gt 0 ]; do
                FILES+=("$1")
                shift
            done
            ;;
        -*)
            echo "unknown option: $1" >&2
            exit 2
            ;;
        *)
            FILES+=("$1")
            shift
            ;;
    esac
done

if [ "${#FILES[@]}" -eq 0 ]; then
    echo "[SIGN   ] ERROR: no package files specified" >&2
    exit 2
fi

UNSIGNED=0
if [ "$CMD" = "sums" ] && [ -z "$KEY_ID" ] && [ -z "${OV_GPG_PRIVATE_KEY:-}" ]; then
    UNSIGNED=1
fi

if [ "$UNSIGNED" -eq 0 ] && ! command -v gpg >/dev/null 2>&1; then
    echo "[SIGN   ] ERROR: gpg is required" >&2
    exit 1
fi

TMP_WORK="$(mktemp -d)"
chmod 0700 "$TMP_WORK"
cleanup() {
    rm -rf "$TMP_WORK"
}
trap cleanup EXIT

# Prepare isolated GNUPGHOME when OV_GPG_PRIVATE_KEY is supplied.
setup_gpg_env() {
    if [ -n "${OV_GPG_PRIVATE_KEY:-}" ]; then
        export GNUPGHOME="$TMP_WORK/gnupg"
        mkdir -p "$GNUPGHOME"
        chmod 0700 "$GNUPGHOME"

        local keyfile="$TMP_WORK/import.key"
        case "$OV_GPG_PRIVATE_KEY" in
            *"BEGIN PGP PRIVATE KEY BLOCK"*)
                printf '%s\n' "$OV_GPG_PRIVATE_KEY" > "$keyfile"
                ;;
            *)
                printf '%s' "$OV_GPG_PRIVATE_KEY" | base64 -d > "$keyfile"
                ;;
        esac
        chmod 0600 "$keyfile"
        gpg --batch --quiet --import "$keyfile"
        rm -f "$keyfile"

        if [ -z "$KEY_ID" ]; then
            KEY_ID="$(gpg --batch --with-colons --list-secret-keys \
                | awk -F: '$1 == "fpr" { print $10; exit }')"
        fi
    fi

    if [ -z "$KEY_ID" ]; then
        echo "[SIGN   ] ERROR: specify --key or OV_GPG_KEY_ID" >&2
        exit 1
    fi
}

# Build GPG batch signing arguments with secure passphrase file handling.
PASS_FILE=""
prepare_passphrase() {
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

gpg_sign_detach() {
    local target="$1"
    local sig="$2"
    local args=(--batch --yes --armor --detach-sign --digest-algo SHA512
        --local-user "$KEY_ID" --output "$sig")
    if [ -n "$PASS_FILE" ]; then
        args+=(--pinentry-mode loopback --passphrase-file "$PASS_FILE")
    fi
    gpg "${args[@]}" "$target"
}

validate_macro_safe() {
    local label="$1"
    local val="$2"
    case "$val" in
        *"'"*|*'"'*|*"%"*|*'$'*|*'`'*|*'\\'*|*";"*|*"|"*|*"&"*|*"("*|*")"*|*"<"*|*">"*|*$'\n'*|*$'\r'*)
            echo "[SIGN   ] ERROR: unsafe character in $label" >&2
            exit 2
            ;;
    esac
}

validate_key_id() {
    local val="$1"
    validate_macro_safe "key id" "$val"
    if [[ ! "$val" =~ ^[A-Za-z0-9._@+:\ -]+$ ]]; then
        echo "[SIGN   ] ERROR: invalid character in key id" >&2
        exit 2
    fi
}

gpg_sign_rpm() {
    local rpm_file="$1"
    if ! command -v rpmsign >/dev/null 2>&1; then
        echo "[SIGN   ] WARN: rpmsign not installed; skipping embedded RPM header signature for $(basename "$rpm_file")" >&2
        return 0
    fi

    validate_key_id "$KEY_ID"
    # rpm 4 runs the first word, and gives it the others from the second one on,
    # its name (%{__gpg} gpg ...): so does the command it comes with. Without the
    # path it ends with "Could not exec gpg".
    local gpg_cmd
    gpg_cmd="$(command -v gpg)"
    validate_macro_safe "path of gpg" "$gpg_cmd"
    if [ "$(rpm -E '%{__gpg_sign_cmd}' | tr -s ' \t\n' '\n' | sed -n 2p)" = gpg ]; then
        gpg_cmd="$gpg_cmd gpg"
    fi
    gpg_cmd="$gpg_cmd --batch --no-verbose --no-armor --digest-algo sha512"
    if [ -n "$PASS_FILE" ]; then
        validate_macro_safe "passphrase file path" "$PASS_FILE"
        gpg_cmd="$gpg_cmd --pinentry-mode loopback --passphrase-file '$PASS_FILE'"
    fi
    gpg_cmd="$gpg_cmd -u '%{_gpg_name}' -sbo %{__signature_filename} %{?__plaintext_filename}"

    rpmsign \
        --define "_signature gpg" \
        --define "_gpg_name $KEY_ID" \
        --define "__gpg_sign_cmd $gpg_cmd" \
        --addsign "$rpm_file"
}

sha256_file() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{ print $1 }'
    else
        shasum -a 256 "$1" | awk '{ print $1 }'
    fi
}

cmd_sign() {
    setup_gpg_env
    prepare_passphrase

    local out_dir=""
    local f
    for f in "${FILES[@]}"; do
        if [ ! -f "$f" ]; then
            echo "[SIGN   ] ERROR: file not found: $f" >&2
            exit 1
        fi
        local cur_dir
        cur_dir="$(dirname "$f")"
        if [ -z "$out_dir" ]; then
            out_dir="$cur_dir"
        elif [ "$out_dir" != "$cur_dir" ]; then
            echo "[SIGN   ] ERROR: all package files must reside in the same directory ($out_dir vs $cur_dir)" >&2
            exit 2
        fi
        case "$f" in
            *.rpm)
                gpg_sign_rpm "$f"
                gpg_sign_detach "$f" "${f}.asc"
                ;;
            *.deb)
                if command -v dpkg-sig >/dev/null 2>&1; then
                    validate_key_id "$KEY_ID"
                    local gpg_opts="--digest-algo SHA512"
                    if [ -n "$PASS_FILE" ]; then
                        validate_macro_safe "passphrase file path" "$PASS_FILE"
                        gpg_opts="$gpg_opts --batch --pinentry-mode loopback --passphrase-file '$PASS_FILE'"
                    fi
                    dpkg-sig -k "$KEY_ID" -g "$gpg_opts" --sign builder "$f"
                fi
                gpg_sign_detach "$f" "${f}.asc"
                ;;
            *)
                gpg_sign_detach "$f" "${f}.asc"
                ;;
        esac
        echo "[SIGN   ] signed $(basename "$f")"
    done

    # Generate SHA256SUMS and detached signature in the package directory.
    local sums="$out_dir/SHA256SUMS"
    : > "$sums"
    for f in "${FILES[@]}"; do
        printf '%s  %s\n' "$(sha256_file "$f")" "$(basename "$f")" >> "$sums"
    done
    LC_ALL=C sort -k2 -o "$sums" "$sums"
    gpg_sign_detach "$sums" "${sums}.asc"
    echo "[SIGN   ] wrote $(basename "$sums") + $(basename "$sums").asc"

    if [ -n "$EXPORT_KEY_DIR" ]; then
        mkdir -p "$EXPORT_KEY_DIR"
        gpg --batch --yes --armor --export "$KEY_ID" \
            > "$EXPORT_KEY_DIR/openvocs-archive-keyring.asc"
        gpg --batch --yes --export "$KEY_ID" \
            > "$EXPORT_KEY_DIR/openvocs-archive-keyring.gpg"
        echo "[SIGN   ] exported public key to $EXPORT_KEY_DIR"
    fi
}

cmd_sums() {
    local out_dir f
    out_dir="$(dirname "${FILES[0]}")"
    for f in "${FILES[@]}"; do
        if [ ! -f "$f" ] || [ "$(dirname "$f")" != "$out_dir" ]; then
            echo "[SIGN   ] ERROR: no file of $out_dir: $f" >&2
            exit 1
        fi
    done

    local sums="$out_dir/SHA256SUMS"
    for f in "${FILES[@]}"; do
        printf '%s  %s\n' "$(sha256_file "$f")" "$(basename "$f")"
    done | LC_ALL=C sort -k2 > "$TMP_WORK/sums"
    cat "$TMP_WORK/sums" > "$sums"

    # (one of files which are no longer these)
    if [ -e "$sums.asc" ]; then
        rm -f -- "${sums:?}.asc"
    fi

    if [ "$UNSIGNED" -eq 1 ]; then
        echo "[SIGN   ] WARNING: UNSIGNED: no key (OV_GPG_PRIVATE_KEY or" \
            "OV_GPG_KEY_ID), SHA256SUMS has no signature" >&2
        return 0
    fi
    setup_gpg_env
    prepare_passphrase
    gpg_sign_detach "$sums" "$sums.asc"
    echo "[SIGN   ] wrote SHA256SUMS + SHA256SUMS.asc (${#FILES[@]} files)"
}

# verify_sums HOMEDIR SHA256SUMS: its signature, and the files it lists
verify_sums() {
    local home="$1"
    local sums="$2"

    if [ ! -f "$sums.asc" ]; then
        echo "[VERIFY ] FAIL: missing signature: $sums.asc" >&2
        exit 1
    fi
    gpg --homedir "$home" --batch --quiet --verify "$sums.asc" "$sums"
    (
        cd "$(dirname "$sums")"
        if command -v sha256sum >/dev/null 2>&1; then
            sha256sum -c SHA256SUMS >/dev/null
        else
            shasum -a 256 -c SHA256SUMS >/dev/null
        fi
    )
    echo "[VERIFY ] OK SHA256SUMS"
}

cmd_verify_sums() {
    if [ -z "$KEYRING" ] || [ ! -f "$KEYRING" ]; then
        echo "[VERIFY ] ERROR: --keyring FILE is required" >&2
        exit 2
    fi
    local verify_home="$TMP_WORK/verify_gnupg"
    mkdir -p "$verify_home"
    chmod 0700 "$verify_home"
    gpg --homedir "$verify_home" --batch --quiet --import "$KEYRING"
    verify_sums "$verify_home" "${FILES[0]}"
}

cmd_verify() {
    if [ -z "$KEYRING" ] || [ ! -f "$KEYRING" ]; then
        echo "[VERIFY ] ERROR: --keyring FILE is required" >&2
        exit 2
    fi

    local verify_home="$TMP_WORK/verify_gnupg"
    mkdir -p "$verify_home"
    chmod 0700 "$verify_home"
    gpg --homedir "$verify_home" --batch --quiet --import "$KEYRING"

    local rpmdb="$TMP_WORK/rpmdb"
    local has_rpm=0
    if command -v rpm >/dev/null 2>&1; then
        mkdir -p "$rpmdb"
        rpm --dbpath "$rpmdb" --import "$KEYRING" >/dev/null 2>&1 || true
        has_rpm=1
    fi

    local out_dir=""
    local f
    for f in "${FILES[@]}"; do
        if [ ! -f "$f" ]; then
            echo "[VERIFY ] FAIL: missing file: $f" >&2
            exit 1
        fi
        local cur_dir
        cur_dir="$(dirname "$f")"
        if [ -z "$out_dir" ]; then
            out_dir="$cur_dir"
        elif [ "$out_dir" != "$cur_dir" ]; then
            echo "[VERIFY ] ERROR: all package files must reside in the same directory ($out_dir vs $cur_dir)" >&2
            exit 2
        fi
        if [ ! -f "${f}.asc" ]; then
            echo "[VERIFY ] FAIL: missing signature: ${f}.asc" >&2
            exit 1
        fi
        gpg --homedir "$verify_home" --batch --quiet --verify "${f}.asc" "$f"

        if [[ "$f" == *.rpm ]] && [ "$has_rpm" -eq 1 ]; then
            local rpm_out=""
            if ! rpm_out="$(rpm --dbpath "$rpmdb" --checksig "$f" 2>&1)"; then
                echo "[VERIFY ] FAIL: rpm --checksig failed for $f: $rpm_out" >&2
                exit 1
            fi
            case "$rpm_out" in
                *"NOT OK"* | "")
                    echo "[VERIFY ] FAIL: rpm --checksig failed for $f: $rpm_out" >&2
                    exit 1
                    ;;
                *"signatures OK"* | *"pgp"*OK* | *"gpg"*OK*)
                    ;;
                *)
                    echo "[VERIFY ] FAIL: rpm --checksig found no valid PGP signature for $f: $rpm_out" >&2
                    exit 1
                    ;;
            esac
        fi
        echo "[VERIFY ] OK $(basename "$f")"
    done

    if [ -n "$out_dir" ] && [ -f "$out_dir/SHA256SUMS" ]; then
        verify_sums "$verify_home" "$out_dir/SHA256SUMS"
    fi
}

case "$CMD" in
    sign)
        cmd_sign
        ;;
    verify)
        cmd_verify
        ;;
    sums)
        cmd_sums
        ;;
    verify-sums)
        cmd_verify_sums
        ;;
    *)
        echo "usage: $0 sign|verify|sums|verify-sums [options] <package...>" >&2
        exit 2
        ;;
esac

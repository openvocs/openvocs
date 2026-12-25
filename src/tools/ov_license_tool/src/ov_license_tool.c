/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 Spacecomms GmbH

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                http://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. https://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_license_tool.c
        @author         Markus Töpfer
        @date           2026-12-16

        CLI utility for managing OPENVOCS offline Ed25519 licenses:
        generate Ed25519 issuer keys, issue/sign licenses, verify licenses
        (using --public or the compile-time embedded public key), inspect
        license payloads, and create/update signed revocation lists.

        ------------------------------------------------------------------------
*/
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_string.h>
#include <ov_license/ov_license.h>
#include <ov_value/ov_value.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* 100 years */
#define DAYS_MAX 36500

static void print_usage(FILE *out) {

    fprintf(
        out,
        "Usage: ov_license_tool <command> [options]\n\n"
        "Commands:\n"
        "  keygen     --private <priv.pem> --public <pub.pem>\n"
        "             Generate a new Ed25519 issuer keypair. Existing files are\n"
        "             not replaced.\n\n"
        "  issue      --key <priv.pem> --id <id> --customer <name>\n"
        "             --features <f1,f2,...> [--not-before <ISO8601>]\n"
        "             --expires <ISO8601> | --days <N> | --unlimited\n"
        "             [--out <file>]\n"
        "             Issue and sign a license JSON envelope.\n\n"
        "  verify     [--public <pub.pem>] --license <file>\n"
        "             [--crl <revocations.json>] [--feature <name>]\n"
        "             Verify signature, validity window, CRL and feature.\n"
        "             Uses the compile-time embedded key when --public is omitted.\n\n"
        "  show       --license <file>\n"
        "             Decode and display license payload (unverified).\n\n"
        "  revoke     --key <priv.pem> --id <id> [--reason <text>]\n"
        "             [--in <existing_crl.json> [--public <pub.pem>]] [--out <file>]\n"
        "             Create or update a signed revocation list (CRL).\n\n"
        "  verify-crl [--public <pub.pem>] --crl <file>\n"
        "             Verify and print a signed revocation list.\n");
}

static char *read_file_str(const char *path) {

    uint8_t *buf = NULL;
    size_t size = 0;
    if (OV_FILE_SUCCESS !=
        ov_file_read_max(path, &buf, &size, OV_LICENSE_FILE_MAX)) {
        fprintf(stderr, "error: cannot read '%s'\n", path);
        return NULL;
    }
    return (char *)buf;
}

static char *load_public_key_pem(const char *pub_path) {

    if (pub_path) return read_file_str(pub_path);
    const char *emb = ov_license_embedded_public_key();
    if (emb) return ov_string_dup(emb);
    fprintf(stderr,
            "error: --public is required (no embedded public key compiled in)\n");
    return NULL;
}

static bool write_all(int fd, const char *buf, size_t len) {

    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, buf + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (w == 0) {
            errno = EIO;
            return false;
        }
        off += (size_t)w;
    }
    return true;
}

static bool write_output(const char *path, const char *text) {

    if (!path || 0 == strcmp(path, "-")) {
        if (fprintf(stdout, "%s\n", text) < 0 || fflush(stdout) != 0) {
            fprintf(stderr, "error: cannot write stdout: %s\n",
                    strerror(errno));
            return false;
        }
        return true;
    }

    size_t len = strlen(text);
    struct stat st = {0};
    bool non_regular = (0 == stat(path, &st)) && !S_ISREG(st.st_mode);

    if (non_regular) {
        int fd = open(path, O_WRONLY | O_TRUNC);
        if (fd < 0) {
            fprintf(stderr, "error: cannot write '%s': %s\n", path,
                    strerror(errno));
            return false;
        }
        bool ok = write_all(fd, text, len) && write_all(fd, "\n", 1);
        int saved = errno;
        if (close(fd) != 0) {
            if (ok) saved = errno;
            ok = false;
        }
        if (!ok) {
            fprintf(stderr, "error: cannot write '%s': %s\n", path,
                    strerror(saved));
        }
        return ok;
    }

    char tmp[PATH_MAX] = {0};
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp.XXXXXX", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) {
        fprintf(stderr, "error: output path '%s' is too long\n", path);
        return false;
    }

    int fd = mkstemp(tmp);
    if (fd < 0) {
        fprintf(stderr, "error: cannot create temp file for '%s': %s\n", path,
                strerror(errno));
        return false;
    }
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);

    bool ok = write_all(fd, text, len) && write_all(fd, "\n", 1) &&
              (0 == fchmod(fd, 0644)) && (0 == fsync(fd));
    int saved = errno;
    if (close(fd) != 0) {
        if (ok) saved = errno;
        ok = false;
    }
    if (ok && 0 != rename(tmp, path)) {
        saved = errno;
        ok = false;
    }
    if (!ok) {
        unlink(tmp);
        fprintf(stderr, "error: cannot write '%s': %s\n", path,
                strerror(saved));
    }
    return ok;
}

/* Ends the tool if there is none: "verify --crl" without a file must not end as
 * a check without a revocation list. (Nothing is open yet) */
static const char *arg_val(int argc, char **argv, int *idx, const char *flag) {

    if (*idx + 1 >= argc) {
        fprintf(stderr, "error: missing argument for %s\n", flag);
        exit(EXIT_FAILURE);
    }
    (*idx)++;
    return argv[*idx];
}

static int cmd_keygen(int argc, char **argv) {

    const char *priv = NULL, *pub = NULL;
    for (int i = 2; i < argc; i++) {
        if (0 == strcmp(argv[i], "--private"))
            priv = arg_val(argc, argv, &i, "--private");
        else if (0 == strcmp(argv[i], "--public"))
            pub = arg_val(argc, argv, &i, "--public");
        else {
            fprintf(stderr, "error: unknown option '%s'\n", argv[i]);
            return 1;
        }
    }

    if (!priv || !pub) {
        fprintf(stderr, "error: --private and --public are required\n");
        return 1;
    }

    if (!ov_license_keygen_files(priv, pub)) {
        fprintf(stderr, "error: failed to generate the keypair, or one "
                        "of the files exists\n");
        return 1;
    }

    fprintf(stdout,
            "Generated Ed25519 keypair:\n  private: %s (0600)\n  public:  %s\n",
            priv, pub);
    return 0;
}

/* Other ones are allowed, for plugins of somebody else */
static bool is_known_feature(const char *name) {

    static const char *const known[] = {
        "*",    "all",     "siem",     "overview", "fail2ban", "sip_gateway",
        "pbx",  "ed137",   "recorder", "turn",     "alsa_gateway"};

    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++)
        if (0 == strcmp(known[i], name)) return true;

    return false;
}

static int cmd_issue(int argc, char **argv) {

    const char *key_path = NULL, *id = NULL, *customer = NULL;
    const char *features = NULL, *nb_str = NULL, *exp_str = NULL, *out = NULL;
    long days = 0;
    bool unlimited = false;

    for (int i = 2; i < argc; i++) {
        if (0 == strcmp(argv[i], "--key"))
            key_path = arg_val(argc, argv, &i, "--key");
        else if (0 == strcmp(argv[i], "--id"))
            id = arg_val(argc, argv, &i, "--id");
        else if (0 == strcmp(argv[i], "--customer"))
            customer = arg_val(argc, argv, &i, "--customer");
        else if (0 == strcmp(argv[i], "--features"))
            features = arg_val(argc, argv, &i, "--features");
        else if (0 == strcmp(argv[i], "--not-before"))
            nb_str = arg_val(argc, argv, &i, "--not-before");
        else if (0 == strcmp(argv[i], "--expires"))
            exp_str = arg_val(argc, argv, &i, "--expires");
        else if (0 == strcmp(argv[i], "--days")) {
            const char *v = arg_val(argc, argv, &i, "--days");
            char *end = NULL;
            errno = 0;
            days = strtol(v, &end, 10);
            if ((0 != errno) || (end == v) || *end || (0 >= days) ||
                (DAYS_MAX < days)) {
                fprintf(stderr, "error: --days must be 1 to %i\n", DAYS_MAX);
                return 1;
            }
        } else if (0 == strcmp(argv[i], "--out"))
            out = arg_val(argc, argv, &i, "--out");
        else if (0 == strcmp(argv[i], "--unlimited"))
            unlimited = true;
        else {
            fprintf(stderr, "error: unknown option '%s'\n", argv[i]);
            return 1;
        }
    }

    if (!key_path || !id || !customer || !features) {
        fprintf(stderr,
                "error: --key, --id, --customer and --features are required\n");
        return 1;
    }

    // an option which was forgotten is no license for ever
    if (1 != (NULL != exp_str) + (0 < days) + unlimited) {
        fprintf(stderr, "error: one of --expires, --days and --unlimited is "
                        "required\n");
        return 1;
    }

    if ((OV_LICENSE_ID_MAX <= strlen(id)) ||
        (OV_LICENSE_CUSTOMER_MAX <= strlen(customer))) {
        fprintf(stderr, "error: --id or --customer is too long\n");
        return 1;
    }

    ov_license lic = {0};
    lic.version = OV_LICENSE_FORMAT_VERSION;
    snprintf(lic.id, sizeof(lic.id), "%s", id);
    snprintf(lic.customer, sizeof(lic.customer), "%s", customer);
    lic.issued_at = (int64_t)time(NULL);
    lic.not_before = lic.issued_at;

    if (nb_str && !ov_license_time_parse_iso8601(nb_str, &lic.not_before)) {
        fprintf(stderr, "error: invalid --not-before timestamp '%s'\n", nb_str);
        return 1;
    }
    if (exp_str) {
        if (!ov_license_time_parse_iso8601(exp_str, &lic.expires_at)) {
            fprintf(stderr, "error: invalid --expires timestamp '%s'\n",
                    exp_str);
            return 1;
        }
    } else if (days > 0) {
        lic.expires_at = lic.not_before + (int64_t)days * 86400;
    }

    char *copy = strdup(features);
    if (!copy) return 1;
    char *saveptr = NULL;
    for (char *tok = strtok_r(copy, ",", &saveptr); tok;
         tok = strtok_r(NULL, ",", &saveptr)) {
        while (*tok == ' ') tok++;
        for (size_t n = strlen(tok); (0 < n) && (' ' == tok[n - 1]); n--)
            tok[n - 1] = 0;
        if (!*tok) continue;
        if (OV_LICENSE_FEATURE_MAX <= strlen(tok)) {
            fprintf(stderr, "error: feature '%s' is too long\n", tok);
            free(copy);
            return 1;
        }
        if (!is_known_feature(tok))
            fprintf(stderr, "warning: no service or plugin of openvocs needs "
                            "the feature '%s'\n", tok);
        if (lic.feature_count >= OV_LICENSE_FEATURES_MAX) {
            fprintf(stderr, "error: too many features\n");
            free(copy);
            return 1;
        }
        snprintf(lic.features[lic.feature_count++], OV_LICENSE_FEATURE_MAX,
                 "%s", tok);
    }
    free(copy);

    char *priv_pem = read_file_str(key_path);
    if (!priv_pem) return 1;

    char *signed_json = NULL;
    bool ok = ov_license_sign(&lic, priv_pem, &signed_json);
    ov_arch_explicit_bzero(priv_pem, strlen(priv_pem));
    free(priv_pem);

    if (!ok || !signed_json) {
        fprintf(stderr, "error: failed to sign license: check the key, "
                        "the id, the features and the dates\n");
        return 1;
    }

    ok = write_output(out, signed_json);
    free(signed_json);
    return ok ? 0 : 1;
}

static int cmd_verify(int argc, char **argv) {

    const char *pub_path = NULL, *lic_path = NULL, *crl_path = NULL,
               *feature = NULL;
    for (int i = 2; i < argc; i++) {
        if (0 == strcmp(argv[i], "--public"))
            pub_path = arg_val(argc, argv, &i, "--public");
        else if (0 == strcmp(argv[i], "--license"))
            lic_path = arg_val(argc, argv, &i, "--license");
        else if (0 == strcmp(argv[i], "--crl"))
            crl_path = arg_val(argc, argv, &i, "--crl");
        else if (0 == strcmp(argv[i], "--feature"))
            feature = arg_val(argc, argv, &i, "--feature");
        else {
            fprintf(stderr, "error: unknown option '%s'\n", argv[i]);
            return 1;
        }
    }

    if (!lic_path) {
        fprintf(stderr, "error: --license is required\n");
        return 1;
    }

    char *pub_pem = load_public_key_pem(pub_path);
    char *lic_raw = read_file_str(lic_path);
    if (!pub_pem || !lic_raw) {
        free(pub_pem);
        free(lic_raw);
        return 1;
    }

    ov_license_crl *crl = NULL;
    if (crl_path) {
        char *crl_raw = read_file_str(crl_path);
        if (!crl_raw || !ov_license_crl_verify(crl_raw, pub_pem, &crl)) {
            fprintf(stderr, "REJECTED: invalid CRL signature or format\n");
            free(crl_raw);
            free(pub_pem);
            free(lic_raw);
            return 1;
        }
        free(crl_raw);
    }

    ov_license *lic = NULL;
    ov_license_status st = ov_license_verify(lic_raw, pub_pem, 0, crl, &lic);
    if (st == OV_LICENSE_OK && feature && !ov_license_has_feature(lic, feature))
        st = OV_LICENSE_FEATURE_DENIED;

    if (st == OV_LICENSE_OK) {
        fprintf(stdout, "VALID: id=%s customer=\"%s\"\n", lic->id,
                lic->customer);
    } else {
        fprintf(stderr, "REJECTED: status=%s%s%s\n",
                ov_license_status_to_string(st), lic ? " id=" : "",
                lic ? lic->id : "");
    }

    ov_license_free(lic);
    ov_license_crl_free(crl);
    free(pub_pem);
    free(lic_raw);
    return (st == OV_LICENSE_OK) ? 0 : 1;
}

static int cmd_show(int argc, char **argv) {

    const char *lic_path = NULL;
    for (int i = 2; i < argc; i++) {
        if (0 == strcmp(argv[i], "--license"))
            lic_path = arg_val(argc, argv, &i, "--license");
        else {
            fprintf(stderr, "error: unknown option '%s'\n", argv[i]);
            return 1;
        }
    }
    if (!lic_path) {
        fprintf(stderr, "error: --license is required\n");
        return 1;
    }

    char *lic_raw = read_file_str(lic_path);
    if (!lic_raw) return 1;

    ov_license *lic = NULL;
    if (!ov_license_decode_unverified(lic_raw, &lic)) {
        fprintf(stderr, "error: invalid license format\n");
        free(lic_raw);
        return 1;
    }
    free(lic_raw);

    ov_value *val = ov_license_to_value(lic);
    char *pretty = ov_value_json_encode_pretty(val, 2);
    if (pretty) fprintf(stdout, "%s\n", pretty);

    free(pretty);
    ov_value_free(val);
    ov_license_free(lic);
    return 0;
}

static int cmd_revoke(int argc, char **argv) {

    const char *key_path = NULL, *pub_path = NULL, *in_path = NULL,
               *out_path = NULL, *id = NULL, *reason = "revoked";

    for (int i = 2; i < argc; i++) {
        if (0 == strcmp(argv[i], "--key"))
            key_path = arg_val(argc, argv, &i, "--key");
        else if (0 == strcmp(argv[i], "--public"))
            pub_path = arg_val(argc, argv, &i, "--public");
        else if (0 == strcmp(argv[i], "--in"))
            in_path = arg_val(argc, argv, &i, "--in");
        else if (0 == strcmp(argv[i], "--out"))
            out_path = arg_val(argc, argv, &i, "--out");
        else if (0 == strcmp(argv[i], "--id"))
            id = arg_val(argc, argv, &i, "--id");
        else if (0 == strcmp(argv[i], "--reason"))
            reason = arg_val(argc, argv, &i, "--reason");
        else {
            fprintf(stderr, "error: unknown option '%s'\n", argv[i]);
            return 1;
        }
    }

    if (!key_path || !id) {
        fprintf(stderr, "error: --key and --id are required\n");
        return 1;
    }

    ov_license_crl *crl = NULL;
    if (in_path) {
        char *pub_pem = load_public_key_pem(pub_path);
        char *in_raw = read_file_str(in_path);
        bool ok = pub_pem && in_raw &&
                  ov_license_crl_verify(in_raw, pub_pem, &crl);
        free(pub_pem);
        free(in_raw);
        if (!ok) {
            fprintf(stderr, "error: cannot verify existing CRL '%s'\n",
                    in_path);
            return 1;
        }
    } else {
        crl = ov_license_crl_create();
    }

    if (!crl || !ov_license_crl_add(crl, id, (int64_t)time(NULL), reason)) {
        fprintf(stderr, "error: invalid license id '%s'\n", id);
        ov_license_crl_free(crl);
        return 1;
    }

    char *priv_pem = read_file_str(key_path);
    if (!priv_pem) {
        ov_license_crl_free(crl);
        return 1;
    }

    char *signed_crl = NULL;
    bool ok = ov_license_crl_sign(crl, priv_pem, &signed_crl);
    ov_arch_explicit_bzero(priv_pem, strlen(priv_pem));
    free(priv_pem);
    ov_license_crl_free(crl);

    if (!ok || !signed_crl) {
        fprintf(stderr, "error: failed to sign CRL\n");
        return 1;
    }

    ok = write_output(out_path, signed_crl);
    free(signed_crl);
    return ok ? 0 : 1;
}

static int cmd_verify_crl(int argc, char **argv) {

    const char *pub_path = NULL, *crl_path = NULL;
    for (int i = 2; i < argc; i++) {
        if (0 == strcmp(argv[i], "--public"))
            pub_path = arg_val(argc, argv, &i, "--public");
        else if (0 == strcmp(argv[i], "--crl"))
            crl_path = arg_val(argc, argv, &i, "--crl");
        else {
            fprintf(stderr, "error: unknown option '%s'\n", argv[i]);
            return 1;
        }
    }

    if (!crl_path) {
        fprintf(stderr, "error: --crl is required\n");
        return 1;
    }

    char *pub_pem = load_public_key_pem(pub_path);
    char *crl_raw = read_file_str(crl_path);
    if (!pub_pem || !crl_raw) {
        free(pub_pem);
        free(crl_raw);
        return 1;
    }

    ov_license_crl *crl = NULL;
    bool ok = ov_license_crl_verify(crl_raw, pub_pem, &crl);
    free(pub_pem);
    free(crl_raw);

    if (!ok || !crl) {
        fprintf(stderr, "INVALID CRL\n");
        return 1;
    }

    ov_value *val = ov_license_crl_to_value(crl);
    char *pretty = ov_value_json_encode_pretty(val, 2);
    if (pretty) fprintf(stdout, "%s\n", pretty);

    free(pretty);
    ov_value_free(val);
    ov_license_crl_free(crl);
    return 0;
}

int main(int argc, char **argv) {

    if (argc < 2 || 0 == strcmp(argv[1], "-h") ||
        0 == strcmp(argv[1], "--help")) {
        print_usage(stdout);
        return (argc < 2) ? 1 : 0;
    }

    if (0 == strcmp(argv[1], "keygen")) return cmd_keygen(argc, argv);
    if (0 == strcmp(argv[1], "issue")) return cmd_issue(argc, argv);
    if (0 == strcmp(argv[1], "verify")) return cmd_verify(argc, argv);
    if (0 == strcmp(argv[1], "show")) return cmd_show(argc, argv);
    if (0 == strcmp(argv[1], "revoke")) return cmd_revoke(argc, argv);
    if (0 == strcmp(argv[1], "verify-crl")) return cmd_verify_crl(argc, argv);

    fprintf(stderr, "error: unknown command '%s'\n", argv[1]);
    print_usage(stderr);
    return 1;
}

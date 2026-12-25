/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_domain.c
        @author         Markus Töpfer

        @date           2020-12-18


        ------------------------------------------------------------------------
*/
#include "../include/ov_domain.h"
#include "ov_io_internal.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ov_net/ov_config.h>
#include <ov_base/ov_utils.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ov_base/ov_config_keys.h>
#include <ov_encryption/ov_dtls.h>
#include <ov_encryption/ov_pqc.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_file.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      #PRIVATE FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static const ov_domain init = {.magic_byte = OV_DOMAIN_MAGIC_BYTE};

/*----------------------------------------------------------------------------*/

static int ascii_casecmp(const char *a, const char *b) {

    const unsigned char *ua = (const unsigned char *)a;
    const unsigned char *ub = (const unsigned char *)b;

    while (*ua && *ub) {
        int ca = ((*ua >= 'A') && (*ua <= 'Z')) ? (*ua + ('a' - 'A')) : *ua;
        int cb = ((*ub >= 'A') && (*ub <= 'Z')) ? (*ub + ('a' - 'A')) : *ub;
        if (ca != cb)
            return ca - cb;
        ua++;
        ub++;
    }

    int ca = ((*ua >= 'A') && (*ua <= 'Z')) ? (*ua + ('a' - 'A')) : *ua;
    int cb = ((*ub >= 'A') && (*ub <= 'Z')) ? (*ub + ('a' - 'A')) : *ub;
    return ca - cb;
}

/*----------------------------------------------------------------------------*/

static int compare_domains(const void *a, const void *b) {

    const ov_domain *da = (const ov_domain *)a;
    const ov_domain *db = (const ov_domain *)b;

    return ascii_casecmp((const char *)da->config.name.start,
                         (const char *)db->config.name.start);
}

/*----------------------------------------------------------------------------*/

static bool load_certificate(SSL_CTX *ctx, const ov_domain_config *config) {

    if (!ctx || !config)
        goto error;

    // (terminated, see ov_domain_config_verify)
    const char *name = (const char *)config->name.start;

    if (!io_load_certificate(ctx, name, config->certificate.cert,
                             config->certificate.key))
        goto error;

    const char *ca_file =
        config->certificate.ca.file[0] ? config->certificate.ca.file : NULL;
    const char *ca_path =
        config->certificate.ca.path[0] ? config->certificate.ca.path : NULL;

    if (ca_file && !io_check_regular_readable_file(ca_file, false)) {
        ov_log_error("%.*s CA file %s is not a readable regular file",
                     (int)config->name.length, config->name.start, ca_file);
        goto error;
    }

    if (ca_path && !io_check_readable_dir(ca_path)) {
        ov_log_error("%.*s CA path %s is not a readable directory",
                     (int)config->name.length, config->name.start, ca_path);
        goto error;
    }

    if (ca_file || ca_path) {
        if (SSL_CTX_load_verify_locations(ctx, ca_file, ca_path) != 1) {
            char reason[OV_SSL_ERROR_STRING_BUFFER_SIZE] = {0};
            ov_log_error("%s failed to load CA verify locations | %s", name,
                         io_tls_reason(errno, reason, sizeof(reason)));
            goto error;
        }
    }

    ERR_clear_error();
    ov_dtls_ctx_log_expiry(ctx, config->certificate.cert);
    return true;
error:
    ERR_clear_error();
    return false;
}

/*----------------------------------------------------------------------------*/

__attribute__((visibility("hidden"))) bool
ov_domain_init_tls_context(ov_domain *domain) {

    if (!domain)
        goto error;

    if (domain->context.tls) {
        ov_log_error("TLS context for domain |%.*s| already set",
                     (int)domain->config.name.length,
                     domain->config.name.start);
        goto error;
    }

    ERR_clear_error();

    domain->context.tls = SSL_CTX_new(TLS_server_method());
    if (!domain->context.tls) {
        ov_log_error("TLS context for domain |%.*s| - failure",
                     (int)domain->config.name.length,
                     domain->config.name.start);
        goto error;
    }

    /* The end of the input without a close notify counts as the end of
     * the input, as a close notify does: TLS did not write any more after
     * it, and what waited for a peer which ended this way (FIN only, as
     * many do) was never sent. Nothing is lost by it: the user of the io
     * is told about a close, never about how the input ended.
     * Without the option (OpenSSL before 3.0, LibreSSL) such an end is a
     * broken connection: it is closed at once, output waiting for it is
     * dropped (the test of it in ov_io_tls_test.c is built with the
     * option only). */
#ifdef SSL_OP_IGNORE_UNEXPECTED_EOF
    SSL_CTX_set_options(domain->context.tls, SSL_OP_IGNORE_UNEXPECTED_EOF);
#endif

    // Fails if the OpenSSL in use lacks TLS 1.3: never fall back silently
    if ((1 == SSL_CTX_set_min_proto_version(domain->context.tls,
                                            TLS1_3_VERSION)) &&
        (1 == SSL_CTX_set_max_proto_version(domain->context.tls,
                                            TLS1_3_VERSION)) &&
        ov_pqc_configure_tls_ctx_with_policy(domain->context.tls,
                                             domain->config.pqc) &&
        load_certificate(domain->context.tls, &domain->config)) {
        ERR_clear_error();
        return true;
    }

    /* Failure certificate load - cleanup */
    SSL_CTX_free(domain->context.tls);
    domain->context.tls = NULL;

error:
    ERR_clear_error();
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

bool ov_domain_init(ov_domain *domain) {

    if (!domain)
        goto error;

    if (!memcpy(domain, &init, sizeof(ov_domain)))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

void ov_domain_deinit_tls_context(ov_domain *domain) {

    if (!domain)
        goto error;

    if (domain->context.tls) {
        SSL_CTX_free(domain->context.tls);
        domain->context.tls = NULL;
    }

error:
    return;
}

/*----------------------------------------------------------------------------*/

bool ov_domain_array_clean(size_t size, ov_domain *array) {

    if (!array)
        goto error;

    for (size_t i = 0; i < size; i++) {
        array[i].config = (ov_domain_config){0};
        array[i].websocket.config = (ov_websocket_message_config){0};
        ov_domain_deinit_tls_context(&array[i]);
        array[i].websocket.uri = ov_dict_free(array[i].websocket.uri);
        array[i].event_handler.uri = ov_dict_free(array[i].event_handler.uri);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_domain *ov_domain_array_free(size_t size, ov_domain *array) {

    if (!ov_domain_array_clean(size, array))
        return array;

    return ov_data_pointer_free(array);
}

/*----------------------------------------------------------------------------*/

bool ov_domain_config_verify(const ov_domain_config *config) {

    if (!config)
        goto error;

    if ((0 == config->name.length) || (config->name.length > 253) ||
        (0 != config->name.start[config->name.length]))
        goto error;

    for (size_t i = 0; i < config->name.length; i++) {
        uint8_t c = config->name.start[i];
        if ((c <= 0x20) || (c >= 0x7f) || ('/' == c) || ('\\' == c))
            goto error;
        if (('.' == c) && (i + 1 < config->name.length) &&
            ('.' == config->name.start[i + 1]))
            goto error;
    }

    if ((0 == config->path[0]) || (0 == strcmp(config->path, "/"))) {
        ov_log_error("Invalid document root path |%s| domain |%.*s|",
                     config->path, (int)config->name.length,
                     config->name.start);
        goto error;
    }

    if (!io_check_readable_dir(config->path)) {
        ov_log_error("Unsufficient access to path|%s| domain |%.*s|",
                     config->path, (int)config->name.length,
                     config->name.start);
        goto error;
    }

    if (!io_check_regular_readable_file(config->certificate.cert, false)) {
        ov_log_error("Unsufficient access to certificate |%s| domain |%.*s|",
                     config->certificate.cert, (int)config->name.length,
                     config->name.start);
        goto error;
    }

    if (!io_check_regular_readable_file(config->certificate.key, true)) {
        ov_log_error("Unsufficient access to certificate key |%s| domain "
                     "|%.*s|",
                     config->certificate.key, (int)config->name.length,
                     config->name.start);
        goto error;
    }

    if (0 != config->certificate.ca.file[0]) {

        if (!io_check_regular_readable_file(config->certificate.ca.file,
                                            false)) {
            ov_log_error("Unsufficient access to certificate authority file"
                         " |%s| domain |%.*s|",
                         config->certificate.ca.file, (int)config->name.length,
                         config->name.start);

            goto error;
        }
    }

    if (0 != config->certificate.ca.path[0]) {

        if (!io_check_readable_dir(config->certificate.ca.path)) {
            ov_log_error("Unsufficient access to certificate authority path"
                         " |%s| domain |%.*s|",
                         config->certificate.ca.path, (int)config->name.length,
                         config->name.start);

            goto error;
        }
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

struct domain_container {

    size_t next;
    size_t max;
    ov_domain *array;
};

/*----------------------------------------------------------------------------*/

static bool add_config_to_array(const char *key, ov_value *value, void *data) {

    if (!key)
        return true;

    if (!ov_value_cast(value))
        goto error;

    struct domain_container *container = (struct domain_container *)data;

    OV_ASSERT(container->next < container->max);

    if (container->next == container->max)
        goto error;

    if (!ov_domain_init(&container->array[container->next]))
        goto error;

    container->array[container->next].config =
        ov_domain_config_from_value(value);

    // (each file has a name at least)
    if (0 == container->array[container->next].config.name.start[0])
        ov_log_error("DOMAIN LOAD, file %s has no valid domain", key);

    container->next++;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* Left behind by editors and package managers, never a domain of its own
 * (it would be one twice): "x~", "#x#", "x.bak", "x.orig", "x.rej",
 * "x.swp", "x.tmp", "x.dpkg-old" (any ".dpkg-"), "x.rpmnew", "x.rpmsave",
 * "x.rpmorig". Hidden files (".x", vim's ".x.swp") are skipped anyway. */
static bool is_backup_name(const char *name) {

    size_t len = strlen(name);
    if (0 == len)
        return true;

    if ('~' == name[len - 1])
        return true;

    if ((len > 1) && ('#' == name[0]) && ('#' == name[len - 1]))
        return true;

    if (strstr(name, ".dpkg-"))
        return true;

    static const char *endings[] = {".bak",    ".orig",    ".rej",
                                    ".swp",    ".tmp",     ".rpmnew",
                                    ".rpmsave", ".rpmorig"};

    for (size_t i = 0; i < sizeof(endings) / sizeof(endings[0]); ++i) {
        size_t elen = strlen(endings[i]);
        if ((len > elen) && (0 == strcasecmp(name + len - elen, endings[i])))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* All of fd (at most max bytes), NUL terminated */
static char *read_all(const char *path, int fd, size_t max, size_t *size) {

    size_t cap = 4096;
    size_t len = 0;
    char *buf = malloc(cap + 1);

    while (buf) {

        if (len == cap) {

            if (cap >= max) {
                ov_log_error("DOMAIN LOAD, file %s exceeds %zu bytes", path,
                             max);
                break;
            }

            size_t next = (cap <= max / 2) ? 2 * cap : max;
            char *bigger = realloc(buf, next + 1);
            if (!bigger)
                break;

            buf = bigger;
            cap = next;
        }

        ssize_t got = read(fd, buf + len, cap - len);

        if (0 == got) {
            buf[len] = 0;
            *size = len;
            return buf;
        }

        if (0 > got) {

            if (EINTR == errno)
                continue;

            char errbuf[128] = {0};
            ov_log_error("DOMAIN LOAD, could not read %s: %s", path,
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            break;
        }

        len += (size_t)got;
    }

    free(buf);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The domain file name within the directory dfd, checked as a config
 * (ov_config_fd_trusted) and read from the descriptor checked. NULL for
 * one which is no regular file (skipped quietly) and one refused or no
 * JSON (logged). A link is followed: what it points to is checked. */
static ov_value *domain_read_file(int dfd, const char *name,
                                  const char *filename) {

    /* No open of what is no regular file (a FIFO, a device) */
    struct stat st = {0};
    if ((0 != fstatat(dfd, name, &st, 0)) || !S_ISREG(st.st_mode))
        return NULL;

    int fd = openat(dfd, name, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (0 > fd) {
        char errbuf[128] = {0};
        ov_log_error("DOMAIN LOAD, could not open %s: %s", filename,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return NULL;
    }

    // swapped for something else since the fstatat
    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode)) {
        close(fd);
        return NULL;
    }

    if (!ov_config_fd_trusted(fd, filename, false)) {
        ov_log_error("DOMAIN LOAD, file %s refused, ignored.", filename);
        close(fd);
        return NULL;
    }

    ov_value_config config = ov_value_config_default();

    size_t size = 0;
    char *content = read_all(filename, fd, config.limits.max_input_size,
                             &size);
    close(fd);

    if (!content) { // why was logged (but for a lack of memory)
        ov_log_error("DOMAIN LOAD, file %s could not be read, ignored.",
                     filename);
        return NULL;
    }

    ov_value *value = ov_value_json_parse(content, size, config, NULL);
    free(content);

    if (!value) {
        // the domain was missing, and nothing told why
        ov_log_error("DOMAIN LOAD, file %s is no JSON, ignored.", filename);
    }

    return value;
}

/*----------------------------------------------------------------------------*/

static ov_value *domain_read_dir(const char *path) {

    ov_value *value = NULL;
    DIR *dp = NULL;

    if (!path || !io_check_readable_dir(path))
        goto error;

    dp = opendir(path);
    if (!dp) {
        char errbuf[128] = {0};
        ov_log_debug("DOMAIN LOAD, could not open dir %s ERRNO %i | %s",
                     path, errno,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto error;
    }

    /* Who may add a file to it may add a domain (with its certificate and
     * key): of root or the user running it, writable by nobody else */
    if (!ov_config_fd_trusted(dirfd(dp), path, true)) {
        ov_log_error("DOMAIN LOAD, directory %s refused.", path);
        goto error;
    }

    value = ov_value_object();
    if (!value)
        goto error;

    size_t dirlen = strlen(path);
    char filename[PATH_MAX + 1];
    struct dirent *ep = NULL;

    while ((ep = readdir(dp))) {

        /* Skip ".", "..", and hidden dotfiles */
        if ('.' == ep->d_name[0])
            continue;

        if (is_backup_name(ep->d_name)) {
            ov_log_debug("DOMAIN LOAD, backup file %s skipped.", ep->d_name);
            continue;
        }

        int len = snprintf(
            filename, sizeof(filename), "%s%s%s", path,
            ((dirlen > 0) && (path[dirlen - 1] == '/')) ? "" : "/", ep->d_name);

        if ((len < 0) || ((size_t)len >= sizeof(filename))) {
            ov_log_error("DOMAIN LOAD, path of file %s too long.", ep->d_name);
            continue;
        }

        ov_value *content = domain_read_file(dirfd(dp), ep->d_name, filename);
        if (!content)
            continue;

        if (!ov_value_object_set(value, ep->d_name, content)) {
            ov_log_debug("DOMAIN LOAD, file (%s) failure adding content.",
                         filename);
            content = ov_value_free(content);
        }
    }

    (void)closedir(dp);
    return value;
error:
    if (dp) (void)closedir(dp);
    ov_value_free(value);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_domain_load(const char *path, size_t *array_size,
                    ov_domain **array_out) {

    ov_value *conf = NULL;
    ov_domain *arr = NULL;

    size_t entries = 0;

    if (!path || !array_size || !array_out)
        goto error;

    if (*array_out)
        return false;

    conf = domain_read_dir(path);
    if (!conf) {
        ov_log_error("Failed to read domain config dir %s", path);
        goto error;
    }

    ov_log_debug("Reading domains at %s", path);

    entries = ov_value_object_count(conf);
    if (0 == entries)
        goto error;

    arr = calloc(entries, sizeof(ov_domain));
    if (!arr)
        goto error;

    struct domain_container container = (struct domain_container){

        .next = 0, .max = entries, .array = arr

    };

    if (!ov_value_object_for_each(conf, &container, add_config_to_array))
        goto error;

    /* Verify all domain configurations before sorting and initializing TLS */
    for (size_t i = 0; i < entries; i++) {
        if (!ov_domain_config_verify(&arr[i].config))
            goto cleanup;
    }

    /* Deterministic lexicographical order by lowercase domain name */
    qsort(arr, entries, sizeof(ov_domain), compare_domains);

    bool default_selected = false;

    /* Reject case-insensitive duplicates and load TLS contexts */
    for (size_t i = 0; i < entries; i++) {

        if ((i > 0) &&
            (0 == ascii_casecmp((const char *)arr[i - 1].config.name.start,
                                (const char *)arr[i].config.name.start))) {
            ov_log_error("Duplicate domain name configured: |%.*s|",
                         (int)arr[i].config.name.length,
                         arr[i].config.name.start);
            goto cleanup;
        }

        if (arr[i].config.is_default) {

            if (true == default_selected) {
                ov_log_error("More than ONE domain configured as default");
                goto cleanup;
            }

            default_selected = true;
        }

        ov_log_debug("Loaded domain %.*s", (int)arr[i].config.name.length,
                     arr[i].config.name.start);

        if (!ov_domain_init_tls_context(&arr[i]))
            goto cleanup;
    }

    conf = ov_value_free(conf);
    *array_out = arr;
    *array_size = entries;
    return true;

cleanup:

    for (size_t i = 0; i < entries; i++) {
        ov_domain_deinit_tls_context(&arr[i]);
    }

error:
    arr = ov_domain_array_free(entries, arr);
    conf = ov_value_free(conf);
    if (array_size)
        *array_size = 0;
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #CONFIG
 *
 *      ------------------------------------------------------------------------
 */

ov_domain_config ov_domain_config_from_value(const ov_value *value) {

    ov_domain_config cfg = {0};
    if (!value)
        return cfg;

    const ov_value *config = ov_value_object_get(value, OV_KEY_DOMAIN);
    if (!config)
        config = value;

    const char *str = NULL;
    int bytes = 0;

    /* domain name */

    str = ov_value_get_string(ov_value_object_get(config, OV_KEY_NAME));
    if (str) {

        /* NOTE this will work for ASCII domains, but not non ascii */

        // with terminating zero, the name is used as a string
        cfg.name.length = strlen(str);
        if (cfg.name.length >= PATH_MAX)
            goto error;

        memcpy(cfg.name.start, str, cfg.name.length);
    }

    /* document root */

    str = ov_value_get_string(ov_value_object_get(config, OV_KEY_PATH));
    if (str) {

        bytes = snprintf(cfg.path, PATH_MAX, "%s", str);
        if ((bytes < 1) || (bytes >= PATH_MAX))
            goto error;
    }

    /* default */

    if (ov_value_is_true(ov_value_object_get(config, OV_KEY_DEFAULT)))
        cfg.is_default = true;

    /* optional PQC policy ("hybrid" | "strict" | "classical") */

    const ov_value *pqc = ov_value_object_get(config, "pqc");
    str = ov_value_get_string(pqc);

    if (pqc && !ov_value_is_null(pqc) &&
        (!str || !ov_pqc_policy_from_string(str, &cfg.pqc))) {
        ov_log_error("pqc \"%s\" is none of hybrid, strict, classical",
                     str ? str : "(no string)");
        goto error;
    }

    /* optional origins of other servers: "csp": { "origins": [ ... ] } */

    const ov_value *origins =
        ov_value_object_get(ov_value_object_get(config, "csp"), "origins");

    if (origins && !ov_value_is_null(origins)) {

        size_t count = ov_value_array_count(origins);

        if (!ov_value_is_array(origins) ||
            (count > OV_DOMAIN_CSP_ORIGINS_MAX)) {
            ov_log_error("csp/origins is no list of at most %i origins",
                         OV_DOMAIN_CSP_ORIGINS_MAX);
            goto error;
        }

        for (size_t i = 0; i < count; i++) {

            str = ov_value_get_string(ov_value_array_get(origins, i));

            if (!ov_domain_csp_origin_valid(str)) {
                ov_log_error("csp/origins: \"%s\" is no wss:// or https:// "
                             "origin of host and port",
                             str ? str : "(no string)");
                goto error;
            }

            size_t len = strlen(str);
            if ((len > 4) && (0 == strcmp(str + len - 4, ":443"))) len -= 4;

            memcpy(cfg.csp.origin[i], str, len);
            cfg.csp.origin[i][len] = 0;
        }
    }

    /* "hsts": { "subdomains": false } */

    cfg.hsts.no_subdomains = ov_value_is_false(ov_value_object_get(
        ov_value_object_get(config, "hsts"), "subdomains"));

    /* certificate */

    ov_value *cert = ov_value_object_get(config, OV_KEY_CERTIFICATE);
    if (!cert)
        goto done;

    str = ov_value_get_string(ov_value_object_get(cert, OV_KEY_FILE));
    if (!str)
        goto error;

    bytes = snprintf(cfg.certificate.cert, PATH_MAX, "%s", str);
    if ((bytes < 1) || (bytes >= PATH_MAX))
        goto error;

    str = ov_value_get_string(ov_value_object_get(cert, OV_KEY_KEY));
    if (!str)
        goto error;

    bytes = snprintf(cfg.certificate.key, PATH_MAX, "%s", str);
    if ((bytes < 1) || (bytes >= PATH_MAX))
        goto error;

    /* (optional) Authority */
    ov_value *auth = ov_value_object_get(cert, OV_KEY_AUTHORITY);
    if (!auth)
        goto done;

    str = ov_value_get_string(ov_value_object_get(auth, OV_KEY_FILE));
    if (str) {

        bytes = snprintf(cfg.certificate.ca.file, PATH_MAX, "%s", str);
        if ((bytes < 1) || (bytes >= PATH_MAX))
            goto error;
    }

    str = ov_value_get_string(ov_value_object_get(auth, OV_KEY_PATH));
    if (str) {

        bytes = snprintf(cfg.certificate.ca.path, PATH_MAX, "%s", str);
        if ((bytes < 1) || (bytes >= PATH_MAX))
            goto error;
    }

done:
    return cfg;
error:
    // (else it cannot be told from an empty one)
    ov_log_error("config of domain \"%s\" broken: a value is missing, too long "
                 "or invalid - ignored",
                 (cfg.name.length < PATH_MAX) ? (const char *)cfg.name.start
                                              : "");
    return (ov_domain_config){0};
}

/*----------------------------------------------------------------------------*/

bool ov_domain_csp_origin_valid(const char *origin) {

    if (!origin) return false;

    size_t len = strlen(origin);
    if ((len >= OV_DOMAIN_CSP_ORIGIN_MAX) || (len < 7)) return false;

    const char *c = NULL;

    if (0 == strncasecmp(origin, "wss://", 6)) {
        c = origin + 6;
    } else if (0 == strncasecmp(origin, "https://", 8)) {
        c = origin + 8;
    } else {
        return false;
    }

    size_t n = 0;

    if ('[' == *c) {

        for (c++; isxdigit((unsigned char)*c) || (':' == *c) || ('.' == *c);
             c++)
            n++;

        if ((0 == n) || (']' != *c)) return false;
        c++;

    } else {

        const char *host_start = c;

        for (; isalnum((unsigned char)*c) || ('.' == *c) || ('-' == *c); c++)
            n++;

        if ((0 == n) || ('.' == *host_start) || ('-' == *host_start) ||
            ('.' == c[-1]) || ('-' == c[-1]))
            return false;
    }

    if (':' == *c) {

        unsigned long port = 0;
        size_t digits = 0;

        for (c++; isdigit((unsigned char)*c) && (digits < 6); c++, digits++)
            port = port * 10 + (unsigned long)(*c - '0');

        if ((0 == digits) || (0 == port) || (port > 65535)) return false;
    }

    return (0 == *c);
}

/*----------------------------------------------------------------------------*/

ov_value *ov_domain_config_to_value(ov_domain_config config) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    out = ov_value_object();
    if (!out)
        goto error;

    /* domain name */

    if (0 == config.name.start[0]) {
        val = ov_value_null();
    } else {
        val = ov_value_string((char *)config.name.start);
    }

    if (!val || !ov_value_object_set(out, OV_KEY_NAME, val))
        goto error;
    val = NULL;

    /* document root */

    if (0 == config.path[0]) {
        val = ov_value_null();
    } else {
        val = ov_value_string(config.path);
    }

    if (!val || !ov_value_object_set(out, OV_KEY_PATH, val))
        goto error;
    val = NULL;

    /* default */

    if (config.is_default) {
        val = ov_value_true();
        if (!val || !ov_value_object_set(out, OV_KEY_DEFAULT, val))
            goto error;
        val = NULL;
    }

    /* without it a domain of the policy strict is hybrid when it is read */

    val = ov_value_string(ov_pqc_policy_to_string(config.pqc));
    if (!val || !ov_value_object_set(out, "pqc", val))
        goto error;
    val = NULL;

    if (0 != config.csp.origin[0][0]) {

        val = ov_value_object();
        if (!val || !ov_value_object_set(out, "csp", val))
            goto error;

        ov_value *csp = val;
        val = ov_value_array();
        if (!val || !ov_value_object_set(csp, "origins", val))
            goto error;

        ov_value *list = val;
        val = NULL;

        for (size_t i = 0; (i < OV_DOMAIN_CSP_ORIGINS_MAX) &&
                           (0 != config.csp.origin[i][0]);
             i++) {

            val = ov_value_string(config.csp.origin[i]);
            if (!val || !ov_value_array_push(list, val))
                goto error;
            val = NULL;
        }
    }

    if (config.hsts.no_subdomains) {

        val = ov_value_object();
        if (!val || !ov_value_object_set(out, "hsts", val))
            goto error;

        ov_value *hsts = val;
        val = ov_value_false();
        if (!val || !ov_value_object_set(hsts, "subdomains", val))
            goto error;
        val = NULL;
    }

    /* certificate */

    val = ov_value_object();
    if (!val || !ov_value_object_set(out, OV_KEY_CERTIFICATE, val))
        goto error;

    ov_value *cert = val;
    val = NULL;

    if (0 == config.certificate.cert[0]) {
        val = ov_value_null();
    } else {
        val = ov_value_string(config.certificate.cert);
    }

    if (!val || !ov_value_object_set(cert, OV_KEY_FILE, val))
        goto error;
    val = NULL;

    if (0 == config.certificate.key[0]) {
        val = ov_value_null();
    } else {
        val = ov_value_string(config.certificate.key);
    }

    if (!val || !ov_value_object_set(cert, OV_KEY_KEY, val))
        goto error;
    val = NULL;

    val = ov_value_object();
    if (!val || !ov_value_object_set(cert, OV_KEY_AUTHORITY, val))
        goto error;

    ov_value *auth = val;
    val = NULL;

    if (0 == config.certificate.ca.file[0]) {
        val = ov_value_null();
    } else {
        val = ov_value_string(config.certificate.ca.file);
    }

    if (!val || !ov_value_object_set(auth, OV_KEY_FILE, val))
        goto error;
    val = NULL;

    if (0 == config.certificate.ca.path[0]) {
        val = ov_value_null();
    } else {
        val = ov_value_string(config.certificate.ca.path);
    }

    if (!val || !ov_value_object_set(auth, OV_KEY_PATH, val))
        goto error;
    val = NULL;

    return out;
error:
    out = ov_value_free(out);
    val = ov_value_free(val);
    return NULL;
}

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
        @file           ov_vocs_turn.c
        @author         Markus Töpfer
        @date           2026-12-17

        ------------------------------------------------------------------------
*/
#include "../include/ov_vocs_turn.h"

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_base64.h>
#include <ov_base/ov_config_keys.h>
#include <ov_encryption/ov_crypto_util.h>
#include <ov_log/ov_log.h>

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Of the buffer: files with up to 2045 bytes are read, longer ones are no
 * secret (as ov_peer_login) */
#define SECRET_MAX 2048

#define KEY_SECRET "secret"
#define KEY_TTL "ttl"
#define KEY_URLS "urls"
#define KEY_ICE_SERVERS "ice_servers"
#define KEY_USERNAME "username"
#define KEY_CREDENTIAL "credential"
#define KEY_EXPIRES "expires"

/*----------------------------------------------------------------------------*/

static void add_url(ov_vocs_turn_config *out, const char *url) {

    if (!url || (0 == url[0])) {
        ov_log_error("TURN config: an url is no string, ignored");
        return;
    }

    if (strlen(url) >= OV_VOCS_TURN_URL_MAX) {
        ov_log_error("TURN config: url %.40s... is too long, ignored", url);
        return;
    }

    if (out->urls >= OV_VOCS_TURN_URLS_MAX) {
        ov_log_error("TURN config: more than %i urls, %s ignored",
                     OV_VOCS_TURN_URLS_MAX, url);
        return;
    }

    memcpy(out->url[out->urls], url, strlen(url) + 1);
    out->urls++;
}

/*----------------------------------------------------------------------------*/

ov_vocs_turn_config ov_vocs_turn_config_from_value(const ov_value *input) {

    ov_vocs_turn_config out = {0};

    if (!input) return out;

    if (!ov_value_is_object(input)) {
        ov_log_error("TURN config: \"turn\" is no object, ignored");
        return out;
    }

    const char *path = ov_value_get_string(
        ov_value_pointer_get(input, "/" KEY_SECRET "/" OV_KEY_PATH));

    // not cut: some other file was used
    if (path && (0 != path[0]) && (strlen(path) < sizeof(out.secret.path))) {
        memcpy(out.secret.path, path, strlen(path) + 1);
    } else {
        ov_log_error("TURN config: no secret/path (or too long), no TURN "
                     "credentials are handed out");
    }

    const ov_value *val = ov_value_object_get(input, KEY_TTL);
    uint64_t ttl = 0;

    if (val && !ov_value_get_uint64(val, UINT64_MAX, &ttl)) {
        ov_log_error("TURN config: ttl is no valid number, default used");
        ttl = 0;
    }

    if ((0 != ttl) && (ttl < OV_VOCS_TURN_TTL_MIN)) {
        ov_log_warning("TURN config: ttl %" PRIu64 " raised to %llu", ttl,
                       OV_VOCS_TURN_TTL_MIN);
        ttl = OV_VOCS_TURN_TTL_MIN;
    } else if (ttl > OV_VOCS_TURN_TTL_MAX) {
        ov_log_warning("TURN config: ttl %" PRIu64 " lowered to %llu", ttl,
                       OV_VOCS_TURN_TTL_MAX);
        ttl = OV_VOCS_TURN_TTL_MAX;
    }

    out.ttl = ttl;

    val = ov_value_object_get(input, KEY_URLS);

    if (ov_value_is_string(val)) {

        add_url(&out, ov_value_get_string(val));

    } else if (ov_value_is_array(val)) {

        size_t count = ov_value_array_count(val);
        for (size_t i = 0; i < count; i++)
            add_url(&out, ov_value_get_string(ov_value_array_get(val, i)));

    } else if (val) {
        ov_log_error("TURN config: urls is neither string nor array");
    }

    if (0 == out.urls)
        ov_log_error("TURN config: no urls, no TURN credentials are handed "
                     "out");

    return out;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_turn_enabled(const ov_vocs_turn_config *config) {

    return config && (0 != config->secret.path[0]) && (0 < config->urls);
}

/*----------------------------------------------------------------------------*/

void ov_vocs_turn_check(const ov_vocs_turn_config *config) {

    if (!ov_vocs_turn_enabled(config)) return;

    struct stat st = {0};

    if (0 != stat(config->secret.path, &st)) {
        ov_log_error("TURN: cannot access the secret %s, no TURN credentials "
                     "are handed out until it is there",
                     config->secret.path);
        return;
    }

    if (!S_ISREG(st.st_mode)) {
        ov_log_error("TURN: the secret %s is no regular file, no TURN "
                     "credentials are handed out",
                     config->secret.path);
        return;
    }

    /* root:openvocs 0640 is as the files of ov_config.sh are, see
     * ov_peer_login_check_file */
    if ((st.st_mode & (S_IROTH | S_IWOTH | S_IXOTH | S_IWGRP | S_IXGRP)) ||
        ((st.st_mode & S_IRGRP) && (0 != st.st_uid)))
        ov_log_warning("TURN: secret %s is accessible by others (chmod 600, "
                       "or root:openvocs 0640)",
                       config->secret.path);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_turn_credential(const char *secret, const char *user, uint64_t end,
                             char username[OV_VOCS_TURN_USERNAME_MAX],
                             char credential[OV_VOCS_TURN_CREDENTIAL_MAX]) {

    if (!username || !credential) return false;

    memset(username, 0, OV_VOCS_TURN_USERNAME_MAX);
    memset(credential, 0, OV_VOCS_TURN_CREDENTIAL_MAX);

    if (!secret || (0 == secret[0]) || !user) return false;

    int length = snprintf(username, OV_VOCS_TURN_USERNAME_MAX, "%" PRIu64 ":%s",
                          end, user);

    if ((length < 0) || (length >= OV_VOCS_TURN_USERNAME_MAX)) {
        memset(username, 0, OV_VOCS_TURN_USERNAME_MAX);
        return false;
    }

    uint8_t mac[OV_CRYPTO_SHA1_SIZE] = {0};
    size_t mac_length = sizeof(mac);
    uint8_t *base64 = NULL;
    size_t base64_length = 0;
    bool ok = false;

    if (ov_crypto_hmac(OV_CRYPTO_HASH_SHA1, (const uint8_t *)username,
                       (size_t)length, secret, strlen(secret), mac,
                       &mac_length) &&
        (OV_CRYPTO_SHA1_SIZE == mac_length) &&
        ov_base64_encode(mac, mac_length, &base64, &base64_length) && base64 &&
        (base64_length < OV_VOCS_TURN_CREDENTIAL_MAX)) {

        memcpy(credential, base64, base64_length);
        ok = true;
    }

    if (base64) ov_arch_explicit_bzero(base64, base64_length);
    free(base64);
    ov_arch_explicit_bzero(mac, sizeof(mac));

    if (!ok) {
        memset(username, 0, OV_VOCS_TURN_USERNAME_MAX);
        ov_arch_explicit_bzero(credential, OV_VOCS_TURN_CREDENTIAL_MAX);
    }

    return ok;
}

/*----------------------------------------------------------------------------*/

/* The first line of the file. buffer is to be wiped by the caller. A
 * regular file, or a link to one (as up to 4.7.0, and as mounted secrets are).
 * Read for a request of a client, a FIFO at its place stopped the service.
 * @returns length of the secret, 0 if there is none */
static size_t read_secret(const char *path, char buffer[SECRET_MAX]) {

    memset(buffer, 0, SECRET_MAX);

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (0 > fd) return 0;

    struct stat st = {0};
    bool ok = (0 == fstat(fd, &st)) && S_ISREG(st.st_mode);

    size_t total = 0;

    // one more than allowed is read: a longer file is refused, not cut
    while (ok && (total < SECRET_MAX - 2)) {

        const ssize_t got = read(fd, buffer + total, SECRET_MAX - 2 - total);

        if (0 == got) break;
        if (0 < got) total += (size_t)got;
        if ((0 > got) && (EINTR != errno)) ok = false;
    }

    close(fd);

    if (!ok || (total > SECRET_MAX - 3)) {
        ov_arch_explicit_bzero(buffer, SECRET_MAX);
        return 0;
    }

    buffer[total] = 0;
    buffer[strcspn(buffer, "\r\n")] = 0;
    return strlen(buffer);
}

/*----------------------------------------------------------------------------*/

static bool set(ov_value *object, const char *key, ov_value *value) {

    if (ov_value_object_set(object, key, value)) return true;

    ov_value_free(value);
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_value *server_value(const ov_vocs_turn_config *config,
                              const char *username, const char *credential) {

    ov_value *server = ov_value_object();
    ov_value *urls = ov_value_array();

    bool ok = server && urls;

    for (size_t i = 0; ok && (i < config->urls); i++) {

        ov_value *url = ov_value_string(config->url[i]);
        ok = ov_value_array_push(urls, url);
        if (!ok) ov_value_free(url);
    }

    if (ok) {
        ok = set(server, "urls", urls);
        urls = NULL;
    }

    ok = ok && set(server, KEY_USERNAME, ov_value_string(username)) &&
         set(server, KEY_CREDENTIAL, ov_value_string(credential));

    ov_value_free(urls);
    if (ok) return server;

    ov_value_free(server);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vocs_turn_ice_servers(const ov_vocs_turn_config *config,
                                   const char *user, uint64_t now) {

    if (!ov_vocs_turn_enabled(config) || !user) return NULL;

    uint64_t ttl = (0 == config->ttl) ? OV_VOCS_TURN_TTL_DEFAULT : config->ttl;
    if (now > UINT64_MAX - ttl) {
        ov_log_error("TURN: timestamp overflow for %s", user);
        return NULL;
    }
    uint64_t end = now + ttl;

    char secret[SECRET_MAX];
    char username[OV_VOCS_TURN_USERNAME_MAX];
    char credential[OV_VOCS_TURN_CREDENTIAL_MAX];

    bool ok = false;

    if (0 == read_secret(config->secret.path, secret)) {

        ov_log_error("TURN: cannot read the secret %s, no TURN credentials "
                     "handed out",
                     config->secret.path);

    } else if (!ov_vocs_turn_credential(secret, user, end, username,
                                        credential)) {

        ov_log_error("TURN: no credential for %s (name too long?)", user);

    } else {
        ok = true;
    }

    ov_arch_explicit_bzero(secret, sizeof(secret));

    ov_value *out = NULL;
    ov_value *server = NULL;
    ov_value *servers = NULL;

    if (ok) {

        out = ov_value_object();
        servers = ov_value_array();
        server = server_value(config, username, credential);

        ok = out && servers && server && ov_value_array_push(servers, server);
        if (ok) server = NULL;

        /* set() frees servers on failure, so drop our reference always */
        if (ok) {
            ok = set(out, KEY_ICE_SERVERS, servers);
            servers = NULL;
        }

        ok = ok && set(out, KEY_TTL, ov_value_number((double)ttl)) &&
             set(out, KEY_EXPIRES, ov_value_number((double)end));
    }

    ov_arch_explicit_bzero(credential, sizeof(credential));

    ov_value_free(server);
    ov_value_free(servers);

    if (ok) return out;

    ov_value_free(out);
    return NULL;
}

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
        @file           ov_peer_login.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "../include/ov_peer_login.h"

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#include <ov_auth/ov_auth_throttle.h>
#include <ov_value/ov_value_api.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

/* A lock which is waited for that long is logged, see ov_thread_lock_lock */
#define LOCK_USEC (1000ULL * 1000)

/* Of the buffer: files with up to 2045 bytes are read, longer ones are no
 * password */
#define PASSWORD_MAX 2048

struct ov_peer_login {

    char path[PATH_MAX];
    const char *peers;

    ov_thread_lock lock; // one password is checked at a time
    ov_auth_throttle *throttle;
};

/*----------------------------------------------------------------------------*/

ov_peer_login *ov_peer_login_create(const char *path, const char *peers) {

    if (!path || !peers || (0 == path[0]) || (PATH_MAX <= strlen(path)))
        return NULL;

    ov_peer_login *self = calloc(1, sizeof(ov_peer_login));
    if (!self) return NULL;

    if (!ov_thread_lock_init(&self->lock, LOCK_USEC)) {
        free(self);
        return NULL;
    }

    memcpy(self->path, path, strlen(path) + 1);
    self->peers = peers;

    self->throttle = ov_auth_throttle_create(ov_auth_throttle_config_default());
    if (!self->throttle) return ov_peer_login_free(self);

    return self;
}

/*----------------------------------------------------------------------------*/

ov_peer_login *ov_peer_login_free(ov_peer_login *self) {

    if (!self) return NULL;

    self->throttle = ov_auth_throttle_free(self->throttle);
    ov_thread_lock_clear(&self->lock);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

void ov_peer_login_closed(ov_peer_login *self, int socket) {

    if (self) ov_auth_throttle_connection_closed(self->throttle, socket);
}

/*----------------------------------------------------------------------------*/

/* The first line of the file. buffer is to be wiped by the caller.
 * @returns length of the password, 0 if there is none */
static size_t read_password(const char *path, char buffer[PASSWORD_MAX]) {

    memset(buffer, 0, PASSWORD_MAX);

    if (!path || (0 == path[0])) return 0;

    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (0 > fd) return 0;

    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode) ||
        (st.st_size < 0) || ((size_t)st.st_size > PASSWORD_MAX - 3)) {
        close(fd);
        return 0;
    }

    size_t total = 0;
    while (total < PASSWORD_MAX - 2) {
        ssize_t n = read(fd, buffer + total, (PASSWORD_MAX - 2) - total);
        if (0 == n) break;
        if (0 > n) {
            if (EINTR == errno) continue;
            ov_arch_explicit_bzero(buffer, PASSWORD_MAX);
            close(fd);
            return 0;
        }
        total += (size_t)n;
    }
    close(fd);

    if (total > PASSWORD_MAX - 3) {
        ov_arch_explicit_bzero(buffer, PASSWORD_MAX);
        return 0;
    }

    buffer[total] = 0;
    buffer[strcspn(buffer, "\r\n")] = 0;
    return strlen(buffer);
}

/*----------------------------------------------------------------------------*/

/* Whether a and b are equal. Their SHA-256 digests are compared in constant
 * time: the time taken tells nothing about the length or a common prefix. */
static bool equal_in_constant_time(const char *a, size_t a_size, const char *b,
                                   size_t b_size) {

    unsigned char da[EVP_MAX_MD_SIZE] = {0};
    unsigned char db[EVP_MAX_MD_SIZE] = {0};
    unsigned int la = 0;
    unsigned int lb = 0;

    bool ok = EVP_Digest(a, a_size, da, &la, EVP_sha256(), NULL) &&
              EVP_Digest(b, b_size, db, &lb, EVP_sha256(), NULL) &&
              (la == lb) && (0 < la) && (0 == CRYPTO_memcmp(da, db, la));

    ov_arch_explicit_bzero(da, sizeof(da));
    ov_arch_explicit_bzero(db, sizeof(db));
    return ok;
}

/*----------------------------------------------------------------------------*/

/* @returns 0 if the password is right, an error code otherwise */
static uint64_t check_password(const ov_peer_login *self,
                               const char *password) {

    uint64_t code = OV_ERROR_CODE_AUTH;

    char buffer[PASSWORD_MAX];
    size_t size = read_password(self->path, buffer);

    // a file without password is no login for anybody
    if (0 == size) {
        ov_log_error("no password of the %s in %s", self->peers, self->path);
        code = OV_ERROR_CODE_PROCESSING_ERROR;
    } else if (password && equal_in_constant_time(password, strlen(password),
                                                  buffer, size)) {
        code = 0;
    }

    ov_arch_explicit_bzero(buffer, sizeof(buffer));
    return code;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_peer_login_check(ov_peer_login *self, int socket,
                             const ov_value *input) {

    if (!self) return OV_ERROR_CODE_AUTH;

    char buffer[OV_HOST_NAME_MAX] = {0};
    const char *ip = ov_auth_peer_ip(socket, buffer) ? buffer : NULL;

    uint64_t code = OV_ERROR_CODE_AUTH;

    // locked: else a peer guesses with many connections at once
    if (!ov_thread_lock_lock(&self->lock))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    if (!ov_auth_throttle_is_peer_blocked(self->throttle, socket, ip)) {

        code = check_password(self, ov_value_get_string(ov_value_pointer_get(
                                        input, "/parameter/password")));

        if (0 == code)
            ov_auth_throttle_record_success(self->throttle, socket, ip,
                                            NULL, true);
        else if (OV_ERROR_CODE_AUTH == code)
            ov_auth_throttle_record_failure(self->throttle, socket, ip,
                                            NULL);
    }

    ov_thread_lock_unlock(&self->lock);
    return code;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_peer_login_message(const char *path) {

    ov_value *msg = NULL;

    char buffer[PASSWORD_MAX];

    if (0 < read_password(path, buffer)) {

        msg = ov_value_api_message_create(OV_PEER_LOGIN_EVENT, NULL, 0);

        ov_value *password = ov_value_string(buffer);

        if (!ov_value_object_set(ov_value_api_set_parameter(msg), "password",
                                 password)) {
            ov_value_free(password);
            msg = ov_value_free(msg);
        }
    }

    ov_arch_explicit_bzero(buffer, sizeof(buffer));
    return msg;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_peer_login_message_free(ov_value *msg) {

    const char *password =
        ov_value_get_string(ov_value_pointer_get(msg, "/parameter/password"));

    if (password)
        ov_arch_explicit_bzero((void *)password, strlen(password));

    return ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

void ov_peer_login_check_file(const char *path) {

    struct stat st = {0};

    // (one which is not there is logged when it is used)
    if (!path || (0 != stat(path, &st))) return;

    /* root:openvocs 0640 (ov_config.sh): of root, read by the group of the
     * services. Read by the group of a file of another owner, written by
     * its group or accessible by everybody is too much. */
    if ((st.st_mode & (S_IROTH | S_IWOTH | S_IXOTH | S_IWGRP | S_IXGRP)) ||
        ((st.st_mode & S_IRGRP) && (0 != st.st_uid)))
        ov_log_warning("password file %s is accessible by others (chmod 600, "
                       "or root:openvocs 0640)",
                       path);

    char buffer[PASSWORD_MAX];

    if ((4 == read_password(path, buffer)) && (0 == memcmp(buffer, "test", 4)))
        ov_log_warning("password file %s has the password of the examples, "
                       "replace it",
                       path);

    ov_arch_explicit_bzero(buffer, sizeof(buffer));
}

/*----------------------------------------------------------------------------*/

static bool is_loopback(const char *host) {

    if (!host) return false;
    if (0 == strcmp(host, "localhost")) return true;

    struct in_addr v4 = {0};
    if (1 == inet_pton(AF_INET, host, &v4))
        return 127 == (ntohl(v4.s_addr) >> 24);

    struct in6_addr v6 = {0};
    if (1 != inet_pton(AF_INET6, host, &v6)) return false;

    static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};

    if (0 == memcmp(v6.s6_addr, mapped, sizeof(mapped)))
        return 127 == v6.s6_addr[12];

    for (size_t i = 0; i < 15; i++)
        if (0 != v6.s6_addr[i]) return false;

    return 1 == v6.s6_addr[15];
}

/*----------------------------------------------------------------------------*/

bool ov_peer_login_socket_allowed(const ov_socket_configuration *socket,
                                  bool plaintext, const char *name) {

    if (!socket) return false;
    if (!name) name = "socket";

    if ((TLS == socket->type) || (LOCAL == socket->type)) return true;

    if (TCP != socket->type) {
        ov_log_error("%s %s:%u refused: unsupported transport type %i", name,
                     socket->host, socket->port, (int)socket->type);
        return false;
    }

    if (is_loopback(socket->host)) return true;

    if (plaintext) {
        ov_log_warning("%s %s:%u is not TLS and not at a loopback address: "
                       "the password of the login is sent in the clear "
                       "(\"plaintext\" is set)",
                       name, socket->host, socket->port);
        return true;
    }

    ov_log_error("%s %s:%u refused: a login over TCP is sent in the clear, it "
                 "is allowed at a loopback address only. Use TLS, or set "
                 "\"plaintext\" : true if the network is protected otherwise",
                 name, socket->host, socket->port);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_peer_login_path_allowed(const char *path, const char *dir) {

    if (!path || !dir || ('/' != dir[0])) return false;

    size_t dir_len = strlen(dir);
    if (0 == dir_len) return false;

    size_t prefix_len = dir_len;
    if ('/' == dir[dir_len - 1]) {
        if ((0 != strncmp(path, dir, dir_len)) || !path[dir_len])
            return false;
    } else {
        if ((0 != strncmp(path, dir, dir_len)) || ('/' != path[dir_len]) ||
            !path[dir_len + 1])
            return false;
        prefix_len = dir_len + 1;
    }

    size_t path_len = strlen(path);
    if ((path_len >= PATH_MAX) || ('/' == path[path_len - 1])) return false;

    const char *p = path;
    while (*p) {
        while ('/' == *p) p++;
        const char *start = p;
        while (*p && ('/' != *p)) p++;
        size_t len = (size_t)(p - start);
        if ((2 == len) && ('.' == start[0]) && ('.' == start[1])) return false;
    }

    const char *slash = strrchr(path, '/');
    if (!slash || !slash[1]) return false;
    const char *base = slash + 1;

    if (0 == strcmp(base, "password_vocs")) return false;
    size_t base_len = strlen(base);
    if ((base_len > 4) &&
        ((0 == strcasecmp(base + base_len - 4, ".key")) ||
         (0 == strcasecmp(base + base_len - 4, ".pem")) ||
         (0 == strcasecmp(base + base_len - 4, ".crt"))))
        return false;

    char resolved_dir[PATH_MAX] = {0};
    if (!realpath(dir, resolved_dir)) return false;

    size_t end = (size_t)(slash - path);
    char sub[PATH_MAX] = {0};
    for (size_t i = prefix_len; i <= end; i++) {
        if ('/' != path[i]) continue;
        if ((i == prefix_len) || ('/' == path[i - 1])) continue;
        memcpy(sub, path, i);
        sub[i] = 0;
        struct stat st = {0};
        if ((0 != lstat(sub, &st)) || !S_ISDIR(st.st_mode)) return false;
    }

    char parent[PATH_MAX] = {0};
    if (0 == end) {
        parent[0] = '/';
        parent[1] = 0;
    } else {
        memcpy(parent, path, end);
        parent[end] = 0;
    }

    char resolved_parent[PATH_MAX] = {0};
    if (!realpath(parent, resolved_parent)) return false;

    size_t rdir_len = strlen(resolved_dir);
    if (0 != strcmp(resolved_parent, resolved_dir)) {
        if ((1 == rdir_len) && ('/' == resolved_dir[0])) {
            if ('/' != resolved_parent[0]) return false;
        } else if ((0 != strncmp(resolved_parent, resolved_dir, rdir_len)) ||
                   ('/' != resolved_parent[rdir_len])) {
            return false;
        }
    }

    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (0 > fd) return false;

    struct stat st = {0};
    bool ok = (0 == fstat(fd, &st)) && S_ISREG(st.st_mode);
    close(fd);
    return ok;
}

/*----------------------------------------------------------------------------*/

ov_peer_login_local ov_peer_login_local_from_value(const ov_value *config,
                                                   const char *dir) {

    ov_peer_login_local local = {0};

    const ov_value *service = ov_value_object_get(config, "service");

    local.plaintext =
        ov_value_is_true(ov_value_object_get(service, "plaintext"));

    const char *path =
        ov_value_get_string(ov_value_pointer_get(service, "/login/path"));

    int len = 0;

    if (path) {
        len = snprintf(local.path, sizeof(local.path), "%s", path);
    } else if (dir) {
        len = snprintf(local.path, sizeof(local.path), "%s%s%s", dir,
                       ((0 == dir[0]) || ('/' == dir[strlen(dir) - 1])) ? ""
                                                                         : "/",
                       OV_PEER_LOGIN_LOCAL_DEFAULT_FILE);
    }

    // a path cut would be another file
    if ((0 > len) || ((size_t)len >= sizeof(local.path))) {
        ov_log_error("service/login/path is too long");
        local.path[0] = 0;
    }

    return local;
}

/*----------------------------------------------------------------------------*/

bool ov_peer_login_local_apply(const ov_peer_login_local *local, char *path,
                               size_t size, bool *plaintext, const char *name) {

    if (!local || !path || (0 == size) || !plaintext) return false;
    if (!name) name = "service";

    if ((0 != path[0]) && (0 != strncmp(path, local->path, size)))
        ov_log_warning("%s: login/path assigned by the control is ignored, "
                       "the password file is the one of the local config "
                       "(control/service/login/path): %s",
                       name, local->path);

    if (*plaintext && !local->plaintext)
        ov_log_warning("%s: \"plaintext\" assigned by the control is ignored, "
                       "it is taken from the local config only "
                       "(control/service/plaintext)",
                       name);

    *plaintext = local->plaintext;

    if (strlen(local->path) >= size) {
        path[0] = 0;
        return false;
    }

    snprintf(path, size, "%s", local->path);
    return true;
}

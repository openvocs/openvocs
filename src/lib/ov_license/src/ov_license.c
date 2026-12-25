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
        @file           ov_license.c
        @author         Markus Töpfer
        @date           2026-12-16

        Implementation of ov_license.h (Ed25519 signing/verification,
        compile-time embedded public key support, CRL & local rejection store,
        ISO-8601 time parsing, atomic persistence).

        ------------------------------------------------------------------------
*/
#include "../include/ov_license.h"

#ifdef OV_LICENSE_HAS_EMBEDDED_KEY_HEADER
#include "ov_license_embedded_key.h"
#endif

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_base64.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_log/ov_log.h>

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

#define LICENSE_LOCK_USEC (1000 * 1000)
#define ED25519_SIG_LEN 64

/* The latest time of the clock seen is saved at most this often: a clock set
 * back does not make an expired license valid again, also after a restart */
#define STATE_SAVE_SECS 3600

/* A time which could not be saved is tried again after that at the earliest,
 * not with each check */
#define STATE_SAVE_RETRY_SECS 60

/* The latest time seen advances with the monotonic clock: by the time which
 * passed and this slack. A clock set forward by mistake is used while it is
 * wrong, but is not kept: once it is set right, the licenses are valid
 * again. The time the clock was ahead at the start (a downtime) is made up
 * with an eighth more than the time which passes, but not more than the
 * monotonic clock proves if the latest time seen is of the same boot. */
#define SEEN_SLACK_SECS 60
#define SEEN_CATCH_UP_DIVISOR 8

static int64_t clock_wall(void) { return (int64_t)time(NULL); }

/* Since the boot, also while suspended: compared with the one saved by
 * another process (or before a restart) of the same boot */
static int64_t clock_monotonic(void) {

    struct timespec ts = {0};
#if defined(CLOCK_BOOTTIME)
    clock_gettime(CLOCK_BOOTTIME, &ts);
#else
    // macOS: goes on while asleep
    clock_gettime(CLOCK_MONOTONIC, &ts);
#endif
    return (int64_t)ts.tv_sec;
}

/* Some id of this boot, empty if there is none */
static void read_boot_id(char *out, size_t size) {

    out[0] = 0;

#if defined(__APPLE__)
    size_t length = size;
    if ((0 != sysctlbyname("kern.bootsessionuuid", out, &length, NULL, 0)) ||
        (0 == length))
        out[0] = 0;
    out[size - 1] = 0;
#else
    FILE *file = fopen("/proc/sys/kernel/random/boot_id", "r");
    if (!file) return;
    if (!fgets(out, (int)size, file)) out[0] = 0;
    fclose(file);
    out[strcspn(out, "\r\n")] = 0;
#endif
}

/* (seams of the tests) */
static int64_t (*license_wall_clock)(void) = clock_wall;
static int64_t (*license_monotonic_clock)(void) = clock_monotonic;

struct ov_license_store {

    ov_license_store_config config;
    ov_thread_lock lock;

    char license_path[PATH_MAX];
    char crl_path[PATH_MAX];
    char rejected_path[PATH_MAX];
    char state_path[PATH_MAX];

    bool key_embedded; // compiled in, see ov_license_is_key_embedded
    char boot_id[64];  // of this boot, empty if unknown
    char *pub_pem_inline; /* copy of config.public_key_pem if provided */
    char *pub_pem;

    ov_license *license; // verified
    ov_license_status base_status;
    bool kept; // its file is gone or invalid

    ov_license_crl *signed_crl;
    ov_license_crl *local_rejected;
    bool rejected_unread; // there is a file, which was never read

    /* Kept in state_path, next to rejected.json: a restart must not forget
     * them, else an older CRL, or none, and a clock set back made a revoked
     * or expired license valid again */
    struct {

        int64_t crl_updated_at; // of the newest CRL accepted
        bool crl_seen;          // there was one
        int64_t last_seen;      // latest time of the clock
        int64_t saved_seen;     // last_seen when it was saved
        bool read;              // the file was read once
        bool unread;            // there is one, which was never read
        bool save_failed;       // at the last try, which was at
        int64_t save_failed_at; // (of the monotonic clock)
        bool seen_mono_known;   // last_seen is of this boot
        int64_t seen_mono;      // the monotonic clock at last_seen then
        bool rollback_logged;

        bool anchored;        // anchor set: at the first look at the clock
        int64_t anchor_seen;  // last_seen then (or the clock if none)
        int64_t anchor_mono;  // the monotonic clock then
        int64_t anchor_lag;   // the clock was ahead of anchor_seen then

    } state;
};

/*----------------------------------------------------------------------------*/
/* Compile-time embedded Ed25519 public key                                   */
/*----------------------------------------------------------------------------*/

const char *ov_license_embedded_public_key(void) {

#ifdef OV_LICENSE_EMBEDDED_PUBLIC_KEY
    static const char key[] = OV_LICENSE_EMBEDDED_PUBLIC_KEY;
    if (key[0] != '\0') return key;
#endif
    return NULL;
}

bool ov_license_is_key_embedded(void) {

    return NULL != ov_license_embedded_public_key();
}

/*----------------------------------------------------------------------------*/
/* Core vs. licensed service / plugin classification                          */
/*----------------------------------------------------------------------------*/

bool ov_license_daemon_is_core(const char *type) {

    if (!type || !type[0]) return false;

    return (0 == strcmp(type, "vocs")) || (0 == strcmp(type, "mixer")) ||
           (0 == strcmp(type, "ice_proxy")) || (0 == strcmp(type, "vad")) ||
           (0 == strcmp(type, "merge")) ||
           (0 == strcmp(type, "interconnect")) ||
           (0 == strcmp(type, "control"));
}

const char *ov_license_feature_for_daemon(const char *type) {

    if (!type || !type[0] || ov_license_daemon_is_core(type)) return NULL;

    if (0 == strcmp(type, "sip")) return "sip_gateway";
    if (0 == strcmp(type, "turn_server")) return "turn";

    return type;
}

const char *ov_license_feature_for_plugin(const char *plugin_name) {

    if (!plugin_name || !plugin_name[0]) return "unknown";

    if (0 == strcmp(plugin_name, "ov_siem_plugin")) return "siem";
    if (0 == strcmp(plugin_name, "ov_overview_plugin")) return "overview";
    if (0 == strcmp(plugin_name, "ov_fail2ban_plugin")) return "fail2ban";
    if (0 == strcmp(plugin_name, "ov_sip_plugin")) return "sip_gateway";
    if (0 == strcmp(plugin_name, "ov_ed137_plugin")) return "ed137";
    if (0 == strcmp(plugin_name, "ov_alsa_gateway_plugin"))
        return "alsa_gateway";
    if (0 == strcmp(plugin_name, "ov_recorder_plugin") ||
        0 == strcmp(plugin_name, "ov_recorder_request_plugin"))
        return "recorder";

    return plugin_name;
}

/*----------------------------------------------------------------------------*/
/* Status strings                                                             */
/*----------------------------------------------------------------------------*/

const char *ov_license_status_to_string(ov_license_status status) {

    switch (status) {
    case OV_LICENSE_OK:
        return "ok";
    case OV_LICENSE_MISSING:
        return "missing";
    case OV_LICENSE_INVALID_FORMAT:
        return "invalid_format";
    case OV_LICENSE_INVALID_SIGNATURE:
        return "invalid_signature";
    case OV_LICENSE_NOT_YET_VALID:
        return "not_yet_valid";
    case OV_LICENSE_EXPIRED:
        return "expired";
    case OV_LICENSE_REVOKED:
        return "revoked";
    case OV_LICENSE_FEATURE_DENIED:
        return "feature_denied";
    }
    return "unknown";
}

/*----------------------------------------------------------------------------*/
/* ISO-8601 UTC time helpers                                                  */
/*----------------------------------------------------------------------------*/

static bool parse_digits(const char *p, size_t n, int *out) {

    int val = 0;
    for (size_t i = 0; i < n; i++) {
        if (!isdigit((unsigned char)p[i])) return false;
        val = val * 10 + (p[i] - '0');
    }
    *out = val;
    return true;
}

bool ov_license_time_parse_iso8601(const char *str, int64_t *out_epoch) {

    if (!str || !out_epoch) return false;

    size_t len = strlen(str);
    int year = 0, mon = 0, day = 0, hour = 0, min = 0, sec = 0;

    if (len == 10 && str[4] == '-' && str[7] == '-') {
        if (!parse_digits(str, 4, &year) || !parse_digits(str + 5, 2, &mon) ||
            !parse_digits(str + 8, 2, &day))
            return false;
    } else if (len == 20 && str[4] == '-' && str[7] == '-' &&
               (str[10] == 'T' || str[10] == 't') && str[13] == ':' &&
               str[16] == ':' && (str[19] == 'Z' || str[19] == 'z')) {
        if (!parse_digits(str, 4, &year) || !parse_digits(str + 5, 2, &mon) ||
            !parse_digits(str + 8, 2, &day) ||
            !parse_digits(str + 11, 2, &hour) ||
            !parse_digits(str + 14, 2, &min) ||
            !parse_digits(str + 17, 2, &sec))
            return false;
    } else {
        return false;
    }

    if (year < 1970 || year > 2999 || mon < 1 || mon > 12 || day < 1 ||
        day > 31 || hour < 0 || hour > 23 || min < 0 || min > 59 || sec < 0 ||
        sec > 59)
        return false;

    struct tm tm = {0};
    tm.tm_year = year - 1900;
    tm.tm_mon = mon - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = min;
    tm.tm_sec = sec;

    time_t t = timegm(&tm);
    if (t == (time_t)-1) return false;

    struct tm check = {0};
    if (!gmtime_r(&t, &check)) return false;
    if (check.tm_year != year - 1900 || check.tm_mon != mon - 1 ||
        check.tm_mday != day || check.tm_hour != hour ||
        check.tm_min != min || check.tm_sec != sec)
        return false;

    *out_epoch = (int64_t)t;
    return true;
}

bool ov_license_time_format_iso8601(int64_t epoch, char *buf, size_t size) {

    if (!buf || size < 21 || epoch < 0) return false;

    time_t t = (time_t)epoch;
    struct tm tm = {0};
    if (!gmtime_r(&t, &tm)) return false;

    int n = snprintf(buf, size, "%04d-%02d-%02dT%02d:%02d:%02dZ",
                     tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
                     tm.tm_min, tm.tm_sec);
    return (n == 20);
}

/*----------------------------------------------------------------------------*/
/* File helpers                                                               */
/*----------------------------------------------------------------------------*/

static bool ensure_dir(const char *path) {

    if (!path || !path[0]) return false;

    char tmp[PATH_MAX] = {0};
    size_t len = strlen(path);
    if (len >= sizeof(tmp)) return false;
    memcpy(tmp, path, len + 1);

    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (0 != mkdir(tmp, 0750) && errno != EEXIST) return false;
            *p = '/';
        }
    }
    if (0 != mkdir(tmp, 0750) && errno != EEXIST) return false;
    return true;
}

static bool ensure_parent_dir(const char *file_path) {

    if (!file_path || !file_path[0]) return false;

    const char *slash = strrchr(file_path, '/');
    if (!slash || slash == file_path) return true;

    char dir[PATH_MAX] = {0};
    size_t len = (size_t)(slash - file_path);
    if (len >= sizeof(dir)) return false;
    memcpy(dir, file_path, len);
    dir[len] = '\0';
    return ensure_dir(dir);
}

/* @param replace  false: fails if the file exists */
static bool write_file_atomic(const char *path, const uint8_t *data,
                              size_t len, mode_t mode, bool replace) {

    if (!path || !path[0] || (!data && len > 0)) return false;

    // it could not be read again
    if (OV_LICENSE_FILE_MAX < len) {
        ov_log_error("license: %s exceeds %i bytes", path, OV_LICENSE_FILE_MAX);
        return false;
    }

    char tmp[PATH_MAX] = {0};
    int fd = -1;
    if (replace) {
        int n = snprintf(tmp, sizeof(tmp), "%s.tmp.XXXXXX", path);
        if (n <= 0 || (size_t)n >= sizeof(tmp)) return false;
        fd = mkstemp(tmp);
        if (fd >= 0) (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    } else {
        int n = snprintf(tmp, sizeof(tmp), "%s", path);
        if (n <= 0 || (size_t)n >= sizeof(tmp)) return false;
        fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                  mode);
    }
    if (fd < 0) return false;

    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w <= 0) {
            if (w < 0 && errno == EINTR) continue;
            close(fd);
            unlink(tmp);
            return false;
        }
        off += (size_t)w;
    }

    if (0 != fchmod(fd, mode)) {
        close(fd);
        unlink(tmp);
        return false;
    }
    bool synced = (0 == fsync(fd));
    if ((0 != close(fd)) || !synced) {
        unlink(tmp);
        return false;
    }

    if (replace && (0 != rename(tmp, path))) {
        unlink(tmp);
        return false;
    }

    const char *slash = strrchr(path, '/');
    if (slash) {
        char dir[PATH_MAX] = {0};
        size_t dlen = (slash == path) ? 1 : (size_t)(slash - path);
        if (dlen < sizeof(dir)) {
            memcpy(dir, path, dlen);
            dir[dlen] = '\0';
            if (!ov_dir_sync(dir))
                ov_log_warning("license: failed to sync directory %s", dir);
        }
    } else if (!ov_dir_sync(".")) {
        ov_log_warning("license: failed to sync current directory");
    }

    return true;
}

static char *read_text_file(const char *path) {

    if (!path || !path[0]) return NULL;

    // each of the files is optional: no error each time it is read again
    if ((0 != access(path, F_OK)) && (ENOENT == errno)) return NULL;

    uint8_t *buf = NULL;
    size_t size = 0;
    if (OV_FILE_SUCCESS !=
        ov_file_read_max(path, &buf, &size, OV_LICENSE_FILE_MAX))
        return NULL;
    return (char *)buf;
}

/*----------------------------------------------------------------------------*/
/* Validation helpers                                                         */
/*----------------------------------------------------------------------------*/

static bool valid_id(const char *id) {

    if (!id || !id[0]) return false;
    size_t len = strlen(id);
    if (len >= OV_LICENSE_ID_MAX) return false;

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)id[i];
        if (!isalnum(c) && c != '-' && c != '_' && c != '.') return false;
    }
    return true;
}

static bool valid_feature_name(const char *f) {

    if (!f || !f[0]) return false;
    if (0 == strcmp(f, "*")) return true;
    size_t len = strlen(f);
    if (len >= OV_LICENSE_FEATURE_MAX) return false;

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)f[i];
        if (!isalnum(c) && c != '-' && c != '_' && c != '.') return false;
    }
    return true;
}

static bool valid_text(const char *s, size_t max_len, bool allow_empty) {

    if (!s) return allow_empty;
    size_t len = strlen(s);
    if ((!allow_empty && 0 == len) || len >= max_len) return false;

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7f) return false;
    }
    return true;
}

/*----------------------------------------------------------------------------*/
/* ov_license struct                                                          */
/*----------------------------------------------------------------------------*/

ov_license *ov_license_free(ov_license *self) {

    free(self);
    return NULL;
}

bool ov_license_has_feature(const ov_license *self, const char *feature) {

    if (!self || !feature || !feature[0]) return false;

    size_t count = self->feature_count;
    if (count > OV_LICENSE_FEATURES_MAX) count = OV_LICENSE_FEATURES_MAX;

    for (size_t i = 0; i < count; i++) {
        if (0 == strcmp(self->features[i], "*") ||
            0 == strcmp(self->features[i], "all") ||
            0 == strcmp(self->features[i], feature))
            return true;
    }
    return false;
}

/* ov_value_object_set and ov_value_array_push do not take the value on
 * failure: freed here, so that a failure leaks nothing */
static bool set_owned(ov_value *obj, const char *key, ov_value *value) {

    if (value && ov_value_object_set(obj, key, value)) return true;

    ov_value_free(value);
    return false;
}

static bool push_owned(ov_value *arr, ov_value *item) {

    if (item && ov_value_array_push(arr, item)) return true;

    ov_value_free(item);
    return false;
}

ov_value *ov_license_to_value(const ov_license *self) {

    if (!self || self->feature_count > OV_LICENSE_FEATURES_MAX) return NULL;

    ov_value *obj = ov_value_object();
    if (!obj) return NULL;

    char ts[32] = {0};

    if (!set_owned(obj, "version",
                             ov_value_int((int64_t)self->version)) ||
        !set_owned(obj, "id", ov_value_string(self->id)) ||
        !set_owned(obj, "customer",
                             ov_value_string(self->customer)))
        goto error;

    if (self->issued_at > 0 &&
        ov_license_time_format_iso8601(self->issued_at, ts, sizeof(ts))) {
        if (!set_owned(obj, "issued_at", ov_value_string(ts)))
            goto error;
    }

    if (self->not_before > 0 &&
        ov_license_time_format_iso8601(self->not_before, ts, sizeof(ts))) {
        if (!set_owned(obj, "not_before", ov_value_string(ts)))
            goto error;
    }

    if (self->expires_at > 0 &&
        ov_license_time_format_iso8601(self->expires_at, ts, sizeof(ts))) {
        if (!set_owned(obj, "expires_at", ov_value_string(ts)))
            goto error;
    }

    ov_value *arr = ov_value_array();
    if (!arr) goto error;
    for (size_t i = 0; i < self->feature_count; i++) {
        if (!push_owned(arr, ov_value_string(self->features[i]))) {
            ov_value_free(arr);
            goto error;
        }
    }
    if (!set_owned(obj, "features", arr)) goto error;

    return obj;
error:
    ov_value_free(obj);
    return NULL;
}

static ov_license *license_from_value(const ov_value *obj) {

    if (!ov_value_is_object(obj)) return NULL;

    // Structural domain separation: a license payload must never carry CRL fields
    if (NULL != ov_value_object_get(obj, "revoked")) return NULL;

    const ov_value *v_ver = ov_value_object_get(obj, "version");
    if (!ov_value_is_int(v_ver) ||
        ov_value_get_int(v_ver) != OV_LICENSE_FORMAT_VERSION)
        return NULL;
    int64_t ver = ov_value_get_int(v_ver);

    const char *id = ov_value_get_string(ov_value_object_get(obj, "id"));
    const char *cust =
        ov_value_get_string(ov_value_object_get(obj, "customer"));
    if (!valid_id(id) || !valid_text(cust, OV_LICENSE_CUSTOMER_MAX, false))
        return NULL;

    ov_license *lic = calloc(1, sizeof(ov_license));
    if (!lic) return NULL;

    lic->version = (uint32_t)ver;
    snprintf(lic->id, sizeof(lic->id), "%s", id);
    snprintf(lic->customer, sizeof(lic->customer), "%s", cust);

    const ov_value *v_issued = ov_value_object_get(obj, "issued_at");
    if (v_issued) {
        const char *s_issued = ov_value_get_string(v_issued);
        if (!s_issued || !ov_license_time_parse_iso8601(s_issued, &lic->issued_at))
            goto error;
    }

    const ov_value *v_nb = ov_value_object_get(obj, "not_before");
    if (v_nb) {
        const char *s_nb = ov_value_get_string(v_nb);
        if (!s_nb || !ov_license_time_parse_iso8601(s_nb, &lic->not_before))
            goto error;
    }

    const ov_value *v_exp = ov_value_object_get(obj, "expires_at");
    if (v_exp) {
        const char *s_exp = ov_value_get_string(v_exp);
        if (!s_exp || !ov_license_time_parse_iso8601(s_exp, &lic->expires_at) ||
            (0 >= lic->expires_at)) // 0: does not expire
            goto error;
    }

    if (lic->not_before > 0 && lic->expires_at > 0 &&
        lic->not_before > lic->expires_at)
        goto error;

    const ov_value *feats = ov_value_object_get(obj, "features");
    if (!ov_value_is_array(feats)) goto error;

    size_t count = ov_value_array_count(feats);
    if (count == 0 || count > OV_LICENSE_FEATURES_MAX) goto error;

    for (size_t i = 0; i < count; i++) {
        const char *f = ov_value_get_string(ov_value_array_get(feats, i));
        if (!valid_feature_name(f)) goto error;
        snprintf(lic->features[lic->feature_count], OV_LICENSE_FEATURE_MAX,
                 "%s", f);
        lic->feature_count++;
    }

    return lic;
error:
    return ov_license_free(lic);
}

/*----------------------------------------------------------------------------*/
/* ov_license_crl struct                                                      */
/*----------------------------------------------------------------------------*/

ov_license_crl *ov_license_crl_create(void) {

    ov_license_crl *crl = calloc(1, sizeof(ov_license_crl));
    if (!crl) return NULL;
    crl->version = OV_LICENSE_FORMAT_VERSION;
    crl->updated_at = (int64_t)time(NULL);
    return crl;
}

ov_license_crl *ov_license_crl_free(ov_license_crl *self) {

    if (!self) return NULL;
    free(self->entries);
    free(self);
    return NULL;
}

const ov_license_revocation *ov_license_crl_find(const ov_license_crl *self,
                                                 const char *id) {

    if (!self || !id || !id[0]) return NULL;
    for (size_t i = 0; i < self->count; i++) {
        if (0 == strcmp(self->entries[i].id, id)) return &self->entries[i];
    }
    return NULL;
}

/* revoked_at as it is, 0: not known */
static bool crl_set(ov_license_crl *self, const char *id, int64_t revoked_at,
                    const char *reason) {

    if (!self || !valid_id(id) ||
        !valid_text(reason, OV_LICENSE_REASON_MAX, true))
        return false;

    for (size_t i = 0; i < self->count; i++) {
        if (0 == strcmp(self->entries[i].id, id)) {
            self->entries[i].revoked_at = revoked_at;
            snprintf(self->entries[i].reason, sizeof(self->entries[i].reason),
                     "%s", reason ? reason : "");
            self->updated_at = (int64_t)time(NULL);
            return true;
        }
    }

    if (self->count >= OV_LICENSE_CRL_MAX) return false;

    if (self->count == self->capacity) {
        size_t next = self->capacity ? self->capacity * 2 : 16;
        if (next > OV_LICENSE_CRL_MAX) next = OV_LICENSE_CRL_MAX;
        if (next <= self->capacity ||
            next > SIZE_MAX / sizeof(ov_license_revocation))
            return false;
        ov_license_revocation *grown =
            realloc(self->entries, next * sizeof(ov_license_revocation));
        if (!grown) return false;
        self->entries = grown;
        self->capacity = next;
    }

    ov_license_revocation *e = &self->entries[self->count++];
    memset(e, 0, sizeof(*e));
    snprintf(e->id, sizeof(e->id), "%s", id);
    e->revoked_at = revoked_at;
    snprintf(e->reason, sizeof(e->reason), "%s", reason ? reason : "");
    self->updated_at = (int64_t)time(NULL);
    return true;
}

bool ov_license_crl_add(ov_license_crl *self, const char *id,
                        int64_t revoked_at, const char *reason) {

    return crl_set(self, id,
                   revoked_at > 0 ? revoked_at : (int64_t)time(NULL), reason);
}

bool ov_license_crl_remove(ov_license_crl *self, const char *id) {

    if (!self || !id || !id[0]) return false;

    for (size_t i = 0; i < self->count; i++) {
        if (0 == strcmp(self->entries[i].id, id)) {
            if (i + 1 < self->count)
                self->entries[i] = self->entries[self->count - 1];
            self->count--;
            self->updated_at = (int64_t)time(NULL);
            return true;
        }
    }
    return false;
}

ov_value *ov_license_crl_to_value(const ov_license_crl *self) {

    if (!self) return NULL;

    ov_value *obj = ov_value_object();
    if (!obj) return NULL;

    char ts[32] = {0};

    if (!set_owned(obj, "version",
                             ov_value_int((int64_t)self->version)))
        goto error;

    if (self->updated_at > 0 &&
        ov_license_time_format_iso8601(self->updated_at, ts, sizeof(ts))) {
        if (!set_owned(obj, "updated_at", ov_value_string(ts)))
            goto error;
    }

    ov_value *arr = ov_value_array();
    if (!arr) goto error;

    for (size_t i = 0; i < self->count; i++) {
        ov_value *item = ov_value_object();
        if (!item) {
            ov_value_free(arr);
            goto error;
        }
        if (!set_owned(item, "id",
                                 ov_value_string(self->entries[i].id)) ||
            !set_owned(item, "reason",
                                 ov_value_string(self->entries[i].reason))) {
            ov_value_free(item);
            ov_value_free(arr);
            goto error;
        }
        if (self->entries[i].revoked_at > 0 &&
            ov_license_time_format_iso8601(self->entries[i].revoked_at, ts,
                                           sizeof(ts))) {
            if (!set_owned(item, "revoked_at", ov_value_string(ts))) {
                ov_value_free(item);
                ov_value_free(arr);
                goto error;
            }
        }
        if (!push_owned(arr, item)) {
            ov_value_free(arr);
            goto error;
        }
    }

    if (!set_owned(obj, "revoked", arr)) goto error;

    return obj;
error:
    ov_value_free(obj);
    return NULL;
}

static ov_license_crl *crl_from_value(const ov_value *obj) {

    if (!ov_value_is_object(obj)) return NULL;

    // Structural domain separation: a CRL payload must never carry license fields
    if (NULL != ov_value_object_get(obj, "features") ||
        NULL != ov_value_object_get(obj, "customer"))
        return NULL;

    const ov_value *v_ver = ov_value_object_get(obj, "version");
    if (!ov_value_is_int(v_ver) ||
        ov_value_get_int(v_ver) != OV_LICENSE_FORMAT_VERSION)
        return NULL;
    int64_t ver = ov_value_get_int(v_ver);

    ov_license_crl *crl = ov_license_crl_create();
    if (!crl) return NULL;
    crl->version = (uint32_t)ver;
    crl->updated_at = 0;

    const char *s_upd = NULL;
    const ov_value *v_upd = ov_value_object_get(obj, "updated_at");
    if (v_upd) {
        s_upd = ov_value_get_string(v_upd);
        if (!s_upd || !ov_license_time_parse_iso8601(s_upd, &crl->updated_at))
            goto error;
    }

    const ov_value *arr = ov_value_object_get(obj, "revoked");
    if (!ov_value_is_array(arr)) goto error;

    size_t count = ov_value_array_count(arr);
    if (count > OV_LICENSE_CRL_MAX) goto error;
    for (size_t i = 0; i < count; i++) {
        const ov_value *item = ov_value_array_get(arr, i);
        if (!ov_value_is_object(item)) goto error;

        const char *id = ov_value_get_string(ov_value_object_get(item, "id"));
        const char *reason =
            ov_value_get_string(ov_value_object_get(item, "reason"));
        const ov_value *v_rev = ov_value_object_get(item, "revoked_at");

        int64_t rev_at = 0;
        if (v_rev) {
            const char *s_rev = ov_value_get_string(v_rev);
            if (!s_rev || !ov_license_time_parse_iso8601(s_rev, &rev_at))
                goto error;
        }

        /* A list without the date does not tell it: the current time was one
         * which was made up, another one each time the list was read */
        if (!crl_set(crl, id, rev_at, reason)) goto error;
    }

    /* crl_set made it now: a list without a date would replace
     * any newer one, and what was revoked since be valid again */
    crl->updated_at = 0;
    if (s_upd) ov_license_time_parse_iso8601(s_upd, &crl->updated_at);

    return crl;
error:
    return ov_license_crl_free(crl);
}

/*----------------------------------------------------------------------------*/
/* Ed25519 keygen, envelope signing & verification                            */
/*----------------------------------------------------------------------------*/

static char *bio_to_cstring(BIO *bio) {

    char *ptr = NULL;
    long len = BIO_get_mem_data(bio, &ptr);
    if (len <= 0 || !ptr) return NULL;

    char *out = calloc(1, (size_t)len + 1);
    if (!out) return NULL;
    memcpy(out, ptr, (size_t)len);
    return out;
}

static void cleanse_and_free_bio(BIO *bio) {

    if (!bio) return;
    char *mem = NULL;
    long len = BIO_get_mem_data(bio, &mem);
    if (mem && len > 0) ov_arch_explicit_bzero(mem, (size_t)len);
    BIO_free(bio);
}

bool ov_license_keygen_pem(char **priv_pem, char **pub_pem) {

    if (!priv_pem || !pub_pem) return false;
    *priv_pem = NULL;
    *pub_pem = NULL;

    EVP_PKEY_CTX *pctx = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, NULL);
    EVP_PKEY *pkey = NULL;
    BIO *b_priv = NULL;
    BIO *b_pub = NULL;

    if (!pctx) goto error;
    if (1 != EVP_PKEY_keygen_init(pctx)) goto error;
    if (1 != EVP_PKEY_keygen(pctx, &pkey) || !pkey) goto error;

    b_priv = BIO_new(BIO_s_mem());
    b_pub = BIO_new(BIO_s_mem());
    if (!b_priv || !b_pub) goto error;

    if (1 != PEM_write_bio_PrivateKey(b_priv, pkey, NULL, NULL, 0, NULL, NULL))
        goto error;
    if (1 != PEM_write_bio_PUBKEY(b_pub, pkey)) goto error;

    *priv_pem = bio_to_cstring(b_priv);
    *pub_pem = bio_to_cstring(b_pub);
    if (!*priv_pem || !*pub_pem) goto error;

    cleanse_and_free_bio(b_priv);
    BIO_free(b_pub);
    EVP_PKEY_free(pkey);
    EVP_PKEY_CTX_free(pctx);
    return true;

error:
    ERR_clear_error();
    if (*priv_pem) {
        ov_arch_explicit_bzero(*priv_pem, strlen(*priv_pem));
        free(*priv_pem);
    }
    free(*pub_pem);
    *priv_pem = NULL;
    *pub_pem = NULL;
    cleanse_and_free_bio(b_priv);
    BIO_free(b_pub);
    EVP_PKEY_free(pkey);
    EVP_PKEY_CTX_free(pctx);
    return false;
}

bool ov_license_keygen_files(const char *priv_path, const char *pub_path) {

    if (!priv_path || !pub_path) return false;

    // nothing can be signed for the licenses in use without their private key
    if ((0 == access(priv_path, F_OK)) || (0 == access(pub_path, F_OK))) {
        ov_log_error("license: %s or %s exists, not replaced", priv_path,
                     pub_path);
        return false;
    }

    char *priv = NULL;
    char *pub = NULL;
    if (!ov_license_keygen_pem(&priv, &pub)) return false;

    bool ok = write_file_atomic(priv_path, (const uint8_t *)priv, strlen(priv),
                                0600, false);

    if (ok && !write_file_atomic(pub_path, (const uint8_t *)pub, strlen(pub),
                                 0644, false)) {
        unlink(priv_path);
        ok = false;
    }

    ov_arch_explicit_bzero(priv, strlen(priv));
    free(priv);
    free(pub);
    return ok;
}

static bool ed25519_sign_bytes(const uint8_t *msg, size_t msg_len,
                               const char *priv_pem, uint8_t sig_out[64]) {

    if (!msg || !msg_len || !priv_pem || !sig_out) return false;

    size_t pem_len = strlen(priv_pem);
    if ((0 == pem_len) || (pem_len > (size_t)INT_MAX)) return false;

    BIO *bio = BIO_new_mem_buf(priv_pem, (int)pem_len);
    if (!bio) {
        ERR_clear_error();
        return false;
    }

    EVP_PKEY *pkey = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
    BIO_free(bio);
    if (!pkey) {
        ERR_clear_error();
        return false;
    }

    if (EVP_PKEY_base_id(pkey) != EVP_PKEY_ED25519) {
        EVP_PKEY_free(pkey);
        return false;
    }

    EVP_MD_CTX *mctx = EVP_MD_CTX_new();
    size_t sig_len = ED25519_SIG_LEN;
    bool ok = mctx &&
              (1 == EVP_DigestSignInit(mctx, NULL, NULL, NULL, pkey)) &&
              (1 == EVP_DigestSign(mctx, sig_out, &sig_len, msg, msg_len)) &&
              (sig_len == ED25519_SIG_LEN);

    if (!ok) ERR_clear_error();
    EVP_MD_CTX_free(mctx);
    EVP_PKEY_free(pkey);
    return ok;
}

static bool ed25519_verify_bytes(const uint8_t *msg, size_t msg_len,
                                 const uint8_t *sig, size_t sig_len,
                                 const char *pub_pem) {

    if (!msg || !msg_len || !sig || sig_len != ED25519_SIG_LEN || !pub_pem)
        return false;

    size_t pem_len = strlen(pub_pem);
    if ((0 == pem_len) || (pem_len > (size_t)INT_MAX)) return false;

    BIO *bio = BIO_new_mem_buf(pub_pem, (int)pem_len);
    if (!bio) {
        ERR_clear_error();
        return false;
    }

    EVP_PKEY *pkey = PEM_read_bio_PUBKEY(bio, NULL, NULL, NULL);
    BIO_free(bio);
    if (!pkey) {
        ERR_clear_error();
        return false;
    }

    if (EVP_PKEY_base_id(pkey) != EVP_PKEY_ED25519) {
        EVP_PKEY_free(pkey);
        return false;
    }

    EVP_MD_CTX *mctx = EVP_MD_CTX_new();
    bool ok = mctx &&
              (1 == EVP_DigestVerifyInit(mctx, NULL, NULL, NULL, pkey)) &&
              (1 == EVP_DigestVerify(mctx, sig, sig_len, msg, msg_len));

    if (!ok) ERR_clear_error();
    EVP_MD_CTX_free(mctx);
    EVP_PKEY_free(pkey);
    return ok;
}

static bool sign_value_envelope(const ov_value *payload_val,
                                const char *priv_pem, char **out_json) {

    if (!payload_val || !priv_pem || !out_json) return false;
    *out_json = NULL;

    char *payload_str = ov_value_json_encode(payload_val);
    if (!payload_str) return false;

    size_t payload_len = strlen(payload_str);
    uint8_t sig[ED25519_SIG_LEN] = {0};

    uint8_t *b64_payload = NULL;
    size_t b64_payload_len = 0;
    uint8_t *b64_sig = NULL;
    size_t b64_sig_len = 0;
    ov_value *env = NULL;

    if (!ed25519_sign_bytes((const uint8_t *)payload_str, payload_len, priv_pem,
                            sig))
        goto error;

    if (!ov_base64_encode((const uint8_t *)payload_str, payload_len,
                          &b64_payload, &b64_payload_len))
        goto error;

    if (!ov_base64_encode(sig, sizeof(sig), &b64_sig, &b64_sig_len)) goto error;

    env = ov_value_object();
    if (!env) goto error;

    if (!set_owned(env, "version", ov_value_int(OV_LICENSE_FORMAT_VERSION)) ||
        !set_owned(env, "payload",
                   ov_value_string((const char *)b64_payload)) ||
        !set_owned(env, "signature", ov_value_string((const char *)b64_sig)))
        goto error;

    *out_json = ov_value_json_encode(env);
    if (!*out_json) goto error;

    if (OV_LICENSE_FILE_MAX < strlen(*out_json)) {
        ov_log_error("license: what is signed exceeds %i bytes",
                     OV_LICENSE_FILE_MAX);
        free(*out_json);
        *out_json = NULL;
        goto error;
    }

    ov_value_free(env);
    free(b64_payload);
    free(b64_sig);
    free(payload_str);
    return true;

error:
    ov_value_free(env);
    free(b64_payload);
    free(b64_sig);
    free(payload_str);
    return false;
}

static ov_license_status parse_and_verify_envelope(const char *signed_json,
                                                   const char *pub_pem,
                                                   bool check_sig,
                                                   ov_value **out_payload_val) {

    if (!signed_json || !out_payload_val) return OV_LICENSE_INVALID_FORMAT;
    *out_payload_val = NULL;

    size_t signed_len = strnlen(signed_json, OV_LICENSE_FILE_MAX + 1);
    if (signed_len == 0 || signed_len > OV_LICENSE_FILE_MAX)
        return OV_LICENSE_INVALID_FORMAT;

    ov_value *env = ov_value_json_parse(signed_json, signed_len,
                                        ov_value_config_default(), NULL);
    if (!ov_value_is_object(env)) {
        ov_value_free(env);
        return OV_LICENSE_INVALID_FORMAT;
    }

    const ov_value *v_ver = ov_value_object_get(env, "version");
    const char *b64_payload =
        ov_value_get_string(ov_value_object_get(env, "payload"));
    const char *b64_sig =
        ov_value_get_string(ov_value_object_get(env, "signature"));

    if (!ov_value_is_int(v_ver) ||
        ov_value_get_int(v_ver) != OV_LICENSE_FORMAT_VERSION || !b64_payload ||
        !b64_payload[0] || !b64_sig || !b64_sig[0]) {
        ov_value_free(env);
        return OV_LICENSE_INVALID_FORMAT;
    }

    uint8_t *raw_payload = NULL;
    size_t raw_payload_len = 0;
    uint8_t *raw_sig = NULL;
    size_t raw_sig_len = 0;
    ov_license_status status = OV_LICENSE_INVALID_FORMAT;

    if (!ov_base64_decode((const uint8_t *)b64_payload, strlen(b64_payload),
                          &raw_payload, &raw_payload_len) ||
        raw_payload_len == 0)
        goto done;

    if (check_sig) {
        if (!pub_pem || !pub_pem[0]) {
            status = OV_LICENSE_INVALID_SIGNATURE;
            goto done;
        }
        if (!ov_base64_decode((const uint8_t *)b64_sig, strlen(b64_sig),
                              &raw_sig, &raw_sig_len) ||
            !ed25519_verify_bytes(raw_payload, raw_payload_len, raw_sig,
                                  raw_sig_len, pub_pem)) {
            status = OV_LICENSE_INVALID_SIGNATURE;
            goto done;
        }
    }

    if (NULL != memchr(raw_payload, 0, raw_payload_len)) {
        status = OV_LICENSE_INVALID_FORMAT;
        goto done;
    }

    ov_value *val = ov_value_json_parse((const char *)raw_payload,
                                        raw_payload_len,
                                        ov_value_config_default(), NULL);

    if (!ov_value_is_object(val)) {
        ov_value_free(val);
        status = OV_LICENSE_INVALID_FORMAT;
        goto done;
    }

    *out_payload_val = val;
    status = OV_LICENSE_OK;

done:
    free(raw_payload);
    free(raw_sig);
    ov_value_free(env);
    return status;
}

bool ov_license_sign(const ov_license *license, const char *priv_pem,
                     char **out_json) {

    if (!license || !valid_id(license->id) || !license->customer[0] ||
        license->feature_count == 0)
        return false;

    ov_value *val = ov_license_to_value(license);
    if (!val) return false;

    // nothing is signed which is refused later
    ov_license *check = license_from_value(val);
    bool ok = check && sign_value_envelope(val, priv_pem, out_json);
    ov_license_free(check);
    ov_value_free(val);
    return ok;
}

bool ov_license_decode_unverified(const char *signed_json,
                                  ov_license **out_license) {

    if (!signed_json || !out_license) return false;
    *out_license = NULL;

    ov_value *payload = NULL;
    if (OV_LICENSE_OK !=
        parse_and_verify_envelope(signed_json, NULL, false, &payload))
        return false;

    ov_license *lic = license_from_value(payload);
    ov_value_free(payload);
    if (!lic) return false;

    *out_license = lic;
    return true;
}

static ov_license_status evaluate_license(const ov_license *lic,
                                          int64_t now_utc,
                                          const ov_license_crl *crl1,
                                          const ov_license_crl *crl2) {

    if (!lic) return OV_LICENSE_MISSING;

    if (now_utc <= 0) now_utc = (int64_t)time(NULL);

    if (ov_license_crl_find(crl1, lic->id) ||
        ov_license_crl_find(crl2, lic->id))
        return OV_LICENSE_REVOKED;

    if (lic->not_before > 0 && now_utc < lic->not_before)
        return OV_LICENSE_NOT_YET_VALID;

    if (lic->expires_at > 0 && now_utc > lic->expires_at)
        return OV_LICENSE_EXPIRED;

    return OV_LICENSE_OK;
}

ov_license_status ov_license_verify(const char *signed_json,
                                    const char *pub_pem, int64_t now_utc,
                                    const ov_license_crl *crl,
                                    ov_license **out_license) {

    if (out_license) *out_license = NULL;

    ov_value *payload = NULL;
    ov_license_status st =
        parse_and_verify_envelope(signed_json, pub_pem, true, &payload);
    if (st != OV_LICENSE_OK) return st;

    ov_license *lic = license_from_value(payload);
    ov_value_free(payload);
    if (!lic) return OV_LICENSE_INVALID_FORMAT;

    st = evaluate_license(lic, now_utc, crl, NULL);

    if (out_license) {
        *out_license = lic;
    } else {
        ov_license_free(lic);
    }

    return st;
}

bool ov_license_crl_sign(const ov_license_crl *crl, const char *priv_pem,
                         char **out_json) {

    if (!crl || !priv_pem || !out_json) return false;

    ov_value *val = ov_license_crl_to_value(crl);
    if (!val) return false;

    bool ok = sign_value_envelope(val, priv_pem, out_json);
    ov_value_free(val);
    return ok;
}

bool ov_license_crl_verify(const char *signed_json, const char *pub_pem,
                           ov_license_crl **out_crl) {

    if (!signed_json || !pub_pem || !out_crl) return false;
    *out_crl = NULL;

    ov_value *payload = NULL;
    if (OV_LICENSE_OK !=
        parse_and_verify_envelope(signed_json, pub_pem, true, &payload))
        return false;

    ov_license_crl *crl = crl_from_value(payload);
    ov_value_free(payload);
    if (!crl) return false;

    *out_crl = crl;
    return true;
}

/*----------------------------------------------------------------------------*/
/* Persistent thread-safe license store                                       */
/*----------------------------------------------------------------------------*/

/* One which is too long is told, and the default is used */
static void set_config_path(char *out, size_t size, const char *path,
                            const char *key) {

    if (!path) return;

    if (strlen(path) < size)
        snprintf(out, size, "%s", path);
    else
        ov_log_error("license: license/%s of the configuration is too long, "
                     "the default is used", key);
}

ov_license_store_config ov_license_store_config_from_value(
    const ov_value *input, bool *configured, uint64_t *reload_usec) {

    ov_license_store_config out = {0};
    if (configured) *configured = false;
    if (reload_usec)
        *reload_usec = (uint64_t)OV_LICENSE_DEFAULT_RELOAD_SEC * 1000000ULL;

    const ov_value *lic = ov_value_object_get(input, "license");
    if (!lic || ov_value_is_false(lic) || ov_value_is_null(lic)) return out;

    if (ov_value_is_true(lic)) {
        if (configured) *configured = true;
        return out;
    }

    if (!ov_value_is_object(lic)) return out;
    if (configured) *configured = true;

    const char *dir = ov_value_get_string(ov_value_object_get(lic, "path"));
    const char *pub =
        ov_value_get_string(ov_value_object_get(lic, "public_key"));
    const char *file = ov_value_get_string(ov_value_object_get(lic, "file"));
    const char *crl = ov_value_get_string(ov_value_object_get(lic, "crl"));

    set_config_path(out.dir, sizeof(out.dir), dir, "path");
    set_config_path(out.public_key, sizeof(out.public_key), pub, "public_key");
    set_config_path(out.license_file, sizeof(out.license_file), file, "file");
    set_config_path(out.crl_file, sizeof(out.crl_file), crl, "crl");

    if (reload_usec) {
        const ov_value *v_rel =
            ov_value_object_get(lic, "reload_interval_sec");
        if (v_rel) {
            const uint64_t max_sec = UINT64_MAX / 1000000ULL;
            if (ov_value_is_int(v_rel)) {
                int64_t sec = ov_value_get_int(v_rel);
                if (sec <= 0)
                    *reload_usec = 0;
                else if ((uint64_t)sec <= max_sec)
                    *reload_usec = (uint64_t)sec * 1000000ULL;
            } else if (ov_value_is_number(v_rel)) {
                double d = ov_value_get_number(v_rel);
                if (isfinite(d) && d >= 0.0 && d <= (double)max_sec) {
                    uint64_t sec = (uint64_t)d;
                    *reload_usec = (sec > 0) ? sec * 1000000ULL : 0;
                } else if (isfinite(d) && d < 0.0) {
                    *reload_usec = 0;
                }
            }
        }
    }

    return out;
}

/* @returns true if the key is the one used before */
static bool store_load_pubkey_locked(ov_license_store *self) {

    const char *compiled = ov_license_embedded_public_key();
    char *key = NULL;

    // only a key compiled in is embedded, not one given at runtime
    self->key_embedded = (NULL != compiled);

    if (compiled) {
        key = ov_string_dup(compiled);
    } else if (self->pub_pem_inline && self->pub_pem_inline[0]) {
        key = ov_string_dup(self->pub_pem_inline);
    } else {
        key = read_text_file(self->config.public_key);
    }

    // not readable for now
    if (!key) return NULL != self->pub_pem;

    bool same = self->pub_pem && (0 == strcmp(self->pub_pem, key));
    free(self->pub_pem);
    self->pub_pem = key;
    return same;
}

/*----------------------------------------------------------------------------*/

/* A file which could not be read is there, or may be: only without one nothing
 * is lost if it is written. Its directory may be out of reach for now. */
static bool may_exist(const char *path, struct stat *st) {

    return (0 == lstat(path, st)) || ((ENOENT != errno) && (ENOTDIR != errno));
}

/*----------------------------------------------------------------------------*/

/* Merges the state of state_path into ours: the higher values win, another
 * process may have saved later ones */
static void store_load_state_locked(ov_license_store *self) {

    char *raw = read_text_file(self->state_path);
    self->state.unread = false; // (there may be none, once it can be reached)
    if (!raw) {
        struct stat st = {0};
        if (may_exist(self->state_path, &st) &&
            (OV_LICENSE_FILE_MAX >= st.st_size))
            self->state.unread = !self->state.read;
        return;
    }
    self->state.read = true;

    ov_value *val = ov_value_json_decode(raw);
    free(raw);

    const ov_value *crl = ov_value_object_get(val, "crl_updated_at");
    const ov_value *seen = ov_value_object_get(val, "last_seen");

    if (!ov_value_is_int(crl) || !ov_value_is_int(seen)) {
        ov_log_error("license: %s is invalid - ignored", self->state_path);
        ov_value_free(val);
        return;
    }

    if (ov_value_is_true(ov_value_object_get(val, "crl_seen")))
        self->state.crl_seen = true;

    if (ov_value_get_int(crl) > self->state.crl_updated_at)
        self->state.crl_updated_at = ov_value_get_int(crl);

    bool newer = ov_value_get_int(seen) > self->state.last_seen;

    if (newer || ((ov_value_get_int(seen) == self->state.last_seen) &&
                  !self->state.seen_mono_known)) {
        self->state.last_seen = ov_value_get_int(seen);
        if (newer) self->state.saved_seen = self->state.last_seen;

        // the monotonic clock of another boot tells nothing
        const char *boot =
            ov_value_get_string(ov_value_object_get(val, "boot_id"));
        const ov_value *mono = ov_value_object_get(val, "boot_seen");

        self->state.seen_mono_known = self->boot_id[0] && boot &&
                                      (0 == strcmp(boot, self->boot_id)) &&
                                      ov_value_is_int(mono);
        self->state.seen_mono =
            self->state.seen_mono_known ? ov_value_get_int(mono) : 0;
    }

    ov_value_free(val);
}

/*----------------------------------------------------------------------------*/

static bool store_save_state_locked(ov_license_store *self) {

    store_load_state_locked(self);

    if (self->state.unread) {
        // what it has may be newer: an older CRL was accepted with the next start
        ov_log_error("license: %s cannot be read, and is not replaced",
                     self->state_path);
        return false;
    }

    ov_value *val = ov_value_object();
    char *str = NULL;

    bool ok =
        val &&
        set_owned(val, "crl_updated_at",
                  ov_value_int(self->state.crl_updated_at)) &&
        set_owned(val, "crl_seen", ov_value_bool(self->state.crl_seen)) &&
        set_owned(val, "last_seen", ov_value_int(self->state.last_seen));

    if (ok && self->state.seen_mono_known)
        ok = set_owned(val, "boot_id", ov_value_string(self->boot_id)) &&
             set_owned(val, "boot_seen", ov_value_int(self->state.seen_mono));

    if (ok) str = ov_value_json_encode(val);
    ov_value_free(val);

    ok = str && ensure_parent_dir(self->state_path) &&
         write_file_atomic(self->state_path, (const uint8_t *)str, strlen(str),
                           0640, true);
    free(str);

    if (ok)
        self->state.saved_seen = self->state.last_seen;
    else
        ov_log_error("license: failed to save %s", self->state_path);

    return ok;
}

/*----------------------------------------------------------------------------*/

static int64_t add_i64_nonneg_sat(int64_t a, int64_t b) {
    if (b <= 0) return a;
    if (a > INT64_MAX - b) return INT64_MAX;
    return a + b;
}

/* The latest time seen the clock may advance to now */
static int64_t store_seen_bound_locked(ov_license_store *self, int64_t now,
                                       int64_t mono) {

    if (!self->state.anchored) {
        self->state.anchored = true;
        self->state.anchor_mono = mono;
        /* Nothing seen before at all: the clock is all there is */
        self->state.anchor_seen =
            (0 < self->state.last_seen) ? self->state.last_seen : now;
        self->state.anchor_lag = (now > self->state.anchor_seen)
                                     ? (now - self->state.anchor_seen)
                                     : 0;

        /* Of this boot: a downtime longer than the monotonic clock went on
         * since is a clock ahead (else, after a boot, it may be one) */
        if (self->state.seen_mono_known) {
            int64_t down = (mono > self->state.seen_mono)
                               ? (mono - self->state.seen_mono)
                               : 0;
            if (down < self->state.anchor_lag) self->state.anchor_lag = down;
        }
    }

    int64_t elapsed =
        (mono > self->state.anchor_mono) ? (mono - self->state.anchor_mono) : 0;

    int64_t catch_up = elapsed / SEEN_CATCH_UP_DIVISOR;
    if (catch_up > self->state.anchor_lag) catch_up = self->state.anchor_lag;

    int64_t bound = add_i64_nonneg_sat(self->state.anchor_seen, elapsed);
    bound = add_i64_nonneg_sat(bound, catch_up);
    return add_i64_nonneg_sat(bound, SEEN_SLACK_SECS);
}

/*----------------------------------------------------------------------------*/

/* The time to check at: now_utc as given, else the clock, but not before the
 * latest time it was seen at */
static int64_t store_now_locked(ov_license_store *self, int64_t now_utc) {

    if (now_utc > 0) return now_utc;

    int64_t now = license_wall_clock();

    if (now < self->state.last_seen) {
        if (!self->state.rollback_logged)
            ov_log_warning("license: the clock is before the time seen last, "
                           "that one is used");
        self->state.rollback_logged = true;
        return self->state.last_seen;
    }

    /* now counts, but is kept as the latest time seen only as far as the
     * monotonic clock went on: a jump forward is not kept */
    int64_t mono = license_monotonic_clock();
    int64_t bound = store_seen_bound_locked(self, now, mono);
    int64_t seen = (now < bound) ? now : bound;

    if (seen > self->state.last_seen) {
        self->state.last_seen = seen;
        self->state.seen_mono_known = (0 != self->boot_id[0]);
        self->state.seen_mono = mono;
    }
    self->state.rollback_logged = false;

    if ((self->state.last_seen - self->state.saved_seen >= STATE_SAVE_SECS) &&
        (!self->state.save_failed || (mono < self->state.save_failed_at) ||
         (mono - self->state.save_failed_at >= STATE_SAVE_RETRY_SECS))) {

        self->state.save_failed = !store_save_state_locked(self);
        self->state.save_failed_at = mono;
    }

    if (now < self->state.last_seen) {
        if (!self->state.rollback_logged)
            ov_log_warning("license: the clock is before the time seen last, "
                           "that one is used");
        self->state.rollback_logged = true;
        return self->state.last_seen;
    }

    return now;
}

/*----------------------------------------------------------------------------*/

/* A CRL was seen, but none at least as new is in use: whatever was revoked
 * there is unknown */
static bool store_crl_missing_locked(const ov_license_store *self) {

    return self->state.crl_seen &&
           (!self->signed_crl ||
            (self->signed_crl->updated_at < self->state.crl_updated_at));
}

/*----------------------------------------------------------------------------*/

/* An old list does not contain what was revoked since: neither older than
 * the one in use, nor than the newest one ever accepted */
static bool is_older(const ov_license_store *self, const ov_license_crl *crl) {

    if (self->signed_crl && (crl->updated_at < self->signed_crl->updated_at))
        return true;

    return self->state.crl_seen &&
           (crl->updated_at < self->state.crl_updated_at);
}

/*----------------------------------------------------------------------------*/

/* crl is the one in use from now on: the newest accepted is kept */
static void store_crl_accepted_locked(ov_license_store *self) {

    if (self->state.crl_seen &&
        (self->signed_crl->updated_at <= self->state.crl_updated_at))
        return;

    self->state.crl_seen = true;
    self->state.crl_updated_at = self->signed_crl->updated_at;
    store_save_state_locked(self);
}

/*----------------------------------------------------------------------------*/

static void store_reload_crl_locked(ov_license_store *self) {

    char *raw = self->pub_pem ? read_text_file(self->crl_path) : NULL;

    if (!raw) {
        if (self->pub_pem && store_crl_missing_locked(self))
            ov_log_error("license: no CRL at %s, but there was one - "
                         "licenses are not valid without it",
                         self->crl_path);
        return;
    }

    ov_license_crl *crl = NULL;

    if (!ov_license_crl_verify(raw, self->pub_pem, &crl)) {
        ov_log_error("license: invalid signed CRL at %s - ignored",
                     self->crl_path);
    } else if (is_older(self, crl)) {
        ov_log_error("license: the CRL at %s is older than the one in use - "
                     "ignored",
                     self->crl_path);
        crl = ov_license_crl_free(crl);
    } else {
        ov_license_crl_free(self->signed_crl);
        self->signed_crl = crl;
        store_crl_accepted_locked(self);
    }

    free(raw);
}

/*----------------------------------------------------------------------------*/

static bool save_local_rejected_locked(ov_license_store *self) {

    if (!self->local_rejected) return false;
    ov_value *val = ov_license_crl_to_value(self->local_rejected);
    if (!val) return false;

    char *str = ov_value_json_encode(val);
    ov_value_free(val);
    if (!str) return false;

    bool ok = ensure_parent_dir(self->rejected_path) &&
              write_file_atomic(self->rejected_path, (const uint8_t *)str,
                                strlen(str), 0640, true);
    free(str);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* rejected.json is written here only. A damaged one is kept, the next ID
 * rejected would replace it. */
static void store_keep_damaged_rejected_locked(ov_license_store *self) {

    char aside[PATH_MAX + 50] = {0};

    snprintf(aside, sizeof(aside), "%s.damaged-%lld", self->rejected_path,
             (long long)time(NULL));

    if (0 != rename(self->rejected_path, aside)) {
        ov_log_error("license: %s is invalid, and cannot be renamed - ignored",
                     self->rejected_path);
        return;
    }

    if (!self->local_rejected) {
        ov_log_error("license: %s is invalid, kept as %s - the license IDs "
                     "rejected before are NOT rejected any more, reject them "
                     "again",
                     self->rejected_path, aside);
        return;
    }

    // the ones in use are not lost with the next start
    ov_log_error("license: %s is invalid, kept as %s - the license IDs in use "
                 "stay rejected%s",
                 self->rejected_path, aside,
                 save_local_rejected_locked(self) ? "" : ", but are not saved");
}

/*----------------------------------------------------------------------------*/

static void store_reload_rejected_locked(ov_license_store *self) {

    char *raw = read_text_file(self->rejected_path);
    const bool known = self->local_rejected && !self->rejected_unread;

    self->rejected_unread = false;

    if (!raw) {

        struct stat st = {0};
        const bool found = may_exist(self->rejected_path, &st);

        if (found && (OV_LICENSE_FILE_MAX < st.st_size))
            store_keep_damaged_rejected_locked(self);
        else if (found) {
            ov_log_error("license: failed to read %s - the license IDs within "
                         "are not known",
                         self->rejected_path);
            self->rejected_unread = !known;
        }
    }

    if (raw) {
        ov_value *val = ov_value_json_decode(raw);
        ov_license_crl *rejected = crl_from_value(val);
        ov_value_free(val);
        free(raw);

        if (rejected) {
            ov_license_crl_free(self->local_rejected);
            self->local_rejected = rejected;
        } else {
            store_keep_damaged_rejected_locked(self);
        }
    }

    if (!self->local_rejected) self->local_rejected = ov_license_crl_create();
}

/*----------------------------------------------------------------------------*/

/* The file is written from the list of this store: IDs which were not read were
 * lost with the next one. Tried again, the reason may be gone. */
static bool store_rejected_is_known_locked(ov_license_store *self) {

    if (self->rejected_unread) store_reload_rejected_locked(self);

    if (self->rejected_unread)
        ov_log_error("license: %s cannot be read, and is not replaced: no "
                     "license ID is rejected or accepted again until it can",
                     self->rejected_path);

    return !self->rejected_unread;
}

/*----------------------------------------------------------------------------*/

/* What was verified is kept if its file is gone or invalid: it may be copied
 * right now, and the services in use would be disconnected. It expires, and may
 * be revoked, as before. */
static void store_reload_locked(ov_license_store *self) {

    store_load_state_locked(self);

    if (!store_load_pubkey_locked(self)) {
        // signed with some other key
        self->signed_crl = ov_license_crl_free(self->signed_crl);
        self->license = ov_license_free(self->license);
    }

    store_reload_crl_locked(self);
    store_reload_rejected_locked(self);

    char *raw = read_text_file(self->license_path);
    ov_license *license = NULL;
    ov_license_status status = OV_LICENSE_MISSING;

    if (raw) {
        ov_value *payload = NULL;
        status = parse_and_verify_envelope(raw, self->pub_pem, true, &payload);
        if (OV_LICENSE_OK == status) {
            license = license_from_value(payload);
            if (!license) status = OV_LICENSE_INVALID_FORMAT;
        }
        ov_value_free(payload);
        free(raw);
    }

    if (!license && self->license) {
        if (!self->kept)
            ov_log_warning("license: %s is %s, license %s is still used",
                           self->license_path,
                           ov_license_status_to_string(status),
                           self->license->id);
        self->kept = true;
        return;
    }

    ov_license_free(self->license);
    self->license = license;
    self->base_status = status;
    self->kept = false;
}

/*----------------------------------------------------------------------------*/

/* @returns false if the path does not fit: some other file was used */
static bool set_path(char out[PATH_MAX], const char *explicit_path,
                     const char *dir, const char *name) {

    int length = explicit_path[0]
                     ? snprintf(out, PATH_MAX, "%s", explicit_path)
                     : snprintf(out, PATH_MAX, "%s/%s", dir, name);

    if ((0 <= length) && (PATH_MAX > length)) return true;

    ov_log_error("license: path of %s is too long", name);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_license_store *ov_license_store_create(ov_license_store_config config) {

    ov_license_store *self = calloc(1, sizeof(ov_license_store));
    if (!self) return NULL;

    self->config = config;
    self->config.public_key_pem = NULL; /* copied below */

    if (config.public_key_pem && config.public_key_pem[0]) {
        self->pub_pem_inline = ov_string_dup(config.public_key_pem);
        if (!self->pub_pem_inline) {
            free(self);
            return NULL;
        }
    }

    if (!self->config.dir[0])
        snprintf(self->config.dir, sizeof(self->config.dir), "%s",
                 OV_LICENSE_DEFAULT_DIR);
    if (!self->config.public_key[0])
        snprintf(self->config.public_key, sizeof(self->config.public_key), "%s",
                 OV_LICENSE_DEFAULT_PUBLIC_KEY);

    if (!set_path(self->license_path, self->config.license_file,
                  self->config.dir, "license.json") ||
        !set_path(self->crl_path, self->config.crl_file, self->config.dir,
                  "revocations.json") ||
        !set_path(self->rejected_path, "", self->config.dir, "rejected.json") ||
        !set_path(self->state_path, "", self->config.dir, "state.json") ||
        !ov_thread_lock_init(&self->lock, LICENSE_LOCK_USEC)) {
        free(self->pub_pem_inline);
        free(self);
        return NULL;
    }

    read_boot_id(self->boot_id, sizeof(self->boot_id));

    if (ov_thread_lock_try_lock(&self->lock)) {
        store_load_state_locked(self);
        store_reload_locked(self);
        ov_thread_lock_unlock(&self->lock);
    }

    return self;
}

ov_license_store *ov_license_store_free(ov_license_store *self) {

    if (!self) return NULL;

    ov_thread_lock_clear(&self->lock);
    free(self->pub_pem_inline);
    free(self->pub_pem);
    ov_license_free(self->license);
    ov_license_crl_free(self->signed_crl);
    ov_license_crl_free(self->local_rejected);
    free(self);
    return NULL;
}

/* The reload comes again, so it is skipped if the store is busy. Whatever
 * answers with a status or changes the store waits for the lock instead: a
 * busy store is no missing or invalid license. */
bool ov_license_store_reload(ov_license_store *self) {

    if (!self || !ov_thread_lock_try_lock(&self->lock)) return false;
    store_reload_locked(self);
    ov_thread_lock_unlock(&self->lock);
    return true;
}

ov_license_status ov_license_store_install(ov_license_store *self,
                                           const char *signed_json,
                                           int64_t now_utc) {

    if (!self || !signed_json) return OV_LICENSE_INVALID_FORMAT;
    if (!ov_thread_lock_lock(&self->lock)) return OV_LICENSE_INVALID_FORMAT;

    if (!self->pub_pem) store_load_pubkey_locked(self);
    store_load_state_locked(self);

    now_utc = store_now_locked(self, now_utc);

    ov_license *cand = NULL;
    ov_license_status st =
        ov_license_verify(signed_json, self->pub_pem, now_utc, self->signed_crl,
                          &cand);
    if (st == OV_LICENSE_OK) {
        st = evaluate_license(cand, now_utc, self->signed_crl,
                              self->local_rejected);
    }
    if ((st == OV_LICENSE_OK) && store_crl_missing_locked(self)) {
        st = OV_LICENSE_REVOKED;
    }

    if (st != OV_LICENSE_OK) {
        ov_license_free(cand);
        ov_thread_lock_unlock(&self->lock);
        return st;
    }

    if (!ensure_parent_dir(self->license_path) ||
        !write_file_atomic(self->license_path, (const uint8_t *)signed_json,
                           strlen(signed_json), 0640, true)) {
        ov_license_free(cand);
        ov_thread_lock_unlock(&self->lock);
        return OV_LICENSE_INVALID_FORMAT;
    }

    ov_license_free(self->license);
    self->license = cand;
    self->base_status = OV_LICENSE_OK;
    self->kept = false;

    ov_thread_lock_unlock(&self->lock);
    return OV_LICENSE_OK;
}

bool ov_license_store_remove(ov_license_store *self) {

    if (!self || !ov_thread_lock_lock(&self->lock)) return false;

    if (0 != unlink(self->license_path) && errno != ENOENT) {
        ov_thread_lock_unlock(&self->lock);
        return false;
    }

    self->license = ov_license_free(self->license);
    self->base_status = OV_LICENSE_MISSING;
    self->kept = false;

    ov_thread_lock_unlock(&self->lock);
    return true;
}

bool ov_license_store_apply_crl(ov_license_store *self,
                                const char *signed_crl_json) {

    if (!self || !signed_crl_json || !ov_thread_lock_lock(&self->lock))
        return false;

    if (!self->pub_pem) store_load_pubkey_locked(self);
    store_load_state_locked(self);

    ov_license_crl *crl = NULL;
    if (!self->pub_pem ||
        !ov_license_crl_verify(signed_crl_json, self->pub_pem, &crl)) {
        ov_thread_lock_unlock(&self->lock);
        return false;
    }

    if (is_older(self, crl)) {
        ov_log_error("license: the CRL is older than the one in use - refused");
        ov_license_crl_free(crl);
        ov_thread_lock_unlock(&self->lock);
        return false;
    }

    if (!ensure_parent_dir(self->crl_path) ||
        !write_file_atomic(self->crl_path, (const uint8_t *)signed_crl_json,
                           strlen(signed_crl_json), 0640, true)) {
        ov_license_crl_free(crl);
        ov_thread_lock_unlock(&self->lock);
        return false;
    }

    ov_license_crl_free(self->signed_crl);
    self->signed_crl = crl;
    store_crl_accepted_locked(self);

    ov_thread_lock_unlock(&self->lock);
    return true;
}

bool ov_license_store_reject_id(ov_license_store *self, const char *id,
                                const char *reason) {

    if (!self || !valid_id(id) ||
        !valid_text(reason, OV_LICENSE_REASON_MAX, true) ||
        !ov_thread_lock_lock(&self->lock))
        return false;

    const bool known = store_rejected_is_known_locked(self);
    if (!self->local_rejected) self->local_rejected = ov_license_crl_create();

    bool ok = false;
    if (known && self->local_rejected) {
        int64_t prev_updated = self->local_rejected->updated_at;
        const ov_license_revocation *existing =
            ov_license_crl_find(self->local_rejected, id);
        bool had_existing = (NULL != existing);
        ov_license_revocation prev = {0};
        if (had_existing) prev = *existing;

        if (ov_license_crl_add(self->local_rejected, id, (int64_t)time(NULL),
                               reason ? reason : "rejected by administrator")) {
            if (save_local_rejected_locked(self)) {
                ok = true;
            } else {
                if (had_existing) {
                    (void)crl_set(self->local_rejected, prev.id,
                                  prev.revoked_at, prev.reason);
                } else {
                    (void)ov_license_crl_remove(self->local_rejected, id);
                }
                self->local_rejected->updated_at = prev_updated;
            }
        }
    }

    ov_thread_lock_unlock(&self->lock);
    return ok;
}

bool ov_license_store_unreject_id(ov_license_store *self, const char *id) {

    if (!self || !valid_id(id) || !ov_thread_lock_lock(&self->lock))
        return false;

    bool ok = false;
    if (store_rejected_is_known_locked(self) && self->local_rejected) {
        int64_t prev_updated = self->local_rejected->updated_at;
        const ov_license_revocation *existing =
            ov_license_crl_find(self->local_rejected, id);
        if (existing) {
            ov_license_revocation prev = *existing;
            if (ov_license_crl_remove(self->local_rejected, id)) {
                if (save_local_rejected_locked(self)) {
                    ok = true;
                } else {
                    (void)crl_set(self->local_rejected, prev.id,
                                  prev.revoked_at, prev.reason);
                    self->local_rejected->updated_at = prev_updated;
                }
            }
        }
    }

    ov_thread_lock_unlock(&self->lock);
    return ok;
}

ov_license_status ov_license_store_verify_candidate(
    ov_license_store *self, const char *signed_json, const char *feature,
    int64_t now_utc, ov_license **out_license) {

    if (out_license) *out_license = NULL;
    if (!self || !signed_json) return OV_LICENSE_INVALID_FORMAT;
    if (!ov_thread_lock_lock(&self->lock)) return OV_LICENSE_INVALID_FORMAT;

    if (!self->pub_pem) store_load_pubkey_locked(self);
    store_load_state_locked(self);

    now_utc = store_now_locked(self, now_utc);

    ov_license *cand = NULL;
    ov_license_status st =
        ov_license_verify(signed_json, self->pub_pem, now_utc, self->signed_crl,
                          &cand);
    if (st == OV_LICENSE_OK) {
        st = evaluate_license(cand, now_utc, self->signed_crl,
                              self->local_rejected);
    }
    if ((st == OV_LICENSE_OK) && store_crl_missing_locked(self)) {
        st = OV_LICENSE_REVOKED;
    }
    if (st == OV_LICENSE_OK && feature && feature[0] &&
        !ov_license_has_feature(cand, feature)) {
        st = OV_LICENSE_FEATURE_DENIED;
    }

    if (out_license) {
        *out_license = cand;
    } else {
        ov_license_free(cand);
    }

    ov_thread_lock_unlock(&self->lock);
    return st;
}

static ov_license_status store_current_status_locked(
    ov_license_store *self, const char *feature, int64_t now_utc,
    char *reason, size_t reason_size) {

    now_utc = store_now_locked(self, now_utc);

    ov_license_status st = self->base_status;
    if (st == OV_LICENSE_OK) {
        st = evaluate_license(self->license, now_utc, self->signed_crl,
                              self->local_rejected);
    }

    // whether it was revoked is unknown
    if ((st == OV_LICENSE_OK) && store_crl_missing_locked(self)) {
        if (reason && reason_size > 0)
            snprintf(reason, reason_size,
                     "revocation list missing or older than the one seen "
                     "before");
        return OV_LICENSE_REVOKED;
    }
    if (st == OV_LICENSE_OK && feature && feature[0] &&
        !ov_license_has_feature(self->license, feature)) {
        st = OV_LICENSE_FEATURE_DENIED;
    }

    if (reason && reason_size > 0) {
        switch (st) {
        case OV_LICENSE_OK:
            snprintf(reason, reason_size, "license valid");
            break;
        case OV_LICENSE_MISSING:
            snprintf(reason, reason_size, "no license installed");
            break;
        case OV_LICENSE_INVALID_FORMAT:
            snprintf(reason, reason_size, "license format is invalid");
            break;
        case OV_LICENSE_INVALID_SIGNATURE:
            snprintf(reason, reason_size,
                     "license signature invalid or public key missing");
            break;
        case OV_LICENSE_NOT_YET_VALID:
            snprintf(reason, reason_size, "license is not yet valid");
            break;
        case OV_LICENSE_EXPIRED:
            snprintf(reason, reason_size, "license %s has expired",
                     self->license ? self->license->id : "");
            break;
        case OV_LICENSE_REVOKED: {
            const ov_license_revocation *rev =
                self->license
                    ? ov_license_crl_find(self->signed_crl, self->license->id)
                    : NULL;
            if (!rev && self->license)
                rev = ov_license_crl_find(self->local_rejected,
                                          self->license->id);
            snprintf(reason, reason_size, "license %s is revoked%s%s",
                     self->license ? self->license->id : "",
                     (rev && rev->reason[0]) ? ": " : "",
                     (rev && rev->reason[0]) ? rev->reason : "");
            break;
        }
        case OV_LICENSE_FEATURE_DENIED:
            snprintf(reason, reason_size,
                     "license %s does not grant feature '%s'",
                     self->license ? self->license->id : "",
                     feature ? feature : "");
            break;
        }
    }

    return st;
}

ov_license_status ov_license_store_check_feature(ov_license_store *self,
                                                 const char *feature,
                                                 int64_t now_utc, char *reason,
                                                 size_t reason_size) {

    if (!self || !ov_thread_lock_lock(&self->lock)) {
        if (reason && reason_size > 0)
            snprintf(reason, reason_size, "license store unavailable");
        return OV_LICENSE_MISSING;
    }

    ov_license_status st =
        store_current_status_locked(self, feature, now_utc, reason, reason_size);

    ov_thread_lock_unlock(&self->lock);
    return st;
}

ov_value *ov_license_store_status_to_value(ov_license_store *self,
                                           int64_t now_utc) {

    if (!self || !ov_thread_lock_lock(&self->lock)) return NULL;

    char reason[256] = {0};
    ov_license_status st =
        store_current_status_locked(self, NULL, now_utc, reason, sizeof(reason));

    const char *source = "file";
    if (self->key_embedded)
        source = "embedded";
    else if (self->pub_pem_inline && self->pub_pem_inline[0])
        source = "inline";

    ov_value *obj = ov_value_object();

    bool ok =
        obj &&
        set_owned(obj, "valid", ov_value_bool(st == OV_LICENSE_OK)) &&
        set_owned(obj, "status",
                  ov_value_string(ov_license_status_to_string(st))) &&
        set_owned(obj, "reason", ov_value_string(reason)) &&
        set_owned(obj, "public_key_loaded",
                  ov_value_bool(self->pub_pem != NULL)) &&
        set_owned(obj, "public_key_embedded",
                  ov_value_bool(self->key_embedded)) &&
        set_owned(obj, "public_key_source", ov_value_string(source)) &&
        set_owned(obj, "license_path", ov_value_string(self->license_path)) &&
        set_owned(obj, "kept", ov_value_bool(self->kept));

    // the file is the one read: neither compiled in nor given at runtime
    if (ok && (0 == strcmp(source, "file")))
        ok = set_owned(obj, "public_key_path",
                       ov_value_string(self->config.public_key));

    if (ok && self->license)
        ok = set_owned(obj, "license", ov_license_to_value(self->license));

    if (ok && self->signed_crl)
        ok = set_owned(obj, "crl", ov_license_crl_to_value(self->signed_crl));

    if (ok && self->local_rejected)
        ok = set_owned(obj, "rejected",
                       ov_license_crl_to_value(self->local_rejected));

    if (!ok) obj = ov_value_free(obj);

    ov_thread_lock_unlock(&self->lock);
    return obj;
}

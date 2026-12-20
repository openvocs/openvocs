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
*/
#include "fuzz.h"

#include <dirent.h>
#include <limits.h>
#include <ov_base/ov_dir.h>
#include <ov_worm/ov_worm.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_fuzz_dir[PATH_MAX] = {0};

static void cleanup_dir(void) {

    if (g_fuzz_dir[0]) {
        ov_dir_tree_remove(g_fuzz_dir);
        g_fuzz_dir[0] = '\0';
    }
}

static bool ensure_fuzz_dir(void) {

    if (g_fuzz_dir[0])
        return true;

    snprintf(g_fuzz_dir, sizeof(g_fuzz_dir), "/tmp/ov_worm_fuzz_XXXXXX");
    if (!mkdtemp(g_fuzz_dir)) {
        g_fuzz_dir[0] = '\0';
        return false;
    }

    atexit(cleanup_dir);
    return true;
}

static bool write_bytes(const char *path, const uint8_t *buf, size_t len) {

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;

    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, buf + off, len - off);
        if (w <= 0) {
            close(fd);
            return false;
        }
        off += (size_t)w;
    }
    return 0 == close(fd);
}

/* Clamp expensive in-range PBKDF2 iteration counts in v2 WORM frames so fuzzing
 * runs fast while still exercising < OV_WORM_KDF_ITERATIONS_MIN and
 * > OV_WORM_KDF_ITERATIONS_MAX rejection. */
static void clamp_v2_iterations(uint8_t *buf, size_t len) {

    size_t off = 0;
    while (off + 56 <= len) {
        if (0 != memcmp(buf + off, "OVW", 3))
            break;
        uint8_t ver = buf[off + 3];
        uint32_t ct_len = ((uint32_t)buf[off + 4] << 24) |
                          ((uint32_t)buf[off + 5] << 16) |
                          ((uint32_t)buf[off + 6] << 8) |
                          (uint32_t)buf[off + 7];
        size_t hdr = (ver == 1) ? 36 : 56;
        if (ver == 2 && off + 12 <= len) {
            uint32_t iters = ((uint32_t)buf[off + 8] << 24) |
                             ((uint32_t)buf[off + 9] << 16) |
                             ((uint32_t)buf[off + 10] << 8) |
                             (uint32_t)buf[off + 11];
            if (iters > 1000U && iters <= 10000000U) {
                buf[off + 8] = 0;
                buf[off + 9] = 0;
                buf[off + 10] = (uint8_t)(1000U >> 8);
                buf[off + 11] = (uint8_t)(1000U & 0xffU);
            }
        }
        if (ct_len == 0 || (size_t)ct_len > len - off - hdr)
            break;
        off += hdr + (size_t)ct_len;
    }
}

static void clean_fuzz_dir(void) {

    DIR *dir = opendir(g_fuzz_dir);
    if (!dir)
        return;

    struct dirent *ent = NULL;
    while (NULL != (ent = readdir(dir))) {
        if (0 == strcmp(ent->d_name, ".") || 0 == strcmp(ent->d_name, ".."))
            continue;
        char child[PATH_MAX] = {0};
        int n = snprintf(child, sizeof(child), "%s/%s", g_fuzz_dir, ent->d_name);
        if (n > 0 && (size_t)n < sizeof(child))
            unlink(child);
    }
    closedir(dir);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size < 4 || size > 4096)
        return 0;

    if (!ensure_fuzz_dir())
        return 0;

    char log_path[PATH_MAX] = {0};
    char log_path2[PATH_MAX] = {0};
    char enc_path[PATH_MAX] = {0};
    char intent_path[PATH_MAX] = {0};

    snprintf(log_path, sizeof(log_path), "%s/audit_2026-01-01.log", g_fuzz_dir);
    snprintf(log_path2, sizeof(log_path2), "%s/audit_2026-01-01.log.001",
             g_fuzz_dir);
    snprintf(enc_path, sizeof(enc_path), "%s/.enc", g_fuzz_dir);
    snprintf(intent_path, sizeof(intent_path), "%s/.intent", g_fuzz_dir);

    /* Partition fuzzer bytes into mode, .enc, .intent, and 1 or 2 log files */
    uint8_t mode = data[0];
    uint8_t enc_len = data[1];
    uint8_t intent_len = data[2];
    const uint8_t *p = data + 3;
    size_t rem = size - 3;

    if (enc_len > 0 && enc_len <= rem) {
        write_bytes(enc_path, p, enc_len);
        p += enc_len;
        rem -= enc_len;
    } else {
        unlink(enc_path);
    }

    if (intent_len > 0 && intent_len <= rem) {
        write_bytes(intent_path, p, intent_len);
        p += intent_len;
        rem -= intent_len;
    } else {
        unlink(intent_path);
    }

    if ((mode & 0x01U) && rem >= 2) {
        /* Multi-file / multi-record chain verification */
        size_t first_len = rem / 2;
        size_t second_len = rem - first_len;

        uint8_t *b1 = fuzz_copy(p, first_len);
        clamp_v2_iterations(b1, first_len);
        write_bytes(log_path, b1, first_len);
        free(b1);

        uint8_t *b2 = fuzz_copy(p + first_len, second_len);
        clamp_v2_iterations(b2, second_len);
        write_bytes(log_path2, b2, second_len);
        free(b2);
    } else {
        uint8_t *body = fuzz_copy(p, rem);
        clamp_v2_iterations(body, rem);
        write_bytes(log_path, body, rem);
        free(body);
    }

    uint8_t *out = NULL;
    size_t out_len = 0;
    if (ov_worm_read_file(log_path, &out, &out_len, "fuzz-worm-key")) {
        free(out);
    }

    bool complete = false;
    (void)ov_worm_verify(g_fuzz_dir, "fuzz-worm-key", &complete);

    if (mode & 0x02U) {
        /* Exercise .intent recovery and append path against crafted state */
        (void)ov_worm_write(g_fuzz_dir, "fuzz-recover", "fuzz-worm-key");
    }

    if (mode & 0x04U) {
        /* Exercise dirfd-anchored purge with missing/crafted .intent */
        (void)ov_worm_purge_old_logs(g_fuzz_dir, 0);
    }

    clean_fuzz_dir();
    return 0;
}

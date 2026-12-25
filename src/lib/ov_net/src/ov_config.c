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
        @file           ov_config.c
        @author         Markus Töpfer
        @author         Michael Beer

        @date           2020-03-11


        ------------------------------------------------------------------------
*/

#include "../include/ov_config.h"

#include "assert.h"

#include <ov_arch/ov_arch_compile.h>
#include <ov_arch/ov_arch_memory.h>
#include <ov_arch/ov_getopt.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_constants.h>
#include <ov_base/ov_file.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_string.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <math.h>
#include <pthread.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <stdint.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/xattr.h>
#elif defined(__APPLE__)
#include <membership.h>
#include <sys/acl.h>
#endif

const char *VERSION_REQUEST_ONLY = "VERSION_REQUEST_ONLY";
const char *OV_CONFIG_ARGS_INVALID = "<invalid command line>";

/*----------------------------------------------------------------------------*/

#define CONFIG_FILE_POSTFIX "_config.json"
#define APP_NAME_MAX_LEN 30

#define CONFIG_FILE_MAXLEN 255

char const *ov_config_default_config_file_for(char const *app_name) {

    /* One per thread: a call of another thread does not change the name
     * returned here */
    static _Thread_local char config_file[CONFIG_FILE_MAXLEN];

    OV_ASSERT(strlen(OV_DEFAULT_CONFIG_DIRECTORY) + 1 + APP_NAME_MAX_LEN +
                  strlen(CONFIG_FILE_POSTFIX) <=
              CONFIG_FILE_MAXLEN);

    if (0 == app_name)
        goto error;

    if (APP_NAME_MAX_LEN < strnlen(app_name, APP_NAME_MAX_LEN + 1)) {

        ov_log_error("app_name exceeds max length of %zu",
                     (size_t)APP_NAME_MAX_LEN);
        goto error;
    }

    /* The name of a file within the config directory: "../x" was a file
     * outside of it. */
    if ((0 == app_name[0]) || (0 != strchr(app_name, '/')) ||
        (0 == strcmp(app_name, ".")) || (0 == strcmp(app_name, ".."))) {

        ov_log_error("app_name is no name of a file");
        goto error;
    }

    int num_printed =
        snprintf(config_file, CONFIG_FILE_MAXLEN, "%s/%s%s",
                 OV_DEFAULT_CONFIG_DIRECTORY, app_name, CONFIG_FILE_POSTFIX);

    if ((num_printed < 1) || ((size_t)num_printed >= CONFIG_FILE_MAXLEN))
        goto error;

    return config_file;

error:

    return 0;
}

/*---------------------------------------------------------------------------*/

typedef struct {

    const char *ending;
    const char *name;
    ov_value *(*parse)(const char *buffer, size_t size,
                       ov_value_config config, ov_value_error *err);

} config_format;

/*---------------------------------------------------------------------------*/

/* The format is told by the ending of the file name: YAML without any, or with
 * some other one */
static const config_format *format_of(const char *path) {

    static const config_format yaml = {"", "YAML", ov_value_yaml_parse};

    static const config_format others[] = {
        {".json", "JSON", ov_value_json_parse},
        {".toml", "TOML", ov_value_toml_parse}};

    const char *name = strrchr(path, '/');
    const char *ending = strrchr(name ? name : path, '.');

    for (size_t i = 0; ending && (i < sizeof(others) / sizeof(others[0])); i++) {
        if (0 == strcasecmp(ending, others[i].ending)) return &others[i];
    }

    return &yaml;
}

/*---------------------------------------------------------------------------*/

/* Read all of fd, which is the file checked before: reading by path again
 * would read whatever is there by then.
 *
 * The config holds secrets: a buffer which is replaced by a larger one (no
 * realloc, which leaves the old one as it is) and one of an error are wiped
 * before they are freed. */
static char *read_fd(const char *path, int fd, size_t max, size_t *size) {

    size_t limit = (max < SIZE_MAX) ? (max + 1) : max;
    size_t cap = (limit < 4096) ? limit : 4096;
    if (0 == cap)
        cap = 1;
    size_t len = 0;
    char *buf = malloc(cap);

    while (buf) {

        if (len > max) {
            ov_log_error("config %s exceeds %zu bytes", path, max);
            break;
        }

        if (len == cap) {

            size_t new_cap = (cap <= limit / 2) ? (cap * 2) : limit;
            if (new_cap <= cap)
                break;

            // not realloc: the block left behind would keep the config
            char *bigger = malloc(new_cap);
            if (!bigger)
                break;

            memcpy(bigger, buf, len);
            ov_arch_explicit_bzero(buf, cap);
            free(buf);

            buf = bigger;
            cap = new_cap;
        }

        ssize_t got = read(fd, buf + len, cap - len);

        if (0 == got) {
            *size = len;
            return buf;
        }

        if (0 > got) {

            if (EINTR == errno)
                continue;

            char errbuf[128] = {0};
            ov_log_error("READ, file (%s) %s.", path,
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            break;
        }

        len += (size_t)got;
    }

    if (buf) {
        ov_arch_explicit_bzero(buf, cap);
        free(buf);
    }
    return NULL;
}

/*---------------------------------------------------------------------------*/

static ov_value *load_file(const char *path, int fd) {

    const config_format *format = format_of(path);
    ov_value_config config = ov_value_config_default();

    size_t size = 0;
    char *content = read_fd(path, fd, config.limits.max_input_size, &size);
    if (!content)
        return NULL;

    ov_value_error err = {0};
    ov_value *value = format->parse(content, size, config, &err);
    if (size > 0)
        ov_arch_explicit_bzero(content, size);
    free(content);

    if (!value) {
        ov_log_error("config %s is no valid %s: %s (line %zu, column %zu)",
                     path, format->name, err.message, err.line, err.column);
        return NULL;
    }

    /* Almost any text is valid YAML (some string), an empty file is null:
     * neither is a config */
    if (!ov_value_is_object(value)) {
        ov_log_error("config %s has no keys and values (read as %s)", path,
                     format->name);
        return ov_value_free(value);
    }

    return value;
}

/*---------------------------------------------------------------------------*/

/* getpwent has one position per process: one walk at a time (of this
 * library) */
static pthread_mutex_t g_passwd_walk = PTHREAD_MUTEX_INITIALIZER;

/* Whether gid is a group of the user uid alone (a user private group, as
 * by umask 002 checkouts): nobody else is listed as its member, nobody
 * else has it as primary group (as far as getpwent lists the users). On
 * doubt (unknown group, lookup failed, the users listed in part or not at
 * all) it is not. */
static bool group_of_user_alone(gid_t gid, uid_t uid) {

    long size = sysconf(_SC_GETGR_R_SIZE_MAX);
    size_t buf_size = (size > 0) ? (size_t)size : 16384;

    struct group grp = {0};
    struct group *found = NULL;
    char *buf = NULL;

    for (;;) {

        free(buf);
        buf = malloc(buf_size);
        if (!buf)
            return false;

        int rc = getgrgid_r(gid, &grp, buf, buf_size, &found);
        if ((ERANGE == rc) && (buf_size < 1024 * 1024)) {
            buf_size *= 2;
            continue;
        }

        if ((0 != rc) || !found) {
            free(buf);
            return false;
        }

        break;
    }

    bool alone = true;

    for (size_t i = 0; alone && grp.gr_mem && grp.gr_mem[i]; ++i) {

        struct passwd pwd = {0};
        struct passwd *member = NULL;
        char pwbuf[4096] = {0};

        if ((0 != getpwnam_r(grp.gr_mem[i], &pwd, pwbuf, sizeof(pwbuf),
                             &member)) ||
            !member || (member->pw_uid != uid))
            alone = false;
    }

    free(buf);

    if (!alone)
        return false;

    pthread_mutex_lock(&g_passwd_walk);
    setpwent();

    /* NULL is the end of the users or an error, told by errno only (some
     * sources of the users leave ENOENT there at their end) */
    size_t listed = 0;
    int err = 0;

    for (;;) {

        errno = 0;
        struct passwd *pw = getpwent();
        if (!pw) {
            err = errno;
            break;
        }

        listed++;

        if ((pw->pw_gid == gid) && (pw->pw_uid != uid)) {
            alone = false;
            break;
        }
    }

    endpwent();
    pthread_mutex_unlock(&g_passwd_walk);

    if (alone && (((0 != err) && (ENOENT != err)) || (0 == listed))) {
        char errbuf[128] = {0};
        ov_log_error("could not list the users, to check who is of group "
                     "%u: %s",
                     (unsigned)gid,
                     err ? ov_arch_strerror(err, errbuf, sizeof(errbuf))
                         : "none listed");
        return false;
    }

    return alone;
}

/*---------------------------------------------------------------------------*/

/* What the ACL of a file grants beyond its mode, as bits of a mode of others:
 * S_IROTH, S_IWOTH, S_IXOTH */
typedef struct {

    // to named users other than root, the owner and the effective user of
    // the process, and to named groups the process is not in
    uint32_t others;

    // to named groups the process is in
    uint32_t own_groups;

    // to the group of the file. With an ACL the bits of the group of the
    // mode are the ones of its mask on Linux
    uint32_t group;

} acl_rights;

/*---------------------------------------------------------------------------*/

/* Users who may do what they like with the file, or are the process itself */
static bool user_is_trusted(uint32_t id, uid_t owner) {

    return (0 == id) || (owner == id) || (geteuid() == id);
}

/*---------------------------------------------------------------------------*/

#if defined(__linux__)

/* An ACL as the kernel hands it over (linux/posix_acl_xattr.h): a header
 * of 4 bytes with the version, 8 bytes an entry (tag, permissions, id),
 * all of it little endian */
#define ACL_XATTR_NAME "system.posix_acl_access"
#define ACL_XATTR_HEADER 4
#define ACL_XATTR_ENTRY 8
#define ACL_XATTR_VERSION 2
#define ACL_TAG_USER_OBJ 0x01
#define ACL_TAG_USER 0x02
#define ACL_TAG_GROUP_OBJ 0x04
#define ACL_TAG_GROUP 0x08
#define ACL_TAG_MASK 0x10
#define ACL_TAG_OTHER 0x20

static uint32_t le_bytes(const uint8_t *at, size_t bytes) {

    uint32_t out = 0;
    for (size_t i = bytes; i > 0; --i)
        out = (out << 8) | at[i - 1];
    return out;
}

/*---------------------------------------------------------------------------*/

/* Whether the process is in the group gid. On doubt it is not. */
static bool process_in_group(uint32_t gid) {

    if (getegid() == gid)
        return true;

    int count = getgroups(0, NULL);
    if (0 >= count)
        return false;

    gid_t *groups = calloc((size_t)count, sizeof(gid_t));
    if (!groups)
        return false;

    count = getgroups(count, groups);

    bool found = false;
    for (int i = 0; !found && (i < count); i++)
        found = (groups[i] == gid);

    free(groups);
    return found;
}

/*---------------------------------------------------------------------------*/

/* The entries of the owner and of all others are within the mode, checked
 * by the caller.
 *
 * @returns false for an ACL which is not understood */
static bool acl_parse(const uint8_t *acl, size_t size, uid_t owner,
                      acl_rights *out) {

    *out = (acl_rights){0};

    if ((size < ACL_XATTR_HEADER) ||
        (0 != (size - ACL_XATTR_HEADER) % ACL_XATTR_ENTRY) ||
        (ACL_XATTR_VERSION != le_bytes(acl, 4)))
        return false;

    // without a mask (named entries always have one) nothing is masked
    uint32_t mask = S_IRWXO;

    for (size_t at = ACL_XATTR_HEADER; at < size; at += ACL_XATTR_ENTRY) {

        uint32_t tag = le_bytes(acl + at, 2);
        uint32_t perm = le_bytes(acl + at + 2, 2) & S_IRWXO;
        uint32_t id = le_bytes(acl + at + 4, 4);

        switch (tag) {

        case ACL_TAG_USER:
            if (!user_is_trusted(id, owner))
                out->others |= perm;
            break;

        case ACL_TAG_GROUP:
            if (process_in_group(id))
                out->own_groups |= perm;
            else
                out->others |= perm;
            break;

        case ACL_TAG_MASK:
            mask = perm;
            break;

        case ACL_TAG_GROUP_OBJ:
            out->group = perm;
            break;

        case ACL_TAG_USER_OBJ:
        case ACL_TAG_OTHER:
            break;

        default:
            return false;
        }
    }

    out->others &= mask;
    out->own_groups &= mask;
    out->group &= mask;
    return true;
}

/*---------------------------------------------------------------------------*/

/* @returns false if the ACL cannot be read or is not understood */
static bool fd_acl_rights(int fd, const struct stat *st, acl_rights *out) {

    *out = (acl_rights){.group = (uint32_t)(st->st_mode & S_IRWXG) >> 3};

    ssize_t size = fgetxattr(fd, ACL_XATTR_NAME, NULL, 0);

    if (0 > size) // none, or a file system without
        return (ENODATA == errno) || (ENOTSUP == errno);

    // (one more: malloc(0), and an ACL which grew meanwhile is told)
    uint8_t *acl = malloc((size_t)size + 1);
    if (!acl)
        return false;

    ssize_t got = fgetxattr(fd, ACL_XATTR_NAME, acl, (size_t)size + 1);
    bool ok = (got == size) && acl_parse(acl, (size_t)got, st->st_uid, out);
    free(acl);
    return ok;
}

#elif defined(__APPLE__)

/* Whether one of the rights is within perms */
static bool perms_have(acl_permset_t perms, const acl_perm_t *rights,
                       size_t count) {

    for (size_t i = 0; i < count; i++) {
        if (0 != acl_get_perm_np(perms, rights[i]))
            return true;
    }

    return false;
}

/*---------------------------------------------------------------------------*/

/* The ACLs of macOS are in addition to the mode, which does not show them:
 * any entry which allows somebody else to read the file, or to change the
 * file (or the directory), its mode, its ACL or its owner. A group is never
 * one of the process alone: each user is in "staff" and "everyone".
 *
 * @returns false if the ACL cannot be read */
static bool fd_acl_rights(int fd, const struct stat *st, acl_rights *out) {

    *out = (acl_rights){.group = (uint32_t)(st->st_mode & S_IRWXG) >> 3};

    errno = 0;
    acl_t acl = acl_get_fd(fd);
    if (!acl) // ENOENT: none
        return (ENOENT == errno) || (ENOTSUP == errno);

    // (WRITE_DATA is ADD_FILE, APPEND_DATA is ADD_SUBDIRECTORY)
    static const acl_perm_t changes[] = {
        ACL_WRITE_DATA, ACL_APPEND_DATA, ACL_DELETE, ACL_DELETE_CHILD,
        ACL_WRITE_SECURITY, ACL_CHANGE_OWNER};
    // (READ_DATA is LIST_DIRECTORY)
    static const acl_perm_t reads[] = {ACL_READ_DATA};

    bool ok = true;
    acl_entry_t entry = NULL;

    // 0 for an entry, -1 (EINVAL) after the last one
    for (int which = ACL_FIRST_ENTRY; 0 == acl_get_entry(acl, which, &entry);
         which = ACL_NEXT_ENTRY) {

        acl_tag_t tag = ACL_UNDEFINED_TAG;
        acl_permset_t perms = NULL;

        if ((0 != acl_get_tag_type(entry, &tag)) ||
            (0 != acl_get_permset(entry, &perms))) {
            ok = false;
            break;
        }

        if (ACL_EXTENDED_DENY == tag)
            continue;

        uint32_t rights = 0;
        if (perms_have(perms, changes, sizeof(changes) / sizeof(changes[0])))
            rights |= S_IWOTH;
        if (perms_have(perms, reads, sizeof(reads) / sizeof(reads[0])))
            rights |= S_IROTH;

        if (0 == rights)
            continue;

        uid_t id = 0;
        int type = -1;
        guid_t *who = acl_get_qualifier(entry);

        if (!who || (0 != mbr_uuid_to_id(who->g_guid, &id, &type)) ||
            (ID_TYPE_UID != type) || !user_is_trusted(id, st->st_uid))
            out->others |= rights;

        if (who)
            acl_free(who);
    }

    acl_free(acl);
    return ok;
}

#else

static bool fd_acl_rights(int fd, const struct stat *st, acl_rights *out) {

    (void)fd;
    (void)user_is_trusted;
    *out = (acl_rights){.group = (uint32_t)(st->st_mode & S_IRWXG) >> 3};
    return true;
}

#endif

/*---------------------------------------------------------------------------*/

bool ov_config_fd_acl_is_private(int fd) {

    struct stat st = {0};
    acl_rights rights = {0};

    if ((0 > fd) || (0 != fstat(fd, &st)) || !fd_acl_rights(fd, &st, &rights))
        return false;

    return (0 == rights.others) &&
           (0 == (rights.own_groups & ~(uint32_t)S_IROTH));
}

/*---------------------------------------------------------------------------*/

bool ov_config_fd_trusted(int fd, const char *path, bool directory) {

    if (!path)
        path = "(config)";

    struct stat st = {0};
    if ((0 > fd) || (0 != fstat(fd, &st))) {
        char errbuf[128] = {0};
        ov_log_error("READ, file (%s) %s.", path,
                     ov_arch_strerror((0 > fd) ? EBADF : errno, errbuf,
                                      sizeof(errbuf)));
        return false;
    }

    if (directory ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode)) {
        ov_log_error("config %s is not a %s", path,
                     directory ? "directory" : "regular file");
        return false;
    }

    if (st.st_mode & S_IWOTH) {
        ov_log_error("config %s is writable by anybody - not used", path);
        return false;
    }

    /* Of root (as packaged: root:openvocs 0640) or of the user who runs
     * it. Another user may change it (and so the service). */
    if ((0 != st.st_uid) && (geteuid() != st.st_uid)) {
        ov_log_error("config %s is owned by another user (%u), who may "
                     "change it - not used",
                     path, (unsigned)st.st_uid);
        return false;
    }

    /* An ACL may name others who may write. On Linux the mode shows no
     * more of it than the bits of the group (its mask): "user:nobody:rw"
     * looked like a config writable by a user private group. */
    acl_rights rights = {0};
    if (!fd_acl_rights(fd, &st, &rights) ||
        ((rights.others | rights.own_groups) & S_IWOTH)) {
        ov_log_error("config %s has an ACL by which others may write it, or "
                     "which could not be read - not used",
                     path);
        return false;
    }

    /* The packages never make a config writable by its group (ov_config.sh
     * removes g+w). One of the user who runs it, of its own group, which
     * has no other user in it (a checkout with umask 002 of a user private
     * group), is warned of only. Any other group (e.g. "staff" or "users",
     * of many) may change it. With an ACL the bit of the mode is the one of
     * its mask (e.g. of an entry for the effective user), not of the group. */
    if (rights.group & S_IWOTH) {

        if ((geteuid() != st.st_uid) || (getegid() != st.st_gid) ||
            !group_of_user_alone(st.st_gid, st.st_uid)) {
            ov_log_error("config %s is writable by its group (%u) - not used",
                         path, (unsigned)st.st_gid);
            return false;
        }

        ov_log_warning("config %s is writable by its group", path);
    }

    return true;
}

/*---------------------------------------------------------------------------*/

ov_value *ov_config_load(const char *path) {

    if (!path || (0 == path[0]) || (OV_CONFIG_ARGS_INVALID == path) ||
        (VERSION_REQUEST_ONLY == path))
        goto error;

    /* The config holds secrets (e.g. the bind password of LDAP) and says
     * what the service trusts: anybody who may change it controls the
     * service */
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        char errbuf[128] = {0};
        ov_log_error("READ, file (%s) %s.", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto error;
    }

    if (!ov_config_fd_trusted(fd, path, false)) {
        close(fd);
        goto error;
    }

    struct stat st = {0};
    if (0 != fstat(fd, &st)) {
        close(fd);
        goto error;
    }

    if (st.st_mode & S_IROTH)
        ov_log_warning("config %s is readable by anybody, secrets in it "
                       "are not (chmod o-r)",
                       path);

    /* The file checked is the one read: no window to swap it by path */
    ov_value *value = load_file(path, fd);
    close(fd);
    return value;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

const char *ov_config_path_from_command_line(size_t argc, char **argv) {

    /* getopt is not 0-pointer safe */
    if (0 == argv)
        return 0;

    char *optstring = "c:v";

    /* getopt keeps its position in globals: without a reset a second call
     * (or one after main parsed its own options) saw nothing */
    ov_reset_getopt();

    const char *path = NULL;
    bool invalid = false;

    int c = 0;

    /* All of the command line is looked at: an unknown option (e.g. -C
     * for -c), or -c without a path, was skipped, and the program ran with
     * its default config instead of the one meant. */

    while (-1 != (c = getopt((int)argc, argv, optstring))) {

        switch (c) {

        case 'c':
            path = optarg;
            break;

        case 'v':
            OV_VERSION_PRINT(stderr);
            return VERSION_REQUEST_ONLY;
            break;

        default:
            // getopt said what it did not understand
            invalid = true;
            break;
        };
    };

    // arguments which are no options, e.g. the path without -c
    if (optind < (int)argc) {
        fprintf(stderr, "%s: unexpected argument -- '%s'\n", argv[0],
                argv[optind]);
        invalid = true;
    }

    if (invalid) {
        fprintf(stderr, "usage: %s [-c <config file>] [-v]\n", argv[0]);
        return OV_CONFIG_ARGS_INVALID;
    }

    return path;
}

/*---------------------------------------------------------------------------*/

ov_value *ov_config_from_command_line(size_t argc, char *argv[]) {

    const char *path = ov_config_path_from_command_line(argc, argv);

    if ((VERSION_REQUEST_ONLY == path) || (OV_CONFIG_ARGS_INVALID == path))
        return 0;

    return ov_config_load(path);
}

/*----------------------------------------------------------------------------*/

double ov_config_double_or_default(ov_value const *jval, char const *key,
                                   double default_val) {

    ov_value *ival = ov_value_object_get(jval, key);

    if (!ov_value_is_number(ival)) {
        return default_val;
    } else {
        return ov_value_get_number(ival);
    }
}

/*----------------------------------------------------------------------------*/

uint32_t ov_config_u32_or_default(ov_value const *jval, char const *key,
                                  uint32_t default_val) {

    ov_value *ival = ov_value_object_get(jval, key);

    if (!ov_value_is_number(ival))
        return default_val;

    double dval = ov_value_get_number(ival);
    double uint32max = (double)UINT32_MAX;

    if (!(dval >= 0) || (uint32max < dval)) {
        ov_log_error("%s out of range (expect value in [0;%" PRIu32 "]",
                     ov_string_sanitize(key), UINT32_MAX);
        return default_val;
    } else if (floor(dval) != dval) {
        ov_log_error("%f should be an integer", dval);
        return default_val;
    } else {
        return (uint32_t)dval;
    }
}

/*----------------------------------------------------------------------------*/

uint64_t ov_config_u64_or_default(ov_value const *jval, char const *key,
                                  uint64_t default_val) {

    ov_value *ival = ov_value_object_get(jval, key);

    if (!ov_value_is_number(ival))
        return default_val;

    double dval = ov_value_get_number(ival);

    /* 2^64, the first value which is no uint64_t. UINT64_MAX as double IS
     * 2^64, which passed the check "not above" and was converted (which
     * is undefined, the result was 0 or UINT64_MAX). NaN is no value. */
    const double uint64_end = 18446744073709551616.0;

    if (!(dval >= 0) || !(dval < uint64_end)) {
        ov_log_error("%s out of range (expect value in [0;%" PRIu64 "]",
                     ov_string_sanitize(key), UINT64_MAX);
        return default_val;
    } else if (floor(dval) != dval) {
        ov_log_error("%f should be an integer", dval);
        return default_val;
    } else if (!ov_value_is_number(ival)) {
        return default_val;
    } else {
        return (uint64_t)dval;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_config_bool_or_default(ov_value const *jval, char const *key,
                               bool default_val) {

    ov_value *boolval = ov_value_object_get(jval, key);

    if (ov_value_is_true(boolval)) {
        return true;
    } else if (ov_value_is_false(boolval)) {
        return false;
    } else {
        return default_val;
    }
}

/*----------------------------------------------------------------------------*/

ov_socket_configuration ov_config_socket_configuration_or_default(
    ov_value const *jcfg, char const *key,
    ov_socket_configuration default_socket) {

    ov_value const *socket_json = ov_value_pointer_get(jcfg, key);

    ov_socket_configuration scfg =
        ov_socket_configuration_from_value(socket_json, default_socket);

    return scfg;
}

/*----------------------------------------------------------------------------*/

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
        @file           ov_ldap_import.c
        @author         Markus Töpfer

        @ingroup        ov_ldap

        @brief          Unified LDAP user & role importer.

        ------------------------------------------------------------------------
*/
#include "../include/ov_ldap_import.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <lber.h>
#include <ldap.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utf8.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

/*----------------------------------------------------------------------------*/

bool ov_ldap_import_filter_escape(const char *in, char *out, size_t size) {

    if (!in || !out || (0 == size))
        return false;

    out[0] = 0;
    size_t pos = 0;

    for (; *in; in++) {

        unsigned char c = (unsigned char)*in;

        if ((c < 0x20) || (0x7f == c) || ('*' == c) || ('(' == c) ||
            (')' == c) || ('\\' == c)) {

            if (pos + 3 >= size) {
                out[0] = 0;
                return false;
            }

            snprintf(out + pos, 4, "\\%02x", c);
            pos += 3;

        } else {

            if (pos + 1 >= size) {
                out[0] = 0;
                return false;
            }

            out[pos++] = (char)c;
        }
    }

    out[pos] = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool valid_full_filter(const char *filter) {

    if (!filter || ('(' != filter[0]))
        return false;

    int depth = 0;
    bool closed = false;

    for (const char *p = filter; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if ((c < 0x20) || (0x7f == c))
            return false;
        if (closed)
            return false;
        if ('(' == c) {
            depth++;
        } else if (')' == c) {
            depth--;
            if (depth < 0)
                return false;
            if (0 == depth)
                closed = true;
        }
    }

    return closed && (0 == depth);
}

/*----------------------------------------------------------------------------*/

bool ov_ldap_import_build_role_filter(const char *filter_spec, char *out,
                                      size_t size) {

    if (!out || (size < 16))
        return false;

    if (!filter_spec || (0 == filter_spec[0]) ||
        (0 == strcmp(filter_spec, "*"))) {
        int n = snprintf(out, size, "(objectClass=*)");
        return (n > 0) && ((size_t)n < size);
    }

    if ('(' == filter_spec[0]) {
        if (!valid_full_filter(filter_spec))
            return false;
        int n = snprintf(out, size, "%s", filter_spec);
        return (n > 0) && ((size_t)n < size);
    }

    char escaped[1024] = {0};
    if (!ov_ldap_import_filter_escape(filter_spec, escaped, sizeof(escaped)))
        return false;

    int n = snprintf(out, size, "(objectClass=%s)", escaped);
    return (n > 0) && ((size_t)n < size);
}

/*----------------------------------------------------------------------------*/

static char *berval_dup(const struct berval *bv) {

    if (!bv || !bv->bv_val || (0 == bv->bv_len))
        return NULL;

    if (memchr(bv->bv_val, 0, bv->bv_len))
        return NULL;

    return strndup(bv->bv_val, bv->bv_len);
}

/*----------------------------------------------------------------------------*/

/* Parse a DN of len bytes. The LDAP library of macOS reads behind bv_len, up
 * to a terminating 0: it gets a copy which has one. */
static bool parse_dn(const char *dn, size_t len, LDAPDN *parsed) {

    if (memchr(dn, 0, len))
        return false;

    char *copy = strndup(dn, len);
    if (!copy)
        return false;

    struct berval bv = {.bv_len = len, .bv_val = copy};
    bool ok = (LDAP_SUCCESS == ldap_bv2dn(&bv, parsed, LDAP_DN_FORMAT_LDAPV3));

    // the parsed DN has copies of its own
    free(copy);
    return ok;
}

/*----------------------------------------------------------------------------*/

char *ov_ldap_import_member_uid(const char *dn, size_t len) {

    if (!dn || (0 == len))
        return NULL;

    LDAPDN parsed = NULL;
    char *name = NULL;

    if (!parse_dn(dn, len, &parsed))
        return NULL;

    if (parsed && parsed[0] && parsed[0][0]) {
        const struct berval *attr = &parsed[0][0]->la_attr;
        /* Users are keyed by their uid (fetch_users_bound). "cn=" was
         * taken too: the cn is the name of a person or of a group, as an
         * id it made whoever has that uid a member of the role. */
        bool is_uid =
            (3 == attr->bv_len) && (0 == strncasecmp(attr->bv_val, "uid", 3));
        if (is_uid)
            name = berval_dup(&parsed[0][0]->la_value);
    }

    ldap_dnfree(parsed);

    if (name && (0 == name[0]))
        name = ov_data_pointer_free(name);

    return name;
}

/*----------------------------------------------------------------------------*/

static bool rdn_equal(const LDAPRDN a, const LDAPRDN b) {

    if (!a || !b)
        return false;

    size_t i = 0;

    for (; a[i] && b[i]; ++i) {

        const struct berval *at = &a[i]->la_attr;
        const struct berval *bt = &b[i]->la_attr;
        const struct berval *av = &a[i]->la_value;
        const struct berval *bvl = &b[i]->la_value;

        if ((at->bv_len != bt->bv_len) || (av->bv_len != bvl->bv_len))
            return false;

        /* The naming attributes in use (dc, ou, o, cn, uid) all match
         * without case. */
        if ((0 != strncasecmp(at->bv_val, bt->bv_val, at->bv_len)) ||
            (0 != strncasecmp(av->bv_val, bvl->bv_val, av->bv_len)))
            return false;
    }

    return (NULL == a[i]) && (NULL == b[i]);
}

/*----------------------------------------------------------------------------*/

/* True if dn names an entry below base. A group may list any DN as member,
 * also one of another tree with the uid of one of our users: only a DN below
 * the tree the users are read from names one of them. Compared are the parsed
 * RDNs, so escapes, spaces and case make no difference. */
static bool dn_is_below(const char *dn, size_t len, const char *base) {

    if (!dn || (0 == len) || !base || (0 == base[0]))
        return false;

    LDAPDN parsed = NULL;
    LDAPDN parsed_base = NULL;
    bool below = false;
    size_t n = 0;
    size_t n_base = 0;

    if (!parse_dn(dn, len, &parsed) ||
        !parse_dn(base, strlen(base), &parsed_base))
        goto done;

    for (; parsed && parsed[n]; ++n)
        ;
    for (; parsed_base && parsed_base[n_base]; ++n_base)
        ;

    if ((0 == n_base) || (n <= n_base))
        goto done;

    below = true;
    for (size_t i = 0; below && (i < n_base); ++i)
        below = rdn_equal(parsed[n - n_base + i], parsed_base[i]);

done:
    if (parsed)
        ldap_dnfree(parsed);
    if (parsed_base)
        ldap_dnfree(parsed_base);
    return below;
}

/*----------------------------------------------------------------------------*/

bool ov_ldap_import_config_is_valid(const ov_ldap_config *config,
                                    bool require_domain,
                                    uint64_t max_timeout_usec) {

    if (!config)
        return false;

    if (!memchr(config->domain, 0, sizeof(config->domain)) ||
        (require_domain && (0 == config->domain[0])) ||
        !memchr(config->host, 0, sizeof(config->host)) ||
        !memchr(config->user, 0, sizeof(config->user)) ||
        !memchr(config->pass, 0, sizeof(config->pass)) ||
        !memchr(config->user_dn_tree, 0, sizeof(config->user_dn_tree)) ||
        !memchr(config->role_dn_tree, 0, sizeof(config->role_dn_tree)) ||
        !memchr(config->filter, 0, sizeof(config->filter)) ||
        !memchr(config->tls.ca.file, 0, sizeof(config->tls.ca.file)) ||
        !memchr(config->tls.ca.path, 0, sizeof(config->tls.ca.path))) {
        ov_log_error("LDAP import invalid or unterminated config string");
        return false;
    }

    if ((0 < max_timeout_usec) &&
        (config->timeout.network_timeout_usec > max_timeout_usec)) {
        ov_log_error("LDAP import network timeout out of range");
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void *bind_with_timeout(const ov_ldap_config *config,
                               uint64_t timeout_usec) {

    if (!config || !memchr(config->user, 0, sizeof(config->user)) ||
        !memchr(config->pass, 0, sizeof(config->pass)) ||
        (0 == config->user[0]) || (0 == config->pass[0])) {
        ov_log_error("LDAP import refusing bind without user or password");
        return NULL;
    }

    uint64_t effective_timeout = timeout_usec;
    if (0 == effective_timeout)
        effective_timeout = config->timeout.network_timeout_usec;
    if (0 == effective_timeout)
        effective_timeout = OV_LDAP_DEFAULT_NETWORK_TIMEOUT_USEC;

    ov_ldap_config connect_cfg = *config;
    connect_cfg.timeout.network_timeout_usec = effective_timeout;

    LDAP *ld = ov_ldap_connect(&connect_cfg);
    ov_arch_explicit_bzero(&connect_cfg, sizeof(connect_cfg));
    if (!ld)
        return NULL;

    struct berval cred = {
        .bv_len = strnlen(config->pass, sizeof(config->pass)),
        .bv_val = (char *)config->pass,
    };

    int err = ldap_sasl_bind_s(ld, config->user, LDAP_SASL_SIMPLE, &cred, NULL,
                               NULL, NULL);
    if (LDAP_SUCCESS != err) {
        ov_log_error("LDAP bind to %s failed: %s", config->host,
                     ldap_err2string(err));
        ldap_unbind_ext_s(ld, NULL, NULL);
        return NULL;
    }

    return ld;
}

/*----------------------------------------------------------------------------*/

void *ov_ldap_import_bind(const ov_ldap_config *config) {

    return bind_with_timeout(config,
                             config ? config->timeout.network_timeout_usec : 0);
}

/*----------------------------------------------------------------------------*/

void ov_ldap_import_unbind(void *ldap_handle) {

    if (ldap_handle)
        ldap_unbind_ext_s((LDAP *)ldap_handle, NULL, NULL);
}

/*----------------------------------------------------------------------------*/

/* The entries one search may return. Without a cap the answer of a server
 * (or of whoever answers in its place) was read whole, however large.
 * Generous: an import of more users or roles than this is refused, not cut
 * off - a cut off list of users would be an import which removes users.
 *
 * Memory: a search is synchronous and complete (ldap_search_ext_s), so
 * all its entries are held at once - up to this many LDAPMessages with
 * their attributes, and the ov_value built from them next to it until
 * the messages are freed. At a kilobyte an entry that is some 100 MB at
 * the limit, more for roles of many members; the limits of the server
 * (sizelimit, a timeout) are the other bound. Paged results
 * (RFC 2696) would hold one page only - not done: the import of the
 * whole tree has to be read before it is applied anyway. */
#define IMPL_MAX_SEARCH_ENTRIES 100000

// the most the DB writes to a file (ov_vocs_db_persistance)
#define DOMAIN_FILE_MAX_BYTES (512ULL * 1024ULL * 1024ULL)

/* Replaced by the tests */
static int g_max_search_entries = IMPL_MAX_SEARCH_ENTRIES;

static LDAPMessage *ldap_search_sync(LDAP *ld, const char *base,
                                     const char *filter, char **attrs,
                                     uint64_t timeout_usec) {

    if (!ld || !base || !base[0] || !filter)
        return NULL;

    LDAPMessage *res = NULL;
    uint64_t effective_timeout =
        (0 == timeout_usec) ? OV_LDAP_DEFAULT_NETWORK_TIMEOUT_USEC
                            : timeout_usec;
    struct timeval timeout = {
        .tv_sec = (time_t)(effective_timeout / 1000000ULL),
        .tv_usec = (suseconds_t)(effective_timeout % 1000000ULL)};

    int err = ldap_search_ext_s(ld, base, LDAP_SCOPE_SUBTREE, filter, attrs, 0,
                                NULL, NULL, &timeout, g_max_search_entries,
                                &res);

    if (LDAP_SIZELIMIT_EXCEEDED == err) {
        ov_log_error("LDAP search at %s: more than %d entries (or more than "
                     "the server returns) - refused, not cut off",
                     base, g_max_search_entries);
        if (res)
            ldap_msgfree(res);
        return NULL;
    }

    if (LDAP_SUCCESS != err) {
        ov_log_error("LDAP search at %s failed: %s", base,
                     ldap_err2string(err));
        if (res)
            ldap_msgfree(res);
        return NULL;
    }

    // a server which does not keep to the limit
    if (ldap_count_entries(ld, res) > g_max_search_entries) {
        ov_log_error("LDAP search at %s: more than %d entries - refused, "
                     "not cut off",
                     base, g_max_search_entries);
        ldap_msgfree(res);
        return NULL;
    }

    return res;
}

/*----------------------------------------------------------------------------*/

static char *entry_first_value(LDAP *ld, LDAPMessage *entry, const char *attr) {

    char *out = NULL;
    struct berval **vals = ldap_get_values_len(ld, entry, attr);
    if (!vals)
        return NULL;

    if (vals[0])
        out = berval_dup(vals[0]);

    ldap_value_free_len(vals);
    return out;
}

/*----------------------------------------------------------------------------*/

/* uid and cn are matched without regard to case in LDAP (caseIgnoreMatch):
 * to LDAP "Admin" is "admin". ASCII only, like the DNs are compared in
 * here. */
static bool ascii_equal_nocase(const char *a, const char *b) {

    for (; *a && *b; a++, b++) {

        unsigned char ca = (unsigned char)*a;
        unsigned char cb = (unsigned char)*b;

        if ((ca >= 'A') && (ca <= 'Z'))
            ca = (unsigned char)(ca - 'A' + 'a');
        if ((cb >= 'A') && (cb <= 'Z'))
            cb = (unsigned char)(cb - 'A' + 'a');

        if (ca != cb)
            return false;
    }

    return *a == *b;
}

/* An id of LDAP which is one of the reserved ones, in any case: the user
 * "Admin" of LDAP was imported as a user of its own, while LDAP takes it
 * for "admin" */
static bool is_reserved_user(const char *uid) {

    return ascii_equal_nocase(uid, OV_KEY_ADMIN);
}

static bool is_reserved_role(const char *cn) {

    return ascii_equal_nocase(cn, OV_KEY_ADMIN) ||
           ascii_equal_nocase(cn, OV_KEY_DATA);
}

/*----------------------------------------------------------------------------*/

/* An id of LDAP which is no UTF-8 is none: a file with it is no JSON, and the
 * whole DB could not be loaded any more */
static bool id_is_utf8(const char *id) {

    return id && ov_utf8_validate_sequence((const uint8_t *)id, strlen(id));
}

/*----------------------------------------------------------------------------*/

/* A copy of the name of somebody, each byte which is no UTF-8 is a '?' */
static char *name_to_utf8(const char *name) {

    char *out = strdup(name);
    if (!out)
        return NULL;

    uint8_t *next = (uint8_t *)out;
    size_t open = strlen(out);

    while (0 < open) {

        uint8_t *end = ov_utf8_last_valid(next, open, false);
        open -= (size_t)(end - next);
        next = end;

        if (0 == open)
            break;

        *next = '?';
        next++;
        open--;
    }

    return out;
}

/*----------------------------------------------------------------------------*/

static bool users_add_entry(ov_value *users, const char *uid,
                            const char *name) {

    ov_value *user = NULL;

    if (!users || !uid || !uid[0])
        goto error;

    user = ov_value_object();
    if (!user)
        goto error;

    ov_value *str = ov_value_string(uid);
    if (!str || !ov_value_object_set(user, OV_KEY_ID, str)) {
        ov_value_free(str);
        goto error;
    }

    if (name) {

        char *utf8 = name_to_utf8(name);
        if (!utf8)
            goto error;

        if (0 != strcmp(utf8, name))
            ov_log_warning("LDAP: the name of user %s is no UTF-8, stored as "
                           "%s",
                           ov_string_sanitize(uid), utf8);

        str = ov_value_string(utf8);
        free(utf8);

        if (!str || !ov_value_object_set(user, OV_KEY_NAME, str)) {
            ov_value_free(str);
            goto error;
        }
    }

    if (!ov_value_object_set(users, uid, user))
        goto error;

    return true;
error:
    ov_value_free(user);
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_value *fetch_users_bound(LDAP *ld, const char *base,
                                   uint64_t timeout_usec,
                                   ov_ldap_import_id_filter valid_id) {

    ov_value *out = NULL;
    LDAPMessage *res = NULL;
    char *uid = NULL;
    char *cn = NULL;

    if (!ld || !base || !base[0])
        goto error;

    char *attrs[] = {"cn", "uid", NULL};

    res = ldap_search_sync(ld, base, "(objectClass=posixAccount)", attrs,
                           timeout_usec);
    if (!res)
        goto error;

    if (0 >= ldap_count_entries(ld, res)) {
        ov_log_error("LDAP: no users found at %s", base);
        goto error;
    }

    out = ov_value_object();
    if (!out)
        goto error;

    for (LDAPMessage *entry = ldap_first_entry(ld, res); entry;
         entry = ldap_next_entry(ld, entry)) {

        uid = entry_first_value(ld, entry, "uid");
        cn = entry_first_value(ld, entry, "cn");

        if (uid && is_reserved_user(uid)) {
            ov_log_warning("LDAP: reserved user id %s ignored",
                           ov_string_sanitize(uid));
        } else if (uid && (!id_is_utf8(uid) || (valid_id && !valid_id(uid)))) {
            ov_log_error("LDAP: user id %s invalid, ignored",
                         ov_string_sanitize(uid));
        } else if (uid && !users_add_entry(out, uid, cn)) {
            goto error;
        }

        uid = ov_data_pointer_free(uid);
        cn = ov_data_pointer_free(cn);
    }

    if (0 == ov_value_object_count(out)) {
        ov_log_error("LDAP: no usable user entries at %s", base);
        goto error;
    }

    ldap_msgfree(res);
    return out;

error:
    free(uid);
    free(cn);
    ov_value_free(out);
    if (res)
        ldap_msgfree(res);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* uid is matched without regard to case in LDAP (caseIgnoreMatch): a member
 * "uid=Alice,..." is the user who was read as "alice". ASCII only, like
 * the DNs are compared in here. A copy of s in lower case. */
static char *ascii_fold_dup(const char *s) {

    char *out = ov_string_dup(s);
    if (!out)
        return NULL;

    for (char *c = out; *c; c++) {
        if ((*c >= 'A') && (*c <= 'Z'))
            *c = (char)(*c - 'A' + 'a');
    }

    return out;
}

static bool known_users_index_add(const char *key, ov_value *value,
                                  void *userdata) {

    UNUSED(value);
    ov_value *index = userdata;
    ov_value *spellings = NULL;
    ov_value *mark = NULL;

    char *folded = ascii_fold_dup(key);
    if (!folded)
        goto error;

    spellings = ov_value_object_get(index, folded);

    if (!spellings) {
        spellings = ov_value_object();
        if (!spellings || !ov_value_object_set(index, folded, spellings)) {
            ov_value_free(spellings);
            goto error;
        }
    }

    mark = ov_value_null();
    if (!mark || !ov_value_object_set(spellings, key, mark))
        goto error;

    free(folded);
    return true;

error:
    ov_value_free(mark);
    free(folded);
    return false;
}

/* The users which were read (keyed by uid), keyed by their uid in lower
 * case: each with the spellings of it (two users can differ in case only).
 * Built once per import - each member was compared with each user. */
static ov_value *known_users_index(const ov_value *known_users) {

    ov_value *index = ov_value_object();

    if (!index ||
        !ov_value_object_for_each(known_users, index, known_users_index_add))
        return ov_value_free(index);

    return index;
}

static bool first_key(const char *key, ov_value *value, void *userdata) {

    UNUSED(value);
    *(const char **)userdata = key;
    return false;
}

/* The uid of the member as the user was read (owned by uid or index),
 * NULL if it is none of the users of the index (known_users_index). The
 * member was looked up as it is spelled in the role: one spelled in
 * another case than the user entry lost the role. A member which differs
 * in case only from two users is none of them: not guessed. */
static const char *known_uid(const ov_value *index, const char *uid) {

    char *folded = ascii_fold_dup(uid);
    if (!folded)
        return NULL;

    ov_value *spellings = ov_value_object_get(index, folded);
    free(folded);

    if (!spellings)
        return NULL;

    if (ov_value_object_get(spellings, uid))
        return uid;

    if (1 != ov_value_object_count(spellings)) {
        ov_log_warning("LDAP: member %s matches more than one user without "
                       "regard to case - ignored",
                       ov_string_sanitize(uid));
        return NULL;
    }

    const char *key = NULL;
    ov_value_object_for_each(spellings, &key, first_key);

    return key;
}

/*----------------------------------------------------------------------------*/

typedef struct {

    const ov_value *index; // of known_users_index
    ov_value *users;       // the members mapped

} map_members;

static bool map_member(const char *key, ov_value *val, void *userdata) {

    UNUSED(val);
    map_members *m = userdata;

    const char *member = known_uid(m->index, key);

    if (!member) {
        ov_log_debug("LDAP: member which is no user ignored");
        return true;
    }

    ov_value *null_val = ov_value_null();
    if (!null_val || !ov_value_object_set(m->users, member, null_val)) {
        ov_value_free(null_val);
        return false;
    }

    return true;
}

static bool map_members_of_role(const char *key, ov_value *role,
                                void *userdata) {

    UNUSED(key);
    map_members m = {.index = userdata, .users = NULL};

    const ov_value *members = ov_value_object_get(role, OV_KEY_USERS);
    if (!members)
        return true;

    m.users = ov_value_object();

    if (!m.users || !ov_value_object_for_each(members, &m, map_member) ||
        !ov_value_object_set(role, OV_KEY_USERS, m.users)) {
        ov_value_free(m.users);
        return false;
    }

    return true;
}

bool ov_ldap_import_map_members(ov_value *roles, const ov_value *users) {

    if (!ov_value_is_object(roles) || !ov_value_is_object(users))
        return false;

    ov_value *index = known_users_index(users);

    bool ok =
        index && ov_value_object_for_each(roles, index, map_members_of_role);

    ov_value_free(index);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* user_base: the tree of the users, members which are not below it are left
 * out. NULL if the tree of the users is not known: no check then.
 * known_users: the index of the users which were read (known_users_index),
 * members which are none of them are left out. NULL if the users were not
 * read: no check. */
static bool roles_add_entry(ov_value *roles, const char *cn,
                            struct berval **members, const char *user_base,
                            ov_ldap_import_id_filter valid_id,
                            const ov_value *known_users) {

    ov_value *role = NULL;
    ov_value *users = NULL;
    char *uid = NULL;

    if (!roles || !cn || !cn[0])
        goto error;

    role = ov_value_object();
    users = ov_value_object();
    if (!role || !users)
        goto error;

    ov_value *cn_str = ov_value_string(cn);
    if (!cn_str || !ov_value_object_set(role, OV_KEY_ID, cn_str)) {
        ov_value_free(cn_str);
        goto error;
    }

    for (size_t i = 0; members && members[i]; ++i) {

        if (user_base && !dn_is_below(members[i]->bv_val, members[i]->bv_len,
                                      user_base)) {
            ov_log_debug("LDAP: member of role %s outside of the user tree "
                         "ignored",
                         ov_string_sanitize(cn));
            continue;
        }

        uid = ov_ldap_import_member_uid(members[i]->bv_val, members[i]->bv_len);
        if (!uid)
            continue;

        // the member is stored as the user is spelled, if the users are known
        const char *member = known_users ? known_uid(known_users, uid) : uid;

        if (!member) {
            ov_log_debug("LDAP: member of role %s which is no user ignored",
                         ov_string_sanitize(cn));
            uid = ov_data_pointer_free(uid);
            continue;
        }

        if (id_is_utf8(member) && (!valid_id || valid_id(member))) {
            ov_value *null_val = ov_value_null();
            if (!null_val || !ov_value_object_set(users, member, null_val)) {
                ov_value_free(null_val);
                goto error;
            }
        }

        uid = ov_data_pointer_free(uid);
    }

    if (!ov_value_object_set(role, OV_KEY_USERS, users))
        goto error;
    users = NULL;

    if (!ov_value_object_set(roles, cn, role))
        goto error;

    return true;
error:
    free(uid);
    ov_value_free(users);
    ov_value_free(role);
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_value *fetch_roles_bound(LDAP *ld, const char *base,
                                   const char *filter_spec,
                                   const char *user_base,
                                   uint64_t timeout_usec,
                                   ov_ldap_import_id_filter valid_id,
                                   const ov_value *known_users) {

    ov_value *out = NULL;
    LDAPMessage *res = NULL;
    char *cn = NULL;
    char filter[1088] = {0};

    if (!ld || !base || !base[0])
        goto error;

    if (!ov_ldap_import_build_role_filter(filter_spec, filter,
                                          sizeof(filter))) {
        ov_log_error("LDAP: invalid role filter");
        goto error;
    }

    char *attrs[] = {"cn", "member", NULL};

    res = ldap_search_sync(ld, base, filter, attrs, timeout_usec);
    if (!res)
        goto error;

    if (0 >= ldap_count_entries(ld, res)) {
        ov_log_error("LDAP: no roles found at %s", base);
        goto error;
    }

    out = ov_value_object();
    if (!out)
        goto error;

    for (LDAPMessage *entry = ldap_first_entry(ld, res); entry;
         entry = ldap_next_entry(ld, entry)) {

        cn = entry_first_value(ld, entry, "cn");
        if (!cn)
            continue;

        if (is_reserved_role(cn) || !id_is_utf8(cn) ||
            (valid_id && !valid_id(cn))) {
            ov_log_error("LDAP: role %s ignored", ov_string_sanitize(cn));
            cn = ov_data_pointer_free(cn);
            continue;
        }

        struct berval **members = ldap_get_values_len(ld, entry, "member");
        bool ok = roles_add_entry(out, cn, members, user_base, valid_id,
                                  known_users);
        if (members)
            ldap_value_free_len(members);

        if (!ok)
            goto error;

        cn = ov_data_pointer_free(cn);
    }

    if (0 == ov_value_object_count(out)) {
        ov_log_error("LDAP: no usable role entries at %s", base);
        goto error;
    }

    ldap_msgfree(res);
    return out;

error:
    free(cn);
    ov_value_free(out);
    if (res)
        ldap_msgfree(res);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_ldap_import_fetch_users(const ov_ldap_config *config,
                                     uint64_t timeout_usec,
                                     ov_ldap_import_id_filter valid_id) {

    if (!config || !memchr(config->user_dn_tree, 0, sizeof(config->user_dn_tree)) ||
        !config->user_dn_tree[0])
        return NULL;

    LDAP *ld = bind_with_timeout(config, timeout_usec);
    if (!ld)
        return NULL;

    ov_value *users =
        fetch_users_bound(ld, config->user_dn_tree, timeout_usec, valid_id);

    ov_ldap_import_unbind(ld);
    return users;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_ldap_import_fetch_roles(const ov_ldap_config *config,
                                     uint64_t timeout_usec,
                                     ov_ldap_import_id_filter valid_id) {

    if (!config || !memchr(config->role_dn_tree, 0, sizeof(config->role_dn_tree)) ||
        !config->role_dn_tree[0] ||
        !memchr(config->filter, 0, sizeof(config->filter)) ||
        !memchr(config->user_dn_tree, 0, sizeof(config->user_dn_tree)))
        return NULL;

    LDAP *ld = bind_with_timeout(config, timeout_usec);
    if (!ld)
        return NULL;

    /* The role import tool has no tree of users in its config: without one
     * the members cannot be checked. */
    const char *user_base =
        config->user_dn_tree[0] ? config->user_dn_tree : NULL;

    ov_value *roles =
        fetch_roles_bound(ld, config->role_dn_tree, config->filter, user_base,
                          timeout_usec, valid_id, NULL);

    ov_ldap_import_unbind(ld);
    return roles;
}

/*----------------------------------------------------------------------------*/

bool ov_ldap_import_fetch(const ov_ldap_config *config, uint64_t timeout_usec,
                          ov_ldap_import_id_filter valid_id,
                          ov_value **users_out, ov_value **roles_out) {

    if (!config || !users_out ||
        !memchr(config->user_dn_tree, 0, sizeof(config->user_dn_tree)) ||
        !memchr(config->role_dn_tree, 0, sizeof(config->role_dn_tree)) ||
        !memchr(config->filter, 0, sizeof(config->filter)))
        return false;

    *users_out = NULL;
    if (roles_out)
        *roles_out = NULL;

    LDAP *ld = bind_with_timeout(config, timeout_usec);
    if (!ld)
        return false;

    ov_value *users =
        fetch_users_bound(ld, config->user_dn_tree, timeout_usec, valid_id);
    if (!users) {
        ov_ldap_import_unbind(ld);
        return false;
    }

    ov_value *roles = NULL;
    if (config->roles && roles_out) {
        /* The users were just read: a member which is none of them is
         * left out, a role names nobody the import does not know. */
        ov_value *index = known_users_index(users);

        roles = index ? fetch_roles_bound(ld, config->role_dn_tree,
                                          config->filter, config->user_dn_tree,
                                          timeout_usec, valid_id, index)
                      : NULL;

        index = ov_value_free(index);

        if (!roles) {
            ov_value_free(users);
            ov_ldap_import_unbind(ld);
            return false;
        }
    }

    ov_ldap_import_unbind(ld);
    *users_out = users;
    if (roles_out)
        *roles_out = roles;
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      DOMAIN MERGE
 *
 *      ------------------------------------------------------------------------
 */

static bool is_from_ldap(const ov_value *entity) {

    return ov_value_is_true(ov_value_object_get(entity, OV_KEY_LDAP));
}

static ov_value *object_get_or_create(ov_value *obj, const char *key) {

    ov_value *val = ov_value_object_get(obj, key);
    if (val)
        return ov_value_is_object(val) ? val : NULL;

    val = ov_value_object();
    if (!val || !ov_value_object_set(obj, key, val))
        return ov_value_free(val);

    return val;
}

typedef struct ldap_merge {

    ov_value *active;
    const ov_value *ldap;
    ov_value *outdated;
    bool drop_unflagged;
    bool protect_data;
    size_t added;

} ldap_merge;

static bool add_new_user_cb(const char *key, ov_value *val, void *data) {

    // of LDAP: in any case
    if (!key || is_reserved_user(key))
        return true;

    ldap_merge *m = data;
    ov_value *copy = NULL;

    if (ov_value_object_get(m->active, key))
        return true;

    if (!ov_value_copy((void **)&copy, val))
        goto error;

    ov_value *flag = ov_value_true();
    if (!flag || !ov_value_object_set(copy, OV_KEY_LDAP, flag)) {
        ov_value_free(flag);
        goto error;
    }

    if (!ov_value_object_set(m->active, key, copy))
        goto error;

    m->added++;
    return true;
error:
    ov_value_free(copy);
    return false;
}

static bool find_outdated_cb(const char *key, ov_value *val, void *data) {

    if (!key || (0 == strcmp(key, OV_KEY_ADMIN)))
        return true;

    ldap_merge *m = data;

    if (!m->drop_unflagged && !is_from_ldap(ov_value_cast(val)))
        return true;

    if (0 == ov_string_compare(key, OV_KEY_ADMIN))
        return true;

    if (m->protect_data && (0 == ov_string_compare(key, OV_KEY_DATA)))
        return true;

    if (ov_value_object_get(m->ldap, key))
        return true;

    ov_value *str = ov_value_string(key);
    if (!str || !ov_value_array_push(m->outdated, str)) {
        ov_value_free(str);
        return false;
    }
    return true;
}

static bool drop_outdated_cb(size_t index, ov_value *item, void *data) {

    UNUSED(index);
    ldap_merge *m = data;
    const char *id = ov_value_get_string(item);
    if (id) {
        ov_log_debug("LDAP: dropping %s", id);
        ov_value_object_del(m->active, id);
    }
    return true;
}

bool ov_ldap_import_merge_users(ov_value *domain, const ov_value *ldap_users,
                                bool drop_unflagged) {

    if (!domain || !ldap_users)
        return false;

    ldap_merge m = {
        .active = object_get_or_create(domain, OV_KEY_USERS),
        .ldap = ldap_users,
        .outdated = ov_value_array(),
        .drop_unflagged = drop_unflagged,
        .protect_data = false,
    };

    bool ok = m.active && m.outdated &&
              ov_value_object_for_each(ldap_users, &m, add_new_user_cb) &&
              ov_value_object_for_each(m.active, &m, find_outdated_cb) &&
              ov_value_array_for_each(m.outdated, &m, drop_outdated_cb);

    if (ok)
        ov_log_debug("LDAP users added %zu removed %zu", m.added,
                     ov_value_array_count(m.outdated));

    ov_value_free(m.outdated);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool add_member_cb(const char *key, ov_value *val, void *data) {

    UNUSED(val);
    if (!key)
        return true;

    ov_value *users = ov_value_cast(data);
    if (ov_value_object_get(users, key))
        return true;

    ov_value *null_val = ov_value_null();
    if (!null_val || !ov_value_object_set(users, key, null_val)) {
        ov_value_free(null_val);
        return false;
    }
    return true;
}

static bool add_or_update_role_cb(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    // of LDAP: in any case
    if (is_reserved_role(key))
        return true;

    ldap_merge *m = data;
    ov_value *ldap_role = ov_value_cast(val);
    ov_value *ldap_users = ov_value_object_get(ldap_role, OV_KEY_USERS);
    ov_value *copy = NULL;

    ov_value *active = ov_value_object_get(m->active, key);
    if (active) {

        if (is_from_ldap(active)) {

            if (ldap_users && ov_value_is_object(ldap_users)) {
                if (!ov_value_copy((void **)&copy, ldap_users))
                    goto error;
            } else {
                copy = ov_value_object();
            }

            if (!copy || !ov_value_object_set(active, OV_KEY_USERS, copy))
                goto error;

            return true;
        }

        if (!ldap_users || !ov_value_is_object(ldap_users))
            return true;

        ov_value *users = object_get_or_create(active, OV_KEY_USERS);
        if (!users)
            goto error;

        return ov_value_object_for_each(ldap_users, users, add_member_cb);
    }

    if (!ov_value_copy((void **)&copy, ldap_role))
        goto error;

    ov_value *flag = ov_value_true();
    if (!flag || !ov_value_object_set(copy, OV_KEY_LDAP, flag)) {
        ov_value_free(flag);
        goto error;
    }

    if (!ov_value_object_set(m->active, key, copy))
        goto error;

    m->added++;
    return true;
error:
    ov_value_free(copy);
    return false;
}

bool ov_ldap_import_merge_roles(ov_value *domain, const ov_value *ldap_roles,
                                bool drop_unflagged) {

    if (!domain || !ldap_roles)
        return false;

    ldap_merge m = {
        .active = object_get_or_create(domain, OV_KEY_ROLES),
        .ldap = ldap_roles,
        .outdated = ov_value_array(),
        .drop_unflagged = drop_unflagged,
        .protect_data = true,
    };

    bool ok = m.active && m.outdated &&
              ov_value_object_for_each(ldap_roles, &m, add_or_update_role_cb) &&
              ov_value_object_for_each(m.active, &m, find_outdated_cb) &&
              ov_value_array_for_each(m.outdated, &m, drop_outdated_cb);

    if (ok)
        ov_log_debug("LDAP roles added %zu removed %zu", m.added,
                     ov_value_array_count(m.outdated));

    ov_value_free(m.outdated);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool parent_dir_of(const char *path, char *dir, size_t size) {

    if (!path || !dir || (0 == size))
        return false;

    size_t len = strlen(path);
    if (len >= size)
        return false;

    memcpy(dir, path, len + 1);

    char *slash = strrchr(dir, '/');
    if (!slash) {
        if (size < 2)
            return false;
        memcpy(dir, ".", 2);
    } else {
        slash[(slash == dir) ? 1 : 0] = 0;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool cleanse_value_cb(const char *key, ov_value *val, void *userdata);
static bool cleanse_array_cb(size_t index, ov_value *item, void *userdata);

static void cleanse_value_recursive(ov_value *v) {

    if (!v)
        return;

    const char *s = ov_value_get_string(v);
    if (s) {
        ov_arch_explicit_bzero((void *)s, strlen(s));
        return;
    }

    if (ov_value_is_object(v)) {
        ov_value_object_for_each(v, NULL, cleanse_value_cb);
    } else if (ov_value_is_array(v)) {
        ov_value_array_for_each(v, NULL, cleanse_array_cb);
    }
}

static bool cleanse_value_cb(const char *key, ov_value *val, void *userdata) {
    UNUSED(key);
    UNUSED(userdata);
    cleanse_value_recursive(val);
    return true;
}

static bool cleanse_array_cb(size_t index, ov_value *item, void *userdata) {
    UNUSED(index);
    UNUSED(userdata);
    cleanse_value_recursive(item);
    return true;
}

static bool cleanse_user_secrets_cb(const char *key, ov_value *val,
                                    void *userdata) {
    UNUSED(key);
    UNUSED(userdata);
    if (!ov_value_is_object(val))
        return true;
    cleanse_value_recursive(ov_value_object_get(val, OV_KEY_PASSWORD));
    return true;
}

static void cleanse_domain_secrets(ov_value *domain) {
    if (!domain)
        return;
    ov_value *users = ov_value_object_get(domain, OV_KEY_USERS);
    if (ov_value_is_object(users))
        ov_value_object_for_each(users, NULL, cleanse_user_secrets_cb);
}

/*----------------------------------------------------------------------------*/

/* The file is read by ov_cc: if root imports, the new one belongs to whoever
 * the former one did, or the directory if there was none */
static bool keep_owner(int fd, const char *path) {

    struct stat st = {0};

    if (0 == lstat(path, &st)) {
        if (!S_ISREG(st.st_mode))
            return false;
    } else {

        char dir[PATH_MAX] = {0};

        if ((ENOENT != errno) || !parent_dir_of(path, dir, sizeof(dir)))
            return false;

        if (0 != geteuid())
            return true;

        if (0 != stat(dir, &st))
            return false;
    }

    if ((0 != geteuid()) && (geteuid() == st.st_uid))
        return true;

    if (0 == fchown(fd, st.st_uid, st.st_gid))
        return true;

    ov_log_error("%s belongs to somebody else, who could not read it any "
                 "more - not written",
                 path);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ldap_import_write_domain_file(const char *path, const char *domain_id,
                                      const ov_value *ldap_users,
                                      const ov_value *ldap_roles) {

    ov_value *current = NULL;
    ov_value *id_val = NULL;

    if (!path || !path[0] || !domain_id || !domain_id[0] ||
        (!ldap_users && !ldap_roles))
        goto error;

    char dir[PATH_MAX] = {0};
    if (!parent_dir_of(path, dir, sizeof(dir)))
        goto error;

    struct stat existing_st = {0};
    bool existing_present = false;
    if (0 == lstat(path, &existing_st)) {
        if (!S_ISREG(existing_st.st_mode)) {
            ov_log_error("%s is not a regular file - not overwritten", path);
            goto error;
        }
        existing_present = true;
    } else if (ENOENT != errno) {
        goto error;
    }

    /* Written by the DB, which reads it with these limits: with the ones for
     * the input of others a big domain was not imported any more */
    ov_value_config limits = ov_value_config_default();
    limits.limits.max_depth = OV_VALUE_MAX_DEPTH_LIMIT;
    limits.limits.max_nodes = DOMAIN_FILE_MAX_BYTES;
    limits.limits.max_string_length = DOMAIN_FILE_MAX_BYTES;
    limits.limits.max_input_size = DOMAIN_FILE_MAX_BYTES;

    if (existing_present) {
        int rfd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (rfd < 0)
            goto error;
        struct stat rfd_st = {0};
        bool reg_ok = (0 == fstat(rfd, &rfd_st)) && S_ISREG(rfd_st.st_mode);
        close(rfd);
        if (!reg_ok) {
            ov_log_error("%s is not a regular file - not overwritten", path);
            goto error;
        }
        current = ov_value_json_read_file(path, limits, NULL);
    }

    if (!current) {

        /* Never overwrite an existing unreadable or malformed file. */
        if (existing_present || (0 == lstat(path, &existing_st))) {
            ov_log_error("%s exists, but could not be read as JSON - not "
                         "overwritten",
                         path);
            goto error;
        }

        current = ov_value_object();
        id_val = ov_value_string(domain_id);
        if (!current || !id_val ||
            !ov_value_object_set(current, OV_KEY_ID, id_val))
            goto error;
        id_val = NULL;

    } else {

        const char *file_domain =
            ov_value_get_string(ov_value_pointer_get(current, "/" OV_KEY_ID));

        if (!file_domain || (0 != strcmp(file_domain, domain_id))) {
            ov_log_error("LDAP file %s belongs to domain %s, expected %s", path,
                         file_domain ? file_domain : "(none)", domain_id);
            goto error;
        }
    }

    if (ldap_users && !ov_ldap_import_merge_users(current, ldap_users, true))
        goto error;

    if (ldap_roles && !ov_ldap_import_merge_roles(current, ldap_roles, true))
        goto error;

    /* Write atomically via a 0600 temporary file + fsync + rename + dir sync
     * so crashes never corrupt domain JSON and preserved local password hashes
     * stay private (and wipe serialized JSON and in-memory hashes from heap). */
    char *json_str = ov_value_json_encode(current);
    if (!json_str)
        goto error;

    size_t json_len = strlen(json_str);
    char tmp_path[PATH_MAX] = {0};
    int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.XXXXXX", path);
    if ((tn < 0) || ((size_t)tn >= sizeof(tmp_path))) {
        ov_arch_explicit_bzero(json_str, json_len);
        free(json_str);
        goto error;
    }

    int fd = mkstemp(tmp_path);
    if (fd < 0) {
        ov_arch_explicit_bzero(json_str, json_len);
        free(json_str);
        goto error;
    }

    struct stat tmp_st = {0};
    bool write_ok = (0 == fstat(fd, &tmp_st)) && S_ISREG(tmp_st.st_mode) &&
                    (0 == fchmod(fd, S_IRUSR | S_IWUSR)) &&
                    keep_owner(fd, path);
    size_t off = 0;
    while (write_ok && (off < json_len)) {
        ssize_t w = write(fd, json_str + off, json_len - off);
        if (w > 0) {
            off += (size_t)w;
        } else if ((w < 0) && (EINTR == errno)) {
            continue;
        } else {
            write_ok = false;
        }
    }

    if (write_ok && (0 != fsync(fd)))
        write_ok = false;

    if (0 != close(fd))
        write_ok = false;

    ov_arch_explicit_bzero(json_str, json_len);
    free(json_str);

    if (!write_ok || (0 != rename(tmp_path, path))) {
        unlink(tmp_path);
        goto error;
    }

    (void)ov_dir_sync(dir);

    cleanse_domain_secrets(current);
    ov_value_free(current);
    return true;

error:
    ov_value_free(id_val);
    cleanse_domain_secrets(current);
    ov_value_free(current);
    return false;
}

/*----------------------------------------------------------------------------*/

void ov_ldap_import_free_secret(char *secret) {

    if (secret) {
        ov_arch_explicit_bzero(secret, strlen(secret));
        free(secret);
    }
}

/*----------------------------------------------------------------------------*/

#define IMPL_SECRET_MAX_BYTES 4096

char *ov_ldap_import_read_secret(FILE *in) {

    if (!in)
        return NULL;

    char buf[IMPL_SECRET_MAX_BYTES + 1] = {0};
    size_t len = 0;
    bool ok = true;

    struct termios old = {0};
    bool terminal = isatty(fileno(in)) && (0 == tcgetattr(fileno(in), &old));

    if (terminal) {
        struct termios silent = old;
        silent.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(fileno(in), TCSAFLUSH, &silent);
        fprintf(stderr, "ldap password: ");
    }

    int ch = EOF;
    while (EOF != (ch = fgetc(in))) {
        if ('\n' == ch)
            break;
        if (0 == ch) {
            ok = false;
            break;
        }
        if (len >= IMPL_SECRET_MAX_BYTES) {
            ok = false;
            break;
        }
        buf[len++] = (char)ch;
    }

    if (terminal) {
        tcsetattr(fileno(in), TCSAFLUSH, &old);
        fprintf(stderr, "\n");
    }

    if (!ok || ferror(in))
        goto error;

    while ((len > 0) && (('\n' == buf[len - 1]) || ('\r' == buf[len - 1]))) {
        buf[--len] = 0;
    }

    if (0 == len)
        goto error;

    char *out = malloc(len + 1);
    if (!out)
        goto error;

    memcpy(out, buf, len);
    out[len] = 0;

    ov_arch_explicit_bzero(buf, sizeof(buf));
    return out;

error:
    ov_arch_explicit_bzero(buf, sizeof(buf));
    return NULL;
}

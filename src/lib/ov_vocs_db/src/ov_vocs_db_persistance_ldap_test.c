/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_vocs_db_persistance_ldap_test.c
        @author         Markus

        @date           2022-07-26

        Unit tests for ov_vocs_db_persistance_ldap.c.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_persistance_ldap.c"
#include "ov_vocs_db_persistance_test_helper.h"
#include <ov_base/ov_time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

/*
 *      ------------------------------------------------------------------------
 *
 *      LDAP STUBS
 *
 *      The functions of libldap used by this file and by ov_ldap_connect are
 *      replaced by a fake directory: no LDAP server is needed, the URL and
 *      the use of StartTLS are recorded.
 *
 *      ------------------------------------------------------------------------
 */

struct fake_entry {

    const char *cn;
    const char *uid;
    const char *members[5];
};

static struct {

    int handle;

    struct fake_entry entries[8];
    size_t count;

    char url[512];
    char bind_dn[512];
    int bind_result;

    atomic_int inits;
    atomic_int unbinds;
    atomic_int start_tls;
    atomic_int binds;
    atomic_int alive; // messages and value arrays not freed

} fake;

static void fake_reset(void) {

    memset(fake.entries, 0, sizeof(fake.entries));
    fake.count = 0;
    fake.url[0] = 0;
    fake.bind_dn[0] = 0;
    fake.bind_result = LDAP_SUCCESS;
    atomic_store(&fake.inits, 0);
    atomic_store(&fake.unbinds, 0);
    atomic_store(&fake.start_tls, 0);
    atomic_store(&fake.binds, 0);
    atomic_store(&fake.alive, 0);
}

/* The stubs replace the functions of libldap for ov_ldap: visible outside
 * of this program, though it is built with -fvisibility=hidden */
#pragma GCC visibility push(default)

int ldap_initialize(LDAP **ldp, LDAP_CONST char *url) {
    snprintf(fake.url, sizeof(fake.url), "%s", url);
    atomic_fetch_add(&fake.inits, 1);
    *ldp = (LDAP *)&fake.handle;
    return LDAP_SUCCESS;
}

int ldap_set_option(LDAP *ld, int option, LDAP_CONST void *invalue) {
    UNUSED(ld);
    UNUSED(option);
    UNUSED(invalue);
    return LDAP_OPT_SUCCESS;
}

int ldap_start_tls_s(LDAP *ld, LDAPControl **s, LDAPControl **c) {
    UNUSED(ld);
    UNUSED(s);
    UNUSED(c);
    atomic_fetch_add(&fake.start_tls, 1);
    return LDAP_SUCCESS;
}

char *ldap_err2string(int err) {
    UNUSED(err);
    return "stub";
}

int ldap_unbind_ext_s(LDAP *ld, LDAPControl **s, LDAPControl **c) {
    UNUSED(ld);
    UNUSED(s);
    UNUSED(c);
    atomic_fetch_add(&fake.unbinds, 1);
    return LDAP_SUCCESS;
}

int ldap_sasl_bind_s(LDAP *ld, LDAP_CONST char *dn, LDAP_CONST char *mechanism,
                     struct berval *cred, LDAPControl **s, LDAPControl **c,
                     struct berval **servercredp) {
    UNUSED(ld);
    UNUSED(mechanism);
    UNUSED(cred);
    UNUSED(s);
    UNUSED(c);
    UNUSED(servercredp);
    atomic_fetch_add(&fake.binds, 1);
    snprintf(fake.bind_dn, sizeof(fake.bind_dn), "%s", dn ? dn : "");
    return fake.bind_result;
}

/* A search (ldap_search_ext) is read message by message (ldap_result):
 * one for each entry, then the result */

struct fake_msg {

    int type;
    struct fake_entry *entry;
};

static size_t fake_cursor = 0;

int ldap_search_ext(LDAP *ld, LDAP_CONST char *base, int scope,
                    LDAP_CONST char *filter, char **attrs, int attrsonly,
                    LDAPControl **s, LDAPControl **c, struct timeval *timeout,
                    int sizelimit, int *msgidp) {
    UNUSED(ld);
    UNUSED(base);
    UNUSED(scope);
    UNUSED(filter);
    UNUSED(attrs);
    UNUSED(attrsonly);
    UNUSED(s);
    UNUSED(c);
    UNUSED(timeout);
    UNUSED(sizelimit);
    fake_cursor = 0;
    *msgidp = 1;
    return LDAP_SUCCESS;
}

int ldap_result(LDAP *ld, int msgid, int all, struct timeval *timeout,
                LDAPMessage **result) {
    UNUSED(ld);
    UNUSED(msgid);
    UNUSED(all);
    UNUSED(timeout);

    struct fake_msg *msg = calloc(1, sizeof(struct fake_msg));
    if (!msg) return -1;
    atomic_fetch_add(&fake.alive, 1);

    if (fake_cursor < fake.count) {
        msg->type = LDAP_RES_SEARCH_ENTRY;
        msg->entry = &fake.entries[fake_cursor++];
    } else {
        msg->type = LDAP_RES_SEARCH_RESULT;
    }

    *result = (LDAPMessage *)msg;
    return msg->type;
}

int ldap_msgfree(LDAPMessage *lm) {
    if (lm) {
        free(lm);
        atomic_fetch_sub(&fake.alive, 1);
    }
    return LDAP_RES_SEARCH_RESULT;
}

int ldap_parse_result(LDAP *ld, LDAPMessage *res, int *errcodep,
                      char **matcheddnp, char **diagmsgp, char ***referralsp,
                      LDAPControl ***serverctrls, int freeit) {
    UNUSED(ld);
    UNUSED(matcheddnp);
    UNUSED(diagmsgp);
    UNUSED(referralsp);
    UNUSED(serverctrls);
    if (errcodep) *errcodep = LDAP_SUCCESS;
    if (freeit) ldap_msgfree(res);
    return LDAP_SUCCESS;
}

int ldap_abandon_ext(LDAP *ld, int msgid, LDAPControl **s, LDAPControl **c) {
    UNUSED(ld);
    UNUSED(msgid);
    UNUSED(s);
    UNUSED(c);
    return LDAP_SUCCESS;
}

LDAPMessage *ldap_first_entry(LDAP *ld, LDAPMessage *chain) {
    UNUSED(ld);
    struct fake_msg *msg = (struct fake_msg *)chain;
    return msg ? (LDAPMessage *)msg->entry : NULL;
}

static struct berval **fake_values(const char **values, size_t count) {

    size_t n = 0;
    for (size_t i = 0; i < count; i++) {
        if (values[i])
            n++;
    }

    if (0 == n)
        return NULL;

    struct berval **vals = calloc(n + 1, sizeof(struct berval *));
    size_t k = 0;
    for (size_t i = 0; i < count; i++) {
        if (!values[i])
            continue;
        vals[k] = calloc(1, sizeof(struct berval));
        vals[k]->bv_len = strlen(values[i]);
        /* not terminated by zero, as a berval need not be */
        vals[k]->bv_val = malloc(vals[k]->bv_len + 1);
        memcpy(vals[k]->bv_val, values[i], vals[k]->bv_len);
        vals[k]->bv_val[vals[k]->bv_len] = 'X';
        k++;
    }

    atomic_fetch_add(&fake.alive, 1);
    return vals;
}

struct berval **ldap_get_values_len(LDAP *ld, LDAPMessage *entry,
                                    LDAP_CONST char *target) {
    UNUSED(ld);
    struct fake_entry *e = (struct fake_entry *)entry;

    if (0 == strcmp(target, "cn"))
        return fake_values(&e->cn, 1);

    if (0 == strcmp(target, "uid"))
        return fake_values(&e->uid, 1);

    if (0 == strcmp(target, "member"))
        return fake_values(e->members, 5);

    return NULL;
}

void ldap_value_free_len(struct berval **vals) {

    if (!vals)
        return;

    for (size_t i = 0; vals[i]; i++) {
        free(vals[i]->bv_val);
        free(vals[i]);
    }

    free(vals);
    atomic_fetch_sub(&fake.alive, 1);
}

#pragma GCC visibility pop

#if defined(__APPLE__)

/* A library of macOS is bound to the functions of the library it was linked
 * with: ov_ldap_connect and ov_ldap_import have to be part of this file to
 * use the stubs. */
// (both files have a static function of this name)
#define wipe ldap_wipe
#include "../../ov_ldap/src/ov_ldap.c"
#undef wipe
#include "../../ov_ldap/src/ov_ldap_import.c"

#endif

static bool member_to_uid_compat(const char *value, size_t len, char *out,
                                 size_t size) {
    if (!value || !out || (0 == size))
        return false;
    char *uid = ov_ldap_import_member_uid(value, len);
    if (!uid)
        return false;
    size_t n = strlen(uid);
    if (n >= size) {
        free(uid);
        return false;
    }
    memcpy(out, uid, n + 1);
    free(uid);
    return true;
}

static bool test_add_user(ov_value *users, const char *uid, const char *name) {

    ov_value *u = ov_value_object();
    if (!u || !ov_value_object_set(u, OV_KEY_ID, ov_value_string(uid))) {
        ov_value_free(u);
        return false;
    }
    if (name && !ov_value_object_set(u, OV_KEY_NAME, ov_value_string(name))) {
        ov_value_free(u);
        return false;
    }
    if (!ov_value_object_set(users, uid, u)) {
        ov_value_free(u);
        return false;
    }
    return true;
}

static bool test_add_role(ov_value *roles, const char *cn,
                          struct berval **members) {

    ov_value *role = ov_value_object();
    ov_value *users = ov_value_object();
    if (!role || !users ||
        !ov_value_object_set(role, OV_KEY_ID, ov_value_string(cn))) {
        ov_value_free(users);
        ov_value_free(role);
        return false;
    }
    for (size_t i = 0; members && members[i]; ++i) {
        char *uid =
            ov_ldap_import_member_uid(members[i]->bv_val, members[i]->bv_len);
        if (uid) {
            ov_value_object_set(users, uid, ov_value_null());
            free(uid);
        }
    }
    if (!ov_value_object_set(role, OV_KEY_USERS, users)) {
        ov_value_free(users);
        ov_value_free(role);
        return false;
    }
    if (!ov_value_object_set(roles, cn, role)) {
        ov_value_free(role);
        return false;
    }
    return true;
}

int test_member_to_uid(void) {

    char out[100] = {0};

    testrun(member_to_uid_compat("uid=jdoe,ou=people,dc=x", 23, out,
                                 sizeof(out)));
    testrun(0 == strcmp(out, "jdoe"));

    testrun(member_to_uid_compat("uid=jdoe", 8, out, sizeof(out)));
    testrun(0 == strcmp(out, "jdoe"));

    /* not terminated by zero, only len counts */
    testrun(member_to_uid_compat("uid=abc,dc=x", 7, out, sizeof(out)));
    testrun(0 == strcmp(out, "abc"));

    /* the cn of a DN is no uid: users are keyed by their uid */
    testrun(!member_to_uid_compat("cn=abc,dc=x", 11, out, sizeof(out)));

    /* a member without '=' was a crash */
    testrun(!member_to_uid_compat("no equal sign here", 18, out, sizeof(out)));
    testrun(!member_to_uid_compat("", 0, out, sizeof(out)));
    testrun(!member_to_uid_compat("uid=", 4, out, sizeof(out)));
    testrun(!member_to_uid_compat("uid=,ou=x", 9, out, sizeof(out)));
    testrun(!member_to_uid_compat(NULL, 0, out, sizeof(out)));
    testrun(!member_to_uid_compat("uid=toolong", 11, out, 4));

    return testrun_log_success();
}

/* The time a fetch may take, which no test waits for: 1 ms was too short on a
 * machine under load */
#define FETCH_USEC (10 * 1000 * 1000)

/*----------------------------------------------------------------------------*/

int test_ldap_bind_config(void) {

    fake_reset();

    ov_ldap_config config = {0};
    strcpy(config.host, "ldap.example.org");
    strcpy(config.user, "cn=admin,dc=example,dc=org");

    /* no password is an anonymous bind, refused without connecting */
    testrun(!ov_ldap_import_bind(&config));
    testrun(!ov_ldap_import_bind(NULL));

    config.user[0] = 0;
    strcpy(config.pass, "secret");
    testrun(!ov_ldap_import_bind(&config));

    testrun(0 == atomic_load(&fake.inits));

    strcpy(config.user, "cn=admin,dc=example,dc=org");

    /* StartTLS is the default */
    LDAP *ld = ov_ldap_import_bind(&config);
    testrun(ld);
    testrun(0 == strncmp(fake.url, "ldap://ldap.example.org", 23));
    testrun(1 == atomic_load(&fake.start_tls));
    testrun(0 == strcmp(fake.bind_dn, "cn=admin,dc=example,dc=org"));
    ov_ldap_import_unbind(ld);

    /* LDAPS */
    fake_reset();
    config.tls.mode = OV_LDAP_TLS_LDAPS;
    ld = ov_ldap_import_bind(&config);
    testrun(ld);
    testrun(0 == strncmp(fake.url, "ldaps://ldap.example.org", 24));
    testrun(0 == atomic_load(&fake.start_tls));
    ov_ldap_import_unbind(ld);

    /* without TLS only if configured explicitly */
    fake_reset();
    config.tls.mode = OV_LDAP_TLS_NONE;
    ld = ov_ldap_import_bind(&config);
    testrun(ld);
    testrun(0 == strncmp(fake.url, "ldap://ldap.example.org", 23));
    testrun(0 == atomic_load(&fake.start_tls));
    ov_ldap_import_unbind(ld);

    /* bind refused: the handle is released */
    fake_reset();
    config.tls.mode = OV_LDAP_TLS_START;
    fake.bind_result = LDAP_INVALID_CREDENTIALS;
    testrun(!ov_ldap_import_bind(&config));
    testrun(1 == atomic_load(&fake.inits));
    testrun(1 == atomic_load(&fake.unbinds));

    fake_reset();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ldap_fetch(void) {

    fake_reset();

    ov_ldap_config config = {0};
    strcpy(config.host, "ldap.example.org");
    strcpy(config.user, "cn=admin,dc=example,dc=org");
    strcpy(config.pass, "secret");
    strcpy(config.user_dn_tree, "ou=people,dc=example,dc=org");
    strcpy(config.role_dn_tree, "ou=groups,dc=example,dc=org");

    /* no entries is an error */
    testrun(!ov_vocs_db_persistance_i_ldap_fetch_users(&config, FETCH_USEC));
    testrun(0 == atomic_load(&fake.alive));
    testrun(atomic_load(&fake.inits) == atomic_load(&fake.unbinds));

    fake.entries[0] = (struct fake_entry){.cn = "Alice", .uid = "alice"};
    fake.entries[1] = (struct fake_entry){.cn = "No Uid"};
    fake.entries[2] = (struct fake_entry){.uid = "bob"};
    fake.count = 3;

    ov_value *users = ov_vocs_db_persistance_i_ldap_fetch_users(&config, FETCH_USEC);
    testrun(users);
    testrun(2 == ov_value_object_count(users));
    testrun(0 == strcmp("Alice",
                        ov_value_get_string(ov_value_pointer_get(users, "/alice/name"))));
    testrun(ov_value_pointer_get(users, "/bob/id"));
    testrun(!ov_value_pointer_get(users, "/bob/name"));
    users = ov_value_free(users);

    /* StartTLS for both connections */
    testrun(2 == atomic_load(&fake.start_tls));
    testrun(0 == atomic_load(&fake.alive));
    testrun(atomic_load(&fake.inits) == atomic_load(&fake.unbinds));

    /* members without '=' were a crash */

    fake.entries[0] = (struct fake_entry){
        .cn = "ops",
        .members = {"uid=alice,ou=people,dc=example,dc=org", "garbage",
                    "uid=bob,ou=people,dc=example,dc=org", "x=",
                    // not below the tree of the users: no member
                    "uid=mallory,ou=other,dc=example,dc=org"}};
    fake.entries[1] = (struct fake_entry){.members = {"uid=nocn"}};
    fake.entries[2] = (struct fake_entry){.cn = "empty"};
    fake.count = 3;

    ov_value *roles = ov_vocs_db_persistance_i_ldap_fetch_roles(&config, FETCH_USEC);
    testrun(roles);
    testrun(2 == ov_value_object_count(roles));
    testrun(2 == ov_value_object_count(ov_value_pointer_get(roles, "/ops/users")));
    testrun(ov_value_pointer_get(roles, "/ops/users/alice"));
    testrun(ov_value_pointer_get(roles, "/ops/users/bob"));
    testrun(!ov_value_pointer_get(roles, "/ops/users/mallory"));
    testrun(0 == ov_value_object_count(ov_value_pointer_get(roles, "/empty/users")));
    roles = ov_value_free(roles);

    testrun(0 == atomic_load(&fake.alive));
    testrun(atomic_load(&fake.inits) == atomic_load(&fake.unbinds));

    /* no password: no connection at all */
    fake_reset();
    fake.entries[0] = (struct fake_entry){.cn = "Alice", .uid = "alice"};
    fake.count = 1;
    config.pass[0] = 0;
    testrun(!ov_vocs_db_persistance_i_ldap_fetch_users(&config, FETCH_USEC));
    testrun(!ov_vocs_db_persistance_i_ldap_fetch_roles(&config, FETCH_USEC));
    testrun(0 == atomic_load(&fake.inits));

    fake_reset();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static pthread_t test_main_thread;
static atomic_int fetch_users_calls = 0;
static atomic_int fetch_roles_calls = 0;
static atomic_bool fetch_on_main_thread = false;
static pthread_mutex_t fetch_gate_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t fetch_gate_cv = PTHREAD_COND_INITIALIZER;
static bool fetch_gate_armed = false;
static bool fetch_gate_entered = false;

static ov_value *test_ldap_users = NULL;
static ov_value *test_ldap_roles = NULL;

static ov_value *fake_fetch(const ov_ldap_config *config,
                                 ov_value *data, atomic_int *calls) {

    if (!config || !config->pass[0])
        return NULL;

    if (pthread_equal(pthread_self(), test_main_thread))
        atomic_store(&fetch_on_main_thread, true);

    pthread_mutex_lock(&fetch_gate_mu);
    if (fetch_gate_armed) {
        fetch_gate_entered = true;
        pthread_cond_broadcast(&fetch_gate_cv);
        struct timespec ts = {0};
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 30 * 1000 * 1000;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        pthread_cond_timedwait(&fetch_gate_cv, &fetch_gate_mu, &ts);
    }
    pthread_mutex_unlock(&fetch_gate_mu);

    atomic_fetch_add(calls, 1);

    ov_value *out = NULL;
    if (data)
        ov_value_copy((void **)&out, data);
    return out;
}

static ov_value *fake_fetch_users(const ov_ldap_config *config,
                                       uint64_t timeout_usec) {
    UNUSED(timeout_usec);
    return fake_fetch(config, test_ldap_users, &fetch_users_calls);
}

static ov_value *fake_fetch_roles(const ov_ldap_config *config,
                                       uint64_t timeout_usec) {
    UNUSED(timeout_usec);
    return fake_fetch(config, test_ldap_roles, &fetch_roles_calls);
}

struct import_result {

    int calls;
    bool on_main_thread;
    uint64_t error_code;
    char uuid[100];
};

static void import_callback(void *userdata, const char *uuid,
                            ov_result result) {

    struct import_result *r = userdata;
    r->calls++;
    r->on_main_thread = pthread_equal(pthread_self(), test_main_thread);
    r->error_code = result.error_code;
    snprintf(r->uuid, sizeof(r->uuid), "%s", uuid ? uuid : "");
}

static bool run_until_called(ov_event_loop *loop, struct import_result *r,
                             int calls) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (r->calls < calls) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {
        loop->run(loop, 10 * 1000);
    }

    return r->calls == calls;
}

/*----------------------------------------------------------------------------*/

int test_ldap_import(void) {

    test_main_thread = pthread_self();

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    char root[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);

    self->fetch.users = fake_fetch_users;
    self->fetch.roles = fake_fetch_roles;

    /* a local user and a local role, never touched by the import */
    ov_value *auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    ov_value *users =
        (ov_value *)ov_value_pointer_get(auth, "/localhost/users");
    ov_value *roles =
        (ov_value *)ov_value_pointer_get(auth, "/localhost/roles");
    testrun(users && roles);
    ov_value *local = ov_value_object();
    testrun(ov_value_object_set(local, OV_KEY_ID, ov_value_string("local")));
    testrun(ov_value_object_set(users, "local", local));
    ov_value *local_role = ov_value_object();
    testrun(ov_value_object_set(local_role, OV_KEY_ID, ov_value_string("lrole")));
    ov_value *lusers = ov_value_object();
    testrun(ov_value_object_set(lusers, "local", ov_value_null()));
    testrun(ov_value_object_set(local_role, OV_KEY_USERS, lusers));
    testrun(ov_value_object_set(roles, "lrole", local_role));
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, auth));

    /* LDAP: users u1 u2, roles ops (u1, u2) and lrole (u1) */

    test_ldap_users = ov_value_object();
    testrun(test_add_user(test_ldap_users, "u1", "User 1"));
    testrun(test_add_user(test_ldap_users, "u2", "User 2"));

    char m1[] = "uid=u1,ou=people";
    char m2[] = "uid=u2,ou=people";
    struct berval b1 = {.bv_len = strlen(m1), .bv_val = m1};
    struct berval b2 = {.bv_len = strlen(m2), .bv_val = m2};
    struct berval *members[] = {&b1, &b2, NULL};
    struct berval *members_lrole[] = {&b1, NULL};

    test_ldap_roles = ov_value_object();
    testrun(test_add_role(test_ldap_roles, "ops", members));
    testrun(test_add_role(test_ldap_roles, "lrole", members_lrole));

    ov_ldap_config config = {0};
    strcpy(config.host, "ldap.example.org");
    strcpy(config.user, "cn=admin");
    strcpy(config.pass, "secret");
    strcpy(config.domain, "localhost");
    strcpy(config.user_dn_tree, "ou=people");
    strcpy(config.role_dn_tree, "ou=groups");
    config.roles = true;

    struct import_result result = {0};

    /* callback requires uuid */
    testrun(!ov_vocs_db_persistance_ldap_import(self, config, NULL, &result,
                                                import_callback));

    /* no domain */
    ov_ldap_config nodomain = config;
    nodomain.domain[0] = 0;
    testrun(!ov_vocs_db_persistance_ldap_import(self, nodomain, "x", &result,
                                                import_callback));

    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-1", &result,
                                               import_callback));

    /* same uuid while pending: a request of its own, answered with its
     * own result */
    struct import_result same = {0};
    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-1", &same,
                                               import_callback));

    testrun(run_until_called(loop, &result, 1));
    testrun(run_until_called(loop, &same, 1));
    testrun(0 == same.error_code);
    testrun(0 == strcmp(same.uuid, "uuid-1"));
    testrun(result.on_main_thread);
    testrun(0 == result.error_code);
    testrun(0 == strcmp(result.uuid, "uuid-1"));
    testrun(!atomic_load(&fetch_on_main_thread));
    // (both requests fetched)
    testrun(2 == atomic_load(&fetch_users_calls));
    testrun(2 == atomic_load(&fetch_roles_calls));

    auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(ov_value_is_true(ov_value_pointer_get(auth, "/localhost/users/u1/ldap")));
    testrun(ov_value_pointer_get(auth, "/localhost/users/u2"));
    testrun(ov_value_pointer_get(auth, "/localhost/users/local"));
    testrun(ov_value_pointer_get(auth, "/localhost/users/admin"));
    testrun(ov_value_is_true(ov_value_pointer_get(auth, "/localhost/roles/ops/ldap")));
    testrun(ov_value_pointer_get(auth, "/localhost/roles/ops/users/u2"));
    testrun(ov_value_pointer_get(auth, "/localhost/roles/admin"));
    /* a local role keeps its users and gets the members */
    testrun(!ov_value_pointer_get(auth, "/localhost/roles/lrole/ldap"));
    testrun(ov_value_pointer_get(auth, "/localhost/roles/lrole/users/local"));
    testrun(ov_value_pointer_get(auth, "/localhost/roles/lrole/users/u1"));
    auth = ov_value_free(auth);

    /* saved */
    ov_vocs_db *other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, other, root));
    auth = ov_vocs_db_eject(other, OV_VOCS_DB_TYPE_AUTH);
    testrun(ov_value_pointer_get(auth, "/localhost/users/u1"));
    auth = ov_value_free(auth);
    other = ov_vocs_db_free(other);

    /* u2 and the role ops are gone from LDAP: removed, local ones kept */

    testrun(ov_value_object_del(test_ldap_users, "u2"));
    testrun(ov_value_object_del(test_ldap_roles, "ops"));

    testrun(ov_vocs_db_persistance_ldap_user_import(
        self, "ldap.example.org", "ou=people", "cn=admin", "secret",
        "localhost", "uuid-2", &result, import_callback));

    testrun(run_until_called(loop, &result, 2));
    testrun(0 == result.error_code);

    auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(ov_value_pointer_get(auth, "/localhost/users/u1"));
    testrun(!ov_value_pointer_get(auth, "/localhost/users/u2"));
    testrun(ov_value_pointer_get(auth, "/localhost/users/local"));
    testrun(ov_value_pointer_get(auth, "/localhost/users/admin"));
    /* user import only, roles untouched */
    testrun(ov_value_pointer_get(auth, "/localhost/roles/ops"));
    auth = ov_value_free(auth);

    config.roles = true;
    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-3", &result,
                                               import_callback));
    testrun(run_until_called(loop, &result, 3));

    auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(!ov_value_pointer_get(auth, "/localhost/roles/ops"));
    testrun(ov_value_pointer_get(auth, "/localhost/roles/lrole"));
    testrun(ov_value_pointer_get(auth, "/localhost/roles/admin"));
    auth = ov_value_free(auth);

    /* an unknown domain is an error, the DB is unchanged */
    strcpy(config.domain, "unknown");
    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-4", &result,
                                               import_callback));
    testrun(run_until_called(loop, &result, 4));
    testrun(0 != result.error_code);

    /* a failed fetch is an error */
    strcpy(config.domain, "localhost");
    config.pass[0] = 0;
    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-5", &result,
                                               import_callback));
    testrun(run_until_called(loop, &result, 5));
    testrun(0 != result.error_code);

    /* free with a request pending: no callback, no crash */
    strcpy(config.pass, "secret");
    pthread_mutex_lock(&fetch_gate_mu);
    fetch_gate_armed = true;
    fetch_gate_entered = false;
    pthread_mutex_unlock(&fetch_gate_mu);

    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-6", &result,
                                               import_callback));

    pthread_mutex_lock(&fetch_gate_mu);
    while (!fetch_gate_entered)
        pthread_cond_wait(&fetch_gate_cv, &fetch_gate_mu);
    pthread_mutex_unlock(&fetch_gate_mu);

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(5 == result.calls);

    pthread_mutex_lock(&fetch_gate_mu);
    fetch_gate_armed = false;
    fetch_gate_entered = false;
    pthread_mutex_unlock(&fetch_gate_mu);

    test_ldap_users = ov_value_free(test_ldap_users);
    test_ldap_roles = ov_value_free(test_ldap_roles);

    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ldap_user_import_tls(void) {

    test_main_thread = pthread_self();
    fake_reset();

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    char root[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);

    fake.entries[0] = (struct fake_entry){.cn = "Alice", .uid = "alice"};
    fake.count = 1;

    struct import_result result = {0};

    /* an empty password is refused by the bind, reported as error */
    testrun(ov_vocs_db_persistance_ldap_user_import(
        self, "ldap.example.org", "ou=people", "cn=admin", "", "localhost",
        "uuid-1", &result, import_callback));
    testrun(run_until_called(loop, &result, 1));
    testrun(0 != result.error_code);
    testrun(0 == atomic_load(&fake.inits));

    /* the host only API uses StartTLS (it used ldap:// without TLS) */
    testrun(ov_vocs_db_persistance_ldap_user_import(
        self, "ldap.example.org", "ou=people", "cn=admin", "secret",
        "localhost", "uuid-2", &result, import_callback));
    testrun(run_until_called(loop, &result, 2));
    testrun(0 == result.error_code);
    testrun(0 == strncmp(fake.url, "ldap://ldap.example.org", 23));
    testrun(1 == atomic_load(&fake.start_tls));
    testrun(0 == atomic_load(&fake.alive));

    ov_value *auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(ov_value_is_true(ov_value_pointer_get(auth, "/localhost/users/alice/ldap")));
    auth = ov_value_free(auth);

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    fake_reset();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* LDAP compares names without regard to case: a member is the user, however
 * the role spells it */
int test_ldap_import_member_case(void) {

    test_main_thread = pthread_self();

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    char root[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);

    self->fetch.users = fake_fetch_users;
    self->fetch.roles = fake_fetch_roles;

    test_ldap_users = ov_value_object();
    testrun(test_add_user(test_ldap_users, "alice", "Alice"));
    testrun(test_add_user(test_ldap_users, "Bob", "Bob"));

    char m1[] = "uid=Alice,ou=people";
    char m2[] = "uid=bob,ou=people";
    char m3[] = "uid=mallory,ou=people";
    struct berval b1 = {.bv_len = strlen(m1), .bv_val = m1};
    struct berval b2 = {.bv_len = strlen(m2), .bv_val = m2};
    struct berval b3 = {.bv_len = strlen(m3), .bv_val = m3};
    struct berval *members[] = {&b1, &b2, &b3, NULL};

    test_ldap_roles = ov_value_object();
    testrun(test_add_role(test_ldap_roles, "ops", members));

    ov_ldap_config config = {0};
    strcpy(config.host, "ldap.example.org");
    strcpy(config.user, "cn=admin");
    strcpy(config.pass, "secret");
    strcpy(config.domain, "localhost");
    strcpy(config.user_dn_tree, "ou=people");
    strcpy(config.role_dn_tree, "ou=groups");
    config.roles = true;

    struct import_result result = {0};
    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-c", &result,
                                               import_callback));
    testrun(run_until_called(loop, &result, 1));
    testrun(0 == result.error_code);

    ov_value *auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    const ov_value *ops =
        ov_value_pointer_get(auth, "/localhost/roles/ops/users");
    testrun(2 == ov_value_object_count(ops));
    testrun(ov_value_object_get(ops, "alice"));
    testrun(ov_value_object_get(ops, "Bob"));
    auth = ov_value_free(auth);

    test_ldap_users = ov_value_free(test_ldap_users);
    test_ldap_roles = ov_value_free(test_ldap_roles);

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_persistance_security_regressions(void) {

    test_main_thread = pthread_self();
    fake_reset();

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    char root[PATH_MAX] = {0};
    char path[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);

    /* H2: "config.json" rejected as path component */
    testrun(!id_is_safe_path_component("config.json"));
    testrun(!id_is_safe_path_component("CONFIG.JSON"));

    /* C2: ov_vocs_db_persistance_i_persist_state must not overwrite existing state.json when
     * save_blocked, state_save_blocked, or eject(STATE)==NULL */
    ov_value *state_seed = ov_value_json_decode("{\"admin\":{\"data\":{\"k\":\"v\"}}}");
    testrun(state_seed);
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_STATE, state_seed));
    testrun(ov_vocs_db_persistance_save(self));

    pathf(path, "%s/state.json", root);
    ov_value *on_disk = ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(on_disk);
    testrun(0 == strcmp("v", ov_value_get_string(
                                 ov_value_pointer_get(on_disk, "/admin/data/k"))));
    on_disk = ov_value_free(on_disk);

    /* Break auth/ so load fails and sets save_blocked */
    char broken_dir[PATH_MAX] = {0};
    pathf(broken_dir, "%s/auth/broken_dom", root);
    testrun(0 == mkdir(broken_dir, 0700));
    testrun(!ov_vocs_db_persistance_load(self));
    testrun(!ov_vocs_db_persistance_save(self));
    testrun(!ov_vocs_db_persistance_i_persist_state(self));
    /* state.json on disk must still be intact */
    on_disk = ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(on_disk);
    testrun(0 == strcmp("v", ov_value_get_string(
                                 ov_value_pointer_get(on_disk, "/admin/data/k"))));
    on_disk = ov_value_free(on_disk);
    testrun(0 == rmdir(broken_dir));

    /* Corrupt state.json -> load fails and sets state_save_blocked,
     * save must NOT overwrite the corrupt state.json */
    FILE *fp = fopen(path, "w");
    testrun(fp);
    fputs("{corrupt json", fp);
    fclose(fp);
    testrun(OV_VOCS_DB_LOAD_NO_STATE ==
            ov_vocs_db_persistance_load(self));
    testrun(self->state_save_blocked);
    testrun(!ov_vocs_db_persistance_save(self));
    testrun(!ov_vocs_db_persistance_i_persist_state(self));
    char buf[32] = {0};
    fp = fopen(path, "r");
    testrun(fp);
    testrun(NULL != fgets(buf, sizeof(buf), fp));
    fclose(fp);
    testrun(0 == strcmp(buf, "{corrupt json"));

    /* Restore valid state.json, load succeeds and clears state_save_blocked */
    ov_value *valid_state = ov_value_json_decode("{\"admin\":{\"data\":{\"k\":\"keep\"}}}");
    testrun(ov_value_json_write_file(path, valid_state, false));
    valid_state = ov_value_free(valid_state);
    testrun(ov_vocs_db_persistance_load(self));
    testrun(!self->state_save_blocked);

    /* If DB has NULL state (fresh empty db), ov_vocs_db_persistance_i_persist_state must not wipe state.json */
    ov_vocs_db *empty_db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(empty_db);
    ov_vocs_db *saved_db = self->config.db;
    self->config.db = empty_db;
    testrun(ov_vocs_db_persistance_i_persist_state(self));
    self->config.db = saved_db;
    empty_db = ov_vocs_db_free(empty_db);

    on_disk = ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(on_disk);
    testrun(0 == strcmp("keep", ov_value_get_string(
                                    ov_value_pointer_get(on_disk, "/admin/data/k"))));
    on_disk = ov_value_free(on_disk);

    /* M2: symlinked state.json and config.json are rejected on load */
    char target_file[PATH_MAX] = {0};
    pathf(target_file, "%s/real_state.json", root);
    testrun(0 == rename(path, target_file));
    testrun(0 == symlink(target_file, path));
    testrun(OV_VOCS_DB_LOAD_NO_STATE ==
            ov_vocs_db_persistance_load(self));
    testrun(0 == unlink(path));
    testrun(0 == rename(target_file, path));
    testrun(ov_vocs_db_persistance_load(self));

    /* H1: project with nested "projects" must NOT recurse in ov_vocs_db_persistance_i_save_config */
    char tmp_save[PATH_MAX] = {0};
    testrun(make_tmp_dir(tmp_save));
    ov_value *nested_auth = ov_value_json_decode(
        "{\"d1\":{\"id\":\"d1\",\"projects\":{\"p1\":{\"id\":\"p1\","
        "\"projects\":{\"bad_nested\":{\"id\":\"bad_nested\"}}}}}}");
    testrun(nested_auth);
    struct container_write cw = {.path = tmp_save};
    testrun(ov_value_object_for_each(nested_auth, &cw, ov_vocs_db_persistance_i_save_config));
    nested_auth = ov_value_free(nested_auth);
    char check_p[PATH_MAX] = {0};
    pathf(check_p, "%s/d1/p1/config.json", tmp_save);
    testrun(path_exists(check_p));
    pathf(check_p, "%s/d1/p1/bad_nested", tmp_save);
    testrun(!path_exists(check_p));
    testrun(ov_dir_tree_remove(tmp_save));

    /* H3/H4/H5: LDAP group named "admin" or "data" must not escalate privileges,
     * unterminated/huge-timeout configs rejected, partial failure rolls back */
    self->fetch.users = fake_fetch_users;
    self->fetch.roles = fake_fetch_roles;

    ov_ldap_config cfg = {0};
    strcpy(cfg.host, "ldap.example.org");
    strcpy(cfg.user, "cn=admin");
    strcpy(cfg.pass, "secret");
    strcpy(cfg.domain, "localhost");
    strcpy(cfg.user_dn_tree, "ou=people");
    strcpy(cfg.role_dn_tree, "ou=groups");
    cfg.roles = true;

    struct import_result res = {0};

    /* Unterminated host rejected */
    ov_ldap_config bad_host = cfg;
    memset(bad_host.host, 'a', sizeof(bad_host.host));
    testrun(!ov_vocs_db_persistance_ldap_import(self, bad_host, "u-unterm",
                                                &res, import_callback));

    /* Huge network_timeout_usec rejected */
    ov_ldap_config bad_to = cfg;
    bad_to.timeout.network_timeout_usec = UINT64_MAX;
    testrun(!ov_vocs_db_persistance_ldap_import(self, bad_to, "u-timeout",
                                                &res, import_callback));

    /* LDAP group "admin" and "data" must be skipped; valid group "ops" applied */
    test_ldap_users = ov_value_object();
    testrun(test_add_user(test_ldap_users, "ldap_u", "LDAP User"));

    char mu[] = "uid=ldap_u,ou=people";
    struct berval bu = {.bv_len = strlen(mu), .bv_val = mu};
    struct berval *m_arr[] = {&bu, NULL};

    test_ldap_roles = ov_value_object();
    testrun(test_add_role(test_ldap_roles, OV_KEY_ADMIN, m_arr));
    testrun(test_add_role(test_ldap_roles, OV_KEY_DATA, m_arr));
    testrun(test_add_role(test_ldap_roles, "ops", m_arr));

    testrun(ov_vocs_db_persistance_ldap_import(self, cfg, "u-admin-grp",
                                               &res, import_callback));
    testrun(run_until_called(loop, &res, 1));
    testrun(0 == res.error_code);
    testrun(!ov_vocs_db_authorize_domain_admin(db, "ldap_u", "localhost"));
    ov_value *cur_auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(ov_value_pointer_get(cur_auth, "/localhost/roles/ops/users/ldap_u"));
    testrun(!ov_value_pointer_get(cur_auth, "/localhost/roles/admin/users/ldap_u"));
    testrun(!ov_value_pointer_get(cur_auth, "/localhost/roles/data"));
    cur_auth = ov_value_free(cur_auth);

    /* Partial failure: users succeed with new user "partial_u", roles fail (NULL)
     * -> DB must NOT be mutated */
    test_ldap_users = ov_value_free(test_ldap_users);
    test_ldap_roles = ov_value_free(test_ldap_roles);
    test_ldap_users = ov_value_object();
    testrun(test_add_user(test_ldap_users, "partial_u", "Partial User"));
    test_ldap_roles = NULL; /* causes fake_fetch_roles to return NULL */

    testrun(ov_vocs_db_persistance_ldap_import(self, cfg, "u-partial",
                                               &res, import_callback));
    testrun(run_until_called(loop, &res, 2));
    testrun(0 != res.error_code);
    cur_auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(NULL == ov_value_pointer_get(cur_auth, "/localhost/users/partial_u"));
    testrun(NULL != ov_value_pointer_get(cur_auth, "/localhost/users/ldap_u"));
    cur_auth = ov_value_free(cur_auth);

    test_ldap_users = ov_value_free(test_ldap_users);
    test_ldap_roles = ov_value_free(test_ldap_roles);

    testrun(ov_vocs_db_set_persistance(db, NULL));
    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    fake_reset();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_async_ldap_cross_domain_isolation(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "dom_a",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "alice_a",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom_a"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role_a",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom_a"));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "dom_b",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));

    char root[PATH_MAX] = {0};
    snprintf(root, sizeof(root), "/tmp/ov_vocs_ldap_iso_XXXXXX");
    testrun(mkdtemp(root));

    ov_vocs_db_persistance_config pcfg = {
        .db = db,
        .loop = loop,
    };
    snprintf(pcfg.path, sizeof(pcfg.path), "%s", root);
    ov_vocs_db_persistance *self = ov_vocs_db_persistance_create(pcfg);
    testrun(self);

    /* Domain B LDAP returns:
     *  - valid local user "bob_b"
     *  - foreign user "alice_a" (belongs to dom_a)
     *  - invalid user ID "../escape"
     *  - role "ops_b" referencing both "bob_b" AND foreign "alice_a"
     *  - foreign role "role_a" (belongs to dom_a) */
    ov_value *users = ov_value_object();
    testrun(test_add_user(users, "bob_b", "Bob B"));
    testrun(test_add_user(users, "alice_a", "Spoofed Alice"));
    testrun(test_add_user(users, "../escape", "Bad ID"));

    struct berval m1 = {.bv_val = "uid=bob_b,dc=b", .bv_len = 14};
    struct berval m2 = {.bv_val = "uid=alice_a,dc=a", .bv_len = 16};
    struct berval *members[] = {&m1, &m2, NULL};

    ov_value *roles = ov_value_object();
    testrun(test_add_role(roles, "ops_b", members));
    testrun(test_add_role(roles, "role_a", members));

    /* Apply directly via apply_ldap_result: must succeed, keep bob_b and
     * ops_b{bob_b}, strip foreign alice_a/role_a and invalid "../escape". */
    testrun(apply_ldap_result(self, "dom_b", users, roles));

    ov_value *auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(NULL != ov_value_pointer_get(auth, "/dom_b/users/bob_b"));
    testrun(NULL == ov_value_pointer_get(auth, "/dom_b/users/alice_a"));
    testrun(NULL == ov_value_pointer_get(auth, "/dom_b/users/..~1escape"));
    testrun(NULL != ov_value_pointer_get(auth, "/dom_b/roles/ops_b/users/bob_b"));
    testrun(NULL == ov_value_pointer_get(auth, "/dom_b/roles/ops_b/users/alice_a"));
    testrun(NULL == ov_value_pointer_get(auth, "/dom_b/roles/role_a"));
    /* Domain A remains intact */
    testrun(NULL != ov_value_pointer_get(auth, "/dom_a/users/alice_a"));
    testrun(NULL != ov_value_pointer_get(auth, "/dom_a/roles/role_a"));

    auth = ov_value_free(auth);
    users = ov_value_free(users);
    roles = ov_value_free(roles);

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));

    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

static bool run_until_idle(ov_event_loop *loop, ov_vocs_db_persistance *self) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 != atomic_load(&self->ldap_in_flight)) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {
        loop->run(loop, 10 * 1000);
    }

    return 0 == atomic_load(&self->ldap_in_flight);
}

/*----------------------------------------------------------------------------*/

static bool db_has(ov_vocs_db *db, const char *pointer) {

    ov_value *auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    bool result = (NULL != ov_value_pointer_get(auth, pointer));
    ov_value_free(auth);
    return result;
}

/*----------------------------------------------------------------------------*/

struct hold_lock {

    ov_vocs_db_persistance *self;
    atomic_bool locked;
    atomic_bool release;
};

/* Holds the lock until some time after release is set */
static void *hold_lock(void *data) {

    struct hold_lock *hold = data;

    if (!ov_thread_lock_lock(&hold->self->lock)) return NULL;
    atomic_store(&hold->locked, true);

    while (!atomic_load(&hold->release)) usleep(1000);
    usleep(200 * 1000);

    ov_thread_lock_unlock(&hold->self->lock);
    return NULL;
}

/*----------------------------------------------------------------------------*/

int test_ldap_request_details(void) {

    test_main_thread = pthread_self();

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    char root[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);

    self->fetch.users = fake_fetch_users;
    self->fetch.roles = fake_fetch_roles;

    test_ldap_users = ov_value_object();
    testrun(test_add_user(test_ldap_users, "u1", "User 1"));

    char m1[] = "uid=u1,ou=people";
    struct berval b1 = {.bv_len = strlen(m1), .bv_val = m1};
    struct berval *members[] = {&b1, NULL};

    test_ldap_roles = ov_value_object();
    testrun(test_add_role(test_ldap_roles, "ops", members));

    ov_ldap_config config = {0};
    strcpy(config.host, "ldap.example.org");
    strcpy(config.user, "cn=admin");
    strcpy(config.pass, "secret");
    strcpy(config.domain, "localhost");
    strcpy(config.user_dn_tree, "ou=people");
    strcpy(config.role_dn_tree, "ou=groups");
    config.roles = true;

    struct import_result result = {0};

    /* copy_string */

    char small[4] = "xxx";
    testrun(!copy_string(small, sizeof(small), NULL));
    testrun(!copy_string(small, sizeof(small), "abcd"));
    testrun(0 == strcmp("xxx", small));
    testrun(copy_string(small, sizeof(small), "abc"));
    testrun(0 == strcmp("abc", small));
    testrun(copy_string(small, sizeof(small), ""));
    testrun(0 == small[0]);

    /* messages */

    testrun(NULL == thread_message_ldap_free(NULL));

    ov_thread_message other = {.magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES,
                               .type = IMPL_MESSAGE_LDAP + 1};
    testrun(&other == thread_message_ldap_free(&other));

    struct thread_message_ldap *msg =
        thread_message_ldap_create(self, &config, NULL);
    testrun(msg);
    testrun(IMPL_MESSAGE_LDAP == msg->public.type);
    testrun(NULL == msg->uuid);
    testrun(NULL == msg->owner);
    testrun(fake_fetch_users == msg->fetch_users);
    testrun(fake_fetch_roles == msg->fetch_roles);
    testrun(self->config.timeout.ldap_request_usec == msg->timeout_usec);
    testrun(0 == strcmp("secret", msg->config.pass));
    testrun(0 == strcmp("localhost", msg->config.domain));

    // a message of nobody leaves the count of the requests alone
    testrun(NULL == thread_message_ldap_free(&msg->public));
    testrun(0 == atomic_load(&self->ldap_in_flight));

    msg = thread_message_ldap_create(self, &config, "uuid-m");
    testrun(msg);
    testrun(0 == strcmp("uuid-m", msg->uuid));

    /* handlers without loop, without message, with a message of another
     * type: nothing is fetched, nothing is applied */

    int users_calls = atomic_load(&fetch_users_calls);
    int roles_calls = atomic_load(&fetch_roles_calls);

    testrun(!ov_vocs_db_persistance_i_handle_in_thread(self->thread_loop, NULL));
    testrun(!ov_vocs_db_persistance_i_handle_in_thread(self->thread_loop,
                                                       &other));
    testrun(!ov_vocs_db_persistance_i_handle_in_loop(self->thread_loop, NULL));
    testrun(!ov_vocs_db_persistance_i_handle_in_loop(self->thread_loop, &other));

    // the message is freed
    testrun(!ov_vocs_db_persistance_i_handle_in_thread(NULL, &msg->public));
    msg = thread_message_ldap_create(self, &config, "uuid-m");
    testrun(msg);
    testrun(!ov_vocs_db_persistance_i_handle_in_loop(NULL, &msg->public));

    testrun(users_calls == atomic_load(&fetch_users_calls));
    testrun(roles_calls == atomic_load(&fetch_roles_calls));
    testrun(!db_has(db, "/localhost/users/u1"));

    /* results */

    testrun(!apply_ldap_result(NULL, "localhost", test_ldap_users, NULL));
    testrun(!apply_ldap_result(self, NULL, test_ldap_users, NULL));
    testrun(!db_has(db, "/localhost/users/u1"));
    testrun(0 == self->active_db_ops);

    // nothing to apply
    testrun(apply_ldap_result(self, "localhost", NULL, NULL));
    testrun(apply_ldap_result(self, "unknown", NULL, NULL));
    testrun(0 == self->active_db_ops);

    // what is no list of users or roles is refused, the DB unchanged
    ov_value *nolist = ov_value_string("u1");
    testrun(!apply_ldap_result(self, "localhost", nolist, NULL));
    testrun(!apply_ldap_result(self, "localhost", NULL, nolist));
    testrun(!apply_ldap_result(self, "unknown", NULL, test_ldap_roles));
    nolist = ov_value_free(nolist);
    testrun(0 == self->active_db_ops);
    testrun(!db_has(db, "/localhost/users/u1"));
    testrun(!db_has(db, "/localhost/roles/ops"));
    testrun(db_has(db, "/localhost/users/admin"));

    // without a DB
    self->config.db = NULL;
    testrun(!apply_ldap_result(self, "localhost", test_ldap_users, NULL));
    testrun(!apply_ldap_result(self, "localhost", NULL, NULL));
    self->ref_lock_init = false;
    testrun(!apply_ldap_result(self, "localhost", test_ldap_users, NULL));
    self->config.db = db;
    testrun(!db_has(db, "/localhost/users/u1"));

    // without the lock of the references
    testrun(apply_ldap_result(self, "localhost", NULL, NULL));
    testrun(apply_ldap_result(self, "localhost", test_ldap_users, NULL));
    self->ref_lock_init = true;
    testrun(0 == self->active_db_ops);
    testrun(db_has(db, "/localhost/users/u1"));
    testrun(!db_has(db, "/localhost/roles/ops"));

    // roles only, the members are users of the domain
    testrun(apply_ldap_result(self, "localhost", NULL, test_ldap_roles));
    testrun(0 == self->active_db_ops);
    testrun(db_has(db, "/localhost/roles/ops/users/u1"));

    /* requests which are refused */

    testrun(!send_ldap_request(NULL, &config, "uuid-0", &result,
                               import_callback));
    testrun(!send_ldap_request(self, NULL, "uuid-0", &result, import_callback));

    ov_ldap_config slow = config;
    slow.timeout.network_timeout_usec = IMPL_MAX_TIMEOUT_USEC + 1;
    testrun(!ov_vocs_db_persistance_ldap_import(self, slow, "uuid-0", &result,
                                                import_callback));

    atomic_store(&self->ldap_in_flight, IMPL_LDAP_IN_FLIGHT_MAX);
    testrun(!ov_vocs_db_persistance_ldap_import(self, config, "uuid-0", &result,
                                                import_callback));
    testrun(IMPL_LDAP_IN_FLIGHT_MAX == atomic_load(&self->ldap_in_flight));
    atomic_store(&self->ldap_in_flight, 0);

    testrun(!ov_vocs_db_persistance_ldap_user_import(
        NULL, "ldap.example.org", "ou=people", "cn=admin", "secret",
        "localhost", "uuid-0", &result, import_callback));
    testrun(!ov_vocs_db_persistance_ldap_user_import(
        self, NULL, "ou=people", "cn=admin", "secret", "localhost", "uuid-0",
        &result, import_callback));
    testrun(!ov_vocs_db_persistance_ldap_user_import(
        self, "ldap.example.org", NULL, "cn=admin", "secret", "localhost",
        "uuid-0", &result, import_callback));
    testrun(!ov_vocs_db_persistance_ldap_user_import(
        self, "ldap.example.org", "ou=people", NULL, "secret", "localhost",
        "uuid-0", &result, import_callback));
    testrun(!ov_vocs_db_persistance_ldap_user_import(
        self, "ldap.example.org", "ou=people", "cn=admin", NULL, "localhost",
        "uuid-0", &result, import_callback));
    testrun(!ov_vocs_db_persistance_ldap_user_import(
        self, "ldap.example.org", "ou=people", "cn=admin", "secret", NULL,
        "uuid-0", &result, import_callback));

    // strings which do not fit
    char *large = calloc(1, 3000);
    testrun(large);
    memset(large, 'a', 2999);

    testrun(!ov_vocs_db_persistance_ldap_user_import(
        self, large, "ou=people", "cn=admin", "secret", "localhost", "uuid-0",
        &result, import_callback));
    testrun(!ov_vocs_db_persistance_ldap_user_import(
        self, "ldap.example.org", large, "cn=admin", "secret", "localhost",
        "uuid-0", &result, import_callback));
    testrun(!ov_vocs_db_persistance_ldap_user_import(
        self, "ldap.example.org", "ou=people", large, "secret", "localhost",
        "uuid-0", &result, import_callback));
    testrun(!ov_vocs_db_persistance_ldap_user_import(
        self, "ldap.example.org", "ou=people", "cn=admin", large, "localhost",
        "uuid-0", &result, import_callback));
    testrun(!ov_vocs_db_persistance_ldap_user_import(
        self, "ldap.example.org", "ou=people", "cn=admin", "secret", large,
        "uuid-0", &result, import_callback));
    free(large);

    // nothing was requested, no callback is left
    testrun(0 == atomic_load(&self->ldap_in_flight));
    testrun(!ov_callback_registry_get(self->callbacks, "uuid-0").function);
    testrun(users_calls == atomic_load(&fetch_users_calls));
    testrun(0 == result.calls);

    /* a request without uuid and callback is done nevertheless */

    testrun(test_add_user(test_ldap_users, "u2", "User 2"));
    testrun(ov_vocs_db_persistance_ldap_import(self, config, NULL, NULL, NULL));
    testrun(run_until_idle(loop, self));
    testrun(users_calls + 1 == atomic_load(&fetch_users_calls));
    testrun(roles_calls + 1 == atomic_load(&fetch_roles_calls));
    testrun(db_has(db, "/localhost/users/u2"));
    testrun(0 == result.calls);

    /* a uuid without callback */

    testrun(test_add_user(test_ldap_users, "u3", "User 3"));
    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-n", NULL,
                                               NULL));
    testrun(!ov_callback_registry_get(self->callbacks, "uuid-n").function);
    testrun(run_until_idle(loop, self));
    testrun(db_has(db, "/localhost/users/u3"));
    testrun(0 == result.calls);

    /* nothing to fetch with: done without a change */

    testrun(test_add_user(test_ldap_users, "u4", "User 4"));
    self->fetch.users = NULL;
    self->fetch.roles = NULL;
    users_calls = atomic_load(&fetch_users_calls);
    roles_calls = atomic_load(&fetch_roles_calls);

    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-1", &result,
                                               import_callback));
    testrun(run_until_called(loop, &result, 1));
    testrun(result.on_main_thread);
    testrun(0 == result.error_code);
    testrun(0 == strcmp("uuid-1", result.uuid));
    testrun(users_calls == atomic_load(&fetch_users_calls));
    testrun(roles_calls == atomic_load(&fetch_roles_calls));
    testrun(!db_has(db, "/localhost/users/u4"));
    testrun(0 == atomic_load(&self->ldap_in_flight));

    /* roles only */

    testrun(test_add_role(test_ldap_roles, "ops2", members));
    self->fetch.roles = fake_fetch_roles;

    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-2", &result,
                                               import_callback));
    testrun(run_until_called(loop, &result, 2));
    testrun(0 == result.error_code);
    testrun(users_calls == atomic_load(&fetch_users_calls));
    testrun(roles_calls + 1 == atomic_load(&fetch_roles_calls));
    testrun(!db_has(db, "/localhost/users/u4"));
    testrun(db_has(db, "/localhost/roles/ops2/users/u1"));

    /* roles which are not asked for are not fetched */

    self->fetch.users = fake_fetch_users;
    config.roles = false;
    users_calls = atomic_load(&fetch_users_calls);
    roles_calls = atomic_load(&fetch_roles_calls);

    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-3", &result,
                                               import_callback));
    testrun(run_until_called(loop, &result, 3));
    testrun(0 == result.error_code);
    testrun(users_calls + 1 == atomic_load(&fetch_users_calls));
    testrun(roles_calls == atomic_load(&fetch_roles_calls));
    testrun(db_has(db, "/localhost/users/u4"));
    config.roles = true;

    /* roles which cannot be fetched: an error, the users are not applied */

    testrun(test_add_user(test_ldap_users, "u5", "User 5"));
    ov_value *roles = test_ldap_roles;
    test_ldap_roles = NULL;

    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-4", &result,
                                               import_callback));
    testrun(run_until_called(loop, &result, 4));
    testrun(OV_ERROR_CODE_PROCESSING_ERROR == result.error_code);
    testrun(0 == strcmp("uuid-4", result.uuid));
    testrun(!db_has(db, "/localhost/users/u5"));
    test_ldap_roles = roles;

    /* an import which cannot be saved is reported, but applied */

    testrun(!self->auth_dirty);
    self->save_blocked = true;
    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-5", &result,
                                               import_callback));
    testrun(run_until_called(loop, &result, 5));
    testrun(OV_ERROR_CODE_PROCESSING_ERROR == result.error_code);
    testrun(db_has(db, "/localhost/users/u5"));
    self->save_blocked = false;

    // marked as not saved: a later snapshot saves it
    testrun(self->auth_dirty);
    self->auth_dirty = false;

    /* Saved by the thread: it waits while the persistance is locked, the event
     * loop goes on */
    testrun(ov_thread_lock_lock(&self->lock));
    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-6", &result,
                                               import_callback));
    for (int i = 0; i < 30; i++) loop->run(loop, 10 * 1000);
    testrun(5 == result.calls);
    testrun(self->auth_dirty);
    testrun(ov_thread_lock_unlock(&self->lock));
    testrun(run_until_called(loop, &result, 6));
    testrun(0 == result.error_code);
    testrun(!self->auth_dirty);

    /* A request whose callback timed out (queued behind others) is
     * answered with a timeout: it waited for good. Its result answers
     * nobody else. */
    ov_callback cb = {.userdata = &result, .function = import_callback};
    testrun(ov_callback_registry_register(self->callbacks, "uuid-7", cb, 1));
    testrun(run_until_called(loop, &result, 7));
    testrun(OV_ERROR_TIMEOUT == result.error_code);
    testrun(0 == strcmp("uuid-7", result.uuid));
    testrun(!ov_callback_registry_get(self->callbacks, "uuid-7").function);

    ov_vocs_db_persistance_i_ldap_timeout(self, NULL, cb);
    ov_vocs_db_persistance_i_ldap_timeout(self, "uuid-8", (ov_callback){0});
    testrun(7 == result.calls);

    ov_vocs_db *copy = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, copy, root));
    testrun(db_has(copy, "/localhost/users/u4"));
    testrun(db_has(copy, "/localhost/users/u5"));
    copy = ov_vocs_db_free(copy);

    testrun(0 == atomic_load(&self->ldap_in_flight));

    /* Freed while an import is not saved yet: it is saved, and the thread does
     * not wait for a lock held by whoever waits for the thread */
    struct hold_lock hold = {.self = self};
    pthread_t holder;
    testrun(0 == pthread_create(&holder, NULL, hold_lock, &hold));
    while (!atomic_load(&hold.locked)) usleep(1000);

    testrun(test_add_user(test_ldap_users, "u6", "User 6"));
    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-9", &result,
                                               import_callback));
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         !db_has(db, "/localhost/users/u6") &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        loop->run(loop, 10 * 1000);
    testrun(db_has(db, "/localhost/users/u6"));
    testrun(7 == result.calls);

    atomic_store(&hold.release, true);
    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(0 == pthread_join(holder, NULL));

    copy = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, copy, root));
    testrun(db_has(copy, "/localhost/users/u6"));
    copy = ov_vocs_db_free(copy);

    test_ldap_users = ov_value_free(test_ldap_users);
    test_ldap_roles = ov_value_free(test_ldap_roles);

    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The first fetch fails once released, the second one returns
 * test_ldap_users once released */
static atomic_int gate_calls = 0;
static atomic_bool gate_release_first = false;
static atomic_bool gate_release_second = false;

static void gate_wait(atomic_bool *release) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         !atomic_load(release) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        usleep(5 * 1000);
}

static ov_value *gated_fetch_users(const ov_ldap_config *config,
                                   uint64_t timeout_usec) {

    if (0 == atomic_fetch_add(&gate_calls, 1)) {
        gate_wait(&gate_release_first);
        return NULL;
    }

    gate_wait(&gate_release_second);
    return fake_fetch_users(config, timeout_usec);
}

/*----------------------------------------------------------------------------*/

int test_ldap_import_uuid_reused_after_timeout(void) {

    /* The callback of an import was kept by the uuid of the request: once
     * it timed out the uuid was free, and a new request with the same uuid
     * got the result of the old import. */

    test_main_thread = pthread_self();

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    char root[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);

    self->fetch.users = gated_fetch_users;
    self->fetch.roles = fake_fetch_roles;

    test_ldap_users = ov_value_object();
    testrun(test_add_user(test_ldap_users, "u9", "User 9"));

    ov_ldap_config config = {0};
    strcpy(config.host, "ldap.example.org");
    strcpy(config.user, "cn=admin");
    strcpy(config.pass, "secret");
    strcpy(config.domain, "localhost");
    strcpy(config.user_dn_tree, "ou=people");
    config.roles = false;

    struct import_result first = {0};
    struct import_result second = {0};

    // the callback of the first import times out at the next check
    self->config.timeout.ldap_request_usec = 1000;
    self->fetch.callback_slack_usec = 1000;

    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-r",
                                               &first, import_callback));

    testrun(run_until_called(loop, &first, 1));
    testrun(OV_ERROR_TIMEOUT == first.error_code);

    // the same uuid again, while the first import is in work still
    self->fetch.callback_slack_usec = IMPL_LDAP_CALLBACK_SLACK_USEC;
    testrun(ov_vocs_db_persistance_ldap_import(self, config, "uuid-r",
                                               &second, import_callback));

    // the first import fails: its result answers nobody
    atomic_store(&gate_release_first, true);

    for (int i = 0; (i < 30) && (0 == second.calls); i++)
        loop->run(loop, 10 * 1000);

    testrun(0 == second.calls);
    testrun(1 == first.calls);

    // the second import answers its own request
    atomic_store(&gate_release_second, true);
    testrun(run_until_called(loop, &second, 1));
    testrun(0 == second.error_code);
    testrun(0 == strcmp("uuid-r", second.uuid));
    testrun(1 == first.calls);
    testrun(db_has(db, "/localhost/users/u9"));

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 != atomic_load(&self->ldap_in_flight)) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        loop->run(loop, 10 * 1000);
    testrun(0 == atomic_load(&self->ldap_in_flight));

    testrun(NULL == ov_vocs_db_persistance_free(self));
    test_ldap_users = ov_value_free(test_ldap_users);

    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();

    testrun_test(test_member_to_uid);
    testrun_test(test_ldap_bind_config);
    testrun_test(test_ldap_fetch);
    testrun_test(test_ldap_import);
    testrun_test(test_ldap_import_member_case);
    testrun_test(test_ldap_import_uuid_reused_after_timeout);
    testrun_test(test_ldap_user_import_tls);
    testrun_test(test_persistance_security_regressions);
    testrun_test(test_async_ldap_cross_domain_isolation);
    testrun_test(test_ldap_request_details);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);

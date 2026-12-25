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
        @file           ov_vocs_db_ldap_test.c
        @author         Markus Töpfer

        @ingroup        ov_vocs_db

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_ldap.c"
#include "ov_vocs_db_test_helper.h"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      LDAP STUBS
 *
 *      The functions of libldap used by ov_ldap_connect and ov_ldap_import
 *      are replaced by a fake directory, as it is done in
 *      ov_vocs_db_persistance_ldap_test.c: no LDAP server is needed.
 *
 *      ------------------------------------------------------------------------
 */

#include "ov_vocs_db_persistance_internal.h"
#include <ov_base/ov_dir.h>
#include <ov_net/ov_event_loop.h>

struct fake_entry {

    const char *cn;
    const char *uid;
    const char *members[4];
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
        return fake_values(e->members, 4);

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


static int check_ldap_parsing(void) {

    char *uid = ov_ldap_import_member_uid("noequal", 7);
    testrun(NULL == uid);

    uid = ov_ldap_import_member_uid("uid=alice,ou=people", 19);
    testrun(uid && (0 == strcmp("alice", uid)));
    free(uid);

    uid = ov_ldap_import_member_uid("uid=bob", 7);
    testrun(uid && (0 == strcmp("bob", uid)));
    free(uid);

    testrun(NULL == ov_ldap_import_member_uid("uid=,ou=x", 9));

    char filter[128] = {0};
    testrun(ov_ldap_import_build_role_filter("groupOfNames", filter,
                                             sizeof(filter)));
    testrun(0 == strcmp(filter, "(objectClass=groupOfNames)"));

    testrun(ov_ldap_import_build_role_filter("*", filter, sizeof(filter)));
    testrun(0 == strcmp(filter, "(objectClass=*)"));

    testrun(ov_ldap_import_build_role_filter("x)(uid=*", filter,
                                             sizeof(filter)));
    testrun(0 == strcmp(filter, "(objectClass=x\\29\\28uid=\\2a)"));

    /* No TLS / empty password refuses anonymous bind */
    ov_ldap_config config = {0};
    testrun(NULL == ov_ldap_import_bind(&config));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_ldap_filter_users(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(NULL != db);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "dom1",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "dom2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "alice",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom1"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "bob",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom2"));

    /* Null / unknown domain guards */
    ov_value *users = ov_value_object();
    testrun(NULL != users);
    testrun(!ov_vocs_db_i_ldap_filter_users(NULL, "dom1", users));
    testrun(!ov_vocs_db_i_ldap_filter_users(db, NULL, users));
    testrun(!ov_vocs_db_i_ldap_filter_users(db, "dom1", NULL));
    testrun(!ov_vocs_db_i_ldap_filter_users(db, "no_such_dom", users));

    /* Populate candidate LDAP users:
     * - "alice": already owned by dom1 -> kept
     * - "carol": new valid user -> kept
     * - "bob": owned by dom2 -> dropped (cross-domain takeover blocked)
     * - ".hidden", "../esc", "config.json": invalid IDs -> dropped */
    testrun(ov_value_object_set(users, "alice", ov_value_object()));
    testrun(ov_value_object_set(users, "carol", ov_value_object()));
    testrun(ov_value_object_set(users, "bob", ov_value_object()));
    testrun(ov_value_object_set(users, ".hidden", ov_value_object()));
    testrun(ov_value_object_set(users, "../esc", ov_value_object()));
    testrun(ov_value_object_set(users, "config.json", ov_value_object()));

    testrun(ov_vocs_db_i_ldap_filter_users(db, "dom1", users));
    testrun(NULL != ov_value_object_get(users, "alice"));
    testrun(NULL != ov_value_object_get(users, "carol"));
    testrun(NULL == ov_value_object_get(users, "bob"));
    testrun(NULL == ov_value_object_get(users, ".hidden"));
    testrun(NULL == ov_value_object_get(users, "../esc"));
    testrun(NULL == ov_value_object_get(users, "config.json"));
    users = ov_value_free(users);

    /* reserved names (users of the config of a service): never taken from
     * the directory, in any ASCII case, whether in the DB or not */
    ov_value *reserved = ov_value_array();
    testrun(ov_value_array_push(reserved, ov_value_string("ctl_admin")));
    testrun(ov_value_array_push(reserved, ov_value_string("ov_vocs")));
    testrun(ov_value_array_push(reserved, ov_value_string("alice")));

    ov_value *invalid = ov_value_array();
    testrun(ov_value_array_push(invalid, ov_value_int(1)));
    testrun(!ov_vocs_db_set_ldap_reserved_users(NULL, reserved));
    testrun(!ov_vocs_db_set_ldap_reserved_users(db, invalid));
    invalid = ov_value_free(invalid);

    testrun(ov_vocs_db_set_ldap_reserved_users(db, reserved));
    reserved = ov_value_free(reserved); // copied

    users = ov_value_object();
    testrun(ov_value_object_set(users, "ctl_admin", ov_value_object()));
    testrun(ov_value_object_set(users, "OV_VOCS", ov_value_object()));
    testrun(ov_value_object_set(users, "alice", ov_value_object()));
    testrun(ov_value_object_set(users, "carol", ov_value_object()));

    testrun(ov_vocs_db_i_ldap_filter_users(db, "dom1", users));
    testrun(NULL == ov_value_object_get(users, "ctl_admin"));
    testrun(NULL == ov_value_object_get(users, "OV_VOCS"));
    testrun(NULL == ov_value_object_get(users, "alice"));
    testrun(NULL != ov_value_object_get(users, "carol"));
    users = ov_value_free(users);

    /* Users of LDAP with a reserved name in the DB before (imported before
     * the name was reserved): dropped when the names are set, in any case,
     * a local one is kept (none reserved while they are injected: the
     * inject drops them too, see below) */
    testrun(ov_vocs_db_set_ldap_reserved_users(db, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "Ctl_Admin",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom1"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "dave",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom1"));
    ov_value *all = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(all);
    const char *flagged[] = {"Ctl_Admin", "dave"};
    for (size_t i = 0; i < 2; ++i) {
        ov_value *u = ov_value_object_get(
            ov_value_object_get(ov_value_object_get(all, "dom1"), "users"),
            flagged[i]);
        testrun(u && ov_value_object_set(u, "ldap", ov_value_true()));
    }
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, all));
    testrun(ov_vocs_db_user_is_ldap(db, "Ctl_Admin"));
    testrun(ov_vocs_db_user_is_ldap(db, "dave"));
    testrun(!ov_vocs_db_user_is_ldap(db, "alice"));

    reserved = ov_value_array();
    testrun(ov_value_array_push(reserved, ov_value_string("ctl_admin")));
    testrun(ov_value_array_push(reserved, ov_value_string("alice")));
    testrun(ov_vocs_db_set_ldap_reserved_users(db, reserved));
    reserved = ov_value_free(reserved);

    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "Ctl_Admin"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "dave"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "alice"));
    testrun(ov_vocs_db_user_is_ldap_reserved(db, "CTL_ADMIN"));
    testrun(ov_vocs_db_user_is_ldap_reserved(db, "alice"));
    testrun(!ov_vocs_db_user_is_ldap_reserved(db, "dave"));

    /* Injected (loaded, or replaced by somebody) with users of LDAP of a
     * reserved name: dropped as by ov_vocs_db_set_ldap_reserved_users, a
     * local one is kept */
    all = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(all);
    ov_value *dom1_users =
        ov_value_object_get(ov_value_object_get(all, "dom1"), "users");
    testrun(dom1_users);
    ov_value *again = ov_value_object();
    testrun(ov_value_object_set(again, "ldap", ov_value_true()));
    testrun(ov_value_object_set(dom1_users, "CTL_admin", again));
    testrun(ov_value_object_set(
        ov_value_object_get(dom1_users, "alice"), "ldap", ov_value_false()));
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, all));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "CTL_admin"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "alice"));
    testrun(ov_vocs_db_user_is_ldap(db, "dave"));

    all = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(all);
    dom1_users =
        ov_value_object_get(ov_value_object_get(all, "dom1"), "users");
    testrun(ov_value_object_set(
        ov_value_object_get(dom1_users, "alice"), "ldap", ov_value_true()));
    testrun(ov_vocs_db_i_replace_auth(db, all));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "alice"));
    testrun(ov_vocs_db_user_is_ldap(db, "dave"));

    // none reserved any more
    testrun(ov_vocs_db_set_ldap_reserved_users(db, NULL));
    testrun(!ov_vocs_db_user_is_ldap_reserved(db, "alice"));
    users = ov_value_object();
    testrun(ov_value_object_set(users, "ctl_admin", ov_value_object()));
    testrun(ov_vocs_db_i_ldap_filter_users(db, "dom1", users));
    testrun(NULL != ov_value_object_get(users, "ctl_admin"));
    users = ov_value_free(users);

    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_ldap_filter_roles_and_update(void) {

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(NULL != db);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "dom1",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "dom2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "alice",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom1"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "bob",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom2"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role_dom1",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom1"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role_dom2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom2"));

    ov_value *dom1 = ov_value_object_get(db->data.domains, "dom1");
    testrun(NULL != dom1);

    ov_value *roles = ov_value_object();
    testrun(NULL != roles);

    /* Null / unknown domain guards */
    testrun(!ov_vocs_db_i_ldap_filter_roles(NULL, "dom1", dom1, roles));
    testrun(!ov_vocs_db_i_ldap_filter_roles(db, NULL, dom1, roles));
    testrun(!ov_vocs_db_i_ldap_filter_roles(db, "dom1", NULL, roles));
    testrun(!ov_vocs_db_i_ldap_filter_roles(db, "dom1", dom1, NULL));
    testrun(!ov_vocs_db_i_ldap_filter_roles(db, "no_such_dom", dom1, roles));

    /* Build roles:
     * - "role_dom1": existing in dom1, members: alice (kept) + bob (foreign -> stripped)
     * - "role_new": new valid role in dom1, members: alice (kept) + ghost (stripped)
     * - "role_dom2": owned by dom2 -> dropped
     * - "../badrole": invalid ID -> dropped */
    ov_value *r1 = ov_value_object();
    ov_value *r1_users = ov_value_object();
    testrun(ov_value_object_set(r1_users, "alice", ov_value_null()));
    testrun(ov_value_object_set(r1_users, "bob", ov_value_null()));
    testrun(ov_value_object_set(r1, OV_KEY_USERS, r1_users));
    testrun(ov_value_object_set(roles, "role_dom1", r1));

    ov_value *rnew = ov_value_object();
    ov_value *rnew_users = ov_value_object();
    testrun(ov_value_object_set(rnew_users, "alice", ov_value_null()));
    testrun(ov_value_object_set(rnew_users, "ghost", ov_value_null()));
    testrun(ov_value_object_set(rnew, OV_KEY_USERS, rnew_users));
    testrun(ov_value_object_set(roles, "role_new", rnew));

    testrun(ov_value_object_set(roles, "role_dom2", ov_value_object()));
    testrun(ov_value_object_set(roles, "../badrole", ov_value_object()));

    testrun(ov_vocs_db_i_ldap_filter_roles(db, "dom1", dom1, roles));

    testrun(NULL != ov_value_object_get(roles, "role_dom1"));
    testrun(NULL != ov_value_object_get(roles, "role_new"));
    testrun(NULL == ov_value_object_get(roles, "role_dom2"));
    testrun(NULL == ov_value_object_get(roles, "../badrole"));

    ov_value *kept_r1_users = ov_value_pointer_get(roles, "/role_dom1/users");
    testrun(NULL != ov_value_object_get(kept_r1_users, "alice"));
    testrun(NULL == ov_value_object_get(kept_r1_users, "bob"));

    ov_value *kept_rnew_users = ov_value_pointer_get(roles, "/role_new/users");
    testrun(NULL != ov_value_object_get(kept_rnew_users, "alice"));
    testrun(NULL == ov_value_object_get(kept_rnew_users, "ghost"));

    /* Merge filtered roles into dom1 via ldap_update_roles */
    testrun(ldap_update_roles(db, "dom1", dom1, roles));
    testrun(NULL != ov_value_pointer_get(dom1, "/roles/role_new/users/alice"));
    testrun(NULL == ov_value_pointer_get(dom1, "/roles/role_dom2"));

    /* ov_vocs_db_ldap_import error paths: NULL db, unknown domain, bad LDAP config */
    ov_ldap_config cfg = {0};
    testrun(!ov_vocs_db_ldap_import(NULL, cfg));

    snprintf(cfg.domain, sizeof(cfg.domain), "unknown_dom");
    snprintf(cfg.pass, sizeof(cfg.pass), "secret_pw");
    testrun(!ov_vocs_db_ldap_import(db, cfg));

    snprintf(cfg.domain, sizeof(cfg.domain), "dom1");
    testrun(!ov_vocs_db_ldap_import(db, cfg));

    roles = ov_value_free(roles);
    db = ov_vocs_db_free(db);
    return testrun_log_success();
}

static void fake_reset_counters(void) {

    atomic_store(&fake.inits, 0);
    atomic_store(&fake.unbinds, 0);
    atomic_store(&fake.start_tls, 0);
    atomic_store(&fake.binds, 0);
}

/*----------------------------------------------------------------------------*/

static int check_ldap_callbacks_without_key(void) {

    ov_value *val = ov_value_json_decode("{\"users\":{\"ghost\":null}}");
    ov_value *drop = ov_value_array();
    testrun(val && drop);

    struct container_ldap c = {.drop = drop};
    testrun(collect_foreign_users(NULL, val, &c));
    testrun(collect_foreign_roles(NULL, val, &c));

    struct domain_user_check chk = {.drop = drop};
    testrun(collect_non_domain_member(NULL, val, &chk));
    testrun(0 == ov_value_array_count(drop));

    testrun(filter_role_members_to_domain(NULL, val, NULL));
    testrun(ov_value_pointer_get(val, "/users/ghost"));

    /* with a key: members which are no users of the domain are dropped */
    testrun(collect_non_domain_member("ghost", NULL, &chk));
    testrun(1 == ov_value_array_count(drop));

    ov_value *domain_users = ov_value_json_decode("{\"alice\":{}}");
    chk.domain_users = domain_users;
    testrun(collect_non_domain_member("alice", NULL, &chk));
    testrun(1 == ov_value_array_count(drop));

    testrun(filter_role_members_to_domain("role", val, domain_users));
    testrun(0 == ov_value_object_count(ov_value_object_get(val, OV_KEY_USERS)));

    // members which are no object are left alone
    testrun(ov_value_object_set(val, OV_KEY_USERS, ov_value_string("x")));
    testrun(filter_role_members_to_domain("role", val, domain_users));
    testrun(ov_value_is_string(ov_value_object_get(val, OV_KEY_USERS)));

    domain_users = ov_value_free(domain_users);
    drop = ov_value_free(drop);
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_ldap_import_of_directory(void) {

    fake_reset();

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(NULL != db);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "dom1",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "dom2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, NULL));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "alice",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom1"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "carl",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom1"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "bob",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom2"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role_dom1",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom1"));
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role_dom2",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "dom2"));
    testrun(ov_vocs_db_set_password(db, "alice", "secret"));

    /* the directory: users u1, alice, bob and "admin", roles ops (u1,
     * alice, bob) and role_dom2 (u1) */
    fake.entries[0] = (struct fake_entry){.uid = "u1"};
    fake.entries[1] = (struct fake_entry){.uid = "alice"};
    fake.entries[2] = (struct fake_entry){.uid = "bob"};
    fake.entries[3] = (struct fake_entry){.uid = "admin"};
    fake.entries[4] = (struct fake_entry){
        .cn = "ops",
        .members = {"uid=u1,ou=people", "uid=alice,ou=people",
                    "uid=bob,ou=people"}};
    fake.entries[5] = (struct fake_entry){
        .cn = "role_dom2", .members = {"uid=u1,ou=people"}};
    fake.count = 6;

    ov_ldap_config config = {0};
    strcpy(config.host, "ldap.example.org");
    strcpy(config.user, "cn=admin");
    strcpy(config.pass, "secret");
    strcpy(config.domain, "dom1");
    strcpy(config.user_dn_tree, "ou=people");
    strcpy(config.role_dn_tree, "ou=groups");
    config.roles = false;

    /* the bind is refused: nothing is imported */
    fake.bind_result = LDAP_INVALID_CREDENTIALS;
    testrun(!ov_vocs_db_ldap_import(db, config));
    testrun(1 == atomic_load(&fake.binds));
    testrun(1 == atomic_load(&fake.unbinds));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "u1"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "carl"));
    fake.bind_result = LDAP_SUCCESS;

    /* no users in the directory: nothing is imported */
    fake.count = 0;
    testrun(!ov_vocs_db_ldap_import(db, config));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "carl"));
    fake.count = 6;

    /* users only */
    fake_reset_counters();
    testrun(ov_vocs_db_ldap_import(db, config));

    testrun(0 == strcmp("ldap://ldap.example.org/", fake.url));
    testrun(0 == strcmp("cn=admin", fake.bind_dn));
    testrun(1 == atomic_load(&fake.start_tls));
    testrun(1 == atomic_load(&fake.binds));
    testrun(1 == atomic_load(&fake.unbinds));
    testrun(0 == atomic_load(&fake.alive));

    // new, kept with its password, and not listed any more
    testrun(ov_vocs_db_user_is_of_domain(db, "u1", "dom1"));
    testrun(ov_vocs_db_user_is_of_domain(db, "alice", "dom1"));
    testrun(ov_vocs_db_authenticate(db, "alice", "secret"));
    // a local user is kept, as by the import of the thread
    testrun(ov_vocs_db_user_is_of_domain(db, "carl", "dom1"));

    // the user of another domain stays there, "admin" is none of LDAP
    testrun(ov_vocs_db_user_is_of_domain(db, "bob", "dom2"));
    testrun(!ov_vocs_db_user_is_of_domain(db, "bob", "dom1"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "admin"));

    // no roles were asked for
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_ROLE, "ops"));
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_ROLE, "role_dom1"));

    /* users and roles */
    config.roles = true;
    fake_reset_counters();
    testrun(ov_vocs_db_ldap_import(db, config));
    testrun(1 == atomic_load(&fake.binds));
    testrun(1 == atomic_load(&fake.unbinds));
    testrun(0 == atomic_load(&fake.alive));

    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_ROLE, "ops"));

    ov_vocs_db_parent parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_ROLE, "ops");
    testrun(OV_VOCS_DB_SCOPE_DOMAIN == parent.scope);
    testrun(0 == strcmp("dom1", parent.id));
    ov_vocs_db_parent_clear(&parent);

    // the members are users of the domain only
    ov_value *users =
        ov_vocs_db_get_entity_key(db, OV_VOCS_DB_ROLE, "ops", OV_KEY_USERS);
    testrun(2 == ov_value_object_count(users));
    testrun(ov_value_object_get(users, "u1"));
    testrun(ov_value_object_get(users, "alice"));
    users = ov_value_free(users);

    // the role of another domain is left alone
    parent = ov_vocs_db_get_parent(db, OV_VOCS_DB_ROLE, "role_dom2");
    testrun(0 == strcmp("dom2", parent.id));
    ov_vocs_db_parent_clear(&parent);

    users = ov_vocs_db_get_entity_key(db, OV_VOCS_DB_ROLE, "role_dom2",
                                      OV_KEY_USERS);
    testrun(!ov_value_object_get(users, "u1"));
    users = ov_value_free(users);

    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_ROLE, "role_dom1"));
    testrun(ov_vocs_db_authenticate(db, "alice", "secret"));

    /* with a persistance the import is saved */
    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    char root[PATH_MAX] = "/tmp/ov_vocs_db_ldap_test.XXXXXX";
    testrun(mkdtemp(root));

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/" IMPL_AUTH_DIR "/dom1", root);

    ov_vocs_db_persistance_config pconfig = {.loop = loop, .db = db};
    strncpy(pconfig.path, root, PATH_MAX - 1);

    ov_vocs_db_persistance *persistance = ov_vocs_db_persistance_create(pconfig);
    testrun(persistance);
    testrun(ov_vocs_db_set_persistance(db, persistance));

    // a save which fails fails the import, which is done nevertheless
    fake.entries[0].uid = "u2";
    persistance->save_blocked = true;
    testrun(!ov_vocs_db_ldap_import(db, config));
    testrun(0 == persistance->active_ops);
    testrun(ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "u2"));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "u1"));
    testrun(0 != access(path, F_OK));
    persistance->save_blocked = false;

    // a persistance about to be freed is not used
    persistance->freeing = true;
    testrun(!ov_vocs_db_ldap_import(db, config));
    testrun(0 == persistance->active_ops);
    testrun(0 != access(path, F_OK));
    persistance->freeing = false;

    fake.entries[0].uid = "u3";
    testrun(ov_vocs_db_ldap_import(db, config));
    testrun(0 == persistance->active_ops);
    testrun(0 == access(path, F_OK));
    testrun(0 == atomic_load(&fake.alive));

    // what was saved is what was imported
    ov_vocs_db *copy = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(copy);
    pconfig.db = copy;

    testrun(NULL == ov_vocs_db_persistance_free(persistance));
    testrun(!db->persistance);

    persistance = ov_vocs_db_persistance_create(pconfig);
    testrun(persistance);
    testrun(ov_vocs_db_persistance_load(persistance));
    testrun(ov_vocs_db_user_is_of_domain(copy, "u3", "dom1"));
    testrun(ov_vocs_db_user_is_of_domain(copy, "alice", "dom1"));
    testrun(ov_vocs_db_user_is_of_domain(copy, "bob", "dom2"));
    testrun(!ov_vocs_db_entity_exists(copy, OV_VOCS_DB_USER, "u1"));
    testrun(!ov_vocs_db_entity_exists(copy, OV_VOCS_DB_USER, "u2"));
    testrun(ov_vocs_db_entity_exists(copy, OV_VOCS_DB_ROLE, "ops"));
    testrun(ov_vocs_db_authenticate(copy, "alice", "secret"));
    testrun(NULL == ov_vocs_db_persistance_free(persistance));
    testrun(NULL == ov_vocs_db_free(copy));

    /* roles of a domain which are none */
    ov_value *dom1 = ov_value_object_get(db->data.domains, "dom1");
    ov_value *roles = ov_value_json_decode("{\"newrole\":{}}");
    testrun(dom1 && roles);

    testrun(!ldap_update_roles(db, "no_such_dom", dom1, roles));
    testrun(!ov_value_pointer_get(dom1, "/roles/newrole"));

    ov_value *broken = ov_value_json_decode("{\"roles\":\"none\"}");
    testrun(!ldap_update_roles(db, "dom1", broken, roles));
    testrun(ov_value_is_string(ov_value_object_get(broken, OV_KEY_ROLES)));
    broken = ov_value_free(broken);

    ov_value *ldap_users = ov_value_json_decode("{\"u4\":{},\"bob\":{}}");
    testrun(!ldap_update_users(db, "no_such_dom", dom1, ldap_users));
    testrun(2 == ov_value_object_count(ldap_users));
    testrun(ldap_update_users(db, "dom1", dom1, ldap_users));
    testrun(1 == ov_value_object_count(ldap_users));
    testrun(ov_value_pointer_get(dom1, "/users/u4"));
    testrun(!ov_value_pointer_get(dom1, "/users/bob"));
    ldap_users = ov_value_free(ldap_users);
    roles = ov_value_free(roles);

    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(check_ldap_parsing);
    testrun_test(check_ldap_filter_users);
    testrun_test(check_ldap_filter_roles_and_update);
    testrun_test(check_ldap_callbacks_without_key);
    testrun_test(check_ldap_import_of_directory);
    return testrun_counter;
}

testrun_run(all_tests);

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
        @file           fuzz_vocs_db.c

        Stateful RBAC, entity, state, SIP permission, and inject/eject fuzzer
        for ov_vocs_db.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"
#include <ov_value/ov_value.h>
#include <ov_vocs_db/ov_vocs_db.h>

static const char *k_domains[] = {"dom1", "dom2"};
static const char *k_projects[] = {"proj1", "proj2"};
static const char *k_users[] = {"alice", "bob", "admin"};
static const char *k_roles[] = {"role1", "role2", "admin", "data"};
static const char *k_loops[] = {"loop1", "loop2"};

static const char *pick_id(uint8_t sel, char *dyn_buf, size_t dyn_cap,
                           const uint8_t *raw, size_t raw_len) {

    switch (sel % 8) {
    case 0:
        return k_domains[0];
    case 1:
        return k_projects[0];
    case 2:
        return k_users[0];
    case 3:
        return k_users[1];
    case 4:
        return k_roles[0];
    case 5:
        return k_loops[0];
    case 6:
        return "admin";
    default: {
        size_t n = raw_len < (dyn_cap - 1) ? raw_len : (dyn_cap - 1);
        memcpy(dyn_buf, raw, n);
        dyn_buf[n] = '\0';
        return dyn_buf;
    }
    }
}

/* Cheap password hashes (scrypt N = 1024, the least the DB takes): with
 * the default parameters each password set or checked took about half a
 * second, the fuzzer ran 2 inputs a second. */
static ov_vocs_db_config fuzz_db_config(void) {

    ov_vocs_db_config config = {0};
    config.password.params = (ov_password_hash_parameter){
        .workfactor = OV_PASSWORD_WORKFACTOR_LEGACY,
        .blocksize = 8,
        .parallel = 1,
    };
    return config;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();
    if (size < 4 || size > 4096)
        return 0;

    /* 1. Exercise JSON config parsing and direct auth/state injection */
    ov_value *json = ov_value_json_parse((const char *)data, size,
                                         ov_value_config_default(), NULL);
    if (json) {
        (void)ov_vocs_db_config_from_value(json);

        ov_vocs_db *jdb = ov_vocs_db_create(fuzz_db_config());
        FUZZ_CHECK(NULL != jdb);

        ov_value *copy = NULL;
        if (ov_value_copy((void **)&copy, json) && copy) {
            if (!ov_vocs_db_inject(jdb, OV_VOCS_DB_TYPE_AUTH, copy))
                copy = ov_value_free(copy);
        }

        ov_value *ejected = ov_vocs_db_eject(jdb, OV_VOCS_DB_TYPE_AUTH);
        if (ejected) {
            FUZZ_CHECK(ov_value_is_object(ejected));
            /* Re-injecting an ejected auth snapshot must always succeed. */
            ov_vocs_db *jdb2 = ov_vocs_db_create(fuzz_db_config());
            FUZZ_CHECK(NULL != jdb2);
            FUZZ_CHECK(ov_vocs_db_inject(jdb2, OV_VOCS_DB_TYPE_AUTH, ejected));
            jdb2 = ov_vocs_db_free(jdb2);
        }

        jdb = ov_vocs_db_free(jdb);
    }

    /* 2. Stateful opcode-driven RBAC & state machine fuzzing */
    ov_vocs_db *db = ov_vocs_db_create(fuzz_db_config());
    FUZZ_CHECK(NULL != db);

    /* Seed a base hierarchy so state, permission, layout, and admin ops hit deep paths */
    (void)ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "dom1",
                                   OV_VOCS_DB_SCOPE_DOMAIN, "dom1");
    (void)ov_vocs_db_create_entity(db, OV_VOCS_DB_PROJECT, "proj1",
                                   OV_VOCS_DB_SCOPE_DOMAIN, "dom1");
    (void)ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "alice",
                                   OV_VOCS_DB_SCOPE_DOMAIN, "dom1");
    (void)ov_vocs_db_create_entity(db, OV_VOCS_DB_ROLE, "role1",
                                   OV_VOCS_DB_SCOPE_DOMAIN, "dom1");
    (void)ov_vocs_db_create_entity(db, OV_VOCS_DB_LOOP, "loop1",
                                   OV_VOCS_DB_SCOPE_PROJECT, "proj1");

    /* Invariant: deleting the "password" key on a user MUST always be refused */
    FUZZ_CHECK(!ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_USER, "alice",
                                             "password"));

    size_t pos = 0;
    size_t steps = 0;
    char dyn[48] = {0};

    while ((pos + 3 <= size) && (steps < 32)) {
        uint8_t op = data[pos++];
        uint8_t a = data[pos++];
        uint8_t b = data[pos++];
        size_t rem = size - pos;
        size_t slice = rem > 16 ? 16 : rem;

        const char *id1 = pick_id(a, dyn, sizeof(dyn), data + pos, slice);
        const char *dom = k_domains[b % 2];
        const char *proj = k_projects[b % 2];
        const char *usr = k_users[b % 3];
        const char *rol = k_roles[b % 4];
        const char *lp = k_loops[b % 2];
        ov_vocs_db_entity ent = (ov_vocs_db_entity)(a % 5);
        ov_vocs_db_scope scope = (b & 1) ? OV_VOCS_DB_SCOPE_PROJECT
                                         : OV_VOCS_DB_SCOPE_DOMAIN;
        const char *scope_id =
            (OV_VOCS_DB_SCOPE_PROJECT == scope) ? proj : dom;

        switch (op % 18) {
        case 0:
            (void)ov_vocs_db_create_entity(db, ent, id1, scope, scope_id);
            break;
        case 1:
            (void)ov_vocs_db_delete_entity(db, ent, id1);
            break;
        case 2: {
            ov_value *e = ov_vocs_db_get_entity(db, ent, id1);
            e = ov_value_free(e);
            ov_value *d = ov_vocs_db_get_entity_domain(db, ent, id1);
            d = ov_value_free(d);
            ov_vocs_db_parent parent = ov_vocs_db_get_parent(db, ent, id1);
            (void)ov_vocs_db_parent_clear(&parent);
            break;
        }
        case 3: {
            ov_value *val = json ? json : ov_value_object();
            ov_value *errs = NULL;
            (void)ov_vocs_db_verify_entity_item(db, ent, id1, val, &errs);
            errs = ov_value_free(errs);
            (void)ov_vocs_db_update_entity_item(db, ent, id1, val, &errs);
            errs = ov_value_free(errs);
            if (!json)
                val = ov_value_free(val);
            break;
        }
        case 4: {
            char key[24] = {0};
            size_t klen = slice < (sizeof(key) - 1) ? slice : (sizeof(key) - 1);
            memcpy(key, data + pos, klen);
            ov_value *v = ov_value_string(id1);
            (void)ov_vocs_db_update_entity_key(db, ent, id1, key, v);
            v = ov_value_free(v);
            ov_value *got = ov_vocs_db_get_entity_key(db, ent, id1, key);
            got = ov_value_free(got);
            /* Security invariant: password key cannot be deleted */
            if (0 == strcmp(key, "password") && OV_VOCS_DB_USER == ent) {
                FUZZ_CHECK(!ov_vocs_db_delete_entity_key(db, ent, id1, key));
            } else {
                (void)ov_vocs_db_delete_entity_key(db, ent, id1, key);
            }
            break;
        }
        case 5:
            (void)ov_vocs_db_add_domain_admin(db, dom, usr);
            (void)ov_vocs_db_authorize_domain_admin(db, usr, dom);
            break;
        case 6:
            (void)ov_vocs_db_add_project_admin(db, proj, usr);
            (void)ov_vocs_db_authorize_project_admin(db, usr, proj);
            break;
        case 7: {
            ov_value *ad = ov_vocs_db_get_admin_domains(db, usr);
            ad = ov_value_free(ad);
            ov_value *ap = ov_vocs_db_get_admin_projects(db, usr);
            ap = ov_value_free(ap);
            (void)ov_vocs_db_authorize(db, usr, rol);
            (void)ov_vocs_db_get_permission(db, rol, lp);
            break;
        }
        case 8:
            (void)ov_vocs_db_check_id_exists(db, id1);
            (void)ov_vocs_db_check_entity_id_exists(db, ent, id1);
            (void)ov_vocs_db_entity_from_string(id1);
            break;
        case 9: {
            ov_vocs_permission perm = (ov_vocs_permission)(a % 4);
            (void)ov_vocs_db_set_state(db, usr, rol, lp, perm);
            (void)ov_vocs_db_get_state(db, usr, rol, lp);
            break;
        }
        case 10: {
            (void)ov_vocs_db_set_volume(db, usr, rol, lp, a);
            uint8_t vol = ov_vocs_db_get_volume(db, usr, rol, lp);
            FUZZ_CHECK(vol <= 100);
            break;
        }
        case 11: {
            (void)ov_vocs_db_set_recorded(db, lp, (a & 1) != 0);
            ov_value *rec = ov_vocs_db_get_recorded_loops(db);
            rec = ov_value_free(rec);
            break;
        }
        case 12: {
            ov_sip_permission sp = {
                .caller = usr,
                .callee = id1,
                .loop = lp,
            };
            if (a & 1)
                (void)ov_vocs_db_add_permission(db, sp);
            else
                (void)ov_vocs_db_remove_permission(db, sp);
            (void)ov_vocs_db_sip_allow_callout(db, lp, rol);
            (void)ov_vocs_db_sip_allow_callend(db, lp, rol);
            ov_value *sip = ov_vocs_db_get_sip(db);
            sip = ov_value_free(sip);
            break;
        }
        case 13: {
            ov_value *layout = ov_value_object();
            if (layout) {
                (void)ov_value_object_set(layout, lp, ov_value_number(a % 16));
                (void)ov_vocs_db_set_layout(db, rol, layout);
                (void)ov_vocs_db_set_keyset_layout(db, dom, id1, layout);
                layout = ov_value_free(layout);
            }
            ov_value *g1 = ov_vocs_db_get_layout(db, rol);
            g1 = ov_value_free(g1);
            ov_value *g2 = ov_vocs_db_get_keyset_layout(db, dom, id1);
            g2 = ov_value_free(g2);
            break;
        }
        case 14: {
            ov_value *ud = json ? json : ov_value_object();
            (void)ov_vocs_db_set_user_data(db, usr, ud);
            if (!json)
                ud = ov_value_free(ud);
            ov_value *got = ov_vocs_db_get_user_data(db, usr);
            got = ov_value_free(got);
            break;
        }
        case 15: {
            ov_value *ur = ov_vocs_db_get_user_roles(db, usr);
            ur = ov_value_free(ur);
            ov_value *rl = ov_vocs_db_get_role_loops(db, rol);
            rl = ov_value_free(rl);
            ov_value *url = ov_vocs_db_get_user_role_loops(db, usr, rol);
            url = ov_value_free(url);
            break;
        }
        case 16: {
            ov_value *l1 = ov_vocs_db_get_loops(db);
            l1 = ov_value_free(l1);
            ov_value *l2 = ov_vocs_db_get_all_loops(db);
            l2 = ov_value_free(l2);
            ov_value *l3 = ov_vocs_db_get_all_loops_incl_domain(db);
            l3 = ov_value_free(l3);
            (void)ov_vocs_db_get_multicast_group(db, lp);
            (void)ov_vocs_db_get_highest_port(db);
            break;
        }
        default: {
            bool known = false;
            ov_value *hash = ov_vocs_db_get_password_hash(db, usr, &known);
            hash = ov_value_free(hash);
            break;
        }
        }
        steps++;
    }

    /* Final invariant: ejected auth & state snapshots are valid objects */
    ov_value *auth_out = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    if (auth_out) {
        FUZZ_CHECK(ov_value_is_object(auth_out));
        auth_out = ov_value_free(auth_out);
    }
    ov_value *state_out = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_STATE);
    if (state_out) {
        FUZZ_CHECK(ov_value_is_object(state_out));
        state_out = ov_value_free(state_out);
    }

    db = ov_vocs_db_free(db);
    json = ov_value_free(json);
    return 0;
}

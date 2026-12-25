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
        @file           ov_auth_test.c
        @author         Markus Töpfer

        @date           2026-11-05


        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>
#include "ov_auth.c"

#include <ov_net/ov_event_loop.h>

/*----------------------------------------------------------------------------*/

struct auth_result {

    int calls;
    char uuid[64];
    ov_ldap_auth_result result;
};

/*----------------------------------------------------------------------------*/

static void auth_callback(void *userdata, const char *uuid,
                          ov_ldap_auth_result result) {

    struct auth_result *r = userdata;
    r->calls++;
    snprintf(r->uuid, sizeof(r->uuid), "%s", uuid ? uuid : "");
    r->result = result;
}

/*----------------------------------------------------------------------------*/

static ov_vocs_db *test_db(void) {

    /* A cheap hash: with the one of today, made to be slow, the logins of the
     * tests take longer than they wait for on a host with some load */
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){
        .password.params = {.workfactor = 1024, .blocksize = 8, .parallel = 1}});
    if (!db) goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_DOMAIN, "domain1",
                                  OV_VOCS_DB_SCOPE_DOMAIN, NULL))
        goto error;

    if (!ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "alice",
                                  OV_VOCS_DB_SCOPE_DOMAIN, "domain1"))
        goto error;

    if (!ov_vocs_db_set_password(db, "alice", "secret")) goto error;

    return db;
error:
    ov_vocs_db_free(db);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_value *val_from_json(const char *str) {

    return ov_value_json_decode(str);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_init_config(void) {

    testrun(!init_config(NULL));

    ov_auth_config config = {0};
    testrun(!init_config(&config));

    config.loop = (ov_event_loop *)&config;
    testrun(init_config(&config));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_auth_create(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_vocs_db *db = test_db();
    testrun(db);

    /* loop is mandatory */
    testrun(NULL == ov_auth_create((ov_auth_config){0}));
    testrun(NULL == ov_auth_create((ov_auth_config){.db = db}));

    /* db is optional, without db there is no MFA */
    ov_auth *auth = ov_auth_create((ov_auth_config){.loop = loop});
    testrun(ov_auth_cast(auth));
    testrun(NULL == auth->webauthn);
    testrun(NULL == auth->ldap);
    testrun(NULL == auth->config.db);

    ov_value *data = ov_value_object();
    testrun(data);
    testrun(NULL == ov_auth_create_mfa_registration_challenge(
                        auth, "alice", "localhost"));
    testrun(NULL ==
            ov_auth_create_mfa_login_challenge(auth, "alice", "localhost"));
    testrun(!ov_auth_register_mfa(auth, "alice", data));
    testrun(!ov_auth_authenticate_mfa(auth, "alice", data));
    data = ov_value_free(data);

    testrun(NULL == ov_auth_free(auth));

    /* with db */
    auth = ov_auth_create((ov_auth_config){.loop = loop, .db = db});
    testrun(ov_auth_cast(auth));
    testrun(MAGIC_BYTES == auth->magic_bytes);
    testrun(auth->config.loop == loop);
    testrun(auth->config.db == db);
    testrun(auth->webauthn);
    testrun(NULL == auth->ldap);
    testrun(NULL == ov_auth_free(auth));

    /* ldap configured, but not enabled */
    ov_auth_config config = {.loop = loop, .db = db};
    snprintf(config.ldap.config.host, sizeof(config.ldap.config.host), "%s",
             "127.0.0.1");
    auth = ov_auth_create(config);
    testrun(ov_auth_cast(auth));
    testrun(NULL == auth->ldap);
    testrun(NULL == ov_auth_free(auth));

    /* ldap enabled, the loop of the auth config is used for ldap */
    config.ldap.enabled = true;
    config.ldap.config.loop = NULL;
    snprintf(config.ldap.config.pass, sizeof(config.ldap.config.pass), "%s",
             "bind-secret");
    auth = ov_auth_create(config);
    testrun(ov_auth_cast(auth));
    testrun(auth->ldap);
    testrun(auth->config.ldap.enabled);

    // the bind password is kept by the ldap only
    char zero[sizeof(config.ldap.config.pass)] = {0};
    testrun(0 == memcmp(zero, auth->config.ldap.config.pass, sizeof(zero)));
    testrun(NULL == ov_auth_free(auth));

    db = ov_vocs_db_free(db);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_auth_free(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    testrun(NULL == ov_auth_free(NULL));

    /* not an auth object, returned as is */
    uint16_t other[4] = {0x1234, 0, 0, 0};
    testrun((ov_auth *)other == ov_auth_free((ov_auth *)other));

    ov_auth *auth = ov_auth_create((ov_auth_config){.loop = loop});
    testrun(auth);
    testrun(NULL == ov_auth_free(auth));

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_auth_cast(void) {

    testrun(NULL == ov_auth_cast(NULL));

    uint16_t data[4] = {0};
    testrun(NULL == ov_auth_cast(data));

    data[0] = MAGIC_BYTES + 1;
    testrun(NULL == ov_auth_cast(data));

    data[0] = MAGIC_BYTES;
    testrun((ov_auth *)data == ov_auth_cast(data));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_auth_config_from_value(void) {

    ov_auth_config config = ov_auth_config_from_value(NULL);
    testrun(NULL == config.loop);
    testrun(NULL == config.db);
    testrun(!config.ldap.enabled);
    testrun(0 == config.ldap.config.host[0]);

    /* empty object */
    ov_value *input = val_from_json("{}");
    testrun(input);
    config = ov_auth_config_from_value(input);
    testrun(!config.ldap.enabled);
    testrun(0 == config.ldap.config.host[0]);
    input = ov_value_free(input);

    /* wrapped in "auth" */
    input = val_from_json("{\"auth\":{\"ldap\":{\"enabled\":true,"
                          "\"host\":\"ldap.local\","
                          "\"user\":\"admin\","
                          "\"password\":\"pw\","
                          "\"domain\":\"example\","
                          "\"filter\":\"(uid=*)\","
                          "\"roles\":true}}}");
    testrun(input);
    config = ov_auth_config_from_value(input);
    testrun(config.ldap.enabled);
    testrun(0 == strcmp(config.ldap.config.host, "ldap.local"));
    testrun(0 == strcmp(config.ldap.config.user, "admin"));
    testrun(0 == strcmp(config.ldap.config.pass, "pw"));
    testrun(0 == strcmp(config.ldap.config.domain, "example"));
    testrun(0 == strcmp(config.ldap.config.filter, "(uid=*)"));
    testrun(config.ldap.config.roles);
    testrun(NULL == config.loop);
    testrun(NULL == config.db);
    input = ov_value_free(input);

    /* not wrapped */
    input = val_from_json("{\"ldap\":{\"enabled\":true,\"host\":\"h2\"}}");
    testrun(input);
    config = ov_auth_config_from_value(input);
    testrun(config.ldap.enabled);
    testrun(0 == strcmp(config.ldap.config.host, "h2"));
    input = ov_value_free(input);

    /* explicitly disabled */
    input = val_from_json(
        "{\"auth\":{\"ldap\":{\"enabled\":false,\"host\":\"h3\"}}}");
    testrun(input);
    config = ov_auth_config_from_value(input);
    testrun(!config.ldap.enabled);
    testrun(0 == strcmp(config.ldap.config.host, "h3"));
    input = ov_value_free(input);

    /* only the JSON literal true enables ldap */
    input = val_from_json("{\"auth\":{\"ldap\":{\"enabled\":\"true\"}}}");
    testrun(input);
    config = ov_auth_config_from_value(input);
    testrun(!config.ldap.enabled);
    input = ov_value_free(input);

    input = val_from_json("{\"auth\":{\"ldap\":{\"enabled\":1}}}");
    testrun(input);
    config = ov_auth_config_from_value(input);
    testrun(!config.ldap.enabled);
    input = ov_value_free(input);

    /* no ldap section */
    input = val_from_json("{\"auth\":{\"other\":1}}");
    testrun(input);
    config = ov_auth_config_from_value(input);
    testrun(!config.ldap.enabled);
    testrun(0 == config.ldap.config.host[0]);
    testrun(!config.webauthn.require_user_verification);
    input = ov_value_free(input);

    /* user verification of the MFA */
    input = val_from_json("{\"auth\":{\"webauthn\":"
                          "{\"require_user_verification\":true}}}");
    testrun(input);
    config = ov_auth_config_from_value(input);
    testrun(config.webauthn.require_user_verification);
    input = ov_value_free(input);

    input = val_from_json("{\"webauthn\":"
                          "{\"require_user_verification\":false}}");
    testrun(input);
    config = ov_auth_config_from_value(input);
    testrun(!config.webauthn.require_user_verification);
    input = ov_value_free(input);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_auth_authenticate_password(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_vocs_db *db = test_db();
    testrun(db);

    struct auth_result result = {0};
    ov_ldap_auth_callback cb = {.userdata = &result,
                                .callback = auth_callback};

    ov_auth *auth =
        ov_auth_create((ov_auth_config){.loop = loop, .db = db});
    testrun(auth);

    /* invalid input */
    testrun(!ov_auth_authenticate_password(NULL, "1", "alice", "secret",
                                               cb));
    testrun(!ov_auth_authenticate_password(auth, NULL, "alice", "secret",
                                               cb));
    testrun(!ov_auth_authenticate_password(auth, "1", NULL, "secret", cb));
    testrun(!ov_auth_authenticate_password(auth, "1", "alice", NULL, cb));
    testrun(0 == result.calls);

    /* correct password */
    testrun(ov_auth_authenticate_password(auth, "uuid-1", "alice",
                                              "secret", cb));
    testrun(1 == result.calls);
    testrun(0 == strcmp(result.uuid, "uuid-1"));
    testrun(OV_LDAP_AUTH_GRANTED == result.result);

    /* wrong password */
    testrun(ov_auth_authenticate_password(auth, "uuid-2", "alice",
                                              "wrong", cb));
    testrun(2 == result.calls);
    testrun(0 == strcmp(result.uuid, "uuid-2"));
    testrun(OV_LDAP_AUTH_REJECTED == result.result);

    /* empty password */
    testrun(ov_auth_authenticate_password(auth, "uuid-3", "alice", "",
                                              cb));
    testrun(3 == result.calls);
    testrun(OV_LDAP_AUTH_REJECTED == result.result);

    /* unknown user */
    testrun(ov_auth_authenticate_password(auth, "uuid-4", "bob",
                                              "secret", cb));
    testrun(4 == result.calls);
    testrun(0 == strcmp(result.uuid, "uuid-4"));
    testrun(OV_LDAP_AUTH_REJECTED == result.result);

    /* without callback the check is still performed */
    testrun(ov_auth_authenticate_password(auth, "uuid-5", "alice",
                                              "secret",
                                              (ov_ldap_auth_callback){0}));
    testrun(4 == result.calls);

    auth = ov_auth_free(auth);

    /* --- LDAP on: it checks the users it was imported with only ------- */

    ov_auth_config config = {.loop = loop, .db = db};
    config.ldap.enabled = true;
    snprintf(config.ldap.config.host, sizeof(config.ldap.config.host), "%s",
             "127.0.0.1:1");
    snprintf(config.ldap.config.user_dn_tree,
             sizeof(config.ldap.config.user_dn_tree), "%s", "ou=people");
    auth = ov_auth_create(config);
    testrun(auth && auth->ldap);

    // a local user of the domain keeps the password of the DB
    testrun(!ov_auth_uses_ldap(NULL, "alice"));
    testrun(!ov_auth_uses_ldap(auth, NULL));
    testrun(!ov_auth_uses_ldap(auth, "alice"));
    testrun(!ov_auth_uses_ldap(auth, "nobody"));
    testrun(ov_auth_authenticate_password(auth, "uuid-l1", "alice", "secret",
                                          cb));
    testrun(5 == result.calls);
    testrun(0 == strcmp(result.uuid, "uuid-l1"));
    testrun(OV_LDAP_AUTH_GRANTED == result.result);

    testrun(ov_auth_authenticate_password(auth, "uuid-l2", "alice", "wrong",
                                          cb));
    testrun(6 == result.calls);
    testrun(OV_LDAP_AUTH_REJECTED == result.result);

    // one of the import is asked at LDAP: no answer of the DB
    ov_value *all = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    ov_value *alice = ov_value_object_get(
        ov_value_object_get(ov_value_object_get(all, "domain1"), "users"),
        "alice");
    testrun(alice && ov_value_object_set(alice, "ldap", ov_value_true()));
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, all));
    testrun(ov_vocs_db_user_is_ldap(db, "alice"));
    testrun(ov_auth_uses_ldap(auth, "alice"));

    ov_auth_authenticate_password(auth, "uuid-l3", "alice", "secret", cb);
    testrun(6 == result.calls);

    /* The name is reserved (a user of the config of the service): the one
     * of LDAP imported before is dropped at once, it logged in with LDAP
     * and the rights of the user of the config until the next import */
    ov_value *with_alice = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(with_alice);
    ov_value *reserved = ov_value_array();
    testrun(ov_value_array_push(reserved, ov_value_string("ALICE")));
    testrun(ov_vocs_db_set_ldap_reserved_users(db, reserved));
    reserved = ov_value_free(reserved);
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "alice"));
    testrun(!ov_auth_uses_ldap(auth, "alice"));

    /* One of LDAP of the name in the DB again (e.g. a DB loaded): dropped
     * by the inject, never routed to LDAP */
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, with_alice));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "alice"));
    testrun(ov_vocs_db_user_is_ldap_reserved(db, "alice"));
    testrun(!ov_auth_uses_ldap(auth, "alice"));
    testrun(!ov_vocs_db_user_is_ldap_reserved(db, "bob"));
    testrun(!ov_vocs_db_user_is_ldap_reserved(NULL, "alice"));
    testrun(!ov_vocs_db_user_is_ldap_reserved(db, NULL));

    // (the request of LDAP may be ended when it is freed)
    auth = ov_auth_free(auth);
    const int calls = result.calls;

    /* no db and no ldap: no authentication possible */
    auth = ov_auth_create((ov_auth_config){.loop = loop});
    testrun(auth);
    testrun(!ov_auth_authenticate_password(auth, "uuid-6", "alice",
                                               "secret", cb));
    testrun(calls == result.calls);
    auth = ov_auth_free(auth);

    db = ov_vocs_db_free(db);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_auth_create_mfa_registration_challenge(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_auth *auth = ov_auth_create((ov_auth_config){.loop = loop});
    testrun(auth);

    testrun(NULL == ov_auth_create_mfa_registration_challenge(
                        NULL, "alice", "localhost"));
    testrun(NULL == ov_auth_create_mfa_registration_challenge(
                        auth, NULL, "localhost"));
    testrun(NULL == ov_auth_create_mfa_registration_challenge(
                        auth, "alice", NULL));

    /* without db there is no user data to bind a credential to */
    testrun(NULL == ov_auth_create_mfa_registration_challenge(
                        auth, "alice", "localhost"));

    auth = ov_auth_free(auth);

    /* with db (regression: every challenge leaked the user data) */
    ov_vocs_db *db = test_db();
    testrun(db);
    auth = ov_auth_create((ov_auth_config){.loop = loop, .db = db});
    testrun(auth);

    ov_value *c = ov_auth_create_mfa_registration_challenge(
        auth, "alice", "localhost");
    testrun(c);
    testrun(ov_value_get_string(ov_value_pointer_get(c, "/challenge")));
    testrun(0 == strcmp("localhost",
                        ov_value_get_string(ov_value_pointer_get(c, "/rp/id"))));
    testrun(0 == strcmp("alice",
                        ov_value_get_string(ov_value_pointer_get(c, "/user/name"))));
    testrun(ov_value_get_string(ov_value_pointer_get(c, "/user/id")));
    // user verification is preferred (the default of the client)
    testrun(!ov_value_pointer_get(c, "/authenticatorSelection"));
    c = ov_value_free(c);

    auth = ov_auth_free(auth);

    /* user verification required by the config: was not reachable, the
     * config of the webauthn was made here without it */
    auth = ov_auth_create((ov_auth_config){
        .loop = loop, .db = db, .webauthn.require_user_verification = true});
    testrun(auth);

    c = ov_auth_create_mfa_registration_challenge(auth, "alice", "localhost");
    testrun(c);
    const char *uv = ov_value_get_string(
        ov_value_pointer_get(c, "/authenticatorSelection/userVerification"));
    testrun(uv && (0 == strcmp("required", uv)));
    c = ov_value_free(c);

    auth = ov_auth_free(auth);
    db = ov_vocs_db_free(db);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_auth_create_mfa_login_challenge(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_auth *auth = ov_auth_create((ov_auth_config){.loop = loop});
    testrun(auth);

    testrun(NULL ==
            ov_auth_create_mfa_login_challenge(NULL, "alice", "localhost"));
    testrun(NULL ==
            ov_auth_create_mfa_login_challenge(auth, NULL, "localhost"));
    testrun(NULL ==
            ov_auth_create_mfa_login_challenge(auth, "alice", NULL));

    /* without db there are no credentials */
    testrun(NULL ==
            ov_auth_create_mfa_login_challenge(auth, "alice", "localhost"));

    auth = ov_auth_free(auth);

    /* with db, but no registered credentials */
    ov_vocs_db *db = test_db();
    testrun(db);
    auth = ov_auth_create((ov_auth_config){.loop = loop, .db = db});
    testrun(auth);
    testrun(NULL ==
            ov_auth_create_mfa_login_challenge(auth, "alice", "localhost"));
    testrun(NULL ==
            ov_auth_create_mfa_login_challenge(auth, "unknown", "localhost"));
    auth = ov_auth_free(auth);
    db = ov_vocs_db_free(db);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_auth_register_mfa(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_vocs_db *db = test_db();
    testrun(db);

    ov_auth *auth =
        ov_auth_create((ov_auth_config){.loop = loop, .db = db});
    testrun(auth);

    ov_value *data = val_from_json("{}");
    testrun(data);

    testrun(!ov_auth_register_mfa(NULL, "alice", data));
    testrun(!ov_auth_register_mfa(auth, "alice", NULL));
    testrun(!ov_auth_register_mfa(auth, NULL, data));

    /* incomplete webauthn response */
    testrun(!ov_auth_register_mfa(auth, "alice", data));
    data = ov_value_free(data);

    data = val_from_json("{\"response\":{\"clientDataJSON\":\"abc\"}}");
    testrun(data);
    testrun(!ov_auth_register_mfa(auth, "alice", data));
    data = ov_value_free(data);

    /* response for a challenge never issued */
    data = val_from_json("{\"response\":{\"clientDataJSON\":\"e30\","
                         "\"attestationObject\":\"e30\"}}");
    testrun(data);
    testrun(!ov_auth_register_mfa(auth, "alice", data));
    data = ov_value_free(data);

    auth = ov_auth_free(auth);
    db = ov_vocs_db_free(db);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_auth_authenticate_mfa(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_vocs_db *db = test_db();
    testrun(db);

    ov_auth *auth =
        ov_auth_create((ov_auth_config){.loop = loop, .db = db});
    testrun(auth);

    ov_value *data = val_from_json("{}");
    testrun(data);

    testrun(!ov_auth_authenticate_mfa(NULL, "alice", data));
    testrun(!ov_auth_authenticate_mfa(auth, "alice", NULL));
    testrun(!ov_auth_authenticate_mfa(auth, NULL, data));

    /* no key id */
    testrun(!ov_auth_authenticate_mfa(auth, "alice", data));
    data = ov_value_free(data);

    /* response for a challenge never issued
     * ("e30" is base64url of "{}") */
    data = val_from_json(
        "{\"id\":\"key\",\"response\":{\"clientDataJSON\":\"e30\"}}");
    testrun(data);
    testrun(!ov_auth_authenticate_mfa(auth, "alice", data));
    data = ov_value_free(data);

    auth = ov_auth_free(auth);
    db = ov_vocs_db_free(db);
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

int test_ov_auth_register_mfa_first(void) {

    ov_event_loop *loop =
        ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_vocs_db *db = test_db();
    testrun(db);

    ov_auth *auth = ov_auth_create((ov_auth_config){.loop = loop, .db = db});
    testrun(auth);

    ov_value *data = val_from_json("{\"response\":{\"clientDataJSON\":\"e30\","
                                   "\"attestationObject\":\"e30\"}}");
    testrun(data);

    testrun(!ov_auth_register_mfa_first(NULL, "alice", data));
    testrun(!ov_auth_register_mfa_first(auth, NULL, data));
    testrun(!ov_auth_register_mfa_first(auth, "alice", NULL));

    /* response for a challenge never issued */
    testrun(!ov_auth_register_mfa_first(auth, "alice", data));
    testrun(!ov_auth_user_has_mfa(auth, "alice"));

    /* nobody has a second factor without the auth, a name, or a db */
    testrun(!ov_auth_user_has_mfa(NULL, "alice"));
    testrun(!ov_auth_user_has_mfa(auth, NULL));

    auth = ov_auth_free(auth);

    auth = ov_auth_create((ov_auth_config){.loop = loop});
    testrun(auth);
    testrun(!ov_auth_register_mfa_first(auth, "alice", data));
    testrun(!ov_auth_register_mfa(auth, "alice", data));
    testrun(!ov_auth_authenticate_mfa(auth, "alice", data));
    testrun(!ov_auth_user_has_mfa(auth, "alice"));
    auth = ov_auth_free(auth);

    data = ov_value_free(data);
    db = ov_vocs_db_free(db);
    loop = ov_event_loop_free(loop);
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
        testrun_test(test_init_config);
        testrun_test(test_ov_auth_create);
        testrun_test(test_ov_auth_free);
        testrun_test(test_ov_auth_cast);
        testrun_test(test_ov_auth_config_from_value);
        testrun_test(test_ov_auth_authenticate_password);
        testrun_test(test_ov_auth_create_mfa_registration_challenge);
        testrun_test(test_ov_auth_create_mfa_login_challenge);
        testrun_test(test_ov_auth_register_mfa);
        testrun_test(test_ov_auth_authenticate_mfa);
        testrun_test(test_ov_auth_register_mfa_first);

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

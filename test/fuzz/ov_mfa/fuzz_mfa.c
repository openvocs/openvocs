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
        @file           fuzz_mfa.c

        Fuzzes the network-facing JSON event router and MFA session state
        machine of src/service/ov_mfa/src/ov_mfa.c (event_handle).

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#define main ov_mfa_main
#include "../../../src/service/ov_mfa/src/ov_mfa.c"
#undef main

#undef DOMAIN
#define FUZZ_MFA_DOMAIN "localhost"

static ov_event_loop *g_loop = NULL;
static ov_vocs_db *g_db = NULL;
static mfa_service g_mfa = {0};

static void init_mfa_fixture(void) {

    if (g_loop)
        return;

    g_loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 64});
    g_db = ov_vocs_db_create((ov_vocs_db_config){0});
    if (!g_loop || !g_db)
        return;

    ov_vocs_db_create_entity(g_db, OV_VOCS_DB_DOMAIN, FUZZ_MFA_DOMAIN,
                             OV_VOCS_DB_SCOPE_DOMAIN, NULL);
    ov_vocs_db_create_entity(g_db, OV_VOCS_DB_PROJECT, "p@" FUZZ_MFA_DOMAIN,
                             OV_VOCS_DB_SCOPE_DOMAIN, FUZZ_MFA_DOMAIN);
    ov_vocs_db_create_entity(g_db, OV_VOCS_DB_USER, "alice",
                             OV_VOCS_DB_SCOPE_PROJECT, "p@" FUZZ_MFA_DOMAIN);
    ov_vocs_db_create_entity(g_db, OV_VOCS_DB_USER, "bob",
                             OV_VOCS_DB_SCOPE_PROJECT, "p@" FUZZ_MFA_DOMAIN);
    ov_vocs_db_set_password(g_db, "alice", "alice-secret");
    ov_vocs_db_set_password(g_db, "bob", "bob-secret");

    ov_value *bob_data = ov_value_json_decode(
        "{\"auth\":{\"AAAA\":{\"credential_id\":\"AAAA\",\"sign_count\":0}}}");
    if (bob_data) {
        ov_vocs_db_set_user_data(g_db, "bob", bob_data);
        ov_value_free(bob_data);
    }

    g_mfa.loop = g_loop;
    g_mfa.db = g_db;
    g_mfa.auth = ov_webauthn_create(
        (ov_webauthn_config){.loop = g_loop, .db = g_db, .max_challenges = 16});
    g_mfa.sessions = ov_value_object();
    g_mfa.throttle = ov_auth_throttle_create(mfa_throttle_config());
    g_mfa.pending = ov_value_object();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();
    init_mfa_fixture();

    if (!g_loop || !g_mfa.auth || !g_mfa.sessions || !g_mfa.throttle ||
        !g_mfa.pending)
        return 0;

    if (size < 2 || size > 4096)
        return 0;

    uint8_t flags = data[0];
    ov_value *msg = ov_value_json_parse(
        (const char *)(data + 1), size - 1, ov_value_config_default(), NULL);
    if (!msg)
        return 0;

    const int sock = 7;

    /* Optionally pre-seed a valid password-authenticated session so second-
     * factor events (mfa_register_start, mfa_register, mfa_login_start,
     * mfa_login, status, logout) are reached directly. */
    if (flags & 0x01) {
        const char *user = (flags & 0x02) ? "bob" : "alice";
        ov_value *sess = ov_value_object();
        if (sess) {
            ov_value_object_set(sess, "user", ov_value_string(user));
            ov_value_object_set(sess, "domain",
                                ov_value_string(FUZZ_MFA_DOMAIN));
            ov_value_object_set(sess, "socket", ov_value_int(sock));
            ov_value_object_set(sess, "state",
                                ov_value_int((flags & 0x04)
                                                 ? SESSION_AUTHENTICATED
                                                 : SESSION_PASSWORD));
            ov_value_object_set(sess, "expires",
                                ov_value_number((double)(
                                    ov_time_get_current_time_usecs() +
                                    60000000ULL)));
            ov_value_object_set(g_mfa.sessions, "fuzz-session-token", sess);
        }
    }

    ov_value *resp = event_handle(&g_mfa, sock, FUZZ_MFA_DOMAIN, msg);
    ov_value_free(resp);

    if (flags & 0x08)
        connection_closed(&g_mfa, sock);

    /* Reset mutable per-iteration state so memory & throttle stay bounded */
    ov_value_free(g_mfa.sessions);
    g_mfa.sessions = ov_value_object();
    ov_value_free(g_mfa.pending);
    g_mfa.pending = ov_value_object();
    ov_auth_throttle_free(g_mfa.throttle);
    g_mfa.throttle = ov_auth_throttle_create(mfa_throttle_config());
    g_mfa.checks = 0;

    ov_value_free(msg);
    return 0;
}

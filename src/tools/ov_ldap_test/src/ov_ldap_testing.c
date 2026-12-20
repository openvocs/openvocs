/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ldap_test.c
        @author         Markus Töpfer

        @date           2022-03-07


        ------------------------------------------------------------------------
*/

#include <ov_base/ov_utils.h>
#include <ov_net/ov_event_loop.h>
#include <ov_ldap/ov_ldap.h>
#include <ov_ldap/ov_ldap_import.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct dummy_userdata {

    int id;
    ov_event_loop *loop;
    bool granted;
};

/*----------------------------------------------------------------------------*/

static void dummy_callback(void *userdata, const char *uuid,
                           ov_ldap_auth_result res) {

    struct dummy_userdata *data = userdata;

    const char *str = "rejected";
    if (OV_LDAP_AUTH_GRANTED == res)
        str = "granted";

    fprintf(stderr, "AUTH %s %s\n", uuid, str);

    // the loop ran forever after the answer
    data->granted = (OV_LDAP_AUTH_GRANTED == res);
    ov_event_loop_stop(data->loop);
    return;
}

/*----------------------------------------------------------------------------*/

static void print_usage(FILE *out, const char *name) {

    fprintf(out,
            "usage: %s HOST USER_DN_TREE USER\n\n"
            "Test of the authentication of USER (below USER_DN_TREE) by "
            "ov_ldap at the\nLDAP server at HOST, e.g.\n\n"
            "    %s ldap.example.org ou=people,dc=example,dc=org jdoe\n\n"
            "The password is read from the first line of stdin, not echoed "
            "on a terminal.\n",
            name, name);
}

/*----------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    struct dummy_userdata userdata = {0};
    ov_ldap *ldap = NULL;
    ov_event_loop *loop = NULL;
    char *pw = NULL;

    if ((argc > 1) &&
        ((0 == strcmp(argv[1], "-h")) || (0 == strcmp(argv[1], "--help")))) {

        print_usage(stdout, argv[0]);
        return EXIT_SUCCESS;
    }

    if ((argc != 4) || ('-' == argv[1][0])) {
        print_usage(stderr, argv[0]);
        return EXIT_FAILURE;
    }

    const char *user = argv[3];

    ov_ldap_config config = {0};

    if ((strlen(argv[1]) >= sizeof(config.host)) ||
        (strlen(argv[2]) >= sizeof(config.user_dn_tree))) {

        fprintf(stderr, "HOST or USER_DN_TREE too long\n");
        return EXIT_FAILURE;
    }

    snprintf(config.host, sizeof(config.host), "%s", argv[1]);
    snprintf(config.user_dn_tree, sizeof(config.user_dn_tree), "%s", argv[2]);

    pw = ov_ldap_import_read_secret(stdin);

    if (!pw) {
        fprintf(stderr, "no password read from stdin\n");
        goto error;
    }

    loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    if (!loop)
        goto error;

    userdata.loop = loop;
    config.loop = loop;

    ldap = ov_ldap_create(config);
    if (!ldap)
        goto error;

    // a request which failed was waited for forever
    if (!ov_ldap_authenticate_password(
            ldap, user, pw, "1-2-3-4",
            (ov_ldap_auth_callback){.userdata = &userdata,
                                    .callback = dummy_callback})) {

        fprintf(stderr, "failed to request authentication\n");
        goto error;
    }

    loop->run(loop, OV_RUN_MAX);

    ov_ldap_import_free_secret(pw);
    ldap = ov_ldap_free(ldap);
    loop = ov_event_loop_free(loop);
    return userdata.granted ? EXIT_SUCCESS : EXIT_FAILURE;
error:
    ov_ldap_import_free_secret(pw);
    ov_ldap_free(ldap);
    ov_event_loop_free(loop);
    return EXIT_FAILURE;
}

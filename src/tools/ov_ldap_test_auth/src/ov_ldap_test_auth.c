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
        @file           ov_ldap_test_auth.c
        @author         Markus Töpfer

        @date           2022-03-04


        ------------------------------------------------------------------------
*/

#include <lber.h>
#include <ldap.h>
#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_utils.h>
#include <ov_ldap/ov_ldap_import.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool authenticate_user(const char *host, const char *dn, char *pw) {

    int version = LDAP_VERSION3;
    LDAPMessage *res = NULL;
    LDAP *ld = NULL;
    int msgid = 0;
    struct timeval zerotime;
    int err = 0;
    int result = 0;

    char server[OV_HOST_NAME_MAX + 16] = {0};
    int len = snprintf(server, sizeof(server), "ldap://%s", host);

    if ((len < 0) || ((size_t)len >= sizeof(server))) {
        fprintf(stderr, "host too long: %s\n", host);
        goto error;
    }

    struct berval cred = (struct berval){.bv_len = strlen(pw), .bv_val = pw};

    zerotime.tv_sec = zerotime.tv_usec = 0L;

    /* initialize the server */

    err = ldap_initialize(&ld, server);

    if (err != LDAP_SUCCESS) {

        fprintf(stderr, "ldap_initialize(): %s\n", ldap_err2string(err));
        goto error;
    }

    err = ldap_set_option(ld, LDAP_OPT_PROTOCOL_VERSION, &version);

    if (err != LDAP_SUCCESS) {

        fprintf(stderr, "ldap_set_option(PROTOCOL_VERSION): %s\n",
                ldap_err2string(err));
        goto error;
    };

    struct timeval timeout = {.tv_sec = 3};

    err = ldap_set_option(ld, LDAP_OPT_NETWORK_TIMEOUT, &timeout);
    if (err != LDAP_SUCCESS) {

        fprintf(stderr, "ldap_set_option(NETWORK_TIMEOUT): %s\n",
                ldap_err2string(err));
        goto error;
    };

    /* Print out an informational message. */
    printf("Binding to server %s:%d as %s\n", host, LDAP_PORT, dn);

    err = ldap_sasl_bind(ld, dn, LDAP_SASL_SIMPLE, &cred, NULL, NULL, &msgid);

    if (err != LDAP_SUCCESS) {

        // there is no request to wait for
        fprintf(stderr, "ldap_sasl_bind(): %s\n", ldap_err2string(err));
        goto error;
    }

    err = ldap_result(ld, msgid, 0, &timeout, &res);

    switch (err) {
    case -1:

        ldap_get_option(ld, LDAP_OPT_RESULT_CODE, &err);
        fprintf(stderr, "ldap_result(): %s\n", ldap_err2string(err));
        goto error;

    case 0:

        fprintf(stderr, "ldap_result(): timeout expired\n");
        ldap_abandon_ext(ld, msgid, NULL, NULL);
        goto error;

    default:
        break;
    };

    // frees res
    err = ldap_parse_result(ld, res, &result, NULL, NULL, NULL, NULL, 1);
    res = NULL;

    if (err != LDAP_SUCCESS) {

        fprintf(stderr, "ldap_parse_result(): %s\n", ldap_err2string(err));
        goto error;
    };

    if (result != LDAP_SUCCESS) {

        fprintf(stderr, "ldap bind: %s\n", ldap_err2string(result));
        goto error;
    };

    fprintf(stdout, "authentication success\n");

    ldap_unbind_ext_s(ld, NULL, NULL);
    return true;

error:

    if (res)
        ldap_msgfree(res);

    if (ld)
        ldap_unbind_ext_s(ld, NULL, NULL);

    return false;
}

/*----------------------------------------------------------------------------*/

static LDAP *bind_to_ldap(const char *host, const char *dn, char *pw) {

    int version = LDAP_VERSION3;
    LDAP *ld = NULL;
    LDAPMessage *res = NULL;
    int msgid = 0;
    int err = 0;
    int result = 0;

    char server[OV_HOST_NAME_MAX + 16] = {0};
    int len = snprintf(server, sizeof(server), "ldap://%s", host);

    if ((len < 0) || ((size_t)len >= sizeof(server))) {
        fprintf(stderr, "host too long: %s\n", host);
        goto error;
    }

    struct berval cred = (struct berval){.bv_len = strlen(pw), .bv_val = pw};

    /* initialize the server */

    err = ldap_initialize(&ld, server);

    if (err != LDAP_SUCCESS) {

        fprintf(stderr, "ldap_initialize(): %s\n", ldap_err2string(err));
        goto error;
    }

    err = ldap_set_option(ld, LDAP_OPT_PROTOCOL_VERSION, &version);

    if (err != LDAP_SUCCESS) {

        fprintf(stderr, "ldap_set_option(PROTOCOL_VERSION): %s\n",
                ldap_err2string(err));
        goto error;
    };

    struct timeval timeout = {.tv_sec = 3};

    err = ldap_set_option(ld, LDAP_OPT_NETWORK_TIMEOUT, &timeout);
    if (err != LDAP_SUCCESS) {

        fprintf(stderr, "ldap_set_option(NETWORK_TIMEOUT): %s\n",
                ldap_err2string(err));
        goto error;
    };

    printf("binding to server %s:%d as %s\n", host, LDAP_PORT, dn);

    err = ldap_sasl_bind(ld, dn, LDAP_SASL_SIMPLE, &cred, NULL, NULL, &msgid);

    if (err != LDAP_SUCCESS) {

        // there is no request to wait for
        fprintf(stderr, "ldap_sasl_bind(): %s\n", ldap_err2string(err));
        goto error;
    }

    err = ldap_result(ld, msgid, 0, &timeout, &res);

    switch (err) {
    case -1:

        ldap_get_option(ld, LDAP_OPT_RESULT_CODE, &err);
        fprintf(stderr, "ldap_result(): %s\n", ldap_err2string(err));
        goto error;

    case 0:

        fprintf(stderr, "ldap_result(): timeout expired\n");
        ldap_abandon_ext(ld, msgid, NULL, NULL);
        goto error;

    default:
        break;
    };

    // frees res
    err = ldap_parse_result(ld, res, &result, NULL, NULL, NULL, NULL, 1);
    res = NULL;

    if (err != LDAP_SUCCESS) {

        fprintf(stderr, "ldap_parse_result(): %s\n", ldap_err2string(err));
        goto error;
    };

    if (result != LDAP_SUCCESS) {

        fprintf(stderr, "ldap bind: %s\n", ldap_err2string(result));
        goto error;
    };

    fprintf(stdout, "authentication success\n");

    return ld;
error:
    if (res)
        ldap_msgfree(res);
    if (ld)
        ldap_unbind_ext_s(ld, NULL, NULL);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/*
static bool get_user_parameter(const char *host){
*/
/*
    Commandline search:

    ldapsearch -x -H "ldap://<host>"
    -D cn=admin,dc=openvocs,dc=org
    -W -b "dc=openvocs,dc=org"
    '(&(objectClass=posixAccount))' cn sn uid

*/
/*
    char *base = "dc=openvocs,dc=org";
    char *filter = "(&(objectClass=posixAccount))";

    char *attrs[4] = { 0 };

    attrs[0] = "cn";
    attrs[1] = "sn";
    attrs[2] = "uid";
    attrs[3] = NULL;


    LDAPMessage *res = NULL;
    LDAP *ld = bind_to_ldap(host);
    if (!ld)
        goto error;

    int err = 0;

    struct timeval  timeout = {
        .tv_sec = 3
    };

    err = ldap_search_ext_s(
        ld,                         // LDAP            * ld
        base,                       // char            * base
        LDAP_SCOPE_SUBTREE,         // int               scope
        filter,                     // char            * filter
        attrs,                       // char            * attrs[]
        0,                          // int               attrsonly
        NULL,                       // LDAPControl    ** serverctrls
        NULL,                       // LDAPControl    ** clientctrls
        &timeout,                   // struct timeval  * timeout
        0,                          // int               sizelimit
        &res                        // LDAPMessage    ** res
    );

    if (err != LDAP_SUCCESS){
        fprintf(stderr, "ldap_search_ext_s(): %s\n", ldap_err2string(err));
        goto error;
    };

    if (!(ldap_count_entries(ld, res))){
        printf("0 entries found.\n");
        goto error;

    };
    printf("# %i entries found.\n", ldap_count_entries(ld, res));

    // loops through entries, attributes, and values
    LDAPMessage *entry = ldap_first_entry(ld, res);
    while((entry))
    {
        char *dn = ldap_get_dn(ld, entry);
        fprintf(stderr, "dn: %s\n", dn);
        ldap_memfree(dn);

        BerElement *ber = NULL;

        char *attribute = ldap_first_attribute(ld, entry, &ber);
        while((attribute))
        {
            struct berval **vals = ldap_get_values_len(ld, entry, attribute);
            for(int pos = 0; pos < ldap_count_values_len(vals); pos++){
                printf("%s: %s\n", attribute, vals[pos]->bv_val);
                //ldap_value_free_len(vals);
                attribute = ldap_next_attribute(ld, entry, ber);
            }
        };
        ber_free(ber, 0);

        printf("\n");

        LDAPMessage* new_entry = ldap_next_entry(ld, entry);
        ldap_memfree(entry);
        entry = new_entry;
   };



    ldap_unbind_ext_s(ld, NULL, NULL);
    return true;
error:
    if (res)
        ldap_msgfree(res);
    if (ld)
        ldap_unbind_ext_s(ld, NULL, NULL);
    return false;
}
*/
/*----------------------------------------------------------------------------*/

static char *entry_value(LDAP *ld, LDAPMessage *entry, const char *attr) {

    /* The first value of attr, NULL without one. An entry without some
     * attribute crashed the program. */

    char *str = NULL;
    struct berval **vals = ldap_get_values_len(ld, entry, attr);

    if (vals && vals[0] && vals[0]->bv_val &&
        !memchr(vals[0]->bv_val, 0, vals[0]->bv_len))
        str = strndup(vals[0]->bv_val, vals[0]->bv_len);

    ldap_value_free_len(vals);
    return str;
}

/*----------------------------------------------------------------------------*/

static bool get_all_users(const char *host, const char *dn, char *pw,
                          const char *base) {

    /*
        Commandline search:

        ldapsearch -x -H "ldap://<host>"
        -D cn=admin,dc=openvocs,dc=org
        -W -b "dc=openvocs,dc=org"
        '(&(objectClass=posixAccount))' cn sn uid

    */

    char *filter = "(&(objectClass=posixAccount))";

    char *attrs[4] = {0};

    attrs[0] = "cn";
    attrs[1] = "sn";
    attrs[2] = "uid";
    attrs[3] = NULL;

    LDAPMessage *res = NULL;
    ov_value *users = NULL;
    LDAP *ld = bind_to_ldap(host, dn, pw);
    if (!ld)
        goto error;

    int err = 0;

    struct timeval timeout = {.tv_sec = 3};

    err = ldap_search_ext_s(ld,                 // LDAP            * ld
                            base,               // char            * base
                            LDAP_SCOPE_SUBTREE, // int               scope
                            filter,             // char            * filter
                            attrs,              // char            * attrs[]
                            0,                  // int               attrsonly
                            NULL,               // LDAPControl    ** serverctrls
                            NULL,               // LDAPControl    ** clientctrls
                            &timeout,           // struct timeval  * timeout
                            0,                  // int               sizelimit
                            &res                // LDAPMessage    ** res
    );

    if (err != LDAP_SUCCESS) {
        fprintf(stderr, "ldap_search_ext_s(): %s\n", ldap_err2string(err));
        goto error;
    };

    if (0 >= ldap_count_entries(ld, res)) {
        printf("0 entries found.\n");
        goto error;
    };
    printf("# %i entries found.\n", ldap_count_entries(ld, res));

    users = ov_value_object();

    char name[255] = {0};

    // loops through entries
    LDAPMessage *entry = ldap_first_entry(ld, res);
    while ((entry)) {
        char *dn = ldap_get_dn(ld, entry);
        fprintf(stderr, "dn: %s\n", dn ? dn : "-");
        ldap_memfree(dn);

        char *surname = entry_value(ld, entry, "sn");
        char *forename = entry_value(ld, entry, "cn");
        char *uid = entry_value(ld, entry, "uid");

        if (uid) {

            snprintf(name, sizeof(name), "%s %s", forename ? forename : "",
                     surname ? surname : "");

            ov_value *out = ov_value_object();
            ov_value *val = ov_value_string(uid);

            if (!ov_value_object_set(out, OV_KEY_ID, val))
                val = ov_value_free(val);

            val = ov_value_string(name);

            if (!ov_value_object_set(out, OV_KEY_NAME, val))
                val = ov_value_free(val);

            if (!ov_value_object_set(users, uid, out))
                out = ov_value_free(out);

        } else {

            fprintf(stderr, "entry without uid skipped\n");
        }

        free(surname);
        free(forename);
        free(uid);

        printf("\n");

        /* The entries are part of res and freed with it: freeing one
         * with ldap_memfree corrupted the heap. */
        entry = ldap_next_entry(ld, entry);
    };

    char *str = ov_value_json_encode(users);
    fprintf(stdout, "%s\n", str ? str : "");
    str = ov_data_pointer_free(str);

    users = ov_value_free(users);
    ldap_msgfree(res);
    ldap_unbind_ext_s(ld, NULL, NULL);
    return true;
error:
    ov_value_free(users);
    if (res)
        ldap_msgfree(res);
    if (ld)
        ldap_unbind_ext_s(ld, NULL, NULL);
    return false;
}

/*----------------------------------------------------------------------------*/

static void print_usage(FILE *out, const char *name) {

    fprintf(out,
            "usage: %s HOST USER_DN ADMIN_DN BASE\n\n"
            "Test of a bind as USER_DN, and of a bind as ADMIN_DN with a "
            "search for the\nposix accounts below BASE, at the LDAP server "
            "at HOST, e.g.\n\n"
            "    %s ldap.example.org uid=jdoe,ou=people,dc=example,dc=org \\\n"
            "        cn=admin,dc=example,dc=org dc=example,dc=org\n\n"
            "The passwords are read from stdin, not echoed on a terminal: "
            "the first line is\nthe one of USER_DN, the second line the one "
            "of ADMIN_DN.\n",
            name, name);
}

/*----------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    char *user_pw = NULL;
    char *admin_pw = NULL;
    int retval = EXIT_FAILURE;

    if ((argc > 1) &&
        ((0 == strcmp(argv[1], "-h")) || (0 == strcmp(argv[1], "--help")))) {

        print_usage(stdout, argv[0]);
        return EXIT_SUCCESS;
    }

    if ((argc != 5) || ('-' == argv[1][0])) {
        print_usage(stderr, argv[0]);
        return EXIT_FAILURE;
    }

    const char *host = argv[1];
    const char *user_dn = argv[2];
    const char *admin_dn = argv[3];
    const char *base = argv[4];

    fprintf(stderr, "password of %s\n", user_dn);
    user_pw = ov_ldap_import_read_secret(stdin);

    fprintf(stderr, "password of %s\n", admin_dn);
    admin_pw = ov_ldap_import_read_secret(stdin);

    if (!user_pw || !admin_pw) {
        fprintf(stderr, "two passwords are required, read from stdin\n");
        goto error;
    }

    if (!authenticate_user(host, user_dn, user_pw))
        goto error;

    if (!get_all_users(host, admin_dn, admin_pw, base))
        goto error;

    retval = EXIT_SUCCESS;
error:
    ov_ldap_import_free_secret(user_pw);
    ov_ldap_import_free_secret(admin_pw);
    return retval;
}

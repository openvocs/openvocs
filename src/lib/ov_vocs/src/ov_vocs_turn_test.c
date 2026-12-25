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
        @file           ov_vocs_turn_test.c
        @author         Markus Töpfer
        @date           2026-12-17

        ------------------------------------------------------------------------
*/
#include "ov_vocs_turn.c"

#include <ov_test/ov_test.h>

#include <stdio.h>
#include <unistd.h>

#define SECRET_FILE "/tmp/ov_vocs_turn_test_secret"

/* The vector of ov_turn_server (ov_turn_server_auth_test.c), which checks the
 * credential:
 *
 *      printf '2000000000:alice' |
 *          openssl dgst -sha1 -hmac north -binary | base64 */
#define VECTOR_USERNAME "2000000000:alice"
#define VECTOR_CREDENTIAL "uoDL/AHil9mhKpZV8sTerU3VXBM="

/*----------------------------------------------------------------------------*/

static bool write_file(const char *content, mode_t mode) {

    FILE *file = fopen(SECRET_FILE, "w");
    if (!file) return false;
    bool ok = (EOF != fputs(content, file));
    ok = (0 == fclose(file)) && ok;
    return ok && (0 == chmod(SECRET_FILE, mode));
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_turn_config_from_value(void) {

    ov_vocs_turn_config config = ov_vocs_turn_config_from_value(NULL);
    testrun(0 == config.secret.path[0]);
    testrun(0 == config.ttl);
    testrun(0 == config.urls);
    testrun(!ov_vocs_turn_enabled(&config));
    testrun(!ov_vocs_turn_enabled(NULL));

    ov_value *val = ov_value_json_decode(
        "{\"secret\":{\"path\":\"/etc/secret\"},\"ttl\":3600,"
        "\"urls\":[\"turn:192.0.2.1:3478\","
        "\"turns:turn.example.org:5349?transport=tcp\"]}");
    testrun(val);
    config = ov_vocs_turn_config_from_value(val);
    testrun(0 == strcmp("/etc/secret", config.secret.path));
    testrun(3600 == config.ttl);
    testrun(2 == config.urls);
    testrun(0 == strcmp("turn:192.0.2.1:3478", config.url[0]));
    testrun(0 ==
            strcmp("turns:turn.example.org:5349?transport=tcp", config.url[1]));
    testrun(ov_vocs_turn_enabled(&config));
    val = ov_value_free(val);

    // one url as string, default ttl
    val = ov_value_json_decode("{\"secret\":{\"path\":\"/etc/secret\"},"
                               "\"urls\":\"turn:192.0.2.1:3478\"}");
    config = ov_vocs_turn_config_from_value(val);
    testrun(0 == config.ttl);
    testrun(1 == config.urls);
    testrun(ov_vocs_turn_enabled(&config));
    val = ov_value_free(val);

    // ttl within its bounds, invalid ones: the default
    val = ov_value_json_decode("{\"ttl\":1}");
    config = ov_vocs_turn_config_from_value(val);
    testrun(OV_VOCS_TURN_TTL_MIN == config.ttl);
    val = ov_value_free(val);

    val = ov_value_json_decode("{\"ttl\":100000000}");
    config = ov_vocs_turn_config_from_value(val);
    testrun(OV_VOCS_TURN_TTL_MAX == config.ttl);
    val = ov_value_free(val);

    val = ov_value_json_decode("{\"ttl\":-1}");
    config = ov_vocs_turn_config_from_value(val);
    testrun(0 == config.ttl);
    val = ov_value_free(val);

    val = ov_value_json_decode("{\"ttl\":\"1 day\"}");
    config = ov_vocs_turn_config_from_value(val);
    testrun(0 == config.ttl);
    val = ov_value_free(val);

    // without secret or urls: not enabled
    val = ov_value_json_decode("{\"urls\":[\"turn:192.0.2.1:3478\"]}");
    config = ov_vocs_turn_config_from_value(val);
    testrun(1 == config.urls);
    testrun(!ov_vocs_turn_enabled(&config));
    val = ov_value_free(val);

    val = ov_value_json_decode("{\"secret\":{\"path\":\"/etc/secret\"},"
                               "\"urls\":[]}");
    config = ov_vocs_turn_config_from_value(val);
    testrun(!ov_vocs_turn_enabled(&config));
    val = ov_value_free(val);

    val = ov_value_json_decode("{\"secret\":\"/etc/secret\","
                               "\"urls\":[\"turn:192.0.2.1:3478\"]}");
    config = ov_vocs_turn_config_from_value(val);
    testrun(0 == config.secret.path[0]);
    testrun(!ov_vocs_turn_enabled(&config));
    val = ov_value_free(val);

    val = ov_value_json_decode("[1]");
    config = ov_vocs_turn_config_from_value(val);
    testrun(!ov_vocs_turn_enabled(&config));
    val = ov_value_free(val);

    // urls: not strings, too long, too many are left out
    char url[OV_VOCS_TURN_URL_MAX + 1] = {0};
    memset(url, 'a', sizeof(url) - 1);
    val = ov_value_json_decode("{\"secret\":{\"path\":\"/etc/secret\"},"
                               "\"urls\":[1,\"\",\"turn:a\"]}");
    testrun(ov_value_array_push(ov_value_object_get(val, "urls"),
                                ov_value_string(url)));
    for (size_t i = 0; i < OV_VOCS_TURN_URLS_MAX + 2; i++)
        testrun(ov_value_array_push(ov_value_object_get(val, "urls"),
                                    ov_value_string("turn:b")));
    config = ov_vocs_turn_config_from_value(val);
    testrun(OV_VOCS_TURN_URLS_MAX == config.urls);
    testrun(0 == strcmp("turn:a", config.url[0]));
    testrun(0 == strcmp("turn:b", config.url[1]));
    val = ov_value_free(val);

    // path too long: none
    char path[PATH_MAX + 1] = {0};
    memset(path, 'a', sizeof(path) - 1);
    val = ov_value_json_decode("{\"secret\":{},\"urls\":[\"turn:a\"]}");
    testrun(ov_value_object_set(ov_value_object_get(val, "secret"), "path",
                                ov_value_string(path)));
    config = ov_vocs_turn_config_from_value(val);
    testrun(0 == config.secret.path[0]);
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_turn_credential(void) {

    char username[OV_VOCS_TURN_USERNAME_MAX];
    char credential[OV_VOCS_TURN_CREDENTIAL_MAX];

    testrun(ov_vocs_turn_credential("north", "alice", 2000000000, username,
                                    credential));
    testrun(0 == strcmp(VECTOR_USERNAME, username));
    testrun(0 == strcmp(VECTOR_CREDENTIAL, credential));

    // without a name: "<end>:", accepted by ov_turn_server as well
    testrun(ov_vocs_turn_credential("north", "", 2000000000, username,
                                    credential));
    testrun(0 == strcmp("2000000000:", username));
    testrun(0 == strcmp("HQ5bCwSGgU1oRz32hEyvfM1YKRE=", credential));

    // another secret, another credential
    testrun(ov_vocs_turn_credential("south", "alice", 2000000000, username,
                                    credential));
    testrun(0 == strcmp(VECTOR_USERNAME, username));
    testrun(0 != strcmp(VECTOR_CREDENTIAL, credential));

    testrun(!ov_vocs_turn_credential(NULL, "alice", 1, username, credential));
    testrun(0 == username[0]);
    testrun(0 == credential[0]);
    testrun(!ov_vocs_turn_credential("", "alice", 1, username, credential));
    testrun(!ov_vocs_turn_credential("north", NULL, 1, username, credential));
    testrun(!ov_vocs_turn_credential("north", "alice", 1, NULL, credential));
    testrun(!ov_vocs_turn_credential("north", "alice", 1, username, NULL));

    // the longest name STUN allows, and one more
    char user[OV_VOCS_TURN_USERNAME_MAX] = {0};
    memset(user, 'u', OV_VOCS_TURN_USERNAME_MAX - 1 - strlen("2000000000:"));
    testrun(ov_vocs_turn_credential("north", user, 2000000000, username,
                                    credential));
    testrun(OV_VOCS_TURN_USERNAME_MAX - 1 == strlen(username));
    user[strlen(user)] = 'u';
    testrun(!ov_vocs_turn_credential("north", user, 2000000000, username,
                                     credential));
    testrun(0 == username[0]);
    testrun(0 == credential[0]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_turn_ice_servers(void) {

    ov_vocs_turn_config config = {.secret.path = SECRET_FILE,
                                  .urls = 2,
                                  .url = {"turn:192.0.2.1:3478",
                                          "turns:turn.example.org:5349"}};

    unlink(SECRET_FILE);

    testrun(!ov_vocs_turn_ice_servers(NULL, "alice", 1));
    testrun(!ov_vocs_turn_ice_servers(&config, NULL, 1));

    // no file
    ov_vocs_turn_check(&config);
    testrun(!ov_vocs_turn_ice_servers(&config, "alice", 1));

    // empty secret
    testrun(write_file("\n", 0600));
    testrun(!ov_vocs_turn_ice_servers(&config, "alice", 1));

    // the first line only, a loose mode is used (with a warning)
    testrun(write_file("north\r\nsouth\n", 0644));
    ov_vocs_turn_check(&config);

    config.ttl = 3600;
    ov_value *out = ov_vocs_turn_ice_servers(&config, "alice", 1999996400);
    testrun(out);

    testrun(1 == ov_value_array_count(ov_value_object_get(out, "ice_servers")));
    testrun(0 == strcmp(VECTOR_USERNAME,
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/ice_servers/0/username"))));
    testrun(0 == strcmp(VECTOR_CREDENTIAL,
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/ice_servers/0/credential"))));
    testrun(2 == ov_value_array_count(
                     ov_value_pointer_get(out, "/ice_servers/0/urls")));
    testrun(0 == strcmp("turns:turn.example.org:5349",
                        ov_value_get_string(ov_value_pointer_get(
                            out, "/ice_servers/0/urls/1"))));

    uint64_t number = 0;
    testrun(ov_value_get_uint64(ov_value_object_get(out, "ttl"), UINT64_MAX,
                                &number));
    testrun(3600 == number);
    testrun(ov_value_get_uint64(ov_value_object_get(out, "expires"),
                                UINT64_MAX, &number));
    testrun(2000000000 == number);
    out = ov_value_free(out);

    // default ttl
    config.ttl = 0;
    out = ov_vocs_turn_ice_servers(&config, "alice", 1000);
    testrun(ov_value_get_uint64(ov_value_object_get(out, "expires"),
                                UINT64_MAX, &number));
    testrun(1000 + OV_VOCS_TURN_TTL_DEFAULT == number);
    out = ov_value_free(out);

    // up to 2045 bytes, a longer file is no secret
    char text[2047 + 1];
    memset(text, 'x', sizeof(text));
    text[2046] = 0;
    testrun(write_file(text, 0600));
    testrun(!ov_vocs_turn_ice_servers(&config, "alice", 1000));
    text[2045] = 0;
    testrun(write_file(text, 0600));
    out = ov_vocs_turn_ice_servers(&config, "alice", 1000);
    testrun(out);
    out = ov_value_free(out);

    // a link is followed. No directory, or FIFO (which would wait for a writer for ever)
    testrun(write_file("north\n", 0600));
    unlink(SECRET_FILE "_link");
    testrun(0 == symlink(SECRET_FILE, SECRET_FILE "_link"));
    strcpy(config.secret.path, SECRET_FILE "_link");
    out = ov_vocs_turn_ice_servers(&config, "alice", 1000);
    testrun(out);
    out = ov_value_free(out);
    unlink(SECRET_FILE "_link");
    strcpy(config.secret.path, "/tmp");
    testrun(!ov_vocs_turn_ice_servers(&config, "alice", 1000));
    strcpy(config.secret.path, SECRET_FILE "_link");
    testrun(0 == mkfifo(SECRET_FILE "_link", 0600));
    testrun(!ov_vocs_turn_ice_servers(&config, "alice", 1000));
    unlink(SECRET_FILE "_link");
    strcpy(config.secret.path, SECRET_FILE);

    // overflow guard
    config.ttl = 3600;
    testrun(!ov_vocs_turn_ice_servers(&config, "alice", UINT64_MAX));
    testrun(!ov_vocs_turn_ice_servers(&config, "alice", UINT64_MAX - 3599));

    // not enabled
    config.urls = 0;
    testrun(!ov_vocs_turn_ice_servers(&config, "alice", 1000));

    unlink(SECRET_FILE);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_vocs_turn_config_from_value);
    testrun_test(test_ov_vocs_turn_credential);
    testrun_test(test_ov_vocs_turn_ice_servers);

    return testrun_counter;
}

testrun_run(all_tests);

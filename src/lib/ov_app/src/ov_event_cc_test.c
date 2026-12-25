/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_event_cc_test.c
        @author         Töpfer, Markus

        @date           2026-08-24


        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>
#include "ov_event_cc.c"
#include <stdlib.h>
#include <string.h>
#include <ov_base/ov_time.h>
#include <ctype.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_case(void){

        testrun(1 == 1);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#include <ov_net/ov_socket.h>
#include <errno.h>

static void run_loop(ov_event_loop *loop, uint64_t msec){

        uint64_t end = ov_time_get_current_time_usecs() + msec * 1000;

        while (ov_time_get_current_time_usecs() < end)
                loop->run(loop, 10 * 1000);
}

/*----------------------------------------------------------------------------*/

/* accept all connections waiting at the listener,
 * returns the number, the last one in *last (others are closed) */
static size_t accept_all(int listener, int *last){

        size_t count = 0;

        while (true) {

                int socket = accept(listener, NULL, NULL);
                if (socket < 0) break;

                count++;

                if (last){
                        if (-1 != *last) close(*last);
                        *last = socket;
                } else {
                        close(socket);
                }
        }

        return count;
}

/*----------------------------------------------------------------------------*/

static bool wait_connected(ov_event_loop *loop, ov_event_cc *cc){

        for (size_t i = 0; i < 1000; i++){

                if (-1 != cc->socket) return true;
                loop->run(loop, 10 * 1000);
        }

        return false;
}

/*----------------------------------------------------------------------------*/

int check_free_forgets_reconnect(void){

        /* The connection of a cc is one with auto reconnect. A cc freed
         * closed its socket, which queued the reconnect within the io:
         * the io connected again and called back with the freed cc
         * (heap-use-after-free, seen with AddressSanitizer). */

        ov_event_loop *loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
        testrun(loop);

        ov_io *io = ov_io_create((ov_io_config){
            .loop = loop,
            .limits.reconnect_interval_usec = 200 * 1000});
        testrun(io);

        ov_socket_configuration address = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

        int server = ov_socket_create(address, false, NULL);
        testrun(-1 < server);
        testrun(ov_socket_ensure_nonblocking(server));

        ov_event_cc *cc = ov_event_cc_create(
            (ov_event_cc_config){.loop = loop, .io = io, .name = "test"});
        testrun(cc);

        testrun(ov_event_cc_connect(
            cc, (ov_io_socket_config){.socket = address}));

        testrun(wait_connected(loop, cc));
        testrun(1 == accept_all(server, NULL));

        testrun(NULL == ov_event_cc_free(cc));

        // some reconnect intervals: nobody connects for the cc
        run_loop(loop, 2500);
        testrun(0 == accept_all(server, NULL));

        /* A cc which was never connected (nobody listens) is one the io
         * tries to connect, too */

        ov_socket_configuration nobody = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

        cc = ov_event_cc_create(
            (ov_event_cc_config){.loop = loop, .io = io, .name = "test"});
        testrun(cc);

        testrun(ov_event_cc_connect(
            cc, (ov_io_socket_config){.socket = nobody}));

        run_loop(loop, 500);
        testrun(-1 == cc->socket);
        testrun(NULL == ov_event_cc_free(cc));

        // a connect a thread is busy with is finished, its result is dropped
        run_loop(loop, 100);

        int late = ov_socket_create(nobody, false, NULL);
        testrun(-1 < late);
        testrun(ov_socket_ensure_nonblocking(late));

        run_loop(loop, 2500);
        testrun(0 == accept_all(late, NULL));

        close(late);
        close(server);

        testrun(NULL == ov_io_free(io));
        testrun(NULL == ov_event_loop_free(loop));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_connect_twice(void){

        /* A second connect closed the socket of the first connection, the
         * reconnect of the first one stayed: the cc was connected twice. */

        ov_event_loop *loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
        testrun(loop);

        ov_io *io = ov_io_create((ov_io_config){
            .loop = loop,
            .limits.reconnect_interval_usec = 200 * 1000});
        testrun(io);

        ov_socket_configuration first = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

        int server_first = ov_socket_create(first, false, NULL);
        testrun(-1 < server_first);
        testrun(ov_socket_ensure_nonblocking(server_first));

        ov_socket_configuration second = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

        int server_second = ov_socket_create(second, false, NULL);
        testrun(-1 < server_second);
        testrun(ov_socket_ensure_nonblocking(server_second));

        ov_event_cc *cc = ov_event_cc_create(
            (ov_event_cc_config){.loop = loop, .io = io, .name = "test"});
        testrun(cc);

        testrun(ov_event_cc_connect(
            cc, (ov_io_socket_config){.socket = first}));

        testrun(wait_connected(loop, cc));
        testrun(1 == accept_all(server_first, NULL));

        testrun(ov_event_cc_connect(
            cc, (ov_io_socket_config){.socket = second}));

        testrun(-1 == cc->socket);
        testrun(wait_connected(loop, cc));

        run_loop(loop, 2500);

        testrun(1 == accept_all(server_second, NULL));
        testrun(0 == accept_all(server_first, NULL));

        /* The io is freed before the cc: the cc does not use it any
         * more. */

        testrun(NULL == ov_io_free(io));
        testrun(-1 == cc->socket);
        testrun(NULL == cc->config.io);
        testrun(!ov_event_cc_connect(
            cc, (ov_io_socket_config){.socket = first}));
        testrun(NULL == ov_event_cc_free(cc));

        close(server_first);
        close(server_second);

        testrun(NULL == ov_event_loop_free(loop));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_event_cc_redact(void){

        const char *in =
            "{\"event\":\"login\","
            "\"parameter\":{\"user\":\"name\",\"password\":\"secret1\"},"
            "\"request\":{\"parameter\":{\"Password\":\"secret2\","
            "\"PASSWORD\":{\"x\":\"secret3\"},\"password\":\"secret4\"}},"
            "\"list\":[1,{\"password\":\"secret5\"},[],{}],"
            "\"empty\":{}}";

        ov_value *msg = ov_value_json_parse(in, strlen(in), ov_value_config_default(), NULL);
        testrun(msg);

        testrun(NULL == ov_event_cc_redact(NULL));

        ov_value *out = ov_event_cc_redact(msg);
        testrun(out);

        char *str = ov_value_json_encode(out);
        testrun(str);
        testrun(NULL == strstr(str, "secret"));
        str = ov_data_pointer_free(str);

        testrun(0 == strcmp(OV_EVENT_CC_REDACTED,
            ov_value_get_string(ov_value_pointer_get(out, "/parameter/password"))));
        testrun(0 == strcmp(OV_EVENT_CC_REDACTED,
            ov_value_get_string(
                ov_value_pointer_get(out, "/request/parameter/password"))));
        testrun(0 == strcmp(OV_EVENT_CC_REDACTED,
            ov_value_get_string(
                ov_value_pointer_get(out, "/request/parameter/Password"))));
        testrun(0 == strcmp(OV_EVENT_CC_REDACTED,
            ov_value_get_string(
                ov_value_pointer_get(out, "/request/parameter/PASSWORD"))));
        testrun(0 == strcmp(OV_EVENT_CC_REDACTED,
            ov_value_get_string(ov_value_pointer_get(out, "/list/1/password"))));

        // everything else is copied
        testrun(0 == strcmp("name",
            ov_value_get_string(ov_value_pointer_get(out, "/parameter/user"))));
        testrun(0 == strcmp("login", ov_value_api_get_event(out)));
        testrun(4 == ov_value_array_count(ov_value_pointer_get(out, "/list")));
        testrun(ov_value_is_object(ov_value_pointer_get(out, "/empty")));

        // the message itself is not changed
        testrun(0 == strcmp("secret1",
            ov_value_get_string(ov_value_pointer_get(msg, "/parameter/password"))));

        out = ov_value_free(out);
        msg = ov_value_free(msg);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_log_without_password(void){

        /* Each message of an app was copied to the cc connection, the
         * logins with their passwords included. */

        ov_event_loop *loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
        testrun(loop);

        ov_io *io = ov_io_create((ov_io_config){.loop = loop});
        testrun(io);

        ov_socket_configuration address = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

        int server = ov_socket_create(address, false, NULL);
        testrun(-1 < server);
        testrun(ov_socket_ensure_nonblocking(server));

        ov_event_cc *cc = ov_event_cc_create(
            (ov_event_cc_config){.loop = loop, .io = io, .name = "test"});
        testrun(cc);

        testrun(ov_event_cc_connect(
            cc, (ov_io_socket_config){.socket = address}));

        testrun(wait_connected(loop, cc));

        int remote = -1;
        testrun(1 == accept_all(server, &remote));
        testrun(ov_socket_ensure_nonblocking(remote));

        const char *in =
            "{\"event\":\"broker_login\","
            "\"parameter\":{\"password\":\"secret\"}}";

        ov_value *msg = ov_value_json_parse(in, strlen(in), ov_value_config_default(), NULL);
        testrun(msg);

        testrun(ov_event_cc_log(cc, 5, msg));
        msg = ov_value_free(msg);

        char buffer[4096] = {0};
        size_t used = 0;

        for (size_t i = 0; i < 100; i++){

                loop->run(loop, 10 * 1000);

                ssize_t bytes = recv(remote, buffer + used,
                                     sizeof(buffer) - used - 1, 0);

                if (bytes > 0) used += (size_t) bytes;

                if (strstr(buffer, "cc_log") && strstr(buffer, "socket"))
                        break;
        }

        testrun(strstr(buffer, "cc_log"));
        testrun(strstr(buffer, "broker_login"));
        testrun(strstr(buffer, OV_EVENT_CC_REDACTED));
        testrun(NULL == strstr(buffer, "secret"));

        close(remote);
        close(server);

        testrun(NULL == ov_event_cc_free(cc));
        testrun(NULL == ov_io_free(io));
        testrun(NULL == ov_event_loop_free(loop));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

/* next JSON value received at socket, NULL if there is none */
static ov_value *receive_json(ov_event_loop *loop, int socket){

        char buffer[8192] = {0};
        size_t used = 0;

        for (size_t i = 0; i < 100; i++){

                loop->run(loop, 10 * 1000);

                ssize_t bytes = recv(socket, buffer + used,
                                     sizeof(buffer) - used - 1, 0);

                if (bytes > 0) used += (size_t) bytes;
                if (0 == used) continue;

                ov_value *out = ov_value_json_parse(
                    buffer, used, ov_value_config_default(), NULL);

                if (out) return out;
        }

        return NULL;
}

/*----------------------------------------------------------------------------*/

/* true if the peer closed the connection of socket */
static bool wait_closed(ov_event_loop *loop, int socket){

        char byte = 0;

        for (size_t i = 0; i < 100; i++){

                loop->run(loop, 10 * 1000);

                ssize_t bytes = recv(socket, &byte, 1, 0);

                if (0 == bytes) return true;
                if ((bytes < 0) && (ECONNRESET == errno)) return true;
        }

        return false;
}

/*----------------------------------------------------------------------------*/

int check_create_and_cast(void){

        ov_event_loop *loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
        testrun(loop);

        ov_io *io = ov_io_create((ov_io_config){.loop = loop});
        testrun(io);

        testrun(!init_config(NULL));
        testrun(NULL == ov_event_cc_create((ov_event_cc_config){0}));
        testrun(NULL == ov_event_cc_create((ov_event_cc_config){.loop = loop}));
        testrun(NULL == ov_event_cc_create((ov_event_cc_config){.io = io}));

        // without name: APP
        ov_event_cc *cc = ov_event_cc_create(
            (ov_event_cc_config){.loop = loop, .io = io});
        testrun(cc);
        testrun(0 == strcmp(cc->config.name, "APP"));
        testrun(-1 == cc->socket);
        testrun(ov_id_valid(cc->id));
        testrun(getpid() == cc->pid);
        testrun(1 == ov_dict_count(cc->events));
        testrun(ov_dict_get(cc->events, "register"));

        uint16_t other = 0x1234;
        testrun(NULL == ov_event_cc_cast(NULL));
        testrun(NULL == ov_event_cc_cast(&other));
        testrun(cc == ov_event_cc_cast(cc));

        // something else is not freed
        testrun((void*) &other == (void*) ov_event_cc_free((ov_event_cc*) &other));
        testrun(0x1234 == other);
        testrun(NULL == ov_event_cc_free(NULL));

        testrun(!register_events(NULL));
        testrun(!register_event(NULL, "name", event_register));
        testrun(!register_event(cc, NULL, event_register));
        testrun(!register_event(cc, "name", NULL));
        testrun(1 == ov_dict_count(cc->events));
        testrun(register_event(cc, "name", event_register));

        // a value which never ends is not buffered beyond the limit
        {
                size_t big_len = OV_EVENT_CC_MAX_JSON_BYTES + 1;
                uint8_t *big = malloc(big_len);
                testrun(big);
                memset(big, 'x', big_len);
                memcpy(big, "{\"a\":\"", 6);
                testrun(cb_io(cc, 77, NULL, (ov_memory_pointer){
                    .start = big, .length = 1024}));
                testrun(!cb_io(cc, 77, NULL, (ov_memory_pointer){
                    .start = big + 1024, .length = big_len - 1024}));
                free(big);
        }
        testrun(2 == ov_dict_count(cc->events));

        // callbacks of the io with something else as userdata
        testrun(!cb_io(&other, 1, NULL, (ov_memory_pointer){0}));
        testrun(!cb_io(NULL, 1, NULL, (ov_memory_pointer){0}));

        // not connected: nothing is logged
        ov_value *msg = ov_value_api_message_create("some", NULL, 0);
        testrun(msg);
        testrun(!ov_event_cc_connect(NULL, (ov_io_socket_config){0}));
        testrun(!ov_event_cc_log(NULL, 1, msg));
        testrun(!ov_event_cc_log(cc, 1, NULL));
        testrun(!ov_event_cc_log(cc, 1, msg));

        // "connected", but the io is gone
        cc->socket = 5;
        ov_io *stored = cc->config.io;
        cc->config.io = NULL;
        testrun(!ov_event_cc_log(cc, 1, msg));
        cc->config.io = stored;
        cc->socket = -1;

        msg = ov_value_free(msg);

        // the callbacks of the connection for some other socket
        cc->socket = 5;
        cb_io_close(cc, 6);
        testrun(5 == cc->socket);
        cb_io_close(&other, 5);
        testrun(5 == cc->socket);
        cb_io_close(cc, 5);
        testrun(-1 == cc->socket);

        cb_io_connected(&other, 7);
        testrun(-1 == cc->socket);

        io_freed(&other);
        testrun(io == cc->config.io);

        testrun(NULL == ov_event_cc_free(cc));
        testrun(NULL == ov_io_free(io));
        testrun(NULL == ov_event_loop_free(loop));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_redact_keys(void){

        const char *keys[] = {
            "password", "pass", "session", "secret", "token", "credential",
            "authorization", "cookie", "totp", "otp", "api_key",
            "private_key", "challenge", "signature", "ice-pwd",
            "PASS", "Session", "SeCrEt", "TOKEN", "Credential",
            "AUTHORIZATION", "Cookie", "TOTP", "Otp", "API_KEY",
            "Private_Key", "CHALLENGE", "Signature"};

        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++){

                ov_value *msg = ov_value_object();
                ov_value *inner = ov_value_object();
                testrun(ov_value_object_set(
                    inner, keys[i], ov_value_string("hidden")));
                testrun(ov_value_object_set(
                    inner, "user", ov_value_string("name")));
                testrun(ov_value_object_set(msg, "parameter", inner));

                ov_value *out = ov_event_cc_redact(msg);
                testrun(out);

                const ov_value *par = ov_value_object_get(out, "parameter");
                testrun(2 == ov_value_object_count(par));
                testrun(0 == strcmp(OV_EVENT_CC_REDACTED,
                    ov_value_get_string(ov_value_object_get(par, keys[i]))));
                testrun(0 == strcmp("name",
                    ov_value_get_string(ov_value_object_get(par, "user"))));

                out = ov_value_free(out);
                msg = ov_value_free(msg);
        }

        // keys which only contain one of the names are kept
        const char *kept[] = {
            "passwords", "pas", "sessions", "tokens", "otps", "key",
            "api", "private", "sign", "auth", "user"};

        for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++){

                ov_value *msg = ov_value_object();
                testrun(ov_value_object_set(
                    msg, kept[i], ov_value_string("visible")));

                ov_value *out = ov_event_cc_redact(msg);
                testrun(out);
                testrun(0 == strcmp("visible",
                    ov_value_get_string(ov_value_object_get(out, kept[i]))));

                out = ov_value_free(out);
                msg = ov_value_free(msg);
        }

        // within an SDP
        ov_value *sdp = ov_value_json_decode(
            "{\"sdp\":\"v=0\\r\\na=ice-ufrag:u1\\r\\na=ice-pwd:abc/+1\\r\\n"
            "m=audio\\r\\na=ice-pwd:xy\",\"list\":[\"ice-pwd:z\"]}");
        testrun(sdp);
        ov_value *clean = ov_event_cc_redact(sdp);
        testrun(clean);
        testrun(0 == strcmp("v=0\r\na=ice-ufrag:u1\r\na=ice-pwd:******\r\n"
                            "m=audio\r\na=ice-pwd:**",
                            ov_value_get_string(
                                ov_value_object_get(clean, "sdp"))));
        testrun(0 == strcmp("ice-pwd:*", ov_value_get_string(
                                ov_value_pointer_get(clean, "/list/0"))));
        // the message itself is not changed
        testrun(strstr(ov_value_get_string(ov_value_object_get(sdp, "sdp")),
                       "abc/+1"));
        clean = ov_value_free(clean);
        sdp = ov_value_free(sdp);

        // whatever the value is: redacted. A redacted one stays as it is.
        const char *in =
            "{\"token\":12345,\"secret\":{\"a\":[1,2,3]},\"cookie\":null,"
            "\"otp\":true,\"signature\":[\"a\",\"b\"],"
            "\"password\":\"" OV_EVENT_CC_REDACTED "\","
            "\"number\":1,\"flag\":false,\"nothing\":null}";

        ov_value *msg = ov_value_json_parse(
            in, strlen(in), ov_value_config_default(), NULL);
        testrun(msg);

        ov_value *out = ov_event_cc_redact(msg);
        testrun(out);
        testrun(9 == ov_value_object_count(out));

        const char *redacted[] = {
            "token", "secret", "cookie", "otp", "signature", "password"};

        for (size_t i = 0; i < sizeof(redacted) / sizeof(redacted[0]); i++){

                testrun(0 == strcmp(OV_EVENT_CC_REDACTED,
                    ov_value_get_string(
                        ov_value_object_get(out, redacted[i]))));
        }

        testrun(1 == ov_value_get_number(ov_value_object_get(out, "number")));
        testrun(ov_value_is_false(ov_value_object_get(out, "flag")));
        testrun(ov_value_is_null(ov_value_object_get(out, "nothing")));

        out = ov_value_free(out);
        msg = ov_value_free(msg);

        // not an object
        msg = ov_value_string("password");
        out = ov_event_cc_redact(msg);
        testrun(out);
        testrun(0 == strcmp("password", ov_value_get_string(out)));
        out = ov_value_free(out);
        msg = ov_value_free(msg);

        in = "[{\"token\":\"hidden\"},[{\"pass\":\"hidden\"}],\"token\",3]";
        msg = ov_value_json_parse(
            in, strlen(in), ov_value_config_default(), NULL);
        testrun(msg);
        out = ov_event_cc_redact(msg);
        testrun(out);
        testrun(4 == ov_value_array_count(out));
        testrun(0 == strcmp(OV_EVENT_CC_REDACTED,
            ov_value_get_string(ov_value_pointer_get(out, "/0/token"))));
        testrun(0 == strcmp(OV_EVENT_CC_REDACTED,
            ov_value_get_string(ov_value_pointer_get(out, "/1/0/pass"))));
        testrun(0 == strcmp("token",
            ov_value_get_string(ov_value_pointer_get(out, "/2"))));
        out = ov_value_free(out);
        msg = ov_value_free(msg);

        /* Nested up to some depth only: something nested deeper might hide
         * a password, so nothing of it is given out. */

        for (size_t depth = IMPL_REDACT_MAX_DEPTH - 1;
             depth <= IMPL_REDACT_MAX_DEPTH + 2; depth++){

                // depth objects below the top level object
                ov_value *top = ov_value_object();
                ov_value *current = top;

                for (size_t i = 0; i < depth; i++){

                        ov_value *next = (i % 2) ? ov_value_object()
                                                 : ov_value_array();
                        testrun(next);

                        if (ov_value_is_object(current)){
                                testrun(ov_value_object_set(
                                    current, "next", next));
                        } else {
                                testrun(ov_value_array_push(current, next));
                        }

                        current = next;
                }

                out = ov_event_cc_redact(top);

                if (depth <= IMPL_REDACT_MAX_DEPTH){
                        testrun(out);
                } else {
                        testrun(NULL == out);
                }

                out = ov_value_free(out);
                top = ov_value_free(top);
        }

        /* Many of them within one object: not one walk for each */
        msg = ov_value_object();
        const char *const word = "authorization";

        for (size_t i = 0; i < 8192; i++){

                char key[20] = {0};
                for (size_t n = 0; word[n]; n++)
                        key[n] = (i >> n) & 1 ? (char)toupper(word[n]) : word[n];

                testrun(ov_value_object_set(msg, key, ov_value_string("hidden")));
        }

        testrun(8192 == ov_value_object_count(msg));
        const uint64_t start = ov_time_get_current_time_usecs();
        out = ov_event_cc_redact(msg);
        testrun(out);
        testrun(ov_time_get_current_time_usecs() - start < 1000000);
        testrun(8192 == ov_value_object_count(out));
        char *json = ov_value_json_encode(out);
        testrun(json);
        testrun(!strstr(json, "hidden"));
        free(json);
        out = ov_value_free(out);
        msg = ov_value_free(msg);

        // helpers
        struct container_redact c = {.ok = true};
        testrun(redact_object_item(NULL, NULL, &c));
        testrun(c.ok);
        testrun(NULL == c.secrets);
        testrun(redact_value(NULL, 0));
        testrun(redact_value(NULL, IMPL_REDACT_MAX_DEPTH + 1));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_connection_messages(void){

        ov_event_loop *loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
        testrun(loop);

        ov_io *io = ov_io_create((ov_io_config){
            .loop = loop,
            .limits.reconnect_interval_usec = 100 * 1000});
        testrun(io);

        ov_socket_configuration address = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

        int server = ov_socket_create(address, false, NULL);
        testrun(-1 < server);
        testrun(ov_socket_ensure_nonblocking(server));

        ov_event_cc *cc = ov_event_cc_create(
            (ov_event_cc_config){.loop = loop, .io = io, .name = "myname"});
        testrun(cc);

        testrun(ov_event_cc_connect(
            cc, (ov_io_socket_config){.socket = address}));

        testrun(wait_connected(loop, cc));

        int remote = -1;
        testrun(1 == accept_all(server, &remote));
        testrun(ov_socket_ensure_nonblocking(remote));

        // the cc registers itself once connected
        ov_value *msg = receive_json(loop, remote);
        testrun(msg);
        testrun(0 == strcmp("register", ov_value_api_get_event(msg)));
        testrun(0 == strcmp("myname", ov_value_get_string(
            ov_value_pointer_get(msg, "/parameter/name"))));
        testrun(0 == strcmp(cc->id, ov_value_get_string(
            ov_value_pointer_get(msg, "/parameter/uuid"))));
        testrun(getpid() == (pid_t) ov_value_get_number(
            ov_value_pointer_get(msg, "/parameter/pid")));
        msg = ov_value_free(msg);

        // a message logged: who logged it, at which socket, and the message
        const char *in =
            "{\"event\":\"login\",\"uuid\":\"1-2-3\","
            "\"parameter\":{\"user\":\"name\",\"token\":\"hidden\"}}";

        ov_value *logged = ov_value_json_parse(
            in, strlen(in), ov_value_config_default(), NULL);
        testrun(logged);
        testrun(ov_event_cc_log(cc, 42, logged));
        logged = ov_value_free(logged);

        msg = receive_json(loop, remote);
        testrun(msg);
        testrun(0 == strcmp("cc_log", ov_value_api_get_event(msg)));
        testrun(0 == strcmp("myname", ov_value_get_string(
            ov_value_pointer_get(msg, "/parameter/name"))));
        testrun(0 == strcmp(cc->id, ov_value_get_string(
            ov_value_pointer_get(msg, "/parameter/uuid"))));
        testrun(getpid() == (pid_t) ov_value_get_number(
            ov_value_pointer_get(msg, "/parameter/pid")));
        testrun(42 == ov_value_get_number(
            ov_value_pointer_get(msg, "/parameter/socket")));
        testrun(0 == strcmp("login", ov_value_get_string(
            ov_value_pointer_get(msg, "/parameter/message/event"))));
        testrun(0 == strcmp("1-2-3", ov_value_get_string(
            ov_value_pointer_get(msg, "/parameter/message/uuid"))));
        testrun(0 == strcmp("name", ov_value_get_string(
            ov_value_pointer_get(msg, "/parameter/message/parameter/user"))));
        testrun(0 == strcmp(OV_EVENT_CC_REDACTED, ov_value_get_string(
            ov_value_pointer_get(msg, "/parameter/message/parameter/token"))));
        msg = ov_value_free(msg);

        // a message nested too deep is not logged at all
        ov_value *deep = ov_value_object();
        ov_value *current = deep;
        for (size_t i = 0; i < IMPL_REDACT_MAX_DEPTH + 2; i++){
                ov_value *next = ov_value_object();
                testrun(ov_value_object_set(current, "next", next));
                current = next;
        }
        testrun(!ov_event_cc_log(cc, 42, deep));
        deep = ov_value_free(deep);

        /* Events of the remote: known and unknown ones are consumed, the
         * connection stays. */

        const char *known = "{\"event\":\"register\",\"uuid\":\"1\"}";
        const char *unknown = "{\"event\":\"unknown\",\"uuid\":\"2\"}";
        const char *no_event = "{\"uuid\":\"3\"}";

        int connection = cc->socket;

        testrun((ssize_t) strlen(known) ==
                send(remote, known, strlen(known), 0));
        testrun((ssize_t) strlen(unknown) ==
                send(remote, unknown, strlen(unknown), 0));
        testrun((ssize_t) strlen(no_event) ==
                send(remote, no_event, strlen(no_event), 0));

        run_loop(loop, 50);
        testrun(connection == cc->socket);
        testrun(0 == accept_all(server, NULL));

        // nothing is answered
        char byte = 0;
        testrun(0 > recv(remote, &byte, 1, 0));

        /* Something which is no JSON: the connection is closed by the cc
         * (and opened again, it is one with auto reconnect). */

        const char *garbage = "}}}} no json at all";
        testrun((ssize_t) strlen(garbage) ==
                send(remote, garbage, strlen(garbage), 0));

        testrun(wait_closed(loop, remote));
        close(remote);
        remote = -1;

        size_t accepted = 0;
        for (uint64_t start_ = ov_time_get_current_time_usecs();
             (0 == accepted) &&
             (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);){
                loop->run(loop, 10 * 1000);
                accepted = accept_all(server, &remote);
        }

        testrun(1 == accepted);
        testrun(wait_connected(loop, cc));
        testrun(ov_socket_ensure_nonblocking(remote));

        msg = receive_json(loop, remote);
        testrun(msg);
        testrun(0 == strcmp("register", ov_value_api_get_event(msg)));
        testrun(0 == strcmp(cc->id, ov_value_get_string(
            ov_value_pointer_get(msg, "/parameter/uuid"))));
        msg = ov_value_free(msg);

        /* The remote closes: the cc is not connected any more, nothing is
         * logged */

        close(server);
        close(remote);

        for (uint64_t start_ = ov_time_get_current_time_usecs();
             (-1 != cc->socket) &&
             (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
                loop->run(loop, 10 * 1000);

        testrun(-1 == cc->socket);

        msg = ov_value_api_message_create("some", NULL, 0);
        testrun(!ov_event_cc_log(cc, 1, msg));
        msg = ov_value_free(msg);

        testrun(NULL == ov_event_cc_free(cc));
        testrun(NULL == ov_io_free(io));
        testrun(NULL == ov_event_loop_free(loop));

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
        testrun_test(test_case);
        testrun_test(test_ov_event_cc_redact);
        testrun_test(check_log_without_password);
        testrun_test(check_free_forgets_reconnect);
        testrun_test(check_connect_twice);
        testrun_test(check_create_and_cast);
        testrun_test(check_redact_keys);
        testrun_test(check_connection_messages);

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

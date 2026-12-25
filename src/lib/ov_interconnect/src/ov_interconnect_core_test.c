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
        @file           ov_interconnect_core_test.c
        @author         Töpfer, Markus

        @date           2026-01-15

        Unit tests for ov_interconnect_core.c.

        ------------------------------------------------------------------------
*/
#include "ov_interconnect_core.c"
#include "ov_interconnect_session_internal.h"
#include "ov_interconnect_test_helper.h"

/*----------------------------------------------------------------------------*/

/* One loop, right into the loops of the instance */
static bool load_loop(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    ov_interconnect *self = ov_interconnect_cast(data);
    if (!self)
        return false;

    return load_loop_into(self, self->loops, key, val);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_interconnect_create(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));
    testrun(loop);
    testrun(io);
    testrun(ov_interconnect_cast(self));

    testrun(self->dtls);
    testrun(self->app.signaling);
    testrun(self->app.mixer);
    testrun(self->app.cc);
    testrun(self->session.by_signaling);
    testrun(self->session.by_media_remote);
    testrun(self->loops);
    testrun(self->registered);
    testrun(self->peers);
    testrun(self->mixers);
    testrun(0 < self->socket.signaling);
    testrun(0 < self->socket.media);
    testrun(0 < self->socket.mixer);

    // no cc socket without config of it
    testrun(-1 == self->socket.cc);

    testrun(0 == strcmp(self->config.mixer_process.binary,
                        OV_INTERCONNECT_MIXER_BINARY));

    ov_interconnect_config config = self->config;

    testrun(NULL == ov_interconnect_free(self));

    // whatever is missing or invalid: no instance

    ov_interconnect_config invalid = config;
    invalid.loop = NULL;
    testrun(!ov_interconnect_create(invalid));

    invalid = config;
    invalid.io = NULL;
    testrun(!ov_interconnect_create(invalid));

    invalid = config;
    invalid.name[0] = 0;
    testrun(!ov_interconnect_create(invalid));

    invalid = config;
    invalid.password[0] = 0;
    testrun(!ov_interconnect_create(invalid));

    invalid = config;
    memset(invalid.password, 'x', sizeof(invalid.password));
    testrun(!ov_interconnect_create(invalid));

    invalid = config;
    memset(invalid.name, 'x', sizeof(invalid.name));
    testrun(!ov_interconnect_create(invalid));

    invalid = config;
    invalid.socket.signaling.host[0] = 0;
    testrun(!ov_interconnect_create(invalid));

    invalid = config;
    invalid.socket.media.host[0] = 0;
    testrun(!ov_interconnect_create(invalid));

    invalid = config;
    invalid.socket.mixer.host[0] = 0;
    testrun(!ov_interconnect_create(invalid));

    invalid = config;
    invalid.volume = 101;
    testrun(!ov_interconnect_create(invalid));

    // TLS client without CA
    invalid = config;
    invalid.socket.client = true;
    invalid.tls.client.ca.file[0] = 0;
    testrun(!ov_interconnect_create(invalid));

    // no password file of the mixers: each local process could be a mixer
    invalid = config;
    invalid.mixer_process.password[0] = 0;
    testrun(!ov_interconnect_create(invalid));

    invalid = config;
    strcpy(invalid.mixer_process.password, "/nonexistent/password");
    testrun(!ov_interconnect_create(invalid));

    // processes to start, but no binary: it ran without any mixer
    invalid = config;
    invalid.mixer_process.disabled = false;
    strcpy(invalid.mixer_process.binary, "/nonexistent/ov_cc_mixer");
    testrun(!ov_interconnect_create(invalid));

    // cc socket configured, but not to be opened
    invalid = config;
    invalid.socket.cc =
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"};
    testrun(!ov_interconnect_create(invalid));

    // mixer socket on non-loopback plain TCP is refused without plaintext
    invalid = config;
    invalid.socket.mixer =
        (ov_socket_configuration){.type = TCP, .host = "192.0.2.1", .port = 11609};
    invalid.plaintext = false;
    testrun(!ov_interconnect_create(invalid));

    // symlinked mixer password file is refused
    char pw_link[128] = {0};
    snprintf(pw_link, sizeof(pw_link), "/tmp/ov_ic_core_pw_link_%i", getpid());
    unlink(pw_link);
    testrun(0 == symlink(config.mixer_process.password, pw_link));
    invalid = config;
    snprintf(invalid.mixer_process.password,
             sizeof(invalid.mixer_process.password), "%s", pw_link);
    testrun(!ov_interconnect_create(invalid));
    unlink(pw_link);

    // the sockets are free again
    self = ov_interconnect_create(config);
    testrun(self);
    testrun(ov_interconnect_is_encrypted(self));
    testrun(NULL == ov_interconnect_free(self));

    // encryption cannot be switched off
    invalid = config;
    invalid.encryption = false;
    self = ov_interconnect_create(invalid);
    testrun(self);
    testrun(self->config.encryption);
    testrun(ov_interconnect_is_encrypted(self));

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_interconnect_free(NULL));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_interconnect_config_from_value(void) {

    char long_string[OV_INTERCONNECT_PASSWORD_MAX + 10] = {0};
    memset(long_string, 'x', sizeof(long_string) - 1);

    ov_interconnect_config config = ov_interconnect_config_from_value(NULL);
    testrun(0 == config.name[0]);
    testrun(0 == config.socket.signaling.host[0]);

    const char *str =
        "{\"interconnect\":{"
        "\"name\":\"name\","
        "\"password\":\"secret\","
        "\"socket\":{"
        "\"client\":true,"
        "\"signaling\":{\"host\":\"127.0.0.1\",\"type\":\"TLS\",\"port\":1},"
        "\"media\":{\"host\":\"127.0.0.2\",\"type\":\"UDP\",\"port\":2},"
        "\"internal\":{\"host\":\"127.0.0.3\",\"type\":\"UDP\",\"port\":3},"
        "\"mixer\":{\"host\":\"127.0.0.4\",\"type\":\"TCP\",\"port\":4}"
        "},"
        "\"tls\":{\"domains\":\"/domains\","
        "\"client\":{\"domain\":\"localhost\",\"CA file\":\"/ca\"}},"
        "\"limits\":{\"reconnect_interval_secs\":4,\"keepalive (sec)\":300}"
        "}}";

    ov_value *json = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
    testrun(json);

    config = ov_interconnect_config_from_value(json);

    testrun(0 == strcmp(config.name, "name"));
    testrun(0 == strcmp(config.password, "secret"));
    testrun(config.socket.client);
    testrun(0 == strcmp(config.socket.signaling.host, "127.0.0.1"));
    testrun(TLS == config.socket.signaling.type);
    testrun(1 == config.socket.signaling.port);
    testrun(0 == strcmp(config.socket.media.host, "127.0.0.2"));
    testrun(2 == config.socket.media.port);
    testrun(0 == strcmp(config.socket.internal.host, "127.0.0.3"));
    testrun(3 == config.socket.internal.port);
    testrun(0 == strcmp(config.socket.mixer.host, "127.0.0.4"));
    testrun(TCP == config.socket.mixer.type);
    testrun(4 == config.socket.mixer.port);
    testrun(0 == strcmp(config.tls.domains, "/domains"));
    testrun(0 == strcmp(config.tls.client.domain, "localhost"));
    testrun(0 == strcmp(config.tls.client.ca.file, "/ca"));
    testrun(300000000 == config.limits.keepalive_trigger_usec);
    testrun(config.encryption);

    // defaults: full volume, no cc socket, mixer processes are started
    testrun(100 == config.volume);
    testrun(0 == config.socket.cc.host[0]);
    testrun(0 == config.mixer_process.binary[0]);
    testrun(!config.mixer_process.disabled);
    testrun(config.require_signed_keepalive);

    ov_value *conf = ov_value_object_get(json, "interconnect");
    testrun(conf);

    // only false lets peers of former versions in
    testrun(ov_value_object_set(conf, "require_signed_keepalive",
                                ov_value_false()));
    config = ov_interconnect_config_from_value(json);
    testrun(!config.require_signed_keepalive);
    testrun(ov_value_object_set(conf, "require_signed_keepalive",
                                ov_value_string("false")));
    config = ov_interconnect_config_from_value(json);
    testrun(config.require_signed_keepalive);
    testrun(ov_value_object_set(conf, "require_signed_keepalive",
                                ov_value_true()));
    config = ov_interconnect_config_from_value(json);
    testrun(config.require_signed_keepalive);

    // mixer socket without type: TCP, as the mixers connect
    ov_value *mixer_socket = ov_value_pointer_get(conf, "/socket/mixer");
    testrun(mixer_socket);
    ov_value_free(ov_value_object_remove(mixer_socket, "type"));
    config = ov_interconnect_config_from_value(json);
    testrun(TCP == config.socket.mixer.type);
    testrun(4 == config.socket.mixer.port);

    ov_value *process = ov_value_object();
    testrun(ov_value_object_set(conf, "mixer_process", process));
    testrun(ov_value_object_set(process, "binary", ov_value_string("/bin/x")));
    testrun(ov_value_object_set(process, "disabled", ov_value_true()));
    ov_value *pass = ov_value_object();
    testrun(ov_value_object_set(process, "password", pass));
    testrun(ov_value_object_set(pass, "path", ov_value_string("/etc/pass")));
    testrun(ov_value_object_set(conf, "volume", ov_value_number(50)));
    // no option any more: ignored
    testrun(ov_value_object_set(conf, "encryption_off", ov_value_true()));

    config = ov_interconnect_config_from_value(json);
    testrun(0 == strcmp(config.name, "name"));
    testrun(0 == strcmp(config.mixer_process.binary, "/bin/x"));
    testrun(config.mixer_process.disabled);
    testrun(0 == strcmp(config.mixer_process.password, "/etc/pass"));
    testrun(50 == config.volume);
    testrun(config.encryption);

    /* tls/dtls below "interconnect", and at the top level: it was not found
     * below "interconnect", no instance was created with such a config */

    ov_value *dtls = ov_value_object();
    testrun(ov_value_object_set(ov_value_object_get(conf, "tls"), "dtls",
                                dtls));
    testrun(ov_value_object_set(dtls, "certificate",
                                ov_value_string(OV_TEST_CERT)));
    testrun(ov_value_object_set(dtls, "key",
                                ov_value_string(OV_TEST_CERT_KEY)));
    testrun(ov_value_object_set(dtls, "CA file",
                                ov_value_string(OV_TEST_CERT)));

    for (size_t i = 0; i < 2; i++) {

        config = ov_interconnect_config_from_value((0 == i) ? json : conf);
        testrun(0 == strcmp(config.name, "name"));
        testrun(0 == strcmp(config.dtls.cert, OV_TEST_CERT));
        testrun(0 == strcmp(config.dtls.key, OV_TEST_CERT_KEY));
        testrun(0 == strcmp(config.dtls.ca.file, OV_TEST_CERT));
    }

    // invalid items: no config at all

    testrun(ov_value_object_set(conf, "volume", ov_value_number(101)));
    config = ov_interconnect_config_from_value(json);
    testrun(0 == config.name[0]);

    testrun(ov_value_object_set(conf, "volume", ov_value_number(-1)));
    config = ov_interconnect_config_from_value(json);
    testrun(0 == config.name[0]);

    testrun(ov_value_object_set(conf, "volume", ov_value_number(100)));
    config = ov_interconnect_config_from_value(json);
    testrun(0 != config.name[0]);

    testrun(
        ov_value_object_set(conf, "password", ov_value_string(long_string)));
    config = ov_interconnect_config_from_value(json);
    testrun(0 == config.name[0]);
    testrun(0 == config.password[0]);

    testrun(ov_value_object_set(conf, "password", ov_value_number(1)));
    config = ov_interconnect_config_from_value(json);
    testrun(0 == config.name[0]);

    testrun(ov_value_object_set(conf, "password", ov_value_string("secret")));
    testrun(ov_value_object_set(conf, "name", ov_value_string(long_string)));
    config = ov_interconnect_config_from_value(json);
    testrun(0 == config.name[0]);

    testrun(ov_value_object_set(conf, "name", ov_value_string("name")));
    config = ov_interconnect_config_from_value(json);
    testrun(0 != config.name[0]);

    ov_value *socket = ov_value_object_get(conf, "socket");
    testrun(socket);

    // a socket which is no socket is not replaced by the default
    testrun(ov_value_object_set(socket, "media", ov_value_string("1.2.3.4")));
    config = ov_interconnect_config_from_value(json);
    testrun(0 == config.name[0]);

    json = ov_value_free(json);

    /* Without sockets: the defaults. Signaling and mixer were both
     * the same port - the second one could never be opened. */

    str = "{\"interconnect\":{\"name\":\"name\",\"password\":\"secret\"}}";
    json = ov_value_json_parse(str, strlen(str), ov_value_config_default(),
                               NULL);
    testrun(json);
    config = ov_interconnect_config_from_value(json);
    testrun(0 == strcmp(config.name, "name"));

    testrun(0 == strcmp(config.socket.signaling.host, "localhost"));
    testrun(11606 == config.socket.signaling.port);
    testrun(TLS == config.socket.signaling.type);

    ov_socket_configuration const *sockets[] = {
        &config.socket.signaling, &config.socket.mixer, &config.socket.media,
        &config.socket.internal};

    for (size_t i = 0; i < 4; ++i) {
        for (size_t k = i + 1; k < 4; ++k) {
            testrun((sockets[i]->port != sockets[k]->port) ||
                    (sockets[i]->type != sockets[k]->type) ||
                    (0 != strcmp(sockets[i]->host, sockets[k]->host)));
            // what is opened at the same host needs a port of its own
            bool both_tcp = (UDP != sockets[i]->type) &&
                            (UDP != sockets[k]->type);
            testrun(!both_tcp || (sockets[i]->port != sockets[k]->port));
        }
    }

    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_interconnect_load_loops(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));
    testrun(ov_interconnect_cast(self));

    ov_value *loops = generate_loop_config();
    testrun(loops);

    testrun(!ov_interconnect_load_loops(NULL, loops));
    testrun(!ov_interconnect_load_loops(self, NULL));

    testrun(ov_interconnect_load_loops(self, loops));
    testrun(3 == ov_dict_count(self->loops));

    testrun(ov_interconnect_get_loop(self, "one"));
    testrun(ov_interconnect_get_loop(self, "two"));
    testrun(ov_interconnect_get_loop(self, "three"));
    testrun(!ov_interconnect_get_loop(self, "four"));

    ov_value *definitions = ov_interconnect_get_loop_definitions(self, self->legacy);
    testrun(3 == ov_value_array_count(definitions));
    definitions = ov_value_free(definitions);

    loops = ov_value_free(loops);

    // no loops is no error
    loops = ov_value_object();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    // a loop which is no socket (as of some example config)
    const char *str = "{\"interconnect\":{\"loops\":{\"four\":\"225.0.0.1\"}}}";
    loops = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
    testrun(loops);
    testrun(!ov_interconnect_load_loops(self, loops));
    testrun(3 == ov_dict_count(self->loops));
    loops = ov_value_free(loops);

    /* A load which fails half way: the loops loaded up to there were kept,
     * replaced ones replaced. Now none of it is taken. */

    const ov_interconnect_loop *one = ov_interconnect_get_loop(self, "one");
    testrun(one);

    char half[2048] = {0};
    size_t len = (size_t)snprintf(
        half, sizeof(half),
        "{\"interconnect\":{\"loops\":{"
        "\"one\":{\"host\":\"224.0.0.1\",\"port\":61000},"
        "\"broken\":{\"host\":\"224.0.0.1\"}");
    for (int i = 0; i < 12; ++i) {
        len += (size_t)snprintf(half + len, sizeof(half) - len,
                                ",\"new%i\":{\"host\":\"224.0.0.1\","
                                "\"port\":%i}",
                                i, 61001 + i);
    }
    snprintf(half + len, sizeof(half) - len, "}}}");

    loops = ov_value_json_parse(half, strlen(half), ov_value_config_default(),
                                NULL);
    testrun(loops);
    testrun(!ov_interconnect_load_loops(self, loops));
    testrun(3 == ov_dict_count(self->loops));
    testrun(one == ov_interconnect_get_loop(self, "one"));
    testrun(!ov_interconnect_get_loop(self, "new0"));
    testrun(!ov_interconnect_get_loop(self, "new11"));

    // without the broken one all of it is taken, "one" is replaced
    ov_value *inner = (ov_value *)ov_value_pointer_get(
        loops, "/" OV_KEY_INTERCONNECT "/" OV_KEY_LOOPS);
    testrun(ov_value_object_del(inner, "broken"));
    testrun(ov_interconnect_load_loops(self, loops));
    testrun(3 + 12 == ov_dict_count(self->loops));
    testrun(ov_interconnect_get_loop(self, "new0"));
    testrun(ov_interconnect_get_loop(self, "new11"));
    testrun(ov_interconnect_get_loop(self, "two"));
    loops = ov_value_free(loops);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *json(const char *str);

/* A client with more loops for its server than a session has: the server
 * refused them, the client connected again without end. Refused by the load. */
int check_loops_of_client_fit_session(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    ov_value *config = json("{\"interconnect\":{\"loops\":{}}}");
    testrun(config);
    ov_value *loops = (ov_value *)ov_value_pointer_get(
        config, "/" OV_KEY_INTERCONNECT "/" OV_KEY_LOOPS);

    char name[32] = {0};
    for (int i = 0; i < OV_INTERCONNECT_SESSION_LOOPS_MAX; i++) {
        snprintf(name, sizeof(name), "l%i", i);
        testrun(ov_value_object_set(loops, name, ov_value_object()));
    }

    // as many as a session has
    self->config.socket.client = true;
    testrun(loops_fit_session(self, loops));

    // one of them is loaded already, and is replaced
    ov_value *one = json("{\"host\":\"224.0.0.1\",\"port\":61000}");
    testrun(load_loop("l0", one, self));
    testrun(loops_fit_session(self, loops));

    // one more: loaded before, or now
    testrun(load_loop("other", one, self));
    testrun(!loops_fit_session(self, loops));
    testrun(!ov_interconnect_load_loops(self, config));
    testrun(2 == ov_dict_count(self->loops));
    testrun(ov_value_object_del(loops, "l1"));
    testrun(loops_fit_session(self, loops));
    testrun(ov_value_object_set(loops, "more", ov_value_object()));
    testrun(!loops_fit_session(self, loops));

    // only the ones of the server count
    self->legacy->loops = ov_dict_create(ov_dict_string_key_config(255));
    testrun(ov_dict_set(self->legacy->loops, strdup("l5"), NULL, NULL));
    testrun(loops_fit_session(self, loops));
    self->legacy->loops = ov_dict_free(self->legacy->loops);
    testrun(!loops_fit_session(self, loops));

    // a server has as many as it likes, the client chooses
    self->config.socket.client = false;
    testrun(loops_fit_session(self, loops));

    one = ov_value_free(one);
    config = ov_value_free(config);
    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_check_config(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));
    ov_interconnect_config config = self->config;
    testrun(NULL == ov_interconnect_free(self));

    // (1) each string of the config is terminated

    ov_interconnect_config invalid = config;
    testrun(check_config(&invalid));

    struct {
        size_t offset;
        size_t size;
    } strings[] = {
        {offsetof(ov_interconnect_config, name), sizeof(config.name)},
        {offsetof(ov_interconnect_config, password), sizeof(config.password)},
        {offsetof(ov_interconnect_config, tls.domains),
         sizeof(config.tls.domains)},
        {offsetof(ov_interconnect_config, tls.client.domain),
         sizeof(config.tls.client.domain)},
        {offsetof(ov_interconnect_config, tls.client.ca.file),
         sizeof(config.tls.client.ca.file)},
        {offsetof(ov_interconnect_config, tls.client.ca.path),
         sizeof(config.tls.client.ca.path)},
        {offsetof(ov_interconnect_config, mixer_process.binary),
         sizeof(config.mixer_process.binary)},
        {offsetof(ov_interconnect_config, mixer_process.password),
         sizeof(config.mixer_process.password)},
        {offsetof(ov_interconnect_config, command.password),
         sizeof(config.command.password)},
        {offsetof(ov_interconnect_config, socket.signaling.host),
         OV_HOST_NAME_MAX},
        {offsetof(ov_interconnect_config, socket.media.host), OV_HOST_NAME_MAX},
        {offsetof(ov_interconnect_config, socket.internal.host),
         OV_HOST_NAME_MAX},
        {offsetof(ov_interconnect_config, socket.mixer.host), OV_HOST_NAME_MAX},
        {offsetof(ov_interconnect_config, socket.cc.host), OV_HOST_NAME_MAX},
    };

    for (size_t i = 0; i < sizeof(strings) / sizeof(strings[0]); i++) {

        invalid = config;
        memset(((char *)&invalid) + strings[i].offset, 'x', strings[i].size);
        testrun(!check_config(&invalid));
        testrun(!ov_interconnect_create(invalid));

        // one character less is a string
        ((char *)&invalid)[strings[i].offset + strings[i].size - 1] = 0;
        testrun(string_is_terminated(((char *)&invalid) + strings[i].offset,
                                     strings[i].size));
    }

    // (2) defaults which are set

    ov_interconnect_config checked = config;
    checked.limits.keepalive_trigger_usec = 0;
    checked.mixer_process.binary[0] = 0;
    checked.socket.media.type = TCP;
    checked.dtls.loop = NULL;
    testrun(check_config(&checked));
    testrun(30000000 == checked.limits.keepalive_trigger_usec);
    testrun(0 == strcmp(checked.mixer_process.binary,
                        OV_INTERCONNECT_MIXER_BINARY));
    testrun(UDP == checked.socket.media.type);
    testrun(loop == checked.dtls.loop);

    checked.limits.keepalive_trigger_usec = 5;
    testrun(check_config(&checked));
    testrun(5 == checked.limits.keepalive_trigger_usec);

    // (3) a TLS client needs the CA file or the CA path

    invalid = config;
    invalid.socket.client = true;
    invalid.tls.client.ca.file[0] = 0;
    invalid.tls.client.ca.path[0] = 0;
    testrun(!check_config(&invalid));
    strcpy(invalid.tls.client.ca.path, "/tmp");
    testrun(check_config(&invalid));
    invalid.tls.client.ca.path[0] = 0;
    strncpy(invalid.tls.client.ca.file, OV_TEST_CERT, PATH_MAX - 1);
    testrun(check_config(&invalid));

    // no TLS: nothing to verify the server with is required on loopback
    invalid.tls.client.ca.file[0] = 0;
    invalid.socket.signaling.type = TCP;
    testrun(check_config(&invalid));

    // non-loopback plain TCP signaling requires plaintext: true
    strcpy(invalid.socket.signaling.host, "10.0.0.1");
    testrun(!check_config(&invalid));
    invalid.plaintext = true;
    testrun(check_config(&invalid));

    // a client without a CA for the media starts, and this is told

    FILE *log = tmpfile();
    testrun(log);
    ov_log_output output = {.filehandle = fileno(log)};
    ov_log_set_output("ov_interconnect_core.c", 0, OV_LOG_ERR, output);

    char text[2000] = {0};
    invalid = config;
    invalid.socket.client = true;
    strncpy(invalid.tls.client.ca.file, OV_TEST_CERT, PATH_MAX - 1);
    strncpy(invalid.dtls.ca.file, OV_TEST_CERT, PATH_MAX - 1);
    testrun(check_config(&invalid));
    testrun(0 == pread(fileno(log), text, sizeof(text) - 1, 0));

    invalid.dtls.ca.file[0] = 0;
    invalid.dtls.ca.path[0] = 0;
    testrun(check_config(&invalid));
    testrun(0 < pread(fileno(log), text, sizeof(text) - 1, 0));
    testrun(strstr(text, "of the media (tls/dtls)"));

    // the server verifies the fingerprint only
    testrun(0 == ftruncate(fileno(log), 0));
    invalid.socket.client = false;
    testrun(check_config(&invalid));
    testrun(0 == pread(fileno(log), text, sizeof(text) - 1, 0));

    output.filehandle = STDERR_FILENO;
    ov_log_set_output("ov_interconnect_core.c", 0, OV_LOG_ERR, output);
    fclose(log);

    /* (4) the binary of the mixers is a file to be executed, if it is
     * started */

    invalid = config;
    invalid.mixer_process.disabled = false;
    strcpy(invalid.mixer_process.binary, "/tmp");
    testrun(!check_config(&invalid));
    testrun(!ov_interconnect_create(invalid));

    // a file, which is not executable
    strncpy(invalid.mixer_process.binary, OV_TEST_CERT, PATH_MAX - 1);
    testrun(!check_config(&invalid));

    invalid.mixer_process.disabled = true;
    testrun(check_config(&invalid));

    strcpy(invalid.mixer_process.binary, "/bin/sh");
    invalid.mixer_process.disabled = false;
    testrun(check_config(&invalid));

    // the password file of the mixers is a file
    invalid = config;
    strcpy(invalid.mixer_process.password, "/tmp");
    testrun(check_config(&invalid));
    testrun(!ov_interconnect_create(invalid));

    // (5) an instance without TLS: created, the socket is open

    ov_interconnect_config plain = config;
    plain.socket.signaling.type = TCP;
    self = ov_interconnect_create(plain);
    testrun(self);
    testrun(0 < self->socket.signaling);
    testrun(TCP == self->config.socket.signaling.type);

    // (6) a socket in use: no second instance

    invalid = config;
    invalid.socket.signaling = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TLS, .host = "127.0.0.1"});
    invalid.socket.media = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});
    invalid.socket.mixer = self->config.socket.mixer;
    testrun(!ov_interconnect_create(invalid));

    invalid.socket.mixer = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});
    invalid.socket.media = self->config.socket.media;
    testrun(!ov_interconnect_create(invalid));

    invalid.socket.media = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});
    invalid.socket.signaling = self->config.socket.signaling;
    testrun(!ov_interconnect_create(invalid));

    testrun(!open_sockets(NULL));
    testrun(!register_events(NULL));

    // the first instance is as it was
    testrun(0 < self->socket.signaling);
    testrun(0 < self->socket.mixer);
    testrun(0 < self->socket.media);

    testrun(NULL == ov_interconnect_free(self));

    /* (7) the client role without server: the instance is created, the
     * connection is opened later */

    ov_interconnect_config client = config;
    client.socket.client = true;
    client.socket.signaling = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TLS, .host = "127.0.0.1"});

    self = ov_interconnect_create(client);
    testrun(self);
    testrun(-1 == self->socket.signaling);
    testrun(0 < self->socket.mixer);
    testrun(0 < self->socket.media);
    testrun(0 == ov_dict_count(self->peers));
    testrun(NULL == ov_interconnect_free(self));

    // nothing which is no instance is freed
    uint16_t no_interconnect = 0;
    testrun(&no_interconnect ==
            (uint16_t *)ov_interconnect_free(
                (ov_interconnect *)&no_interconnect));
    testrun(!ov_interconnect_cast(&no_interconnect));
    testrun(!ov_interconnect_cast(NULL));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *json(const char *str) {

    return ov_value_json_parse(str, strlen(str), ov_value_config_default(),
                               NULL);
}

/*----------------------------------------------------------------------------*/

int test_internal_host_is_loopback(void) {

    testrun(internal_host_is_loopback(NULL));
    testrun(internal_host_is_loopback(""));
    testrun(internal_host_is_loopback("localhost"));
    testrun(internal_host_is_loopback("127.0.0.1"));
    testrun(internal_host_is_loopback("127.1.2.3"));
    testrun(internal_host_is_loopback("::1"));
    testrun(internal_host_is_loopback("::ffff:127.0.0.1"));

    testrun(!internal_host_is_loopback("0.0.0.0"));
    testrun(!internal_host_is_loopback("::"));
    testrun(!internal_host_is_loopback("10.0.0.1"));
    testrun(!internal_host_is_loopback("192.168.1.1"));
    testrun(!internal_host_is_loopback("::ffff:10.0.0.1"));
    testrun(!internal_host_is_loopback("mixer.example.org"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_config_items(void) {

    char long_string[PATH_MAX + 10] = {0};
    memset(long_string, 'x', sizeof(long_string) - 1);

    const char *base =
        "{\"name\":\"name\","
        "\"password\":\"secret\","
        "\"socket\":{"
        "\"signaling\":{\"host\":\"127.0.0.1\",\"type\":\"TLS\",\"port\":1},"
        "\"cc\":{\"host\":\"127.0.0.5\",\"port\":5}"
        "},"
        "\"tls\":{\"domains\":\"/domains\","
        "\"dtls\":{\"certificate\":\"/cert\",\"key\":\"/key\"},"
        "\"client\":{\"domain\":\"localhost\",\"CA file\":\"/ca\","
        "\"CA path\":\"/capath\"}},"
        "\"limits\":{\"keepalive (sec)\":1}"
        "}";

    // (1) a config without the key of the interconnect

    ov_value *conf = json(base);
    testrun(conf);

    ov_interconnect_config config = ov_interconnect_config_from_value(conf);
    testrun(0 == strcmp(config.name, "name"));
    testrun(0 == strcmp(config.password, "secret"));
    testrun(!config.socket.client);
    testrun(0 == strcmp(config.tls.client.ca.path, "/capath"));
    testrun(0 == strcmp(config.tls.client.ca.file, "/ca"));
    testrun(1000000 == config.limits.keepalive_trigger_usec);

    // the cc socket is TCP, if nothing else is configured
    testrun(0 == strcmp(config.socket.cc.host, "127.0.0.5"));
    testrun(5 == config.socket.cc.port);
    testrun(TCP == config.socket.cc.type);

    // sockets without config are the defaults
    testrun(0 == strcmp(config.socket.media.host, "localhost"));
    testrun(UDP == config.socket.media.type);
    testrun(11607 == config.socket.media.port);
    testrun(0 == strcmp(config.socket.internal.host, "localhost"));
    testrun(11608 == config.socket.internal.port);
    testrun(0 == strcmp(config.socket.mixer.host, "localhost"));

    // (2) each item which is not what it is expected to be: no config

    struct {
        const char *pointer;
        const char *key;
        const char *value;
    } items[] = {
        {"/socket", "signaling", "1"},
        {"/socket", "signaling", "{}"},
        {"/socket", "mixer", "\"127.0.0.1\""},
        {"/socket", "media", "[]"},
        {"/socket", "internal", "true"},
        {"/socket", "cc", "\"127.0.0.1\""},
        {"/socket", "cc", "{}"},
        {"/tls", "domains", "1"},
        {"/tls", "domains", NULL},
        {"/tls/client", "domain", "1"},
        {"/tls/client", "domain", NULL},
        {"/tls/client", "CA file", "{}"},
        {"/tls/client", "CA file", NULL},
        {"/tls/client", "CA path", "[]"},
        {"/tls/client", "CA path", NULL},
        {"/limits", "keepalive (sec)", "0"},
        {"/limits", "keepalive (sec)", "1000001"},
        {"/limits", "keepalive (sec)", "1.5"},
        {"/limits", "keepalive (sec)", "\"1\""},
        {"", "volume", "\"loud\""},
        {"", "volume", "50.5"},
        {"", "name", "1"},
        {"", "mixer_process", "{\"binary\":1}"},
        {"", "mixer_process", "{\"password\":{\"path\":1}}"},
    };

    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); i++) {

        ov_value *copy = NULL;
        testrun(ov_value_copy((void **)&copy, conf));

        ov_value *parent = (0 == items[i].pointer[0])
                               ? copy
                               : (ov_value *)ov_value_pointer_get(
                                     copy, items[i].pointer);
        testrun(parent);

        ov_value *item = items[i].value ? json(items[i].value)
                                        : ov_value_string(long_string);
        testrun(item);
        testrun(ov_value_object_set(parent, items[i].key, item));

        config = ov_interconnect_config_from_value(copy);
        testrun(0 == config.name[0]);
        testrun(0 == config.password[0]);
        testrun(0 == config.socket.signaling.host[0]);
        testrun(0 == config.volume);

        copy = ov_value_free(copy);
    }

    // the binary and the password file of the mixers fit a path
    ov_value *copy = NULL;
    testrun(ov_value_copy((void **)&copy, conf));
    ov_value *process = ov_value_object();
    testrun(ov_value_object_set(copy, "mixer_process", process));
    testrun(ov_value_object_set(process, "binary",
                                ov_value_string(long_string)));
    config = ov_interconnect_config_from_value(copy);
    testrun(0 == config.name[0]);

    testrun(ov_value_object_set(process, "binary", ov_value_string("/bin/x")));
    testrun(ov_value_object_set(process, "disabled", ov_value_false()));
    config = ov_interconnect_config_from_value(copy);
    testrun(0 == strcmp(config.name, "name"));
    testrun(0 == strcmp(config.mixer_process.binary, "/bin/x"));
    testrun(!config.mixer_process.disabled);
    copy = ov_value_free(copy);

    // (3) the limits of the numbers are valid

    testrun(ov_value_object_set(conf, "volume", ov_value_number(0)));
    testrun(ov_value_object_set(ov_value_object_get(conf, "limits"),
                                "keepalive (sec)", ov_value_number(1000000)));
    testrun(ov_value_object_set(ov_value_object_get(conf, "socket"), "client",
                                ov_value_string("true")));

    config = ov_interconnect_config_from_value(conf);
    testrun(0 == strcmp(config.name, "name"));
    testrun(0 == config.volume);
    testrun(1000000000000 == config.limits.keepalive_trigger_usec);
    testrun(config.encryption);
    testrun(!config.socket.client);

    conf = ov_value_free(conf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_load_loop(void) {

    char long_name[OV_HOST_NAME_MAX + 10] = {0};
    memset(long_name, 'x', sizeof(long_name) - 1);

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    ov_value *val = generate_loop((ov_socket_configuration){
        .host = "224.0.0.1", .port = 60001, .type = UDP});
    testrun(val);

    uint16_t no_interconnect = 0;

    // nothing to load is no error, a loop without instance is one
    testrun(load_loop(NULL, val, self));
    testrun(!load_loop("one", NULL, self));
    testrun(!load_loop("one", val, NULL));
    testrun(!load_loop("one", val, &no_interconnect));
    testrun(!load_loop("", val, self));
    testrun(!load_loop(long_name, val, self));
    testrun(0 == ov_dict_count(self->loops));

    // the name fits
    long_name[OV_HOST_NAME_MAX - 1] = 0;
    testrun(load_loop(long_name, val, self));
    testrun(1 == ov_dict_count(self->loops));
    testrun(ov_interconnect_get_loop(self, long_name));
    val = ov_value_free(val);

    // host and port are required, the type is UDP whatever is configured
    val = json("{\"host\":\"224.0.0.1\"}");
    testrun(val);
    testrun(!load_loop("one", val, self));
    val = ov_value_free(val);

    val = json("{\"port\":60001}");
    testrun(val);
    testrun(!load_loop("one", val, self));
    val = ov_value_free(val);
    testrun(1 == ov_dict_count(self->loops));

    val = json("{\"host\":\"224.0.0.1\",\"port\":60001,\"type\":\"TCP\"}");
    testrun(val);
    testrun(load_loop("one", val, self));
    val = ov_value_free(val);
    testrun(2 == ov_dict_count(self->loops));

    const ov_interconnect_loop *one = ov_interconnect_get_loop(self, "one");
    testrun(one);
    testrun(0 == strcmp("one", ov_interconnect_loop_get_name(one)));
    testrun(0 != ov_interconnect_loop_get_ssrc(one));

    // loops which are no object
    val = json("{\"interconnect\":{\"loops\":[\"one\"]}}");
    testrun(val);
    testrun(!ov_interconnect_load_loops(self, val));
    val = ov_value_free(val);

    val = json("{\"interconnect\":{\"loops\":\"one\"}}");
    testrun(val);
    testrun(!ov_interconnect_load_loops(self, val));
    val = ov_value_free(val);
    testrun(2 == ov_dict_count(self->loops));

    // the first loop which is none ends the load
    val = json("{\"interconnect\":{\"loops\":{"
               "\"\":{\"host\":\"224.0.0.1\",\"port\":60002}}}}");
    testrun(val);
    testrun(!ov_interconnect_load_loops(self, val));
    val = ov_value_free(val);
    testrun(2 == ov_dict_count(self->loops));

    // (2) the definitions of the loops: name and SSRC of each

    ov_value *definitions = ov_interconnect_get_loop_definitions(self, self->legacy);
    testrun(ov_value_is_array(definitions));
    testrun(2 == ov_value_array_count(definitions));

    bool found = false;

    for (size_t i = 0; i < 2; i++) {

        const ov_value *item = ov_value_array_get(definitions, i);
        const char *name =
            ov_value_get_string(ov_value_object_get(item, OV_KEY_NAME));
        testrun(name);

        const ov_interconnect_loop *l = ov_interconnect_get_loop(self, name);
        testrun(l);
        testrun(ov_interconnect_loop_get_ssrc(l) ==
                ov_value_get_number(ov_value_object_get(item, OV_KEY_SSRC)));

        if (0 == strcmp(name, "one"))
            found = true;
    }

    testrun(found);

    // no instance, no array, no loop: no definition
    testrun(!ov_interconnect_get_loop_definitions(NULL, self->legacy));
    struct loop_definitions into = {.array = definitions,
                                    .identity = self->legacy};
    testrun(add_loop_definition(NULL, (void *)one, &into));
    testrun(!add_loop_definition("one", NULL, &into));
    testrun(!add_loop_definition("one", (void *)one, NULL));
    ov_value *object = ov_value_object();
    into.array = object;
    testrun(!add_loop_definition("one", (void *)one, &into));
    testrun(0 == ov_value_object_count(object));
    object = ov_value_free(object);
    into.array = definitions;
    testrun(2 == ov_value_array_count(definitions));

    testrun(add_loop_definition("one", (void *)one, &into));
    testrun(3 == ov_value_array_count(definitions));

    // a loop which is not one of the remote is no definition, and no error
    Identity nobody = {.loops = ov_dict_create(ov_dict_string_key_config(8))};
    testrun(nobody.loops);
    into.identity = &nobody;
    testrun(add_loop_definition("one", (void *)one, &into));
    testrun(3 == ov_value_array_count(definitions));
    into.identity = NULL;
    testrun(add_loop_definition("one", (void *)one, &into));
    testrun(3 == ov_value_array_count(definitions));
    nobody.loops = ov_dict_free(nobody.loops);

    definitions = ov_value_free(definitions);

    // (3) getter

    testrun(!ov_interconnect_get_loop(NULL, "one"));
    testrun(!ov_interconnect_get_loop(self, NULL));
    testrun(-1 == ov_interconnect_get_media_socket(NULL));
    testrun(self->socket.media == ov_interconnect_get_media_socket(self));
    testrun(0 == ov_interconnect_get_volume(NULL));
    testrun(100 == ov_interconnect_get_volume(self));
    testrun(!ov_interconnect_is_encrypted(NULL));
    testrun(ov_interconnect_is_encrypted(self));
    self->config.encryption = false;
    testrun(!ov_interconnect_is_encrypted(self));

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_sessions_and_peers(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    const int socket = 4242;

    // (1) peers

    testrun(!ov_interconnect_i_peer_get(NULL, socket));
    testrun(!ov_interconnect_i_peer_get(self, socket));
    testrun(!ov_interconnect_i_peer_create(NULL, socket));
    testrun(!ov_interconnect_i_peer_create(self, -1));
    testrun(0 == ov_dict_count(self->peers));

    Peer *peer = ov_interconnect_i_peer_create(self, socket);
    testrun(peer);
    testrun(!peer->registered);
    testrun(!peer->sent.reg && !peer->sent.media && !peer->sent.loops);
    testrun(peer == ov_interconnect_i_peer_get(self, socket));
    testrun(!ov_interconnect_i_peer_is_registered(self, socket));

    // created once
    peer->registered = true;
    testrun(peer == ov_interconnect_i_peer_create(self, socket));
    testrun(1 == ov_dict_count(self->peers));
    testrun(ov_interconnect_i_peer_is_registered(self, socket));
    testrun(!ov_interconnect_i_peer_is_registered(self, socket + 1));
    testrun(!ov_interconnect_i_peer_is_registered(NULL, socket));

    // the socket 0 is a socket
    testrun(ov_interconnect_i_peer_create(self, 0));
    testrun(2 == ov_dict_count(self->peers));

    // nowhere to keep the peer
    ov_dict *peers = self->peers;
    self->peers = NULL;
    testrun(!ov_interconnect_i_peer_create(self, socket + 1));
    self->peers = peers;
    testrun(2 == ov_dict_count(self->peers));

    // (2) the password of the instance is set and terminated

    ov_interconnect *other = calloc(1, sizeof(ov_interconnect));
    testrun(other);
    testrun(!ov_interconnect_i_password_is_valid(other, ""));
    testrun(!ov_interconnect_i_password_is_valid(other, "x"));
    memset(other->command_password, 'x', sizeof(other->command_password));
    testrun(!ov_interconnect_i_password_is_valid(other, "x"));
    other->command_password[1] = 0;
    testrun(ov_interconnect_i_password_is_valid(other, "x"));
    testrun(!ov_interconnect_i_password_is_valid(other, "xx"));
    testrun(!ov_interconnect_i_password_is_valid(other, "X"));
    other = ov_data_pointer_free(other);

    // (3) key of a media address

    char key[OV_HOST_NAME_MAX + 20] = {0};
    ov_socket_data remote = {.host = "127.0.0.1", .port = 1234};

    testrun(!media_remote_key(NULL, sizeof(key), &remote));
    testrun(!media_remote_key(key, sizeof(key), NULL));
    testrun(media_remote_key(key, sizeof(key), &remote));
    testrun(0 == strcmp(key, "127.0.0.1:1234"));

    // the key fits its buffer
    testrun(media_remote_key(key, strlen("127.0.0.1:1234") + 1, &remote));
    testrun(!media_remote_key(key, strlen("127.0.0.1:1234"), &remote));
    testrun(!media_remote_key(key, 0, &remote));

    ov_socket_data unterminated = remote;
    memset(unterminated.host, 'x', OV_HOST_NAME_MAX);
    testrun(!media_remote_key(key, sizeof(key), &unterminated));
    testrun(!ov_interconnect_i_get_session_by_media_remote(self, &unterminated));

    // (4) sessions: one for a connection, one for a media address

    ov_interconnect_session_config config = {
        .base = self,
        .loop = loop,
        .dtls = self->dtls,
        .signaling = socket,
        .keepalive_trigger_usec = 3600 * 1000 * 1000ull,
    };

    config.remote.media = remote;

    testrun(!ov_interconnect_i_session_create(NULL, config, socket));

    ov_interconnect_session_config invalid = config;
    invalid.remote.media = unterminated;
    testrun(!ov_interconnect_i_session_create(self, invalid, socket));

    // a session is not created without loop
    invalid = config;
    invalid.loop = NULL;
    testrun(!ov_interconnect_i_session_create(self, invalid, socket));
    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));

    // nowhere to keep the session
    ov_dict *dict = self->session.by_media_remote;
    self->session.by_media_remote = NULL;
    testrun(!ov_interconnect_i_session_create(self, config, socket));
    self->session.by_media_remote = dict;
    testrun(0 == ov_dict_count(self->session.by_signaling));

    dict = self->session.by_signaling;
    self->session.by_signaling = NULL;
    testrun(!ov_interconnect_i_session_create(self, config, socket));
    self->session.by_signaling = dict;
    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));

    ov_interconnect_session *session =
        ov_interconnect_i_session_create(self, config, socket);
    testrun(session);
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));

    testrun(session ==
            ov_interconnect_i_get_session_by_signaling_socket(self, socket));
    testrun(!ov_interconnect_i_get_session_by_signaling_socket(NULL, socket));
    testrun(
        !ov_interconnect_i_get_session_by_signaling_socket(self, socket + 1));
    testrun(session ==
            ov_interconnect_i_get_session_by_media_remote(self, &remote));
    testrun(!ov_interconnect_i_get_session_by_media_remote(NULL, &remote));
    testrun(!ov_interconnect_i_get_session_by_media_remote(self, NULL));
    testrun(socket == ov_interconnect_session_get_signaling_socket(session));

    // the same connection, the same media address: no second session
    invalid = config;
    invalid.remote.media.port = 1235;
    testrun(!ov_interconnect_i_session_create(self, invalid, socket));
    testrun(!ov_interconnect_i_session_create(self, config, socket + 1));
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));

    ov_interconnect_session *second =
        ov_interconnect_i_session_create(self, invalid, socket + 1);
    testrun(second);
    testrun(second != session);
    testrun(2 == ov_dict_count(self->session.by_signaling));
    testrun(2 == ov_dict_count(self->session.by_media_remote));

    // (5) a media address is dropped by its session only

    testrun(!drop_session_by_media_remote(NULL, session, &remote));
    testrun(!drop_session_by_media_remote(self, NULL, &remote));
    testrun(!drop_session_by_media_remote(self, session, NULL));
    testrun(!drop_session_by_media_remote(self, second, &remote));
    testrun(session ==
            ov_interconnect_i_get_session_by_media_remote(self, &remote));
    testrun(2 == ov_dict_count(self->session.by_media_remote));

    testrun(!ov_interconnect_i_drop_session_by_signaling_socket(NULL, socket));
    testrun(
        !ov_interconnect_i_drop_session_by_signaling_socket(self, socket + 2));
    testrun(2 == ov_dict_count(self->session.by_signaling));

    testrun(ov_interconnect_i_drop_session_by_signaling_socket(self, socket));
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));
    testrun(!ov_interconnect_i_get_session_by_media_remote(self, &remote));
    remote.port = 1235;
    testrun(second ==
            ov_interconnect_i_get_session_by_media_remote(self, &remote));
    testrun(!ov_interconnect_i_drop_session_by_signaling_socket(self, socket));

    // (6) reset: the session of the socket is gone

    testrun(!ov_interconnect_reset_session(NULL, "id", socket + 1));
    testrun(!ov_interconnect_reset_session(self, NULL, socket + 1));
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(ov_interconnect_reset_session(self, "id", socket + 1));
    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A TCP connection over ::1: *accepted is our end, coming from ::1 */
static bool loopback_connection6(int *listener, int *client, int *accepted) {

    struct sockaddr_in6 addr = {.sin6_family = AF_INET6,
                                .sin6_addr = IN6ADDR_LOOPBACK_INIT};
    socklen_t len = sizeof(addr);

    *listener = socket(AF_INET6, SOCK_STREAM, 0);
    *client = socket(AF_INET6, SOCK_STREAM, 0);
    *accepted = -1;

    if ((0 > *listener) || (0 > *client) ||
        (0 != bind(*listener, (struct sockaddr *)&addr, sizeof(addr))) ||
        (0 != listen(*listener, 1)) ||
        (0 != getsockname(*listener, (struct sockaddr *)&addr, &len)) ||
        (0 != connect(*client, (struct sockaddr *)&addr, sizeof(addr)))) {
        return false;
    }

    *accepted = accept(*listener, NULL, NULL);
    return (0 <= *accepted);
}

/*----------------------------------------------------------------------------*/

struct other_peer {
    int except;
    int socket;
};

static bool find_other_peer(const void *key, void *val, void *data) {

    UNUSED(val);

    struct other_peer *other = data;

    if (key && ((int)(intptr_t)key != other->except))
        other->socket = (int)(intptr_t)key;

    return true;
}

/* A client of the instance (over 127.0.0.1) which registered: the socket
 * of its connection within the instance, -1 on error. The instance knows
 * the connection of `except` already. */
static int registered_client(ov_event_loop *loop, ov_interconnect *self,
                             Client *client, int except) {

    if (!client_open(loop, self, client) ||
        (0 != client_request_code(loop, client, msg_register(TEST_PASSWORD))))
        return -1;

    struct other_peer other = {.except = except, .socket = -1};
    ov_dict_for_each(self->peers, &other, find_other_peer);

    return other.socket;
}

/*----------------------------------------------------------------------------*/

int test_media_address_claimed(void) {

    /* Any registered peer could claim the media address of another peer
     * first: the session of the other one was refused then. A claim of the
     * host the connection comes from wins over one of another host. */

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    // the peer comes from ::1, the address of the media
    int listener = -1, client = -1, peer = -1;
    testrun(loopback_connection6(&listener, &client, &peer));

    /* The squatter is a connection of the instance, from 127.0.0.1: none of
     * its claims of ::1 is backed. It is closed with its session. (It was
     * 4242, which is no connection: there was nothing to close.) */
    Client squatter_client = {.fd = -1};
    const int squatter = registered_client(loop, self, &squatter_client, -1);
    testrun(0 < squatter);

    ov_interconnect_session_config config = {
        .base = self,
        .loop = loop,
        .dtls = self->dtls,
        .keepalive_trigger_usec = 3600 * 1000 * 1000ull,
        .remote.media = {.host = "::1", .port = 5000},
    };

    // the decision
    testrun(!media_claim_backed(-1, &config.remote.media));
    testrun(!media_claim_backed(peer, NULL));
    testrun(!media_claim_backed(4242, &config.remote.media));
    testrun(!media_claim_backed(squatter, &config.remote.media));
    testrun(media_claim_backed(peer, &config.remote.media));
    ov_socket_data elsewhere = {.host = "::2", .port = 5000};
    testrun(!media_claim_backed(peer, &elsewhere));
    testrun(!media_claim_overrides(NULL, peer, &config));

    config.signaling = squatter;
    ov_interconnect_session *squatting =
        ov_interconnect_i_session_create(self, config, squatter);
    testrun(squatting);
    testrun(!media_claim_overrides(squatting, squatter, &config));
    testrun(media_claim_overrides(squatting, peer, &config));

    // The peer on that host gets its session, the squatter loses its one
    config.signaling = peer;
    ov_interconnect_session *session =
        ov_interconnect_i_session_create(self, config, peer);
    testrun(session);
    testrun(session ==
            ov_interconnect_i_get_session_by_media_remote(self,
                                                          &config.remote.media));
    testrun(session ==
            ov_interconnect_i_get_session_by_signaling_socket(self, peer));
    testrun(!ov_interconnect_i_get_session_by_signaling_socket(self, squatter));
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));

    // ... together with its connection
    bool closed = false;
    testrun(!client_recv(loop, &squatter_client, TEST_DEADLINE_USECS, &closed));
    testrun(closed);
    testrun(!ov_interconnect_i_peer_get(self, squatter));
    client_close(&squatter_client);

    // ... and keeps it: a claim of another host does not take it over
    config.signaling = squatter;
    testrun(!ov_interconnect_i_session_create(self, config, squatter));
    testrun(session ==
            ov_interconnect_i_get_session_by_media_remote(self,
                                                          &config.remote.media));

    // nor does another connection of the same host
    int listener2 = -1, client2 = -1, peer2 = -1;
    testrun(loopback_connection6(&listener2, &client2, &peer2));
    config.signaling = peer2;
    testrun(!ov_interconnect_i_session_create(self, config, peer2));
    testrun(session ==
            ov_interconnect_i_get_session_by_signaling_socket(self, peer));
    // which does not probe a session without handshake
    testrun(!session->keepalive.probing);

    /* A session whose handshake with the address is done uses it: a peer
     * behind a NAT, whose address is not backed, keeps it against some
     * other peer which comes from that host. */
    testrun(ov_interconnect_i_drop_session_by_signaling_socket(self, peer));
    Client nat_client = {.fd = -1};
    const int nat = registered_client(loop, self, &nat_client, -1);
    testrun(0 < nat);
    config.signaling = nat;
    squatting = ov_interconnect_i_session_create(self, config, nat);
    testrun(squatting);
    squatting->dtls.handshaked = true;
    testrun(!media_claim_overrides(squatting, peer, &config));
    testrun(!squatting->keepalive.probing);
    testrun(0 == squatting->keepalive.open);
    config.signaling = peer;
    testrun(!ov_interconnect_i_session_create(self, config, peer));
    testrun(squatting ==
            ov_interconnect_i_get_session_by_signaling_socket(self, nat));
    testrun(squatting ==
            ov_interconnect_i_get_session_by_media_remote(self,
                                                          &config.remote.media));
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));

    /* ... but it is probed: the peer which asks might be the one of the
     * session, whose connection dropped without a close
     * (ov_interconnect_session_i_probe) */
    testrun(squatting->keepalive.probing);
    testrun(1 == squatting->keepalive.open);

    // the address of the connection, written as IPv4 mapped into IPv6
    ov_socket_data mapped = {.host = "::ffff:127.0.0.1", .port = 5000};
    testrun(media_claim_backed(nat, &mapped));

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    client_close(&nat_client);

    int fds[] = {listener, client, peer, listener2, client2, peer2};
    for (size_t i = 0; i < sizeof(fds) / sizeof(fds[0]); ++i) {
        close(fds[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool set_fails(ov_dict *dict, void *key, void *value, void **replaced) {

    UNUSED(dict);
    UNUSED(key);
    UNUSED(value);
    UNUSED(replaced);
    return false;
}

/*----------------------------------------------------------------------------*/

int test_media_address_claim_fails(void) {

    /* The session which lost its address was evicted before the new one
     * was in the dicts: if one of them failed, both peers had no session.
     * It stays until the new session is there. */

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    int listener = -1, client = -1, peer = -1;
    testrun(loopback_connection6(&listener, &client, &peer));

    Client squatter_client = {.fd = -1};
    const int squatter = registered_client(loop, self, &squatter_client, -1);
    testrun(0 < squatter);

    ov_interconnect_session_config config = {
        .base = self,
        .loop = loop,
        .dtls = self->dtls,
        .signaling = squatter,
        .keepalive_trigger_usec = 3600 * 1000 * 1000ull,
        .remote.media = {.host = "::1", .port = 5000},
    };

    ov_interconnect_session *squatting =
        ov_interconnect_i_session_create(self, config, squatter);
    testrun(squatting);
    testrun(media_claim_overrides(squatting, peer, &config));

    config.signaling = peer;

    for (size_t i = 0; i < 2; ++i) {

        ov_dict *dict = (0 == i) ? self->session.by_signaling
                                 : self->session.by_media_remote;

        bool (*set)(ov_dict *, void *, void *, void **) = dict->set;
        dict->set = set_fails;
        testrun(!ov_interconnect_i_session_create(self, config, peer));
        dict->set = set;

        testrun(squatting ==
                ov_interconnect_i_get_session_by_signaling_socket(self,
                                                                  squatter));
        testrun(squatting == ov_interconnect_i_get_session_by_media_remote(
                                 self, &config.remote.media));
        testrun(!ov_interconnect_i_get_session_by_signaling_socket(self, peer));
        testrun(1 == ov_dict_count(self->session.by_signaling));
        testrun(1 == ov_dict_count(self->session.by_media_remote));
        testrun(ov_interconnect_i_peer_get(self, squatter));
    }

    // its connection is open
    bool closed = false;
    testrun(!client_recv(loop, &squatter_client, 100 * 1000, &closed));
    testrun(!closed);

    // without a failure the new one takes over
    ov_interconnect_session *session =
        ov_interconnect_i_session_create(self, config, peer);
    testrun(session);
    testrun(session == ov_interconnect_i_get_session_by_media_remote(
                           self, &config.remote.media));
    testrun(1 == ov_dict_count(self->session.by_signaling));
    testrun(1 == ov_dict_count(self->session.by_media_remote));
    testrun(!client_recv(loop, &squatter_client, TEST_DEADLINE_USECS, &closed));
    testrun(closed);

    client_close(&squatter_client);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    int fds[] = {listener, client, peer};
    for (size_t i = 0; i < sizeof(fds) / sizeof(fds[0]); ++i) {
        close(fds[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool get_first_key(const void *key, void *val, void *data) {

    if (!key)
        return true;
    UNUSED(val);

    intptr_t *out = (intptr_t *)data;
    if (0 == *out)
        *out = (intptr_t)key;

    return true;
}

/*----------------------------------------------------------------------------*/

int test_media_address_allowed(void) {

    const ov_socket_data remote = {.host = "192.0.2.10", .port = 4000};
    const ov_socket_data mapped = {.host = "::ffff:192.0.2.10", .port = 4000};
    const ov_socket_data local = {.host = "127.0.0.1", .port = 4000};
    const ov_socket_data remote6 = {.host = "2001:db8::10", .port = 4000};
    const ov_socket_data local6 = {.host = "::1", .port = 4000};
    const ov_socket_data name = {.host = "localhost", .port = 4000};

    testrun(!ov_interconnect_i_media_address_allowed(NULL, NULL, "192.0.2.10"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote, NULL));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote, ""));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote, "host"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &name, "127.0.0.1"));

    // the address of the signaling connection, whichever way it is written
    testrun(ov_interconnect_i_media_address_allowed(NULL, &remote, "192.0.2.10"));
    testrun(ov_interconnect_i_media_address_allowed(NULL, &mapped, "192.0.2.10"));
    testrun(ov_interconnect_i_media_address_allowed(NULL, &remote,
                                                    "::ffff:192.0.2.10"));
    testrun(ov_interconnect_i_media_address_allowed(NULL, &remote6,
                                                    "2001:db8:0::10"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote, "192.0.2.11"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote,
                                                     "2001:db8::10"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote6,
                                                     "2001:db8::11"));

    // no address of some instance
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote, "0.0.0.0"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote, "224.0.0.1"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote,
                                                     "239.255.255.255"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote,
                                                     "255.255.255.255"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote6, "::"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote6, "ff02::1"));

    // loopback only for a connection of this host
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote, "127.0.0.1"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &remote6, "::1"));
    testrun(ov_interconnect_i_media_address_allowed(NULL, &local, "127.0.0.1"));
    testrun(ov_interconnect_i_media_address_allowed(NULL, &local6, "::1"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &local, "127.0.0.2"));
    testrun(!ov_interconnect_i_media_address_allowed(NULL, &local, "192.0.2.10"));

    // the media network of a peer
    Identity identity = {0};
    testrun(!parse_network(NULL, &identity));
    testrun(!parse_network("198.51.100.0/24", NULL));
    testrun(!parse_network("", &identity));
    testrun(!parse_network("host/24", &identity));
    testrun(!parse_network("198.51.100.0/", &identity));
    testrun(!parse_network("198.51.100.0/0", &identity));
    testrun(!parse_network("198.51.100.0/33", &identity));
    testrun(!parse_network("198.51.100.0/-1", &identity));
    testrun(!parse_network("198.51.100.0/24x", &identity));
    testrun(!parse_network("198.51.100.0/ 24", &identity));
    testrun(!parse_network("2001:db8::/129", &identity));
    testrun(!identity.media.set);

    testrun(!ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                     "198.51.100.7"));

    testrun(parse_network("198.51.100.0/24", &identity));
    testrun(identity.media.set);
    testrun(4 == identity.media.length);
    testrun(24 == identity.media.prefix);

    testrun(ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                    "198.51.100.7"));
    testrun(ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                    "198.51.100.255"));
    testrun(ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                    "192.0.2.10"));
    testrun(!ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                     "198.51.101.7"));
    testrun(!ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                     "224.0.0.1"));

    // one address, and a prefix which ends within a byte
    testrun(parse_network("198.51.100.7", &identity));
    testrun(32 == identity.media.prefix);
    testrun(ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                    "198.51.100.7"));
    testrun(!ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                     "198.51.100.6"));

    testrun(parse_network("198.51.100.64/26", &identity));
    testrun(ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                    "198.51.100.127"));
    testrun(!ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                     "198.51.100.128"));
    testrun(!ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                     "198.51.100.63"));

    testrun(parse_network("2001:db8:1::/48", &identity));
    testrun(16 == identity.media.length);
    testrun(ov_interconnect_i_media_address_allowed(&identity, &remote6,
                                                    "2001:db8:1:2::3"));
    testrun(!ov_interconnect_i_media_address_allowed(&identity, &remote6,
                                                     "2001:db8:2::3"));
    // an IPv4 address is none of an IPv6 network
    testrun(!ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                     "198.51.100.7"));

    // a loopback network does not make a remote send to this host
    testrun(parse_network("127.0.0.0/8", &identity));
    testrun(!ov_interconnect_i_media_address_allowed(&identity, &remote,
                                                     "127.0.0.2"));
    testrun(ov_interconnect_i_media_address_allowed(&identity, &local,
                                                    "127.0.0.2"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_read_password_file(void) {

    char out[OV_INTERCONNECT_PASSWORD_MAX] = {0};
    char longest[OV_INTERCONNECT_PASSWORD_MAX + 4] = {0};

    char *file = test_password_file("read.pw", "the password");
    char *link = domains_path(test_resource_dir, "link.pw");
    testrun(file && link);

    testrun(!read_password_file(NULL, out, sizeof(out)));
    testrun(!read_password_file("", out, sizeof(out)));
    testrun(!read_password_file(file, NULL, sizeof(out)));
    testrun(!read_password_file(file, out, 1));
    testrun(!read_password_file(file, out, sizeof(out) + 1));
    testrun(!read_password_file("/nonexistent/file", out, sizeof(out)));
    testrun(!read_password_file(test_resource_dir, out, sizeof(out)));

    testrun(read_password_file(file, out, sizeof(out)));
    testrun(0 == strcmp(out, "the password"));

    // no room for it
    testrun(!read_password_file(file, out, strlen("the password")));
    testrun(read_password_file(file, out, strlen("the password") + 1));

    // not through a symbolic link
    testrun(0 == symlink(file, link));
    testrun(!read_password_file(link, out, sizeof(out)));
    testrun(0 == unlink(link));

    // the first line, whatever ends it
    FILE *fp = fopen(file, "w");
    testrun(fp);
    fputs("first\r\nsecond\n", fp);
    fclose(fp);
    testrun(read_password_file(file, out, sizeof(out)));
    testrun(0 == strcmp(out, "first"));

    fp = fopen(file, "w");
    testrun(fp);
    fputs("no end of line", fp);
    fclose(fp);
    testrun(read_password_file(file, out, sizeof(out)));
    testrun(0 == strcmp(out, "no end of line"));

    // no password
    fp = fopen(file, "w");
    testrun(fp);
    fclose(fp);
    testrun(!read_password_file(file, out, sizeof(out)));

    fp = fopen(file, "w");
    testrun(fp);
    fputs("\npassword", fp);
    fclose(fp);
    testrun(!read_password_file(file, out, sizeof(out)));

    // the longest password, and one which is longer
    memset(longest, 'x', OV_INTERCONNECT_PASSWORD_MAX - 1);
    fp = fopen(file, "w");
    testrun(fp);
    fputs(longest, fp);
    fputs("\n", fp);
    fclose(fp);
    testrun(read_password_file(file, out, sizeof(out)));
    testrun(0 == strcmp(out, longest));

    for (size_t more = 1; more < 4; more++) {

        memset(longest, 'x', OV_INTERCONNECT_PASSWORD_MAX - 1 + more);
        fp = fopen(file, "w");
        testrun(fp);
        fputs(longest, fp);
        fclose(fp);
        testrun(!read_password_file(file, out, sizeof(out)));
    }

    file = test_password_file_free(file);
    free(link);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *peers_json(const char *str) {

    return ov_value_json_parse(str, strlen(str), ov_value_config_default(),
                               NULL);
}

/*----------------------------------------------------------------------------*/

/* The config of the peers and of the password of the cc socket: whatever is
 * wrong with it, there is no instance. */
int test_identities(void) {

    char buffer[4 * PATH_MAX] = {0};

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    ov_interconnect_config config = self->config;
    testrun(NULL == ov_interconnect_free(self));

    config.password[0] = 0;

    char *one = test_password_file("one.pw", "password one");
    char *two = test_password_file("two.pw", "password two");
    char *same = test_password_file("same.pw", "password one");
    char *empty = test_password_file("empty.pw", "");
    testrun(one && two && same && empty);

    // (1) neither peers nor password

    testrun(!ov_interconnect_create(config));

    ov_value *peers = peers_json("{}");
    config.peers = peers;
    testrun(!ov_interconnect_create(config));
    peers = ov_value_free(peers);

    peers = peers_json("[]");
    config.peers = peers;
    testrun(!ov_interconnect_create(config));
    strcpy(config.password, TEST_PASSWORD);
    testrun(!ov_interconnect_create(config));
    config.password[0] = 0;
    peers = ov_value_free(peers);

    // (2) a peer which is not complete, or wrong

    const char *invalid[] = {
        // no object
        "\"alpha\"",
        // no password
        "{\"loops\":[]}",
        "{\"password\":\"password one\",\"loops\":[]}",
        "{\"password\":{\"path\":\"/nonexistent/file\"},\"loops\":[]}",
        "{\"password\":{\"path\":\"%s\"},\"loops\":[]}",
        // no loops
        "{\"password\":{\"path\":\"%s\"}}",
        "{\"password\":{\"path\":\"%s\"},\"loops\":\"one\"}",
        "{\"password\":{\"path\":\"%s\"},\"loops\":[1]}",
        "{\"password\":{\"path\":\"%s\"},\"loops\":[\"\"]}",
        // sessions
        "{\"password\":{\"path\":\"%s\"},\"loops\":[],\"sessions\":0}",
        "{\"password\":{\"path\":\"%s\"},\"loops\":[],\"sessions\":65}",
        "{\"password\":{\"path\":\"%s\"},\"loops\":[],\"sessions\":\"1\"}",
        "{\"password\":{\"path\":\"%s\"},\"loops\":[],\"sessions\":1.5}",
        // media
        "{\"password\":{\"path\":\"%s\"},\"loops\":[],\"media\":1}",
        "{\"password\":{\"path\":\"%s\"},\"loops\":[],\"media\":\"host\"}",
        ("{\"password\":{\"path\":\"%s\"},\"loops\":[],"
         "\"media\":\"0.0.0.0/0\"}"),
    };

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        // %s is the file: the one without password for the first of them
        const char *file = strstr(invalid[i], "%s");
        const int head = file ? (int)(file - invalid[i]) : 0;

        if (file)
            snprintf(buffer, sizeof(buffer), "{\"alpha\":%.*s%s%s}", head,
                     invalid[i], (4 == i) ? empty : one, file + 2);
        else
            snprintf(buffer, sizeof(buffer), "{\"alpha\":%s}", invalid[i]);

        peers = peers_json(buffer);
        testrun(peers);
        config.peers = peers;
        testrun(!ov_interconnect_create(config));
        peers = ov_value_free(peers);
    }

    // a name which is none
    snprintf(buffer, sizeof(buffer),
             "{\"\":{\"password\":{\"path\":\"%s\"},\"loops\":[]}}", one);
    peers = peers_json(buffer);
    testrun(peers);
    config.peers = peers;
    testrun(!ov_interconnect_create(config));
    peers = ov_value_free(peers);

    // two peers with one password are one peer
    snprintf(buffer, sizeof(buffer),
             "{\"alpha\":{\"password\":{\"path\":\"%s\"},\"loops\":[]},"
             "\"beta\":{\"password\":{\"path\":\"%s\"},\"loops\":[]}}",
             one, same);
    peers = peers_json(buffer);
    testrun(peers);
    config.peers = peers;
    testrun(!ov_interconnect_create(config));
    peers = ov_value_free(peers);

    // (3) two peers: a server, but no client

    snprintf(buffer, sizeof(buffer),
             "{\"alpha\":{\"password\":{\"path\":\"%s\"},"
             "\"loops\":[\"one\",\"one\",\"two\"],\"sessions\":64,"
             "\"media\":\"2001:db8::/32\"},"
             "\"beta\":{\"password\":{\"path\":\"%s\"},\"loops\":[]}}",
             one, two);
    peers = peers_json(buffer);
    testrun(peers);
    config.peers = peers;

    self = ov_interconnect_create(config);
    testrun(self);
    testrun(NULL == self->legacy);
    testrun(2 == ov_dict_count(self->identities));

    const Identity *alpha = ov_dict_get(self->identities, "alpha");
    const Identity *beta = ov_dict_get(self->identities, "beta");
    testrun(alpha && beta);
    testrun(0 == strcmp("alpha", alpha->name));
    testrun(0 == strcmp("password one", alpha->password));
    testrun(!alpha->legacy);
    testrun(2 == ov_dict_count(alpha->loops));
    testrun(64 == alpha->sessions);
    testrun(alpha->media.set && (32 == alpha->media.prefix));
    testrun(beta->loops && (0 == ov_dict_count(beta->loops)));
    testrun(IMPL_PEER_SESSIONS_DEFAULT == beta->sessions);
    testrun(!beta->media.set);

    testrun(alpha ==
            ov_interconnect_i_authenticate(self, "alpha", "password one"));
    testrun(beta ==
            ov_interconnect_i_authenticate(self, "beta", "password two"));
    testrun(!ov_interconnect_i_authenticate(self, "beta", "password one"));

    // nobody registers at a cc socket there is no password for
    testrun(!ov_interconnect_i_password_is_valid(self, ""));
    testrun(!ov_interconnect_i_password_is_valid(self, "password one"));

    // (4) the loops of an identity, and the messages of the ones refused

    Peer peer = {.identity = alpha};
    testrun(ov_interconnect_i_loop_allowed(&peer, 5, "one"));
    testrun(ov_interconnect_i_loop_allowed(&peer, 5, "two"));
    testrun(!peer.refused.logged);
    testrun(!ov_interconnect_i_loop_allowed(NULL, 5, "one"));
    testrun(!ov_interconnect_i_loop_allowed(&peer, 5, NULL));
    testrun(!peer.refused.logged);

    testrun(!ov_interconnect_i_loop_allowed(&peer, 5, "three"));
    testrun(peer.refused.logged);
    testrun(0 == peer.refused.suppressed);
    testrun(!ov_interconnect_i_loop_allowed(&peer, 5, "three"));
    testrun(!ov_interconnect_i_loop_allowed(&peer, 5, "four"));
    testrun(2 == peer.refused.suppressed);

    // logged again after the interval, with what was not
    peer.refused.last_usec -= IMPL_REFUSED_LOG_INTERVAL_USEC;
    testrun(!ov_interconnect_i_loop_allowed(&peer, 5, "three"));
    testrun(0 == peer.refused.suppressed);

    // a connection nobody registered at has no loop
    Peer nobody = {0};
    testrun(!ov_interconnect_i_loop_allowed(&nobody, 5, "one"));

    // (5) the sessions of an identity

    testrun(!ov_interconnect_i_session_allowed(NULL, beta));
    testrun(!ov_interconnect_i_session_allowed(self, NULL));
    testrun(ov_interconnect_i_session_allowed(self, beta));

    Peer *connection = ov_interconnect_i_peer_create(self, 4242);
    testrun(connection);
    connection->identity = beta;

    ov_interconnect_session_config session_config = {
        .base = self,
        .loop = loop,
        .dtls = self->dtls,
        .signaling = 4242,
        .keepalive_trigger_usec = 3600 * 1000 * 1000ull,
    };
    session_config.remote.media =
        (ov_socket_data){.host = "127.0.0.1", .port = 4000};

    ov_interconnect_session *session =
        ov_interconnect_i_session_create(self, session_config, 4242);
    testrun(session);
    testrun(!session->keepalive.probing);

    // the session of beta is none of alpha
    testrun(ov_interconnect_i_session_allowed(self, alpha));
    testrun(!session->keepalive.probing);

    // refused, and the one in use is probed
    testrun(!ov_interconnect_i_session_allowed(self, beta));
    testrun(session->keepalive.probing);

    testrun(ov_interconnect_i_drop_session_by_signaling_socket(self, 4242));
    testrun(ov_interconnect_i_session_allowed(self, beta));

    testrun(NULL == ov_interconnect_free(self));

    // the client role has one peer, its server
    config.socket.client = true;
    testrun(!ov_interconnect_create(config));
    peers = ov_value_free(peers);

    peers = test_peers("server", one, "[\"one\"]", "");
    testrun(peers);
    config.peers = peers;
    self = ov_interconnect_create(config);
    testrun(self);
    testrun(ov_dict_get(self->identities, "server") ==
            ov_interconnect_i_server_identity(self));
    testrun(NULL == ov_interconnect_i_server_identity(NULL));
    testrun(NULL == ov_interconnect_free(self));
    config.socket.client = false;

    // (6) the password of the cc socket

    config.socket.cc = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = TCP, .host = "127.0.0.1"});

    // none
    testrun(!ov_interconnect_create(config));

    strncpy(config.command.password, "/nonexistent/file", PATH_MAX - 1);
    testrun(!ov_interconnect_create(config));

    strncpy(config.command.password, empty, PATH_MAX - 1);
    testrun(!ov_interconnect_create(config));

    // the one of a peer
    strncpy(config.command.password, same, PATH_MAX - 1);
    testrun(!ov_interconnect_create(config));

    strncpy(config.command.password, two, PATH_MAX - 1);
    self = ov_interconnect_create(config);
    testrun(self);
    testrun(ov_interconnect_i_password_is_valid(self, "password two"));
    testrun(!ov_interconnect_i_password_is_valid(self, "password one"));
    testrun(NULL == ov_interconnect_free(self));

    /* The password of the instances is the one of the cc socket if it has
     * none of its own, but no password of a peer */
    config.command.password[0] = 0;
    strcpy(config.password, TEST_PASSWORD);
    self = ov_interconnect_create(config);
    testrun(self);
    testrun(ov_interconnect_i_password_is_valid(self, TEST_PASSWORD));
    testrun(!ov_interconnect_i_authenticate(self, "server", TEST_PASSWORD));
    testrun(NULL == ov_interconnect_free(self));

    peers = ov_value_free(peers);

    // (7) "peers" and "command" of a config

    snprintf(buffer, sizeof(buffer),
             "{\"interconnect\":{\"name\":\"name\","
             "\"peers\":{\"alpha\":{}},"
             "\"command\":{\"password\":{\"path\":\"%s\"}}}}",
             two);
    ov_value *json = peers_json(buffer);
    testrun(json);

    ov_interconnect_config parsed = ov_interconnect_config_from_value(json);
    testrun(0 == strcmp(parsed.name, "name"));
    testrun(parsed.peers ==
            ov_value_pointer_get(json, "/interconnect/peers"));
    testrun(0 == strcmp(parsed.command.password, two));
    json = ov_value_free(json);

    json = peers_json("{\"interconnect\":{\"name\":\"name\",\"peers\":[]}}");
    testrun(json);
    parsed = ov_interconnect_config_from_value(json);
    testrun(0 == parsed.name[0]);
    testrun(NULL == parsed.peers);
    json = ov_value_free(json);

    json = peers_json("{\"interconnect\":{\"name\":\"name\","
                      "\"command\":{\"password\":{\"path\":1}}}}");
    testrun(json);
    parsed = ov_interconnect_config_from_value(json);
    testrun(0 == parsed.name[0]);
    json = ov_value_free(json);

    one = test_password_file_free(one);
    two = test_password_file_free(two);
    same = test_password_file_free(same);
    empty = test_password_file_free(empty);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_same_host(void) {

    testrun(!same_host(NULL, "127.0.0.1"));
    testrun(!same_host("127.0.0.1", NULL));
    testrun(!same_host("", ""));
    testrun(same_host("127.0.0.1", "127.0.0.1"));
    testrun(same_host("::ffff:127.0.0.1", "127.0.0.1"));
    testrun(same_host("127.0.0.1", "::ffff:127.0.0.1"));
    testrun(same_host("::FFFF:7f00:1", "127.0.0.1"));
    testrun(!same_host("::ffff:127.0.0.2", "127.0.0.1"));
    testrun(same_host("::1", "0:0:0:0:0:0:0:1"));
    testrun(!same_host("::1", "127.0.0.1"));
    // IPv4 compatible (not mapped) is some other address
    testrun(!same_host("::127.0.0.1", "127.0.0.1"));
    testrun(same_host("localhost", "localhost"));
    testrun(!same_host("localhost", "127.0.0.1"));

    // one key for both ways to write the address of the media
    char a[OV_HOST_NAME_MAX + 20] = {0};
    char b[OV_HOST_NAME_MAX + 20] = {0};
    ov_socket_data v4 = {.host = "127.0.0.1", .port = 5000};
    ov_socket_data v6 = {.host = "::ffff:127.0.0.1", .port = 5000};
    testrun(media_remote_key(a, sizeof(a), &v4));
    testrun(media_remote_key(b, sizeof(b), &v6));
    testrun(0 == strcmp(a, "127.0.0.1:5000"));
    testrun(0 == strcmp(a, b));
    ov_socket_data plain6 = {.host = "::1", .port = 5000};
    testrun(media_remote_key(b, sizeof(b), &plain6));
    testrun(0 == strcmp(b, "::1:5000"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A session which lost its media address goes with its connection: the
 * peer is told by the close. */
int test_evict_session(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    Client client = {0};
    testrun(client_open(loop, self, &client));
    testrun(0 == client_request_code(loop, &client, msg_register(TEST_PASSWORD)));

    intptr_t socket = 0;
    ov_dict_for_each(self->peers, &socket, get_first_key);
    testrun(0 < socket);

    ov_interconnect_session_config config = {
        .base = self,
        .loop = loop,
        .dtls = self->dtls,
        .signaling = (int)socket,
        .keepalive_trigger_usec = 3600 * 1000 * 1000ull,
        .remote.media = {.host = "127.0.0.1", .port = 5000},
    };

    testrun(ov_interconnect_i_session_create(self, config, (int)socket));
    testrun(1 == ov_dict_count(self->session.by_signaling));

    evict_session(self, (int)socket);

    testrun(0 == ov_dict_count(self->session.by_signaling));
    testrun(0 == ov_dict_count(self->session.by_media_remote));
    testrun(0 == ov_dict_count(self->peers));

    bool closed = false;
    testrun(!client_recv(loop, &client, TEST_DEADLINE_USECS, &closed));
    testrun(closed);

    client_close(&client);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

/* SRTP of a session is ready: the client role sends its loops, once. */
int test_ov_interconnect_srtp_ready(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = NULL;
    ov_interconnect *self = NULL;

    testrun(setup_interconnect(&loop, &io, &self));

    ov_value *loops = generate_loop_config();
    testrun(ov_interconnect_load_loops(self, loops));
    loops = ov_value_free(loops);

    Client client = {0};
    testrun(client_open(loop, self, &client));
    testrun(0 ==
            client_request_code(loop, &client, msg_register(TEST_PASSWORD)));

    intptr_t key = 0;
    ov_dict_for_each(self->peers, &key, get_first_key);
    int socket = (int)key;
    testrun(0 < socket);

    Peer *peer = ov_interconnect_i_peer_get(self, socket);
    testrun(peer);

    ov_interconnect_session_config config = {
        .base = self,
        .loop = loop,
        .dtls = self->dtls,
        .signaling = socket,
        .keepalive_trigger_usec = 3600 * 1000 * 1000ull,
    };

    config.remote.media = (ov_socket_data){.host = "127.0.0.1", .port = 1234};

    ov_interconnect_session *session =
        ov_interconnect_i_session_create(self, config, socket);
    testrun(session);

    // a session of some connection which is gone
    config.signaling = 4242;
    config.remote.media.port = 1235;
    ov_interconnect_session *lost =
        ov_interconnect_i_session_create(self, config, 4242);
    testrun(lost);

    testrun(!ov_interconnect_srtp_ready(NULL, session));
    testrun(!ov_interconnect_srtp_ready(self, NULL));

    // (1) the server role does not send any loops

    testrun(!self->config.socket.client);
    testrun(!ov_interconnect_srtp_ready(self, session));
    testrun(!peer->sent.loops);
    testrun(!ov_interconnect_session_loops_added(session));

    bool closed = false;
    testrun(!client_recv(loop, &client, 50 * 1000, &closed));
    testrun(!closed);

    // (2) the client role

    self->config.socket.client = true;

    // no peer of the connection of the session
    testrun(!ov_interconnect_srtp_ready(self, lost));
    testrun(!ov_interconnect_session_loops_added(lost));

    // a peer, but the loops are not to be sent: they are not outstanding
    Peer *lost_peer = ov_interconnect_i_peer_create(self, 4242);
    testrun(lost_peer);
    testrun(!ov_interconnect_srtp_ready(self, lost));
    testrun(!lost_peer->sent.loops);
    testrun(!ov_interconnect_session_loops_added(lost));

    testrun(ov_interconnect_srtp_ready(self, session));
    testrun(peer->sent.loops);
    testrun(ov_interconnect_session_loops_added(session));

    ov_value *msg = client_recv(loop, &client, TEST_DEADLINE_USECS, NULL);
    testrun(msg);
    testrun(0 == strcmp("connect_loops", ov_value_api_get_event(msg)));
    testrun(!ov_value_api_get_response(msg));

    const ov_value *array =
        ov_value_pointer_get(msg, "/" OV_KEY_PARAMETER "/" OV_KEY_LOOPS);
    testrun(ov_value_is_array(array));
    testrun(3 == ov_value_array_count(array));

    for (size_t i = 0; i < 3; i++) {

        const ov_value *item = ov_value_array_get((ov_value *)array, i);
        const char *name =
            ov_value_get_string(ov_value_object_get(item, OV_KEY_NAME));
        testrun(name);

        const ov_interconnect_loop *l = ov_interconnect_get_loop(self, name);
        testrun(l);
        testrun(ov_interconnect_loop_get_ssrc(l) ==
                ov_value_get_number(ov_value_object_get(item, OV_KEY_SSRC)));
    }

    msg = ov_value_free(msg);

    // (3) ready again (new handshake of the session): nothing is sent

    peer->sent.loops = false;
    testrun(ov_interconnect_srtp_ready(self, session));
    testrun(!peer->sent.loops);
    testrun(!client_recv(loop, &client, 50 * 1000, &closed));
    testrun(!closed);

    self->config.socket.client = false;

    client_close(&client);

    testrun(NULL == ov_interconnect_free(self));
    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

/* An instance with the loop "one". Its "multicast group" is a socket of the
 * test, the mixers are connections of the test: it sees what is sent to the
 * group and sends what a mixer does. */
struct site {

    ov_io *io;
    ov_interconnect *self;

    int group;
    uint16_t port;

    int mixer[4];
};

/*----------------------------------------------------------------------------*/

static bool site_load(struct site *site) {

    ov_value *conf = ov_value_object();
    ov_value *interconnect = ov_value_object();
    ov_value *loops = ov_value_object();
    ov_value_object_set(conf, "interconnect", interconnect);
    ov_value_object_set(interconnect, "loops", loops);
    ov_value_object_set(loops, "one",
                        generate_loop((ov_socket_configuration){
                            .host = "127.0.0.1", .port = site->port, .type = UDP}));

    bool loaded = ov_interconnect_load_loops(site->self, conf);
    ov_value_free(conf);
    return loaded;
}

/*----------------------------------------------------------------------------*/

static bool site_open(struct site *site, ov_event_loop *loop,
                      const struct site *server) {

    *site = (struct site){.group = -1, .mixer = {-1, -1, -1, -1}};

    ov_io_config io_config = {.loop = loop};
    io_config.limits.reconnect_interval_usec = 100 * 1000;
    strncpy(io_config.domain.path, test_resource_dir, PATH_MAX - 1);

    site->io = ov_io_create(io_config);
    if (!site->io)
        return false;

    ov_interconnect_config config = test_config(loop, site->io);

    if (server) {
        config.socket.client = true;
        config.socket.signaling = server->self->config.socket.signaling;
    }

    site->group = udp_open(&site->port);
    site->self = ov_interconnect_create(config);

    return (-1 != site->group) && site->self && site_load(site);
}

/*----------------------------------------------------------------------------*/

static void site_close(struct site *site) {

    for (size_t i = 0; i < 4; i++) {
        if (-1 != site->mixer[i])
            close(site->mixer[i]);
    }

    if (-1 != site->group)
        close(site->group);

    site->self = ov_interconnect_free(site->self);
    site->io = ov_io_free(site->io);
    *site = (struct site){.group = -1, .mixer = {-1, -1, -1, -1}};
}

/*----------------------------------------------------------------------------*/

struct session_search {

    uint16_t port;
    ov_interconnect_session *session;
};

static bool search_session(const void *key, void *val, void *data) {

    struct session_search *search = data;

    if (key && val &&
        ((0 == search->port) ||
         (search->port ==
          ov_interconnect_session_get_media_remote(val).port)))
        search->session = val;

    return true;
}

/*----------------------------------------------------------------------------*/

/* The session with the remote, NULL as long as it is not ready for media. */
static ov_interconnect_session *site_session(const struct site *site,
                                             const struct site *remote) {

    struct session_search search = {
        .port = remote->self->config.socket.media.port};

    ov_dict_for_each(site->self->session.by_signaling, &search, search_session);

    ov_interconnect_session *session = search.session;

    if (!session || !session->dtls.handshaked || !session->srtp.ready ||
        !ov_dict_is_set(session->loops, "one"))
        return NULL;

    return session;
}

/*----------------------------------------------------------------------------*/

static bool sites_connect(ov_event_loop *loop, const struct site *one,
                          const struct site *two) {

    for (size_t i = 0; i < 1000; i++) {

        if (site_session(one, two) && site_session(two, one))
            return true;

        loop->run(loop, 10 * 1000);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool count_lanes(const void *key, void *val, void *data) {

    if (key && val)
        (*(size_t *)data)++;

    return true;
}

static size_t site_lanes(const struct site *site) {

    size_t count = 0;
    ov_interconnect_i_for_each_lane(site->self->loops, &count, count_lanes);
    return count;
}

/*----------------------------------------------------------------------------*/

/* What the mixer of the lane sends: a frame with its payload filled. */
static bool mixer_sends(const ov_interconnect_loop *lane, int socket,
                        uint8_t fill) {

    uint8_t frame[RTP_HEADER_MIN + 160] = {0x80, 100, 0, 1, 0, 0, 0, 1, 1};
    memset(frame + RTP_HEADER_MIN, fill, 160);

    const ov_mixer_forward forward = ov_interconnect_loop_get_forward(lane);

    struct sockaddr_storage sa = {0};

    return ov_socket_fill_sockaddr_storage(&sa, AF_INET, forward.socket.host,
                                           forward.socket.port) &&
           (sizeof(frame) == sendto(socket, frame, sizeof(frame), 0,
                                    (struct sockaddr *)&sa,
                                    sizeof(struct sockaddr_in)));
}

/*----------------------------------------------------------------------------*/

/* Run until a frame is there. Returns its SSRC, 0 if there is none or if its
 * payload is not filled with fill. */
static uint32_t group_ssrc(ov_event_loop *loop, int socket, uint8_t fill) {

    uint8_t frame[2048] = {0};
    uint32_t ssrc = 0;

    for (size_t i = 0; i < 30; i++) {

        loop->run(loop, 10 * 1000);

        if (RTP_HEADER_MIN + 160 !=
            recv(socket, frame, sizeof(frame), MSG_DONTWAIT))
            continue;

        for (size_t k = RTP_HEADER_MIN; k < RTP_HEADER_MIN + 160; k++) {
            if (fill != frame[k])
                return 0;
        }

        memcpy(&ssrc, frame + 8, sizeof(ssrc));
        return ntohl(ssrc);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

/* Two remotes use one loop of a server at the same time: their frames are two
 * streams within the loop, and each of them gets the mix which leaves out
 * its own stream - and nothing else. */
int test_two_sessions_of_one_loop(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 200, .max.timers = 200});
    testrun(loop);

    struct site server = {0};
    struct site a = {0};
    struct site b = {0};

    testrun(site_open(&server, loop, NULL));

    server.mixer[0] = add_mixer(server.self, loop, true);
    testrun(-1 != server.mixer[0]);

    const ov_interconnect_loop *at_server =
        ov_interconnect_get_loop(server.self, "one");
    testrun(ov_interconnect_loop_has_mixer(at_server));

    const uint32_t ssrc = ov_interconnect_loop_get_ssrc(at_server);

    // (1) one session: the loop itself, with its SSRC

    testrun(site_open(&a, loop, &server));
    a.mixer[0] = add_mixer(a.self, loop, true);
    testrun(-1 != a.mixer[0]);
    testrun(sites_connect(loop, &server, &a));

    const ov_interconnect_loop *at_a = ov_interconnect_get_loop(a.self, "one");

    testrun(1 == site_lanes(&server));
    testrun(at_server == ov_interconnect_i_get_lane(
                             server.self, site_session(&server, &a), "one",
                             false));

    testrun(mixer_sends(at_a, a.group, 1));
    testrun(ssrc == group_ssrc(loop, server.group, 1));
    testrun(mixer_sends(at_server, server.group, 2));
    testrun(ov_interconnect_loop_get_ssrc(at_a) == group_ssrc(loop, a.group, 2));

    // (2) a second one: a lane of its own, which gets the next mixer

    testrun(site_open(&b, loop, &server));
    b.mixer[0] = add_mixer(b.self, loop, true);
    testrun(-1 != b.mixer[0]);
    testrun(sites_connect(loop, &server, &b));

    const ov_interconnect_loop *at_b = ov_interconnect_get_loop(b.self, "one");

    testrun(2 == site_lanes(&server));
    testrun(1 == site_lanes(&a));
    testrun(1 == site_lanes(&b));

    const ov_interconnect_loop *lane = ov_interconnect_i_get_lane(
        server.self, site_session(&server, &b), "one", false);
    testrun(lane);
    testrun(lane != at_server);
    testrun(at_server == ov_interconnect_i_get_lane(
                             server.self, site_session(&server, &a), "one",
                             false));

    testrun(0 != ov_interconnect_loop_get_ssrc(lane));
    testrun(ssrc != ov_interconnect_loop_get_ssrc(lane));
    testrun(ssrc == ov_interconnect_loop_get_ssrc(at_server));

    testrun(!ov_interconnect_loop_has_mixer(lane));
    server.mixer[1] = add_mixer(server.self, loop, true);
    testrun(-1 != server.mixer[1]);
    testrun(ov_interconnect_loop_has_mixer(lane));
    testrun(ov_interconnect_loop_get_mixer(lane) !=
            ov_interconnect_loop_get_mixer(at_server));

    // the mixer of the lane leaves out the stream of the second remote
    testrun(ov_interconnect_loop_get_ssrc(lane) ==
            ov_interconnect_loop_get_forward(lane).ssrc);
    testrun(0 == strcmp("one", ov_interconnect_loop_get_loop_data(lane).name));
    testrun(server.port ==
            ov_interconnect_loop_get_loop_data(lane).socket.port);

    // (3) frames of both remotes at once: two streams, always the same

    for (uint8_t i = 10; i < 20; i++) {

        testrun(mixer_sends(at_a, a.group, i));
        testrun(ssrc == group_ssrc(loop, server.group, i));

        testrun(mixer_sends(at_b, b.group, 100 + i));
        testrun(ov_interconnect_loop_get_ssrc(lane) ==
                group_ssrc(loop, server.group, 100 + i));
    }

    /* (4) the mix of a lane is sent to its remote only: the mix of the other
     * one contains the frames of this remote */

    testrun(mixer_sends(at_server, server.group, 30));
    testrun(ov_interconnect_loop_get_ssrc(at_a) ==
            group_ssrc(loop, a.group, 30));
    testrun(!udp_got_something(b.group));

    testrun(mixer_sends(lane, server.group, 31));
    testrun(ov_interconnect_loop_get_ssrc(at_b) ==
            group_ssrc(loop, b.group, 31));
    testrun(0 == group_ssrc(loop, a.group, 31));
    testrun(!udp_got_something(a.group));

    // (5) a loop which is connected with another one: both streams are

    uint16_t port = 0;
    int other = udp_open(&port);
    testrun(-1 != other);

    ov_mc_loop_data dest = {.socket = {.host = "127.0.0.1", .port = port}};
    testrun(ov_interconnect_loop_duplicate((ov_interconnect_loop *)at_server,
                                           dest, true));

    testrun(mixer_sends(at_a, a.group, 40));
    testrun(ssrc == group_ssrc(loop, other, 40));
    testrun(mixer_sends(at_b, b.group, 41));
    testrun(ov_interconnect_loop_get_ssrc(lane) == group_ssrc(loop, other, 41));

    testrun(ov_interconnect_loop_duplicate((ov_interconnect_loop *)at_server,
                                           dest, false));
    while (udp_got_something(server.group)) {
    }

    // (6) the loop is loaded again: the sessions keep their lanes

    const uint32_t former = ov_interconnect_loop_get_ssrc(at_server);
    testrun(site_load(&server));
    testrun(2 == site_lanes(&server));
    at_server = ov_interconnect_get_loop(server.self, "one");
    testrun(at_server == ov_interconnect_i_get_lane(
                             server.self, site_session(&server, &a), "one",
                             false));
    testrun(lane == ov_interconnect_i_get_lane(
                        server.self, site_session(&server, &b), "one", false));
    testrun(mixer_sends(at_b, b.group, 50));
    testrun(ov_interconnect_loop_get_ssrc(lane) ==
            group_ssrc(loop, server.group, 50));

    // ... and the first one its SSRC, which its remote was told
    testrun(former == ov_interconnect_loop_get_ssrc(at_server));
    testrun(mixer_sends(at_a, a.group, 51));
    testrun(former == group_ssrc(loop, server.group, 51));

    // (7) the first remote leaves: the second one keeps its stream

    site_close(&a);

    for (size_t i = 0;
         (i < 300) && (1 < ov_dict_count(server.self->session.by_signaling));
         i++)
        loop->run(loop, 10 * 1000);

    testrun(1 == ov_dict_count(server.self->session.by_signaling));
    testrun(2 == site_lanes(&server));
    testrun(lane == ov_interconnect_i_get_lane(
                        server.self, site_session(&server, &b), "one", false));

    // ... and the loop is free for the next one
    testrun(site_open(&a, loop, &server));
    testrun(sites_connect(loop, &server, &a));
    testrun(2 == site_lanes(&server));
    testrun(at_server == ov_interconnect_i_get_lane(
                             server.self, site_session(&server, &a), "one",
                             false));

    // (8) the second remote leaves, with its lane

    site_close(&b);

    for (size_t i = 0;
         (i < 300) && (1 < ov_dict_count(server.self->session.by_signaling));
         i++)
        loop->run(loop, 10 * 1000);

    testrun(1 == site_lanes(&server));
    testrun(site_session(&server, &a));

    /* (9) a SSRC is used once within the instance, and the lanes of a loop are
     * limited */

    ov_interconnect_loop *one = (ov_interconnect_loop *)at_server;
    testrun(!ssrc_is_used(server.self->loops, one));

    int sessions[IMPL_LOOP_LANES_MAX] = {0};

    for (size_t i = 1; i < IMPL_LOOP_LANES_MAX; i++)
        testrun(ov_interconnect_i_get_lane(
            server.self, (ov_interconnect_session *)&sessions[i], "one", true));

    testrun(IMPL_LOOP_LANES_MAX == site_lanes(&server));
    testrun(!ov_interconnect_i_get_lane(
        server.self, (ov_interconnect_session *)&sessions[0], "one", true));

    for (size_t i = 1; i < IMPL_LOOP_LANES_MAX; i++)
        ov_interconnect_i_release_lanes(
            server.self, (ov_interconnect_session *)&sessions[i]);

    testrun(1 == site_lanes(&server));

    close(other);
    site_close(&a);
    site_close(&server);

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

OV_TEST_RUN("ov_interconnect_core_test",

            domains_init,

            test_ov_interconnect_create,
            test_ov_interconnect_config_from_value,
            check_loops_of_client_fit_session,
            test_ov_interconnect_load_loops,
            test_check_config,
            test_internal_host_is_loopback,
            test_config_items,
            test_load_loop,
            test_sessions_and_peers,
            test_media_address_claimed,
            test_media_address_claim_fails,
            test_media_address_allowed,
            test_read_password_file,
            test_identities,
            test_same_host,
            test_evict_session,
            test_ov_interconnect_srtp_ready,

            test_two_sessions_of_one_loop,

            domains_deinit);

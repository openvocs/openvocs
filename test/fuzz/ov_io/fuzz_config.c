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
*/
#include "fuzz.h"

#include <ov_io/ov_domain.h>
#include <ov_io/ov_io.h>
#include <ov_value/ov_value.h>

static void check_socket_config_strings(const ov_io_socket_config *cfg) {

    FUZZ_CHECK(cfg->socket.host[sizeof(cfg->socket.host) - 1] == '\0');
    FUZZ_CHECK(cfg->ssl.domain[sizeof(cfg->ssl.domain) - 1] == '\0');
    FUZZ_CHECK(
        cfg->ssl.certificate.cert[sizeof(cfg->ssl.certificate.cert) - 1] ==
        '\0');
    FUZZ_CHECK(
        cfg->ssl.certificate.key[sizeof(cfg->ssl.certificate.key) - 1] == '\0');
    FUZZ_CHECK(cfg->ssl.ca.file[sizeof(cfg->ssl.ca.file) - 1] == '\0');
    FUZZ_CHECK(cfg->ssl.ca.path[sizeof(cfg->ssl.ca.path) - 1] == '\0');
    FUZZ_CHECK(cfg->ssl.ca.client_ca[sizeof(cfg->ssl.ca.client_ca) - 1] ==
               '\0');
}

static void check_domain_config_strings(const ov_domain_config *cfg) {

    FUZZ_CHECK(cfg->name.length < sizeof(cfg->name.start));
    FUZZ_CHECK(cfg->name.start[cfg->name.length] == '\0');
    FUZZ_CHECK(cfg->name.start[sizeof(cfg->name.start) - 1] == '\0');
    FUZZ_CHECK(cfg->path[sizeof(cfg->path) - 1] == '\0');
    FUZZ_CHECK(cfg->certificate.cert[sizeof(cfg->certificate.cert) - 1] ==
               '\0');
    FUZZ_CHECK(cfg->certificate.key[sizeof(cfg->certificate.key) - 1] == '\0');
    FUZZ_CHECK(cfg->certificate.ca.file[sizeof(cfg->certificate.ca.file) - 1] ==
               '\0');
    FUZZ_CHECK(cfg->certificate.ca.path[sizeof(cfg->certificate.ca.path) - 1] ==
               '\0');
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size > 65536)
        return 0;

    ov_value *json = ov_value_json_parse(
        (const char *)data, size, ov_value_config_default(), NULL);
    if (!json)
        return 0;

    ov_io_config io_cfg = ov_io_config_from_value(json);
    FUZZ_CHECK(io_cfg.name[sizeof(io_cfg.name) - 1] == '\0');
    FUZZ_CHECK(io_cfg.domain.path[sizeof(io_cfg.domain.path) - 1] == '\0');

    ov_io_socket_config sock_cfg = ov_io_socket_config_from_value(json);
    check_socket_config_strings(&sock_cfg);

    ov_value *sock_val = ov_io_socket_config_to_value(sock_cfg);
    if (sock_val) {
        ov_io_socket_config rt_cfg = ov_io_socket_config_from_value(sock_val);
        check_socket_config_strings(&rt_cfg);
        sock_val = ov_value_free(sock_val);
    }

    ov_io_https_config https_cfg = ov_io_https_config_from_value(json);
    FUZZ_CHECK(https_cfg.socket.host[sizeof(https_cfg.socket.host) - 1] == '\0');

    ov_domain_config dom_cfg = ov_domain_config_from_value(json);
    check_domain_config_strings(&dom_cfg);

    ov_value *dom_val = ov_domain_config_to_value(dom_cfg);
    if (dom_val) {
        ov_domain_config dom_rt = ov_domain_config_from_value(dom_val);
        check_domain_config_strings(&dom_rt);
        dom_val = ov_value_free(dom_val);
    }

    json = ov_value_free(json);
    return 0;
}

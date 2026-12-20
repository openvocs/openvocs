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
        @file           fuzz_net.c
        @brief          ASan+UBSan fuzzer for ov_net config parsers, socket
                        address/transport helpers, and ov_mc_io_buffer.

        ------------------------------------------------------------------------
*/

#include <ov_log/ov_log.h>
#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_mc_io_buffer.h>
#include <ov_net/ov_socket.h>
#include <ov_net/ov_thread_loop.h>
#include <ov_value/ov_value.h>

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void on_mc_success(void *userdata, const ov_socket_data remote,
                          ov_value *value) {
    (void)userdata;
    (void)remote;
    ov_value_free(value);
}

static void on_mc_failure(void *userdata, const ov_socket_data remote) {
    (void)userdata;
    (void)remote;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static bool muted = false;
    if (!muted) {
        ov_log_mute();
        muted = true;
    }

    if (!data || 0 == size)
        return 0;

    /* 1. Transport parser & sockaddr helpers */
    char *str = malloc(size + 1);
    if (!str)
        return 0;
    memcpy(str, data, size);
    str[size] = '\0';

    (void)ov_socket_transport_parse_string(str, size);

    struct sockaddr_storage sa = {0};
    (void)ov_socket_fill_sockaddr_storage(&sa, AF_INET, str, 8080);
    (void)ov_socket_fill_sockaddr_storage(&sa, AF_INET6, str, 8080);

    /* 2. JSON config parsers (socket, event loop, thread loop) */
    ov_value *val =
        ov_value_json_parse(str, size, ov_value_config_default(), NULL);
    if (val) {
        ov_socket_configuration scfg = ov_socket_configuration_from_value(
            val, (ov_socket_configuration){0});
        ov_value *out = NULL;
        if (ov_socket_configuration_to_value(scfg, &out))
            ov_value_free(out);

        ov_event_loop_config lcfg = ov_event_loop_config_from_value(val);
        ov_value *lout = ov_event_loop_config_to_value(lcfg);
        ov_value_free(lout);

        ov_thread_loop_config tcfg = ov_thread_loop_config_from_value(val);
        ov_value *tout = ov_thread_loop_config_to_value(tcfg, NULL);
        ov_value_free(tout);

        ov_value_free(val);
    }

    /* 3. Multicast IO buffer streaming & LRU eviction */
    ov_mc_io_buffer *mc = ov_mc_io_buffer_create((ov_mc_io_buffer_config){
        .objects_only = (data[0] & 1) != 0,
        .max_bytes = 4096,
        .callback.success = on_mc_success,
        .callback.failure = on_mc_failure,
    });
    if (mc) {
        ov_socket_data remote = {0};
        snprintf(remote.host, sizeof(remote.host), "127.0.0.%u",
                 (unsigned)(data[0] & 0x0f));
        remote.port = (uint16_t)(1000 + (data[0] >> 4));
        (void)ov_mc_io_buffer_push(
            mc, remote, (ov_memory_pointer){.start = data, .length = size});
        if (size > 4) {
            size_t half = size / 2;
            (void)ov_mc_io_buffer_push(
                mc, remote,
                (ov_memory_pointer){.start = data, .length = half});
            (void)ov_mc_io_buffer_push(
                mc, remote,
                (ov_memory_pointer){.start = data + half,
                                    .length = size - half});
        }
        ov_mc_io_buffer_free(mc);
    }

    free(str);
    return 0;
}

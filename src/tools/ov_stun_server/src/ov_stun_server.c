/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_stun_server.c
        @author         Markus Töpfer

        @date           2021-10-25


        ------------------------------------------------------------------------
*/

#include <ov_base/ov_utils.h>
#include <stdlib.h>
#include <unistd.h>

#include <ov_net/ov_config.h>
#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_config_log.h>
#include <ov_value/ov_value.h>
#include <ov_net/ov_socket.h>

#include <ov_os/ov_os_event_loop.h>

#include <ov_ice/ov_stun_attribute.h>
#include <ov_ice/ov_stun_binding.h>
#include <ov_ice/ov_stun_frame.h>

#define IMPL_MAX_STUN_ATTRIBUTES STUN_FRAME_ATTRIBUTE_ARRAY_SIZE

#define CONFIG_PATH                                                            \
    OPENVOCS_ROOT                                                              \
    "/src/tools/ov_stun_server/config/default_config.json"

static bool debug = false;

/*----------------------------------------------------------------------------*/

/* port of some IPv4 or IPv6 address, 0 for any other */
static uint16_t source_port(const struct sockaddr_storage *sa) {

    switch (sa->ss_family) {

    case AF_INET:
        return ntohs(((const struct sockaddr_in *)sa)->sin_port);

    case AF_INET6:
        return ntohs(((const struct sockaddr_in6 *)sa)->sin6_port);

    default:
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

/* Attributes which have to be understood (below 0x8000), and are not.
 * The ones of a login are known, but this server asks nobody for one.
 *
 * @returns number of types written to unknown */
static size_t get_unknown(uint8_t *const attr[], size_t size,
                          uint16_t unknown[OV_STUN_UNKNOWN_ATTRIBUTES_MAX]) {

    size_t count = 0;

    for (size_t i = 0; (i < size) && attr[i] &&
                       (count < OV_STUN_UNKNOWN_ATTRIBUTES_MAX);
         i++) {

        const uint16_t type = ov_stun_attribute_get_type(attr[i], 4);

        switch (type) {

        case STUN_USERNAME:
        case STUN_MESSAGE_INTEGRITY:
        case STUN_REALM:
        case STUN_NONCE:
            break;

        default:
            if (type < 0x8000)
                unknown[count++] = type;
        }
    }

    return count;
}

/*----------------------------------------------------------------------------*/

/* Make the request in buffer (of length in) an error response 420, which lists
 * the unknown attributes. @returns its length, 0 on error */
static size_t refuse_unknown(uint8_t *buffer, size_t size, size_t in,
                             uint16_t unknown[], size_t count) {

    uint8_t *next = NULL;

    if (!ov_stun_frame_set_error_response(buffer, in) ||
        !ov_stun_error_code_set_unknown_attribute(buffer + 20, size - 20,
                                                  &next) ||
        !ov_stun_unknown_attributes_encode(next, size - (next - buffer), &next,
                                           unknown, count))
        return 0;

    const size_t out = next - buffer;

    if (!ov_stun_frame_set_length(buffer, size, out - 20) ||
        !ov_stun_add_fingerprint(buffer, size, next, NULL))
        return 0;

    return out + ov_stun_fingerprint_encoding_length();
}

/*----------------------------------------------------------------------------*/

static bool process_stun(int socket, uint8_t events, void *userdata) {

    ov_event_loop *loop = ov_event_loop_cast(userdata);
    ssize_t send = -1;
    const char *error = NULL;

    size_t size = OV_UDP_PAYLOAD_OCTETS;
    ov_socket_data data = {0};

    uint8_t buffer[size];
    memset(buffer, 0, size);

    uint8_t *attr[IMPL_MAX_STUN_ATTRIBUTES] = {0};

    if (!loop || (socket < 0))
        goto error;

    if (!(events & OV_EVENT_IO_IN))
        goto close;

    struct sockaddr_storage sa = {0};
    socklen_t sa_len = sizeof(sa);

    if (debug)
        ov_socket_get_data(socket, &data, NULL);

    ssize_t in =
        recvfrom(socket, buffer, size, 0, (struct sockaddr *)&sa, &sa_len);

    if (in < 0)
        goto done;

    /* A datagram from port 0 is no request of anybody: there is no one
     * to answer at port 0 (and no address of IPv4 or IPv6 neither). */
    if ((sa_len > sizeof(sa)) || (0 == source_port(&sa))) {

        error = "invalid source address";
        goto done;
    }

    // ignore any non stun io
    if (!ov_stun_frame_is_valid(buffer, in)) {

        error = "invalid STUN frame";
        goto done;
    }

    // ignore any non binding
    if (!ov_stun_method_is_binding(buffer, in)) {

        error = "method not binding";
        goto done;
    }

    // only requests supported
    if (!ov_stun_frame_class_is_request(buffer, in)) {

        error = "not a request";
        goto done;
    }

    if (!ov_stun_frame_slice(buffer, in, attr, IMPL_MAX_STUN_ATTRIBUTES)) {

        error = "attributes failed";
        goto done;
    }

    // fingerprint is optinal
    if (!ov_stun_check_fingerprint(buffer, in, attr, IMPL_MAX_STUN_ATTRIBUTES,
                                   false)) {

        error = "fingerprint failed";
        goto done;
    }

    uint16_t unknown[OV_STUN_UNKNOWN_ATTRIBUTES_MAX] = {0};
    const size_t count = get_unknown(attr, IMPL_MAX_STUN_ATTRIBUTES, unknown);

    if (0 < count) {

        error = "unknown attributes";
        const size_t length = refuse_unknown(buffer, size, in, unknown, count);

        if (0 < length)
            send = sendto(socket, buffer, length, 0,
                          (const struct sockaddr *)&sa, sa_len);
        goto done;
    }

    /*
     *  We do use the read buffer to create the response.
     *  This will limit memory operations to the minimum amount.
     *
     *  This means, we need to change the class to response,
     *  and keep the magic_cookie, method and transaction id.
     *
     *  We will copy the xor mapped address as first attribute after
     *  the header, and reset the length attribute within the header.
     *
     *  This is a zero copy implementaion within the read buffer.
     */

    if (!ov_stun_frame_set_success_response(buffer, in)) {

        error = "set success failed";
        goto done;
    }

    if (!ov_stun_xor_mapped_address_encode(buffer + 20, size - 20, buffer, NULL,
                                           &sa)) {

        error = "set XOR mapped address failed";
        goto done;
    }

    size_t out = 20 + ov_stun_xor_mapped_address_encoding_length(&sa);
    OV_ASSERT(out < size);

    if (!ov_stun_frame_set_length(buffer, size, out - 20)) {

        error = "set length failed";
        goto done;
    }

    // add a fingerprint
    if (!ov_stun_add_fingerprint(buffer, size, buffer + out, NULL)) {

        error = "set fingerprint failed";
        goto done;
    }

    out += ov_stun_fingerprint_encoding_length();

    // just to be sure, we nullify the rest of the buffer
    memset(buffer + out, 0, size - out);

    send = sendto(socket, buffer, out, 0, (const struct sockaddr *)&sa, sa_len);

    /*
     *  We do ignore if we actually send the reponse or not,
     *  as the STUN protocol is not reliable anyway.
     */

done:

    data = ov_socket_data_from_sockaddr_storage(&sa);

    if (-1 != send) {

        ov_log_debug("STUN send response to %s:%i", data.host, data.port);

    } else if (debug) {

        ov_log_debug("STUN send failed to %s:%i - error %s", data.host,
                     data.port, error);
    }

    return true;

close:

    loop->callback.unset(loop, socket, NULL);
    close(socket);
    ov_log_error("Closed socket %i\n", socket);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static int open_socket(ov_event_loop *loop, ov_socket_configuration config) {

    int socket = ov_socket_create(config, false, NULL);

    if (-1 == socket) {
        goto done;
    }

    if (!ov_socket_ensure_nonblocking(socket)) {
        close(socket);
        socket = -1;
        goto done;
    }

    if (!loop->callback.set(loop, socket, OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE,
                            loop, process_stun)) {

        close(socket);
        socket = -1;
    }

done:

    // the start fails then, it MUST be told why
    if (-1 == socket) {

        ov_log_error("STUN error open socket %s:%i\n", config.host,
                     config.port);

    } else if (debug) {

        ov_log_info("STUN open socket %s:%i\n", config.host, config.port);
    }

    return socket;
}

/*----------------------------------------------------------------------------*/

static bool open_array_socket(size_t index, ov_value *item, void *data) {
    (void)index;

    ov_value *val = ov_value_cast(item);
    ov_event_loop *loop = ov_event_loop_cast(data);
    if (!item || !loop)
        return false;

    /* Some entry without host was opened at the empty host, which is
     * any address of the host, some entry without port at some port the
     * kernel chose - and some entry which could not be opened was
     * ignored. */

    ov_socket_configuration config = ov_socket_configuration_from_value(
        val, (ov_socket_configuration){.host = "localhost", .type = UDP});

    if ((UDP != config.type) || (0 == config.port)) {
        ov_log_error("STUN socket of the config without UDP port");
        return false;
    }

    return (-1 != open_socket(loop, config));
}

/*----------------------------------------------------------------------------*/

static bool port_from_value(const ov_value *value, uint16_t *port) {

    if (!ov_value_is_number(value) || !port)
        return false;

    double number = ov_value_get_number(value);

    if (!(number >= 1) || !(number <= UINT16_MAX))
        return false;

    // in range now, the conversion is defined
    if (number != (double)(uint16_t)number)
        return false;

    *port = (uint16_t)number;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool start_ports(ov_event_loop *loop, ov_value *jconfig) {

    if (!loop || !jconfig)
        goto error;

    const ov_value *stun = ov_value_object_get(jconfig, OV_KEY_STUN);

    ov_socket_configuration config = ov_socket_configuration_from_value(
        ov_value_object_get(stun, OV_KEY_SOCKET),
        (ov_socket_configuration){
            .host = "localhost", .type = UDP, .port = 3478});

    if (UDP != config.type) {
        ov_log_error("STUN socket type is not UDP");
        goto error;
    }

    if (ov_value_pointer_get(stun, "/range")) {

        uint16_t start = 0;
        uint16_t end = 0;

        /* Some value which was no port (e.g. -1, 70000 or 1e12) was
         * converted to uint64_t (undefined for negative ones), the loop
         * ran up to it, port by port truncated to 16 bit. A port which
         * could not be opened was ignored. */
        if (!port_from_value(ov_value_pointer_get(stun, "/range/start"), &start) ||
            !port_from_value(ov_value_pointer_get(stun, "/range/end"), &end) ||
            (start > end)) {

            ov_log_error("STUN range invalid: start and end MUST be ports "
                         "1 ... 65535, start not above end");
            goto error;
        }

        for (uint32_t i = start; i <= end; i++) {

            config.port = i;

            if (-1 == open_socket(loop, config))
                goto error;
        }

    } else if (-1 == open_socket(loop, config)) {

        goto error;
    }

    ov_value const *array = ov_value_pointer_get(stun, "/" OV_KEY_SOCKETS);

    if (array && !ov_value_array_for_each(array, loop, open_array_socket))
        goto error;

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    ov_value *config = NULL;

    ov_event_loop *loop = NULL;

    const char *path = ov_config_path_from_command_line(argc, argv);

    // -v: the version was all that was asked for
    if (path == VERSION_REQUEST_ONLY)
        return EXIT_SUCCESS;

    if (path == OV_CONFIG_ARGS_INVALID)
        goto error;

    if (!path)
        path = CONFIG_PATH;

    config = ov_config_load(path);
    if (!config)
        goto error;

    if (!ov_config_log_from_value(config))
        goto error;

    if (ov_value_is_true(ov_value_pointer_get(config, "/stun/debug")))
        debug = true;

    uint32_t max_sockets =
        ov_socket_get_max_supported_runtime_sockets(UINT16_MAX);

    /* Initiate the event loop to be used */

    loop = ov_os_event_loop(
        (ov_event_loop_config){.max.sockets = max_sockets, .max.timers = 10});

    if (!loop)
        goto error;

    // SIGINT / SIGTERM stop the loop, the sockets are closed
    if (!ov_event_loop_setup_signals(loop))
        goto error;

    if (!start_ports(loop, config))
        goto error;

    /*  Run event loop */
    loop->run(loop, OV_RUN_MAX);

    ov_value_free(config);
    ov_event_loop_free(loop);
    return EXIT_SUCCESS;

error:
    ov_value_free(config);
    ov_event_loop_free(loop);
    return EXIT_FAILURE;
}

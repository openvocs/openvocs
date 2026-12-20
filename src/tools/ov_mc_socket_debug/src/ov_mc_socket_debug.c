/***
        ------------------------------------------------------------------------

        Copyright (c) 2025 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mc_socket_debug.c
        @author         Markus Töpfer

        @date           2025-01-24


        ------------------------------------------------------------------------
*/

#include <ov_base/ov_convert.h>
#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_mc_socket.h>
#include <ov_rtp/ov_rtp_frame.h>
#include <ov_base/ov_string.h>

#include <ov_net/ov_event_loop.h>
#include <ov_os/ov_os_event_loop.h>

#include <getopt.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void print_usage(void) {

    fprintf(stdout, "\n");
    fprintf(stdout, "Debug a multicast socket and print RTP Frame data.\n");
    fprintf(stdout, "\n");
    fprintf(stdout, "USAGE              [OPTIONS]\n");
    fprintf(stdout, "\n");
    fprintf(stdout, "               -i,     --ip        multicast ip to use\n");
    fprintf(stdout, "               -p,     --port      port to use\n");
    fprintf(stdout, "               -h,     --help      print this help\n");
    fprintf(stdout, "\n");

    return;
}

/*----------------------------------------------------------------------------*/

/* read_user_input */
typedef enum { INPUT_OK = 0, INPUT_HELP, INPUT_INVALID } input;

static input read_user_input(int argc, char *argv[], uint16_t *port,
                             char **host) {

    int c = 0;
    int option_index = 0;

    while (1) {

        static struct option long_options[] = {

            /* These options don’t set a flag.
               We distinguish them by their indices. */
            {"ip", required_argument, 0, 'i'},
            {"port", required_argument, 0, 'p'},
            {"help", no_argument, 0, 'h'},
            {0, 0, 0, 0}};

        /* getopt_long stores the option index here. */

        c = getopt_long(argc, argv, "i:p:h", long_options, &option_index);

        /* Detect the end of the options. */
        if (c == -1)
            break;

        switch (c) {

        case 'h':
            print_usage();
            return INPUT_HELP;

        case 'p':

            // some port which was no number was ignored
            if (!ov_convert_string_to_uint16(optarg, strlen(optarg), port) ||
                (0 == *port)) {
                fprintf(stderr, "invalid port %s\n", optarg);
                goto error;
            }
            break;

        case 'i':

            /* Some host which did not fit was copied without terminator */
            if (strlen(optarg) >= OV_HOST_NAME_MAX) {
                fprintf(stderr, "host name too long\n");
                goto error;
            }

            // given twice: the first one was leaked
            *host = ov_data_pointer_free(*host);
            *host = ov_string_dup(optarg);
            break;

        default:
            goto error;
        }
    }

    if (optind < argc) {
        fprintf(stderr, "unexpected argument %s\n", argv[optind]);
        goto error;
    }

    return INPUT_OK;
error:
    print_usage();
    return INPUT_INVALID;
}

/*----------------------------------------------------------------------------*/

static bool cb_socket_io(int socket, uint8_t events, void *userdata) {

    ov_event_loop *loop = ov_event_loop_cast(userdata);

    if ((events & OV_EVENT_IO_ERR) || (events & OV_EVENT_IO_CLOSE)) {

        /* The tool ran on without its socket */
        ov_log_error("Socket closed.");
        goto error;
    }

    uint8_t buffer[OV_UDP_PAYLOAD_OCTETS] = {0};
    ov_socket_data in = {0};

    /* 0: the address of the sender was never set, each frame was logged
     * as one of 0.0.0.0:0 (or some garbage). */
    socklen_t in_len = sizeof(in.sa);

    ssize_t bytes = recvfrom(socket, buffer, OV_UDP_PAYLOAD_OCTETS, 0,
                             (struct sockaddr *)&in.sa, &in_len);

    // an empty datagram (0) is no close of a UDP socket
    if (bytes <= 0)
        goto done;

    in = ov_socket_data_from_sockaddr_storage(&in.sa);

    ov_rtp_frame *frame = ov_rtp_frame_decode(buffer, bytes);
    if (!frame)
        goto done;

    ov_log_debug("IO from SSRC %" PRIu32 ", seq %i bytes %zu from %s:%i",
                 (uint32_t)frame->expanded.ssrc,
                 (int)frame->expanded.sequence_number,
                 (size_t)frame->expanded.payload.length, in.host, in.port);

    frame = ov_rtp_frame_free(frame);

done:
    return true;
error:
    ov_event_loop_unset(loop, socket, NULL);
    close(socket);
    ov_event_loop_stop(loop);
    return false;
}

/*----------------------------------------------------------------------------*/

int main(int argc, char *argv[]) {

    int retval = EXIT_FAILURE;

    ov_event_loop *loop = NULL;

    uint16_t port = 0;
    char *host = NULL;
    int socket = -1;

    switch (read_user_input(argc, argv, &port, &host)) {

    case INPUT_OK:
        break;

    case INPUT_HELP:
        retval = EXIT_SUCCESS;
        goto error;

    default:
        goto error;
    }

    if (!host || !port) {
        fprintf(stderr, "missing option: -i and -p are required\n");
        print_usage();
        goto error;
    }

    ov_log_debug("starting Multicast reading on %s:%i", host, port);

    ov_event_loop_config loop_config = (ov_event_loop_config){
        .max.sockets = ov_socket_get_max_supported_runtime_sockets(0),
        .max.timers = ov_socket_get_max_supported_runtime_sockets(0)};

    loop = ov_os_event_loop(loop_config);

    if (!loop) {
        ov_log_error("Failed to create eventloop");
        goto error;
    }

    if (!ov_event_loop_setup_signals(loop))
        goto error;

    ov_socket_configuration socket_config =
        (ov_socket_configuration){.port = port, .type = UDP, .host = {0}};

    strncpy(socket_config.host, host, OV_HOST_NAME_MAX - 1);

    socket = ov_mc_socket(socket_config);
    if (-1 == socket) {
        ov_log_error("Failed to open socket.");
        goto error;
    }

    if (!ov_socket_ensure_nonblocking(socket)) {
        ov_log_error("Failed to set socket nonblocking.");
        goto error;
    }

    if (!ov_event_loop_set(loop, socket,
                           OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
                           loop, cb_socket_io)) {

        ov_log_error("Failed to set IO callback.");
        goto error;
    }

    // owned by the loop
    socket = -1;

    /*  Run event loop */
    loop->run(loop, OV_RUN_MAX);

    retval = EXIT_SUCCESS;
error:
    if (-1 != socket)
        close(socket);

    // the socket (still set) is closed with the loop
    loop = ov_event_loop_free(loop);
    host = ov_data_pointer_free(host);
    return retval;
}

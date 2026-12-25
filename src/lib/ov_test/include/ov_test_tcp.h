/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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

        @author         Michael J. Beer

        ------------------------------------------------------------------------
*/
#ifndef OV_TEST_TCP_H
#define OV_TEST_TCP_H
/*----------------------------------------------------------------------------*/

#include <inttypes.h>
#include <stdbool.h>
#include <sys/types.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/**
 * A port which was free a moment ago on all IPv4 addresses (bound to
 * INADDR_ANY for TCP and UDP, then closed): it may be bound to any of them,
 * INADDR_ANY included. If the host has IPv6, the port was free on all IPv6
 * addresses as well (in6addr_any, TCP and UDP).
 *
 * NOTE Racy: somebody else may bind it before the caller does. Prefer
 * ov_test_bind_random_port, which hands out the bound socket itself.
 */
int ov_test_get_random_port(void);

/**
 * A socket of type (SOCK_STREAM: listening, SOCK_DGRAM) bound to a port
 * of the IPv4 loopback (127.0.0.1) chosen by the system (port 0): no other
 * process can take the port between choosing and binding it, and nothing
 * outside the host can reach it.
 *
 * @param type  SOCK_STREAM or SOCK_DGRAM
 * @param port  (optional) the port bound
 * @return the socket (close-on-exec), -1 on error
 */
int ov_test_bind_random_port(int type, int *port);

/**
 * Disable Nagl's algorithm on fd - only for fds referring to TCP sockets
 */
int ov_test_tcp_disable_nagls_alg(int fd);

/**
 * Read an integer from an fd.
 * Checks for errors, EOF etc.
 * @return Number of read octets. 0 indicates EOF (TCP connection closed at
 * least partially) - the fd stays open, an int read in part is lost.
 */
int ov_test_tcp_read_int(int fd, int *target);

/*----------------------------------------------------------------------------*/

/**
 * Sends all of `msg`.
 */
bool ov_test_tcp_send(int fd, char *msg);

/*----------------------------------------------------------------------------*/

/**
 * Returns true if `msg` can be read from `fd` - within 100 seconds, before
 * the peer closes the connection.
 */
bool ov_test_tcp_received(int fd, char const *msg);

/*----------------------------------------------------------------------------*/

typedef struct {
    void (*serve_client_callback)(int fd, void *userdata);
    void *userdata;

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_test_tcp_server_config;

/*----------------------------------------------------------------------------*/

/**
 * Callback for incoming connections.
 * Sends back everything it receives.
 * If it receives "quit" or the client closes, it terminates the connection.
 */
void ov_test_tcp_server_loopback(int fd, void *userdata);

/*----------------------------------------------------------------------------*/

/**
 * Spawn a new process that binds to an arbitrary TCP port and listens for
 * incoming connections.
 * Works on each connection sequentially.
 * If connection accepted, calls `serve_client_callback`.
 * By default, if serve_client_callback not given, just reads from new conn.
 * until no more data, then terminates.
 *
 * If you want a reflecting server, just give
 *
 * .serve_client_callback = ov_test_tcp_server_loopback
 *
 * in the config.
 *
 * @return false if no socket could be bound or the process not be spawned
 */
bool ov_test_tcp_server(pid_t *server_pid, int *server_port,
                        ov_test_tcp_server_config cfg);

/*----------------------------------------------------------------------------*/

/**
 * Terminates the child process `pid` (SIGTERM, SIGKILL after 2 seconds)
 * and reaps it. The log file of a server started with ov_test_tcp_server
 * (/tmp/test_tcp-<pid>.log) is removed; for any other process no file is
 * touched.
 * @return false for pid <= 0 - which would signal more than one process -
 * and for a process which is not a child of the caller (not signalled).
 */
bool ov_test_tcp_stop_process(pid_t pid);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif

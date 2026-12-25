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
        @file           ov_mc_sender.c
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "../include/ov_mc_sender.h"
#include "../include/ov_mc_socket.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <string.h>
#include <unistd.h>

#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_time.h>

#define OPEN_USEC (1000 * 1000ULL)
#define LOG_USEC (10 * 1000 * 1000ULL)

/* Full once in a while is not full all the time */
#define FULL_USEC (500 * 1000ULL)

/*----------------------------------------------------------------------------*/

/* Is something due again, which was done at last (0: never)? The clock may be
 * set back. */
static bool is_due(uint64_t last, uint64_t interval, uint64_t now) {

    return (0 == last) || (now < last) || (now - last >= interval);
}

/*----------------------------------------------------------------------------*/

bool ov_mc_sender_address(sa_family_t family, const ov_socket_configuration *to,
                          struct sockaddr_storage *address, socklen_t *length) {

    if (!to || !address || !length)
        return false;

    struct in_addr group = {0};

    if ((1 == inet_pton(AF_INET, to->host, &group)) &&
        IN_MULTICAST(ntohl(group.s_addr)))
        family = AF_INET;

    *length = (AF_INET6 == family) ? (socklen_t)sizeof(struct sockaddr_in6)
                                   : (socklen_t)sizeof(struct sockaddr_in);

    return ov_socket_fill_sockaddr_storage(address, family, to->host, to->port);
}

/*----------------------------------------------------------------------------*/

static bool is_ipv4_group(const struct sockaddr_storage *address) {

    return (AF_INET == address->ss_family) &&
           IN_MULTICAST(
               ntohl(((const struct sockaddr_in *)address)->sin_addr.s_addr));
}

/*----------------------------------------------------------------------------*/

void ov_mc_sender_close(ov_mc_sender *self) {

    if (!self || !self->open)
        return;

    close(self->fd);
    self->open = false;
    self->opened_usec = 0; // used again: opened with the next one sent
}

/*----------------------------------------------------------------------------*/

/* From the port of the one before, or any if it is in use meanwhile */
static void take_port(ov_mc_sender *self) {

    struct sockaddr_in address = {.sin_family = AF_INET,
                                  .sin_port = htons(self->port)};
    socklen_t length = sizeof(address);

    // (port 0: the one it had got with the first datagram)
    if (0 != bind(self->fd, (const struct sockaddr *)&address,
                  sizeof(address))) {
        address.sin_port = 0;
        if (0 != bind(self->fd, (const struct sockaddr *)&address,
                      sizeof(address))) {
            const int error = errno;
            char text[128] = {0};
            ov_log_debug("multicast sender: bind failed, errno %i: %s", error,
                         ov_arch_strerror(error, text, sizeof(text)));
            // (sendto() does it)
        }
    }

    self->port =
        (0 == getsockname(self->fd, (struct sockaddr *)&address, &length))
            ? ntohs(address.sin_port)
            : 0;
}

/*----------------------------------------------------------------------------*/

/* False: not opened, it was tried just now or there is no such interface */
static bool open_again(ov_mc_sender *self, const ov_socket_data *local) {

    const uint64_t now = ov_time_get_current_time_usecs();

    if (!is_due(self->opened_usec, OPEN_USEC, now))
        return false;

    ov_mc_sender_close(self);

    const struct sockaddr_in *in = (const struct sockaddr_in *)&local->sa;
    char interface[INET_ADDRSTRLEN] = {0};

    const bool is_network =
        (AF_INET == local->sa.ss_family) &&
        (htonl(INADDR_ANY) != in->sin_addr.s_addr) &&
        (127 != (ntohl(in->sin_addr.s_addr) >> 24)) &&
        inet_ntop(AF_INET, &in->sin_addr, interface, sizeof(interface));

    self->opened_usec = now;
    self->full_usec = 0;
    self->fd = ov_mc_socket_sender_any(is_network ? interface : NULL);
    self->open = (-1 != self->fd);
    self->error = self->open ? 0 : errno;

    if (self->open)
        take_port(self);

    return self->open;
}

/*----------------------------------------------------------------------------*/

/* No room in a buffer: the datagram is lost, the socket is fine. It is not if
 * this does not end: a buffer is sent within a second. */
static bool is_full(ov_mc_sender *self, int error) {

    if ((EAGAIN != error) && (EWOULDBLOCK != error) && (ENOBUFS != error))
        return false;

    const uint64_t now = ov_time_get_current_time_usecs();

    if ((0 == self->full_usec) || is_due(self->last_usec, FULL_USEC, now))
        self->full_usec = now;

    self->last_usec = now;

    return !is_due(self->full_usec, OPEN_USEC, now);
}

/*----------------------------------------------------------------------------*/

bool ov_mc_sender_send(ov_mc_sender *self, int socket,
                       const ov_socket_data *local,
                       const struct sockaddr_storage *address, socklen_t length,
                       const uint8_t *data, size_t size) {

    if (!self || !local || !address || !data) {
        errno = EINVAL;
        return false;
    }

    const struct sockaddr *to = (const struct sockaddr *)address;

    if (!is_ipv4_group(address))
        return (ssize_t)size == sendto(socket, data, size, 0, to, length);

    if (self->open) {

        if ((ssize_t)size == sendto(self->fd, data, size, 0, to, length)) {
            self->full_usec = 0;
            return true;
        }

        const int error = errno;

        if (is_full(self, error) || !open_again(self, local)) {

            // why it was not sent, unless it is not open any more
            errno = (self->open || (0 == self->error)) ? error : self->error;
            return false;
        }

    } else if (!open_again(self, local)) {

        errno = self->error;
        return false;
    }

    return (ssize_t)size == sendto(self->fd, data, size, 0, to, length);
}

/*----------------------------------------------------------------------------*/

bool ov_mc_sender_log_due(ov_mc_sender_log *self, uint64_t *failed) {

    if (!self || !failed)
        return false;

    const uint64_t now = ov_time_get_current_time_usecs();

    self->failed++;

    if (!is_due(self->logged_usec, LOG_USEC, now))
        return false;

    *failed = self->failed;
    self->failed = 0;
    self->logged_usec = now;
    return true;
}

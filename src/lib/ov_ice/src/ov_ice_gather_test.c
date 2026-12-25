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
        @file           ov_ice_gather_test.c
        @author         Markus

        @date           2026-12-10

        Tests of the candidate gathering of ov_ice (ov_ice_gather.c):
        interface filter, port range, host candidates and the requests
        to STUN and TURN servers.

        ------------------------------------------------------------------------
*/
#include "ov_ice_gather.c"
#include <ov_test/testrun.h>

#include "../include/ov_ice.h"
#include "../include/ov_stun_attributes_rfc5389.h"
#include "../include/ov_stun_binding.h"
#include "../include/ov_stun_frame.h"
#include "../include/ov_turn_allocate.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <ov_sdp/ov_sdp.h>

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* declared by string.h with _GNU_SOURCE only, which the build does not set */
void *memmem(const void *haystack, size_t haystack_length, const void *needle,
             size_t needle_length);
#endif

/* An address of the documentation (RFC 5737) no interface of this host has,
 * NULL if there is none (or any address may be bound, ip_nonlocal_bind) */
static const char *foreign_address(void) {

    static const char *addresses[] = {"192.0.2.1", "198.51.100.1",
                                      "203.0.113.1"};

    for (size_t i = 0; i < sizeof(addresses) / sizeof(addresses[0]); i++) {

        struct sockaddr_in sa = {.sin_family = AF_INET};
        if (1 != inet_pton(AF_INET, addresses[i], &sa.sin_addr))
            continue;

        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0)
            return NULL;

        bool local = (0 == bind(fd, (struct sockaddr *)&sa, sizeof(sa)));
        close(fd);

        if (!local)
            return addresses[i];
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static const char *OFFER = "v=0\r\n"
                           "o=- 1 1 IN IP4 0.0.0.0\r\n"
                           "s=-\r\n"
                           "t=0 0\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n"
                           "m=audio 9 UDP/TLS/RTP/SAVPF 100\r\n"
                           "a=rtpmap:100 opus/48000/2\r\n";

/*----------------------------------------------------------------------------*/

struct fixture {

    ov_event_loop *loop;
    ov_ice *ice;
    ov_ice_session *session;
};

/*----------------------------------------------------------------------------*/

static bool fixture_init(struct fixture *f, const char *interface) {

    /* An ICE core, with one interface if there is one given. No session:
     * the streams of a session gather when they are created. */

    memset(f, 0, sizeof(*f));

    f->loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_ice_config config = {.loop = f->loop};
    strcpy(config.dtls.cert, OV_TEST_CERT);
    strcpy(config.dtls.key, OV_TEST_CERT_KEY);

    f->ice = ov_ice_create(&config);

    if (!f->ice)
        return false;

    if (interface && !ov_ice_add_interface(f->ice, interface))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool fixture_session(struct fixture *f) {

    /* A session of two streams */

    ov_sdp_session *sdp = ov_sdp_parse(OFFER, strlen(OFFER));
    // of the test, not of the core
    f->session = ov_ice_session_create_offer(f->ice, sdp);
    ov_sdp_session_free(sdp);

    return (f->session && f->session->streams &&
            (2 == ov_node_count(f->session->streams)));
}

/*----------------------------------------------------------------------------*/

static bool fixture_clear(struct fixture *f) {

    f->session = ov_ice_session_free(f->session);
    f->ice = ov_ice_free(f->ice);
    f->loop = ov_event_loop_free(f->loop);
    return (NULL == f->ice) && (NULL == f->loop);
}

/*----------------------------------------------------------------------------*/

static int test_socket(int type, uint16_t *port) {

    /* Bound to some port of the loopback interface */

    int fd = socket(AF_INET, type, 0);
    struct sockaddr_in sa = {.sin_family = AF_INET};
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(fd, (struct sockaddr *)&sa, sizeof(sa));
    socklen_t len = sizeof(sa);
    getsockname(fd, (struct sockaddr *)&sa, &len);
    *port = ntohs(sa.sin_port);
    struct timeval tv = {.tv_usec = 300 * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd;
}

/*----------------------------------------------------------------------------*/

static uint16_t socket_port(int fd) {

    struct sockaddr_in sa = {0};
    socklen_t len = sizeof(sa);

    if (0 != getsockname(fd, (struct sockaddr *)&sa, &len))
        return 0;

    return ntohs(sa.sin_port);
}

/*----------------------------------------------------------------------------*/

static ssize_t receive(int fd, uint8_t *buffer, size_t size, int flags,
                       uint16_t *port) {

    struct sockaddr_in from = {0};
    socklen_t len = sizeof(from);

    ssize_t n =
        recvfrom(fd, buffer, size, flags, (struct sockaddr *)&from, &len);

    if (port)
        *port = ntohs(from.sin_port);

    return n;
}

/*----------------------------------------------------------------------------*/

static ov_ice_candidate *candidate_of_type(ov_ice_base *base,
                                           ov_ice_candidate_type type) {

    size_t items = ov_list_count(base->candidates);

    for (size_t i = 1; i <= items; i++) {

        ov_ice_candidate *c = ov_list_get(base->candidates, i);
        if (c && (type == c->type))
            return c;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool permit_ipv4(const char *addr) {

    struct sockaddr_in sa = {.sin_family = AF_INET};

    if (1 != inet_pton(AF_INET, addr, &sa.sin_addr))
        return false;

    return interface_permit_ipv4(&sa);
}

/*----------------------------------------------------------------------------*/

static bool permit_ipv6(const char *addr) {

    struct sockaddr_in6 sa = {.sin6_family = AF_INET6};

    if (1 != inet_pton(AF_INET6, addr, &sa.sin6_addr))
        return false;

    return interface_permit_ipv6(&sa);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_interface_permit_ipv4(void) {

    // loopback, the whole 127.0.0.0/8
    testrun(!permit_ipv4("127.0.0.1"));
    testrun(!permit_ipv4("127.1.2.3"));
    testrun(!permit_ipv4("127.255.255.254"));

    testrun(permit_ipv4("10.0.0.1"));
    testrun(permit_ipv4("172.16.0.1"));
    testrun(permit_ipv4("192.168.1.1"));
    testrun(permit_ipv4("8.8.8.8"));

    // "127" is the start of the address, not of its string only
    testrun(permit_ipv4("12.7.0.1"));
    testrun(permit_ipv4("1.127.0.1"));
    testrun(permit_ipv4("128.0.0.1"));
    testrun(permit_ipv4("126.255.255.255"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_interface_permit_ipv6(void) {

    // unspecified and loopback
    testrun(!permit_ipv6("::"));
    testrun(!permit_ipv6("::1"));

    // multicast ff00::/8
    testrun(!permit_ipv6("ff02::1"));
    testrun(!permit_ipv6("ff05::2"));
    testrun(!permit_ipv6("ff00::"));

    // link local fe80::/10
    testrun(!permit_ipv6("fe80::1"));
    testrun(!permit_ipv6("fe80::1234:5678:9abc:def0"));
    testrun(!permit_ipv6("febf::1"));

    // site local fec0::/10
    testrun(!permit_ipv6("fec0::1"));
    testrun(!permit_ipv6("feff::1"));

    // IPv4 mapped and IPv4 compatible
    testrun(!permit_ipv6("::ffff:192.168.1.1"));
    testrun(!permit_ipv6("::ffff:8.8.8.8"));
    testrun(!permit_ipv6("::192.168.1.1"));

    // global unicast and unique local
    testrun(permit_ipv6("2001:db8::1"));
    testrun(permit_ipv6("2a00:1450:4001:81b::200e"));
    testrun(permit_ipv6("fd00::1"));
    testrun(permit_ipv6("fc00::1"));
    testrun(permit_ipv6("64:ff9b::808:808"));

    // fe00::/9 without the link and site local prefixes
    testrun(permit_ipv6("fe00::1"));
    testrun(permit_ipv6("fe7f::1"));

    // some global address which ends like the loopback address
    testrun(permit_ipv6("2001:db8::"));
    testrun(permit_ipv6("1::1"));

    /* 80 bit of zero, and neither IPv4 compatible nor IPv4 mapped: the
     * 16 bit behind them are neither 0 nor ffff */

    testrun(permit_ipv6("::1:0:0:1"));
    testrun(permit_ipv6("::ff00:0:1"));
    testrun(permit_ipv6("::ff:102:304"));
    testrun(permit_ipv6("::fffe:102:304"));
    testrun(!permit_ipv6("::ffff:0:0"));
    testrun(!permit_ipv6("::102:304"));
    testrun(!permit_ipv6("::2"));

    // the last of the first 80 bit is set
    testrun(permit_ipv6("0:0:0:0:1::1"));
    testrun(permit_ipv6("0:0:0:0:1:ffff:102:304"));

    // multicast is the first byte only
    testrun(permit_ipv6("feff:ff00::1") == false);
    testrun(permit_ipv6("fd00:ff00::1"));
    testrun(permit_ipv6("1ff::1"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_socket_create_range(void) {

    struct fixture f;
    testrun(fixture_init(&f, "127.0.0.1"));

    ov_socket_configuration config = {.type = UDP};
    strcpy(config.host, "127.0.0.1");

    testrun(-1 == socket_create_range(NULL, config));

    /* No range: whatever port the system has */

    testrun(0 == f.ice->ports.min);
    testrun(0 == f.ice->ports.max);

    int fd = socket_create_range(f.ice, config);
    testrun(-1 < fd);
    testrun(0 != socket_port(fd));

    ov_socket_data data = {0};
    testrun(ov_socket_get_data(fd, &data, NULL));
    testrun(0 == strcmp("127.0.0.1", data.host));
    testrun(AF_INET == data.sa.ss_family);
    close(fd);

    /* A port given with the configuration is not used: with it in use the
     * socket is created at some other one */

    uint16_t used = 0;
    int occupied = test_socket(SOCK_DGRAM, &used);
    testrun(-1 < occupied);
    testrun(0 != used);

    config.port = used;
    fd = socket_create_range(f.ice, config);
    testrun(-1 < fd);
    testrun(0 != socket_port(fd));
    testrun(used != socket_port(fd));
    close(fd);

    /* A range with all of its ports in use: no socket */

    testrun(ov_ice_set_port_range(f.ice, used, used));
    testrun(-1 == socket_create_range(f.ice, config));

    // a range which is none is refused, the one set before is kept
    if (used > 10) {
        testrun(!ov_ice_set_port_range(f.ice, used, used - 10));
        testrun(used == f.ice->ports.min);
        testrun(used == f.ice->ports.max);
        testrun(-1 == socket_create_range(f.ice, config));
    }

    testrun(!ov_ice_set_port_range(f.ice, used, (uint32_t)UINT16_MAX + 1));
    testrun(used == f.ice->ports.max);

    /* The first port of the range which is free is used. (Checked if the
     * port next to the one in use is free.) */

    if (used < UINT16_MAX - 1) {

        struct sockaddr_in sa = {.sin_family = AF_INET,
                                 .sin_port = htons(used + 1)};
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        int probe = socket(AF_INET, SOCK_DGRAM, 0);
        testrun(-1 < probe);
        int r = bind(probe, (struct sockaddr *)&sa, sizeof(sa));
        close(probe);

        if (0 == r) {

            // the max of the range is part of it
            testrun(ov_ice_set_port_range(f.ice, used, used + 1));
            fd = socket_create_range(f.ice, config);
            testrun(-1 < fd);
            testrun(used + 1 == socket_port(fd));

            // now each port of the range is in use
            testrun(-1 == socket_create_range(f.ice, config));
            close(fd);
        }
    }

    /* The port of the range once it is free */

    close(occupied);

    testrun(ov_ice_set_port_range(f.ice, used, used + 1));
    fd = socket_create_range(f.ice, config);
    testrun(-1 < fd);
    testrun(used == socket_port(fd));

    // not the socket of a client, and with nothing registered for it
    testrun(ov_socket_get_data(fd, &data, NULL));
    testrun(used == data.port);

    /* The search starts behind the port taken last: the next socket gets
     * the other port, though the first one is free again */

    testrun((uint32_t)used + 1 == f.ice->ports.next);
    close(fd);

    int second = socket_create_range(f.ice, config);

    if (-1 < second) {

        // (the port next to it may be in use by some other process)
        testrun(used + 1 == socket_port(second));
        testrun((uint32_t)used == f.ice->ports.next);

        // wrapped around to min
        int third = socket_create_range(f.ice, config);
        testrun(-1 < third);
        testrun(used == socket_port(third));
        testrun((uint32_t)used + 1 == f.ice->ports.next);
        close(third);
        close(second);
    }

    /* An interface which is none: no socket, range or not */

    const char *foreign = foreign_address();
    if (!foreign) {
        testrun(fixture_clear(&f));
        return testrun_log_skipped("any address can be bound on this host");
    }

    strcpy(config.host, foreign);
    testrun(-1 == socket_create_range(f.ice, config));
    testrun(ov_ice_set_port_range(f.ice, 0, 0));
    testrun(-1 == socket_create_range(f.ice, config));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_gather_interface(void) {

    struct fixture f;
    testrun(fixture_init(&f, "127.0.0.1"));
    testrun(fixture_session(&f));

    ov_ice_stream *stream = f.session->streams;
    testrun(1 == ov_node_count(stream->bases));

    struct container container = {.core = f.ice, .stream = stream};

    // nothing to gather at, the walk over the interfaces goes on
    testrun(gather_interface(NULL, NULL, &container));
    testrun(1 == ov_node_count(stream->bases));

    /* A base with its socket at the interface */

    testrun(gather_interface("127.0.0.1", NULL, &container));
    testrun(2 == ov_node_count(stream->bases));

    ov_ice_base *base = ov_node_get(stream->bases, 2);
    testrun(ov_ice_base_cast(base));
    testrun(base->stream == stream);
    testrun(0 == strcmp("127.0.0.1", base->local.data.host));
    testrun(0 != base->local.data.port);
    testrun(base->local.data.port == socket_port(base->socket));

    /* An interface without socket: no base, and the walk goes on */

    const char *foreign = foreign_address();
    if (!foreign) {
        testrun(fixture_clear(&f));
        return testrun_log_skipped("any address can be bound on this host");
    }

    testrun(gather_interface(foreign, NULL, &container));
    testrun(2 == ov_node_count(stream->bases));
    testrun(2 == ov_node_count(stream->candidates.local));

    // the other stream is not touched
    ov_ice_stream *second = ov_node_next(stream);
    testrun(1 == ov_node_count(second->bases));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_gather_candidates(void) {

    struct fixture f;
    testrun(fixture_init(&f, "127.0.0.1"));
    testrun(fixture_session(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    testrun(!ov_ice_gather_candidates(NULL, NULL));
    testrun(!ov_ice_gather_candidates(f.ice, NULL));
    testrun(!ov_ice_gather_candidates(NULL, stream));

    /* The streams gathered when they were created: a base at the interface
     * each, with a host candidate */

    for (ov_ice_stream *s = stream; s; s = ov_node_next(s)) {

        testrun(1 == ov_node_count(s->bases));
        testrun(1 == ov_node_count(s->candidates.local));
        testrun(NULL == s->candidates.remote);

        ov_ice_base *base = s->bases;
        testrun(-1 < base->socket);
        testrun(0 == strcmp("127.0.0.1", base->local.data.host));
        testrun(base->local.data.port == socket_port(base->socket));

        ov_ice_candidate *host = s->candidates.local;
        testrun(host == ov_list_get(base->candidates, 1));
        testrun(1 == ov_list_count(base->candidates));
        testrun(OV_ICE_HOST == host->type);
        testrun(UDP == host->transport);
        testrun(1 == host->component_id);
        testrun(host->base == base);
        testrun(host->stream == s);
        testrun(0 == strcmp("127.0.0.1", host->addr));
        testrun(base->local.data.port == host->port);
        testrun(OV_ICE_GATHERING_SUCCESS == host->gathering);
        testrun(0 != host->priority);
        testrun(0 != host->foundation[0]);
    }

    // sockets of their own
    testrun(stream->bases->socket != second->bases->socket);
    testrun(stream->bases->local.data.port != second->bases->local.data.port);

    // no server, nothing is asked
    testrun(NULL == f.ice->transaction_list);

    /* Again: another base and another host candidate, for this stream */

    testrun(ov_ice_gather_candidates(f.ice, stream));
    testrun(2 == ov_node_count(stream->bases));
    testrun(2 == ov_node_count(stream->candidates.local));
    testrun(1 == ov_node_count(second->bases));
    testrun(1 == ov_node_count(second->candidates.local));

    ov_ice_base *first = ov_node_get(stream->bases, 1);
    ov_ice_base *added = ov_node_get(stream->bases, 2);
    testrun(first->local.data.port != added->local.data.port);
    testrun(1 == ov_list_count(added->candidates));

    ov_ice_candidate *host = ov_list_get(added->candidates, 1);
    testrun(OV_ICE_HOST == host->type);
    testrun(added->local.data.port == host->port);
    testrun(host == ov_node_get(stream->candidates.local, 2));

    // host candidates at the same address share their foundation
    testrun(0 == memcmp(host->foundation, stream->candidates.local->foundation,
                        sizeof(host->foundation)));

    /* The socket of a base is read by the loop */

    uint16_t port = 0;
    int peer = test_socket(SOCK_DGRAM, &port);

    struct sockaddr_in to = {.sin_family = AF_INET,
                             .sin_port = htons(added->local.data.port)};
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    testrun(4 ==
            sendto(peer, "junk", 4, 0, (struct sockaddr *)&to, sizeof(to)));
    f.loop->run(f.loop, 20 * 1000);

    uint8_t in[32] = {0};
    testrun(-1 == recv(added->socket, in, sizeof(in), MSG_DONTWAIT));
    close(peer);

    /* One base for each interface there is a socket for */

    const char *foreign = foreign_address();
    if (!foreign) {
        testrun(fixture_clear(&f));
        return testrun_log_skipped("any address can be bound on this host");
    }

    testrun(ov_ice_add_interface(f.ice, foreign));
    testrun(2 == ov_ice_get_interfaces(f.ice));

    testrun(ov_ice_gather_candidates(f.ice, stream));
    testrun(3 == ov_node_count(stream->bases));
    testrun(3 == ov_node_count(stream->candidates.local));

    ov_ice_base *last = ov_node_get(stream->bases, 3);
    testrun(0 == strcmp("127.0.0.1", last->local.data.host));

    testrun(fixture_clear(&f));

    /* No interface and no autodiscovery: nothing is gathered */

    testrun(fixture_init(&f, NULL));
    testrun(!f.ice->autodiscovery);
    testrun(0 == ov_ice_get_interfaces(f.ice));
    /* ... and nothing was asked for: no failure */

    testrun(fixture_session(&f));

    stream = f.session->streams;
    testrun(NULL == stream->bases);
    testrun(NULL == stream->candidates.local);

    testrun(ov_ice_gather_candidates(f.ice, stream));
    testrun(NULL == stream->bases);
    testrun(NULL == stream->candidates.local);

    testrun(fixture_clear(&f));

    /* An interface without socket only: no base. Gathering failed, and
     * so there is no session without any candidate */

    testrun(fixture_init(&f, foreign));
    testrun(1 == ov_ice_get_interfaces(f.ice));

    testrun(!fixture_session(&f));
    testrun(NULL == f.session);

    /* A stream which has a base already keeps it: gathering which adds
     * nothing is no failure (see the test of the port range) */

    testrun(NULL == f.ice->transaction_list);
    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_gather_candidates_port_range(void) {

    struct fixture f;
    testrun(fixture_init(&f, "127.0.0.1"));
    testrun(fixture_session(&f));

    ov_ice_stream *stream = f.session->streams;
    testrun(1 == ov_node_count(stream->bases));

    /* A range of one port, which is free once the socket which found it
     * is closed */

    uint16_t port = 0;
    int fd = test_socket(SOCK_DGRAM, &port);
    testrun(-1 < fd);
    close(fd);

    testrun(!ov_ice_set_port_range(NULL, port, port));
    testrun(ov_ice_set_port_range(f.ice, port, port));
    testrun(port == f.ice->ports.min);
    testrun(port == f.ice->ports.max);

    testrun(ov_ice_gather_candidates(f.ice, stream));
    testrun(2 == ov_node_count(stream->bases));

    ov_ice_base *base = ov_node_get(stream->bases, 2);
    testrun(port == base->local.data.port);
    testrun(port == socket_port(base->socket));

    ov_ice_candidate *host = ov_list_get(base->candidates, 1);
    testrun(host);
    testrun(OV_ICE_HOST == host->type);
    testrun(port == host->port);
    testrun(OV_ICE_GATHERING_SUCCESS == host->gathering);

    /* The range is used up: no further base, the ones there are stay,
     * and with them gathering is no failure */

    testrun(ov_ice_gather_candidates(f.ice, stream));
    testrun(2 == ov_node_count(stream->bases));
    testrun(2 == ov_node_count(stream->candidates.local));

    ov_ice_stream *second = ov_node_next(stream);
    ov_ice_gather_candidates(f.ice, second);
    testrun(1 == ov_node_count(second->bases));

    /* The port is free again with its base */

    testrun(NULL == ov_ice_base_free(base));
    testrun(1 == ov_node_count(stream->bases));

    testrun(ov_ice_gather_candidates(f.ice, second));
    testrun(2 == ov_node_count(second->bases));
    base = ov_node_get(second->bases, 2);
    testrun(port == base->local.data.port);

    /* Without range again */

    testrun(ov_ice_set_port_range(f.ice, 0, 0));
    testrun(ov_ice_gather_candidates(f.ice, stream));
    testrun(2 == ov_node_count(stream->bases));
    base = ov_node_get(stream->bases, 2);
    testrun(0 != base->local.data.port);
    testrun(port != base->local.data.port);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_gather_candidates_autodiscovery(void) {

    /* What is found depends on the interfaces of the host: checked is
     * what holds for each of them. */

    struct fixture f;
    testrun(fixture_init(&f, NULL));
    testrun(fixture_session(&f));

    ov_ice_stream *stream = f.session->streams;
    testrun(NULL == stream->bases);

    testrun(!ov_ice_set_autodiscovery(NULL, true));
    testrun(ov_ice_set_autodiscovery(f.ice, true));
    testrun(f.ice->autodiscovery);

    int permitted = interfaces_count(f.ice);
    testrun(0 <= permitted);
    testrun(permitted == ov_ice_get_interfaces(f.ice));

    if (0 == permitted) {

        // no interface: nothing gathered, and that is a failure
        testrun(!ov_ice_gather_candidates(f.ice, stream));
        testrun(NULL == stream->bases);
        testrun(fixture_clear(&f));
        return testrun_log_skipped("no interface but loopback on this host");
    }

    testrun(ov_ice_gather_candidates(f.ice, stream));

    size_t bases = ov_node_count(stream->bases);
    testrun(bases <= (size_t)permitted);
    testrun(bases == ov_node_count(stream->candidates.local));

    for (ov_ice_base *base = stream->bases; base; base = ov_node_next(base)) {

        // no loopback interface
        testrun(0 != strncmp("127", base->local.data.host, 3));
        testrun(0 != strcmp("::1", base->local.data.host));
        testrun(0 != base->local.data.port);
        testrun(-1 < base->socket);

        testrun(1 == ov_list_count(base->candidates));
        ov_ice_candidate *host = ov_list_get(base->candidates, 1);
        testrun(host);
        testrun(OV_ICE_HOST == host->type);
        testrun(host->base == base);
        testrun(base->local.data.port == host->port);
        testrun(0 == strcmp(base->local.data.host, host->addr));
        testrun(OV_ICE_GATHERING_SUCCESS == host->gathering);
    }

    /* The port range is used with autodiscovery as well: a range of one
     * port gives one more base per interface at most, each at that port.
     * Gathering fails only if there is no base at all. */

    testrun(ov_ice_set_port_range(f.ice, 2000, 2000));

    bool gathered = ov_ice_gather_candidates(f.ice, stream);
    testrun(gathered == (NULL != stream->bases));
    testrun(bases <= ov_node_count(stream->bases));
    testrun(2 * bases >= ov_node_count(stream->bases));

    for (size_t i = bases + 1; i <= ov_node_count(stream->bases); i++) {

        ov_ice_base *added = ov_node_get(stream->bases, i);
        testrun(2000 == added->local.data.port);
    }

    bases = ov_node_count(stream->bases);

    /* A configured interface ends the autodiscovery */

    testrun(ov_ice_set_port_range(f.ice, 0, 0));
    testrun(ov_ice_add_interface(f.ice, "127.0.0.1"));
    testrun(!f.ice->autodiscovery);
    testrun(1 == ov_ice_get_interfaces(f.ice));

    testrun(ov_ice_gather_candidates(f.ice, stream));
    testrun(bases + 1 == ov_node_count(stream->bases));

    ov_ice_base *last = ov_node_get(stream->bases, bases + 1);
    testrun(0 == strcmp("127.0.0.1", last->local.data.host));

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_gather_stun_server(void) {

    struct fixture f;
    testrun(fixture_init(&f, "127.0.0.1"));

    uint16_t port = 0;
    int server = test_socket(SOCK_DGRAM, &port);
    testrun(-1 < server);

    ov_ice_server config = {.type = OV_ICE_STUN_SERVER,
                            .socket = {.type = UDP, .port = port}};
    strcpy(config.socket.host, "127.0.0.1");

    testrun(!ov_ice_add_server(NULL, config));
    testrun(ov_ice_add_server(f.ice, config));

    /* Each stream asks the server with the socket of its base */

    testrun(fixture_session(&f));

    size_t streams = 0;

    for (ov_ice_stream *s = f.session->streams; s; s = ov_node_next(s)) {

        streams++;

        testrun(1 == ov_node_count(s->bases));
        ov_ice_base *base = s->bases;

        testrun(2 == ov_list_count(base->candidates));
        testrun(2 == ov_node_count(s->candidates.local));
        testrun(candidate_of_type(base, OV_ICE_HOST));
        testrun(NULL == candidate_of_type(base, OV_ICE_RELAYED));

        ov_ice_candidate *c = candidate_of_type(base, OV_ICE_SERVER_REFLEXIVE);
        testrun(c);
        testrun(c == ov_node_get(s->candidates.local, 2));

        // no address so far, the server is about to tell it
        testrun(OV_ICE_GATHERING == c->gathering);
        testrun(0 == c->addr[0]);
        testrun(0 == c->port);

        testrun(c->base == base);
        testrun(c->stream == s);
        testrun(UDP == c->transport);
        testrun(1 == c->component_id);
        testrun(0 == strcmp(base->local.data.host, c->raddr));
        testrun(base->local.data.port == c->rport);
        testrun(0 != c->priority);
        testrun(0 != c->foundation[0]);

        // lower than the one of the host candidate
        testrun(c->priority < candidate_of_type(base, OV_ICE_HOST)->priority);

        testrun(OV_ICE_STUN_SERVER == c->server.type);
        testrun(0 == strcmp("127.0.0.1", c->server.socket.host));
        testrun(port == c->server.socket.port);
        testrun(OV_TIMER_INVALID == c->server.timer.keepalive);
        testrun(f.ice->config.limits.stun.keepalive_usecs ==
                c->server.limits.keepalive_time_usecs);

        // the candidate waits for the answer
        testrun(0 != c->transaction_id[0]);
        testrun(c == ov_ice_transaction_peek(f.ice, c->transaction_id));
    }

    testrun(2 == streams);
    testrun(2 == ov_node_count(f.ice->transaction_list));

    // same type, base address and server: same foundation
    ov_ice_stream *stream = f.session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    testrun(0 == memcmp(candidate_of_type(stream->bases,
                                          OV_ICE_SERVER_REFLEXIVE)
                            ->foundation,
                        candidate_of_type(second->bases,
                                          OV_ICE_SERVER_REFLEXIVE)
                            ->foundation,
                        32));

    /* The requests at the server: one of each base */

    bool seen[2] = {false, false};

    for (size_t i = 0; i < streams; i++) {

        uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
        uint16_t from = 0;

        ssize_t n = receive(server, in, sizeof(in), 0, &from);

        testrun(n >= 20);
        testrun(ov_stun_frame_is_valid(in, n));
        testrun(ov_stun_frame_has_magic_cookie(in, n));
        testrun(ov_stun_frame_class_is_request(in, n));
        testrun(STUN_BINDING == ov_stun_frame_get_method(in, n));

        size_t index = 0;
        ov_ice_stream *s = f.session->streams;

        while (s && (s->bases->local.data.port != from)) {
            s = ov_node_next(s);
            index++;
        }

        testrun(s);
        testrun(!seen[index]);
        seen[index] = true;

        ov_ice_candidate *c =
            candidate_of_type(s->bases, OV_ICE_SERVER_REFLEXIVE);

        testrun(0 == memcmp(c->transaction_id,
                            ov_stun_frame_get_transaction_id(in, n), 12));
    }

    testrun(seen[0] && seen[1]);

    // nothing else
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    testrun(-1 == receive(server, in, sizeof(in), MSG_DONTWAIT, NULL));

    /* The transaction is gone with the candidate */

    ov_ice_candidate *c =
        candidate_of_type(stream->bases, OV_ICE_SERVER_REFLEXIVE);
    uint8_t tid[13] = {0};
    memcpy(tid, c->transaction_id, 12);

    f.session = ov_ice_session_free(f.session);
    testrun(NULL == ov_ice_transaction_peek(f.ice, tid));
    testrun(NULL == f.ice->transaction_list);

    close(server);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_gather_turn_server(void) {

    struct fixture f;
    testrun(fixture_init(&f, "127.0.0.1"));

    uint16_t port = 0;
    int server = test_socket(SOCK_DGRAM, &port);
    testrun(-1 < server);

    ov_ice_server config = {.type = OV_ICE_TURN_SERVER,
                            .socket = {.type = UDP, .port = port}};
    strcpy(config.socket.host, "127.0.0.1");

    // a TURN server is used with a credential only
    testrun(!ov_ice_add_server(f.ice, config));
    strcpy(config.auth.user, "user");
    testrun(!ov_ice_add_server(f.ice, config));
    strcpy(config.auth.pass, "secret");
    testrun(ov_ice_add_server(f.ice, config));

    testrun(fixture_session(&f));

    for (ov_ice_stream *s = f.session->streams; s; s = ov_node_next(s)) {

        ov_ice_base *base = s->bases;

        testrun(2 == ov_list_count(base->candidates));
        testrun(2 == ov_node_count(s->candidates.local));
        testrun(NULL == candidate_of_type(base, OV_ICE_SERVER_REFLEXIVE));

        ov_ice_candidate *c = candidate_of_type(base, OV_ICE_RELAYED);
        testrun(c);

        testrun(OV_ICE_GATHERING == c->gathering);
        testrun(0 == c->addr[0]);
        testrun(0 == c->port);
        testrun(c->base == base);
        testrun(UDP == c->transport);
        testrun(1 == c->component_id);
        testrun(0 == strcmp(base->local.data.host, c->raddr));
        testrun(base->local.data.port == c->rport);
        testrun(0 != c->priority);
        testrun(0 != c->foundation[0]);
        testrun(c->priority < candidate_of_type(base, OV_ICE_HOST)->priority);

        testrun(OV_ICE_TURN_SERVER == c->server.type);
        testrun(0 == strcmp("127.0.0.1", c->server.socket.host));
        testrun(port == c->server.socket.port);
        testrun(0 == strcmp("user", c->server.auth.user));
        testrun(0 == strcmp("secret", c->server.auth.pass));

        // no challenge of the server yet
        testrun(!c->turn.key_valid);
        testrun(NULL == c->turn.realm);
        testrun(NULL == c->turn.nonce);

        testrun(c == ov_ice_transaction_peek(f.ice, c->transaction_id));

        // the foundation of the host candidate is not the one of a relay
        testrun(0 != memcmp(c->foundation,
                            candidate_of_type(base, OV_ICE_HOST)->foundation,
                            32));
    }

    testrun(2 == ov_node_count(f.ice->transaction_list));

    /* An Allocate request of each base, without credential: the server
     * tells realm and nonce first */

    for (size_t i = 0; i < 2; i++) {

        uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
        uint8_t *attr[20] = {0};
        uint16_t from = 0;

        ssize_t n = receive(server, in, sizeof(in), 0, &from);

        testrun(n >= 20);
        testrun(ov_stun_frame_is_valid(in, n));
        testrun(ov_stun_frame_class_is_request(in, n));
        testrun(TURN_ALLOCATE == ov_stun_frame_get_method(in, n));
        testrun(ov_stun_frame_slice(in, n, attr, 20));
        testrun(NULL ==
                ov_stun_attributes_get_type(attr, 20, STUN_MESSAGE_INTEGRITY));
        testrun(NULL == ov_stun_attributes_get_type(attr, 20, STUN_USERNAME));

        // the password is not sent
        testrun(NULL == memmem(in, n, "secret", 6));

        ov_ice_stream *s = f.session->streams;
        while (s && (s->bases->local.data.port != from))
            s = ov_node_next(s);

        testrun(s);

        ov_ice_candidate *c = candidate_of_type(s->bases, OV_ICE_RELAYED);
        testrun(0 == memcmp(c->transaction_id,
                            ov_stun_frame_get_transaction_id(in, n), 12));
    }

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    testrun(-1 == receive(server, in, sizeof(in), MSG_DONTWAIT, NULL));

    close(server);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_gather_stun_and_turn_server(void) {

    /* Each base asks each server */

    struct fixture f;
    testrun(fixture_init(&f, "127.0.0.1"));
    testrun(fixture_session(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_stream *second = ov_node_next(stream);

    uint16_t stun_port = 0;
    uint16_t turn_port = 0;
    int stun = test_socket(SOCK_DGRAM, &stun_port);
    int turn = test_socket(SOCK_DGRAM, &turn_port);

    ov_ice_server config = {.type = OV_ICE_STUN_SERVER,
                            .socket = {.type = UDP, .port = stun_port}};
    strcpy(config.socket.host, "127.0.0.1");
    testrun(ov_ice_add_server(f.ice, config));

    config.type = OV_ICE_TURN_SERVER;
    config.socket.port = turn_port;
    strcpy(config.auth.user, "user");
    strcpy(config.auth.pass, "secret");
    testrun(ov_ice_add_server(f.ice, config));

    // the servers were added after the streams gathered
    testrun(1 == ov_list_count(stream->bases->candidates));
    testrun(NULL == f.ice->transaction_list);

    testrun(start_gather_remote_candidates(f.ice, second));
    testrun(!start_gather_remote_candidates(NULL, second));
    testrun(!start_gather_remote_candidates(f.ice, NULL));

    testrun(1 == ov_list_count(stream->bases->candidates));
    testrun(3 == ov_list_count(second->bases->candidates));
    testrun(3 == ov_node_count(second->candidates.local));

    ov_ice_candidate *srflx =
        candidate_of_type(second->bases, OV_ICE_SERVER_REFLEXIVE);
    ov_ice_candidate *relay = candidate_of_type(second->bases, OV_ICE_RELAYED);

    testrun(srflx && relay);
    testrun(stun_port == srflx->server.socket.port);
    testrun(turn_port == relay->server.socket.port);
    testrun(srflx == ov_ice_transaction_peek(f.ice, srflx->transaction_id));
    testrun(relay == ov_ice_transaction_peek(f.ice, relay->transaction_id));
    testrun(0 != memcmp(srflx->foundation, relay->foundation, 32));

    // host > server reflexive > relayed
    testrun(srflx->priority > relay->priority);

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    uint16_t from = 0;

    ssize_t n = receive(stun, in, sizeof(in), 0, &from);
    testrun(n >= 20);
    testrun(STUN_BINDING == ov_stun_frame_get_method(in, n));
    testrun(second->bases->local.data.port == from);
    testrun(-1 == receive(stun, in, sizeof(in), MSG_DONTWAIT, NULL));

    n = receive(turn, in, sizeof(in), 0, &from);
    testrun(n >= 20);
    testrun(TURN_ALLOCATE == ov_stun_frame_get_method(in, n));
    testrun(second->bases->local.data.port == from);
    testrun(-1 == receive(turn, in, sizeof(in), MSG_DONTWAIT, NULL));

    /* ov_ice_gather_candidates: a new base, and the servers are asked
     * for it */

    testrun(ov_ice_gather_candidates(f.ice, stream));
    testrun(2 == ov_node_count(stream->bases));

    ov_ice_base *added = ov_node_get(stream->bases, 2);
    testrun(3 == ov_list_count(added->candidates));
    testrun(candidate_of_type(added, OV_ICE_HOST));
    testrun(candidate_of_type(added, OV_ICE_SERVER_REFLEXIVE));
    testrun(candidate_of_type(added, OV_ICE_RELAYED));

    bool seen = false;

    for (size_t i = 0; i < 2; i++) {

        n = receive(stun, in, sizeof(in), 0, &from);
        testrun(n >= 20);
        testrun(STUN_BINDING == ov_stun_frame_get_method(in, n));

        if (from == added->local.data.port) {

            seen = true;
            testrun(0 == memcmp(candidate_of_type(added,
                                                  OV_ICE_SERVER_REFLEXIVE)
                                    ->transaction_id,
                                ov_stun_frame_get_transaction_id(in, n), 12));
        }
    }

    testrun(seen);

    close(stun);
    close(turn);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_base_gather_remote_skipped(void) {

    /* Servers nothing is gathered at: that is no error, the next server
     * is tried */

    struct fixture f;
    testrun(fixture_init(&f, "127.0.0.1"));
    testrun(fixture_session(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_base *base = stream->bases;

    uint16_t port = 0;
    int udp = test_socket(SOCK_DGRAM, &port);
    testrun(-1 < udp);

    ov_ice_server server = {.type = OV_ICE_STUN_SERVER,
                            .socket = {.type = UDP, .port = port}};
    strcpy(server.socket.host, "127.0.0.1");

    testrun(!base_gather_remote(NULL, base, &server));
    testrun(!base_gather_remote(f.ice, NULL, &server));
    testrun(!base_gather_remote(f.ice, base, NULL));

    testrun(1 == ov_list_count(base->candidates));

    /* A TURN server without credential */

    server.type = OV_ICE_TURN_SERVER;
    testrun(base_gather_remote(f.ice, base, &server));

    strcpy(server.auth.user, "user");
    testrun(base_gather_remote(f.ice, base, &server));

    server.auth.user[0] = 0;
    strcpy(server.auth.pass, "secret");
    testrun(base_gather_remote(f.ice, base, &server));

    testrun(1 == ov_list_count(base->candidates));
    testrun(1 == ov_node_count(stream->candidates.local));
    testrun(NULL == f.ice->transaction_list);

    /* A server without address, or without port */

    server = (ov_ice_server){.type = OV_ICE_STUN_SERVER,
                             .socket = {.type = UDP, .port = port}};
    testrun(base_gather_remote(f.ice, base, &server));

    strcpy(server.socket.host, "127.0.0.1");
    server.socket.port = 0;
    testrun(base_gather_remote(f.ice, base, &server));

    testrun(1 == ov_list_count(base->candidates));
    testrun(NULL == f.ice->transaction_list);

    /* A server which cannot be connected: TCP, and nobody listens */

    uint16_t closed = 0;
    int tcp = test_socket(SOCK_STREAM, &closed);
    testrun(-1 < tcp);
    close(tcp);

    server.socket.type = TCP;
    server.socket.port = closed;
    testrun(base_gather_remote(f.ice, base, &server));

    testrun(1 == ov_list_count(base->candidates));
    testrun(NULL == f.ice->transaction_list);

    /* A server of the other IP version */

    server.socket.type = UDP;
    server.socket.port = port;
    strcpy(server.socket.host, "::1");
    testrun(base_gather_remote(f.ice, base, &server));

    testrun(1 == ov_list_count(base->candidates));
    testrun(1 == ov_node_count(stream->candidates.local));
    testrun(NULL == f.ice->transaction_list);

    // nothing was sent to anybody
    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    testrun(-1 == receive(udp, in, sizeof(in), MSG_DONTWAIT, NULL));

    /* The same server with its address: used */

    strcpy(server.socket.host, "127.0.0.1");
    testrun(base_gather_remote(f.ice, base, &server));
    testrun(2 == ov_list_count(base->candidates));
    testrun(candidate_of_type(base, OV_ICE_SERVER_REFLEXIVE));
    testrun(1 == ov_node_count(f.ice->transaction_list));
    testrun(20 <= receive(udp, in, sizeof(in), 0, NULL));

    close(udp);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_base_gather_remote_send_failure(void) {

    /* The request cannot be sent: no candidate which waits forever for an
     * answer, and nothing left of its transaction */

    struct fixture f;
    testrun(fixture_init(&f, "127.0.0.1"));
    testrun(fixture_session(&f));

    ov_ice_stream *stream = f.session->streams;
    ov_ice_base *base = stream->bases;

    uint16_t port = 0;
    int udp = test_socket(SOCK_DGRAM, &port);
    testrun(-1 < udp);

    ov_ice_server server = {.type = OV_ICE_STUN_SERVER,
                            .socket = {.type = UDP, .port = port}};
    strcpy(server.socket.host, "127.0.0.1");

    // the base without its socket
    int fd = base->socket;
    base->socket = -1;

    testrun(!base_gather_remote(f.ice, base, &server));
    testrun(1 == ov_list_count(base->candidates));
    testrun(1 == ov_node_count(stream->candidates.local));
    testrun(OV_ICE_HOST == stream->candidates.local->type);
    testrun(NULL == f.ice->transaction_list);

    server.type = OV_ICE_TURN_SERVER;
    strcpy(server.auth.user, "user");
    strcpy(server.auth.pass, "secret");

    testrun(!base_gather_remote(f.ice, base, &server));
    testrun(1 == ov_list_count(base->candidates));
    testrun(1 == ov_node_count(stream->candidates.local));
    testrun(NULL == f.ice->transaction_list);

    uint8_t in[OV_UDP_PAYLOAD_OCTETS] = {0};
    testrun(-1 == receive(udp, in, sizeof(in), MSG_DONTWAIT, NULL));

    /* With the socket: sent */

    base->socket = fd;

    testrun(base_gather_remote(f.ice, base, &server));
    testrun(2 == ov_list_count(base->candidates));
    testrun(candidate_of_type(base, OV_ICE_RELAYED));
    testrun(1 == ov_node_count(f.ice->transaction_list));

    ssize_t n = receive(udp, in, sizeof(in), 0, NULL);
    testrun(n >= 20);
    testrun(TURN_ALLOCATE == ov_stun_frame_get_method(in, n));

    close(udp);

    testrun(fixture_clear(&f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_get_interfaces(void) {

    struct fixture f;
    testrun(fixture_init(&f, NULL));

    testrun(0 == ov_ice_get_interfaces(NULL));

    /* Configured: the number of the interfaces */

    testrun(0 == ov_ice_get_interfaces(f.ice));

    testrun(!ov_ice_add_interface(NULL, "127.0.0.1"));
    testrun(!ov_ice_add_interface(f.ice, NULL));
    testrun(0 == ov_ice_get_interfaces(f.ice));

    testrun(ov_ice_add_interface(f.ice, "127.0.0.1"));
    testrun(1 == ov_ice_get_interfaces(f.ice));

    testrun(ov_ice_add_interface(f.ice, "192.0.2.1"));
    testrun(2 == ov_ice_get_interfaces(f.ice));

    // once only
    testrun(ov_ice_add_interface(f.ice, "127.0.0.1"));
    testrun(2 == ov_ice_get_interfaces(f.ice));

    /* Autodiscovery: the interfaces of the host candidates are gathered
     * at, whatever is configured */

    testrun(ov_ice_set_autodiscovery(f.ice, true));

    int found = interfaces_count(f.ice);
    testrun(0 <= found);
    testrun(found == ov_ice_get_interfaces(f.ice));

    struct ifaddrs *ifaddr = NULL;
    testrun(0 == getifaddrs(&ifaddr));

    int expect = 0;
    int all = 0;

    for (struct ifaddrs *ifa = ifaddr; ifa; ifa = ifa->ifa_next) {

        if (!ifa->ifa_addr)
            continue;

        switch (ifa->ifa_addr->sa_family) {

        case AF_INET:
            all++;
            if (interface_permit_ipv4((struct sockaddr_in *)ifa->ifa_addr))
                expect++;
            break;

        case AF_INET6:
            all++;
            if (interface_permit_ipv6((struct sockaddr_in6 *)ifa->ifa_addr))
                expect++;
            break;

        default:
            break;
        }
    }

    freeifaddrs(ifaddr);

    testrun(expect == found);

    // the loopback interface is none of them
    testrun(found < all);

    testrun(ov_ice_set_autodiscovery(f.ice, false));
    testrun(2 == ov_ice_get_interfaces(f.ice));

    testrun(fixture_clear(&f));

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
    testrun_test(test_interface_permit_ipv4);
    testrun_test(test_interface_permit_ipv6);
    testrun_test(test_socket_create_range);
    testrun_test(test_gather_interface);
    testrun_test(test_ov_ice_gather_candidates);
    testrun_test(test_ov_ice_gather_candidates_port_range);
    testrun_test(test_ov_ice_gather_candidates_autodiscovery);
    testrun_test(test_gather_stun_server);
    testrun_test(test_gather_turn_server);
    testrun_test(test_gather_stun_and_turn_server);
    testrun_test(test_base_gather_remote_skipped);
    testrun_test(test_base_gather_remote_send_failure);
    testrun_test(test_ov_ice_get_interfaces);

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

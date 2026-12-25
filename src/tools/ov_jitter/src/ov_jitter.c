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

        Emulate a shaky UDP connection.


        # Sample setups

        ## 2 ov_rtp_cli instances with emulated shaky connection:

        Send a file (PCM):
           build/bin/ov_rtp_cli -p 20002 -H 239.255.0.1 -a in.pcm

        Receive to a file (PCM):
           build/bin/ov_rtp_cli -o out.pcm -M 239.255.0.2 -q 20003


        Linking both:
build/bin/ov_jitter -m -r 0.4,10 -d 0.5,3000 239.255.0.1 20002 239.255.0.2 20003


        ## 1 test_mc instance

                  ----------->
        Generator              Jitter Gen
                  <-----------

        Generator
        build/bin/ov_test_mc 239.255.0.10 239.255.0.4 20003

        Jitter Gen
        build/bin/ov_jitter -m r 0.4,10 -d 0.5,3000 239.255.0.4 20003 239.255.0.10 20003


        ## 2 test_mc instances

        Generator -------> Jitter Gen
           ^                  /
            \                /
             \              /
              \            /
                 Loopback

        Generator:
        build/bin/ov_test_mc 239.255.0.10 239.255.0.4 20003

        This test_mc sends packets on regular intervals, and receives them
        back.
        Connectivity / packet ordering can be checkt visually.

        Loopback:
        build/bin/ov_test_mc 239.255.0.3 239.255.0.10 20003 --Loopback

        Linking both:
        build/bin/ov_jitter -m -r 0.4,10 -d 0.5,3000 239.255.0.4 20003 239.255.0.3 20003



        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include "ov_arch/ov_arch_compile.h"
#include <errno.h>
#include <ov_arch/ov_arch_math.h>
#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_mc_socket.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_ringbuffer.h>
#include <ov_net/ov_socket.h>
#include <ov_base/ov_string.h>
#include <ov_os/ov_os_event_loop.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

#define MAX_PACKETS_TO_BUFFER 1000

/* span * random overflowed 64 bit for large spans: one hour at most */
#define MAX_DELAY_MSECS (3600 * 1000)

/*----------------------------------------------------------------------------*/

static struct jitter_app_t {

    ov_ringbuffer *in_packets_buffer;
    uint32_t timer_id;

    struct {
        int sd;
        struct sockaddr_storage dest;
        socklen_t dest_len;
    } send;

    ov_event_loop *loop;

} jitter_app = {

    .in_packets_buffer = 0,
    .send.sd = -1,
    .send.dest_len = 0,
    .timer_id = OV_TIMER_INVALID,

};

/*----------------------------------------------------------------------------*/

static struct configuration_t {

    struct {
        float probability;
        size_t span;
    } reorder;

    struct {
        float probability;
        size_t span;
    } delay;

    struct {
        float probability;
    } drop_single_packet;

    ov_socket_configuration recv;
    ov_socket_configuration send;

    struct {
        bool multicast : 1;
    };

} configuration = {0};

/*----------------------------------------------------------------------------*/

static void free_ov_buffer(void *userdata, void *element_to_free) {

    UNUSED(userdata);

    ov_buffer *buffer = ov_buffer_cast(element_to_free);

    if (ov_ptr_valid(buffer, "Cannot free element: Not a valid ov_buffer")) {
        ov_buffer_free(buffer);
    }
}

/*----------------------------------------------------------------------------*/

_Noreturn static void usage(char const *cmd, int exit_code) {

    FILE *out = (EXIT_SUCCESS == exit_code) ? stdout : stderr;

    /* There are no long options, -m was missing */
    fprintf(out,
            "\n"
            "    USAGE:\n"
            "        %s [OPTION [OPTION ...]] LISTENIF LISTENPORT TARGETIP "
            "TARGETPORT\n"
            "    Listens on LISTENIF:LISTENPORT and relays any incoming "
            "traffic\n"
            "    to TARGETIP:TARGETPORT\n"
            "    Options\n\n"
            "      -r PROB,SPAN\n"
            "          Reorder packets. SPAN indicates how deep reordering\n"
            "          might get: 4 indicates that packet N is sent as packet "
            "N+4 at most (1 to %i).\n"
            "          PROB indicates the probability that reordering occurs, "
            "as decimal fraction, e.g:\n"
            "          -r 0.3,3 indicates a probability of 0.3 ( = 30%%) with "
            "packet N being sent as N+3 at most\n"
            "          Only effective if delay is set, too\n"
            "      -d PROB,SPAN\n"
            "         Delay packets. PROB is the probability that a single "
            "packet is delayed,"
            " SPAN indicates the maximum delay of that packet (in msecs, "
            "%i at most)\n"
            "         See `reorder` option for further details on PROB and "
            "SPAN\n"
            "         Delaying one packet also delays the following packets.\n"
            "         Those are sent in a burst then\n"

            "      -D PROB\n"
            "         Drop packets. PROB is the probability to drop one single"
            " packet, e.g.:\n"
            "         -D 0.01  Will drop every 100th packet on average\n"
            "      -m listen on multicast group LISTENIF\n"
            "      -t use TCP instead of UDP (not supported yet)\n"
            "      -h print this help\n",
            cmd, MAX_PACKETS_TO_BUFFER, MAX_DELAY_MSECS);

    fprintf(out, "\n"
                 "\n"
                 "\n");

    exit(exit_code);
}

/*----------------------------------------------------------------------------*/

static char *strchr_safe(char *s, int c) {

    if (ov_ptr_valid(s, "Cannot parse probability & span: No string")) {
        return strchr(s, c);
    } else {
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

/* Probability was not checked at all: garbage was 0, anything was taken */
static bool parse_probability(char const *str, float *prob) {

    if ((0 == str) || (0 == prob) || (0 == str[0]))
        return false;

    char *endptr = 0;
    errno = 0;
    float value = strtof(str, &endptr);

    if ((0 != errno) || (endptr == str) || (0 != *endptr) || !(value >= 0.0f) ||
        (value > 1.0f)) {
        return false;
    }

    *prob = value;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Span was strtol without check: garbage was 0, a negative span was huge */
static bool parse_span(char const *str, size_t max, size_t *span) {

    if ((0 == str) || (0 == span) || ('-' == str[0]) || (0 == str[0]))
        return false;

    char *endptr = 0;
    errno = 0;
    unsigned long long value = strtoull(str, &endptr, 0);

    if ((0 != errno) || (endptr == str) || (0 != *endptr) || (0 == value) ||
        (value > max)) {
        return false;
    }

    *span = (size_t)value;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool split_prob_span_destructively(char *str, float *prob, size_t *span,
                                          size_t max_span) {

    char *endofprob = strchr_safe(str, ',');

    if (ov_ptr_valid(str, "Cannot parse probability & span: No string") &&
        ov_ptr_valid(prob,
                     "Cannot parse probability & span: No probability variable "
                     "to store result to") &&
        ov_ptr_valid(span,
                     "Cannot parse probability & span: No span variable to "
                     "store result to") &&
        ov_ptr_valid(endofprob,
                     "Cannot parse probability & span: No ',' found")) {

        *endofprob = 0;

        if ((!parse_probability(str, prob)) ||
            (!parse_span(++endofprob, max_span, span))) {
            return false;
        }

        printf("Parsed %s to probability: %f  span: %zu\n", str, *prob, *span);

        return true;

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

static bool split_prob_span(char const *str, float *prob, size_t *span,
                            size_t max_span) {

    char *str_copy = ov_string_dup(str);

    bool retval = split_prob_span_destructively(str_copy, prob, span, max_span);

    ov_free(str_copy);

    return retval;
}

/*----------------------------------------------------------------------------*/

/* errno was reset after strtol, "" was port 0 - and 0 (any port) was what an
 * invalid port turned into, without stopping */
static uint16_t port_from_string(char const *str) {

    char *endptr = 0;
    errno = 0;
    long port = strtol(str, &endptr, 10);

    if ((port > UINT16_MAX) || (port <= 0) || (errno == ERANGE) ||
        (endptr == 0) || (endptr == str) || (*endptr != '\0')) {

        fprintf(stderr, "%s is not a valid port number\n", str);
        return 0;

    } else {

        return (uint16_t)port;
    }
}

/*----------------------------------------------------------------------------*/

static struct configuration_t parse_arguments(int argc, char const **argv) {

    int c = 0;
    struct configuration_t args = {0};

    args.recv.type = UDP;
    args.send.type = UDP;

    while ((c = getopt(argc, (char **)argv, "htmr:d:D:")) != -1) {

        switch (c) {

        case 'h':
            usage(argv[0], EXIT_SUCCESS);

        case '?':
            usage(argv[0], EXIT_FAILURE);

        case 't':

            args.recv.type = TCP;
            args.send.type = TCP;
            break;

        case 'm':
            args.multicast = true;
            break;

        case 'r':

            if (!split_prob_span(optarg, &args.reorder.probability,
                                 &args.reorder.span, MAX_PACKETS_TO_BUFFER)) {
                fprintf(stderr, "Invalid arguments to 'reorder' option\n");
                usage(argv[0], EXIT_FAILURE);
            }

            break;

        case 'd':

            if (!split_prob_span(optarg, &args.delay.probability,
                                 &args.delay.span, MAX_DELAY_MSECS)) {
                fprintf(stderr, "Invalid arguments to 'delay' option\n");
                usage(argv[0], EXIT_FAILURE);
            }

            break;

        case 'D':

            if (!parse_probability(optarg,
                                   &args.drop_single_packet.probability)) {
                fprintf(stderr, "Invalid argument to 'drop' option\n");
                usage(argv[0], EXIT_FAILURE);
            }

            break;

        default:
            usage(argv[0], EXIT_FAILURE);
        };
    };

    // Further arguments were ignored
    if (optind + 4 != argc) {

        fprintf(stderr,
                "Expect LISTENIF, LISTENPORT, TARGETIP and TARGETPORT\n");
        usage(argv[0], EXIT_FAILURE);
    }

    /* strncpy left a host as long as the buffer without terminating 0 */
    if ((strlen(argv[optind]) >= sizeof(args.recv.host)) ||
        (strlen(argv[optind + 2]) >= sizeof(args.send.host))) {
        fprintf(stderr, "Host name too long\n");
        usage(argv[0], EXIT_FAILURE);
    }

    strncpy(args.recv.host, argv[optind++], sizeof(args.recv.host) - 1);
    args.recv.port = port_from_string(argv[optind++]);

    strncpy(args.send.host, argv[optind++], sizeof(args.send.host) - 1);
    args.send.port = port_from_string(argv[optind++]);

    if ((0 == args.recv.port) || (0 == args.send.port)) {
        usage(argv[0], EXIT_FAILURE);
    }

    return args;
}

/*----------------------------------------------------------------------------*/

static int open_listen_socket(ov_socket_configuration scfg, bool multicast) {

    if (UDP == scfg.type) {
        printf("RECV: Using UDP ");
    } else {
        fprintf(stderr, "RECV: Using TCP - Not supported yet - need to listen "
                        "and accept\n");
        exit(EXIT_FAILURE);
    }

    printf("%s:%" PRIu16, ov_string_sanitize(scfg.host), scfg.port);

    if (multicast) {
        printf(" multicast\n");
        return ov_mc_socket(scfg);
    } else {
        printf(" unicast\n");
        return ov_socket_create(scfg, false, 0);
    }
}

/*----------------------------------------------------------------------------*/

static ov_event_loop *get_loop(void) {

    ov_event_loop *loop = ov_os_event_loop(ov_event_loop_config_default());

    if (!ov_event_loop_setup_signals(loop)) {

        ov_log_error("Could not setup signal handling");
        loop = ov_event_loop_free(loop);
    }

    return loop;
}

/*----------------------------------------------------------------------------*/

static void senddata(struct jitter_app_t app, uint8_t const *data,
                     size_t num_octets) {

    ssize_t bytes_sent = 0;

    printf("Sending %zu octets\n", num_octets);

    // Compared the socket descriptor with the socket type
    if (TCP == configuration.send.type) {

        bytes_sent = send(app.send.sd, data, num_octets, 0);

    } else {

        bytes_sent =
            sendto(app.send.sd, data, num_octets, 0,
                   (struct sockaddr *)&app.send.dest, app.send.dest_len);
    }

    if ((bytes_sent < 0) || ((size_t)bytes_sent != num_octets)) {

        fprintf(stderr, "Could not send: %s\n", strerror(errno));
    }
}

/*----------------------------------------------------------------------------*/

static void insert_past(ov_buffer **array, size_t array_capacity,
                        size_t lowest_index, ov_buffer *to_insert) {

    for (size_t i = lowest_index; i < array_capacity; ++i) {

        /* Went on: "inserted" 0 into all of the free slots behind */
        if (0 == array[i]) {
            printf("Inserting at position %zu\n", i);
            array[i] = to_insert;
            to_insert = 0;
            break;
        }
    }

    if (0 != to_insert) {

        fprintf(stderr, "Failed to insert packet\n");
        to_insert = ov_buffer_free(to_insert);
    }
}

/*----------------------------------------------------------------------------*/

/* prob * (float)UINT32_MAX is 2^32 for prob 1: out of range of uint32_t */
static bool by_chance(float probability) {

    return (double)ov_random_uint32() < (double)probability * UINT32_MAX;
}

/*----------------------------------------------------------------------------*/

static void send_reordered_up_to(ov_buffer **reordered, size_t capacity,
                                 size_t *next, size_t position) {

    for (; (*next <= position) && (*next < capacity); ++(*next)) {

        ov_buffer *packet = reordered[*next];
        reordered[*next] = 0;

        if (0 != packet) {
            senddata(jitter_app, packet->start, packet->length);
        }

        packet = ov_buffer_free(packet);
    }
}

/*----------------------------------------------------------------------------*/

static bool trigger_sending(void) {

    ov_buffer *reordered[MAX_PACKETS_TO_BUFFER] = {0};
    size_t reordered_capacity = sizeof(reordered) / sizeof(reordered[0]);

    printf("Sending ...");

    ov_buffer *buffer = ov_ringbuffer_pop(jitter_app.in_packets_buffer);

    bool retval = true;

    memset(reordered, 0, sizeof(reordered));

    /* The span was ignored: a reordered packet was sent after all others,
     * at a random position of the whole buffer. Now a packet reordered at
     * position N is sent after N + 1 ... N + SPAN */
    size_t position = 0;
    size_t next_reordered = 0;

    while (0 != buffer) {

        printf(" got buffer %p\n", buffer);

        if (ov_ptr_valid(buffer, "Cannot send data - no data")) {

            if ((0 < configuration.reorder.span) &&
                by_chance(configuration.reorder.probability)) {

                size_t target = position + 1 +
                                ov_random_uint32() % configuration.reorder.span;

                if (target >= reordered_capacity) {
                    target = reordered_capacity - 1;
                }

                insert_past(reordered, reordered_capacity, target, buffer);

            } else {

                senddata(jitter_app, buffer->start, buffer->length);
                buffer = ov_buffer_free(buffer);
                ++position;

                send_reordered_up_to(reordered, reordered_capacity,
                                     &next_reordered, position);
            }
        }

        buffer = ov_ringbuffer_pop(jitter_app.in_packets_buffer);
    };

    for (size_t i = 0; i < reordered_capacity; ++i) {

        ov_buffer *packet = reordered[i];

        if (0 != packet) {
            senddata(jitter_app, packet->start, packet->length);
        }

        packet = ov_buffer_free(packet);
    }

    return retval;
}

/*----------------------------------------------------------------------------*/

static bool cb_delay_timer(uint32_t id, void *data) {

    UNUSED(id);
    UNUSED(data);

    jitter_app.timer_id = OV_TIMER_INVALID;
    trigger_sending();

    return true;
}

/*----------------------------------------------------------------------------*/

static bool delay_sending(void) {

    if (jitter_app.timer_id != OV_TIMER_INVALID) {

        return true;

    } else if (by_chance(configuration.delay.probability)) {

        uint64_t delay_msecs = (uint64_t)((double)configuration.delay.span *
                                          ov_random_uint32() / UINT32_MAX);

        jitter_app.timer_id = jitter_app.loop->timer.set(
            jitter_app.loop, delay_msecs * 1000, 0, cb_delay_timer);

        // Without timer, the packets were kept until the next packet
        if (OV_TIMER_INVALID == jitter_app.timer_id) {
            fprintf(stderr, "Could not delay packets\n");
            return false;
        }

        ov_log_debug("Delaying packets for %" PRIu64 " msecs", delay_msecs);

        return true;

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

static ov_buffer *forward_packet(ov_buffer *buffer) {

    if (!by_chance(configuration.drop_single_packet.probability)) {

        printf("Put into ringbuffer...\n");
        if (ov_ringbuffer_insert(jitter_app.in_packets_buffer, buffer)) {
            buffer = 0;
        }

        if (!delay_sending()) {
            trigger_sending();
        }
    } else {
        printf("Dropping packet...\n");
    }

    return ov_buffer_free(buffer);
}

/*----------------------------------------------------------------------------*/

static bool cb_io(int fd, uint8_t events, void *userdata) {

    UNUSED(userdata);
    UNUSED(events);

    printf("RECV... ");

    ov_buffer *buffer = ov_buffer_create(OV_UDP_PAYLOAD_OCTETS);

    if (0 == buffer) {
        fprintf(stderr, "Out of memory\n");
        return false;
    }

    ssize_t in = read(fd, buffer->start, buffer->capacity);
    printf("Read %i octets ...", (int)in);

    bool retval = false;

    if (in < 0) {

        fprintf(stderr, " Failed: %s\n", strerror(errno));
        usleep(100000);

        retval = true;

    } else {

        buffer->length = (size_t)in;
        buffer = forward_packet(buffer);
    }

    buffer = ov_buffer_free(buffer);

    return retval;
}

/*----------------------------------------------------------------------------*/

static bool register_socket(int s, ov_event_loop *loop) {

    return ov_event_loop_set(
        loop, s, OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE, 0,
        cb_io);
}

/*----------------------------------------------------------------------------*/

static int open_send_socket(struct configuration_t cfg) {

    ov_socket_configuration send_cfg = cfg.send;

    int fd = -1;

    if (UDP == send_cfg.type) {
        printf("SEND: Using UDP ");

        /* Bound to any address of this host: the one of the target is none of
         * them, unless it is this host (or a multicast group) */
        struct sockaddr_storage sa = {0};
        const bool ipv4 = ov_socket_fill_sockaddr_storage(
            &sa, AF_INET, send_cfg.host, send_cfg.port);

        ov_socket_configuration local = {.type = UDP};
        snprintf(local.host, sizeof(local.host), "%s", ipv4 ? "0.0.0.0" : "::");
        fd = ov_socket_create(local, false, 0);
    } else {
        printf("SEND: Using TCP ");
        fd = ov_socket_create(send_cfg, true, 0);
    }

    printf("%s:%" PRIu16 "\n", ov_string_sanitize(send_cfg.host),
           send_cfg.port);

    return fd;
}

/*----------------------------------------------------------------------------*/

/* An IPv6 target (or anything else not IPv4) went unnoticed: every packet
 * was sent nowhere */
static bool initialize_sockaddr_if_udp(ov_socket_configuration send_cfg) {

    if (UDP != send_cfg.type) {
        return true;
    }

    jitter_app.send.dest_len = sizeof(struct sockaddr_in);

    if (ov_socket_fill_sockaddr_storage(&jitter_app.send.dest, AF_INET,
                                        send_cfg.host, send_cfg.port)) {
        return true;
    }

    jitter_app.send.dest_len = sizeof(struct sockaddr_in6);

    return ov_socket_fill_sockaddr_storage(&jitter_app.send.dest, AF_INET6,
                                           send_cfg.host, send_cfg.port);
}

/*----------------------------------------------------------------------------*/

int main(int argc, char const **argv) {

    configuration = parse_arguments(argc, argv);

    jitter_app.in_packets_buffer =
        ov_ringbuffer_create(MAX_PACKETS_TO_BUFFER, free_ov_buffer, 0);

    int listen_socket =
        open_listen_socket(configuration.recv, configuration.multicast);

    jitter_app.send.sd = open_send_socket(configuration);

    bool target_ok = initialize_sockaddr_if_udp(configuration.send);

    if (!target_ok) {
        fprintf(stderr, "Invalid target address %s\n",
                ov_string_sanitize(configuration.send.host));
    }

    jitter_app.loop = get_loop();

    int retval = EXIT_FAILURE;

    if (target_ok && (0 != jitter_app.in_packets_buffer) &&
        (0 != jitter_app.loop) &&
        ov_cond_valid(listen_socket > -1,
                      "Could not open socket for receiving") &&
        register_socket(listen_socket, jitter_app.loop) &&
        ov_cond_valid(jitter_app.send.sd > -1,
                      "Could not open socket for sending") &&
        ov_event_loop_run(jitter_app.loop, OV_RUN_MAX)) {

        retval = EXIT_SUCCESS;
    }

    jitter_app.loop = ov_event_loop_free(jitter_app.loop);

    ov_socket_close(listen_socket);
    jitter_app.send.sd = ov_socket_close(jitter_app.send.sd);

    jitter_app.in_packets_buffer =
        ov_ringbuffer_free(jitter_app.in_packets_buffer);

    return retval;
}

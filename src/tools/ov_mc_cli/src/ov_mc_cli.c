/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include <errno.h>
#include <math.h>
#include <ov_net/ov_socket.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <unistd.h>
#include <ov_net/ov_mc_socket.h>
#include <ov_rtp/ov_rtp_frame.h>
#include <ov_base/ov_string.h>
#include <ov_codec/ov_codec_factory.h>
#include <ov_pcm16s/ov_pcm16_mod.h>

/*----------------------------------------------------------------------------*/

static int recv_socket(char const *mc_group, int port) {

    ov_socket_configuration scfg = {.port = port, .type = UDP};

    size_t max_hostlen = sizeof(scfg.host);

    strncpy(scfg.host, mc_group, max_hostlen);
    scfg.host[max_hostlen - 1] = 0;

    int fd = ov_mc_socket(scfg);

    if (0 > fd)
        return fd;

    /* ov_mc_socket is nonblocking: the receive loop spun with EAGAIN at
     * full CPU load. */
    int flags = fcntl(fd, F_GETFL);

    if ((-1 == flags) || (-1 == fcntl(fd, F_SETFL, flags & ~O_NONBLOCK))) {
        close(fd);
        return -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

static int parse_port(char const *str) {

    /* atoi took e.g. "abc" as 0 and 70000 as 4464 */

    char *end = NULL;
    errno = 0;

    unsigned long port = strtoul(str, &end, 10);

    if ((0 != errno) || (end == str) || (0 != *end) || ('-' == str[0]) ||
        (0 == port) || (port > UINT16_MAX)) {

        fprintf(stderr, "Invalid port: %s\n", str);
        return -1;
    }

    return (int)port;
}

/*----------------------------------------------------------------------------*/

static ov_codec *get_codec(char const *codec_json_str) {

    ov_codec *codec = 0;

    if (ov_ptr_valid(codec_json_str, "No codec given")) {
        ov_value *codec_json =
            ov_value_json_parse(codec_json_str, strlen(codec_json_str), ov_value_config_default(), NULL);
        codec = ov_codec_factory_get_codec_from_value(0, codec_json, 1);
        codec_json = ov_value_free(codec_json);
    }

    if (0 == codec) {

        fprintf(stderr, "Could not create codec for %s\n",
                ov_string_sanitize(codec_json_str));
    }

    return codec;
}

/*----------------------------------------------------------------------------*/

static bool print_rtp_characteristics(ov_rtp_frame const *frame, FILE *out) {

    if (0 == frame) {
        fprintf(stderr, "Received UDP data could not be decoded as RTP");
        return false;
    } else {
        fprintf(out, "SSRC %" PRIu32 "  SEQ  %" PRIu16, frame->expanded.ssrc,
                frame->expanded.sequence_number);
        return true;
    }
}

/*----------------------------------------------------------------------------*/

static bool decode_to_pcm(ov_rtp_frame const *frame, ov_codec *codec,
                          uint8_t *pcm, ssize_t *pcm_octets) {

    if (0 == frame) {
        return false;
    } else if (0 == codec) {
        fprintf(stderr, "Could not decode RTP audio - no codec\n");
        return false;
    } else {

        OV_ASSERT(0 != pcm_octets);

        *pcm_octets =
            ov_codec_decode(codec, frame->expanded.sequence_number,
                            frame->expanded.payload.data,
                            frame->expanded.payload.length, pcm, *pcm_octets);

        if (0 > *pcm_octets) {

            fprintf(stderr, "Decoding RTP payload as Opus audio failed\n");
            return false;
        } else {
            return true;
        }
    }
}

/*----------------------------------------------------------------------------*/

static bool check__plausibility(FILE *out, ov_vad_parameters params,
                                double zero_crossings_hz_ref,
                                double powerlevel_density_db_ref) {

    double zero_crossings_hz = params.zero_crossings_per_sample;
    zero_crossings_hz *= 48000;

    double zero_crossings_diff =
        fabs(zero_crossings_hz - zero_crossings_hz_ref);

    // Powerlevel density
    double powerlevel_density =
        20.0 / log(10.0) * log(params.powerlevel_density_per_sample);

    double powerlevel_diff =
        fabs(powerlevel_density - powerlevel_density_db_ref);

    bool ok = true;

    if (0.001 < zero_crossings_diff) {
        ok = false;
        fprintf(out, "Zero crossing differ too much: %f", zero_crossings_diff);
    }

    if (0.001 < powerlevel_diff) {
        ok = false;
        fprintf(out, "Power levels differ too much: %f", powerlevel_diff);
    }

    if (ok) {
        fprintf(out, "  VAD parameters plausible");
    }

    return ok;
}

/*----------------------------------------------------------------------------*/

static bool print_audio_characteristics(uint8_t *pcm, size_t pcm_octets,
                                        bool detect_voice, ov_vad_config vad,
                                        FILE *out) {

    OV_ASSERT(0 != pcm);

    ov_vad_parameters params = {0};

    ov_pcm_16_get_vad_parameters(pcm_octets / 2, (int16_t *)pcm, &params);

    double powerlevel_density_db =
        20.0 / log(10.0) * log(params.powerlevel_density_per_sample);

    double zero_crossings_hz = params.zero_crossings_per_sample * 48000;

    fprintf(out, "   Powerlevel density %f   zero crossing rate %f Hz",
            powerlevel_density_db, zero_crossings_hz);

    check__plausibility(out, params, zero_crossings_hz, powerlevel_density_db);

    // a ZERO_CROSSINGS of 0 switched the detection off
    if (detect_voice) {

        if (ov_pcm_vad_detected(48000, params, vad)) {

            fprintf(out, "   VOICE detected");

        } else {

            fprintf(out, "   voice NOT DETECTED");
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void sockaddr_address(struct sockaddr *addr, char *target,
                             size_t target_len) {
    switch (addr->sa_family) {
    case AF_INET:

        inet_ntop(AF_INET, &(((struct sockaddr_in *)addr)->sin_addr), target,
                  target_len);
        break;

    case AF_INET6:

        inet_ntop(AF_INET6, &(((struct sockaddr_in6 *)addr)->sin6_addr), target,
                  target_len);
        break;

    default:

        strncpy(target, "unknown", target_len);
        target[target_len - 1] = 0;
        break;
    };
}

/*----------------------------------------------------------------------------*/

static uint16_t sockaddr_port(struct sockaddr *addr) {

    switch (addr->sa_family) {
    // the port was printed in network byte order
    case AF_INET:

        return ntohs(((struct sockaddr_in *)addr)->sin_port);

    case AF_INET6:

        return ntohs(((struct sockaddr_in6 *)addr)->sin6_port);

    default:

        return 0;
    };
}

/*----------------------------------------------------------------------------*/

static void receive_from(int fd, char const *mc_ip, char const *mc_port,
                         ov_codec *codec, bool detect_voice, ov_vad_config vad,
                         FILE *out) {
    // One UDP frame wont exceed 1500 bytes in 'our' ethernet world
    // In linux, it's likely even less than 768 (the minimum required
    // supported UDP frame length - 2000 and we are safe for the near future
    uint8_t buf[2000] = {0};

    struct sockaddr_storage srcaddr = {0};
    socklen_t srcaddr_len = sizeof(srcaddr);

    char srcaddr_str[1000] = {0};

    while (true) {

        // value-result: an address of some other length was cut short
        srcaddr_len = sizeof(srcaddr);

        ssize_t read_octets =
            recvfrom(fd, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&srcaddr,
                     &srcaddr_len);

        if (read_octets >= 0) {
            buf[(size_t)read_octets] = 0;

            ov_rtp_frame *frame = ov_rtp_frame_decode(buf, read_octets);

            // We send frames of length 20ms@48000Hz with 2 bytes per sample
            // -> one frame is 20 * 48000 /1000 * 2 = 960 octets
            // Opus frames are up to 120ms: 5760 samples, which failed with 8000
            uint8_t pcm[2 * 5760] = {0};

            ssize_t pcm_octets = sizeof(pcm);

            sockaddr_address((struct sockaddr *)&srcaddr, srcaddr_str,
                             sizeof(srcaddr_str));

            fprintf(out, "%s:%s  From %s:%" PRIu16 " ",
                    ov_string_sanitize(mc_ip), ov_string_sanitize(mc_port),
                    srcaddr_str, sockaddr_port((struct sockaddr *)&srcaddr));

            if (print_rtp_characteristics(frame, out) &&
                decode_to_pcm(frame, codec, pcm, &pcm_octets)) {
                print_audio_characteristics(pcm, (size_t)pcm_octets,
                                            detect_voice, vad, out);
            }

            fprintf(out, "\n");
            // to a pipe, the lines came late or were lost at the end
            fflush(out);

            frame = ov_rtp_frame_free(frame);

        } else if ((EAGAIN != errno) && (EINTR != errno)) {

            // the error was printed again and again
            fprintf(stderr, "Could not read from socket: %s\n",
                    strerror(errno));
            return;
        }
    }
}

/*----------------------------------------------------------------------------*/

static bool parse_double(char const *str, double *out) {

    /* atof took e.g. "abc" as 0 */

    char *end = NULL;
    errno = 0;

    double value = strtod(str, &end);

    if ((0 != errno) || (end == str) || (0 != *end) || !isfinite(value)) {

        fprintf(stderr, "Invalid number: %s\n", str);
        return false;
    }

    *out = value;
    return true;
}

/*----------------------------------------------------------------------------*/

int main(int argc, char const **argv) {

    bool help = (argc > 1) && ((0 == strcmp(argv[1], "-h")) ||
                               (0 == strcmp(argv[1], "--help")));

    // a POWERLEVEL without ZERO_CROSSINGS, or more, was ignored
    if (help || ((3 != argc) && (5 != argc))) {
        fprintf(help ? stdout : stderr,
                " Multicast test client\n\n"
                " Joins multicast group, tries to decode as RTP/OPUS and "
                " prints audio parameters, i.e. zero crossings  rate and "
                " power density\n"
                " If POWERLEVEL and ZERO_CROSSINGS is given, VAD detection is "
                "tried\n"
                "\n\n"
                "     Usage: %s MULTICAST_IP PORT  [POWERLEVEL "
                "ZERO_CROSSINGS]\n"
                "\n\n",
                argv[0]);

        return help ? EXIT_SUCCESS : EXIT_FAILURE;

    } else {
        bool detect_voice = !(argc < 5);

        ov_vad_config vad_config = {0};

        if (detect_voice) {

            double powerlevel = 0;
            double zero_crossings = 0;

            if (!parse_double(argv[3], &powerlevel) ||
                !parse_double(argv[4], &zero_crossings))
                return EXIT_FAILURE;

            vad_config.powerlevel_density_threshold_db = powerlevel;
            vad_config.zero_crossings_rate_threshold_hertz = zero_crossings;
        }

        int port = parse_port(argv[2]);
        if (0 > port)
            return EXIT_FAILURE;

        int recv_fd = recv_socket(argv[1], port);
        ov_codec *codec = get_codec(OV_INTERNAL_CODEC);

        int retval = EXIT_FAILURE;

        if (0 > recv_fd) {
            fprintf(stderr, "Could not open socket: %s\n", strerror(errno));

        } else {
            receive_from(recv_fd, argv[1], argv[2], codec, detect_voice,
                         vad_config, stdout);
            close(recv_fd);
            // the loop ends on errors only
        }

        codec = ov_codec_free(codec);

        return retval;
    }
}

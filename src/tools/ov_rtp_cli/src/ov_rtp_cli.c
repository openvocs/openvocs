/***

  Copyright   2018, 2020    German Aerospace Center DLR e.V.
                            German Space Operations Center (GSOC)

  Licensed under the Apache License, Version 2.0 (the "License");
  you may not use this file except in compliance with the License.
  You may obtain a copy of the License at

  http://www.apache.org/licenses/LICENSE-2.0

  Unless required by applicable law or agreed to in writing, software
  distributed under the License is distributed on an "AS IS" BASIS,
  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
  See the License for the specific language governing permissions and
  limitations under the License.

  This file is part of the openvocs project. http://openvocs.org

***/
/**

  This is a test client for sending/receiving RTP streams.
  It will function in one of 3 modes:

  - PCM  GENERATION: Generates PCM data and sends it as RTP to some socket -
                     default if no other mode is selected
  - FILE GENERATION: Loops over content of a file and sends it as RTP to some
                     socket - triggered by switch -a
  - FILE OUTPUT: Receives RTP frames and writes the payload to a file -
                 triggered by switch -o

  See parse_command_line_args of a thorough list of possible command line
  switches / arguments.

  \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
  \date               2018-09-03

  \ingroup            empty

  \brief              empty

  TODO:
     - Remove output / Toggle output via --verbose
     - Debug missing samples (~ 50% )

 **/
/*---------------------------------------------------------------------------*/
#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <unistd.h>

#include <ov_base/ov_utils.h>

#include <ov_base/ov_registered_cache.h>
#include <ov_rtp/ov_rtp_frame.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utils.h>

#include "ov_rtp_client.h"
#include "ov_rtp_client_opt.h"
#include <ov_value/ov_config_log.h>
#include <ov_codec/ov_codec_factory.h>

/*---------------------------------------------------------------------------*/

#define max(a, b)                                                              \
    ({                                                                         \
        __typeof__(a) _a = (a);                                                \
        __typeof__(b) _b = (b);                                                \
        _a > _b ? _a : _b;                                                     \
    })

/*----------------------------------------------------------------------------*/

static void setup_logging(void) {

    /* The log files were /tmp/rtp_cli.log_<pid>: a name anybody could
     * create before, e.g. as a link to a file of the user, which the log
     * appended to. They go to a directory only the user can access. */

    char dir[] = "/tmp/rtp_cli.log.XXXXXX";

    char cfg[1024] = {0};

    if (0 == mkdtemp(dir)) {

        fprintf(stderr, "Could not create log directory: %s - log to console\n",
                strerror(errno));
        return;
    }

    int retval = snprintf(cfg, sizeof(cfg),
                          "{"
                          "\"systemd\" : true,"
                          "\"file\" : {"
                          "\"file\" : \"%s/rtp_cli.log\","
                          "\"messages_per_file\" : 10000,"
                          "\"num_files\" : 4"
                          "}"
                          "}",
                          dir);

    ov_value *jcfg = 0;

    if ((0 < retval) && ((size_t)retval < sizeof(cfg))) {
        jcfg = ov_value_json_parse(cfg, ov_string_len(cfg), ov_value_config_default(), NULL);
    }

    if ((0 == jcfg) || (!ov_config_log_from_value(jcfg))) {

        fprintf(stderr, "Could not setup logging - log to console\n");

    } else {

        fprintf(stdout, "Logging to %s/rtp_cli.log\n", dir);
    }

    jcfg = ov_value_free(jcfg);
}

/******************************************************************************
 *                              DEFAULT SETTINGS
 ******************************************************************************/

static const ov_rtp_client_parameters default_client_parameters = {

    .mode = SEND,

    .debug = true,

    .multicast_group = 0,

    /* 0: 127.0.0.1 to receive, 0.0.0.0 to send, see default_local_if */
    .local_if = 0,
    .local_port = 0,
    .remote_if = "127.0.0.1",
    .remote_port = 55555,

    .max_jitter_usec = 0,
    .ssrc_id = 12345,
    .sequence_number = 0,

};

/*----------------------------------------------------------------------------*/

static const ov_rtp_client_audio_parameters default_audio_parameters = {
    .general_config.sample_rate_hertz = 48000,
    .general_config.frame_length_usecs = 20 * 1000,
    .send.type = OV_SINUSOIDS,
    .send.sinusoids.frequency_hertz = 4000,
    .codec_name = "opus",
};

/******************************************************************************
 *                      COMMAND LINDE ARGUMENT HANDLING
 ******************************************************************************/

/**
 * Receiving listens on the loopback only, unless told otherwise.
 * Sending binds to any interface, otherwise no other host could be reached.
 */
static char const *default_local_if(operation_mode mode) {

    return (RECEIVE == mode) ? "127.0.0.1" : "0.0.0.0";
}

/*----------------------------------------------------------------------------*/

static bool parse_number(char opt, char const *arg, uint64_t min, uint64_t max,
                         uint64_t *out) {

    bool ok = false;
    uint64_t value = ov_string_to_uint32(arg, &ok);

    if ((!ok) || (value < min) || (value > max)) {

        fprintf(stderr,
                "Invalid value for -%c: '%s' - expected a number "
                "between %" PRIu64 " and %" PRIu64 "\n",
                opt, arg, min, max);
        return false;
    }

    *out = value;
    return true;
}

/*----------------------------------------------------------------------------*/

/**
 * @return false on an invalid command line. Exits (0) after printing the help.
 */
static bool parse_command_line_args(int argc, char **argv,
                                    ov_rtp_client_parameters *cp,
                                    ov_rtp_client_audio_parameters *ap) {

    const size_t num_opts = ov_rtp_client_opt_size();

    /* The array of options must end with an entry of 0 */
    struct option *longoptions = calloc(num_opts + 1, sizeof(struct option));

    char *optstring = calloc(1, num_opts * 2 + 1);
    size_t optstring_index = 0;

    if ((0 == longoptions) || (0 == optstring)) {
        fprintf(stderr, "Out of memory\n");
        goto error;
    }

    for (size_t i = 0; i < num_opts; ++i) {

        struct option opt = {
            .name = OV_RTP_CLIENT_OPTIONS[i].lopt,
            .flag = 0,
            .val = OV_RTP_CLIENT_OPTIONS[i].sopt,
        };

        optstring[optstring_index++] = OV_RTP_CLIENT_OPTIONS[i].sopt;

        if (OV_RTP_CLIENT_OPTIONS[i].arg_required) {

            optstring[optstring_index++] = ':';
            opt.has_arg = required_argument;
        }

        longoptions[i] = opt;
    }

    optstring[optstring_index] = 0;

    int c = 0;
    int index = -1;
    uint64_t value = 0;

    /* Options selecting the mode - only one of them makes sense */
    size_t num_mode_options = 0;

    while (-1 !=
           (c = getopt_long(argc, argv, optstring, longoptions, &index))) {
        switch (c) {

        case OPT_HELP:

            ov_rtp_client_print_help(stdout);
            free(longoptions);
            free(optstring);
            exit(EXIT_SUCCESS);

        case OPT_RHOST:

            cp->remote_if = optarg;
            break;

        case OPT_RPORT:
            /* RTCP is sent to the port + 1 */
            if (!parse_number(c, optarg, 1, UINT16_MAX - 1, &value))
                goto error;
            cp->remote_port = (uint16_t)value;
            break;

        case OPT_LISTENIF:
            cp->local_if = optarg;
            if (0 != cp->multicast_group) {
                fprintf(stderr,
                        "BEWARE: Multicast is going to be used - if you "
                        "select a specific local interface (%s), multicast "
                        "might not be receivable.\nIf in doubt, don't set "
                        "the local interface\n",
                        cp->local_if);
            }
            break;

        case OPT_LPORT:
            /* RTCP is bound to the port + 1 */
            if (!parse_number(c, optarg, 0, UINT16_MAX - 1, &value))
                goto error;
            cp->local_port = (uint16_t)value;
            break;

        case OPT_INTERVAL:
            if (!parse_number(c, optarg, 1000, UINT16_MAX, &value))
                goto error;
            ap->general_config.frame_length_usecs = value;
            break;

        case OPT_JITTER:
            if (!parse_number(c, optarg, 0, UINT16_MAX, &value))
                goto error;
            cp->max_jitter_usec = (int64_t)value;
            break;

        case OPT_SAMPLERATE:
            if (!parse_number(c, optarg, 1, 192000, &value))
                goto error;
            ap->general_config.sample_rate_hertz = value;
            break;

        case OPT_CODEC:
            ap->codec_name = optarg;
            break;

        case OPT_TONEFREQ:
            if (!parse_number(c, optarg, 0, UINT16_MAX, &value))
                goto error;
            ap->send.sinusoids.frequency_hertz = value;
            break;

        case OPT_WOBBLEFREQ:
            if (!parse_number(c, optarg, 0, UINT16_MAX, &value))
                goto error;
            ap->send.sinusoids.wobble.frequency_disp_hertz = value;
            break;

        case OPT_WOBBLEPERIOD:
            if (!parse_number(c, optarg, 0, UINT16_MAX, &value))
                goto error;
            ap->send.sinusoids.wobble.period_secs = value;
            break;

        case OPT_SSID:
            if (!parse_number(c, optarg, 0, UINT32_MAX, &value))
                goto error;
            cp->ssrc_id = (uint32_t)value;
            break;

        case OPT_PAYLOAD_TYPE:
            /* 7 bit in the RTP header */
            if (!parse_number(c, optarg, 0, 127, &value))
                goto error;
            cp->payload_type = (uint8_t)value;
            break;

        case OPT_OUTPUTFILE:
            ++num_mode_options;
            cp->mode = RECEIVE;
            ap->receive.file_name = optarg;
            break;

        case OPT_INPUTFILE:
            ++num_mode_options;
            cp->mode = SEND;
            ap->send.type = OV_FROM_FILE;
            ap->send.file.file_name = optarg;
            ap->send.file.codec_config = 0;
            break;

        case OPT_SEND_SDES:

            /* the CNAME of an RTCP SDES is 255 octets at most */
            if ((0 == optarg[0]) || (255 < strlen(optarg))) {
                fprintf(stderr,
                        "Invalid value for -%c: expected 1 to 255 "
                        "characters\n",
                        c);
                goto error;
            }
            cp->sdes = optarg;
            break;

        case OPT_MULTICAST:

            if (default_client_parameters.local_if != cp->local_if) {
                fprintf(stderr,
                        "Warning: Interface to bind to (%s) might prevent "
                        "receiving multicast - don't set local interface "
                        "in case of troubles\n",
                        cp->local_if);
            }
            cp->multicast_group = optarg;
            break;

        default:
            fprintf(stderr, "Invalid command line - see -h\n");
            goto error;
        };
    };

    if (optind < argc) {
        fprintf(stderr, "Unexpected argument '%s' - see -h\n", argv[optind]);
        goto error;
    }

    if (1 < num_mode_options) {
        fprintf(stderr, "Only one of -a and -o can be used\n");
        goto error;
    }

    if (0 == cp->local_if) {
        cp->local_if = default_local_if(cp->mode);
    }

    free(longoptions);
    free(optstring);

    return true;

error:

    free(longoptions);
    free(optstring);

    return false;
}

/*---------------------------------------------------------------------------*/

int main(int argc, char *argv[]) {

    ov_rtp_client *client = 0;

    int retval = EXIT_SUCCESS;

    ov_rtp_client_parameters client_parameters = default_client_parameters;
    ov_rtp_client_audio_parameters audio_parameters = default_audio_parameters;

    if (!parse_command_line_args(argc, argv, &client_parameters,
                                 &audio_parameters)) {
        fprintf(stderr, "Could not parse command line\n");
        goto error;
    }

    setup_logging();

    ov_rtp_frame_enable_caching(100);
    ov_buffer_enable_caching(100);

    fprintf(stdout, "Client configuration:\n");
    ov_rtp_client_parameters_print(stdout, &client_parameters, 4);
    ov_rtp_client_audio_parameters_print(stdout, &audio_parameters, 4);
    fprintf(stdout, "\n");

    client = ov_rtp_client_create(&client_parameters, &audio_parameters);

    fprintf(stdout, "\nStarting Client:\n");
    ov_rtp_client_print(stdout, client, 4);

    if (0 == client) {

        fprintf(stderr, "Could not create client\n");
        goto error;
    }

    ov_rtp_client_run(client);

    goto finish;

error:

    retval = EXIT_FAILURE;

finish:

    ov_rtp_client_free(client);

    ov_registered_cache_free_all();

    ov_codec_factory_free(0);

    return retval;
}

/*----------------------------------------------------------------------------*/

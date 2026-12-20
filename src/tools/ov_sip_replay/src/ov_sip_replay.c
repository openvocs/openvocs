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
        @author         Michael J. Beer

        ------------------------------------------------------------------------
*/
#include <errno.h>
#include <ov_base/ov_buffer.h>
#include <ov_net/ov_socket.h>
#include <ov_base/ov_utils.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

FILE *outstream = 0;
FILE *err_outstream = 0;

/*----------------------------------------------------------------------------*/

typedef enum { SND, RCV, INVALID } State;

State state_to_replay = RCV;

/*----------------------------------------------------------------------------*/

static int print_timestamp_nocheck(FILE *msg_out) {

    struct timespec ts = {0};

    if (!timespec_get(&ts, TIME_UTC)) {
        return -1;
    }

    struct tm broken_down_time = {0};

    if (0 == gmtime_r(&ts.tv_sec, &broken_down_time)) {
        return -1;
    }

    char time_str[25] = {0};

    if (!strftime(time_str, sizeof(time_str), "%FT%T", &broken_down_time)) {
        return -1;
    }

    return fprintf(msg_out, "%s.%.6ldZ", time_str, ts.tv_nsec / 1000);
}

/*----------------------------------------------------------------------------*/

static void print_to(FILE *out, char const *msg, ...)
    __attribute__((format(printf, 2, 3)));

static void print_to(FILE *out, char const *msg, ...) {

    va_list args;
    va_start(args, msg);

    print_timestamp_nocheck(out);
    fprintf(out, "   -   ");
    vfprintf(out, msg, args);

    va_end(args);
}

#define print(...) print_to(outstream, __VA_ARGS__)
#define printerr(...) print_to(err_outstream, __VA_ARGS__)

// static void print(char const *msg, ...) {
//     va_list args;
//     va_start(args, msg);
//     print_to(outstream, msg, args);
//     va_end(args);
// }
//
// static void printerr(char const *msg, ...) {
//     va_list args;
//     va_start(args, msg);
//     print_to(err_outstream, msg, args);
//     va_end(args);
// }

/*----------------------------------------------------------------------------*/

static char const *state_to_str(State state) {
    switch (state) {
    case SND:
        return "SND";
    case RCV:
        return "RCV";
    default:
        return "INVALID";
    }
}

/*----------------------------------------------------------------------------*/

/* End of the input reached. The program exited at EOF (with success
 * even for a read error) and did not send the message read so far. */
static bool input_eof = false;

static int get_char(FILE *input) {
    int i = fgetc(input);

    if (EOF == i) {

        if (ferror(input)) {
            printerr("During reading: %s\n", strerror(errno));
            exit(EXIT_FAILURE);
        }

        input_eof = true;
    }

    return i;
}

/*----------------------------------------------------------------------------*/

static unsigned char line[10000] = {0};

// Always points to end of string insofar as line[line_len] = 0 is the
// terminal zero == first char following message
static size_t line_len = 0;

static size_t max_line_len = sizeof(line) / sizeof(line[0]);

#define CR '\r'
#define LF '\n'

static size_t read_line(FILE *input) {
    // in here, always points to the NEXT slot to write to
    size_t i = 0;

    int c = get_char(input);
    while ((c != 0) && (c != EOF)) {

        /* One slot is kept for the terminal zero: a line of exactly
         * max_line_len chars wrote the zero behind the buffer */
        if (i + 1 >= max_line_len) {
            printerr("Line way too long - surpassing maximum chars of %zu\n",
                     max_line_len - 1);
            exit(EXIT_FAILURE);
        }

        line[i++] = (unsigned char)c;
        if (c == LF) {
            break;
        } else {
            c = get_char(input);
        }
    };

    line[i] = 0;
    line_len = i;

    // printerr("Got line '%s'\n", line);

    return i;
}

/*----------------------------------------------------------------------------*/

static State line_to_state(void) {
    bool digits_found = false;

    size_t i = 0;
    while (i < line_len) {
        if (0 != strchr("0123456789", line[++i])) {
            digits_found = true;
        } else {
            break;
        }
    }

    if (!digits_found) {
        printerr("No digits found in %s\n", line);
        return INVALID;
    }

    printerr("Digits in %s\n", line);
    // Now should come a string like <XXX>\n

    // So we require at least 6 more chars, and next char should be a '<'
    if (((i + 5) > line_len) || (line[i] != '<')) {
        printerr(
            "After digits: Line too short or '<' missing: %s  - %c should be "
            "'<'\n",
            line, line[i]);
        return INVALID;
    }

    printerr("After digits: Line long enough and '<' found: %s\n", line);

    if (line[i + 1] == 'S') {
        // So the line is either invalid or SND
        if ((line[i + 2] == 'N') && (line[i + 3] == 'D') &&
            (line[i + 4] == '>')) {
            return SND;
        } else {
            return INVALID;
        }

    } else if (line[i + 1] == 'R') {
        // So the line is either invalid or RCV
        if ((line[i + 2] == 'C') && (line[i + 3] == 'V') &&
            (line[i + 4] == '>')) {
            return RCV;
        } else {
            return INVALID;
        }

    } else {
        // Other garbage
        return INVALID;
    }
}

/*----------------------------------------------------------------------------*/

/* The line which ended a message is the first one of the next header, it is
 * still in the line buffer. It was read over: of two messages received one after
 * the other the second one was lost. */
static bool line_pending = false;

static State skip_header(FILE *input) {
    State state = INVALID;

    while (line_pending || !input_eof) {
        size_t len = line_pending ? line_len : read_line(input);
        line_pending = false;

        // Check if we can skip the line - We can skip anything that does not
        // end in CR LF

        if ((len > 1) && (CR == line[len - 2]) && (LF == line[len - 1])) {
            printerr("Detected start of %s message\n", state_to_str(state));
            return state;
        } else {
            state = line_to_state();
        }

        printerr("Skipped %s - state is %s\n", line, state_to_str(state));
        line[0] = 0;
        line_len = 0;
    }

    return INVALID;
}

/*----------------------------------------------------------------------------*/

static ov_buffer *get_next_message(FILE *input, char *first_line) {

    State state = INVALID;
    while (state != state_to_replay) {

        // all messages read
        if (input_eof && !line_pending)
            return 0;

        state = skip_header(input);

        printerr("get_next_message: Got a %s message\n", state_to_str(state));
    }

    // Now the next line is already in the line - buffer
    printerr("get_next_message: Creating message to send...\n\n\n");

    /* The message was collected in an array of 1 MB on the stack without
     * any check of its size: a longer one overflowed the stack. */
    ov_buffer *buf = ov_buffer_create(4096);

    if (!buf) {
        printerr("Out of memory\n");
        exit(EXIT_FAILURE);
    }

    if (0 != first_line) {
        memcpy(first_line, line, line_len);
        first_line[line_len] = 0;
    }

    while ((line_len > 1) && (CR == line[line_len - 2]) &&
           (LF == line[line_len - 1])) {

        if (!ov_buffer_push(buf, line, line_len)) {
            printerr("Out of memory\n");
            exit(EXIT_FAILURE);
        }

        line[0] = 0;
        line_len = 0;

        // the last message of the input ends at EOF
        if (input_eof)
            break;

        read_line(input);
        line_pending = (0 < line_len);
    }

    // (only the one which ended the loop, the others are within the message)
    if ((line_len > 1) && (CR == line[line_len - 2]) &&
        (LF == line[line_len - 1]))
        line_pending = false;

    return buf;
}

/*----------------------------------------------------------------------------*/

int main(int argc, char *argv[]) {
    outstream = stdout;
    err_outstream = stderr;

    char const *input_file = "STDIN";
    FILE *input = stdin;

    uint32_t delay_secs = 5;
    bool wait_for_key_pressed = false;

    ov_socket_configuration server = {
        .host = "127.0.0.1",
        .port = 1111,
        .type = TCP,
    };

    bool help = (argc > 1) && ((0 == strcmp(argv[1], "-h")) ||
                               (0 == strcmp(argv[1], "--help")));

    /* Accepted: IP PORT, INPUT-FILE IP PORT or INPUT-FILE IP PORT -k.
     * Others were taken anyhow, e.g. -x as -k, -k with less arguments
     * ignored, more arguments ignored. */
    bool invalid = (argc < 3) || (argc > 5) ||
                   ((argc == 5) && (0 != strcmp(argv[4], "-k")));

    if (help || invalid) {

        FILE *out = help ? stdout : stderr;

        fprintf(
            out,
            "\n\n\n"
            "Replay a a SIP serde log.\n Reads in such a log, recreates the "
            "SIP requests logged and sends them to a TCP destination. "
            "Waits %" PRIu32 " seconds between two SIP requests\n\n\n",
            delay_secs);

        fprintf(out, " USAGE:\n\n");
        fprintf(out, "    %s [INPUT-FILE] IP PORT\n\n", argv[0]);
        fprintf(out, "    %s INPUT-FILE IP PORT -k\n\n", argv[0]);
        fprintf(out,
                "    INPUT-FILE the file to read log from. If not given or "
                "-, STDIN is used\n");
        fprintf(out, "    -k wait for key being pressed before sending next "
                     "message\n");
        fprintf(out, "    IP / PORT TCP server socket to connect to\n");

        exit(help ? EXIT_SUCCESS : EXIT_FAILURE);

    } else {
        if (argc > 4) {
            wait_for_key_pressed = true;
        }

        if ((argc > 3) && (0 != strcmp(argv[1], "-"))) {
            input_file = argv[1];
            input = fopen(input_file, "r");
        }
    }

    if (0 == input) {
        printerr("Could not open %s: %s\n", input_file, strerror(errno));
        exit(EXIT_FAILURE);
    }

    // the key pressed would be read from the log
    if (wait_for_key_pressed && (stdin == input)) {
        printerr("-k needs some INPUT-FILE, not STDIN\n");
        exit(EXIT_FAILURE);
    }

    char const *host = (argc == 3) ? argv[1] : argv[2];
    char const *port = (argc == 3) ? argv[2] : argv[3];

    // a host too long was not terminated
    if (strlen(host) >= sizeof(server.host)) {
        printerr("Host too long: %s\n", host);
        exit(EXIT_FAILURE);
    }

    strncpy(server.host, host, sizeof(server.host) - 1);

    // atoi took e.g. "abc" as 0 and 70000 as 4464
    char *end = NULL;
    errno = 0;
    unsigned long port_number = strtoul(port, &end, 10);

    if ((0 != errno) || (end == port) || (0 != *end) || ('-' == port[0]) ||
        (0 == port_number) || (port_number > UINT16_MAX)) {
        printerr("Invalid port: %s\n", port);
        exit(EXIT_FAILURE);
    }

    server.port = (uint16_t)port_number;

    ov_socket_error serr = {0};
    int send_fd = ov_socket_create(server, true, &serr);

    if (0 > send_fd) {
        printerr("Could not connect to %s:%" PRIu16 "  - %s\n", server.host,
                 server.port, strerror(serr.err));
        exit(EXIT_FAILURE);
    }

    print("Reading from %s\n", input_file);
    print("Sending to %s:%" PRIu16 "\n", server.host, server.port);

    if (wait_for_key_pressed) {
        print("Next message on key press\n");
    } else {
        print("Next message after %" PRIu32 " secs\n", delay_secs);
    }

    char first_line[10000] = {0};
    size_t first_line_capacity = sizeof(first_line) / sizeof(first_line[0]);

    ov_buffer *message = get_next_message(input, first_line);

    while (0 != message) {
        if (wait_for_key_pressed) {
            getc(stdin);
        } else {
            sleep(delay_secs);
        }

        print("Sending '%s'\n", first_line);
        memset(first_line, 0, first_line_capacity);

        ssize_t written = 0;
        size_t to_write_len = message->length;
        void *to_write = message->start;

        while (to_write_len > 0) {

            // a peer which closed the connection killed us with SIGPIPE
            written = send(send_fd, to_write, to_write_len, MSG_NOSIGNAL);

            if (written > -1) {

                /* The rest to go was printed, after it was advanced, with
                 * write between buffered prints: what was sent */
                fprintf(stdout, "---\n");
                fwrite(to_write, 1, (size_t)written, stdout);
                fprintf(stdout, "---\n");
                fflush(stdout);

                to_write = to_write + (size_t)written;
                to_write_len -= (size_t)written;
                printerr("Wrote %zd bytes - %zu to go...\n", written,
                         to_write_len);

            } else if (EINTR != errno) {

                // the next messages went nowhere and we exited with success
                printerr("Could not write: %s\n", strerror(errno));
                message = ov_buffer_free(message);
                close(send_fd);
                if (stdin != input)
                    fclose(input);
                exit(EXIT_FAILURE);
            }
        }

        message = ov_buffer_free(message);
        message = get_next_message(input, first_line);
    }

    close(send_fd);

    if (stdin != input)
        fclose(input);
    input = 0;

    return EXIT_SUCCESS;
}

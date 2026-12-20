/*
 * (C) 2018 German Aerospace Center DLR e.V.,
 * German Space Operations Center (GSOC)
 *
 * All rights reserved.
 *
 * Redistribution  and use in source and binary forms, with or with‐
 * out modification, are permitted provided that the following  con‐
 * ditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above  copy‐
 * right  notice,  this  list  of  conditions and the following dis‐
 * claimer in the documentation and/or other materials provided with
 * the distribution.
 *
 * 3.  Neither the name of the copyright holder nor the names of its
 * contributors may be used to endorse or promote  products  derived
 * from this software without specific prior written permission.
 *
 * THIS  SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBU‐
 * TORS "AS IS" AND ANY EXPRESS OR  IMPLIED  WARRANTIES,  INCLUDING,
 * BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND
 * FITNESS FOR A PARTICULAR PURPOSE  ARE  DISCLAIMED.  IN  NO  EVENT
 * SHALL  THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DI‐
 * RECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR  CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE
 * GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS IN‐
 * TERRUPTION)  HOWEVER  CAUSED  AND  ON  ANY  THEORY  OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING  NEGLI‐
 * GENCE  OR  OTHERWISE)  ARISING  IN ANY WAY OUT OF THE USE OF THIS
 * SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
/**
 * @author Michael J. Beer
 */

/*----------------------------------------------------------------------------*/

#include <errno.h>
#include <fcntl.h>
#include <ov_base/ov_utils.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <ov_rtp/ov_rtp_frame.h>
#include <ov_codec/ov_codec_factory.h>
#include <ov_codec/ov_codec_pcm16_signed.h>

#include "ov_rtp_client_receive.h"

/******************************************************************************
 *                                IO CALLBACKS
 ******************************************************************************/

/**
 * Octets to decode a payload to: the frame length expected, but a frame of
 * another length is decoded as well (it was dropped by pcm16), up to the
 * longest of the codecs with frames or twice the payload (G.711).
 */
static size_t decode_capacity(size_t frame_length_usecs,
                              size_t payload_length) {

    size_t capacity =
        frame_length_usecs * OV_DEFAULT_SAMPLERATE / 1000000 * sizeof(int16_t);

    if (capacity < OV_CODEC_MAX_RESAMPLED_OCTETS)
        capacity = OV_CODEC_MAX_RESAMPLED_OCTETS;

    if (capacity < 2 * payload_length)
        capacity = 2 * payload_length;

    return capacity;
}

/*----------------------------------------------------------------------------*/

static bool receive_udp_handler(int fd, uint8_t events, void *userdata) {

    UNUSED(events);

    ov_rtp_frame *frame = 0;
    uint8_t *pcm = 0;

    ov_rtp_client *client = userdata;

    OV_ASSERT(0 != client);
    OV_ASSERT(RECEIVE == client->mode);

    /* Any datagram is read, an empty one as well: one left in the socket
     * was signalled again, forever. The datagram was read into an ov_buffer
     * whose memory was replaced (and leaked) for every frame. */
    static uint8_t datagram[UINT16_MAX + 1];

    ssize_t received = recv(fd, datagram, sizeof(datagram), 0);

    if (0 > received) {

        if ((EAGAIN != errno) && (EWOULDBLOCK != errno) && (EINTR != errno)) {
            fprintf(stderr, "Failed during reading from socket: %s\n",
                    strerror(errno));
        }
        goto error;
    }

    ov_codec *codec = client->codec;

    if (0 == codec) {

        fprintf(stderr, "No codec set - aborting\n");
        goto error;
    }

    frame = ov_rtp_frame_decode(datagram, (size_t)received);

    if (!frame) {

        fprintf(stderr, "Received NON-RTP\n");
        goto error;

    } else if (client->debug) {

        fprintf(stdout, "Received RTP frame\n");
    }

    ov_rtp_frame_expansion *exp = &frame->expanded;

    /* Our sender repeats its first packet, 5 times the same audio */
    if (client->receive.started &&
        (client->receive.last_sequence_number == exp->sequence_number) &&
        (client->receive.last_timestamp == exp->timestamp) &&
        (client->receive.last_ssrc == exp->ssrc)) {
        goto error;
    }

    uint16_t expected_sequence_number =
        (uint16_t)(1 + client->receive.last_sequence_number);

    if (client->receive.started &&
        (expected_sequence_number != exp->sequence_number)) {
        fprintf(stderr,
                "Frame drop encountered, expected %" PRIu16 "   got %" PRIu16
                "\n",
                expected_sequence_number, exp->sequence_number);
    }

    client->receive.started = true;
    client->receive.last_sequence_number = (uint16_t)exp->sequence_number;
    client->receive.last_timestamp = exp->timestamp;
    client->receive.last_ssrc = exp->ssrc;

    if ((0 == exp->payload.data) || (0 == exp->payload.length)) {
        goto error;
    }

    const size_t capacity = decode_capacity(
        client->audio.general_config.frame_length_usecs, exp->payload.length);

    pcm = calloc(1, capacity);

    if (0 == pcm) {
        fprintf(stderr, "Out of memory\n");
        goto error;
    }

    int32_t bytes_to_write =
        ov_codec_decode(codec, exp->sequence_number, exp->payload.data,
                        exp->payload.length, pcm, capacity);

    exp = 0;

    if (0 >= bytes_to_write) {
        ov_log_error("Could not decode RTP payload");
        goto error;
    }

    size_t written =
        client->receive.output_pcm(client, pcm, (size_t)bytes_to_write);

    if ((size_t)bytes_to_write != written) {
        fprintf(stderr, "Could not write entire data to target\n");
    }

error:

    if (frame) {
        frame = frame->free(frame);
    }

    free(pcm);

    /* We want to continue reading nevertheless! */
    return true;
}

/*----------------------------------------------------------------------------*/

static size_t output_to_file(ov_rtp_client *client, uint8_t *pcm,
                             size_t length_bytes) {
    ov_buffer *buffer = 0;
    size_t bytes_written = 0;

    OV_ASSERT(0 != client);
    OV_ASSERT(-1 < client->receive.file.fd);

    ov_codec *codec = client->receive.file.codec;

    if ((0 == codec) || (0 == pcm) || (0 == length_bytes)) {
        goto error;
    }

    buffer = ov_buffer_create(length_bytes);

    if (0 == buffer) {
        goto error;
    }

    int32_t encoded_bytes = ov_codec_encode(codec, pcm, length_bytes,
                                            buffer->start, buffer->capacity);

    buffer->length = (0 > encoded_bytes) ? 0 : (size_t)encoded_bytes;

    if (0 == buffer->length) {
        ov_log_error("Could not encode received pcm");
        goto error;
    }

    /* write returned -1 as SIZE_MAX, and may write less than asked for */
    while (bytes_written < buffer->length) {

        ssize_t written =
            write(client->receive.file.fd, buffer->start + bytes_written,
                  buffer->length - bytes_written);

        if ((0 > written) && (EINTR == errno)) {
            continue;
        }

        if (0 >= written) {
            fprintf(stderr, "Could not write to file: %s\n", strerror(errno));
            break;
        }

        bytes_written += (size_t)written;
    }

    /* The caller compares to the PCM octets */
    if (bytes_written == buffer->length) {
        bytes_written = length_bytes;
    }

error:

    if (0 != buffer) {
        buffer = ov_buffer_free(buffer);
    }

    OV_ASSERT(0 == buffer);

    return bytes_written;
}

/******************************************************************************
 *                              SETUP FUNCTIONS
 ******************************************************************************/

static bool setup_write_to_file(ov_rtp_client *client) {
    int fd = -1;

    OV_ASSERT(0 != client);
    OV_ASSERT(RECEIVE == client->mode);

    char const *file_name = client->audio.receive.file_name;

    if (0 == file_name) {
        ov_log_error("no filename given");
        goto error;
    }

    /* Without O_TRUNC, the end of a longer file was kept after the PCM */
    fd = open(file_name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
              S_IRUSR | S_IWUSR);

    if (0 > fd) {
        fprintf(stderr, "Could not open file %s: %s\n", file_name,
                strerror(errno));
        goto error;
    }

    ov_value *codec_parameters = ov_value_object();

    if ((0 == codec_parameters) ||
        (!ov_codec_parameters_set_sample_rate_hertz(
            codec_parameters,
            client->audio.general_config.sample_rate_hertz))) {
        codec_parameters = ov_value_free(codec_parameters);
        goto error;
    }

    char const *CODEC_NAME = ov_codec_pcm16_signed_id();

    /* client->send is in a union with client->receive */
    client->receive.file.codec =
        ov_codec_factory_get_codec(0, CODEC_NAME, 0, codec_parameters);

    codec_parameters = ov_value_free(codec_parameters);

    if (0 == client->receive.file.codec) {
        fprintf(stderr, "Could not find codec for %s\n", CODEC_NAME);
        goto error;
    }

    client->receive.file.fd = fd;
    client->receive.output_pcm = output_to_file;

    return true;

error:

    if (-1 < fd)
        close(fd);

    return false;
}

/******************************************************************************
 *                              PUBLIC FUNCTIONS
 ******************************************************************************/

bool setup_receiving_client(ov_rtp_client *client, ov_rtp_client_parameters *cp,
                            ov_rtp_client_audio_parameters *ap) {
    if (ov_ptr_valid(client, "No client (0 pointer) given") &&
        ov_ptr_valid(cp, "No client parameters (0 pointer) given") &&
        ov_ptr_valid(ap, "No audio parameters (0 pointer) given") &&
        ov_cond_valid(RECEIVE == client->mode, "Client not in receive mode")) {
        /* Was ignored: a file that could not be opened was a
         * crash with the first frame (output_pcm of 0) */
        if (!setup_write_to_file(client)) {
            return false;
        }

        if (!client->event->callback.set(client->event, client->udp_socket,
                                         OV_EVENT_IO_IN, client,
                                         receive_udp_handler)) {
            fprintf(stderr, "Could not listen for RTP\n");
            return false;
        }

        return true;

    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

void shutdown_receiving_client(ov_rtp_client *client) {
    OV_ASSERT(RECEIVE == client->mode);

    if (0 == client->receive.output_pcm)
        return;

    if (-1 < client->receive.file.fd) {
        close(client->receive.file.fd);
        client->receive.file.fd = -1;
    }

    if (0 != client->receive.file.codec) {
        client->receive.file.codec = ov_codec_free(client->receive.file.codec);
    }
}

/*----------------------------------------------------------------------------*/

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
*/
#include "ov_format_ogg_internal.h"

char const *OV_FORMAT_OGG_TYPE_STRING = "ogg";

/*****************************************************************************
  ov_format_ogg
 ****************************************************************************/

static void *impl_create_data(ov_format *f, void *options) {

    /* The defaults of writing are not used for reading: that would read
     * only the stream with the serial number of the default. Without
     * options, the first stream is read.
     *
     * Each stream written without options gets a random serial number:
     * streams which are chained (two recordings one after the other) need
     * serial numbers of their own (RFC 3533). */

    ov_format_ogg_options default_options = {

        .chunk_length_ms = 20,
        .samplerate_hz = 48000,

    };

    switch (ov_format_get_mode(f)) {

        case OV_READ:

            return ov_format_ogg_i_in_create(options);

        case OV_WRITE:

        if (0 == options) {
            default_options.stream_serial = ov_random_uint32();
            options = &default_options;
        }

        return ov_format_ogg_i_out_create(f, options);

        case OV_INVALID:

            return 0;

        default:
            OV_ASSERT(0 && "MUST NEVER HAPPEN");
            return 0;
    };
}

/*----------------------------------------------------------------------------*/

static void *impl_free_data(void *data) {

    /* The magic bytes are compared here: as_ogg_in() and as_ogg_out() log
     * an error for what is not theirs, one of both for each format. */

    uint32_t magic_bytes = 0;

    if (0 == data) {
        return 0;
    }

    memcpy(&magic_bytes, data, sizeof(magic_bytes));

    if (OGG_IN_MAGIC_BYTES == magic_bytes) {

        return ov_format_ogg_i_in_free(data);

    } else if (OGG_OUT_MAGIC_BYTES == magic_bytes) {

        return ov_format_ogg_i_out_free(data);

    } else {

        return data;
    }
}

/*----------------------------------------------------------------------------*/

static bool impl_ready_format(ov_format *f, void *data) {

    UNUSED(f);

    uint32_t magic_bytes = 0;

    if (0 == data) {
        return false;
    }

    memcpy(&magic_bytes, data, sizeof(magic_bytes));

    if (OGG_OUT_MAGIC_BYTES != magic_bytes) {
        // nothing to ready for reading
        return true;
    }

    /* The page which is gathered and the end of the stream are written
     * here, not only when the data is freed: ov_format_get_memory() on an
     * open format returns a stream with its last packets and its end, and
     * a last page which cannot be written is reported.
     *
     * A stream is ended once, and nothing is written to the format
     * afterwards, until ov_format_ogg_new_stream() starts another one. */

    return ov_format_ogg_i_ready(data);
}

/*----------------------------------------------------------------------------*/

static bool impl_has_more_data(ov_format const *f, void *data) {

    uint32_t magic_bytes = 0;

    if (0 != data) {
        memcpy(&magic_bytes, data, sizeof(magic_bytes));
    }

    /* Its searches for a page have used up their limit: nothing is read any
     * more, whatever the lower layer has left. "while there is more data"
     * would never end. */
    if ((OGG_IN_MAGIC_BYTES == magic_bytes) &&
        ov_format_ogg_i_in_exhausted(data)) {
        return false;
    }

    /* A page is read as a whole: the lower layer is at its end while the
     * packets of the last page are still to be read. Not only the lower
     * layer is asked, so "while there is more data" gets the last page. */

    if ((OGG_IN_MAGIC_BYTES == magic_bytes) &&
        ov_format_ogg_i_in_has_unread(data)) {
        return true;
    }

    return ov_format_has_more_data(f);
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_install(ov_format_registry *registry) {

    ov_format_handler handler = {
        .next_chunk = ov_format_ogg_i_impl_next_chunk,
        .write_chunk = ov_format_ogg_i_impl_write_chunk,
        .overwrite = 0,
        .ready_format = impl_ready_format,
        .create_data = impl_create_data,
        .free_data = impl_free_data,
        .has_more_data = impl_has_more_data,
    };

    return ov_format_registry_register_type(OV_FORMAT_OGG_TYPE_STRING, handler,
            registry);
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_new_page(ov_format *self, int64_t sample_position_old_page) {

    OggOut *out = as_ogg_out(ov_format_get_custom_data(self));

    if (!ov_ptr_valid(out, "Cannot write OGG: Invalid OggOut object")) {
        return false;
    }

    if (!ov_format_ogg_i_writable(out)) {
        return false;
    }

    /* -1 keeps the position, as documented: the page is written. */

    if (-1 < sample_position_old_page) {

        if (sample_position_old_page < out->parameters.last_granule_position) {

            ov_log_error("OGG granule position %" PRIi64
                         " is before the one of the page before (%" PRIi64
                         ") - positions must not go backwards",
                         sample_position_old_page,
                         out->parameters.last_granule_position);
            return false;
        }

        out->parameters.granule_position = sample_position_old_page;
    }

    if (!ov_format_ogg_i_flush_page(out->lower_format, &out->page, false,
                                    &out->parameters)) {

        // see ov_format_ogg_i_write_packet(): nothing behind half a page
        out->failed = true;
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ssize_t ov_format_ogg_write_packet(ov_format *self, ov_buffer const *packet,
                                   uint64_t samples) {

    OggOut *out = as_ogg_out(ov_format_get_custom_data(self));

    if (!ov_ptr_valid(out, "Cannot write OGG: Invalid OggOut object")) {
        return -1;
    }

    return ov_format_ogg_i_write_packet(out->lower_format, out, packet, samples);
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_new_stream(ov_format *self, uint32_t stream_serial) {

    OggOut *out = as_ogg_out(ov_format_get_custom_data(self));

    /* A failed end of the stream stays: half a page may be in the lower
     * layer, a stream behind it could not be read. */

    if ((0 != out) && out->failed) {
        ov_log_error("Cannot start new stream - the end of the stream "
                     "before could not be written");
        return false;
    }

    // ended already when the format was readied: not ended a second time
    bool ended = (0 != out) && out->ended;

    if (ov_cond_valid(ended || ov_format_ogg_i_finish_stream(out),
                "Cannot start new stream - invalid ogg format")) {

        out->parameters.stream_serial_number = stream_serial;
        out->ended = false;
        ++out->streams;

        return ov_format_ogg_i_page_clear(&out->page, false, &out->parameters);

    } else {

        /* The end of the stream before could not be written, half a page
         * may be in the lower layer: nothing is written behind it any
         * more, so the next write does not start a stream there. */

        if (0 != out) {
            out->failed = true;
        }

        return false;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_select_stream(ov_format *self, uint32_t stream_serial) {

    OggIn *in = as_ogg_in(ov_format_get_custom_data(self));

    if (ov_ptr_valid(in, "Cannot select stream: Invalid oggin object")) {

        in->primary_stream.serial_number = stream_serial;
        in->primary_stream.has_been_set = true;
        in->primary_stream.start_found = false;
        in->primary_stream.sequence_known = false;
        in->end_reached = false;

        return true;
    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_format_ogg_end_reached(ov_format const *self) {

    ov_format const *ogg = ov_format_get(self, OV_FORMAT_OGG_TYPE_STRING);

    if ((0 == ogg) || (OV_READ != ogg->mode)) {
        return false;
    }

    OggIn const *in = as_ogg_in(ov_format_get_custom_data(ogg));

    return (0 != in) && in->end_reached && (!in->octets_refused);
}

/*----------------------------------------------------------------------------*/

ov_buffer ov_format_ogg_read_page(ov_format *self) {

    OggIn *in = as_ogg_in(ov_format_get_custom_data(self));

    /* The content of the current page, for a format which reads OGG only:
     * nothing for anything else. */

    if (!ov_ptr_valid(
            in, "Cannot return current page content - Invalid oggin object")) {

        return (ov_buffer){0};
    }

    size_t header_len = OFFSET_SEGMENT_TABLE + in->page.header.num_segments;

    if (header_len > in->page.bitstream.len_octets) {
        return (ov_buffer){0};
    }

    ov_buffer page = {
        .start = in->page.bitstream.data + header_len,
        .length = in->page.bitstream.len_octets - header_len,
    };

    return page;
}

/*----------------------------------------------------------------------------*/

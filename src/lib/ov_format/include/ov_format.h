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
        @file           ov_format.h

        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

        A format is located on top of some data source or sink.
        A source or sink can be anything either providing or receiving data,
        e.g. a file, a socket or a memory block.
        The format determines the way the data is written to / read from the
        sink / source.

        See src/tools/ov_wav_to_pcm for a rather simple example on how to
        facilitate formats.

        Formats can be stacked, e.g.

        file
          |
        pcap
          |
        ethernet
          |
        ipv4
          |
        udp
          |
        rtp

        General procedure would be to create some 'bare' source like a file,
        and then stacking another format on top, like `pcap`, then stacking 
        another format on top like `ethernet` etc.

        Bare formats can be created using

        * ov_format_open() to create a format from a file
        * ov_format_from_memory to create a format from a chunk of memory
        * ov_format_buffered() to create a format from a chunk of memory, but buffered

        Stacking is done using `ov_format_as`:

        ```

        ov_format *file_fmt = ov_format_open("my.pcap", OV_READ);

        assert(0 != file_fmt);
        void *options = 0;

        ov_format *pcap = ov_format_as(file_fmt, "pcap", options, 0);

        if (0 == pcap) {
            // file_fmt still is ours
            file_fmt = ov_format_close(file_fmt);
        }

        ...

        pcap = ov_format_close(pcap); // closes file_fmt as well

        ```

        A format must be closed when not longer used using `ov_format_close()`. 

        Reading / Writing is done using

        `ov_format_payload_read_chunk / ov_format_payload_read_chunk_nocopy` and
        `ov_format_payload_write_chunk`

        Lifetime of what is read without a copy
        (`ov_format_payload_read_chunk_nocopy`, `ov_format_get_memory`):

        * Memory and file formats: valid until the format is closed (a file
          is read into memory entirely when it is opened).
        * Formats on top (codec, ...) may return a buffer of their own, which
          is valid until the next read from the format only.
        * `ov_format_get_memory` of an auto-extending memory format: until
          the next write, which may move the memory.

        The global format registry (ov_format_registry.h, registry pointer 0)
        is thread safe: it is locked for registering, looking up and clearing
        types. A registry of your own is not locked, and neither is a single
        format: use each from one thread at a time.

        ------------------------------------------------------------------------
*/
#ifndef OV_FORMAT_H
#define OV_FORMAT_H

#include <stdint.h>
#include <stdlib.h>

#include <ov_base/ov_buffer.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*----------------------------------------------------------------------------*/

/** Access mode in which an ov_format instance operates. */
typedef enum {

    OV_INVALID = -1, /**< Invalid or uninitialized format mode. */
    OV_READ = 1,     /**< Read-only format mode. */
    OV_WRITE = 2     /**< Write-only format mode. */

} ov_format_mode;

/*----------------------------------------------------------------------------*/

/** Maximum length in characters of a format type identifier string. */
#define OV_FORMAT_TYPE_MAX_STR_LEN ((size_t)20)

/** Public handle for a stacked format instance. */
typedef struct ov_format_struct ov_format;

/** Public header fields shared by all ov_format instances. */
struct ov_format_struct {

    char const *type;    /**< Null-terminated format type identifier string. */
    ov_format_mode mode; /**< Operating mode (read or write). */
};
/* Allocated by the library only: members are appended in later versions. */

/** Return the operating mode of the given format, or OV_INVALID on error. */
ov_format_mode ov_format_get_mode(ov_format *self);

/*----------------------------------------------------------------------------*/

/**
 * Handlers a format can provide.
 * If a handler is 0, it is not called / its functionality is not provided.
 * All formats appearing in here are the lower_layer format,
 * all data in here is the custom data attached to the actual format.
 */
typedef struct {

    /**
     * Get next chunk from format.
     * The buffer object returned is not a full-blown 'ov_buffer',
     * just used to return both the data pointer and it's length.
     * Whatever its capacity, nobody frees the data pointer: it remains the
     * format's. ov_format_payload_read_chunk copies it (and clears an
     * ov_buffer of capacity > 0 behind it after the copy),
     * ov_format_payload_read_chunk_nocopy returns it as it is - it must stay
     * valid at least until the next read from the format (memory and file
     * formats: until close).
     */
    ov_buffer (*next_chunk)(ov_format *f, size_t requested_bytes, void *data);

    /** Write a payload chunk to the lower-layer format. */
    ssize_t (*write_chunk)(ov_format *f, ov_buffer const *chunk, void *data);

    /** Overwrite existing data at a byte offset in the lower-layer format. */
    ssize_t (*overwrite)(ov_format *f, size_t offset, ov_buffer const *chunk,
                         void *data);

    /**
     * Some formats are not streamable - like wav, which requires the entire
     * length written into its headers.
     * This function will be called whenever wants to receive the written
     * result, in order to be able to 'ready' it, in the case of wave, by
     * updating the length in the headers appropriately...
     * Called on ov_format_close or ov_format_get_memory e.g.
     */
    bool (*ready_format)(ov_format *f, void *data);

    /** Allocate and initialize format-specific custom state from options. */
    void *(*create_data)(ov_format *f, void *options);

    /**
     * Just there to free potentially present custom data - don't do
     * anything else in here, for reading the written result, use 'ready_format'
     */
    void *(*free_data)(void *);

    /**
     * If a format 'fmt' is requested, for each format in the stack
     * it will be checked whether type equals 'fmt' OR this function
     * is present - then this function is called with 'fmt' and if it returns
     * a format pointer, this format pointer will be returned
     */
    ov_format *(*responsible_for)(ov_format const *f, char const *type_name);

    /**
     * Optional: whether the format has more data. If 0,
     * ov_format_has_more_data asks the lower layer.
     * For formats which do not use all of their lower layer: the lower layer
     * of a WAV format has more behind the audio (LIST chunks e.g.), which
     * ov_format_has_more_data reported as more data of the WAV.
     */
    bool (*has_more_data)(ov_format const *f, void *data);

    void (*reserved[4])(void); /**< For later versions, MUST be 0. */
} ov_format_handler;

/*****************************************************************************
                                 Memory Format
 ****************************************************************************/

/**
 * Create a format on top of a memory chunk.
 *
 * READ - mode
 *
 * Nothing special about that - returns data until the end of the supplied chunk
 * is reached.
 *
 * WRITE - mode
 *
 * 2 possible operation modes:
 *
 * * Fixed size memory: `memory` is not 0
 *   A Fixed size memory chunk is supplied which can be written to until there
 *   is no more space left.
 *
 *
 * * Auto-extend: `memory` is 0
 *   No memory chunk is supplied.
 *   The format will automatically manage an internal mem chunk that grows
 *   as data is written to it.
 *   `length` denotes the initial size of this memory chunk
 *
 * If memory == 0, the format will allocate / extend internal memory
 *
 * @param memory memory address to write to. If 0, turn on auto-extend
 * @param length of mem chunk in bytes. Must never be 0.
 * @param mode operating mode (OV_READ or OV_WRITE)
 * @return pointer to the new format or 0 in case of error
 */
ov_format *ov_format_from_memory(uint8_t *memory, size_t length,
                                 ov_format_mode mode);

/*----------------------------------------------------------------------------*/

/**
 * Returns the memory area the format operates upon.
 * Only for memory formats (or formats stacked on a memory format)!
 *
 * The returned buffer content is freed once `fmt` is closed !
 * For an auto-extending memory format, it is invalid after the next write,
 * which may move the memory.
 * buffer.start will be 0 in case of error, e.g. for a file format
 *
 * NOT a pure read, despite the const: the formats of the stack are readied
 * like on close (`ready_format` of the handler), for the memory to hold
 * something complete. What that means is up to the format: WAV updates its
 * sizes and can be written on, OGG ends its stream and refuses further
 * writes (see ov_format_ogg.h).
 */
ov_buffer ov_format_get_memory(ov_format const *fmt);

/*----------------------------------------------------------------------------*/

/**
 * If format is a memory format, attaches a pointer that will be updated
 * to always point to the last written byte.
 *
 * Memory formats with auto-expansion will destroy their mem when closed.
 * Don't use such a tracker on mem-formats with auto expansion after
 * having closed them!
 *
 */
bool ov_format_attach_end_ptr_tracker(ov_format *fmt, uint8_t **tracker);

/*****************************************************************************
                                  File Format
 ****************************************************************************/

/** Largest file ov_format_open reads (OV_READ): it is read into memory. */
#define OV_FORMAT_FILE_READ_MAX_OCTETS (512ULL * 1024ULL * 1024ULL)

/**
 * Create a format on top of a physical file
 *
 * OV_READ: Only regular files are opened (no FIFOs, devices, ...). The file
 * is read into memory entirely on open: memory use equals the file size.
 * Files larger than OV_FORMAT_FILE_READ_MAX_OCTETS (512 MiB) are refused
 * to bound memory use.
 * An empty file is a format without data.
 * Note that the WAV writer allows up to about 4 GiB of audio, so a large
 * WAV recording may not be readable again with this format: the WAV writer
 * logs a warning once when a file it writes grows beyond
 * OV_FORMAT_FILE_READ_MAX_OCTETS.
 *
 * OV_WRITE: The file is created with mode 0640 (minus the umask). An
 * existing file is truncated, mode bits beyond 0640 are taken from it (if
 * the caller owns it). Symbolic links and files which are not regular are
 * refused.
 */
ov_format *ov_format_open(char const *path, ov_format_mode mode);

/*****************************************************************************
                                Format disposal
 ****************************************************************************/

/**
 * Closes format `f` and all underlying formats.
 *
 * Always returns 0: a format which could not be finalised (the last OGG
 * page or the WAV sizes could not be written e.g.) is logged only, the
 * caller does not learn of it - use ov_format_close_checked() to learn
 * of it.
 */
ov_format *ov_format_close(ov_format *f);

/*----------------------------------------------------------------------------*/

/**
 * Like ov_format_close(): closes format `f` and all underlying formats, in
 * any case, and always returns 0.
 *
 * @param ok if not 0, set to true if all formats of the stack could be
 * finalised, to false if one of them could not (the last OGG page or the
 * WAV sizes could not be written e.g.: what was written is incomplete), if
 * the file system had an error on closing the file (NFS, a quota: what was
 * written may be lost), or if `f` is 0.
 * It does not wait until the content is on disk (fsync).
 */
ov_format *ov_format_close_checked(ov_format *f, bool *ok);

/*----------------------------------------------------------------------------*/

/**
 * Closes format `f` but not its underlying formats.
 * Readies the format like ov_format_close does (a WAV writes its sizes e.g.)
 */
ov_format *ov_format_close_non_recursive(ov_format *f);

/*****************************************************************************
                                Format stacking
 ****************************************************************************/

/**
 * Stacks a format of `type` on `f`. `type` is copied.
 */
ov_format *ov_format_wrap(ov_format *f, char const *type,
                          ov_format_handler *handler, void *options);

/** Find the format layer matching `format_desc` in the stack rooted at `f`. */
ov_format const *ov_format_get(ov_format const *f, char const *format_desc);

/*****************************************************************************
                     Public - general functions on formats
 ****************************************************************************/

/**
 * @return true if there is more data available from format `f`:
 * asks the has_more_data of its handler if there is one, its lower layer
 * otherwise.
 */
bool ov_format_has_more_data(ov_format const *f);

/*----------------------------------------------------------------------------*/

/**
 * Works only on formats opened with OV_READ
 * Whenever possible, us ov_format_payload_read_chunk_nocopy !
 * @param f format instance to read from
 * @param requested_bytes A pure request, number of returned bytes might differ.
 * Usually, 0 will indicate to receive all bytes vailable
 * @return Buffer containing payload data or 0 if frame could not be decoded /
 * no more data available. To distinguish no more data / chunk could not be
 * decoded, use `ov_format_has_more_data`
 */
ov_buffer *ov_format_payload_read_chunk(ov_format *f, size_t requested_bytes);

/**
 * The buffer->start points firectly into the format buffer, the data is not
 * copied. therefore it must not be modified!
 * @return buffer containing payload data (pointer to ...). If no more data is
 * available, buffer.start will be 0
 */
ov_buffer ov_format_payload_read_chunk_nocopy(ov_format *f,
                                              size_t requested_bytes);

/**
 * Format must be writable.
 * @return number of bytes actually written or negative number if error.
 * A memory format of fixed size which is full returns -1 (for a chunk which
 * is not empty), and the octets which fit if not all do. A file format
 * writes all of the chunk, or returns what it wrote before an error.
 */
ssize_t ov_format_payload_write_chunk(ov_format *f, ov_buffer const *chunk);

/**
 * Write chunk to a random place in the underlying format.
 * Format must be writable and support random access (i.e.
 * a format on top of a socket might not be randomly accessible)
 *
 * Only overwrites, that is, the offset and offset + chunk->length must lie
 * within already written data.
 *
 * Checks the bounds before it writes, but a file format which fails while
 * writing may have overwritten part of the chunk.
 *
 * @return number of overwritten bytes (all of the chunk), or negative in case
 * of error
 */
ssize_t ov_format_payload_overwrite(ov_format *f, size_t offset,
                                    ov_buffer const *chunk);

/**
 * Returns the custom data the actual format attached to f.
 * Usually only needed for implementing new formats
 */
void *ov_format_get_custom_data(ov_format const *f);

/*****************************************************************************
                                Buffered Format
 ****************************************************************************/

/** Create a read-only buffered format backed by an updatable memory buffer. */
ov_format *ov_format_buffered(uint8_t *data, size_t length);

/*----------------------------------------------------------------------------*/

/**
 * Replaces the data of a buffered format: reads start at `new_data`.
 *
 * The data is not copied, it is the caller's: it has to stay until it is
 * replaced or the format is closed, and as long as a chunk is used which was
 * read of it without a copy (ov_format_payload_read_chunk_nocopy). The formats
 * on top keep nothing which points to it: their headers and checksums (e.g.
 * ov_format_udp_checksum_valid) are the ones of the last read still.
 */
bool ov_format_buffered_update(ov_format *f, uint8_t *new_data, size_t length);

/*----------------------------------------------------------------------------*/

#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif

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
#include "ov_chunker.c"
#include <../include/ov_random.h>
#include <../include/ov_string.h>
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

static int test_ov_chunker_create(void) {

    ov_chunker *chunker = ov_chunker_create();
    testrun(0 != chunker);

    chunker = ov_chunker_free(chunker);
    testrun(0 == chunker);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_chunker_free(void) {

    testrun(0 == ov_chunker_free(0));
    testrun(0 == ov_chunker_free(ov_chunker_create()));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_buffer *random_data(size_t octets) {

    ov_buffer *b = ov_buffer_create(octets);
    if (!b)
        return 0;

    if (!ov_random_string((char **)&b->start, octets, 0))
        return ov_buffer_free(b);

    return b;
}

/*----------------------------------------------------------------------------*/

static int test_ov_chunker_add(void) {

    testrun(!ov_chunker_add(0, 0));

    ov_chunker *c = ov_chunker_create();
    testrun(c);
    testrun(!ov_chunker_add(c, 0));

    ov_buffer *data = ov_buffer_create(0);
    testrun(data);
    data->length = 0;

    testrun(ov_chunker_add(c, data));
    data = ov_buffer_free(data);

    data = random_data(12);
    testrun(data);

    testrun(!ov_chunker_add(0, data));
    testrun(ov_chunker_add(c, data));

    data = ov_buffer_free(data);

    c = ov_chunker_free(c);
    testrun(0 == c);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool add_string(ov_chunker *c, char const *str) {

    size_t len = ov_string_len(str);
    ov_buffer *strbuf = ov_buffer_create(len);

    if (0 == strbuf) {
        return false;
    } else {
        memcpy(strbuf->start, str, len);
        strbuf->length = len;

        bool ok = ov_chunker_add(c, strbuf);
        strbuf = ov_buffer_free(strbuf);

        return ok;
    }
}

/*----------------------------------------------------------------------------*/

static bool equals(ov_buffer const *buf, char const *str) {

    size_t len = ov_string_len(str);

    if ((0 == buf) || (0 == str)) {
        return (0 == buf) && (0 == str);
    } else if (buf->length != len) {
        return false;
    } else {
        return 0 == memcmp(buf->start, str, len);
    }
}

/*----------------------------------------------------------------------------*/

uint8_t const *ov_chunker_next_chunk_preview(ov_chunker *self,
                                             size_t num_octets);

static int test_ov_chunker_next_chunk_preview(void) {

    testrun(0 == ov_chunker_next_chunk_preview(0, 0));

    ov_chunker *chunker = ov_chunker_create();
    testrun(0 != chunker);

    testrun(0 == ov_chunker_next_chunk_preview(chunker, 0));
    testrun(0 == ov_chunker_next_chunk_preview(chunker, 3));

    testrun(add_string(chunker, "123"));

    testrun(0 == ov_chunker_next_chunk_preview(chunker, 4));
    uint8_t const *data = ov_chunker_next_chunk_preview(chunker, 3);
    testrun(0 != data);

    testrun(0 == memcmp("123", data, 3));
    data = 0;

    testrun(add_string(chunker, "456"));
    data = ov_chunker_next_chunk_preview(chunker, 3);
    testrun(0 != data);

    testrun(0 == memcmp("123", data, 3));

    data = ov_chunker_next_chunk_preview(chunker, 4);
    testrun(0 != data);

    testrun(0 == memcmp("1234", data, 4));

    data = ov_chunker_next_chunk_preview(chunker, 6);
    testrun(0 != data);

    testrun(0 == memcmp("123456", data, 6));

    ov_buffer *rec = ov_chunker_next_chunk(chunker, 4);
    testrun(equals(rec, "1234"));
    rec = ov_buffer_free(rec);

    testrun(0 == ov_chunker_next_chunk_preview(chunker, 3));

    data = ov_chunker_next_chunk_preview(chunker, 2);
    testrun(0 != data);

    testrun(0 == memcmp("56", data, 2));

    chunker = ov_chunker_free(chunker);
    testrun(0 == chunker);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool next_is(ov_chunker *c, size_t octets, char const *ref) {

    if ((0 == c) || (0 == ref)) {
        return false;

    } else {

        ov_buffer *b = ov_chunker_next_chunk(c, octets);
        bool ok = equals(b, ref);
        b = ov_buffer_free(b);
        return ok;
    }
}

/*----------------------------------------------------------------------------*/

static int test_ov_chunker_next_chunk(void) {

    testrun(0 == ov_chunker_next_chunk(0, 0));

    ov_chunker *c = ov_chunker_create();
    testrun(c);
    testrun(0 == ov_chunker_next_chunk(c, 0));
    testrun(0 == ov_chunker_next_chunk(0, 10));

    testrun(add_string(c, "abc"));

    // Not enough octets yet
    testrun(0 == ov_chunker_next_chunk(0, 10));

    testrun(0 == ov_chunker_next_chunk(c, 10));

    ov_buffer *rec = ov_chunker_next_chunk(c, 3);
    testrun(equals(rec, "abc"));
    rec = ov_buffer_free(rec);

    testrun(add_string(c, "alfred"));
    testrun(0 == ov_chunker_next_chunk(0, 10));
    rec = ov_chunker_next_chunk(c, 3);
    testrun(equals(rec, "alf"));
    rec = ov_buffer_free(rec);

    testrun(add_string(c, "li"));
    testrun(0 == ov_chunker_next_chunk(c, 7));

    testrun(add_string(c, "ch"));
    rec = ov_chunker_next_chunk(c, 7);
    testrun(equals(rec, "redlich"));
    rec = ov_buffer_free(rec);

    testrun(add_string(c, "Cuando sali de la habana, valgame dios"
                          "Nadie me ha visto salir sino fui yo"));

    testrun(0 == ov_chunker_next_chunk(c, 722));

    testrun(next_is(c, 7, "Cuando "));
    testrun(next_is(c, 19, "sali de la habana, "));

    testrun(add_string(c, "Y una linda guachinanga como una flor"));

    testrun(0 == ov_chunker_next_chunk(c, 722));

    testrun(add_string(c, "Se vino detrás de mí, que si señor"
                          "Si a tu ventana llega una paloma"
                          "Trátala con cariño que es mi persona"));

    testrun(0 == ov_chunker_next_chunk(c, 722));

    testrun(add_string(c, "Cuéntale tus amores bien de mi vida"));

    testrun(0 == ov_chunker_next_chunk(c, 722));

    testrun(add_string(c, "Corónala de flores que es cosa mía"
                          "Ay chinita que si, ay que dame tu amor"
                          "Ay que vente conmigo chinita"
                          "A donde vivo yo"
                          "Y una linda guachinanga como una flor"
                          "Se vino detrás de mí, que si señor"
                          "Si a tu ventana llega una paloma"
                          "Trátala con cariño que es mi persona"
                          "Cuéntale tus amores bien de mi vida"));

    testrun(0 == ov_chunker_next_chunk(c, 722));

    testrun(add_string(c, "Corónala de flores que es cosa mía"));

    testrun(0 == ov_chunker_next_chunk(c, 722));

    testrun(add_string(c, "Ay chinita que si, ay que dame tu amor"
                          "Ay que vente conmigo chinita"
                          "A donde vivo yo"
                          "Ay chinita que si, ay que dame tu amor"
                          "Ay que vente conmigo chinita"
                          "A donde vivo yo"));

    testrun(0 == ov_chunker_next_chunk(c, 723));

    testrun(next_is(c, 722,
                    "valgame dios"
                    "Nadie me ha visto salir sino fui yo"
                    "Y una linda guachinanga como una flor"
                    "Se vino detrás de mí, que si señor"
                    "Si a tu ventana llega una paloma"
                    "Trátala con cariño que es mi persona"
                    "Cuéntale tus amores bien de mi vida"
                    "Corónala de flores que es cosa mía"
                    "Ay chinita que si, ay que dame tu amor"
                    "Ay que vente conmigo chinita"
                    "A donde vivo yo"
                    "Y una linda guachinanga como una flor"
                    "Se vino detrás de mí, que si señor"
                    "Si a tu ventana llega una paloma"
                    "Trátala con cariño que es mi persona"
                    "Cuéntale tus amores bien de mi vida"
                    "Corónala de flores que es cosa mía"
                    "Ay chinita que si, ay que dame tu amor"
                    "Ay que vente conmigo chinita"
                    "A donde vivo yo"
                    "Ay chinita que si, ay que dame tu amor"
                    "Ay que vente conmigo chinita"
                    "A donde vivo yo"));

    c = ov_chunker_free(c);
    testrun(0 == c);

    return testrun_log_success();
}

/*****************************************************************************
                           ov_chunker_next_chunk_raw
 ****************************************************************************/

static bool raw_equals(uint8_t const *buffer, char const *ref) {

    char const *buf = (char const *)buffer;

    if ((0 == buf) || (0 == ref)) {

        return (void *)buffer == (void *)ref;

    } else {

        bool equals = true;

        for (size_t i = 0; 0 != ref[i]; ++i) {
            equals = equals && (ref[i] == buf[i]);
        }

        return equals;
    }
}

/*----------------------------------------------------------------------------*/

static bool next_raw_is(ov_chunker *chunker, size_t expected_octets,
                        char const *ref) {

    uint8_t *buf = calloc(1, expected_octets);

    bool ok = ov_chunker_next_chunk_raw(chunker, expected_octets, buf) &&
              raw_equals(buf, ref);

    buf = ov_free(buf);

    return ok;
}

/*----------------------------------------------------------------------------*/

static int test_ov_chunker_next_chunk_raw(void) {

    bool ov_chunker_next_chunk_raw(ov_chunker * self, size_t num_octets,
                                   uint8_t * dest);

    testrun(!ov_chunker_next_chunk_raw(0, 0, 0));

    ov_chunker *c = ov_chunker_create();
    testrun(0 != c);

    testrun(!ov_chunker_next_chunk_raw(c, 0, 0));
    testrun(!ov_chunker_next_chunk_raw(c, 10, 0));

    uint8_t buffer[500] = {0};

    testrun(!ov_chunker_next_chunk_raw(c, 0, buffer));
    testrun(0 == ov_chunker_next_chunk_raw(c, 10, buffer));

    testrun(add_string(c, "abc"));

    // Not enough octets yet
    testrun(!ov_chunker_next_chunk_raw(c, 10, buffer));
    testrun(ov_chunker_next_chunk_raw(c, 3, buffer));
    testrun(raw_equals(buffer, "abc"));

    testrun(add_string(c, "alfred"));
    testrun(ov_chunker_next_chunk_raw(c, 3, buffer));
    testrun(raw_equals(buffer, "alf"));

    testrun(add_string(c, "li"));
    testrun(!ov_chunker_next_chunk_raw(c, 7, buffer));

    testrun(add_string(c, "ch"));
    testrun(ov_chunker_next_chunk_raw(c, 7, buffer));
    testrun(raw_equals(buffer, "redlich"));

    testrun(add_string(c, "Cuando sali de la habana, valgame dios"
                          "Nadie me ha visto salir sino fui yo"));

    testrun(!ov_chunker_next_chunk_raw(c, 722, buffer));

    testrun(next_raw_is(c, 7, "Cuando "));
    testrun(next_raw_is(c, 19, "sali de la habana, "));

    testrun(add_string(c, "Y una linda guachinanga como una flor"));

    testrun(!ov_chunker_next_chunk_raw(c, 722, buffer));

    testrun(add_string(c, "Se vino detrás de mí, que si señor"
                          "Si a tu ventana llega una paloma"
                          "Trátala con cariño que es mi persona"));

    testrun(!ov_chunker_next_chunk_raw(c, 722, buffer));

    testrun(add_string(c, "Cuéntale tus amores bien de mi vida"));

    testrun(!ov_chunker_next_chunk_raw(c, 722, buffer));

    testrun(add_string(c, "Corónala de flores que es cosa mía"
                          "Ay chinita que si, ay que dame tu amor"
                          "Ay que vente conmigo chinita"
                          "A donde vivo yo"
                          "Y una linda guachinanga como una flor"
                          "Se vino detrás de mí, que si señor"
                          "Si a tu ventana llega una paloma"
                          "Trátala con cariño que es mi persona"
                          "Cuéntale tus amores bien de mi vida"));

    testrun(!ov_chunker_next_chunk_raw(c, 722, buffer));

    testrun(add_string(c, "Corónala de flores que es cosa mía"));

    testrun(!ov_chunker_next_chunk_raw(c, 722, buffer));

    testrun(add_string(c, "Ay chinita que si, ay que dame tu amor"
                          "Ay que vente conmigo chinita"
                          "A donde vivo yo"
                          "Ay chinita que si, ay que dame tu amor"
                          "Ay que vente conmigo chinita"
                          "A donde vivo yo"));

    testrun(!ov_chunker_next_chunk_raw(c, 723, buffer));

    testrun(next_raw_is(c, 722,
                        "valgame dios"
                        "Nadie me ha visto salir sino fui yo"
                        "Y una linda guachinanga como una flor"
                        "Se vino detrás de mí, que si señor"
                        "Si a tu ventana llega una paloma"
                        "Trátala con cariño que es mi persona"
                        "Cuéntale tus amores bien de mi vida"
                        "Corónala de flores que es cosa mía"
                        "Ay chinita que si, ay que dame tu amor"
                        "Ay que vente conmigo chinita"
                        "A donde vivo yo"
                        "Y una linda guachinanga como una flor"
                        "Se vino detrás de mí, que si señor"
                        "Si a tu ventana llega una paloma"
                        "Trátala con cariño que es mi persona"
                        "Cuéntale tus amores bien de mi vida"
                        "Corónala de flores que es cosa mía"
                        "Ay chinita que si, ay que dame tu amor"
                        "Ay que vente conmigo chinita"
                        "A donde vivo yo"
                        "Ay chinita que si, ay que dame tu amor"
                        "Ay que vente conmigo chinita"
                        "A donde vivo yo"));

    c = ov_chunker_free(c);
    testrun(0 == c);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_chunker_remainder(void) {

    testrun(0 == ov_chunker_remainder(0));

    ov_chunker *c = ov_chunker_create();
    testrun(0 == ov_chunker_remainder(c));

    testrun(add_string(c, "abc"));
    testrun(add_string(c, "defgh"));

    ov_buffer *r = ov_chunker_remainder(c);

    testrun(0 != r);
    testrun(r->length == strlen("abcdefgh"));
    testrun(0 == memcmp(r->start, "abcdefgh", r->length));

    r = ov_buffer_free(r);

    testrun(add_string(c, "defgh"));
    testrun(add_string(c, "abc"));

    ov_buffer_free(ov_chunker_next_chunk(c, 3));

    r = ov_chunker_remainder(c);

    testrun(0 != r);
    testrun(r->length == strlen("ghabc"));
    testrun(0 == memcmp(r->start, "ghabc", r->length));

    r = ov_buffer_free(r);

    c = ov_chunker_free(c);
    testrun(0 == c);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_chunker_enable_caching(void) {

    void ov_chunker_enable_caching(void);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_next_chunk_request(void) {

    /* The request is checked against the data there is before the chunk
     * is allocated. */

    ov_chunker *chunker = ov_chunker_create();
    testrun(chunker);

    testrun(0 == ov_chunker_next_chunk(chunker, 1));
    testrun(0 == ov_chunker_next_chunk(chunker, SIZE_MAX));

    ov_buffer *data = ov_buffer_from_string("0123456789");
    testrun(ov_chunker_add(chunker, data));
    data = ov_buffer_free(data);

    size_t available = ov_chunker_available_octets(chunker);
    testrun(available >= 10);

    testrun(0 == ov_chunker_next_chunk(chunker, SIZE_MAX));
    testrun(0 == ov_chunker_next_chunk(chunker, SIZE_MAX - 1));
    testrun(0 == ov_chunker_next_chunk(chunker, available + 1));
    testrun(0 == ov_chunker_next_chunk(chunker, 0));
    testrun(available == ov_chunker_available_octets(chunker));

    ov_buffer *chunk = ov_chunker_next_chunk(chunker, 4);
    testrun(chunk);
    testrun(4 == chunk->length);
    testrun(0 == memcmp(chunk->start, "0123", 4));
    chunk = ov_buffer_free(chunk);

    testrun(available - 4 == ov_chunker_available_octets(chunker));

    chunker = ov_chunker_free(chunker);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool add_octets(ov_chunker *c, uint8_t const *octets, size_t len) {

    ov_buffer data = {
        .magic_byte = OV_BUFFER_MAGIC_BYTE,
        .start = (uint8_t *)octets,
        .length = len,
    };

    return ov_chunker_add(c, &data);
}

int check_buffer_shrink(void) {

    /* A burst grows the buffer, it shrinks to 64 KiB again once little is
     * waiting, without losing what waits */

    size_t burst = 1024 * 1024;
    uint8_t *big = calloc(1, burst);
    testrun(big);
    for (size_t i = 0; i < burst; i++)
        big[i] = (uint8_t)(i * 13 + (i >> 9));

    uint8_t *out = calloc(1, burst);
    testrun(out);

    ov_chunker *chunker = ov_chunker_create();
    testrun(chunker);

    testrun(add_octets(chunker, big, burst));
    testrun(chunker->buffer->capacity > burst);

    // much still waiting: the large buffer stays
    testrun(ov_chunker_next_chunk_raw(chunker, burst / 2, out));
    testrun(add_octets(chunker, big, 10));
    testrun(chunker->buffer->capacity > burst);
    testrun(burst / 2 + 10 == ov_chunker_available_octets(chunker));

    // 5 octets of the burst left: the 10 new ones go to a small buffer
    testrun(ov_chunker_next_chunk_raw(chunker, burst / 2 + 5, out));
    testrun(0 == memcmp(out, big + burst / 2, burst / 2));
    testrun(add_octets(chunker, big + 100, 10));
    testrun(64 * 1024 == chunker->buffer->capacity);
    testrun(15 == ov_chunker_available_octets(chunker));
    testrun(ov_chunker_next_chunk_raw(chunker, 15, out));
    testrun(0 == memcmp(out, big + 5, 5));
    testrun(0 == memcmp(out + 5, big + 100, 10));

    // the small one is kept for small data
    ov_buffer *buffer = chunker->buffer;
    testrun(add_octets(chunker, big, 100));
    testrun(buffer == chunker->buffer);
    testrun(100 == ov_chunker_available_octets(chunker));

    chunker = ov_chunker_free(chunker);
    free(out);
    free(big);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_buffer_growth(void) {

    /* Regression (97174b16): a buffer too small for the data added gets
     * its capacity doubled, starting with 64 octets, not 'remaining data +
     * 3 * added data' octets: adding small pieces must not replace (and
     * copy) the buffer with every few octets. */

    uint8_t pattern[4096] = {0};
    for (size_t i = 0; i < sizeof(pattern); i++)
        pattern[i] = (uint8_t)(i * 7 + (i >> 8));

    ov_chunker *chunker = ov_chunker_create();
    testrun(chunker);
    testrun(1 == chunker->buffer->capacity);
    testrun(0 == ov_chunker_available_octets(chunker));

    // 10 octets: the buffer grows to a power of 2, not to 3 * 10 octets
    testrun(add_octets(chunker, pattern, 10));
    testrun(64 == chunker->buffer->capacity);
    testrun(10 == chunker->buffer->length);
    testrun(10 == ov_chunker_available_octets(chunker));

    // data which fits is appended: same buffer, also if it fits exactly
    ov_buffer *buffer = chunker->buffer;
    testrun(add_octets(chunker, pattern + 10, 54));
    testrun(buffer == chunker->buffer);
    testrun(64 == chunker->buffer->capacity);
    testrun(64 == chunker->buffer->length);
    testrun(64 == ov_chunker_available_octets(chunker));

    // one octet more: twice the capacity
    testrun(add_octets(chunker, pattern + 64, 1));
    testrun(128 == chunker->buffer->capacity);
    testrun(65 == chunker->buffer->length);

    /* Octet by octet: doubling replaces the buffer 5 times here, not with
     * every third octet (more than 1000 times). */
    size_t replaced = 0;
    size_t capacity = chunker->buffer->capacity;

    for (size_t i = 65; i < sizeof(pattern); i++) {

        testrun(add_octets(chunker, pattern + i, 1));

        if (capacity != chunker->buffer->capacity) {
            testrun(2 * capacity == chunker->buffer->capacity);
            capacity = chunker->buffer->capacity;
            replaced++;
        }
    }

    testrun(5 == replaced);
    testrun(4096 == chunker->buffer->capacity);
    testrun(sizeof(pattern) == ov_chunker_available_octets(chunker));

    // nothing was lost or mixed up on the way
    uint8_t const *preview =
        ov_chunker_next_chunk_preview(chunker, sizeof(pattern));
    testrun(preview);
    testrun(0 == memcmp(preview, pattern, sizeof(pattern)));

    /* Data read is not kept when the buffer is replaced: only the rest
     * moves, to the start of the new buffer. */
    uint8_t out[4096] = {0};
    testrun(ov_chunker_next_chunk_raw(chunker, 4000, out));
    testrun(0 == memcmp(out, pattern, 4000));
    testrun(96 == ov_chunker_available_octets(chunker));

    testrun(add_octets(chunker, pattern, 100));
    testrun(4096 == chunker->buffer->capacity);
    testrun(196 == chunker->buffer->length);
    testrun(chunker->read_ptr == chunker->buffer->start);
    testrun(196 == ov_chunker_available_octets(chunker));

    testrun(ov_chunker_next_chunk_raw(chunker, 96, out));
    testrun(0 == memcmp(out, pattern + 4000, 96));
    testrun(ov_chunker_next_chunk_raw(chunker, 100, out));
    testrun(0 == memcmp(out, pattern, 100));
    testrun(0 == ov_chunker_available_octets(chunker));
    testrun(!ov_chunker_next_chunk_raw(chunker, 1, out));
    testrun(0 == ov_chunker_next_chunk_preview(chunker, 1));
    testrun(0 == ov_chunker_remainder(chunker));

    /* Data which claims a length but has no content is refused, the
     * chunker keeps what it has. */
    testrun(add_octets(chunker, pattern, 3));
    testrun(!add_octets(chunker, 0, 5));
    testrun(!add_octets(chunker, 0, 5000));
    testrun(3 == ov_chunker_available_octets(chunker));
    // nothing to add is fine
    testrun(add_octets(chunker, 0, 0));
    testrun(add_octets(chunker, pattern, 0));
    testrun(3 == ov_chunker_available_octets(chunker));
    testrun(ov_chunker_next_chunk_raw(chunker, 3, out));
    testrun(0 == memcmp(out, pattern, 3));
    // no destination, nothing requested
    testrun(add_octets(chunker, pattern, 3));
    testrun(!ov_chunker_next_chunk_raw(chunker, 3, 0));
    testrun(!ov_chunker_next_chunk_raw(chunker, 0, out));
    testrun(3 == ov_chunker_available_octets(chunker));

    chunker = ov_chunker_free(chunker);

    /* The helpers. */

    uint8_t store[8] = {0};
    ov_buffer target = {.start = store, .capacity = sizeof(store)};
    ov_buffer ext = {.start = pattern, .length = 5};

    testrun(!append_to_buffer(0, &ext));
    testrun(!append_to_buffer(&target, 0));
    testrun(append_to_buffer(&target, &ext));
    testrun(5 == target.length);
    testrun(0 == memcmp(store, pattern, 5));
    // too much: nothing is appended
    testrun(!append_to_buffer(&target, &ext));
    testrun(5 == target.length);
    ext.length = 3;
    testrun(append_to_buffer(&target, &ext));
    testrun(8 == target.length);
    testrun(0 == memcmp(store + 5, pattern, 3));
    // full: only nothing fits
    ext.length = 1;
    testrun(!append_to_buffer(&target, &ext));
    ext.length = 0;
    testrun(append_to_buffer(&target, &ext));
    testrun(8 == target.length);
    // content missing on one side
    target.length = 0;
    ext = (ov_buffer){.start = 0, .length = 2};
    testrun(!append_to_buffer(&target, &ext));
    ext.start = pattern;
    target.start = 0;
    testrun(!append_to_buffer(&target, &ext));
    testrun(0 == target.length);

    testrun(0 == merge_data(0, 0, 0, pattern, 1));
    testrun(0 == merge_data(pattern, 1, 1, 0, 1));
    // a length nobody can count
    testrun(0 == merge_data(pattern, SIZE_MAX - 1, 1, pattern, 2));

    // the capacity of the old buffer is kept if it is enough
    ov_buffer *merged = merge_data(pattern, 2, 300, pattern + 2, 3);
    testrun(merged);
    testrun(300 == merged->capacity);
    testrun(5 == merged->length);
    testrun(0 == memcmp(merged->start, pattern, 5));
    merged = ov_buffer_free(merged);

    // nothing left of the old data: the new data only
    merged = merge_data(pattern, 0, 1, pattern + 7, 100);
    testrun(merged);
    testrun(256 == merged->capacity);
    testrun(100 == merged->length);
    testrun(0 == memcmp(merged->start, pattern + 7, 100));
    merged = ov_buffer_free(merged);

    // nearly full: there is room for more than the next few bytes
    merged = merge_data(pattern, 120, 128, pattern + 120, 8);
    testrun(merged);
    testrun(256 == merged->capacity);
    testrun(128 == merged->length);
    merged = ov_buffer_free(merged);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_chunker", test_ov_chunker_create, test_ov_chunker_free,
            test_ov_chunker_add, test_ov_chunker_next_chunk_preview,
            test_ov_chunker_next_chunk, test_ov_chunker_next_chunk_raw,
            test_ov_chunker_remainder, test_ov_chunker_enable_caching, check_next_chunk_request,
            check_buffer_growth, check_buffer_shrink);

/*----------------------------------------------------------------------------*/

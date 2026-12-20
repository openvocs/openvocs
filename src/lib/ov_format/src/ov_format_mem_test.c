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
        @file           ov_format_mem_test.c

        Unit tests for the memory format (ov_format_mem.c): reading from
        memory, writing to memory of the caller and to memory which grows,
        overwriting, the end tracker and the buffered format.

        ------------------------------------------------------------------------
*/
#include "ov_format_mem.c"

#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

static ssize_t write_str(ov_format *f, char const *str) {

    ov_buffer chunk = {.start = (uint8_t *)str, .length = strlen(str)};
    return ov_format_payload_write_chunk(f, &chunk);
}

/*----------------------------------------------------------------------------*/

static ssize_t overwrite_str(ov_format *f, size_t offset, char const *str) {

    ov_buffer chunk = {.start = (uint8_t *)str, .length = strlen(str)};
    return ov_format_payload_overwrite(f, offset, &chunk);
}

/*----------------------------------------------------------------------------*/

/* Whether all which was written to the format is `expected` */
static bool written_is(ov_format const *f, char const *expected) {

    ov_buffer written = ov_format_get_memory(f);

    return (0 != written.start) && (strlen(expected) == written.length) &&
           (0 == memcmp(expected, written.start, written.length));
}

/*----------------------------------------------------------------------------*/

static uint8_t *pattern(size_t octets) {

    uint8_t *data = malloc(octets + 1);

    for (size_t i = 0; (0 != data) && (i < octets); ++i) {
        data[i] = (uint8_t)((i * 17 + (i >> 9)) & 0xff);
    }

    return data;
}

/*----------------------------------------------------------------------------*/

/* A format on top which does nothing but pass on what is written */

static size_t pass_writes = 0;
static bool pass_ready_result = true;
static size_t pass_ready_calls = 0;

static ssize_t pass_write_chunk(ov_format *f, ov_buffer const *chunk,
                                void *data) {

    UNUSED(data);
    ++pass_writes;
    return ov_format_payload_write_chunk(f, chunk);
}

static ov_buffer pass_next_chunk(ov_format *f, size_t requested, void *data) {

    UNUSED(data);
    return ov_format_payload_read_chunk_nocopy(f, requested);
}

static bool pass_ready_format(ov_format *f, void *data) {

    UNUSED(f);
    UNUSED(data);
    ++pass_ready_calls;
    return pass_ready_result;
}

static ov_format *pass_on_top_of(ov_format *lower) {

    ov_format_handler handler = {
        .next_chunk = pass_next_chunk,
        .write_chunk = pass_write_chunk,
        .ready_format = pass_ready_format,
    };

    return ov_format_wrap(lower, "pass", &handler, 0);
}

/*----------------------------------------------------------------------------*/

static int test_helpers(void) {

    testrun(0 == is_mem(0));
    testrun(0 == get_mem_data(0));
    testrun(0 == as_mem_data(0));

    mem_data some = {0};
    testrun(&some == as_mem_data(&some));

    // a format with another type is no memory format
    ov_format other = {.type = "file", .mode = OV_READ};
    testrun(0 == is_mem(&other));
    testrun(0 == get_mem_data(&other));

    uint8_t memory[4] = {1, 2, 3, 4};
    ov_format *f = ov_format_from_memory(memory, sizeof(memory), OV_READ);
    testrun(0 != f);

    testrun((internal *)f == is_mem(f));
    testrun(0 != get_mem_data(f));
    testrun(get_mem_data(f) == ov_format_get_custom_data(f));

    f = ov_format_close(f);

    // set_access_ptr
    testrun(!set_access_ptr(0, memory));
    testrun(!set_access_ptr(0, 0));

    some = (mem_data){.start = memory, .size = sizeof(memory)};

    testrun(set_access_ptr(&some, memory + 2));
    testrun(memory + 2 == some.access_pointer);

    uint8_t *tracker = 0;
    some.end_tracker = &tracker;

    testrun(set_access_ptr(&some, memory + 3));
    testrun(memory + 3 == some.access_pointer);
    testrun(memory + 3 == tracker);

    // free functions
    testrun(0 == mem_free_data(0));
    testrun(0 == mem_write_free_data_auto_extend(0));

    mem_data *allocated = calloc(1, sizeof(mem_data));
    testrun(0 != allocated);

    // memory of somebody else is not freed with the data
    allocated->start = memory;
    allocated->size = sizeof(memory);
    testrun(0 == mem_free_data(allocated));
    testrun(1 == memory[0]);
    testrun(4 == memory[3]);

    // memory of its own is
    allocated = calloc(1, sizeof(mem_data));
    testrun(0 != allocated);
    allocated->start = malloc(32);
    allocated->size = 32;
    testrun(0 == mem_write_free_data_auto_extend(allocated));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_read_next_payload_chunk_from_mem(void) {

    ov_buffer chunk = read_next_payload_chunk_from_mem(0, 0);
    testrun(0 == chunk.start);
    testrun(0 == chunk.length);

    chunk = read_next_payload_chunk_from_mem(0, 10);
    testrun(0 == chunk.start);
    testrun(0 == chunk.length);

    uint8_t memory[10] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};

    mem_data mem = {
        .start = memory,
        .size = sizeof(memory),
        .access_pointer = memory,
    };

    // as many as requested, in the memory itself
    chunk = read_next_payload_chunk_from_mem(&mem, 3);
    testrun(memory == chunk.start);
    testrun(3 == chunk.length);
    testrun(0 == chunk.capacity);
    testrun(memory + 3 == mem.access_pointer);

    chunk = read_next_payload_chunk_from_mem(&mem, 1);
    testrun(memory + 3 == chunk.start);
    testrun(1 == chunk.length);
    testrun(memory + 4 == mem.access_pointer);

    // 0 requested: all which is left
    chunk = read_next_payload_chunk_from_mem(&mem, 0);
    testrun(memory + 4 == chunk.start);
    testrun(6 == chunk.length);
    testrun(memory + 10 == mem.access_pointer);

    // at the end: no octets, the position stays
    chunk = read_next_payload_chunk_from_mem(&mem, 0);
    testrun(0 == chunk.length);
    testrun(memory + 10 == mem.access_pointer);

    chunk = read_next_payload_chunk_from_mem(&mem, 5);
    testrun(0 == chunk.length);
    testrun(memory + 10 == mem.access_pointer);

    // exactly what is left, and one more than that
    mem.access_pointer = memory + 6;
    chunk = read_next_payload_chunk_from_mem(&mem, 4);
    testrun(memory + 6 == chunk.start);
    testrun(4 == chunk.length);

    mem.access_pointer = memory + 6;
    chunk = read_next_payload_chunk_from_mem(&mem, 5);
    testrun(memory + 6 == chunk.start);
    testrun(4 == chunk.length);
    testrun(memory + 10 == mem.access_pointer);

    // more than any memory has
    mem.access_pointer = memory;
    chunk = read_next_payload_chunk_from_mem(&mem, SIZE_MAX);
    testrun(memory == chunk.start);
    testrun(10 == chunk.length);

    // the end tracker follows what is read
    uint8_t *tracker = 0;
    mem.end_tracker = &tracker;
    mem.access_pointer = memory;

    chunk = read_next_payload_chunk_from_mem(&mem, 7);
    testrun(7 == chunk.length);
    testrun(memory + 7 == tracker);

    // nothing was written to the memory
    for (size_t i = 0; i < sizeof(memory); ++i) {
        testrun(i == memory[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_from_memory_arguments(void) {

    uint8_t memory[8] = {0};

    // reading requires memory and a length
    testrun(0 == ov_format_from_memory(0, 0, OV_READ));
    testrun(0 == ov_format_from_memory(0, 8, OV_READ));
    testrun(0 == ov_format_from_memory(memory, 0, OV_READ));

    // writing requires a length: the size to start with if it grows
    testrun(0 == ov_format_from_memory(0, 0, OV_WRITE));
    testrun(0 == ov_format_from_memory(memory, 0, OV_WRITE));

    // modes which are none
    testrun(0 == ov_format_from_memory(memory, 8, OV_INVALID));
    testrun(0 == ov_format_from_memory(memory, 8, (ov_format_mode)0));
    testrun(0 == ov_format_from_memory(memory, 8, (ov_format_mode)3));
    testrun(0 == ov_format_from_memory(0, 8, OV_INVALID));

    ov_format *f = ov_format_from_memory(memory, 8, OV_READ);
    testrun(0 != f);

    testrun(MEM_TYPE == f->type);
    testrun(0 == strcmp("mem", f->type));
    testrun(OV_READ == f->mode);
    testrun(OV_READ == ov_format_get_mode(f));

    // a bare format: its own lower layer, found by its type
    internal *intformat = (internal *)f;
    testrun(f == intformat->lower_layer);
    testrun(0 == intformat->write_payload_chunk);
    testrun(0 == intformat->overwrite);
    testrun(f == ov_format_get(f, "mem"));

    mem_data *mem = get_mem_data(f);
    testrun(memory == mem->start);
    testrun(memory == mem->access_pointer);
    testrun(8 == mem->size);
    testrun(0 == mem->end_tracker);

    f = ov_format_close(f);
    testrun(0 == f);

    // writing to memory of the caller
    f = ov_format_from_memory(memory, 8, OV_WRITE);
    testrun(0 != f);

    testrun(MEM_TYPE == f->type);
    testrun(OV_WRITE == f->mode);

    intformat = (internal *)f;
    testrun(f == intformat->lower_layer);
    testrun(0 == intformat->read_next_payload_chunk);
    testrun(mem_write_payload_chunk == intformat->write_payload_chunk);
    testrun(mem_free_data == intformat->free_data);

    mem = get_mem_data(f);
    testrun(memory == mem->start);
    testrun(8 == mem->size);

    f = ov_format_close(f);

    // writing to memory of the format: it grows
    f = ov_format_from_memory(0, 8, OV_WRITE);
    testrun(0 != f);

    testrun(OV_WRITE == f->mode);

    intformat = (internal *)f;
    testrun(mem_write_payload_chunk_auto_extend ==
            intformat->write_payload_chunk);
    testrun(mem_write_free_data_auto_extend == intformat->free_data);

    mem = get_mem_data(f);
    testrun(0 != mem->start);
    testrun(mem->start == mem->access_pointer);
    testrun(8 == mem->size);

    f = ov_format_close(f);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_read(void) {

    char memory[] = "0123456789";

    ov_format *f = ov_format_from_memory((uint8_t *)memory, 10, OV_READ);
    testrun(0 != f);

    testrun(ov_format_has_more_data(f));

    // without a copy: a pointer into the memory given
    ov_buffer chunk = ov_format_payload_read_chunk_nocopy(f, 4);
    testrun((uint8_t *)memory == chunk.start);
    testrun(4 == chunk.length);
    testrun(ov_format_has_more_data(f));

    // with a copy: memory of its own, to be freed
    ov_buffer *copy = ov_format_payload_read_chunk(f, 2);
    testrun(0 != copy);
    testrun(2 == copy->length);
    testrun(0 == memcmp("45", copy->start, 2));
    testrun((uint8_t *)memory + 4 != copy->start);
    copy = ov_buffer_free(copy);

    // up to the last octet but one
    chunk = ov_format_payload_read_chunk_nocopy(f, 3);
    testrun((uint8_t *)memory + 6 == chunk.start);
    testrun(3 == chunk.length);
    testrun(ov_format_has_more_data(f));

    // more than there is: the last octet
    chunk = ov_format_payload_read_chunk_nocopy(f, 100);
    testrun((uint8_t *)memory + 9 == chunk.start);
    testrun(1 == chunk.length);
    testrun(!ov_format_has_more_data(f));

    // the end: nothing, again and again
    for (size_t i = 0; i < 3; ++i) {

        chunk = ov_format_payload_read_chunk_nocopy(f, i);
        testrun(0 == chunk.start);
        testrun(0 == chunk.length);
        testrun(0 == ov_format_payload_read_chunk(f, i));
        testrun(!ov_format_has_more_data(f));
    }

    // not to be written to, and not changed by the attempts
    testrun(-1 == write_str(f, "x"));
    testrun(-1 == overwrite_str(f, 0, "x"));
    testrun(-1 ==
            mem_write_payload_chunk(
                f, &(ov_buffer){.start = (uint8_t *)"x", .length = 1}, 0));
    testrun(-1 == mem_write_payload_chunk_auto_extend(
                      f, &(ov_buffer){.start = (uint8_t *)"x", .length = 1},
                      get_mem_data(f)));
    testrun(-1 == mem_overwrite_payload_chunk(
                      f, 0, &(ov_buffer){.start = (uint8_t *)"x", .length = 1},
                      get_mem_data(f)));
    testrun(0 == strcmp("0123456789", memory));

    // no memory of what was "written", no end to track
    testrun(0 == ov_format_get_memory(f).start);
    testrun(0 == ov_format_get_memory(f).length);

    uint8_t *tracker = 0;
    testrun(!ov_format_attach_end_ptr_tracker(f, &tracker));
    testrun(0 == tracker);

    f = ov_format_close(f);
    testrun(0 == f);

    // closing does not touch the memory
    testrun(0 == strcmp("0123456789", memory));

    // 0 requested: all of it. Exactly all of it. One octet only.
    f = ov_format_from_memory((uint8_t *)memory, 10, OV_READ);
    chunk = ov_format_payload_read_chunk_nocopy(f, 0);
    testrun((uint8_t *)memory == chunk.start);
    testrun(10 == chunk.length);
    testrun(!ov_format_has_more_data(f));
    f = ov_format_close(f);

    f = ov_format_from_memory((uint8_t *)memory, 10, OV_READ);
    chunk = ov_format_payload_read_chunk_nocopy(f, 10);
    testrun(10 == chunk.length);
    testrun(!ov_format_has_more_data(f));
    testrun(0 == ov_format_payload_read_chunk_nocopy(f, 1).start);
    f = ov_format_close(f);

    f = ov_format_from_memory((uint8_t *)memory + 3, 1, OV_READ);
    testrun(ov_format_has_more_data(f));
    chunk = ov_format_payload_read_chunk_nocopy(f, 0);
    testrun((uint8_t *)memory + 3 == chunk.start);
    testrun(1 == chunk.length);
    testrun(!ov_format_has_more_data(f));
    f = ov_format_close(f);

    // only the length given is read, whatever is behind
    f = ov_format_from_memory((uint8_t *)memory, 4, OV_READ);
    copy = ov_format_payload_read_chunk(f, 0);
    testrun(0 != copy);
    testrun(4 == copy->length);
    testrun(0 == memcmp("0123", copy->start, 4));
    copy = ov_buffer_free(copy);
    testrun(0 == ov_format_payload_read_chunk(f, 0));
    f = ov_format_close(f);

    testrun(!ov_format_has_more_data(0));
    testrun(!mem_has_more_data(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_write_fixed(void) {

    // the memory to write to, with guards around it
    uint8_t area[1 + 10 + 1] = {0};
    memset(area, '#', sizeof(area));

    uint8_t *memory = area + 1;

    ov_format *f = ov_format_from_memory(memory, 10, OV_WRITE);
    testrun(0 != f);

    // nothing written yet
    ov_buffer written = ov_format_get_memory(f);
    testrun(memory == written.start);
    testrun(0 == written.length);

    // nothing to read from it
    testrun(!ov_format_has_more_data(f));
    testrun(0 == ov_format_payload_read_chunk(f, 0));
    testrun(0 == ov_format_payload_read_chunk_nocopy(f, 0).start);

    testrun(4 == write_str(f, "0123"));
    testrun(written_is(f, "0123"));
    testrun(memory == ov_format_get_memory(f).start);

    // a chunk without content
    testrun(0 == write_str(f, ""));
    testrun(written_is(f, "0123"));

    // no chunk
    ov_buffer no_start = {.start = 0, .length = 2};
    testrun(-1 == ov_format_payload_write_chunk(f, 0));
    testrun(-1 == ov_format_payload_write_chunk(f, &no_start));
    testrun(-1 == mem_write_payload_chunk(f, 0, 0));
    testrun(-1 == mem_write_payload_chunk(f, &no_start, 0));
    testrun(-1 ==
            mem_write_payload_chunk(
                0, &(ov_buffer){.start = (uint8_t *)"x", .length = 1}, 0));
    testrun(written_is(f, "0123"));

    // up to the last octet but one
    testrun(5 == write_str(f, "45678"));
    testrun(written_is(f, "012345678"));

    // more than fits: what fits is written, and its count returned
    testrun(1 == write_str(f, "9ab"));
    testrun(written_is(f, "0123456789"));

    // full: an error, not "0 octets written"
    testrun(-1 == write_str(f, "c"));
    testrun(-1 == write_str(f, "cdefghijklmnopqrstuvwxyz"));

    // ... but nothing still is written to it
    testrun(0 == write_str(f, ""));

    testrun(written_is(f, "0123456789"));

    // not one octet outside of the memory given
    testrun('#' == area[0]);
    testrun('#' == area[11]);

    f = ov_format_close(f);
    testrun(0 == f);

    // closed: what was written still is there, the memory is of the caller
    testrun(0 == memcmp("#0123456789#", area, sizeof(area)));

    // exactly as much as fits, in one chunk
    memset(area, '#', sizeof(area));

    f = ov_format_from_memory(memory, 10, OV_WRITE);
    testrun(10 == write_str(f, "abcdefghij"));
    testrun(written_is(f, "abcdefghij"));
    testrun(-1 == write_str(f, "k"));
    f = ov_format_close(f);

    testrun(0 == memcmp("#abcdefghij#", area, sizeof(area)));

    // one more than fits, in one chunk
    memset(area, '#', sizeof(area));

    f = ov_format_from_memory(memory, 10, OV_WRITE);
    testrun(10 == write_str(f, "ABCDEFGHIJK"));
    testrun(written_is(f, "ABCDEFGHIJ"));
    f = ov_format_close(f);

    testrun(0 == memcmp("#ABCDEFGHIJ#", area, sizeof(area)));

    // memory of one octet
    memset(area, '#', sizeof(area));

    f = ov_format_from_memory(memory, 1, OV_WRITE);
    testrun(0 == write_str(f, ""));
    testrun(1 == write_str(f, "xy"));
    testrun(-1 == write_str(f, "z"));
    testrun(written_is(f, "x"));
    f = ov_format_close(f);

    testrun(0 == memcmp("#x##########", area, sizeof(area)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_mem_extend_for(void) {

    uint8_t *start = malloc(8);
    testrun(0 != start);
    memcpy(start, "01234567", 8);

    mem_data mem = {
        .start = start,
        .size = 8,
        .access_pointer = start + 5,
    };

    // room enough: nothing changes
    testrun(mem_extend_for(&mem, 0));
    testrun(mem_extend_for(&mem, 1));
    testrun(mem_extend_for(&mem, 3));
    testrun(start == mem.start);
    testrun(8 == mem.size);
    testrun(start + 5 == mem.access_pointer);

    // one octet more than there is room for: twice the size
    testrun(mem_extend_for(&mem, 4));
    testrun(16 == mem.size);
    testrun(mem.start + 5 == mem.access_pointer);
    testrun(0 == memcmp("01234567", mem.start, 8));

    // doubled until it fits: 5 + 60 need 128
    testrun(mem_extend_for(&mem, 60));
    testrun(128 == mem.size);
    testrun(mem.start + 5 == mem.access_pointer);
    testrun(0 == memcmp("01234567", mem.start, 8));

    // exactly the size doubled: 5 + 251
    testrun(mem_extend_for(&mem, 251));
    testrun(256 == mem.size);

    // the end tracker moves with the memory
    uint8_t *tracker = 0;
    mem.end_tracker = &tracker;

    testrun(mem_extend_for(&mem, 4096));
    testrun(8192 == mem.size);
    testrun(mem.start + 5 == mem.access_pointer);
    testrun(mem.access_pointer == tracker);
    testrun(0 == memcmp("01234567", mem.start, 8));

    mem.end_tracker = 0;

    /* What no memory can hold: refused, and the memory which is there is
     * neither freed nor moved */

    uint8_t *before = mem.start;

    // position + octets wraps
    testrun(!mem_extend_for(&mem, SIZE_MAX));
    testrun(!mem_extend_for(&mem, SIZE_MAX - 4));

    // does not wrap, but doubling the size does
    testrun(!mem_extend_for(&mem, SIZE_MAX - 5));
    testrun(!mem_extend_for(&mem, SIZE_MAX / 2 + 2));

    testrun(before == mem.start);
    testrun(8192 == mem.size);
    testrun(before + 5 == mem.access_pointer);
    testrun(0 == memcmp("01234567", mem.start, 8));

    // a size of 0 starts with 64 octets
    mem.size = 0;
    mem.access_pointer = mem.start;

    testrun(mem_extend_for(&mem, 0));
    testrun(0 == mem.size);

    testrun(mem_extend_for(&mem, 1));
    testrun(64 == mem.size);
    testrun(mem.start == mem.access_pointer);

    free(mem.start);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_write_auto_extend(void) {

    ov_format *f = ov_format_from_memory(0, 4, OV_WRITE);
    testrun(0 != f);

    mem_data *mem = get_mem_data(f);
    testrun(0 != mem);
    testrun(4 == mem->size);

    ov_buffer written = ov_format_get_memory(f);
    testrun(0 != written.start);
    testrun(0 == written.length);

    testrun(0 == write_str(f, ""));
    testrun(0 == ov_format_get_memory(f).length);
    testrun(4 == mem->size);

    // up to the size it was created with: nothing grows
    testrun(3 == write_str(f, "012"));
    testrun(1 == write_str(f, "3"));
    testrun(4 == mem->size);
    testrun(written_is(f, "0123"));

    // one octet more: twice the size, what was written is kept
    testrun(1 == write_str(f, "4"));
    testrun(8 == mem->size);
    testrun(written_is(f, "01234"));

    // exactly up to the new size
    testrun(3 == write_str(f, "567"));
    testrun(8 == mem->size);
    testrun(written_is(f, "01234567"));

    // a chunk which needs the size doubled more than once
    testrun(26 == write_str(f, "abcdefghijklmnopqrstuvwxyz"));
    testrun(64 == mem->size);
    testrun(written_is(f, "01234567abcdefghijklmnopqrstuvwxyz"));

    // invalid chunks
    ov_buffer no_start = {.start = 0, .length = 2};
    ov_buffer x = {.start = (uint8_t *)"x", .length = 1};

    testrun(-1 == ov_format_payload_write_chunk(f, 0));
    testrun(-1 == ov_format_payload_write_chunk(f, &no_start));
    testrun(-1 == mem_write_payload_chunk_auto_extend(f, 0, mem));
    testrun(-1 == mem_write_payload_chunk_auto_extend(f, &no_start, mem));
    testrun(-1 == mem_write_payload_chunk_auto_extend(f, &x, 0));

    // data without memory
    mem_data no_memory = {0};
    testrun(-1 == mem_write_payload_chunk_auto_extend(f, &x, &no_memory));
    testrun(-1 == mem_overwrite_payload_chunk(f, 0, &x, &no_memory));
    testrun(-1 == mem_write_payload_chunk_nocheck(&no_memory, &x));

    testrun(written_is(f, "01234567abcdefghijklmnopqrstuvwxyz"));
    testrun(64 == mem->size);

    // a chunk which cannot fit into any memory: refused, nothing is lost
    uint8_t *before = mem->start;
    ov_buffer huge = {.start = (uint8_t *)"x", .length = SIZE_MAX - 8};

    testrun(-1 == ov_format_payload_write_chunk(f, &huge));
    testrun(before == mem->start);
    testrun(64 == mem->size);
    testrun(written_is(f, "01234567abcdefghijklmnopqrstuvwxyz"));

    // still to be written to
    testrun(1 == write_str(f, "!"));
    testrun(written_is(f, "01234567abcdefghijklmnopqrstuvwxyz!"));

    // nothing to read from it
    testrun(!ov_format_has_more_data(f));
    testrun(0 == ov_format_payload_read_chunk(f, 0));

    f = ov_format_close(f);
    testrun(0 == f);

    /* Many chunks of lengths which do not fit the sizes, with the
     * memory moving in between */

    size_t const octets = 1024 * 1024 + 13;
    uint8_t *expected = pattern(octets);
    testrun(0 != expected);

    f = ov_format_from_memory(0, 1, OV_WRITE);
    testrun(0 != f);

    mem = get_mem_data(f);

    size_t done = 0;
    size_t chunk_octets = 1;

    while (done < octets) {

        if (chunk_octets > octets - done) {
            chunk_octets = octets - done;
        }

        ov_buffer chunk = {.start = expected + done, .length = chunk_octets};

        testrun((ssize_t)chunk_octets ==
                ov_format_payload_write_chunk(f, &chunk));

        done += chunk_octets;
        chunk_octets = (chunk_octets * 5) / 3 + 1;

        written = ov_format_get_memory(f);
        testrun(done == written.length);
        testrun(mem->start == written.start);
        testrun(mem->size >= done);
    }

    // a power of 2, as it was doubled from 1
    testrun(2 * 1024 * 1024 == mem->size);

    written = ov_format_get_memory(f);
    testrun(octets == written.length);
    testrun(0 == memcmp(expected, written.start, octets));

    // read back through a format which reads
    ov_format *reading =
        ov_format_from_memory(written.start, written.length, OV_READ);
    testrun(0 != reading);

    ov_buffer all = ov_format_payload_read_chunk_nocopy(reading, 0);
    testrun(octets == all.length);
    testrun(0 == memcmp(expected, all.start, octets));

    reading = ov_format_close(reading);

    f = ov_format_close(f);
    free(expected);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_overwrite(ov_format *f) {

    ov_buffer x = {.start = (uint8_t *)"x", .length = 1};
    ov_buffer no_start = {.start = 0, .length = 1};

    mem_data *mem = get_mem_data(f);
    testrun(0 != mem);

    // nothing written: nothing to overwrite
    testrun(-1 == overwrite_str(f, 0, "x"));
    testrun(-1 == overwrite_str(f, 1, "x"));
    testrun(0 == overwrite_str(f, 0, ""));
    testrun(-1 == overwrite_str(f, 1, ""));
    testrun(0 == ov_format_get_memory(f).length);

    testrun(8 == write_str(f, "01234567"));

    // at the start, in the middle, up to the end of what was written
    testrun(2 == overwrite_str(f, 0, "ab"));
    testrun(written_is(f, "ab234567"));

    testrun(3 == overwrite_str(f, 3, "cde"));
    testrun(written_is(f, "ab2cde67"));

    testrun(2 == overwrite_str(f, 6, "fg"));
    testrun(written_is(f, "ab2cdefg"));

    testrun(1 == overwrite_str(f, 7, "h"));
    testrun(written_is(f, "ab2cdefh"));

    /* One octet behind what was written: refused as a whole, even if the
     * memory has room behind it */
    testrun(-1 == overwrite_str(f, 7, "ij"));
    testrun(-1 == overwrite_str(f, 8, "i"));
    testrun(-1 == overwrite_str(f, 9, "i"));
    testrun(-1 == overwrite_str(f, 0, "012345678"));
    testrun(written_is(f, "ab2cdefh"));

    // offsets which wrap as a pointer
    testrun(-1 == overwrite_str(f, SIZE_MAX, "i"));
    testrun(-1 == overwrite_str(f, SIZE_MAX - 1, "ij"));
    testrun(-1 == overwrite_str(f, SIZE_MAX / 2 + 1, "i"));
    testrun(-1 == overwrite_str(f, (size_t)PTRDIFF_MAX, "i"));
    testrun(written_is(f, "ab2cdefh"));

    // nothing, up to the end and behind it
    testrun(0 == overwrite_str(f, 0, ""));
    testrun(0 == overwrite_str(f, 8, ""));
    testrun(-1 == overwrite_str(f, 9, ""));

    // all of it
    testrun(8 == overwrite_str(f, 0, "ABCDEFGH"));
    testrun(written_is(f, "ABCDEFGH"));

    // invalid arguments
    testrun(-1 == ov_format_payload_overwrite(0, 0, &x));
    testrun(-1 == ov_format_payload_overwrite(f, 0, 0));
    testrun(-1 == ov_format_payload_overwrite(f, 0, &no_start));
    testrun(-1 == mem_overwrite_payload_chunk(f, 0, 0, mem));
    testrun(-1 == mem_overwrite_payload_chunk(f, 0, &no_start, mem));
    testrun(-1 == mem_overwrite_payload_chunk(f, 0, &x, 0));
    testrun(written_is(f, "ABCDEFGH"));

    // overwriting does not move the position which is written at
    testrun(2 == write_str(f, "IJ"));
    testrun(written_is(f, "ABCDEFGHIJ"));

    // ... and what was appended can be overwritten
    testrun(2 == overwrite_str(f, 8, "ij"));
    testrun(-1 == overwrite_str(f, 9, "jk"));
    testrun(written_is(f, "ABCDEFGHij"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_overwrite(void) {

    // memory of the caller, larger than what is written
    uint8_t area[1 + 16 + 1] = {0};
    memset(area, '#', sizeof(area));

    ov_format *f = ov_format_from_memory(area + 1, 16, OV_WRITE);
    testrun(0 != f);
    testrun(0 < check_overwrite(f));
    f = ov_format_close(f);

    testrun(0 == memcmp("#ABCDEFGHij#######", area, sizeof(area)));

    // memory of the caller, exactly as large as what is written
    memset(area, '#', sizeof(area));

    f = ov_format_from_memory(area + 1, 10, OV_WRITE);
    testrun(0 != f);
    testrun(0 < check_overwrite(f));
    testrun(-1 == write_str(f, "k"));
    testrun(1 == overwrite_str(f, 9, "J"));
    f = ov_format_close(f);

    testrun(0 == memcmp("#ABCDEFGHiJ#######", area, sizeof(area)));

    // memory which grows: while it has room, and when it grows in between
    f = ov_format_from_memory(0, 64, OV_WRITE);
    testrun(0 != f);
    testrun(0 < check_overwrite(f));
    f = ov_format_close(f);

    f = ov_format_from_memory(0, 1, OV_WRITE);
    testrun(0 != f);
    testrun(0 < check_overwrite(f));

    // overwriting does not make it grow
    testrun(16 == get_mem_data(f)->size);
    testrun(-1 == overwrite_str(f, 10, "k"));
    testrun(-1 == overwrite_str(f, 15, "k"));
    testrun(16 == get_mem_data(f)->size);
    testrun(written_is(f, "ABCDEFGHij"));

    f = ov_format_close(f);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_get_memory(void) {

    ov_buffer memory = ov_format_get_memory(0);
    testrun(0 == memory.start);
    testrun(0 == memory.length);

    // through a format on top
    uint8_t area[16] = {0};

    ov_format *mem = ov_format_from_memory(area, sizeof(area), OV_WRITE);
    testrun(0 != mem);

    ov_format *top = pass_on_top_of(pass_on_top_of(mem));
    testrun(0 != top);
    testrun(OV_WRITE == top->mode);

    pass_writes = 0;
    pass_ready_calls = 0;
    pass_ready_result = true;

    testrun(5 == write_str(top, "hello"));
    testrun(2 == pass_writes);

    // each format on the way down is readied
    testrun(written_is(top, "hello"));
    testrun(2 == pass_ready_calls);
    testrun(area == ov_format_get_memory(top).start);

    // the memory format itself has nothing to ready
    testrun(written_is(mem, "hello"));
    testrun(4 == pass_ready_calls);

    // a format which cannot be readied: no memory
    pass_ready_result = false;

    memory = ov_format_get_memory(top);
    testrun(0 == memory.start);
    testrun(0 == memory.length);

    pass_ready_result = true;
    testrun(written_is(top, "hello"));

    top = ov_format_close(top);
    testrun(0 == top);
    testrun(0 == memcmp("hello", area, 5));

    // formats which read have no memory to get, neither have those on top
    mem = ov_format_from_memory(area, sizeof(area), OV_READ);
    top = pass_on_top_of(mem);
    testrun(0 != top);
    testrun(OV_READ == top->mode);

    testrun(0 == ov_format_get_memory(mem).start);
    testrun(0 == ov_format_get_memory(top).start);

    // ... but they read through
    ov_buffer chunk = ov_format_payload_read_chunk_nocopy(top, 5);
    testrun(area == chunk.start);
    testrun(5 == chunk.length);

    top = ov_format_close(top);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_attach_end_ptr_tracker(void) {

    uint8_t area[8] = {0};
    uint8_t *tracker = 0;

    ov_format *f = ov_format_from_memory(area, sizeof(area), OV_WRITE);
    testrun(0 != f);

    testrun(!ov_format_attach_end_ptr_tracker(0, 0));
    testrun(!ov_format_attach_end_ptr_tracker(f, 0));
    testrun(!ov_format_attach_end_ptr_tracker(0, &tracker));
    testrun(0 == tracker);
    testrun(0 == get_mem_data(f)->end_tracker);

    // attached: set at once
    testrun(ov_format_attach_end_ptr_tracker(f, &tracker));
    testrun(area == tracker);

    testrun(3 == write_str(f, "abc"));
    testrun(area + 3 == tracker);

    testrun(0 == write_str(f, ""));
    testrun(area + 3 == tracker);

    // overwriting does not move the end
    testrun(2 == overwrite_str(f, 0, "AB"));
    testrun(area + 3 == tracker);

    // a write which is cut off at the end of the memory
    testrun(5 == write_str(f, "defghijk"));
    testrun(area + 8 == tracker);

    testrun(-1 == write_str(f, "l"));
    testrun(area + 8 == tracker);

    // another tracker replaces the one before
    uint8_t *second = 0;
    testrun(ov_format_attach_end_ptr_tracker(f, &second));
    testrun(area + 8 == second);

    f = ov_format_close(f);

    // closing leaves the trackers alone
    testrun(area + 8 == tracker);
    testrun(area + 8 == second);

    // memory which grows: the tracker follows the memory when it moves
    tracker = 0;

    f = ov_format_from_memory(0, 2, OV_WRITE);
    testrun(0 != f);
    testrun(ov_format_attach_end_ptr_tracker(f, &tracker));
    testrun(ov_format_get_memory(f).start == tracker);

    uint8_t *large = pattern(100000);
    testrun(0 != large);

    ov_buffer chunk = {.start = large, .length = 100000};

    for (size_t i = 0; i < 4; ++i) {

        testrun(100000 == ov_format_payload_write_chunk(f, &chunk));

        ov_buffer written = ov_format_get_memory(f);
        testrun((i + 1) * 100000 == written.length);
        testrun(written.start + written.length == tracker);
    }

    free(large);
    f = ov_format_close(f);

    // attached through formats on top
    tracker = 0;

    ov_format *mem = ov_format_from_memory(area, sizeof(area), OV_WRITE);
    ov_format *top = pass_on_top_of(pass_on_top_of(mem));
    testrun(0 != top);

    testrun(ov_format_attach_end_ptr_tracker(top, &tracker));
    testrun(area == tracker);
    testrun(&tracker == get_mem_data(mem)->end_tracker);

    testrun(4 == write_str(top, "wxyz"));
    testrun(area + 4 == tracker);

    top = ov_format_close(top);

    // formats which read have no end to track, neither have those on top
    tracker = 0;

    mem = ov_format_from_memory(area, sizeof(area), OV_READ);
    top = pass_on_top_of(mem);
    testrun(0 != top);

    testrun(!ov_format_attach_end_ptr_tracker(mem, &tracker));
    testrun(!ov_format_attach_end_ptr_tracker(top, &tracker));
    testrun(0 == tracker);
    testrun(0 == get_mem_data(mem)->end_tracker);

    top = ov_format_close(top);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_buffered(void) {

    char first[] = "first data";

    testrun(0 == ov_format_buffered(0, 0));
    testrun(0 == ov_format_buffered(0, 10));
    testrun(0 == ov_format_buffered((uint8_t *)first, 0));

    ov_format *f = ov_format_buffered((uint8_t *)first, 10);
    testrun(0 != f);

    testrun(MEM_TYPE == f->type);
    testrun(OV_READ == f->mode);
    testrun(ov_format_has_more_data(f));

    /* Each read starts at the start of the data: reading does not
     * consume */

    for (size_t i = 0; i < 3; ++i) {

        ov_buffer chunk = ov_format_payload_read_chunk_nocopy(f, 0);
        testrun((uint8_t *)first == chunk.start);
        testrun(10 == chunk.length);
        testrun(ov_format_has_more_data(f));
    }

    // as many as requested, at most all of it
    ov_buffer chunk = ov_format_payload_read_chunk_nocopy(f, 1);
    testrun((uint8_t *)first == chunk.start);
    testrun(1 == chunk.length);

    chunk = ov_format_payload_read_chunk_nocopy(f, 9);
    testrun((uint8_t *)first == chunk.start);
    testrun(9 == chunk.length);

    chunk = ov_format_payload_read_chunk_nocopy(f, 10);
    testrun(10 == chunk.length);

    chunk = ov_format_payload_read_chunk_nocopy(f, 11);
    testrun((uint8_t *)first == chunk.start);
    testrun(10 == chunk.length);

    chunk = ov_format_payload_read_chunk_nocopy(f, SIZE_MAX);
    testrun(10 == chunk.length);

    ov_buffer *copy = ov_format_payload_read_chunk(f, 5);
    testrun(0 != copy);
    testrun(5 == copy->length);
    testrun(0 == memcmp("first", copy->start, 5));
    copy = ov_buffer_free(copy);

    // the data was not changed by reading it
    testrun(0 == strcmp("first data", first));

    // not to be written to
    testrun(-1 == write_str(f, "x"));
    testrun(-1 == overwrite_str(f, 0, "x"));
    testrun(0 == strcmp("first data", first));

    f = ov_format_close(f);
    testrun(0 == f);

    // only a memory format is read as a buffered one
    ov_format other = {.type = "other", .mode = OV_READ};
    chunk = impl_buffered_read_next_payload_chunk(&other, 0, 0);
    testrun(0 == chunk.start);
    testrun(0 == chunk.length);

    chunk = impl_buffered_read_next_payload_chunk(0, 0, 0);
    testrun(0 == chunk.start);
    testrun(0 == chunk.length);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_buffered_update(void) {

    char first[] = "first data";
    char second[] = "second";
    char third[] = "the third and longest data";

    ov_format *f = ov_format_buffered((uint8_t *)first, 10);
    testrun(0 != f);

    testrun(!ov_format_buffered_update(0, 0, 0));
    testrun(!ov_format_buffered_update(0, (uint8_t *)second, 6));
    testrun(!ov_format_buffered_update(f, 0, 6));
    testrun(!ov_format_buffered_update(f, (uint8_t *)second, 0));
    testrun(!ov_format_buffered_update(f, 0, 0));

    // refused: the data is the one before
    ov_buffer chunk = ov_format_payload_read_chunk_nocopy(f, 0);
    testrun((uint8_t *)first == chunk.start);
    testrun(10 == chunk.length);

    // shorter data
    testrun(ov_format_buffered_update(f, (uint8_t *)second, 6));

    chunk = ov_format_payload_read_chunk_nocopy(f, 0);
    testrun((uint8_t *)second == chunk.start);
    testrun(6 == chunk.length);
    testrun(ov_format_has_more_data(f));

    chunk = ov_format_payload_read_chunk_nocopy(f, 10);
    testrun((uint8_t *)second == chunk.start);
    testrun(6 == chunk.length);

    mem_data *mem = get_mem_data(f);
    testrun((uint8_t *)second == mem->start);
    testrun((uint8_t *)second == mem->access_pointer);
    testrun(6 == mem->size);

    // longer data
    testrun(ov_format_buffered_update(f, (uint8_t *)third, strlen(third)));

    chunk = ov_format_payload_read_chunk_nocopy(f, 0);
    testrun((uint8_t *)third == chunk.start);
    testrun(strlen(third) == chunk.length);
    testrun(ov_format_has_more_data(f));

    // the same data again, a part of it
    testrun(ov_format_buffered_update(f, (uint8_t *)third + 4, 5));

    ov_buffer *copy = ov_format_payload_read_chunk(f, 0);
    testrun(0 != copy);
    testrun(5 == copy->length);
    testrun(0 == memcmp("third", copy->start, 5));
    copy = ov_buffer_free(copy);

    // a format on top reads the data which is current
    ov_format *top = pass_on_top_of(f);
    testrun(0 != top);

    chunk = ov_format_payload_read_chunk_nocopy(top, 0);
    testrun((uint8_t *)third + 4 == chunk.start);
    testrun(5 == chunk.length);

    testrun(ov_format_buffered_update(f, (uint8_t *)first, 5));

    chunk = ov_format_payload_read_chunk_nocopy(top, 0);
    testrun((uint8_t *)first == chunk.start);
    testrun(5 == chunk.length);

    // ... but is no buffered format itself
    testrun(!ov_format_buffered_update(top, (uint8_t *)second, 6));

    chunk = ov_format_payload_read_chunk_nocopy(top, 0);
    testrun((uint8_t *)first == chunk.start);

    top = ov_format_close(top);

    // memory formats which are not buffered are not updated
    f = ov_format_from_memory((uint8_t *)first, 10, OV_READ);
    testrun(0 != f);
    testrun(!ov_format_buffered_update(f, (uint8_t *)second, 6));

    chunk = ov_format_payload_read_chunk_nocopy(f, 0);
    testrun((uint8_t *)first == chunk.start);
    testrun(10 == chunk.length);
    f = ov_format_close(f);

    uint8_t area[8] = {0};

    f = ov_format_from_memory(area, sizeof(area), OV_WRITE);
    testrun(0 != f);
    testrun(!ov_format_buffered_update(f, (uint8_t *)second, 6));
    testrun(3 == write_str(f, "abc"));
    testrun(0 == memcmp("abc", area, 3));
    f = ov_format_close(f);

    f = ov_format_from_memory(0, 8, OV_WRITE);
    testrun(0 != f);
    testrun(!ov_format_buffered_update(f, (uint8_t *)second, 6));
    testrun(3 == write_str(f, "abc"));
    testrun(written_is(f, "abc"));
    f = ov_format_close(f);

    // none of the data was written to
    testrun(0 == strcmp("first data", first));
    testrun(0 == strcmp("second", second));
    testrun(0 == strcmp("the third and longest data", third));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_format_mem", test_helpers,
            test_read_next_payload_chunk_from_mem,
            test_ov_format_from_memory_arguments, test_read, test_write_fixed,
            test_mem_extend_for, test_write_auto_extend, test_overwrite,
            test_ov_format_get_memory, test_ov_format_attach_end_ptr_tracker,
            test_ov_format_buffered, test_ov_format_buffered_update);

/*----------------------------------------------------------------------------*/

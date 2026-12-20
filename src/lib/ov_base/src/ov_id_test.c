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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include <ctype.h>
#include <ov_test/ov_test.h>

#include "ov_id.c"

/*----------------------------------------------------------------------------*/

static int test_ov_id_valid(void) {

    testrun(!ov_id_valid(0));
    testrun(!ov_id_valid(""));
    testrun(ov_id_valid("1"));
    testrun(ov_id_valid("123456789012345678901234567890123456"));
    testrun(!ov_id_valid("This string is too long by one char.."));
    testrun(
        !ov_id_valid("This string is way too long - ought to shorten it to 36 "
                     "chars"));

    ov_id id = {0};
    testrun(!ov_id_valid(id));

    testrun(ov_id_set(id, "arachnophobia"));
    testrun(ov_id_valid(id));

    testrun(ov_id_clear(id));
    testrun(!ov_id_valid(id));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_id_set(void) {

    testrun(!ov_id_set(0, 0));

    ov_id id = {0};

    testrun(!ov_id_set(id, 0));
    testrun(!ov_id_set(id, ""));
    testrun(!ov_id_set(0, "arbiter"));

    testrun(ov_id_set(id, "arbiter"));

    // to itself
    testrun(ov_id_set(id, id));
    testrun(0 == strcmp("arbiter", id));
    testrun(ov_id_match(id, "arbiter"));

    testrun(ov_id_set(id, "melanchthon-a fine name if you dead"));
    testrun(ov_id_match(id, "melanchthon-a fine name if you dead"));
    testrun(ov_id_set(id, "melanchthon-a fine name if you dead"));

    // desired ID string is too long
    testrun(!ov_id_set(id, "1234567890123456789012345678901234567"));

    // Can use ov_id as source as well?
    ov_id src = "abcdef";
    testrun(ov_id_set(id, src));
    testrun(ov_id_valid(id));
    testrun(ov_id_match(id, src));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_id_fill_with_uuid(void) {

    testrun(!ov_id_fill_with_uuid(0));

    for (size_t i = 0; i < 25; ++i) {

        ov_id id1;
        testrun(ov_id_fill_with_uuid(id1));
        testrun(ov_id_valid(id1));

        ov_id id2;
        testrun(ov_id_fill_with_uuid(id2));
        testrun(ov_id_valid(id2));

        testrun(!ov_id_match(id1, id2));

        fprintf(stderr, "id1 is %s, id2 is %s\n", id1, id2);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_id_match(void) {

    testrun(!ov_id_match(0, 0));

    testrun(!ov_id_match("anton", 0));
    testrun(!ov_id_match(0, "anton"));
    testrun(!ov_id_match("alpha", "bravo"));

    testrun(ov_id_match("alpha", "alpha"));

    // Check that the first 36 chars are taken into account
    testrun(!ov_id_match("alpha", "alphabravo"));

    testrun(ov_id_match("123456789012345678901234567890123456",
                        "123456789012345678901234567890123456"));

    testrun(!ov_id_match("123456789012345678901234567890123456",
                         "123456789012345678901234567890123456 trailing stuff "
                         "not to be ignored"));

    testrun(!ov_id_match("123456789012345678901234567890123456 trailing stuff "
                         "ignored",
                         "123456789012345678901234567890123456"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_id_array_reset(void) {
    // bool ov_id_array_reset(ov_id ids[], size_t capacity);

    testrun(!ov_id_array_reset(0, 0));

    ov_id ids[3] = {"a", "b222", "c333333"};

    size_t capacity = sizeof(ids) / sizeof(ids[0]);

    for (size_t i = 0; i < capacity; ++i) {
        fprintf(stderr, "ID %s\n", ids[i]);
    }

    testrun(ov_id_array_reset(ids, 0));
    testrun(ov_id_match(ids[0], "a"));
    testrun(ov_id_match(ids[1], "b222"));
    testrun(ov_id_match(ids[2], "c333333"));

    testrun(!ov_id_array_reset(0, capacity));
    testrun(ov_id_array_reset(ids, 1));

    testrun(!ov_id_valid(ids[0]));
    testrun(ov_id_match(ids[1], "b222"));
    testrun(ov_id_match(ids[2], "c333333"));

    for (size_t i = 0; i < capacity; ++i) {
        fprintf(stderr, "ID %s\n", ids[i]);
    }

    testrun(ov_id_array_reset(ids, capacity));

    testrun(!ov_id_valid(ids[0]));
    testrun(!ov_id_valid(ids[1]));
    testrun(!ov_id_valid(ids[2]));

    for (size_t i = 0; i < capacity; ++i) {
        fprintf(stderr, "ID %s\n", ids[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_id_array_add(void) {
    // bool ov_id_array_add(ov_id ids[], size_t capacity, const ov_id id);

    ov_id ids[3] = {0};

    testrun(!ov_id_array_add(0, 0, 0));
    testrun(!ov_id_array_add(ids, 0, 0));
    testrun(!ov_id_array_add(0, 3, 0));
    testrun(!ov_id_array_add(ids, 3, 0));

    testrun(!ov_id_array_add(0, 0, "a1"));
    testrun(!ov_id_array_add(ids, 0, "a1"));
    testrun(!ov_id_array_add(0, 3, "a1"));

    testrun(!ov_id_valid(ids[0]));
    testrun(!ov_id_valid(ids[1]));
    testrun(!ov_id_valid(ids[2]));

    testrun(ov_id_array_add(ids, 3, "a1"));
    testrun(ov_id_match(ids[0], "a1"));
    testrun(!ov_id_valid(ids[1]));
    testrun(!ov_id_valid(ids[2]));

    testrun(ov_id_array_add(ids, 3, "b22"));
    testrun(ov_id_match(ids[0], "a1"));
    testrun(ov_id_match(ids[1], "b22"));
    testrun(!ov_id_valid(ids[2]));

    testrun(!ov_id_array_add(ids, 2, "c33"));
    // not twice
    testrun(ov_id_array_add(ids, 3, "b22"));
    testrun(0 == ids[2][0]);
    testrun(ov_id_match(ids[0], "a1"));
    testrun(ov_id_match(ids[1], "b22"));
    testrun(!ov_id_valid(ids[2]));

    testrun(ov_id_array_add(ids, 3, "c333"));
    testrun(ov_id_match(ids[0], "a1"));
    testrun(ov_id_match(ids[1], "b22"));
    testrun(ov_id_match(ids[2], "c333"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_id_array_del(void) {
    // bool ov_id_array_del(ov_id ids[], size_t capacity, const ov_id id);

    ov_id ids[] = {"a", "b2", "c33"};

    testrun(!ov_id_array_del(0, 0, 0));
    testrun(!ov_id_array_del(ids, 0, 0));
    testrun(!ov_id_array_del(0, 3, 0));
    testrun(!ov_id_array_del(ids, 0, 0));
    testrun(!ov_id_array_del(ids, 3, 0));
    testrun(!ov_id_array_del(0, 0, "quota"));
    testrun(ov_id_array_del(ids, 0, "quota"));

    testrun(ov_id_match(ids[0], "a"));
    testrun(ov_id_match(ids[1], "b2"));
    testrun(ov_id_match(ids[2], "c33"));

    testrun(!ov_id_array_del(0, 3, "quota"));

    testrun(ov_id_match(ids[0], "a"));
    testrun(ov_id_match(ids[1], "b2"));
    testrun(ov_id_match(ids[2], "c33"));

    testrun(ov_id_array_del(ids, 3, "quota"));

    testrun(ov_id_match(ids[0], "a"));
    testrun(ov_id_match(ids[1], "b2"));
    testrun(ov_id_match(ids[2], "c33"));

    testrun(ov_id_array_del(ids, 3, "c33"));

    testrun(ov_id_match(ids[0], "a"));
    testrun(ov_id_match(ids[1], "b2"));
    testrun(!ov_id_valid(ids[2]));

    testrun(ov_id_array_del(ids, 3, "c33"));

    testrun(ov_id_match(ids[0], "a"));
    testrun(ov_id_match(ids[1], "b2"));
    testrun(!ov_id_valid(ids[2]));

    testrun(ov_id_array_del(ids, 3, "a"));

    testrun(!ov_id_valid(ids[0]));
    testrun(ov_id_match(ids[1], "b2"));
    testrun(!ov_id_valid(ids[2]));

    testrun(ov_id_array_del(ids, 3, "b2"));

    testrun(!ov_id_valid(ids[0]));
    testrun(!ov_id_valid(ids[1]));
    testrun(!ov_id_valid(ids[2]));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_id_array_get_index(void) {
    // ssize_t ov_id_array_get_index(ov_id const *uuids, size_t capacity, const
    // ov_id id);

    ov_id ids[] = {"a", "22", "ccc"};

    testrun(0 > ov_id_array_get_index(0, 0, 0));
    testrun(0 > ov_id_array_get_index(ids, 0, 0));
    testrun(0 > ov_id_array_get_index(0, 3, 0));
    testrun(0 > ov_id_array_get_index(ids, 3, 0));
    testrun(0 > ov_id_array_get_index(0, 0, "ccc"));
    testrun(0 > ov_id_array_get_index(ids, 0, "ccc"));
    testrun(2 == ov_id_array_get_index(ids, 3, "ccc"));
    testrun(0 > ov_id_array_get_index(ids, 2, "ccc"));
    testrun(0 > ov_id_array_get_index(ids, 3, "dddd"));
    testrun(1 == ov_id_array_get_index(ids, 3, "22"));
    testrun(0 == ov_id_array_get_index(ids, 3, "a"));

    return testrun_log_success();
}
/*----------------------------------------------------------------------------*/

int test_ov_id_uuid_digits(void) {

    // all 16 hex digits occur, 'f' included
    bool seen[16] = {false};

    for (size_t n = 0; n < 100; ++n) {

        ov_id id = {0};
        testrun(ov_id_fill_with_uuid(id));

        for (size_t i = 0; i < 36; ++i) {
            if ('-' == id[i])
                continue;
            testrun(isxdigit((unsigned char)id[i]));
            int d = isdigit((unsigned char)id[i]) ? id[i] - '0'
                                                  : tolower(id[i]) - 'a' + 10;
            seen[d] = true;
        }
    }

    for (size_t i = 0; i < 16; ++i) {
        testrun(seen[i]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_empty_id_and_uuid_bits(void) {

    /* The empty ID is the content of each unused slot: it must not be
     * found at the first one of them. */

    ov_id ids[3] = {0};

    testrun(ov_id_array_add(ids, 3, "one"));
    testrun(0 == ov_id_array_get_index(ids, 3, "one"));
    testrun(-1 == ov_id_array_get_index(ids, 3, ""));
    testrun(-1 == ov_id_array_get_index(ids, 3, "two"));

    testrun(ov_id_array_del(ids, 3, ""));
    testrun(0 == ov_id_array_get_index(ids, 3, "one"));

    /* Version 4 and the variant of RFC 4122. */

    for (size_t n = 0; n < 200; ++n) {

        ov_id id = {0};
        testrun(ov_id_fill_with_uuid(id));
        testrun(36 == strlen(id));
        testrun('4' == id[14]);
        testrun(('8' == id[19]) || ('9' == id[19]) || ('a' == id[19]) ||
                ('b' == id[19]));
        testrun(('-' == id[8]) && ('-' == id[13]) && ('-' == id[18]) &&
                ('-' == id[23]));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_id_array_iteration(void) {

    ov_id ids[5] = {{0}};

    testrun(!ov_id_clear(0));

    /* next: the index of the next slot in use behind last_index, -1 if
     * there is none */

    testrun(-1 == ov_id_array_next(0, 5, -1));
    testrun(-1 == ov_id_array_next(ids, 5, -1));
    testrun(-1 == ov_id_array_next(ids, 0, -1));

    testrun(ov_id_set(ids[1], "one"));
    testrun(ov_id_set(ids[3], "three"));
    testrun(ov_id_set(ids[4], "four"));

    testrun(1 == ov_id_array_next(ids, 5, -1));
    // anything in front of the array starts at its first slot
    testrun(1 == ov_id_array_next(ids, 5, -2));
    testrun(1 == ov_id_array_next(ids, 5, -1000));
    testrun(1 == ov_id_array_next(ids, 5, 0));
    testrun(3 == ov_id_array_next(ids, 5, 1));
    testrun(3 == ov_id_array_next(ids, 5, 2));
    testrun(4 == ov_id_array_next(ids, 5, 3));
    testrun(-1 == ov_id_array_next(ids, 5, 4));
    testrun(-1 == ov_id_array_next(ids, 5, 100));
    // the capacity ends the array
    testrun(-1 == ov_id_array_next(ids, 3, 1));
    testrun(-1 == ov_id_array_next(ids, 1, -1));

    // all slots in use are visited once, in order
    size_t visited = 0;
    ssize_t expected[] = {1, 3, 4};
    for (ssize_t i = ov_id_array_next(ids, 5, -1); i >= 0;
         i = ov_id_array_next(ids, 5, i)) {
        testrun(visited < 3);
        testrun(expected[visited] == i);
        visited++;
    }
    testrun(3 == visited);

    testrun(ov_id_array_del(ids, 5, "three"));
    testrun(4 == ov_id_array_next(ids, 5, 1));
    testrun(1 == ov_id_array_get_index(ids, 5, "one"));
    testrun(-1 == ov_id_array_get_index(ids, 5, "three"));
    testrun(-1 == ov_id_array_get_index(ids, 1, "one"));
    // the empty ID is no ID: neither found nor deleted
    testrun(-1 == ov_id_array_get_index(ids, 5, ""));
    testrun(ov_id_array_del(ids, 5, ""));
    testrun(-1 == ov_id_array_get_index(0, 5, "one"));
    testrun(-1 == ov_id_array_get_index(ids, 5, 0));
    testrun(!ov_id_array_del(0, 5, "one"));
    testrun(!ov_id_array_del(ids, 5, 0));
    // an ID which is not there is deleted already
    testrun(ov_id_array_del(ids, 5, "nine"));
    testrun(1 == ov_id_array_next(ids, 5, -1));

    // add takes the first free slot, a full array takes nothing
    testrun(ov_id_array_add(ids, 5, "new"));
    testrun(0 == ov_id_array_get_index(ids, 5, "new"));
    testrun(ov_id_array_add(ids, 5, "two"));
    testrun(ov_id_array_add(ids, 5, "three"));
    testrun(2 == ov_id_array_get_index(ids, 5, "two"));
    testrun(3 == ov_id_array_get_index(ids, 5, "three"));
    testrun(!ov_id_array_add(ids, 5, "six"));
    testrun(-1 == ov_id_array_get_index(ids, 5, "six"));
    testrun(!ov_id_array_add(0, 5, "six"));
    testrun(!ov_id_array_add(ids, 5, 0));
    testrun(!ov_id_array_reset(0, 5));

    // reset: only the slots within the capacity given
    testrun(ov_id_array_reset(ids, 4));
    testrun(4 == ov_id_array_next(ids, 5, -1));
    testrun(ov_id_array_reset(ids, 5));
    testrun(-1 == ov_id_array_next(ids, 5, -1));

    /* match: equal up to the terminator, which both need to have */

    ov_id full_1 = {0};
    ov_id full_2 = {0};
    memset(full_1, 'a', sizeof(ov_id) - 1);
    memset(full_2, 'a', sizeof(ov_id) - 1);

    testrun(!ov_id_match(0, 0));
    testrun(!ov_id_match(full_1, 0));
    testrun(!ov_id_match(0, full_1));
    testrun(ov_id_match(full_1, full_2));
    full_2[35] = 'b';
    testrun(!ov_id_match(full_1, full_2));
    full_2[35] = 0;
    testrun(!ov_id_match(full_1, full_2));
    testrun(!ov_id_match(full_2, full_1));
    testrun(!ov_id_match("", ""));
    testrun(!ov_id_match("", "a"));
    testrun(!ov_id_match("a", ""));
    testrun(ov_id_match("abc", "abc"));
    testrun(!ov_id_match("abc", "abd"));
    testrun(!ov_id_match("abc", "abcd"));
    // what is behind the terminator does not count
    char tail_1[] = "ab\0x";
    char tail_2[] = "ab\0y";
    testrun(ov_id_match(tail_1, tail_2));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_id", test_ov_id_valid, test_ov_id_set,
            test_ov_id_fill_with_uuid, test_ov_id_match, test_ov_id_array_reset,
            test_ov_id_array_add, test_ov_id_array_del,
            test_ov_id_array_get_index, test_ov_id_uuid_digits,
            check_empty_id_and_uuid_bits, check_id_array_iteration);

/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_hashtable_test.c
        @author         Michael Beer

        @date           2019-02-20

        @ingroup        ov_hashtable

        @brief          Unit tests of


        ------------------------------------------------------------------------
*/
#include <limits.h>
#include "ov_hashtable.c"
#include <ov_test/ov_test.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER
 *
 *      ------------------------------------------------------------------------
 */

bool count_value(void const *key, void const *value, void *additional_arg) {

    UNUSED(key);

    OV_ASSERT(additional_arg);

    size_t *value_counter = additional_arg;

    if (0 == value)
        return false;

    uint8_t const *index = value;

    ++value_counter[*index];

    return true;
}

/*---------------------------------------------------------------------------*/

bool dummy_processor(void const *key, void const *value, void *arg) {

    UNUSED(arg);
    UNUSED(key);
    UNUSED(value);

    return true;
}

/*---------------------------------------------------------------------------*/

bool free_value(void const *key, void const *value, void *additional_arg) {

    UNUSED(additional_arg);
    UNUSED(key);

    free((void *)value);

    return true;
}

/*---------------------------------------------------------------------------*/

uint64_t shash(const void *key) {

    OV_ASSERT(key);

    const char *key_char = (const char *)key;
    return (size_t)key_char[0];
}

/*---------------------------------------------------------------------------*/

void *dummy_copy(const void *key) { return (void *)key; }

/*---------------------------------------------------------------------------*/

int scmp(const void *key1, const void *key2) { return key1 - key2; }

/*----------------------------------------------------------------------------*/

int test_ov_hashtable_create(void) {

    testrun(0 == ov_hashtable_create(0, (ov_hashtable_funcs){0}));

    ov_hashtable *table =
        ov_hashtable_create(1, (ov_hashtable_funcs){.key_free = free,
                                                    .key_copy = dummy_copy,
                                                    .key_cmp = scmp,
                                                    .hash = shash});

    testrun(table);
    testrun(free == table->funcs.key_free);
    testrun(dummy_copy == table->funcs.key_copy);
    testrun(table->funcs.key_copy);
    testrun(scmp == table->funcs.key_cmp);
    testrun(shash == table->funcs.hash);
    testrun(1 == table->number_of_buckets);
    testrun(table->entries);

    testrun(0 == ov_hashtable_free(table));

    table = ov_hashtable_create(1, (ov_hashtable_funcs){0});

    testrun(table);
    testrun(table->funcs.key_free);
    testrun(table->funcs.key_copy);
    testrun(table->funcs.key_cmp);
    testrun(table->funcs.hash);
    testrun(1 == table->number_of_buckets);
    testrun(table->entries);

    testrun(0 == ov_hashtable_free(table));

    table = ov_hashtable_create(17, (ov_hashtable_funcs){0});

    testrun(table);
    testrun(table->funcs.key_free);
    testrun(table->funcs.key_copy);
    testrun(table->funcs.key_cmp);
    testrun(table->funcs.hash);
    testrun(17 == table->number_of_buckets);
    testrun(table->entries);

    testrun(0 == ov_hashtable_free(table));

    table = ov_hashtable_create(107, (ov_hashtable_funcs){0});

    testrun(table);
    testrun(table->funcs.key_free);
    testrun(table->funcs.key_copy);
    testrun(table->funcs.key_cmp);
    testrun(table->funcs.hash);
    testrun(107 == table->number_of_buckets);
    testrun(table->entries);

    testrun(0 == ov_hashtable_free(table));

    table = ov_hashtable_create(
        1, (ov_hashtable_funcs){.key_cmp = scmp, .hash = shash});

    testrun(table);
    testrun(table->funcs.key_free);
    testrun(table->funcs.key_copy);
    testrun(scmp == table->funcs.key_cmp);
    testrun(shash == table->funcs.hash);
    testrun(1 == table->number_of_buckets);
    testrun(table->entries);

    testrun(0 == ov_hashtable_free(table));

    return testrun_log_success();
}

/*-----------------------------------------------------------------------------
  -                          check_get_entry_for()
  ----------------------------------------------------------------------------*/

int check_get_entry_for(void) {

    const size_t NUM_ELEMENTS = UINT8_MAX;

    int value[] = {17, 19, 21, 23, 29, 31, 37};

    const size_t value_len = sizeof(value) / sizeof(value[0]);

    char *key[] = {"abc", "bcd", "bcc"};

    testrun(shash(key[0]) != shash(key[1]));
    testrun(shash(key[0]) != shash(key[2]));
    testrun(shash(key[1]) == shash(key[2]));

    testrun(0 == get_entry_for(0, key[0]));
    testrun(0 == get_entry_for(0, key[1]));
    testrun(0 == get_entry_for(0, key[2]));

    ov_hashtable *table = ov_hashtable_create(
        NUM_ELEMENTS, (ov_hashtable_funcs){.key_cmp = scmp, .hash = shash});

    testrun(0 == get_entry_for(0, key[0]));
    testrun(0 == get_entry_for(0, key[1]));
    testrun(0 == get_entry_for(0, key[2]));

    struct table_entry *entry = get_entry_for(table, key[0]);

    testrun(entry && (0 == entry->next));

    entry->next = calloc(1, sizeof(struct table_entry));

    entry->next->key = key[0];

    entry->next->value = &value[0];

    for (size_t i = 1; i < value_len; ++i) {

        entry = get_entry_for(table, key[0]);

        /* Since key has been set before, the entry should be occupied
         */
        testrun(entry && (0 != entry->next));
        testrun(0 == strcmp(entry->next->key, key[0]));
        testrun(entry->next->value == &value[i - 1]);

        entry->next->value = &value[i];
    }

    /* Set different key - a new entry should be retrieved */
    entry = get_entry_for(table, key[1]);

    testrun(entry && (0 == entry->next));

    entry->next = calloc(1, sizeof(struct table_entry));

    entry->next->key = key[1];
    entry->next->value = &value[0];

    for (size_t i = 1; i < value_len; ++i) {

        entry = get_entry_for(table, key[1]);

        /* Since key has been set before, the entry should be occupied
         */
        testrun(entry && (0 != entry->next));
        testrun(0 == strcmp(entry->next->key, key[1]));
        testrun(entry->next->value == &value[i - 1]);

        entry->next->value = &value[i];
    }

    /* Set a different key with same hash value as previous key -
     * different entry should be used, but with its predecessor being the
     * last entry */
    testrun(shash(key[1]) == shash(key[2]));

    struct table_entry *another = get_entry_for(table, key[2]);

    testrun(another && (0 == another->next));

    testrun(0 == strcmp(another->key, key[1]));

    another->next = calloc(1, sizeof(struct table_entry));

    another->next->key = key[2];
    another->next->value = &value[0];

    for (size_t i = 1; i < value_len; ++i) {

        another = get_entry_for(table, key[2]);

        /* Since key has been set before, the another should be occupied
         */
        testrun(another && (0 != another->next));

        testrun(0 == strcmp(another->key, key[1]));

        testrun(0 == strcmp(another->next->key, key[2]));
        testrun(another->next->value == &value[i - 1]);

        another->next->value = &value[i];
    }

    testrun(0 == ov_hashtable_free(table));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static int test_ov_hashtable_contains(void) {

    testrun(!ov_hashtable_contains(0, 0));

    char const *keys[] = {"abba", "babba", "cabba"};

    size_t num_keys = sizeof(keys) / sizeof(keys[0]);

    for (size_t i = 0; i < num_keys; ++i) {
        testrun(!ov_hashtable_contains(0, keys[i]));
    }

    ov_hashtable *table = ov_hashtable_create(
        1, (ov_hashtable_funcs){.key_cmp =
                                    (int (*)(const void *, const void *))strcmp,
                                .hash = shash});

    testrun(!ov_hashtable_contains(table, 0));

    for (size_t i = 0; i < num_keys; ++i) {
        testrun(!ov_hashtable_contains(table, keys[i]));
    }

    testrun(0 == ov_hashtable_set(table, keys[0], (void *)keys[0]));

    testrun(ov_hashtable_contains(table, keys[0]));

    for (size_t i = 1; i < num_keys; ++i) {
        testrun(!ov_hashtable_contains(table, keys[i]));
    }

    testrun(0 == ov_hashtable_set(table, keys[1], (void *)keys[1]));

    testrun(ov_hashtable_contains(table, keys[0]));
    testrun(ov_hashtable_contains(table, keys[1]));

    for (size_t i = 2; i < num_keys; ++i) {
        testrun(!ov_hashtable_contains(table, keys[i]));
    }

    testrun(0 == ov_hashtable_set(table, keys[2], (void *)keys[2]));

    testrun(ov_hashtable_contains(table, keys[0]));
    testrun(ov_hashtable_contains(table, keys[1]));
    testrun(ov_hashtable_contains(table, keys[2]));

    for (size_t i = 3; i < num_keys; ++i) {
        testrun(!ov_hashtable_contains(table, keys[i]));
    }

    table = ov_hashtable_free(table);
    testrun(0 == table);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_hashtable_get(void) {

    const char *keys[] = {"a",
                          "b",
                          "aa",
                          "c",
                          "ab",
                          "bb",
                          "def",
                          "Imagine you were at my station"
                          "And you brought your motor to me"
                          "Your a burner yeah a real motor car"
                          "Said you wanna get your order filled"
                          "Made me shiver when I put it in"
                          "Pumping just won't do ya know luckily for you"
                          ""
                          "Whoever thought you'd be better"
                          "At turning a screw than me"
                          "I do it for my life"
                          "Made my drive shaft crank"
                          "Made my pistons bulge"
                          "Made my ball bearing melt from the heat"
                          "Oh yeah yeah"
                          ""
                          "We were shifting hard when we took off"
                          "Put tonight all four on the floor"
                          "When we hit top end you know it feels to slow"
                          "Said you wanna get your order filled"
                          "Made me shiver when I put it in"
                          "Pumping just won't do ya know luckily for you"
                          ""
                          "Whoever thought you'd be better"
                          "At turning a screw than me"
                          "I do it for my life"
                          "Made my drive shaft crank"
                          "Made my pistons bulge"
                          "Made my ball bearing melt from the heat"
                          "Oh yeah yeah"
                          "Oh!"
                          ""
                          "I'm giving you my room service"
                          "And ya know it's more than enough"
                          "Oh one more time ya know I'm in love"
                          ""
                          "Whoever thought you'd be better"
                          "At turning a screw than me"
                          "I do it for my life"
                          "Made my drive shaft crank"
                          "Made my pistons bulge"
                          "Made my ball bearing melt from the heat"
                          "Oh yeah yeah!"
                          ""
                          "Imagine you were at my station"
                          "And you brought your motor to me"
                          "With all four on the floor I feel what's in "
                          "store"
                          ""
                          "Whoever thought you'd be better"
                          "At turning a screw than me"
                          "I do it for my life"
                          "Made my drive shaft crank"
                          "Made my pistons bulge"
                          "Made my ball bearing melt from the heat"
                          "Oh yeah yeah!",
                          "screw it we ran out of chars"};

    const size_t keys_len = sizeof(keys) / sizeof(keys[0]);

    testrun(0 == ov_hashtable_get(0, 0));

    ov_hashtable *table = ov_hashtable_create(
        1, (ov_hashtable_funcs){.key_cmp =
                                    (int (*)(const void *, const void *))strcmp,
                                .hash = shash});

    testrun(0 == ov_hashtable_get(table, 0));
    testrun(0 == ov_hashtable_get(table, keys[0]));

    testrun(0 == ov_hashtable_set(table, keys[0], (void *)keys[1]));
    testrun(keys[1] == ov_hashtable_get(table, keys[0]));

    testrun(keys[1] == ov_hashtable_set(table, keys[0], (void *)keys[2]));
    testrun(keys[2] == ov_hashtable_get(table, keys[0]));

    for (size_t i = 1; i < keys_len; ++i) {

        testrun(0 == ov_hashtable_set(table, keys[i], (void *)keys[i - 1]));
        testrun(keys[i - 1] == ov_hashtable_get(table, keys[i]));
    }

    testrun(0 == ov_hashtable_free(table));

    /* Repeat but with more buckets */
    table = ov_hashtable_create(
        3, (ov_hashtable_funcs){.key_cmp =
                                    (int (*)(const void *, const void *))strcmp,
                                .hash = shash});

    testrun(0 == ov_hashtable_get(table, 0));
    testrun(0 == ov_hashtable_get(table, keys[0]));

    testrun(0 == ov_hashtable_set(table, keys[0], (void *)keys[1]));
    testrun(keys[1] == ov_hashtable_get(table, keys[0]));

    testrun(keys[1] == ov_hashtable_set(table, keys[0], (void *)keys[2]));
    testrun(keys[2] == ov_hashtable_get(table, keys[0]));

    for (size_t i = 1; i < keys_len; ++i) {

        testrun(0 == ov_hashtable_set(table, keys[i], (void *)keys[i - 1]));
        testrun(keys[i - 1] == ov_hashtable_get(table, keys[i]));
    }

    testrun(0 == ov_hashtable_free(table));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_hashtable_set(void) {

    const size_t NUM_ELEMENTS = UINT8_MAX;

    int value[] = {17, 19, 21, 23, 29, 31, 37};

    const size_t value_len = sizeof(value) / sizeof(value[0]);

    char *key[] = {"abc", "bcd", "bcc"};

    testrun(shash(key[0]) != shash(key[1]));
    testrun(shash(key[0]) != shash(key[2]));
    testrun(shash(key[1]) == shash(key[2]));

    testrun(0 == ov_hashtable_set(0, 0, 0));
    testrun(0 == ov_hashtable_set(0, 0, &value[0]));
    testrun(0 == ov_hashtable_set(0, key[0], &value[0]));
    testrun(0 == ov_hashtable_set(0, key[0], 0));

    ov_hashtable *table = ov_hashtable_create(
        NUM_ELEMENTS,
        (ov_hashtable_funcs){.key_cmp =
                                 (int (*)(const void *, const void *))strcmp,
                             .hash = shash});

    testrun(0 == ov_hashtable_set(table, key[0], &value[0]));

    for (size_t i = 1; i < value_len; ++i) {
        testrun(&value[i - 1] == ov_hashtable_set(table, key[0], &value[i]));
    }

    testrun(0 == ov_hashtable_set(table, key[1], &value[0]));

    for (size_t i = 1; i < value_len; ++i) {
        testrun(&value[i - 1] == ov_hashtable_set(table, key[1], &value[i]));
    }

    /* Can be inserted despite the fact that there is a clash in hash values
     * with key[1] */
    testrun(0 == ov_hashtable_set(table, key[2], &value[0]));

    for (size_t i = 1; i < value_len; ++i) {
        testrun(&value[i - 1] == ov_hashtable_set(table, key[2], &value[i]));
    }

    testrun(&value[value_len - 1] ==
            ov_hashtable_set(table, key[0], &value[0]));

    testrun(0 == ov_hashtable_free(table));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_hashtable_remove(void) {

    const char *keys[] = {"a",
                          "b",
                          "aa",
                          "c",
                          "ab",
                          "bb",
                          "def",
                          "Imagine you were at my station"
                          "And you brought your motor to me"
                          "Your a burner yeah a real motor car"
                          "Said you wanna get your order filled"
                          "Made me shiver when I put it in"
                          "Pumping just won't do ya know luckily for you"
                          ""
                          "Whoever thought you'd be better"
                          "At turning a screw than me"
                          "I do it for my life"
                          "Made my drive shaft crank"
                          "Made my pistons bulge"
                          "Made my ball bearing melt from the heat"
                          "Oh yeah yeah"
                          ""
                          "We were shifting hard when we took off"
                          "Put tonight all four on the floor"
                          "When we hit top end you know it feels to slow"
                          "Said you wanna get your order filled"
                          "Made me shiver when I put it in"
                          "Pumping just won't do ya know luckily for you"
                          ""
                          "Whoever thought you'd be better"
                          "At turning a screw than me"
                          "I do it for my life"
                          "Made my drive shaft crank"
                          "Made my pistons bulge"
                          "Made my ball bearing melt from the heat"
                          "Oh yeah yeah"
                          "Oh!"
                          ""
                          "I'm giving you my room service"
                          "And ya know it's more than enough"
                          "Oh one more time ya know I'm in love"
                          ""
                          "Whoever thought you'd be better"
                          "At turning a screw than me"
                          "I do it for my life"
                          "Made my drive shaft crank"
                          "Made my pistons bulge"
                          "Made my ball bearing melt from the heat"
                          "Oh yeah yeah!"
                          ""
                          "Imagine you were at my station"
                          "And you brought your motor to me"
                          "With all four on the floor I feel what's in "
                          "store"
                          ""
                          "Whoever thought you'd be better"
                          "At turning a screw than me"
                          "I do it for my life"
                          "Made my drive shaft crank"
                          "Made my pistons bulge"
                          "Made my ball bearing melt from the heat"
                          "Oh yeah yeah!",
                          "screw it we ran out of chars"};

    const size_t keys_len = sizeof(keys) / sizeof(keys[0]);

    testrun(0 == ov_hashtable_remove(0, 0));

    ov_hashtable *table = ov_hashtable_create(
        1, (ov_hashtable_funcs){.key_cmp =
                                    (int (*)(const void *, const void *))strcmp,
                                .hash = shash});

    testrun(0 == ov_hashtable_remove(table, 0));
    testrun(0 == ov_hashtable_remove(table, keys[0]));

    /* Ok, now put something in the table */
    testrun(0 == ov_hashtable_set(table, keys[0], (void *)keys[1]));
    testrun(keys[1] == ov_hashtable_remove(table, "a"));

    /* Table should be empty again */
    testrun(0 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun(0 == ov_hashtable_set(table, keys[0], (void *)keys[1]));
    testrun(keys[1] == ov_hashtable_get(table, keys[0]));

    testrun(keys[1] == ov_hashtable_set(table, keys[0], (void *)keys[2]));
    testrun(keys[2] == ov_hashtable_get(table, keys[0]));

    for (size_t i = 1; i < keys_len; ++i) {

        testrun(0 == ov_hashtable_set(table, keys[i], (void *)keys[i - 1]));
        testrun(keys[i - 1] == ov_hashtable_get(table, keys[i]));

        /* We expect the table to contain i + 1 entries */
        testrun(i + 1 == ov_hashtable_for_each(table, dummy_processor, 0));
    }

    /* We expect the table to contain  keys_len  entries */
    testrun(keys_len == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun((void *)keys[3] == ov_hashtable_remove(table, "ab"));
    testrun(keys_len - 1 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun((void *)keys[0] == ov_hashtable_remove(table, "b"));
    testrun(keys_len - 2 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun((void *)keys[2] == ov_hashtable_remove(table, "c"));
    testrun(keys_len - 3 == ov_hashtable_for_each(table, dummy_processor, 0));

    /* We altered this one */
    testrun((void *)keys[2] == ov_hashtable_remove(table, "a"));
    testrun(keys_len - 4 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun((void *)keys[1] == ov_hashtable_remove(table, "aa"));
    testrun(keys_len - 5 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun(0 == ov_hashtable_free(table));

    /* Repeat but with more buckets */
    table = ov_hashtable_create(
        3, (ov_hashtable_funcs){.key_cmp =
                                    (int (*)(const void *, const void *))strcmp,
                                .hash = shash});

    testrun(0 == ov_hashtable_remove(table, 0));
    testrun(0 == ov_hashtable_remove(table, keys[0]));

    /* Ok, now put something in the table */
    testrun(0 == ov_hashtable_set(table, keys[0], (void *)keys[1]));
    testrun(keys[1] == ov_hashtable_remove(table, "a"));

    /* Table should be empty again */
    testrun(0 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun(0 == ov_hashtable_set(table, keys[0], (void *)keys[1]));
    testrun(keys[1] == ov_hashtable_get(table, keys[0]));

    testrun(keys[1] == ov_hashtable_set(table, keys[0], (void *)keys[2]));
    testrun(keys[2] == ov_hashtable_get(table, keys[0]));

    for (size_t i = 1; i < keys_len; ++i) {

        testrun(0 == ov_hashtable_set(table, keys[i], (void *)keys[i - 1]));
        testrun(keys[i - 1] == ov_hashtable_get(table, keys[i]));

        /* We expect the table to contain i + 1 entries */
        testrun(i + 1 == ov_hashtable_for_each(table, dummy_processor, 0));
    }

    /* We expect the table to contain  keys_len  entries */
    testrun(keys_len == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun((void *)keys[3] == ov_hashtable_remove(table, "ab"));
    testrun(keys_len - 1 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun((void *)keys[0] == ov_hashtable_remove(table, "b"));
    testrun(keys_len - 2 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun((void *)keys[2] == ov_hashtable_remove(table, "c"));
    testrun(keys_len - 3 == ov_hashtable_for_each(table, dummy_processor, 0));

    /* We altered this one */
    testrun((void *)keys[2] == ov_hashtable_remove(table, "a"));
    testrun(keys_len - 4 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun((void *)keys[1] == ov_hashtable_remove(table, "aa"));
    testrun(keys_len - 5 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun(0 == ov_hashtable_free(table));

    /* Repeat with using 'real' string values as keys and automatic
     * key mem management */

    table = ov_hashtable_create(
        3, (ov_hashtable_funcs){.key_free = free,
                                .key_copy = (void *(*)(const void *))strdup,
                                .key_cmp =
                                    (int (*)(const void *, const void *))strcmp,
                                .hash = shash});

    testrun(0 == ov_hashtable_remove(table, 0));
    testrun(0 == ov_hashtable_remove(table, keys[0]));

    /* Ok, now put something in the table */
    testrun(0 == ov_hashtable_set(table, keys[0], (void *)keys[1]));
    testrun(keys[1] == ov_hashtable_remove(table, "a"));

    /* Table should be empty again */
    testrun(0 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun(0 == ov_hashtable_set(table, keys[0], (void *)keys[1]));
    testrun(keys[1] == ov_hashtable_get(table, keys[0]));

    testrun(keys[1] == ov_hashtable_set(table, keys[0], (void *)keys[2]));
    testrun(keys[2] == ov_hashtable_get(table, keys[0]));

    for (size_t i = 1; i < keys_len; ++i) {

        testrun(0 == ov_hashtable_set(table, keys[i], (void *)keys[i - 1]));
        testrun(keys[i - 1] == ov_hashtable_get(table, keys[i]));

        /* We expect the table to contain i + 1 entries */
        testrun(i + 1 == ov_hashtable_for_each(table, dummy_processor, 0));
    }

    /* We expect the table to contain  keys_len  entries */
    testrun(keys_len == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun((void *)keys[3] == ov_hashtable_remove(table, "ab"));
    testrun(keys_len - 1 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun((void *)keys[0] == ov_hashtable_remove(table, "b"));
    testrun(keys_len - 2 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun((void *)keys[2] == ov_hashtable_remove(table, "c"));
    testrun(keys_len - 3 == ov_hashtable_for_each(table, dummy_processor, 0));

    /* We altered this one */
    testrun((void *)keys[2] == ov_hashtable_remove(table, "a"));
    testrun(keys_len - 4 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun((void *)keys[1] == ov_hashtable_remove(table, "aa"));
    testrun(keys_len - 5 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun(0 == ov_hashtable_free(table));
    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_hashtable_for_each(void) {

    /* This test checks functionality of ov_hashtable_for_each.
     * But it also demonstrates a real-life application of
     * ov_hashtable_for_each():
     * Free values stored in the hashtable before termination of the hash
     * table
     */
    const uint8_t start_value = 30;
    const uint8_t end_value = 120;
    const size_t number_of_set_values = 1 + end_value - start_value;

    size_t counters[1 + UINT8_MAX] = {0};

    const size_t num_counters = sizeof(counters) / sizeof(size_t);

    testrun(0 == ov_hashtable_for_each(0, 0, 0));
    testrun(0 == ov_hashtable_for_each(0, count_value, 0));
    testrun(0 == ov_hashtable_for_each(0, count_value, &counters));

    ov_hashtable *table = ov_hashtable_create(
        5, (ov_hashtable_funcs){.key_cmp = scmp, .hash = shash});

    testrun(0 == ov_hashtable_for_each(table, count_value, &counters));

    for (size_t i = 0; i < num_counters; ++i) {

        testrun(0 == counters[i]);
    }

    /* The keys are read by the hash function: they point into an array
     * of their own, not behind a variable on the stack. */
    static const char key_bytes[UINT8_MAX + 1] = {0};

    for (uint8_t v = start_value; v <= end_value; ++v) {

        uint8_t *vp = calloc(1, sizeof(uint8_t));
        *vp = v;

        /*     Must be a pointer with different values, therefore we use
         *                    `address of v` plus `value of v`
         *                                     |
         *                                     V */
        testrun(0 == ov_hashtable_set(table, key_bytes + v, vp));
    }

    testrun(number_of_set_values ==
            ov_hashtable_for_each(table, count_value, &counters));

    for (size_t i = 0; i < start_value; ++i) {

        testrun(0 == counters[i]);
    }

    for (size_t i = start_value; i <= end_value; ++i) {

        testrun(1 == counters[i]);
    }

    for (size_t i = 1 + end_value; i <= UINT8_MAX; ++i) {

        testrun(0 == counters[i]);
    }

    /* add one more value, check */

    uint8_t v = 0;
    uint8_t *vp = calloc(1, sizeof(uint8_t));
    *vp = v;

    testrun(0 == ov_hashtable_set(table, &v, vp));

    testrun(number_of_set_values + 1 ==
            ov_hashtable_for_each(table, count_value, &counters));

    testrun(1 == counters[0]);

    for (size_t i = 1; i < start_value; ++i) {

        testrun(0 == counters[i]);
    }

    for (size_t i = start_value; i <= end_value; ++i) {

        testrun(2 == counters[i]);
    }

    for (size_t i = 1 + end_value; i <= UINT8_MAX; ++i) {

        testrun(0 == counters[i]);
    }

    /* Free all values */
    testrun(number_of_set_values + 1 ==
            ov_hashtable_for_each(table, free_value, 0));

    testrun(0 == ov_hashtable_free(table));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_hashtable_free(void) {

    testrun(0 == ov_hashtable_free(0));

    ov_hashtable *table = ov_hashtable_create(10, (ov_hashtable_funcs){0});
    testrun(0 == ov_hashtable_free(table));

    table = ov_hashtable_create(10, (ov_hashtable_funcs){.hash = shash});
    testrun(0 == ov_hashtable_free(table));

    table = ov_hashtable_create(10, (ov_hashtable_funcs){.key_cmp = scmp});
    testrun(0 == ov_hashtable_free(table));

    table = ov_hashtable_create(
        10, (ov_hashtable_funcs){.key_cmp = scmp, .hash = shash});
    testrun(0 == ov_hashtable_free(table));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int check_hashtable_clear(void) {

    /* ... */

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_hashtable_create_c_string(void) {

    ov_hashtable *table = ov_hashtable_create_c_string(255);
    testrun(table);

    testrun(table->number_of_buckets == 255);
    testrun(table->funcs.key_free == free);
    testrun(table->funcs.key_copy != 0);
    testrun(table->funcs.key_cmp != 0);
    testrun(table->funcs.hash == ov_hash_c_string_64);

    testrun(table->entries != NULL);
    testrun(NULL == ov_hashtable_free(table));

    /* Keys with the same sum of bytes (all one bucket for an additive
     * hash) spread over the buckets */
    bool used[255] = {0};
    size_t buckets = 0;
    char key[5] = {0};

    for (char a = 'a'; a <= 'z'; a++) {
        for (char b = 'a'; b <= 'z'; b++) {
            key[0] = a;
            key[1] = (char)('z' + 'a' - a);
            key[2] = b;
            key[3] = (char)('z' + 'a' - b);
            size_t i = ov_hash_c_string_64(key) % 255;
            if (!used[i])
                buckets++;
            used[i] = true;
        }
    }

    testrun(200 < buckets);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

struct check_remove_arg {
    ov_hashtable *table;
    size_t calls;
};

static bool check_remove_current_key(void const *key, void const *value,
                                     void *arg) {

    UNUSED(value);

    struct check_remove_arg *a = arg;
    a->calls++;

    ov_hashtable_remove(a->table, key);
    return true;
}

/*----------------------------------------------------------------------------*/

static int check_for_each_remove_and_wide_keys(void) {

    /* for_each read the successor of an entry after the callback, which
     * MAY have removed (and so freed) the entry. One bucket: all keys
     * are in one list. */

    ov_hashtable *table = ov_hashtable_create(1, (ov_hashtable_funcs){0});
    testrun(table);

    int value = 1;

    for (uintptr_t i = 1; i <= 20; i++)
        testrun(0 == ov_hashtable_set(table, (void *)i, &value));

    struct check_remove_arg arg = {.table = table};

    testrun(20 == ov_hashtable_for_each(table, check_remove_current_key, &arg));
    testrun(20 == arg.calls);

    for (uintptr_t i = 1; i <= 20; i++)
        testrun(!ov_hashtable_contains(table, (void *)i));

    table = ov_hashtable_free(table);

    /* The default functions compare and hash all bits of the key: keys
     * 2^32 apart are two keys. */

    table = ov_hashtable_create(16, (ov_hashtable_funcs){0});
    testrun(table);

    int one = 1;
    int two = 2;

    uintptr_t low = 0x1000;
    uintptr_t high = low + (((uintptr_t)1) << 32);

    testrun(0 == ov_hashtable_set(table, (void *)low, &one));
    testrun(!ov_hashtable_contains(table, (void *)high));
    testrun(0 == ov_hashtable_get(table, (void *)high));

    testrun(0 == ov_hashtable_set(table, (void *)high, &two));
    testrun(&one == ov_hashtable_get(table, (void *)low));
    testrun(&two == ov_hashtable_get(table, (void *)high));

    testrun(&two == ov_hashtable_remove(table, (void *)high));
    testrun(&one == ov_hashtable_get(table, (void *)low));

    table = ov_hashtable_free(table);

    // more buckets than the table can count
    testrun(0 == ov_hashtable_create(((size_t)UINT_MAX) + 1,
                                     (ov_hashtable_funcs){0}));
    testrun(0 == ov_hashtable_create(((size_t)1) << 32,
                                     (ov_hashtable_funcs){0}));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct check_remove_other_arg {
    ov_hashtable *table;
    size_t calls;
    uintptr_t seen[8];
};

/* Removes the key after the current one (keys 1..6), and the current one */
static bool check_remove_other_key(void const *key, void const *value,
                                   void *arg) {

    UNUSED(value);

    struct check_remove_other_arg *a = arg;
    uintptr_t k = (uintptr_t)key;

    if (a->calls < 8)
        a->seen[a->calls] = k;
    a->calls++;

    // within a callback: refused, the iteration goes on
    if (a->table == ov_hashtable_free(a->table))
        ov_hashtable_remove(a->table, (void *)(k + 1));

    ov_hashtable_remove(a->table, key);

    // set within the iteration: found
    if (1 == k)
        ov_hashtable_set(a->table, (void *)100, a);

    return true;
}

static int check_for_each_remove_other_key(void) {

    /* The callback removes the next entry, which for_each has read as the
     * one to go on with already: for_each must not go on with freed
     * memory. One bucket: all keys are in one list, in the order they are
     * set. */

    ov_hashtable *table = ov_hashtable_create(1, (ov_hashtable_funcs){0});
    testrun(table);

    int value = 1;

    for (uintptr_t i = 1; i <= 6; i++)
        testrun(0 == ov_hashtable_set(table, (void *)i, &value));

    struct check_remove_other_arg arg = {.table = table};

    // 1 (removes 2), 3 (removes 4), 5 (removes 6), 100 (set by 1)
    testrun(4 == ov_hashtable_for_each(table, check_remove_other_key, &arg));
    testrun(4 == arg.calls);
    testrun(1 == arg.seen[0]);
    testrun(3 == arg.seen[1]);
    testrun(5 == arg.seen[2]);
    testrun(100 == arg.seen[3]);

    for (uintptr_t i = 1; i <= 6; i++)
        testrun(!ov_hashtable_contains(table, (void *)i));
    testrun(!ov_hashtable_contains(table, (void *)100));

    // unlinked with the end of the iteration
    testrun(0 == table->removed);
    testrun(0 == table->entries[0].next);

    // usable as before
    testrun(0 == ov_hashtable_set(table, (void *)2, &value));
    testrun(&value == ov_hashtable_get(table, (void *)2));
    testrun(1 == ov_hashtable_for_each(table, dummy_processor, 0));

    testrun(0 == ov_hashtable_free(table));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool count_and_stop_at(void const *key, void const *value, void *arg) {

    (void)key;
    (void)value;
    size_t *remaining = arg;

    if (0 == *remaining)
        return false;

    *remaining -= 1;
    return 0 != *remaining;
}

static int check_wrong_type_is_refused(void) {

    /* Regression (97174b16): the type of the table is checked, not only
     * OV_ASSERTed. Something which is no (longer a) hashtable is refused
     * and left alone in DEBUG and release builds: get, set and free do not
     * touch it. */

    int one = 1;
    int two = 2;

    ov_hashtable *table = ov_hashtable_create_c_string(4);
    testrun(table);
    testrun(0 == ov_hashtable_set(table, "one", &one));
    testrun(&one == ov_hashtable_get(table, "one"));

    uint32_t type = table->type;
    testrun(TYPE_ID == type);
    table->type = type + 1;

    testrun(0 == ov_hashtable_get(table, "one"));
    testrun(!ov_hashtable_contains(table, "one"));
    testrun(0 == get_entry_for(table, "one"));
    testrun(0 == ov_hashtable_set(table, "two", &two));
    testrun(0 == ov_hashtable_set(table, "one", &two));
    testrun(0 == ov_hashtable_remove(table, "one"));
    size_t visited = 0;
    testrun(0 == ov_hashtable_for_each(table, count_value, &visited));
    testrun(!hashtable_clear(table));
    // not freed: the caller gets it back
    testrun(table == ov_hashtable_free(table));

    table->type = type;

    // the content is what it was
    testrun(&one == ov_hashtable_get(table, "one"));
    testrun(!ov_hashtable_contains(table, "two"));
    size_t remaining = 10;
    testrun(1 == ov_hashtable_for_each(table, count_and_stop_at, &remaining));
    testrun(9 == remaining);

    /* for_each: no function, no buckets, no entries - nothing is visited.
     * A function returning false ends the iteration, the entry it was
     * called for is counted. */

    testrun(0 == ov_hashtable_set(table, "two", &two));
    testrun(0 == ov_hashtable_set(table, "three", &two));
    testrun(0 == ov_hashtable_for_each(table, 0, &remaining));

    remaining = 2;
    testrun(2 == ov_hashtable_for_each(table, count_and_stop_at, &remaining));
    testrun(0 == remaining);
    remaining = 0;
    testrun(1 == ov_hashtable_for_each(table, count_and_stop_at, &remaining));
    remaining = 10;
    testrun(3 == ov_hashtable_for_each(table, count_and_stop_at, &remaining));
    testrun(7 == remaining);

    unsigned buckets = table->number_of_buckets;
    table->number_of_buckets = 0;
    remaining = 10;
    testrun(0 == ov_hashtable_for_each(table, count_and_stop_at, &remaining));
    testrun(10 == remaining);
    table->number_of_buckets = buckets;

    struct table_entry *entries = table->entries;
    table->entries = 0;
    testrun(0 == ov_hashtable_for_each(table, count_and_stop_at, &remaining));
    testrun(10 == remaining);
    testrun(0 == ov_hashtable_get(table, "one"));
    // clear has nothing to walk, free refuses a table without entries
    table->number_of_buckets = 0;
    testrun(table == ov_hashtable_free(table));
    table->number_of_buckets = buckets;
    table->entries = entries;

    testrun(&one == ov_hashtable_get(table, "one"));
    testrun(&two == ov_hashtable_get(table, "three"));

    /* The c string functions: equal by content, 0 is smaller than any
     * string and equal to itself only. */

    char copy_of_one[] = "one";
    testrun(&one == ov_hashtable_get(table, copy_of_one));
    testrun(0 == string_compare(copy_of_one, "one"));
    testrun(0 == string_compare(copy_of_one, copy_of_one));
    testrun(0 == string_compare(0, 0));
    testrun(0 > string_compare(0, "one"));
    testrun(0 < string_compare("one", 0));
    testrun(0 != string_compare("one", "two"));
    testrun(0 > string_compare("a", "b"));
    testrun(0 < string_compare("b", "a"));
    testrun(0 == string_copy(0));
    char *copied = string_copy(copy_of_one);
    testrun(copied);
    testrun(copied != copy_of_one);
    testrun(0 == strcmp(copied, "one"));
    free(copied);

    // the key is copied: the table does not depend on the key of the caller
    char key[] = "volatile";
    testrun(0 == ov_hashtable_set(table, key, &one));
    key[0] = 'X';
    testrun(&one == ov_hashtable_get(table, "volatile"));
    testrun(0 == ov_hashtable_get(table, key));
    // key 0 is no key
    testrun(0 == ov_hashtable_set(table, 0, &one));
    testrun(0 == ov_hashtable_get(table, 0));
    testrun(0 == ov_hashtable_remove(table, 0));
    testrun(&one == ov_hashtable_remove(table, "volatile"));
    testrun(0 == ov_hashtable_remove(table, "volatile"));

    testrun(0 == ov_hashtable_free(table));

    /* Verify checked set + 64-bit seeded c-string table */
    ov_hashtable *sized = ov_hashtable_create_c_string_sized(512);
    testrun(0 != sized);
    void *old = (void *)0x1;
    testrun(!ov_hashtable_set_checked(0, "a", &one, &old));
    testrun(0 == old);
    testrun(!ov_hashtable_set_checked(sized, 0, &one, &old));
    testrun(ov_hashtable_set_checked(sized, "alpha", &one, &old));
    testrun(0 == old);
    testrun(ov_hashtable_set_checked(sized, "alpha", &two, &old));
    testrun(&one == old);
    testrun(&two == ov_hashtable_get(sized, "alpha"));
    testrun(0 == ov_hashtable_free(sized));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_hashtable", test_ov_hashtable_create, check_get_entry_for,
            test_ov_hashtable_contains, test_ov_hashtable_get,
            test_ov_hashtable_set, test_ov_hashtable_remove,
            test_ov_hashtable_for_each, test_ov_hashtable_free,
            check_hashtable_clear, test_ov_hashtable_create_c_string,
            check_for_each_remove_and_wide_keys,
            check_for_each_remove_other_key, check_wrong_type_is_refused);

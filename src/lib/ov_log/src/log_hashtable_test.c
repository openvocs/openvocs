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
        @file           log_hashtable_test.c

        @date           2026-12-10

        Unit tests of log_hashtable.c

        ------------------------------------------------------------------------
*/

#include "log_assert.h"
#include "log_hashtable.c"
#include <ov_arch/testrun.h>

/*----------------------------------------------------------------------------*/

struct visit {

    size_t calls;

    /* stop (return false) at this call, never if 0 */
    size_t stop_at;

    /* sum of the values, which are pointers into an array of size_t */
    size_t sum;

    bool saw_null_key;
    bool saw_null_value;

    char const *last_key;
    void const *last_value;
};

static bool visit_entry(void const *key, void const *value, void *arg) {

    struct visit *visit = arg;

    ++visit->calls;

    visit->last_key = key;
    visit->last_value = value;

    if (0 == key) {
        visit->saw_null_key = true;
    }

    if (0 == value) {
        visit->saw_null_value = true;
    } else {
        visit->sum += *(size_t const *)value;
    }

    return visit->calls != visit->stop_at;
}

/*----------------------------------------------------------------------------*/

static bool count_only(void const *key, void const *value, void *arg) {

    UNUSED(key);
    UNUSED(value);
    UNUSED(arg);

    return true;
}

static size_t count_entries(log_hashtable const *table) {

    return log_hashtable_for_each(table, count_only, 0);
}

/*----------------------------------------------------------------------------*/

int test_string_compare(void) {

    char const *abc = "abc";
    char abc_copy[] = "abc";

    testrun(0 == string_compare(0, 0));
    testrun(0 == string_compare(abc, abc));
    testrun(0 == string_compare(abc, abc_copy));
    testrun(0 == string_compare("", ""));

    testrun(0 > string_compare(0, abc));
    testrun(0 < string_compare(abc, 0));

    testrun(0 > string_compare("abc", "abd"));
    testrun(0 < string_compare("abd", "abc"));
    testrun(0 != string_compare("abc", "abcd"));
    testrun(0 != string_compare("abc", "ABC"));
    testrun(0 != string_compare("", "a"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_string_copy(void) {

    testrun(0 == string_copy(0));

    char original[] = "original";

    char *copy = string_copy(original);
    testrun(0 != copy);
    testrun(copy != original);
    testrun(0 == strcmp("original", copy));

    // independent of the original
    original[0] = 'X';
    testrun(0 == strcmp("original", copy));

    free(copy);

    copy = string_copy("");
    testrun(0 != copy);
    testrun(0 == copy[0]);
    free(copy);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_hash_c_string(void) {

    testrun(0 == hash_c_string(0));

    // FNV-1a, 64 bit: offset basis and well known test vectors
    testrun(0xcbf29ce484222325ULL == hash_c_string(""));
    testrun(0xaf63dc4c8601ec8cULL == hash_c_string("a"));
    testrun(0x85944171f73967e8ULL == hash_c_string("foobar"));

    // depends on the content only
    char copy[] = "foobar";
    testrun(hash_c_string("foobar") == hash_c_string(copy));

    testrun(hash_c_string("ab") != hash_c_string("ba"));
    testrun(hash_c_string("a") != hash_c_string("b"));

    // Characters beyond 7 bit are no sign extension trap
    testrun(hash_c_string("\xff") == (0xcbf29ce484222325ULL ^ 0xffULL) *
                                         0x100000001b3ULL);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_log_hashtable_create(void) {

    testrun(0 == log_hashtable_create(0));

    log_hashtable *table = log_hashtable_create(1);
    testrun(0 != table);

    testrun(TYPE_ID == table->type);
    testrun(1 == table->number_of_buckets);
    testrun(0 != table->entries);
    testrun(0 == table->entries[0].next);
    testrun(0 == table->entries[0].key);
    testrun(0 == table->entries[0].value);

    testrun(free == table->funcs.key_free);
    testrun(string_copy == table->funcs.key_copy);
    testrun(string_compare == table->funcs.key_cmp);
    testrun(hash_c_string == table->funcs.hash);

    testrun(0 == count_entries(table));

    testrun(0 == log_hashtable_free(table));

    table = log_hashtable_create(257);
    testrun(0 != table);
    testrun(257 == table->number_of_buckets);

    for (size_t i = 0; i < 257; ++i) {
        testrun(0 == table->entries[i].next);
    }

    // Tables are independent of each other

    log_hashtable *other = log_hashtable_create(257);
    testrun(0 != other);
    testrun(other != table);
    testrun(other->entries != table->entries);

    int value = 1;
    testrun(0 == log_hashtable_set(table, "key", &value));
    testrun(&value == log_hashtable_get(table, "key"));
    testrun(0 == log_hashtable_get(other, "key"));

    testrun(0 == log_hashtable_free(table));
    testrun(0 == log_hashtable_free(other));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_log_hashtable_get(void) {

    int v1 = 1;
    int v2 = 2;

    testrun(0 == log_hashtable_get(0, 0));
    testrun(0 == log_hashtable_get(0, "key"));

    log_hashtable *table = log_hashtable_create(5);
    testrun(0 != table);

    // empty table

    testrun(0 == log_hashtable_get(table, 0));
    testrun(0 == log_hashtable_get(table, "key"));
    testrun(0 == log_hashtable_get(table, ""));

    testrun(0 == log_hashtable_set(table, "key", &v1));
    testrun(0 == log_hashtable_set(table, "other", &v2));

    testrun(&v1 == log_hashtable_get(table, "key"));
    testrun(&v2 == log_hashtable_get(table, "other"));

    // getting changes nothing
    testrun(&v1 == log_hashtable_get(table, "key"));
    testrun(2 == count_entries(table));

    // The content of the key counts, not its address

    char key[] = "key";
    testrun(&v1 == log_hashtable_get(table, key));

    // Keys are compared entirely and case sensitive

    testrun(0 == log_hashtable_get(table, 0));
    testrun(0 == log_hashtable_get(table, ""));
    testrun(0 == log_hashtable_get(table, "ke"));
    testrun(0 == log_hashtable_get(table, "keys"));
    testrun(0 == log_hashtable_get(table, "KEY"));
    testrun(0 == log_hashtable_get(table, " key"));

    // Looking for something which is not there adds nothing
    testrun(2 == count_entries(table));

    testrun(0 == log_hashtable_free(table));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_log_hashtable_set(void) {

    int v1 = 1;
    int v2 = 2;
    int v3 = 3;

    testrun(0 == log_hashtable_set(0, 0, 0));
    testrun(0 == log_hashtable_set(0, "key", &v1));

    log_hashtable *table = log_hashtable_create(3);
    testrun(0 != table);

    // No key: nothing is added

    testrun(0 == log_hashtable_set(table, 0, &v1));
    testrun(0 == count_entries(table));

    // New key: there was no value before

    testrun(0 == log_hashtable_set(table, "key", &v1));
    testrun(&v1 == log_hashtable_get(table, "key"));
    testrun(1 == count_entries(table));

    // Known key: the value is replaced, the old one handed back

    testrun(&v1 == log_hashtable_set(table, "key", &v2));
    testrun(&v2 == log_hashtable_get(table, "key"));
    testrun(1 == count_entries(table));

    // the same value once more
    testrun(&v2 == log_hashtable_set(table, "key", &v2));
    testrun(&v2 == log_hashtable_get(table, "key"));
    testrun(1 == count_entries(table));

    // The key is copied: the table neither refers to ours nor follows it

    char key[] = "mutable";

    testrun(0 == log_hashtable_set(table, key, &v3));
    testrun(&v3 == log_hashtable_get(table, "mutable"));

    key[0] = 'M';

    testrun(&v3 == log_hashtable_get(table, "mutable"));
    testrun(0 == log_hashtable_get(table, "Mutable"));
    testrun(0 == log_hashtable_get(table, key));
    testrun(2 == count_entries(table));

    // The empty string is a key like any other

    testrun(0 == log_hashtable_set(table, "", &v1));
    testrun(&v1 == log_hashtable_get(table, ""));
    testrun(3 == count_entries(table));
    testrun(&v2 == log_hashtable_get(table, "key"));

    // One value under several keys

    testrun(0 == log_hashtable_set(table, "alias", &v2));
    testrun(&v2 == log_hashtable_get(table, "alias"));
    testrun(&v2 == log_hashtable_get(table, "key"));
    testrun(4 == count_entries(table));

    // A value of 0 looks like 'not there' when asked for, but the entry
    // stays (there is no way to remove a single entry)

    testrun(&v2 == log_hashtable_set(table, "alias", 0));
    testrun(0 == log_hashtable_get(table, "alias"));
    testrun(4 == count_entries(table));

    testrun(0 == log_hashtable_set(table, "alias", &v3));
    testrun(&v3 == log_hashtable_get(table, "alias"));
    testrun(4 == count_entries(table));

    // New key with value 0

    testrun(0 == log_hashtable_set(table, "nothing", 0));
    testrun(0 == log_hashtable_get(table, "nothing"));
    testrun(5 == count_entries(table));

    // The other entries were not touched by all of this

    testrun(&v2 == log_hashtable_get(table, "key"));
    testrun(&v3 == log_hashtable_get(table, "mutable"));
    testrun(&v1 == log_hashtable_get(table, ""));

    testrun(0 == log_hashtable_free(table));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_many_entries(size_t num_buckets) {

    enum { NUM_ENTRIES = 1000 };

    size_t values[NUM_ENTRIES] = {0};
    size_t replacements[NUM_ENTRIES] = {0};
    char key[30] = {0};

    log_hashtable *table = log_hashtable_create(num_buckets);
    testrun(0 != table);

    size_t expected_sum = 0;

    for (size_t i = 0; i < NUM_ENTRIES; ++i) {

        values[i] = i + 1;
        replacements[i] = 10 * (i + 1);
        expected_sum += values[i];

        snprintf(key, sizeof(key), "key-%zu", i);

        testrun(0 == log_hashtable_get(table, key));
        testrun(0 == log_hashtable_set(table, key, &values[i]));
        testrun(&values[i] == log_hashtable_get(table, key));
    }

    testrun(NUM_ENTRIES == count_entries(table));

    // Each key got its own value - whatever was added afterwards

    for (size_t i = 0; i < NUM_ENTRIES; ++i) {

        snprintf(key, sizeof(key), "key-%zu", i);
        testrun(&values[i] == log_hashtable_get(table, key));
    }

    snprintf(key, sizeof(key), "key-%i", NUM_ENTRIES);
    testrun(0 == log_hashtable_get(table, key));

    // Each entry is visited exactly once

    struct visit visit = {0};

    testrun(NUM_ENTRIES == log_hashtable_for_each(table, visit_entry, &visit));
    testrun(NUM_ENTRIES == visit.calls);
    testrun(expected_sum == visit.sum);
    testrun(!visit.saw_null_key);
    testrun(!visit.saw_null_value);

    // Replacing every second value: no entry more, none less

    for (size_t i = 0; i < NUM_ENTRIES; i += 2) {

        snprintf(key, sizeof(key), "key-%zu", i);

        testrun(&values[i] ==
                log_hashtable_set(table, key, &replacements[i]));

        expected_sum += replacements[i] - values[i];
    }

    testrun(NUM_ENTRIES == count_entries(table));

    for (size_t i = 0; i < NUM_ENTRIES; ++i) {

        snprintf(key, sizeof(key), "key-%zu", i);

        size_t *expected = (0 == i % 2) ? &replacements[i] : &values[i];
        testrun(expected == log_hashtable_get(table, key));
    }

    visit = (struct visit){0};

    testrun(NUM_ENTRIES == log_hashtable_for_each(table, visit_entry, &visit));
    testrun(expected_sum == visit.sum);

    // If there are less buckets than entries, they share buckets ...

    size_t used_buckets = 0;
    size_t chained = 0;

    for (size_t i = 0; i < table->number_of_buckets; ++i) {

        struct table_entry *entry = table->entries[i].next;

        if (0 != entry) {
            ++used_buckets;
        }

        for (; 0 != entry; entry = entry->next) {

            ++chained;

            // ... and each entry is in the bucket of its key
            testrun(0 != entry->key);
            testrun(i == hash_c_string(entry->key) % table->number_of_buckets);
        }
    }

    testrun(NUM_ENTRIES == chained);
    testrun(used_buckets <= num_buckets);
    testrun(0 < used_buckets);

    if (1 == num_buckets) {
        testrun(1 == used_buckets);
    }

    // More than the 256 buckets an 8 bit hash could reach
    if (4096 <= num_buckets) {
        testrun(256 < used_buckets);
    }

    testrun(0 == log_hashtable_free(table));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_many_entries_one_bucket(void) { return check_many_entries(1); }

int test_many_entries_few_buckets(void) { return check_many_entries(7); }

int test_many_entries_many_buckets(void) { return check_many_entries(4096); }

/*----------------------------------------------------------------------------*/

int test_log_hashtable_for_each(void) {

    size_t values[] = {1, 2, 4, 8, 16};
    struct visit visit = {0};

    testrun(0 == log_hashtable_for_each(0, 0, 0));
    testrun(0 == log_hashtable_for_each(0, visit_entry, &visit));
    testrun(0 == visit.calls);

    log_hashtable *table = log_hashtable_create(3);
    testrun(0 != table);

    // No function
    testrun(0 == log_hashtable_for_each(table, 0, 0));
    testrun(0 == log_hashtable_for_each(table, 0, &visit));

    // Empty table: nothing to call the function for

    testrun(0 == log_hashtable_for_each(table, visit_entry, &visit));
    testrun(0 == visit.calls);

    // One entry: key (the copy), value and arg are handed over

    char key[] = "a";
    testrun(0 == log_hashtable_set(table, key, &values[0]));

    testrun(1 == log_hashtable_for_each(table, visit_entry, &visit));
    testrun(1 == visit.calls);
    testrun(1 == visit.sum);
    testrun(0 != visit.last_key);
    testrun(key != visit.last_key);
    testrun(0 == strcmp("a", visit.last_key));
    testrun(&values[0] == visit.last_value);

    testrun(0 == log_hashtable_set(table, "b", &values[1]));
    testrun(0 == log_hashtable_set(table, "c", &values[2]));
    testrun(0 == log_hashtable_set(table, "d", &values[3]));
    testrun(0 == log_hashtable_set(table, "e", &values[4]));

    // No function still is nothing to do
    testrun(0 == log_hashtable_for_each(table, 0, 0));

    // All entries, each one once

    visit = (struct visit){0};

    testrun(5 == log_hashtable_for_each(table, visit_entry, &visit));
    testrun(5 == visit.calls);
    testrun(31 == visit.sum);
    testrun(!visit.saw_null_key);
    testrun(!visit.saw_null_value);

    // The arg is optional
    testrun(5 == log_hashtable_for_each(table, count_only, 0));

    // The function stops the iteration: the entry it stopped at is counted

    visit = (struct visit){.stop_at = 1};

    testrun(1 == log_hashtable_for_each(table, visit_entry, &visit));
    testrun(1 == visit.calls);

    visit = (struct visit){.stop_at = 3};

    testrun(3 == log_hashtable_for_each(table, visit_entry, &visit));
    testrun(3 == visit.calls);

    visit = (struct visit){.stop_at = 5};

    testrun(5 == log_hashtable_for_each(table, visit_entry, &visit));
    testrun(5 == visit.calls);
    testrun(31 == visit.sum);

    // Entries with a value of 0 are entries as well

    testrun(&values[2] == log_hashtable_set(table, "c", 0));

    visit = (struct visit){0};

    testrun(5 == log_hashtable_for_each(table, visit_entry, &visit));
    testrun(5 == visit.calls);
    testrun(31 - 4 == visit.sum);
    testrun(visit.saw_null_value);
    testrun(!visit.saw_null_key);

    // Iterating changed nothing

    testrun(&values[0] == log_hashtable_get(table, "a"));
    testrun(&values[1] == log_hashtable_get(table, "b"));
    testrun(0 == log_hashtable_get(table, "c"));
    testrun(&values[3] == log_hashtable_get(table, "d"));
    testrun(&values[4] == log_hashtable_get(table, "e"));

    testrun(0 == log_hashtable_free(table));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_log_hashtable_free(void) {

    testrun(0 == log_hashtable_free(0));

    // empty table

    log_hashtable *table = log_hashtable_create(10);
    testrun(0 != table);
    testrun(0 == log_hashtable_free(table));

    // Table with entries, some of them sharing a bucket. The keys are freed
    // (see the memory checker of your choice), the values are not ours.

    char *value = strdup("value");
    testrun(0 != value);

    table = log_hashtable_create(2);
    testrun(0 != table);

    testrun(0 == log_hashtable_set(table, "1", value));
    testrun(0 == log_hashtable_set(table, "2", value));
    testrun(0 == log_hashtable_set(table, "3", value));
    testrun(0 == log_hashtable_set(table, "4", 0));

    testrun(0 == log_hashtable_free(table));

    testrun(0 == strcmp("value", value));
    free(value);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_get_entry_for(void) {

    int v1 = 1;
    int v2 = 2;

    testrun(0 == get_entry_for(0, 0));
    testrun(0 == get_entry_for(0, "key"));

    // One bucket only: all entries form one chain

    log_hashtable *table = log_hashtable_create(1);
    testrun(0 != table);

    testrun(0 == get_entry_for(table, 0));

    // Unknown key: the last entry of the chain - the one to append to.
    // In an empty bucket that is the bucket itself.

    struct table_entry *bucket = &table->entries[0];

    testrun(bucket == get_entry_for(table, "first"));
    testrun(0 == bucket->next);

    testrun(0 == log_hashtable_set(table, "first", &v1));

    struct table_entry *first = bucket->next;
    testrun(0 != first);
    testrun(0 == strcmp("first", first->key));
    testrun(&v1 == first->value);
    testrun(0 == first->next);

    // Known key: the entry in front of the one with the key

    testrun(bucket == get_entry_for(table, "first"));
    testrun(first == get_entry_for(table, "second"));

    testrun(0 == log_hashtable_set(table, "second", &v2));

    struct table_entry *second = first->next;
    testrun(0 != second);
    testrun(0 == strcmp("second", second->key));
    testrun(&v2 == second->value);
    testrun(0 == second->next);

    testrun(bucket == get_entry_for(table, "first"));
    testrun(first == get_entry_for(table, "second"));
    testrun(second == get_entry_for(table, "third"));

    // A table without buckets has no entries
    // (cannot be created, but is checked for)

    size_t number_of_buckets = table->number_of_buckets;
    table->number_of_buckets = 0;

    testrun(0 == get_entry_for(table, "first"));
    testrun(0 == log_hashtable_get(table, "first"));
    testrun(0 == log_hashtable_set(table, "first", &v2));
    testrun(0 == log_hashtable_for_each(table, count_only, 0));

    table->number_of_buckets = number_of_buckets;

    struct table_entry *entries = table->entries;
    table->entries = 0;

    testrun(0 == get_entry_for(table, "first"));
    testrun(0 == log_hashtable_get(table, "first"));
    testrun(0 == log_hashtable_set(table, "first", &v2));
    testrun(0 == log_hashtable_for_each(table, count_only, 0));

    table->entries = entries;

    testrun(&v1 == log_hashtable_get(table, "first"));
    testrun(&v2 == log_hashtable_get(table, "second"));

    testrun(0 == log_hashtable_free(table));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_hashtable_clear(void) {

    int v1 = 1;
    int v2 = 2;

    testrun(!hashtable_clear(0));

    log_hashtable *table = log_hashtable_create(2);
    testrun(0 != table);

    // empty table
    testrun(hashtable_clear(table));
    testrun(0 == count_entries(table));

    testrun(0 == log_hashtable_set(table, "a", &v1));
    testrun(0 == log_hashtable_set(table, "b", &v1));
    testrun(0 == log_hashtable_set(table, "c", &v1));
    testrun(0 == log_hashtable_set(table, "d", &v1));
    testrun(0 == log_hashtable_set(table, "e", &v1));
    testrun(5 == count_entries(table));

    testrun(hashtable_clear(table));

    // All entries are gone, the table itself is still there

    testrun(0 == count_entries(table));
    testrun(TYPE_ID == table->type);
    testrun(2 == table->number_of_buckets);
    testrun(0 != table->entries);
    testrun(0 == table->entries[0].next);
    testrun(0 == table->entries[1].next);

    testrun(0 == log_hashtable_get(table, "a"));
    testrun(0 == log_hashtable_get(table, "e"));

    // Clearing twice is fine
    testrun(hashtable_clear(table));

    // ... and the table can be used again

    testrun(0 == log_hashtable_set(table, "a", &v2));
    testrun(&v2 == log_hashtable_get(table, "a"));
    testrun(1 == count_entries(table));

    testrun(0 == log_hashtable_free(table));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool noop_iter_cb(void const *key, void const *value, void *arg) {
    UNUSED(key);
    UNUSED(value);
    UNUSED(arg);
    return true;
}

int test_log_hashtable_put_remove_and_magic(void) {

    int v1 = 1, v2 = 2, v3 = 3;
    void *old = (void *)0x1;

    /* Invalid magic / NULL rejected safely at runtime */
    uint32_t bad_magic = 0xdeadbeef;
    log_hashtable *fake = (log_hashtable *)&bad_magic;
    testrun(NULL == log_hashtable_get(fake, "a"));
    testrun(!log_hashtable_put(fake, "a", &v1, &old));
    testrun(NULL == old);
    testrun(NULL == log_hashtable_remove(fake, "a"));
    testrun(0 == log_hashtable_for_each(fake, noop_iter_cb, NULL));
    testrun(fake == log_hashtable_free(fake));

    /* Single bucket to exercise head/middle/tail removal in a collision chain */
    log_hashtable *table = log_hashtable_create(1);
    testrun(NULL != table);

    testrun(!log_hashtable_put(NULL, "a", &v1, &old));
    testrun(!log_hashtable_put(table, NULL, &v1, &old));

    testrun(log_hashtable_put(table, "a", &v1, &old));
    testrun(NULL == old);
    testrun(log_hashtable_put(table, "b", &v2, &old));
    testrun(NULL == old);
    testrun(log_hashtable_put(table, "c", &v3, &old));
    testrun(NULL == old);

    /* Overwrite returns previous value unambiguously */
    testrun(log_hashtable_put(table, "b", &v3, &old));
    testrun(&v2 == old);
    testrun(&v3 == log_hashtable_get(table, "b"));

    /* Remove middle, head, tail, and absent key */
    testrun(NULL == log_hashtable_remove(table, "missing"));
    testrun(&v3 == log_hashtable_remove(table, "b"));
    testrun(NULL == log_hashtable_get(table, "b"));
    testrun(&v1 == log_hashtable_remove(table, "a"));
    testrun(&v3 == log_hashtable_remove(table, "c"));
    testrun(0 == count_entries(table));

    testrun(NULL == log_hashtable_free(table));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

RUN_TESTS("log_hashtable", test_string_compare, test_string_copy,
          test_hash_c_string, test_log_hashtable_create,
          test_log_hashtable_get, test_log_hashtable_set,
          test_many_entries_one_bucket, test_many_entries_few_buckets,
          test_many_entries_many_buckets, test_log_hashtable_for_each,
          test_log_hashtable_free, test_get_entry_for, test_hashtable_clear,
          test_log_hashtable_put_remove_and_magic);

/*----------------------------------------------------------------------------*/

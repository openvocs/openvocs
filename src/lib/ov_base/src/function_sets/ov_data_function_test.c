/***
        ------------------------------------------------------------------------

        Copyright 2018 German Aerospace Center DLR e.V. (GSOC)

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

        ------------------------------------------------------------------------
*//**
        @file           ov_data_function_tests.c
        @author         Markus Toepfer

        @date           2018-03-23

        @ingroup        ov_data_structures

        @brief          Unit Tests of ov_data_function.


        ------------------------------------------------------------------------
*/
#include "ov_data_function.c"
#include <ov_test/testrun.h>
/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

int test_ov_data_function_create(void) {

    ov_data_function *func = ov_data_function_create();

    testrun(func);
    testrun(func->free == NULL);
    testrun(func->clear == NULL);
    testrun(func->copy == NULL);
    testrun(func->dump == NULL);

    ov_data_function_free(func);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_function_clear(void) {

    ov_data_function *func = ov_data_function_create();

    testrun(func);
    testrun(func->free == NULL);
    testrun(func->clear == NULL);
    testrun(func->copy == NULL);
    testrun(func->dump == NULL);

    testrun(!ov_data_function_clear(NULL));
    testrun(ov_data_function_clear(func));

    func->clear = ov_data_string_clear;
    func->free = ov_data_string_free;
    func->copy = ov_data_string_copy;
    func->dump = ov_data_string_dump;

    testrun(ov_data_function_clear(func));
    testrun(func->free == NULL);
    testrun(func->clear == NULL);
    testrun(func->copy == NULL);
    testrun(func->dump == NULL);

    ov_data_function_free(func);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_function_free(void) {

    ov_data_function *func = ov_data_function_create();

    testrun(func);
    testrun(func->free == NULL);
    testrun(func->clear == NULL);
    testrun(func->copy == NULL);
    testrun(func->dump == NULL);

    testrun(NULL == ov_data_function_free(NULL));
    testrun(NULL == ov_data_function_free(func));

    func = ov_data_function_create();
    func->clear = ov_data_string_clear;
    func->free = ov_data_string_free;
    func->copy = ov_data_string_copy;
    func->dump = ov_data_string_dump;
    testrun(NULL == ov_data_function_free(func));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_function_copy(void) {

    ov_data_function *func = ov_data_function_create();
    ov_data_function *copy = NULL;
    ov_data_function *dest = NULL;

    testrun(func);
    testrun(func->free == NULL);
    testrun(func->clear == NULL);
    testrun(func->copy == NULL);
    testrun(func->dump == NULL);

    testrun(!ov_data_function_copy(NULL, NULL));
    testrun(!ov_data_function_copy(&dest, NULL));
    testrun(!ov_data_function_copy(NULL, func));

    copy = ov_data_function_copy(&dest, func);
    testrun(copy);
    testrun(copy == dest);
    testrun(copy->free == NULL);
    testrun(copy->clear == NULL);
    testrun(copy->copy == NULL);
    testrun(copy->dump == NULL);

    func->clear = ov_data_string_clear;
    func->free = ov_data_string_free;
    func->copy = ov_data_string_copy;
    func->dump = ov_data_string_dump;

    copy = ov_data_function_copy(&dest, func);
    testrun(copy);
    testrun(copy == dest);
    testrun(copy->free == ov_data_string_free);
    testrun(copy->clear == ov_data_string_clear);
    testrun(copy->copy == ov_data_string_copy);
    testrun(copy->dump == ov_data_string_dump);

    func->free = NULL;
    func->copy = NULL;

    copy = ov_data_function_copy(&dest, func);
    testrun(copy);
    testrun(copy == dest);
    testrun(copy->free == NULL);
    testrun(copy->clear == ov_data_string_clear);
    testrun(copy->copy == NULL);
    testrun(copy->dump == ov_data_string_dump);

    // INDEPENDENCE
    ov_data_function_free(func);

    testrun(copy->free == NULL);
    testrun(copy->clear == ov_data_string_clear);
    testrun(copy->copy == NULL);
    testrun(copy->dump == ov_data_string_dump);

    ov_data_function_free(copy);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_function_dump(void) {

    ov_data_function *func = ov_data_function_create();

    func->clear = ov_data_string_clear;
    func->free = ov_data_string_free;
    func->copy = ov_data_string_copy;
    func->dump = ov_data_string_dump;

    testrun(!ov_data_function_dump(NULL, NULL));
    testrun(!ov_data_function_dump(stdout, NULL));
    testrun(!ov_data_function_dump(NULL, func));

    testrun_log("TEST DUMP FOLLOWS");
    testrun(ov_data_function_dump(stdout, func));

    ov_data_function_free(func);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EXAMPLES
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

int test_ov_data_string_clear(void) {

    char *string = strdup("test");

    testrun(string[0] == 't');

    testrun(!ov_data_string_clear(NULL));
    testrun(ov_data_string_clear(string));

    testrun(string[0] == 0);
    testrun(strlen(string) == 0);

    free(string);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_string_free(void) {

    char *string = strdup("test");

    testrun(NULL == ov_data_string_free(NULL));
    testrun(NULL == ov_data_string_free(string));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_string_copy(void) {

    char *string = strdup("test");
    char *copy = NULL;

    testrun(!ov_data_string_copy(NULL, NULL));
    testrun(!ov_data_string_copy((void **)&copy, NULL));
    testrun(!ov_data_string_copy(NULL, string));

    testrun(ov_data_string_copy((void **)&copy, string));

    // check same content
    testrun(strncmp(string, copy, strlen(string)) == 0);

    // check independent content
    string = ov_data_string_free(string);
    testrun(strncmp("test", copy, strlen(copy)) == 0);
    copy = ov_data_string_free(copy);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_string_dump(void) {

    char *string = strdup("test");

    testrun(string[0] == 't');

    testrun(!ov_data_string_dump(NULL, NULL));
    testrun(!ov_data_string_dump(stdout, NULL));
    testrun(!ov_data_string_dump(NULL, string));

    testrun_log("TEST DUMP FOLLOWS");
    testrun(ov_data_string_dump(stdout, string));

    free(string);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EXAMPLE IMPLEMENTATIONS (int64 pointer based)
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_data_int64_clear(void) {

    int64_t number = 123;

    testrun(!ov_data_int64_clear(NULL));
    testrun(ov_data_int64_clear((void *)&number));

    testrun(number == 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_int64_free(void) {

    int64_t *number = calloc(1, sizeof(int64_t));
    *number = 123;

    testrun(NULL == ov_data_int64_free(NULL));
    testrun(NULL == ov_data_int64_free(number));

    // check valgrind
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_int64_copy(void) {

    int64_t number = 123;
    void *dest = NULL;

    testrun(!ov_data_int64_copy(NULL, NULL));
    testrun(!ov_data_int64_copy((void **)&dest, NULL));
    testrun(!ov_data_int64_copy(NULL, &number));

    testrun(ov_data_int64_copy((void **)&dest, &number));
    testrun(*(int64_t *)dest == 123);

    free(dest);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_int64_dump(void) {

    int64_t number = 123;

    testrun(!ov_data_int64_dump(NULL, NULL));
    testrun(!ov_data_int64_dump(stdout, NULL));
    testrun(!ov_data_int64_dump(NULL, (void *)&number));

    testrun_log("TEST DUMP FOLLOWS");
    testrun(ov_data_int64_dump(stdout, (void *)&number));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_int64_direct_copy(void) {

    intptr_t number = 123;
    intptr_t copy = 0;

    testrun(!ov_data_int64_direct_copy(NULL, NULL));
    testrun(!ov_data_int64_direct_copy((void **)&copy, NULL));
    testrun(!ov_data_int64_direct_copy(NULL, &number));

    testrun(ov_data_int64_direct_copy((void **)&copy, (void *)number));
    testrun(copy == 123);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_int64_direct_dump(void) {

    intptr_t number = 123;

    testrun(!ov_data_int64_direct_dump(NULL, NULL));
    testrun(!ov_data_int64_direct_dump(stdout, NULL));
    testrun(!ov_data_int64_direct_dump(NULL, (void *)number));

    testrun_log("TEST DUMP FOLLOWS");
    testrun(ov_data_int64_direct_dump(stdout, (void *)number));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      Standard free
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_data_function_wrapper_free(void) {

    void *ptr = calloc(1, sizeof(ov_data_function));

    testrun(NULL == ov_data_function_wrapper_free(NULL));
    testrun(NULL == ov_data_function_wrapper_free(ptr));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_string_data_functions(void) {

    ov_data_function function = ov_data_string_data_functions();

    testrun(function.clear == ov_data_string_clear);
    testrun(function.free == ov_data_string_free);
    testrun(function.copy == ov_data_string_copy);
    testrun(function.dump == ov_data_string_dump);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_string_data_functions_are_valid(void) {

    ov_data_function function = ov_data_string_data_functions();

    testrun(ov_data_string_data_functions_are_valid(&function));

    function.clear = NULL;
    testrun(!ov_data_string_data_functions_are_valid(&function));
    function.clear = ov_data_int64_clear;
    testrun(!ov_data_string_data_functions_are_valid(&function));
    function.clear = ov_data_string_clear;
    testrun(ov_data_string_data_functions_are_valid(&function));

    function.free = NULL;
    testrun(!ov_data_string_data_functions_are_valid(&function));
    function.free = ov_data_int64_free;
    testrun(!ov_data_string_data_functions_are_valid(&function));
    function.free = ov_data_string_free;
    testrun(ov_data_string_data_functions_are_valid(&function));

    function.copy = NULL;
    testrun(!ov_data_string_data_functions_are_valid(&function));
    function.copy = ov_data_int64_copy;
    testrun(!ov_data_string_data_functions_are_valid(&function));
    function.copy = ov_data_string_copy;
    testrun(ov_data_string_data_functions_are_valid(&function));

    function.dump = NULL;
    testrun(!ov_data_string_data_functions_are_valid(&function));
    function.dump = ov_data_int64_dump;
    testrun(!ov_data_string_data_functions_are_valid(&function));
    function.dump = ov_data_string_dump;
    testrun(ov_data_string_data_functions_are_valid(&function));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_function_allocated(void) {

    ov_data_function *func = ov_data_function_allocated(NULL);
    testrun(func);
    testrun(func->clear == NULL);
    testrun(func->copy == NULL);
    testrun(func->dump == NULL);
    testrun(func->free == NULL);
    free(func);

    func = ov_data_function_allocated(ov_data_string_data_functions);
    testrun(func);
    testrun(func->clear == ov_data_string_clear);
    testrun(func->copy == ov_data_string_copy);
    testrun(func->dump == ov_data_string_dump);
    testrun(func->free == ov_data_string_free);
    free(func);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_uint64_clear(void) {

    uint64_t number = 123;

    testrun(!ov_data_uint64_clear(NULL));
    testrun(ov_data_uint64_clear((void *)&number));

    testrun(number == 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_uint64_free(void) {

    uint64_t *number = calloc(1, sizeof(uint64_t));
    *number = 123;

    testrun(NULL == ov_data_uint64_free(NULL));
    testrun(NULL == ov_data_uint64_free(number));

    // check valgrind
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_uint64_copy(void) {

    uint64_t number = 123;
    void *dest = NULL;

    testrun(!ov_data_uint64_copy(NULL, NULL));
    testrun(!ov_data_uint64_copy((void **)&dest, NULL));
    testrun(!ov_data_uint64_copy(NULL, &number));

    testrun(ov_data_uint64_copy((void **)&dest, &number));
    testrun(*(uint64_t *)dest == 123);

    free(dest);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_uint64_dump(void) {

    uint64_t number = 123;

    testrun(!ov_data_uint64_dump(NULL, NULL));
    testrun(!ov_data_uint64_dump(stdout, NULL));
    testrun(!ov_data_uint64_dump(NULL, (void *)&number));

    testrun_log("TEST DUMP FOLLOWS");
    testrun(ov_data_uint64_dump(stdout, (void *)&number));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_int64_data_functions(void) {

    ov_data_function function = ov_data_int64_data_functions();

    testrun(function.clear == ov_data_int64_clear);
    testrun(function.free == ov_data_int64_free);
    testrun(function.copy == ov_data_int64_copy);
    testrun(function.dump == ov_data_int64_dump);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_uint64_data_functions(void) {

    ov_data_function function = ov_data_uint64_data_functions();

    testrun(function.clear == ov_data_uint64_clear);
    testrun(function.free == ov_data_uint64_free);
    testrun(function.copy == ov_data_uint64_copy);
    testrun(function.dump == ov_data_uint64_dump);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_timeval_clear(void) {

    struct timeval self;

    testrun(0 == gettimeofday(&self, NULL));

    testrun(self.tv_sec != 0);

    testrun(!ov_data_timeval_clear(NULL));
    testrun(ov_data_timeval_clear((void *)&self));

    testrun(self.tv_sec == 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_timeval_free(void) {

    struct timeval *self = calloc(1, sizeof(struct timeval));
    testrun(0 == gettimeofday(self, NULL));

    testrun(NULL == ov_data_timeval_free(NULL));
    testrun(NULL == ov_data_timeval_free(self));

    // check valgrind
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_timeval_copy(void) {

    struct timeval self;
    void *dest = NULL;

    testrun(0 == gettimeofday(&self, NULL));

    testrun(!ov_data_timeval_copy(NULL, NULL));
    testrun(!ov_data_timeval_copy((void **)&dest, NULL));
    testrun(!ov_data_timeval_copy(NULL, &self));

    testrun(ov_data_timeval_copy((void **)&dest, &self));
    testrun(dest);
    testrun(0 == memcmp(dest, &self, sizeof(struct timeval)));

    free(dest);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_timeval_dump(void) {

    struct timeval self = {0};

    testrun(!ov_data_timeval_dump(NULL, NULL));
    testrun(!ov_data_timeval_dump(stdout, NULL));
    testrun(!ov_data_timeval_dump(NULL, (void *)&self));

    testrun_log("TEST DUMP FOLLOWS");

    testrun(0 == gettimeofday(&self, NULL));
    testrun(ov_data_timeval_dump(stdout, (void *)&self));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_timeval_data_functions(void) {

    ov_data_function function = ov_data_timeval_data_functions();

    testrun(function.clear == ov_data_timeval_clear);
    testrun(function.free == ov_data_timeval_free);
    testrun(function.copy == ov_data_timeval_copy);
    testrun(function.dump == ov_data_timeval_dump);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_data_pointer_free(void) {

    void *self = calloc(1, sizeof(struct timeval));

    testrun(NULL == ov_data_timeval_free(NULL));
    testrun(NULL == ov_data_timeval_free(self));

    // check valgrind
    return testrun_log_success();
}

int check_dump_reports_write_errors(void) {

    /* The result of fprintf is no bool: the negative value of a failed
     * write is a failure. */

    FILE *readonly = fopen("/dev/null", "r");
    testrun(readonly);

    struct timeval tv = {.tv_sec = 1, .tv_usec = 2};

    testrun(!ov_data_string_dump(readonly, "string"));
    testrun(!ov_data_int64_direct_dump(readonly, (void *)(intptr_t)12));
    testrun(!ov_data_timeval_dump(readonly, &tv));

    fclose(readonly);

    FILE *writable = fopen("/dev/null", "w");
    testrun(writable);

    testrun(ov_data_string_dump(writable, "string"));
    testrun(ov_data_int64_direct_dump(writable, (void *)(intptr_t)12));
    testrun(ov_data_timeval_dump(writable, &tv));

    fclose(writable);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int check_self_copy_and_signed_dump(void) {

    /* A string copied to itself is kept: not freed, and the freed string
     * duplicated. */

    void *string = strdup("content");
    testrun(string);

    void *before = string;
    testrun(string == ov_data_string_copy(&string, string));
    testrun(before == string);
    testrun(0 == strcmp("content", (char *)string));

    // another one replaces it
    testrun(ov_data_string_copy(&string, "other"));
    testrun(0 == strcmp("other", (char *)string));
    string = ov_data_string_free(string);

    /* A negative number is printed as a signed one. */

    char buffer[100] = {0};
    FILE *stream = fmemopen(buffer, sizeof(buffer), "w");
    testrun(stream);

    int64_t number = -5;
    testrun(ov_data_int64_dump(stream, &number));
    fclose(stream);

    testrun(0 == strncmp("-5", buffer, 2));

    memset(buffer, 0, sizeof(buffer));
    stream = fmemopen(buffer, sizeof(buffer), "w");
    testrun(stream);

    struct timeval tv = {.tv_sec = 86400};
    testrun(ov_data_timeval_dump(stream, &tv));
    fclose(stream);

    testrun(0 == strncmp("1970-01-02T00:00:00Z", buffer, 20));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

int check_copy_into_existing_and_dump_content(void) {

    /* Copies into memory of the caller use that memory, copies into
     * nothing create it. */

    int64_t signed_source = -42;
    int64_t signed_target = 7;
    void *destination = &signed_target;

    testrun(NULL == ov_data_int64_copy(NULL, &signed_source));
    testrun(NULL == ov_data_int64_copy(&destination, NULL));
    testrun(7 == signed_target);
    testrun(&signed_target == ov_data_int64_copy(&destination, &signed_source));
    testrun(-42 == signed_target);

    destination = NULL;
    testrun(ov_data_int64_copy(&destination, &signed_source));
    testrun(destination);
    testrun(destination != &signed_source);
    testrun(-42 == *(int64_t *)destination);
    testrun(NULL == ov_data_int64_free(destination));
    testrun(NULL == ov_data_int64_free(NULL));

    uint64_t unsigned_source = UINT64_MAX;
    uint64_t unsigned_target = 7;
    destination = &unsigned_target;

    testrun(NULL == ov_data_uint64_copy(NULL, &unsigned_source));
    testrun(NULL == ov_data_uint64_copy(&destination, NULL));
    testrun(7 == unsigned_target);
    testrun(&unsigned_target ==
            ov_data_uint64_copy(&destination, &unsigned_source));
    testrun(UINT64_MAX == unsigned_target);

    struct timeval time_source = {.tv_sec = 86400, .tv_usec = 17};
    struct timeval time_target = {0};
    destination = &time_target;

    testrun(NULL == ov_data_timeval_copy(NULL, &time_source));
    testrun(NULL == ov_data_timeval_copy(&destination, NULL));
    testrun(0 == time_target.tv_sec);
    testrun(&time_target == ov_data_timeval_copy(&destination, &time_source));
    testrun(86400 == time_target.tv_sec);
    testrun(17 == time_target.tv_usec);

    destination = NULL;
    testrun(ov_data_timeval_copy(&destination, &time_source));
    testrun(destination);
    testrun(86400 == ((struct timeval *)destination)->tv_sec);
    testrun(NULL == ov_data_timeval_free(destination));
    testrun(NULL == ov_data_timeval_free(NULL));

    ov_data_function functions = ov_data_string_data_functions();
    ov_data_function target = {0};
    ov_data_function *pointer = &target;

    testrun(NULL == ov_data_function_copy(NULL, &functions));
    testrun(NULL == ov_data_function_copy(&pointer, NULL));
    testrun(NULL == target.free);
    testrun(&target == ov_data_function_copy(&pointer, &functions));
    testrun(target.clear == functions.clear);
    testrun(target.free == functions.free);
    testrun(target.copy == functions.copy);
    testrun(target.dump == functions.dump);

    testrun(ov_data_function_clear(&target));
    testrun(NULL == target.clear);
    testrun(NULL == target.free);
    testrun(NULL == target.copy);
    testrun(NULL == target.dump);
    testrun(!ov_data_function_clear(NULL));
    testrun(NULL == ov_data_function_free(NULL));

    pointer = NULL;
    testrun(ov_data_function_copy(&pointer, &functions));
    testrun(pointer);
    testrun(pointer != &functions);
    testrun(pointer->dump == functions.dump);
    testrun(NULL == ov_data_function_free(pointer));

    /* What is dumped. */

    char text[100] = {0};

    FILE *file = tmpfile();
    testrun(file);
    testrun(!ov_data_int64_dump(NULL, &signed_source));
    testrun(!ov_data_int64_dump(file, NULL));
    testrun(!ov_data_uint64_dump(NULL, &unsigned_source));
    testrun(!ov_data_uint64_dump(file, NULL));
    testrun(!ov_data_timeval_dump(NULL, &time_source));
    testrun(!ov_data_timeval_dump(file, NULL));
    testrun(!ov_data_int64_direct_dump(NULL, (void *)(intptr_t)5));
    testrun(!ov_data_string_dump(NULL, "text"));
    testrun(!ov_data_string_dump(file, NULL));
    testrun(0 == ftell(file));

    testrun(ov_data_int64_dump(file, &signed_source));
    testrun(ov_data_uint64_dump(file, &unsigned_source));
    testrun(ov_data_timeval_dump(file, &time_source));
    testrun(ov_data_int64_direct_dump(file, (void *)(intptr_t)-5));
    testrun(ov_data_string_dump(file, "text"));
    rewind(file);

    testrun(fgets(text, sizeof(text), file));
    testrun(0 == strcmp(text, "-42 \n"));
    testrun(fgets(text, sizeof(text), file));
    testrun(0 == strcmp(text, "18446744073709551615 \n"));
    testrun(fgets(text, sizeof(text), file));
    testrun(0 == strcmp(text, "1970-01-02T00:00:00Z (micro seconds)\n"));
    testrun(fgets(text, sizeof(text), file));
    testrun(0 == strcmp(text, "-5 \n"));
    testrun(fgets(text, sizeof(text), file));
    testrun(0 == strcmp(text, "text \n"));
    testrun(!fgets(text, sizeof(text), file));
    fclose(file);

    // a stream which cannot be written
    file = fopen("/dev/null", "r");
    testrun(file);
    testrun(!ov_data_int64_dump(file, &signed_source));
    testrun(!ov_data_uint64_dump(file, &unsigned_source));
    fclose(file);

    return testrun_log_success();
}

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_data_function_create);
    testrun_test(test_ov_data_function_clear);
    testrun_test(test_ov_data_function_free);
    testrun_test(test_ov_data_function_copy);
    testrun_test(test_ov_data_function_dump);

    testrun_test(test_ov_data_string_clear);
    testrun_test(test_ov_data_string_free);
    testrun_test(test_ov_data_string_copy);
    testrun_test(test_ov_data_string_dump);

    testrun_test(test_ov_data_int64_clear);
    testrun_test(test_ov_data_int64_free);
    testrun_test(test_ov_data_int64_copy);
    testrun_test(test_ov_data_int64_dump);

    testrun_test(test_ov_data_int64_direct_copy);
    testrun_test(test_ov_data_int64_direct_dump);

    testrun_test(test_ov_data_function_wrapper_free);

    testrun_test(test_ov_data_string_data_functions);
    testrun_test(test_ov_data_string_data_functions_are_valid);

    testrun_test(test_ov_data_function_allocated);

    testrun_test(test_ov_data_uint64_clear);
    testrun_test(test_ov_data_uint64_free);
    testrun_test(test_ov_data_uint64_copy);
    testrun_test(test_ov_data_uint64_dump);
    testrun_test(test_ov_data_uint64_data_functions);
    testrun_test(test_ov_data_int64_data_functions);

    testrun_test(test_ov_data_timeval_clear);
    testrun_test(test_ov_data_timeval_copy);
    testrun_test(test_ov_data_timeval_dump);
    testrun_test(test_ov_data_timeval_free);
    testrun_test(test_ov_data_timeval_data_functions);

    testrun_test(test_ov_data_pointer_free);
    testrun_test(check_self_copy_and_signed_dump);
    testrun_test(check_copy_into_existing_and_dump_content);
    testrun_test(check_dump_reports_write_errors);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);

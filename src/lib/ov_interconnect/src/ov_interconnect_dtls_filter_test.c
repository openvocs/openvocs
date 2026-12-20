/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_interconnect_dtls_filter_test.c
        @author         Töpfer, Markus

        @date           2026-01-15


        ------------------------------------------------------------------------
*/
#include <errno.h>
#include "ov_interconnect_dtls_filter.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_interconnect_dtls_filter_init(void) {

    // no BIO without init, BIO_new without method was a NULL pointer access
    testrun(!g_interconnect_dtls_filter.method);
    testrun(!ov_interconnect_dtls_bio_create(NULL));

    // deinit without init
    ov_interconnect_dtls_filter_deinit();
    testrun(!g_interconnect_dtls_filter.method);
    testrun(0 == g_interconnect_dtls_filter.users);

    /* Two users, e.g. two ov_interconnect of one process: one method for
     * both, which is freed with the last one. The second init lost the
     * method of the first one, and the first deinit freed the method of
     * the BIOs of the other user. */

    testrun(ov_interconnect_dtls_filter_init());
    BIO_METHOD *methods = g_interconnect_dtls_filter.method;
    testrun(methods);

    BIO *one = ov_interconnect_dtls_bio_create(NULL);
    testrun(one);

    testrun(ov_interconnect_dtls_filter_init());
    testrun(methods == g_interconnect_dtls_filter.method);
    testrun(2 == g_interconnect_dtls_filter.users);

    BIO *two = ov_interconnect_dtls_bio_create(NULL);
    testrun(two);

    ov_interconnect_dtls_filter_deinit();
    testrun(methods == g_interconnect_dtls_filter.method);
    testrun(1 == g_interconnect_dtls_filter.users);

    // BIOs of the method are still usable
    testrun(1 == BIO_flush(one));
    testrun(1 == BIO_flush(two));
    testrun(-1 == BIO_write(two, "test", 4));

    /* A session which cannot send, for a reason which is not of the
     * socket: whatever errno was left by an earlier call (EAGAIN of the
     * last read of the event loop) does not make it a write to be
     * repeated */
    errno = EAGAIN;
    testrun(-1 == BIO_write(two, "test", 4));
    testrun(!BIO_should_retry(two));

    BIO *three = ov_interconnect_dtls_bio_create(NULL);
    testrun(three);

    testrun(1 == BIO_free(one));
    testrun(1 == BIO_free(two));
    testrun(1 == BIO_free(three));

    ov_interconnect_dtls_filter_deinit();
    testrun(!g_interconnect_dtls_filter.method);
    testrun(0 == g_interconnect_dtls_filter.users);
    testrun(!ov_interconnect_dtls_bio_create(NULL));

    // one more than init
    ov_interconnect_dtls_filter_deinit();
    testrun(0 == g_interconnect_dtls_filter.users);

    // and again
    testrun(ov_interconnect_dtls_filter_init());
    testrun(1 == g_interconnect_dtls_filter.users);

    one = ov_interconnect_dtls_bio_create(NULL);
    testrun(one);
    testrun(1 == BIO_free(one));

    ov_interconnect_dtls_filter_deinit();
    testrun(!g_interconnect_dtls_filter.method);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_interconnect_dtls_bio_create(void) {

    testrun(ov_interconnect_dtls_filter_init());

    BIO *bio = ov_interconnect_dtls_bio_create(NULL);
    testrun(bio);

    testrun(NULL == BIO_get_data(bio));
    testrun(1 == BIO_get_init(bio));

    // nothing is buffered
    testrun(0 == BIO_pending(bio));
    testrun(0 == BIO_wpending(bio));
    testrun(1 == BIO_flush(bio));

    /* A write is a datagram of the session: without session, and without
     * data, it fails. */

    testrun(-1 == BIO_write(bio, "test", 4));
    testrun(-1 == dtls_bio_write(bio, "test", 0));
    testrun(-1 == dtls_bio_write(bio, "test", -1));
    testrun(-1 == dtls_bio_write(bio, NULL, 4));
    testrun(-1 == dtls_bio_write(NULL, "test", 4));

    // write only
    char buffer[10] = {0};
    testrun(0 >= BIO_read(bio, buffer, sizeof(buffer)));

    testrun(0 == BIO_free(NULL));
    testrun(1 == BIO_free(bio));

    ov_interconnect_dtls_filter_deinit();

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

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_interconnect_dtls_filter_init);
    testrun_test(test_ov_interconnect_dtls_bio_create);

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

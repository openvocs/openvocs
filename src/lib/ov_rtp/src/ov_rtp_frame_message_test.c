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
        @author         Michael Beer

        ------------------------------------------------------------------------
*/
#include "ov_rtp_frame_message.c"
#include <ov_test/ov_test.h>

const char TEST_IP[] = "192.0.2.123";

char const *CODEC_TEST_KEY = "testme";

/*----------------------------------------------------------------------------*/

int test_ov_rtp_frame_message_enable_caching(void) {

    ov_rtp_frame_message_enable_caching(0);

    ov_rtp_frame_message_enable_caching(2);

    ov_thread_message *msg = ov_rtp_frame_message_create(0);
    testrun(0 != msg);

    testrun(0 != msg->free);

    testrun(0 == msg->free(msg));

    ov_thread_message *msg_2 = ov_rtp_frame_message_create(0);
    testrun(0 != msg_2);
    testrun(msg == msg_2);

    msg = 0;

    msg_2 = msg_2->free(msg_2);
    testrun(0 == msg_2);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_frame_message_create(void) {

    ov_thread_message *msg = ov_rtp_frame_message_create(0);
    testrun(0 != msg);

    testrun(0 != ov_thread_message_cast(msg));
    testrun(OV_RTP_FRAME_MESSAGE_TYPE == msg->type);

    testrun(0 != msg->free);

    ov_rtp_frame_message *rf_msg = (ov_rtp_frame_message *)msg;

    testrun(0 == rf_msg->frame);

    rf_msg = 0;

    msg = msg->free(msg);
    testrun(0 == msg);

    ov_rtp_frame_expansion data = {};

    data.version = RTP_VERSION_2;

    ov_rtp_frame *frame = ov_rtp_frame_encode(&data);
    testrun(0 != frame);

    msg = ov_rtp_frame_message_create(frame);
    testrun(0 != msg);

    testrun(0 != ov_thread_message_cast(msg));
    testrun(OV_RTP_FRAME_MESSAGE_TYPE == msg->type);

    testrun(0 != msg->free);

    rf_msg = (ov_rtp_frame_message *)msg;

    testrun(frame == rf_msg->frame);

    frame = 0;
    rf_msg = 0;

    msg = msg->free(msg);
    testrun(0 == msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int free_caches(void) {

    ov_registered_cache_free_all();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_cache_destructor_and_foreign_messages(void) {

    ov_thread_message other = {
        .magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES,
        .type = OV_RTP_FRAME_MESSAGE_TYPE + 1,
    };

    uint64_t no_message[16] = {0};

    testrun(0 == as_rtp_frame_message(0));
    testrun(0 == as_rtp_frame_message(no_message));
    testrun(0 == as_rtp_frame_message(&other));

    // neither freed nor cached: handed back
    testrun(&other == impl_rtp_frame_message_free(&other));
    testrun(&other == message_vptr_free_uncached(&other));
    testrun((void *)no_message == message_vptr_free_uncached(no_message));
    testrun(0 == message_vptr_free_uncached(0));

    ov_rtp_frame_message_enable_caching(1);
    testrun(g_cache);

    void *cached = ov_registered_cache_get(g_cache);

    while (0 != cached) {
        testrun(0 == message_vptr_free_uncached(cached));
        cached = ov_registered_cache_get(g_cache);
    }

    ov_rtp_frame_expansion data = {
        .version = RTP_VERSION_2,
        .sequence_number = 815,
    };

    /* The free of the cache frees the message. It was the free of the
     * message itself, which puts the message into the cache it is about
     * to be removed from. */

    ov_rtp_frame *frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    ov_thread_message *msg = ov_rtp_frame_message_create(frame);
    testrun(msg);
    testrun(frame == ((ov_rtp_frame_message *)msg)->frame);

    testrun(0 == message_vptr_free_uncached(msg));
    testrun(0 == ov_registered_cache_get(g_cache));

    // ... along with its frame, which is back in the cache of the frames
    ov_rtp_frame *reused = ov_rtp_frame_encode(&data);
    testrun(reused == frame);
    reused = ov_rtp_frame_free(reused);
    frame = 0;

    // the free of the message does cache it, without its frame
    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    msg = ov_rtp_frame_message_create(frame);
    testrun(msg);
    testrun(0 == msg->free(msg));

    cached = ov_registered_cache_get(g_cache);
    testrun(cached == msg);
    testrun(0 == ((ov_rtp_frame_message *)cached)->frame);
    testrun(0 == ov_registered_cache_get(g_cache));

    reused = ov_rtp_frame_encode(&data);
    testrun(reused == frame);
    reused = ov_rtp_frame_free(reused);

    ov_thread_message *second = 0;
    msg = cached;

    // a message from the cache is a message again
    testrun(0 == ov_registered_cache_put(g_cache, cached));

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    second = ov_rtp_frame_message_create(frame);
    testrun(second == msg);
    testrun(OV_RTP_FRAME_MESSAGE_TYPE == second->type);
    testrun(0 != ov_thread_message_cast(second));
    testrun(frame == ((ov_rtp_frame_message *)second)->frame);

    testrun(0 == second->free(second));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_rtp_frame_message", test_ov_rtp_frame_message_enable_caching,
            test_ov_rtp_frame_message_create,
            check_cache_destructor_and_foreign_messages, free_caches);

/*----------------------------------------------------------------------------*/

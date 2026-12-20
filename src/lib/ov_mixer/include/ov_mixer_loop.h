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
        @file           ov_mixer_loop.h
        @author         Markus Töpfer

        @date           2022-11-10

        IO interface for some mulicast loop. Will deliver RAW IO received at 
        some Multicast socket. 


        ------------------------------------------------------------------------
*/
#ifndef ov_mixer_loop_h
#define ov_mixer_loop_h

#include <ov_net/ov_event_loop.h>
#include <ov_loop/ov_mc_loop_data.h>

/*----------------------------------------------------------------------------*/

/** A multicast loop joined. */
typedef struct ov_mixer_loop ov_mixer_loop;

/*----------------------------------------------------------------------------*/

/** Configuration of ov_mixer_loop_create. */
typedef struct ov_mixer_loop_config {

    ov_event_loop *loop;  /**< Event loop, left to the caller (required). */
    ov_mc_loop_data data; /**< Name and multicast socket (required), volume. */

    struct {

        void *userdata;
        void (*io)(void *userdata, const ov_mc_loop_data *data,
                   const uint8_t *buffer, size_t bytes,
                   const ov_socket_data *remote);

    } callback; /**< Receiver of the datagrams. */

} ov_mixer_loop_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Join the multicast group of config.data.socket. callback.io gets whatever is
    received there, on the event loop thread. If the socket fails, the group is
    joined again, as often as it takes.

    @returns NULL on error
*/
ov_mixer_loop *ov_mixer_loop_create(ov_mixer_loop_config config);

/** Leave the group and free the loop. */
ov_mixer_loop *ov_mixer_loop_free(ov_mixer_loop *self);

/** data as ov_mixer_loop, NULL if it is none. */
ov_mixer_loop *ov_mixer_loop_cast(const void *self);

/** ov_mixer_loop_free for containers. */
void *ov_mixer_loop_free_void(void *self);

/** Volume 0 (muted) to 100. @returns false above 100, nothing is changed */
bool ov_mixer_loop_set_volume(ov_mixer_loop *self, uint8_t volume);

/** The volume of the loop. */
uint8_t ov_mixer_loop_get_volume(ov_mixer_loop *self);

/** { "data" : see ov_mc_loop_data_to_value, "socket" : file descriptor } */
ov_value *ov_mixer_loop_to_value(ov_mixer_loop *self);

#endif /* ov_mixer_loop_h */

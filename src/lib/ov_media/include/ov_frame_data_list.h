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

        @file           ov_frame_data_list.h
        @author         Michael J. Beer

        this list holds frame datas.
        It takes care that at each point in time there is only one
        frame data for each ssid.

        The data structure is not thread-safe.

        ------------------------------------------------------------------------
*/
#ifndef OV_FRAME_DATA_LIST_H
#define OV_FRAME_DATA_LIST_H
/*----------------------------------------------------------------------------*/

#include <stddef.h>

#include "ov_frame_data.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Fixed-capacity list of ov_frame_data entries deduplicated by SSRC. */
typedef struct {

    uint16_t magic_bytes; /**< Structure magic identifier for runtime validation. */

    size_t capacity;        /**< Maximum number of frame slots allocated. */
    ov_frame_data **frames; /**< Array of capacity ov_frame_data pointers. */

} ov_frame_data_list;
/* Allocated by the library only: members are appended in later versions. */

/*----------------------------------------------------------------------------*/

/** Enable global object pooling for ov_frame_data_list with up to capacity entries. */
void ov_frame_data_list_enable_caching(size_t capacity);

/*----------------------------------------------------------------------------*/

/** Create an ov_frame_data_list holding at least num_entries frame slots. */
ov_frame_data_list *ov_frame_data_list_create(size_t num_entries);

/*----------------------------------------------------------------------------*/

/** Free an ov_frame_data_list and all remaining contained ov_frame_data entries. */
ov_frame_data_list *ov_frame_data_list_free(ov_frame_data_list *list);

/*----------------------------------------------------------------------------*/

/**
 * Push another frame onto the list
 * If the list is full, returns the frame_data again.
 * If an older frame with the same SSID was found, overwrite it with the
 * new one and return the old one.
 * If data itself is in the list already, nothing changes and 0 is returned
 * (data stays owned by the list).
 *
 * Either way, if the return value is not 0, the returned frame_data must
 * probably be freed!
 */
ov_frame_data *ov_frame_data_list_push_data(ov_frame_data_list *list,
                                            ov_frame_data *data);

/*----------------------------------------------------------------------------*/

/** Remove and return the ov_frame_data matching sid, or NULL if absent. */
ov_frame_data *ov_frame_data_list_pop_data(ov_frame_data_list *list,
                                           uint32_t sid);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif

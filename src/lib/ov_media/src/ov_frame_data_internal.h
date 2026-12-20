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
        @file           ov_frame_data_internal.h

        Internal helpers shared between ov_frame_data.c and
        ov_frame_data_list.c.

        ------------------------------------------------------------------------
*/
#ifndef OV_FRAME_DATA_INTERNAL_H
#define OV_FRAME_DATA_INTERNAL_H

#include "../include/ov_frame_data.h"
#include <ov_base/ov_utils.h>

#define FRAME_DATA_MAGIC_BYTES 0xa34c

static inline ov_frame_data *as_frame_data(void *vptr) {

    if (0 == vptr)
        return 0;

    if (FRAME_DATA_MAGIC_BYTES != ov_magic_u16(vptr))
        return 0;

    return (ov_frame_data *)vptr;
}

#endif /* OV_FRAME_DATA_INTERNAL_H */

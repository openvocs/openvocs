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
        @file           ov_stream_parameters.c
        @author         Michael J. Beer

        @date           2020-02-07

        ------------------------------------------------------------------------
*/

#include "ov_stream_parameters.h"
#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_utils.h>

/*----------------------------------------------------------------------------*/

bool ov_stream_parameters_to_value(ov_stream_parameters const params,
                                  ov_value *target) {

    ov_value *spars = 0;

    if (!ov_ptr_valid(target, "No JSON to add stream parameters to")) {
        goto error;
    }

    spars = ov_value_object();

    if (0 == spars) {
        goto error;
    }

    ov_value *copy = 0;

    if ((0 != params.codec_parameters) &&
        (!ov_value_copy((void **)&copy, params.codec_parameters))) {

        copy = ov_value_free(copy);
        goto error;
    }

    if ((0 != copy) && (!ov_value_object_set(spars, OV_KEY_CODEC, copy))) {

        copy = ov_value_free(copy);
        goto error;
    }

    copy = 0;

    /* Fails if target is no object: spars is still ours then */

    if (!ov_value_object_set(target, OV_KEY_STREAM_PARAMETERS, spars)) {
        goto error;
    }

    return true;

error:

    if (0 != spars) {
        spars = ov_value_free(spars);
    }

    OV_ASSERT(0 == spars);

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_stream_parameters_from_value(ov_value const *jv,
                                    ov_stream_parameters *target_params) {

    if ((0 == jv) || (0 == target_params)) {
        goto error;
    }

    ov_value const *sparam = ov_value_pointer_get(jv, "/" OV_KEY_STREAM_PARAMETERS);

    ov_value const *codec_params = ov_value_pointer_get(sparam, "/" OV_KEY_CODEC);

    if (0 == codec_params) {
        ov_log_error(OV_KEY_CODEC " not found in json");
        goto error;
    }

    /* target_params gets its own copy: it used to point into jv, which
     * ov_stream_parameters_clear() then freed out of the JSON of the caller
     * - or after the caller had freed its JSON. */

    ov_value *copy = 0;

    if (!ov_value_copy((void **)&copy, codec_params)) {

        copy = ov_value_free(copy);
        ov_log_error("Could not copy " OV_KEY_CODEC);
        goto error;
    }

    ov_value_free(target_params->codec_parameters);
    target_params->codec_parameters = copy;

    return true;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_stream_parameters_clear(ov_stream_parameters *params) {

    if (0 == params) {
        goto error;
    }

    params->codec_parameters = ov_value_free(params->codec_parameters);

    return 0 == params->codec_parameters;

error:

    return false;
}

/*----------------------------------------------------------------------------*/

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

#include "../include/ov_vad_config.h"

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_constants.h>
#include <ov_log/ov_log.h>

/*----------------------------------------------------------------------------*/

ov_vad_config ov_vad_config_from_value(ov_value const *json) {

    ov_vad_config cfg = {
        .powerlevel_density_threshold_db = 0,
        .zero_crossings_rate_threshold_hertz = 0,
    };

    json = ov_value_pointer_get(json, "/" OV_KEY_VAD);

    if (0 == json) {
        goto error;
    }

    ov_value const *xcross =
        ov_value_pointer_get(json, "/" OV_KEY_ZERO_CROSSINGS_RATE_HERTZ);

    /* A missing key takes the default: only a wrong type is told */
    if ((0 != xcross) && !ov_value_is_number(xcross)) {
        ov_log_error("/" OV_KEY_ZERO_CROSSINGS_RATE_HERTZ
                     " in config is not a number");
    } else if (0 != xcross) {
        cfg.zero_crossings_rate_threshold_hertz = ov_value_get_number(xcross);
    }

    ov_value const *power_density =
        ov_value_pointer_get(json, "/" OV_KEY_POWERLEVEL_DENSITY_DB);

    if ((0 != power_density) && !ov_value_is_number(power_density)) {
        ov_log_error("/" OV_KEY_POWERLEVEL_DENSITY_DB
                     " in config is not a number");
    } else if (0 != power_density) {
        cfg.powerlevel_density_threshold_db =
            ov_value_get_number(power_density);
    }

error:

    return cfg;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_vad_config_to_value(ov_vad_config vad_cfg, ov_value *target) {

    ov_value *jval = target;

    if (0 == jval) {
        jval = ov_value_object();
    }

    double zcr = vad_cfg.zero_crossings_rate_threshold_hertz;
    double pwr = vad_cfg.powerlevel_density_threshold_db;

    if (0 == zcr) {
        zcr = OV_DEFAULT_ZERO_CROSSINGS_RATE_THRESHOLD_HZ;
    }

    if (0 == pwr) {
        pwr = OV_DEFAULT_POWERLEVEL_DENSITY_THRESHOLD_DB;
    }

    /* A value which is not set to its object is not owned by it: each
     * result is checked, and the value freed on failure. */

    ov_value *vad = ov_value_object();
    ov_value *number = ov_value_number(zcr);

    if (!ov_value_object_set(vad, OV_KEY_ZERO_CROSSINGS_RATE_HERTZ, number))
        goto error;

    number = ov_value_number(pwr);

    if (!ov_value_object_set(vad, OV_KEY_POWERLEVEL_DENSITY_DB, number))
        goto error;

    number = 0;

    if (!ov_value_object_set(jval, OV_KEY_VAD, vad))
        goto error;

    return jval;

error:

    number = ov_value_free(number);
    vad = ov_value_free(vad);

    // an object created here is not the one of the caller
    if (0 == target)
        jval = ov_value_free(jval);

    return 0;
}

/*----------------------------------------------------------------------------*/

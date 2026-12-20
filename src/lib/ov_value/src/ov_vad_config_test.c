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

#include "ov_vad_config.c"

#include <ov_base/ov_config_keys.h>

#include <fcntl.h>
#include <math.h>
#include <ov_test/ov_test.h>
#include <stdbool.h>
#include <stdlib.h>
#include <unistd.h>

#define DEQUALS(x, y) (0.00001 > fabs(x - y))

/*----------------------------------------------------------------------------*/

static bool vad_config_equals(ov_vad_config const c1, ov_vad_config const c2) {

    if (!DEQUALS(c1.powerlevel_density_threshold_db,
                 c2.powerlevel_density_threshold_db)) {
        return false;
    }

    if (!DEQUALS(c1.zero_crossings_rate_threshold_hertz,
                 c2.zero_crossings_rate_threshold_hertz)) {
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Whether reading json logs "not a number" (the log goes to stdout) */
static bool tells_not_a_number(ov_value const *json, ov_vad_config *cfg) {

    char path[] = "/tmp/ov_vad_config_XXXXXX";
    int fd = mkstemp(path);
    if (0 > fd)
        return false;

    fflush(stdout);
    int saved = dup(STDOUT_FILENO);
    dup2(fd, STDOUT_FILENO);

    *cfg = ov_vad_config_from_value(json);

    fflush(stdout);
    dup2(saved, STDOUT_FILENO);
    close(saved);

    char text[4096] = {0};
    lseek(fd, 0, SEEK_SET);
    ssize_t n = read(fd, text, sizeof(text) - 1);
    close(fd);
    unlink(path);

    return (0 < n) && (0 != strstr(text, "not a number"));
}

/*----------------------------------------------------------------------------*/

static int vad_config_missing_and_wrong_keys(void) {

    ov_value *jval = ov_value_object();
    ov_value *vad = ov_value_object();
    testrun(ov_value_object_set(jval, OV_KEY_VAD, vad));

    /* missing keys: defaults, nothing to tell */
    ov_vad_config cfg = {0};
    testrun(!tells_not_a_number(jval, &cfg));
    testrun(DEQUALS(0, cfg.powerlevel_density_threshold_db));
    testrun(DEQUALS(0, cfg.zero_crossings_rate_threshold_hertz));

    /* a wrong type is told */
    testrun(ov_value_object_set(vad, OV_KEY_POWERLEVEL_DENSITY_DB,
                                ov_value_string("loud")));
    testrun(tells_not_a_number(jval, &cfg));
    testrun(DEQUALS(0, cfg.powerlevel_density_threshold_db));

    jval = ov_value_free(jval);
    testrun(0 == jval);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int ov_vad_config_from_value_test(void) {

    ov_vad_config cfg = ov_vad_config_from_value(0);

    testrun(DEQUALS(0, cfg.powerlevel_density_threshold_db));

    testrun(DEQUALS(0, cfg.zero_crossings_rate_threshold_hertz));

    ov_value *jval = ov_value_object();

    cfg = ov_vad_config_from_value(jval);

    testrun(DEQUALS(0, cfg.powerlevel_density_threshold_db));

    testrun(DEQUALS(0, cfg.zero_crossings_rate_threshold_hertz));

    ov_value *j_vad_cfg = ov_value_object();

    ov_value_object_set(jval, OV_KEY_VAD, j_vad_cfg);

    testrun(ov_value_object_set(j_vad_cfg, OV_KEY_POWERLEVEL_DENSITY_DB,
                                ov_value_number(2)));

    cfg = ov_vad_config_from_value(jval);

    testrun(DEQUALS(cfg.powerlevel_density_threshold_db, 2));

    testrun(DEQUALS(0, cfg.zero_crossings_rate_threshold_hertz));

    testrun(ov_value_object_set(j_vad_cfg, OV_KEY_ZERO_CROSSINGS_RATE_HERTZ,
                                ov_value_number(17)));

    cfg = ov_vad_config_from_value(jval);

    testrun(DEQUALS(2, cfg.powerlevel_density_threshold_db));
    testrun(DEQUALS(17, cfg.zero_crossings_rate_threshold_hertz));

    jval = ov_value_free(jval);

    testrun(0 == jval);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int ov_vad_config_to_value_test(void) {

    ov_value *jval = ov_value_object();

    ov_vad_config vcfg = ov_vad_config_from_value(jval);

    ov_vad_config cfg = {
        .powerlevel_density_threshold_db = 0,
        .zero_crossings_rate_threshold_hertz = 0,
    };

    jval = ov_value_free(jval);

    testrun(vad_config_equals(cfg, vcfg));

    cfg = (ov_vad_config){
        .powerlevel_density_threshold_db = 51,
        .zero_crossings_rate_threshold_hertz = 0.021,
    };

    jval = ov_vad_config_to_value(cfg, jval);
    testrun(0 != jval);

    vcfg = ov_vad_config_from_value(jval);

    jval = ov_value_free(jval);

    testrun(vad_config_equals(cfg, vcfg));

    cfg = (ov_vad_config){
        .powerlevel_density_threshold_db = 67,
        .zero_crossings_rate_threshold_hertz = 0.04,
    };

    jval = ov_value_object();
    testrun(0 != jval);

    testrun(jval == ov_vad_config_to_value(cfg, jval));

    vcfg = ov_vad_config_from_value(jval);

    jval = ov_value_free(jval);

    testrun(vad_config_equals(cfg, vcfg));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_vad_config", ov_vad_config_from_value_test,
            vad_config_missing_and_wrong_keys,
            ov_vad_config_to_value_test);

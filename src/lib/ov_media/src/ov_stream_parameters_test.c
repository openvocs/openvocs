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
        @file           ov_stream_parameters_test.c
        @author         Michael J. Beer

        @date           2020-02-07

        ------------------------------------------------------------------------
*/
#include "ov_stream_parameters.c"
#include <ov_test/ov_test.h>

int test_ov_stream_parameters_to_value(void) {

    /* Pretty much a dummy tes to check for error handling.
    Actual functionality is checked in ...from_json test */
    ov_stream_parameters sparams = {0};
    testrun(!ov_stream_parameters_to_value(sparams, 0));
    ov_value *recpt = ov_value_object();
    testrun(ov_stream_parameters_to_value(sparams, recpt));

    recpt = ov_value_free(recpt);
    testrun(0 == recpt);

    /* A target which is no object: failed to set, leaked what it had made and
     * returned true */

    sparams.codec_parameters = ov_value_string("opus");

    recpt = ov_value_array();
    testrun(!ov_stream_parameters_to_value(sparams, recpt));
    testrun(0 == ov_value_array_count(recpt));
    recpt = ov_value_free(recpt);

    recpt = ov_value_string("abc");
    testrun(!ov_stream_parameters_to_value(sparams, recpt));
    recpt = ov_value_free(recpt);

    // The parameters are copied, not moved

    recpt = ov_value_object();
    testrun(ov_stream_parameters_to_value(sparams, recpt));
    testrun(0 != sparams.codec_parameters);
    testrun(sparams.codec_parameters !=
            ov_value_pointer_get(recpt, "/" OV_KEY_STREAM_PARAMETERS "/" OV_KEY_CODEC));
    testrun(0 == strcmp("opus",
                        ov_value_get_string(ov_value_pointer_get(
                            recpt,
                            "/" OV_KEY_STREAM_PARAMETERS "/" OV_KEY_CODEC))));

    recpt = ov_value_free(recpt);

    testrun(ov_stream_parameters_clear(&sparams));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stream_parameters_from_value(void) {

    testrun(!ov_stream_parameters_from_value(0, 0));

    ov_stream_parameters sparams = {0};

    testrun(!ov_stream_parameters_from_value(0, &sparams));

    ov_value *jv = ov_value_object();

    char const *dummy_codec = "Eat me";

    ov_stream_parameters ref_params = {
        .codec_parameters = ov_value_string(dummy_codec),
    };

    testrun(ov_stream_parameters_to_value(ref_params, jv));

    testrun(ov_stream_parameters_from_value(jv, &sparams));

    char const *read_dummy_codec = ov_value_get_string(sparams.codec_parameters);

    testrun(0 != read_dummy_codec);
    testrun(0 == strcmp(dummy_codec, read_dummy_codec));

    /* What was read is a copy: it used to point into jv */

    ov_value const *in_jv =
        ov_value_pointer_get(jv, "/" OV_KEY_STREAM_PARAMETERS "/" OV_KEY_CODEC);

    testrun(0 != in_jv);
    testrun(in_jv != sparams.codec_parameters);

    // Reading again replaces what was there (no leak)

    testrun(ov_stream_parameters_from_value(jv, &sparams));
    testrun(in_jv != sparams.codec_parameters);

    // No stream parameters / no codec: error, target unchanged

    ov_value *other = ov_value_object();
    ov_value *kept = sparams.codec_parameters;

    testrun(!ov_stream_parameters_from_value(other, &sparams));
    testrun(kept == sparams.codec_parameters);

    testrun(ov_value_object_set(other, OV_KEY_STREAM_PARAMETERS,
                               ov_value_object()));
    testrun(!ov_stream_parameters_from_value(other, &sparams));
    testrun(kept == sparams.codec_parameters);

    other = ov_value_free(other);

    jv = ov_value_free(jv);
    testrun(0 == jv);

    /* jv is gone, the parameters are still there */

    read_dummy_codec = ov_value_get_string(sparams.codec_parameters);
    testrun(0 != read_dummy_codec);
    testrun(0 == strcmp(dummy_codec, read_dummy_codec));

    ov_value *helper = (ov_value *)ref_params.codec_parameters;
    ref_params.codec_parameters = 0;

    testrun(0 == ov_value_free(helper));

    testrun(ov_stream_parameters_clear(&sparams));
    testrun(0 == sparams.codec_parameters);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_stream_parameters_clear(void) {

    testrun(!ov_stream_parameters_clear(0));

    ov_stream_parameters sparams = {0};

    // returned false on success

    testrun(ov_stream_parameters_clear(&sparams));

    /* Clearing must not touch the JSON the parameters were read from: it
     * removed the codec from it */

    char const *str = "{\"" OV_KEY_STREAM_PARAMETERS "\":{\"" OV_KEY_CODEC
                      "\":{\"codec\":\"opus\"}}}";

    ov_value *jv = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
    testrun(0 != jv);

    testrun(ov_stream_parameters_from_value(jv, &sparams));
    testrun(0 != sparams.codec_parameters);

    testrun(ov_stream_parameters_clear(&sparams));
    testrun(0 == sparams.codec_parameters);

    testrun(0 == strcmp("opus",
                        ov_value_get_string(ov_value_pointer_get(
                            jv, "/" OV_KEY_STREAM_PARAMETERS "/" OV_KEY_CODEC
                                "/codec"))));

    // and the other way round: the JSON freed first

    testrun(ov_stream_parameters_from_value(jv, &sparams));
    jv = ov_value_free(jv);

    testrun(0 == strcmp("opus", ov_value_get_string(ov_value_pointer_get(
                                    sparams.codec_parameters, "/codec"))));

    testrun(ov_stream_parameters_clear(&sparams));
    testrun(ov_stream_parameters_clear(&sparams));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_stream_parameters", test_ov_stream_parameters_to_value,
            test_ov_stream_parameters_from_value,
            test_ov_stream_parameters_clear);

/*----------------------------------------------------------------------------*/

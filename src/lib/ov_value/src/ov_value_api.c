/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_value_api.c
        @author         Markus Töpfer

        @date           2021-02-04


        ------------------------------------------------------------------------
*/
#include "../include/ov_value_api.h"

#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_id.h>
#include <ov_base/ov_time.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

bool ov_value_api_event_is(const ov_value *val, const char *event) {

    const char *check = ov_value_api_get_event(val);
    if (!check || !event)
        goto error;

    if (0 == strcmp(check, event))
        return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

const char *ov_value_api_get_event(const ov_value *val) {
    return ov_value_get_string(ov_value_object_get(val, OV_VALUE_API_KEY_EVENT));
}

/*----------------------------------------------------------------------------*/

const char *ov_value_api_get_uuid(const ov_value *val) {
    return ov_value_get_string(ov_value_object_get(val, OV_VALUE_API_KEY_UUID));
}

/*----------------------------------------------------------------------------*/

const char *ov_value_api_get_type(const ov_value *val) {
    return ov_value_get_string(ov_value_object_get(val, OV_VALUE_API_KEY_TYPE));
}

/*----------------------------------------------------------------------------*/

const char *ov_value_api_get_channel(const ov_value *val) {
    return ov_value_get_string(
        ov_value_object_get(val, OV_VALUE_API_KEY_CHANNEL));
}

/*----------------------------------------------------------------------------*/

double ov_value_api_get_version(const ov_value *val) {
    return ov_value_get_number(
        ov_value_object_get(val, OV_VALUE_API_KEY_VERSION));
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_api_get_error(const ov_value *val) {
    return ov_value_object_get(val, OV_VALUE_API_KEY_ERROR);
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_api_get_request(const ov_value *val) {
    return ov_value_object_get(val, OV_VALUE_API_KEY_REQUEST);
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_api_get_response(const ov_value *val) {
    return ov_value_object_get(val, OV_VALUE_API_KEY_RESPONSE);
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_api_get_parameter(const ov_value *val) {
    return ov_value_object_get(val, OV_VALUE_API_KEY_PARAMETER);
}

/*----------------------------------------------------------------------------*/

/* What says that there is no error: nothing, null, false, "", {} and [] */
static bool is_no_error(const ov_value *error) {

    if (!error || ov_value_is_null(error))
        return true;

    if (ov_value_is_object(error))
        return 0 == ov_value_object_count(error);

    if (ov_value_is_array(error))
        return 0 == ov_value_array_count(error);

    if (ov_value_is_string(error)) {
        const char *text = ov_value_get_string(error);
        return !text || (0 == text[0]);
    }

    return ov_value_is_bool(error) && !ov_value_get_bool(error);
}

/*----------------------------------------------------------------------------*/

/* The code of what is in "error" of a message. An error whose code is none (not
 * there, no number, negative, too big, NaN) was the code 0 as without an error:
 * a request which had failed was taken for one which had not. */
static uint64_t code_of(const ov_value *error) {

    if (is_no_error(error))
        return 0;

    const ov_value *value = ov_value_object_get(error, OV_VALUE_API_KEY_CODE);

    if (!ov_value_is_number(value))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    const double code = ov_value_get_number(value);

    // only a number which fits is cast
    if (!(code >= 0) || (code >= 18446744073709551616.0))
        return OV_ERROR_CODE_PROCESSING_ERROR;

    return (uint64_t)code;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_value_api_get_error_code(const ov_value *val) {

    return code_of(ov_value_api_get_error(val));
}

/*----------------------------------------------------------------------------*/

const char *ov_value_api_get_error_desc(const ov_value *val) {

    return ov_value_get_string(ov_value_object_get(ov_value_api_get_error(val),
                                                 OV_VALUE_API_KEY_DESCRIPTION));
}

/*----------------------------------------------------------------------------*/

bool ov_value_api_get_error_parameter(const ov_value *val, uint64_t *code,
                                      const char **desc) {

    if (!val || !code || !desc)
        goto error;

    ov_value const *error = ov_value_pointer_get(val, "/" OV_VALUE_API_KEY_ERROR);

    if (!error) {

        *code = 0;
        *desc = NULL;

    } else {

        *code = code_of(error);
        *desc = ov_value_get_string(
            ov_value_pointer_get(error, "/" OV_VALUE_API_KEY_DESCRIPTION));
    }

    return true;

error:
    return false;
}
/*----------------------------------------------------------------------------*/

bool ov_value_api_set_event(ov_value *val, const char *str) {

    ov_value *data = ov_value_string(str);
    if (ov_value_object_set(val, OV_VALUE_API_KEY_EVENT, data))
        return true;
    data = ov_value_free(data);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_value_api_set_type(ov_value *val, const char *str) {

    ov_value *data = ov_value_string(str);
    if (ov_value_object_set(val, OV_VALUE_API_KEY_TYPE, data))
        return true;
    data = ov_value_free(data);
    return false;
}
/*----------------------------------------------------------------------------*/

bool ov_value_api_set_uuid(ov_value *val, const char *str) {

    ov_value *data = ov_value_string(str);
    if (ov_value_object_set(val, OV_VALUE_API_KEY_UUID, data))
        return true;
    data = ov_value_free(data);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_value_api_set_channel(ov_value *val, const char *str) {

    ov_value *data = ov_value_string(str);
    if (ov_value_object_set(val, OV_VALUE_API_KEY_CHANNEL, data))
        return true;
    data = ov_value_free(data);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_value_api_set_version(ov_value *val, double version) {

    ov_value *data = ov_value_number(version);
    if (ov_value_object_set(val, OV_VALUE_API_KEY_VERSION, data))
        return true;
    data = ov_value_free(data);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_api_set_parameter(ov_value *val) {

    ov_value *data = ov_value_object();
    if (ov_value_object_set(val, OV_VALUE_API_KEY_PARAMETER, data))
        return data;

    data = ov_value_free(data);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_api_message_create(const char *name, const char *id,
                                           double version) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    ov_id uuid = {0};
    ov_id_fill_with_uuid(uuid);

    if (!name)
        goto error;

    out = ov_value_object();
    if (!out)
        goto error;

    val = ov_value_string(name);
    if (!ov_value_object_set(out, OV_VALUE_API_KEY_EVENT, val))
        goto error;

    if (!id) {
        id = uuid;
    }

    val = ov_value_string(id);
    if (!ov_value_object_set(out, OV_VALUE_API_KEY_UUID, val))
        goto error;

    if (0 != version) {
        val = ov_value_number(version);
        if (!ov_value_object_set(out, OV_VALUE_API_KEY_VERSION, val))
            goto error;
    }

    return out;
error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *
ov_value_api_create_success_response(const ov_value *input) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!input)
        goto error;

    const char *event = ov_value_api_get_event(input);
    const char *id = ov_value_api_get_uuid(input);
    double version = ov_value_api_get_version(input);
    const char *client =
        ov_value_get_string(ov_value_object_get(input, OV_VALUE_API_KEY_CLIENT));

    if (!event)
        goto error;

    out = ov_value_api_message_create(event, id, version);
    if (!out)
        goto error;

    if (!ov_value_copy((void **)&val, input))
        goto error;

    if (!ov_value_object_set(out, OV_VALUE_API_KEY_REQUEST, val))
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(out, OV_VALUE_API_KEY_RESPONSE, val))
        goto error;

    if (client) {

        val = ov_value_string(client);
        if (!ov_value_object_set(out, OV_VALUE_API_KEY_CLIENT, val))
            goto error;
    }
    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_api_create_error_response(const ov_value *input,
                                                  uint64_t code,
                                                  const char *desc) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *obj = NULL;

    if (!input)
        return ov_value_api_create_error(code, desc);

    out = ov_value_api_create_success_response(input);
    if (!out)
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(out, OV_VALUE_API_KEY_ERROR, val))
        goto error;

    obj = val;

    val = ov_value_number((double)code);
    if (!ov_value_object_set(obj, OV_VALUE_API_KEY_CODE, val))
        goto error;

    val = ov_value_string(desc);
    if (!ov_value_object_set(obj, OV_VALUE_API_KEY_DESCRIPTION, val))
        goto error;

    return out;
error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_api_create_error(uint64_t code, const char *desc) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *obj = NULL;

    out = ov_value_object();
    if (!out)
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(out, OV_VALUE_API_KEY_ERROR, val))
        goto error;

    obj = val;

    val = ov_value_number((double)code);
    if (!ov_value_object_set(obj, OV_VALUE_API_KEY_CODE, val))
        goto error;

    val = ov_value_string(desc);
    if (!ov_value_object_set(obj, OV_VALUE_API_KEY_DESCRIPTION, val))
        goto error;

    return out;
error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_value_api_add_error(ov_value *msg, uint64_t code,
                            const char *desc) {

    ov_value *val = NULL;
    ov_value *obj = NULL;

    if (!msg || !ov_value_is_object(msg))
        goto error;

    obj = ov_value_object();
    if (!obj)
        goto error;

    val = ov_value_number((double)code);
    if (!ov_value_object_set(obj, OV_VALUE_API_KEY_CODE, val))
        goto error;

    val = ov_value_string(desc);
    if (!ov_value_object_set(obj, OV_VALUE_API_KEY_DESCRIPTION, val))
        goto error;

    val = NULL;
    if (!ov_value_object_set(msg, OV_VALUE_API_KEY_ERROR, obj))
        goto error;

    return true;
error:
    ov_value_free(val);
    ov_value_free(obj);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_api_create_error_code(uint64_t code, const char *desc) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    out = ov_value_object();
    if (!out)
        goto error;

    val = ov_value_number((double)code);
    if (!ov_value_object_set(out, OV_VALUE_API_KEY_CODE, val))
        goto error;

    val = ov_value_string(desc);
    if (!ov_value_object_set(out, OV_VALUE_API_KEY_DESCRIPTION, val))
        goto error;

    return out;
error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      COMMON API EVENT MESSAGES
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_value_api_create_ping(void) {

    ov_value *out = ov_value_object();
    ov_value *val = ov_value_string(OV_VALUE_API_PING);
    if (!ov_value_object_set(out, OV_VALUE_API_KEY_EVENT, val))
        goto error;

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_api_create_pong(void) {

    char *timestamp = ov_timestamp(true);

    ov_value *out = ov_value_object();
    ov_value *val = ov_value_string(OV_VALUE_API_PONG);
    if (!ov_value_object_set(out, OV_VALUE_API_KEY_EVENT, val))
        goto error;

    val = ov_value_string(timestamp);
    if (!ov_value_object_set(out, OV_VALUE_API_KEY_TIMESTAMP, val))
        goto error;

    timestamp = ov_data_pointer_free(timestamp);
    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    timestamp = ov_data_pointer_free(timestamp);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_value_api_set_current_timestamp(ov_value *value) {

    if (!value)
        return false;

    char *timestamp = ov_timestamp(true);

    ov_value *val = ov_value_string(timestamp);
    timestamp = ov_data_pointer_free(timestamp);
    if (ov_value_object_set(value, OV_VALUE_API_KEY_TIMESTAMP, val))
        return true;

    val = ov_value_free(val);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_value_api_create_path(const char *path) {

    if (!path)
        return NULL;

    ov_value *out = ov_value_object();
    ov_value *val = ov_value_string(path);

    if (!ov_value_object_set(out, OV_VALUE_API_KEY_PATH, val))
        goto error;

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

const char *ov_value_api_get_path(const ov_value *input) {

    return ov_value_get_string(ov_value_object_get(input, OV_VALUE_API_KEY_PATH));
}

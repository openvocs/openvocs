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

/*----------------------------------------------------------------------------*/

#include "ov_sip_permission.h"
#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>

/*----------------------------------------------------------------------------*/

static ov_value *json_string(char const *str) {

    if (0 == str) {
        return 0;
    } else {
        return ov_value_string(str);
    }
}

/*----------------------------------------------------------------------------*/

struct put_return {

    ov_value *value;
    bool ok;
};

static struct put_return put(ov_value *object, char const *key,
                             ov_value *value) {

    struct put_return ret = {0};

    if (ov_value_object_set(object, key, value)) {

        ret.ok = true;
        return ret;

    } else {

        ret.ok = false;
        ret.value = value;
        return ret;
    }
}

/*----------------------------------------------------------------------------*/

ov_value *ov_sip_permission_to_value(ov_sip_permission self) {

    ov_value *permission = ov_value_object();

    struct put_return rv_caller =
        put(permission, OV_KEY_CALLER, json_string(self.caller));

    struct put_return rv_callee =
        put(permission, OV_KEY_CALLEE, json_string(self.callee));

    struct put_return rv_loop =
        put(permission, OV_KEY_LOOP, json_string(self.loop));

    struct put_return rv_from =
        put(permission, OV_KEY_VALID_FROM, ov_value_number((double)self.from_epoch));

    struct put_return rv_until =
        put(permission, OV_KEY_VALID_UNTIL, ov_value_number((double)self.until_epoch));

    // one which is given but not stored would mean: anyone
    const bool stored = (rv_caller.ok || !self.caller) &&
                        (rv_callee.ok || !self.callee);

    if (stored && (rv_caller.ok || rv_callee.ok) && rv_loop.ok && rv_from.ok &&
        rv_until.ok) {

        rv_caller.value = ov_value_free(rv_caller.value);
        rv_callee.value = ov_value_free(rv_callee.value);
        return permission;

    } else {

        rv_caller.value = ov_value_free(rv_caller.value);
        rv_callee.value = ov_value_free(rv_callee.value);
        rv_loop.value = ov_value_free(rv_loop.value);
        rv_from.value = ov_value_free(rv_from.value);
        rv_until.value = ov_value_free(rv_until.value);
        permission = ov_value_free(permission);

        return 0;
    }
}

/*----------------------------------------------------------------------------*/

static bool is_valid_number(ov_value const *val) {

    if (!ov_value_is_number(val)) {
        char *str = ov_value_json_encode(val);
        ov_log_error("%s is not a valid number", str);
        free(str);
        return false;
    } else {
        return true;
    }
}

/*----------------------------------------------------------------------------*/

static bool is_positive_number(double val) {

    if (0 > val) {

        ov_log_error("Positive number expected, but got %f", val);
        return false;

    } else {
        return true;
    }
}

/*----------------------------------------------------------------------------*/

struct uint64_from_value_retval {

    uint64_t value;
    bool ok;
    bool not_there;
};

static struct uint64_from_value_retval
uint64_from_value(ov_value const *jval) {

    /*  absent, null or ""      -> not_there, value 0 == no limit
     *  number within uint64    -> ok, epoch
     *  timestamp string        -> ok, epoch of 2017-11-20T14:57:01Z
     *                             (as used within the whitelist of a loop)
     *  anything else           -> neither ok nor not_there == error
     *
     *  Something which is not understood MUST NOT become "no limit". */

    struct uint64_from_value_retval retval = {
        .ok = false,
    };

    if ((0 == jval) || ov_value_is_null(jval)) {

        retval.not_there = true;
        retval.value = 0;

    } else if (ov_value_is_string(jval)) {

        const char *string = ov_value_get_string(jval);
        ov_time time = {0};

        if ((0 != string) && (0 == string[0])) {

            retval.not_there = true;

        } else if (ov_timestamp_parse(string, &time.year, &time.month,
                                      &time.day, &time.hour, &time.minute,
                                      &time.second)) {

            // 0 is some time before 1970 or without date
            retval.value = ov_time_to_epoch(time);
            retval.ok = (0 != retval.value);
        }

        if (!retval.ok && !retval.not_there) {
            ov_log_error("%s is not a valid timestamp",
                         string ? string : "(null)");
        }

    } else if (is_valid_number(jval)) {

        double val = ov_value_get_number(jval);

        /* 2^64 is the first double which is no uint64_t, NAN fails any
         * comparison */

        if (!is_positive_number(val)) {

            retval.ok = false;

        } else if (!(val >= 0) || !(val < 18446744073709551616.0)) {

            ov_log_error("Number out of range: %f", val);

        } else {

            retval.ok = true;
            retval.value = (uint64_t)val;
        }
    }

    return retval;
}

/*----------------------------------------------------------------------------*/

static void set(bool *var, bool value) {

    if (0 != var) {
        *var = value;
    }
}

/*----------------------------------------------------------------------------*/

/* A missing caller / callee is a wildcard. A key that is there but holds
 * no string must not become a wildcard, since that would let anyone in. */
static bool optional_string(ov_value const *jval, char const *key,
                            char const **out) {

    ov_value const *v = ov_value_pointer_get(jval, key);
    *out = 0;

    if ((0 == v) || ov_value_is_null(v)) {
        return true;
    }

    *out = ov_value_get_string(v);
    return 0 != *out;
}

/*----------------------------------------------------------------------------*/

ov_sip_permission ov_sip_permission_from_value(ov_value const *jval,
                                              bool *ok) {
    ov_sip_permission p = {0};

    char const *caller = 0;
    char const *callee = 0;

    bool strings_ok =
        optional_string(jval, "/" OV_KEY_CALLER, &caller) &&
        optional_string(jval, "/" OV_KEY_CALLEE, &callee);

    char const *loop = ov_value_get_string(ov_value_pointer_get(jval, "/" OV_KEY_LOOP));

    struct uint64_from_value_retval from_epoch =
        uint64_from_value(ov_value_pointer_get(jval, "/" OV_KEY_VALID_FROM));

    struct uint64_from_value_retval until_epoch =
        uint64_from_value(ov_value_pointer_get(jval, "/" OV_KEY_VALID_UNTIL));

    if (strings_ok && ((0 != caller) || (0 != callee)) && (0 != loop) &&
        (from_epoch.not_there || from_epoch.ok) &&
        (until_epoch.not_there || until_epoch.ok) &&
        ((0 == from_epoch.value) || (0 == until_epoch.value) ||
         (from_epoch.value <= until_epoch.value))) {

        set(ok, true);

        p.caller = caller;
        p.callee = callee;
        p.loop = loop;
        p.from_epoch = from_epoch.value;
        p.until_epoch = until_epoch.value;

    } else {

        set(ok, false);
    }

    return p;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_permission_equals(const ov_sip_permission p1,
                              const ov_sip_permission p2) {

    if ((p1.from_epoch != p2.from_epoch) ||
        (p1.until_epoch != p2.until_epoch) ||
        (!ov_string_equal(p1.caller, p2.caller)) ||
        (!ov_string_equal(p1.callee, p2.callee)) ||
        (!ov_string_equal(p1.loop, p2.loop))) {
        return false;
    } else {
        return true;
    }
}

/*----------------------------------------------------------------------------*/

static bool permission_clear(void *source) {

    if (0 != source) {
        memset(source, 0, sizeof(ov_sip_permission));
        return true;
    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

static void *permission_copy(void **destination, const void *source) {

    ov_sip_permission *dest = 0;

    if (0 != source) {

        if (0 != destination) {
            dest = *destination;
        }

        dest = OV_OR_DEFAULT(dest, calloc(1, sizeof(ov_sip_permission)));

        if (0 == dest) {
            return 0;
        }

        if (0 != destination) {
            *destination = dest;
        }

        memcpy(dest, source, sizeof(ov_sip_permission));
    }

    return dest;
}

/*----------------------------------------------------------------------------*/

static char const *str_with_prefix(char *target, size_t target_size,
                                   char const *prefix, char const *str) {

    if (0 == str) {

        return "";

    } else if ((0 == prefix) || (0 == target)) {

        return str;

    } else {

        memset(target, 0, target_size);
        snprintf(target, target_size, "%s: %s\n", prefix, str);

        /* a line which was cut still ends as a line */
        if ((target_size > 1) && (strlen(target) == target_size - 1)) {
            target[target_size - 2] = '\n';
        }

        return target;
    }
}

/*----------------------------------------------------------------------------*/

static bool permission_dump(FILE *stream, const void *source) {

    ov_sip_permission const *perm = source;

    if ((0 != stream) && (0 != perm)) {

        /* One buffer for each string: all arguments are written before
         * anything is printed. */

        char buf_loop[255] = {0};
        char buf_caller[255] = {0};
        char buf_callee[255] = {0};

        fprintf(stream,
                "Permission:\n%s%s%sFrom:   %" PRIu64 "\nUntil:  %" PRIu64
                "\n",
                str_with_prefix(buf_loop, sizeof(buf_loop), "Loop",
                                perm->loop),
                str_with_prefix(buf_caller, sizeof(buf_caller), "Caller",
                                perm->caller),
                str_with_prefix(buf_callee, sizeof(buf_callee), "Callee",
                                perm->callee),
                perm->from_epoch, perm->until_epoch);

        return true;

    } else {

        return false;
    }
}

/*----------------------------------------------------------------------------*/

ov_data_function ov_sip_permission_data_functions(void) {

    return (ov_data_function){
        .clear = permission_clear,
        .free = ov_free,
        .copy = permission_copy,
        .dump = permission_dump,
    };
}

/*----------------------------------------------------------------------------*/
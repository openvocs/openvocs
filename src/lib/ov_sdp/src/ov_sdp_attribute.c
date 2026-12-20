/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_sdp_attribute.c
        @author         Markus Töpfer

        @date           2019-12-0

        @ingroup        ov_sdp_attribute

        @brief          Implementation of SDP attribute access functions

        ------------------------------------------------------------------------
*/
#include "../include/ov_sdp_attribute.h"
#include "../include/ov_sdp_grammar.h"

#include <ov_base/ov_convert.h>

#include <ov_base/ov_config_keys.h>
#include "../include/ov_sdp.h"

bool ov_sdp_attribute_is_set(const ov_sdp_list *attributes, const char *name) {

    if (!attributes || !name)
        goto error;

    size_t len = strlen(name);

    ov_sdp_list *attr = (ov_sdp_list *)attributes;

    while (attr) {

        if (!attr->key) {
            ov_log_error("SDP attribute without key");
            goto error;
        }

        if (strlen(attr->key) == len)
            if (0 == strncmp(attr->key, name, len))
                return true;

        attr = ov_node_next(attr);
    }
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_attribute_del(ov_sdp_list **attributes, const char *name) {

    if (!attributes || !name)
        goto error;

    size_t len = strlen(name);

    ov_sdp_list *attr = *attributes;
    ov_sdp_list *del = NULL;

    while (attr) {

        if (!attr->key) {
            ov_log_error("SDP attribute without key");
            goto error;
        }

        del = NULL;

        if ((strlen(attr->key) == len) && (0 == strncmp(attr->key, name, len)))
            del = attr;

        attr = ov_node_next(attr);

        if (NULL == del)
            continue;

        if (!ov_node_unplug((void **)attributes, del))
            goto error;

        del = ov_sdp_list_free(del);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

const char *ov_sdp_attribute_get(const ov_sdp_list *attributes,
                                 const char *name) {

    if (!attributes || !name)
        goto error;

    size_t len = strlen(name);

    ov_sdp_list *attr = (ov_sdp_list *)attributes;

    while (attr) {

        if (!attr->key) {
            ov_log_error("SDP attribute without key");
            goto error;
        }

        if (strlen(attr->key) == len)
            if (0 == strncmp(attr->key, name, len))
                return attr->value;

        attr = ov_node_next(attr);
    }
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_attribute_add(ov_sdp_list **attributes, const char *key,
                          const char *val) {

    ov_sdp_list *list = NULL;

    if (!attributes || !key)
        goto error;

    /*
     *      (1) validate input
     */

    if (!ov_sdp_is_token(key, strlen(key)))
        goto error;
    if (val)
        if (!ov_sdp_is_byte_string(val, strlen(val)))
            goto error;

    /*
     *      (2) create list node
     */

    list = ov_sdp_list_create();
    if (!list)
        goto error;

    list->key = key;
    list->value = val;

    /*
     *      (3) add list node to head
     */

    if (!ov_node_push((void **)attributes, list))
        goto error;

    return true;
error:
    list = ov_sdp_list_free(list);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_is_recvonly(const ov_sdp_description *description) {

    if (!description)
        return false;
    return ov_sdp_attribute_is_set(description->attributes, OV_SDP_RECV_ONLY);
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_is_sendrecv(const ov_sdp_description *description) {

    if (!description)
        return false;
    return ov_sdp_attribute_is_set(description->attributes, OV_SDP_SEND_RECV);
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_is_sendonly(const ov_sdp_description *description) {

    if (!description)
        return false;
    return ov_sdp_attribute_is_set(description->attributes, OV_SDP_SEND_ONLY);
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_is_inactive(const ov_sdp_description *description) {

    if (!description)
        return false;
    return ov_sdp_attribute_is_set(description->attributes, OV_SDP_INACTIVE);
}

/*----------------------------------------------------------------------------*/

const char *ov_sdp_get_orientation(const ov_sdp_description *description) {

    if (!description)
        return NULL;
    return ov_sdp_attribute_get(description->attributes, OV_SDP_ORIENTATION);
}

/*----------------------------------------------------------------------------*/

const char *ov_sdp_get_type(const ov_sdp_description *description) {

    if (!description)
        return NULL;
    return ov_sdp_attribute_get(description->attributes, OV_SDP_TYPE);
}

/*----------------------------------------------------------------------------*/

const char *ov_sdp_get_charset(const ov_sdp_description *description) {

    if (!description)
        return NULL;
    return ov_sdp_attribute_get(description->attributes, OV_SDP_CHARSET);
}

/*----------------------------------------------------------------------------*/

const char *ov_sdp_get_sdplang(const ov_sdp_description *description) {

    if (!description)
        return NULL;
    return ov_sdp_attribute_get(description->attributes, OV_SDP_SDPLANG);
}

/*----------------------------------------------------------------------------*/

const char *ov_sdp_get_lang(const ov_sdp_description *description) {

    if (!description)
        return NULL;
    return ov_sdp_attribute_get(description->attributes, OV_SDP_LANG);
}

/*----------------------------------------------------------------------------*/

static uint64_t get_number(const char *string) {

    if (!string)
        return 0;

    uint64_t nbr = 0;

    if (!ov_convert_string_to_uint64(string, strlen(string), &nbr))
        return 0;

    return nbr;
}

/*----------------------------------------------------------------------------*/

double ov_sdp_get_framerate(const ov_sdp_description *description) {

    double rate = 0;

    if (!description)
        return 0;

    const char *string =
        ov_sdp_attribute_get(description->attributes, OV_SDP_FRAMERATE);

    // digits and one dot: no sign, no exponent, no "inf"
    if (!string || (strlen(string) != strspn(string, "0123456789.")) ||
        !ov_convert_string_to_double(string, strlen(string), &rate))
        return 0;

    return rate;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_sdp_get_quality(const ov_sdp_description *description) {

    if (!description)
        return 0;
    return get_number(
        ov_sdp_attribute_get(description->attributes, OV_SDP_QUALITY));
}

/*----------------------------------------------------------------------------*/

/* The attribute "key:name ..." of a description, e.g. a=rtpmap:98 L16/16000.
 *
 * name is the payload type and MUST match completely. Key and name used to
 * be compared as prefixes ("9" found the attribute of "98", "rtpmap-x" was a
 * rtpmap), a flag attribute without value was handed to strncmp as NULL, and
 * a value without content after the name returned the pointer 0x1. */
static ov_sdp_list *find_format_attribute(const ov_sdp_description *description,
                                          const char *key, const char *name,
                                          const char **content) {

    if (!description || !key || !name)
        return NULL;

    size_t len = strlen(name);
    if (0 == len)
        return NULL;

    ov_sdp_list *attr = description->attributes;

    for (; attr; attr = ov_node_next(attr)) {

        if (!attr->key || !attr->value)
            continue;

        if (0 != strcmp(attr->key, key))
            continue;

        if (0 != strncmp(attr->value, name, len))
            continue;

        // name SP content
        if ((' ' != attr->value[len]) || (0 == attr->value[len + 1]))
            continue;

        if (content)
            *content = attr->value + len + 1;

        return attr;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool delete_format_attribute(ov_sdp_description *description,
                                    const char *key, const char *name) {

    if (!description || !key || !name)
        return false;

    size_t len = strlen(name);
    if (0 == len)
        return true;

    ov_sdp_list *attr = description->attributes;

    while (attr) {

        ov_sdp_list *next = ov_node_next(attr);

        if (attr->key && attr->value && (0 == strcmp(attr->key, key)) &&
            (0 == strncmp(attr->value, name, len)) &&
            (' ' == attr->value[len]) && (0 != attr->value[len + 1])) {

            if (!ov_node_unplug((void **)&description->attributes, attr))
                return false;

            ov_sdp_list_free(attr);
        }

        attr = next;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

const char *ov_sdp_get_fmtp(const ov_sdp_description *description,
                            const char *name) {

    const char *content = NULL;

    if (!find_format_attribute(description, OV_SDP_FMTP, name, &content))
        return NULL;

    return content;
}

/*----------------------------------------------------------------------------*/

/* The const of the public signature is wrong (it is kept, callers are
 * compiled against it): the attributes of the description are changed.
 * A description is never defined const (they are created on the heap, or
 * are part of a session), so the change through the cast is defined. */
bool ov_sdp_del_fmtp(const ov_sdp_description *description, const char *name) {

    return delete_format_attribute((ov_sdp_description *)description,
                                   OV_SDP_FMTP, name);
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_remove_fmtp(ov_sdp_description *description, const char *name) {

    return delete_format_attribute(description, OV_SDP_FMTP, name);
}

/*----------------------------------------------------------------------------*/

const char *ov_sdp_get_rtpmap(const ov_sdp_description *description,
                              const char *name) {

    const char *content = NULL;

    if (!find_format_attribute(description, OV_SDP_RTPMAP, name, &content))
        return NULL;

    return content;
}

/*----------------------------------------------------------------------------*/

// (const: see ov_sdp_del_fmtp)
bool ov_sdp_del_rtpmap(const ov_sdp_description *description,
                       const char *name) {

    return delete_format_attribute((ov_sdp_description *)description,
                                   OV_SDP_RTPMAP, name);
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_remove_rtpmap(ov_sdp_description *description, const char *name) {

    return delete_format_attribute(description, OV_SDP_RTPMAP, name);
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_attributes_iterate(ov_sdp_list **attributes, const char *name,
                               const char **out) {

    if (!attributes || !name || !out)
        goto error;

    ov_sdp_list *attr = *attributes;

    size_t len = strlen(name);
    while (attr) {

        if (!attr->key) {
            ov_log_error("SDP attribute without key");
            goto error;
        }

        if ((len == strlen(attr->key)) &&
            (0 == strncmp(attr->key, name, len))) {
            *out = attr->value;

            attr = ov_node_next(attr);
            *attributes = attr;
            return true;
        }

        attr = ov_node_next(attr);
    }

    *out = NULL;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sdp_add_fmt(ov_sdp_description *desc, const char *fmt) {

    if (!desc || !fmt)
        goto error;

    if (!ov_sdp_is_token(fmt, strlen(fmt)))
        goto error;

    ov_sdp_list *item = ov_sdp_list_create();
    if (!item)
        goto error;

    item->value = fmt;
    if (!ov_node_push((void **)&desc->media.formats, item)) {
        item = ov_sdp_list_free(item);
        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_sdp_rtpmap_to_value(const ov_sdp_description *desc,
                                     const char *fmt) {

    /* rtpmap: encoding name "/" clock rate [ "/" encoding parameters ]
     *
     * A map without clock rate crashed (pointer arithmetic with NULL), a
     * rate which is no number freed the name twice, and the common form
     * without parameters returned NULL. */

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!desc || !fmt)
        goto error;

    const char *map = ov_sdp_get_rtpmap(desc, fmt);
    if (!map)
        goto error;

    size_t len = strlen(map);

    const char *slash = memchr(map, '/', len);
    if (!slash || (slash == map))
        goto error;

    const char *rate = slash + 1;
    size_t rate_len = len - ((size_t)(rate - map));

    const char *parameter = memchr(rate, '/', rate_len);
    size_t parameter_len = 0;

    if (parameter) {
        rate_len = (size_t)(parameter - rate);
        parameter++;
        parameter_len = len - ((size_t)(parameter - map));
    }

    if (0 == rate_len)
        goto error;

    for (size_t i = 0; i < rate_len; i++) {
        if ((rate[i] < '0') || (rate[i] > '9'))
            goto error;
    }

    uint64_t number = 0;

    if (!ov_convert_string_to_uint64(rate, rate_len, &number))
        goto error;

    out = ov_value_object();
    if (!out)
        goto error;

    // val belongs to out once it is set

    val = ov_value_string_len(map, (size_t)(slash - map));
    if (!val)
        goto error;

    if (!ov_value_object_set(out, OV_KEY_NAME, val))
        goto error;

    val = ov_value_number((double)number);
    if (!ov_value_object_set(out, OV_KEY_SAMPLE_RATE_HERTZ, val))
        goto error;

    val = NULL;

    if (parameter && (0 < parameter_len)) {

        val = ov_value_string_len(parameter, parameter_len);
        if (!val)
            goto error;

        if (!ov_value_object_set(out, OV_KEY_PARAMETER, val))
            goto error;

        val = NULL;
    }

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

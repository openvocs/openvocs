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
        @file           ov_sip_dialog.c
        @author         Markus Töpfer

        @date           2026-12-10


        ------------------------------------------------------------------------
*/
#include "../include/ov_sip_dialog.h"

#include <stdio.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

static char *tag_dup(const ov_sip_address *address) {

    const ov_sip_param *tag = ov_sip_params_get(&address->params, "tag");

    /* No tag: a peer of RFC 2543, its tag is the empty one (12.1.1) */

    if (!tag || !tag->value.start || (0 == tag->value.length))
        return strdup("");

    return ov_sip_pointer_dup(tag->value);
}

/*----------------------------------------------------------------------------*/

static char *header_dup(const ov_sip_message *msg, const char *name) {

    const ov_sip_header *header = ov_sip_message_header(msg, name);

    if (!header)
        return NULL;

    return ov_sip_pointer_dup(header->value);
}

/*----------------------------------------------------------------------------*/

static char *contact_dup(const ov_sip_message *msg) {

    ov_sip_address contact = {0};
    ov_sip_uri uri = {0};

    if (!ov_sip_message_get_contact(msg, &contact) || contact.wildcard)
        return NULL;

    if (!ov_sip_uri_parse(contact.uri, &uri) || !uri.sip)
        return NULL;

    return ov_sip_pointer_dup(contact.uri);
}

/*----------------------------------------------------------------------------*/

/* The route set of the Record-Route of a message, reversed for the side
 * which sent the request */
static bool set_routes(ov_sip_dialog *self, const ov_sip_message *msg,
                       bool reverse) {

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};
    ov_sip_address address = {0};

    size_t count = 0;

    while (ov_sip_message_value_next(msg, OV_SIP_RECORD_ROUTE, &iter, &item))
        count++;

    // a malformed Record-Route is no route set without it
    if (ov_sip_value_iterator_malformed(&iter))
        return false;

    if (0 == count)
        return true;

    self->route = calloc(count, sizeof(char *));
    if (!self->route)
        return false;

    self->routes = count;

    iter = (ov_sip_value_iterator){0};
    size_t i = 0;

    while ((i < count) &&
           ov_sip_message_value_next(msg, OV_SIP_RECORD_ROUTE, &iter, &item)) {

        if (!ov_sip_address_parse(item, &address) || address.wildcard)
            return false;

        size_t slot = reverse ? (count - 1 - i) : i;

        self->route[slot] = ov_sip_pointer_dup(item);
        if (!self->route[slot])
            return false;

        i++;
    }

    return (i == count);
}

/*----------------------------------------------------------------------------*/

ov_sip_dialog *ov_sip_dialog_free(ov_sip_dialog *self) {

    if (!self)
        return NULL;

    free(self->call_id);
    free(self->local_tag);
    free(self->remote_tag);
    free(self->local);
    free(self->remote);
    free(self->remote_target);

    for (size_t i = 0; i < self->routes; i++)
        free(self->route[i]);

    free(self->route);
    free(self);

    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool is_secure(const ov_sip_message *request) {

    ov_sip_uri uri = {0};

    return ov_sip_uri_parse(request->request.uri, &uri) && uri.secure;
}

/*----------------------------------------------------------------------------*/

ov_sip_dialog *ov_sip_dialog_create_uac(const ov_sip_message *request,
                                        const ov_sip_message *response) {

    ov_sip_dialog *self = NULL;

    ov_sip_address from = {0};
    ov_sip_address to = {0};
    ov_sip_cseq cseq = {0};
    ov_memory_pointer call_id = {0};

    if (!request || !response || ov_sip_message_is_response(request) ||
        !ov_sip_message_is_response(response))
        goto error;

    if (!ov_sip_message_get_from(request, &from) ||
        !ov_sip_message_get_to(response, &to) ||
        !ov_sip_message_get_cseq(request, &cseq) ||
        !ov_sip_message_get_call_id(request, &call_id))
        goto error;

    self = calloc(1, sizeof(ov_sip_dialog));
    if (!self)
        goto error;

    self->call_id = ov_sip_pointer_dup(call_id);
    self->local_tag = tag_dup(&from);
    self->remote_tag = tag_dup(&to);
    self->local = header_dup(request, OV_SIP_FROM);
    self->remote = header_dup(response, OV_SIP_TO);
    self->remote_target = contact_dup(response);
    self->local_cseq = cseq.number;
    self->secure = is_secure(request);

    if (!self->call_id || !self->local_tag || !self->remote_tag ||
        !self->local || !self->remote || !self->remote_target)
        goto error;

    if (!set_routes(self, response, true))
        goto error;

    return self;

error:
    ov_sip_dialog_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_sip_dialog *ov_sip_dialog_create_uas(const ov_sip_message *request,
                                        const char *local_tag) {

    ov_sip_dialog *self = NULL;

    ov_sip_address from = {0};
    ov_sip_address to = {0};
    ov_sip_cseq cseq = {0};
    ov_memory_pointer call_id = {0};

    if (!request || !local_tag || (0 == local_tag[0]) ||
        ov_sip_message_is_response(request))
        goto error;

    if (!ov_sip_message_get_from(request, &from) ||
        !ov_sip_message_get_to(request, &to) ||
        !ov_sip_message_get_cseq(request, &cseq) ||
        !ov_sip_message_get_call_id(request, &call_id))
        goto error;

    self = calloc(1, sizeof(ov_sip_dialog));
    if (!self)
        goto error;

    const ov_sip_header *to_header = ov_sip_message_header(request, OV_SIP_TO);

    if (ov_sip_params_get(&to.params, "tag")) {

        self->local = ov_sip_pointer_dup(to_header->value);
        self->local_tag = tag_dup(&to);

    } else {

        size_t size = to_header->value.length + strlen(local_tag) + 6;

        self->local = calloc(1, size);

        if (self->local)
            snprintf(self->local, size, "%.*s;tag=%s",
                     (int)to_header->value.length,
                     (const char *)to_header->value.start, local_tag);

        self->local_tag = strdup(local_tag);
    }

    self->call_id = ov_sip_pointer_dup(call_id);
    self->remote_tag = tag_dup(&from);
    self->remote = header_dup(request, OV_SIP_FROM);
    self->remote_target = contact_dup(request);
    self->remote_cseq = cseq.number;
    self->remote_cseq_set = true;
    self->secure = is_secure(request);

    if (!self->call_id || !self->local_tag || !self->remote_tag ||
        !self->local || !self->remote || !self->remote_target)
        goto error;

    if (!set_routes(self, request, false))
        goto error;

    return self;

error:
    ov_sip_dialog_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool tag_is(const ov_sip_address *address, const char *tag) {

    const ov_sip_param *param = ov_sip_params_get(&address->params, "tag");

    if (!param || !param->value.start)
        return (0 == tag[0]);

    return ov_sip_pointer_equals(param->value, tag);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_dialog_matches(const ov_sip_dialog *self,
                           const ov_sip_message *msg) {

    ov_sip_address from = {0};
    ov_sip_address to = {0};
    ov_memory_pointer call_id = {0};

    if (!self || !msg)
        return false;

    // first, as each dialog is asked for each message: the others end here
    if (!ov_sip_message_get_call_id(msg, &call_id) ||
        !ov_sip_pointer_equals(call_id, self->call_id))
        return false;

    if (!ov_sip_message_get_from(msg, &from) ||
        !ov_sip_message_get_to(msg, &to))
        return false;

    if (ov_sip_message_is_response(msg))
        return tag_is(&from, self->local_tag) && tag_is(&to, self->remote_tag);

    return tag_is(&to, self->local_tag) && tag_is(&from, self->remote_tag);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_dialog_update_target(ov_sip_dialog *self,
                                 const ov_sip_message *msg) {

    if (!self || !msg)
        return false;

    char *target = contact_dup(msg);

    if (!target)
        return false;

    free(self->remote_target);
    self->remote_target = target;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_dialog_verify_request(const ov_sip_dialog *self,
                                  const ov_sip_message *request,
                                  uint16_t *code) {

    ov_sip_cseq cseq = {0};
    uint16_t status = 0;

    if (!self || !request || !ov_sip_message_get_cseq(request, &cseq)) {

        status = 400;

    } else if (self->remote_cseq_set &&
               ((ov_sip_message_method_is(request, OV_SIP_METHOD_ACK) ||
                 ov_sip_message_method_is(request, OV_SIP_METHOD_CANCEL))
                    ? (cseq.number < self->remote_cseq)
                    : (cseq.number <= self->remote_cseq))) {

        status = 500;
    }

    if (code)
        *code = status;

    return (0 == status);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_dialog_accept_request(ov_sip_dialog *self,
                                  const ov_sip_message *request) {

    ov_sip_cseq cseq = {0};

    if (!self || !request || !ov_sip_message_get_cseq(request, &cseq))
        return false;

    /* Only ever higher: requests may be accepted in another order than
     * they were received (a re-INVITE is accepted with its 2xx) */

    if (!self->remote_cseq_set || (cseq.number > self->remote_cseq)) {
        self->remote_cseq = cseq.number;
        self->remote_cseq_set = true;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_dialog_check_request(ov_sip_dialog *self,
                                 const ov_sip_message *request,
                                 uint16_t *code) {

    if (!ov_sip_dialog_verify_request(self, request, code))
        return false;

    ov_sip_dialog_accept_request(self, request);

    if (ov_sip_message_method_is(request, OV_SIP_METHOD_INVITE))
        ov_sip_dialog_update_target(self, request);

    return true;
}

/*----------------------------------------------------------------------------*/

/* The URI of an item of the route set, and whether it is a loose router */
static bool route_uri(const char *route, ov_memory_pointer *uri, bool *loose) {

    ov_sip_address address = {0};
    ov_sip_uri parsed = {0};

    if (!ov_sip_address_parse(ov_sip_pointer_from_string(route), &address))
        return false;

    if (!ov_sip_uri_parse(address.uri, &parsed))
        return false;

    *uri = address.uri;
    *loose = (NULL != ov_sip_params_get(&parsed.params, "lr"));

    return true;
}

/*----------------------------------------------------------------------------*/

char *ov_sip_dialog_request_uri(const ov_sip_dialog *self) {

    if (!self || !self->remote_target)
        return NULL;

    ov_memory_pointer uri = {0};
    bool loose = true;

    if ((self->routes > 0) && !route_uri(self->route[0], &uri, &loose))
        return NULL;

    if (loose)
        return strdup(self->remote_target);

    return ov_sip_pointer_dup(uri);
}

/*----------------------------------------------------------------------------*/

char *ov_sip_dialog_next_hop(const ov_sip_dialog *self) {

    if (!self || !self->remote_target)
        return NULL;

    if (0 == self->routes)
        return strdup(self->remote_target);

    ov_memory_pointer uri = {0};
    bool loose = true;

    if (!route_uri(self->route[0], &uri, &loose))
        return NULL;

    return ov_sip_pointer_dup(uri);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_dialog_add_header(ov_sip_dialog *self, ov_sip_message *msg,
                              const char *method, uint32_t *cseq) {

    if (!self || !msg || !method || !cseq)
        return false;

    ov_memory_pointer uri = {0};
    bool loose = true;

    if ((self->routes > 0) && !route_uri(self->route[0], &uri, &loose))
        return false;

    /* A strict router is the Request-URI: the rest of the route set
     * follows, the remote target is the last one (12.2.1.1) */

    for (size_t i = loose ? 0 : 1; i < self->routes; i++) {

        if (!ov_sip_message_add_header(msg, OV_SIP_ROUTE, self->route[i]))
            return false;
    }

    if (!loose && !ov_sip_message_add_header_format(msg, OV_SIP_ROUTE, "<%s>",
                                                    self->remote_target))
        return false;

    uint32_t number = *cseq;

    if (0 == number) {

        /* less than 2**31 (8.1.1.5) */

        if (self->local_cseq >= 0x7fffffff)
            return false;

        self->local_cseq++;
        number = self->local_cseq;
    }

    if (!ov_sip_message_add_header(msg, OV_SIP_FROM, self->local) ||
        !ov_sip_message_add_header(msg, OV_SIP_TO, self->remote) ||
        !ov_sip_message_add_header(msg, OV_SIP_CALL_ID, self->call_id) ||
        !ov_sip_message_add_header_format(msg, OV_SIP_CSEQ, "%u %s", number,
                                          method))
        return false;

    *cseq = number;
    return true;
}

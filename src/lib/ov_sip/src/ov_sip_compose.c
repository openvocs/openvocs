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
        @file           ov_sip_compose.c
        @author         Markus Töpfer

        @date           2026-12-10

        Composing of SIP messages: reason phrases, responses out of
        requests (RFC 3261 8.2.6) and the completion of a message.

        ------------------------------------------------------------------------
*/
#include "../include/ov_sip_header.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

const char *ov_sip_reason_phrase(uint16_t code) {

    switch (code) {

    case 100:
        return "Trying";
    case 180:
        return "Ringing";
    case 181:
        return "Call Is Being Forwarded";
    case 182:
        return "Queued";
    case 183:
        return "Session Progress";

    case 200:
        return "OK";
    case 202:
        return "Accepted";

    case 300:
        return "Multiple Choices";
    case 301:
        return "Moved Permanently";
    case 302:
        return "Moved Temporarily";
    case 305:
        return "Use Proxy";
    case 380:
        return "Alternative Service";

    case 400:
        return "Bad Request";
    case 401:
        return "Unauthorized";
    case 402:
        return "Payment Required";
    case 403:
        return "Forbidden";
    case 404:
        return "Not Found";
    case 405:
        return "Method Not Allowed";
    case 406:
        return "Not Acceptable";
    case 407:
        return "Proxy Authentication Required";
    case 408:
        return "Request Timeout";
    case 410:
        return "Gone";
    case 413:
        return "Request Entity Too Large";
    case 414:
        return "Request-URI Too Long";
    case 415:
        return "Unsupported Media Type";
    case 416:
        return "Unsupported URI Scheme";
    case 420:
        return "Bad Extension";
    case 421:
        return "Extension Required";
    case 423:
        return "Interval Too Brief";
    case 480:
        return "Temporarily Unavailable";
    case 481:
        return "Call/Transaction Does Not Exist";
    case 482:
        return "Loop Detected";
    case 483:
        return "Too Many Hops";
    case 484:
        return "Address Incomplete";
    case 485:
        return "Ambiguous";
    case 486:
        return "Busy Here";
    case 487:
        return "Request Terminated";
    case 488:
        return "Not Acceptable Here";
    case 491:
        return "Request Pending";
    case 493:
        return "Undecipherable";

    case 500:
        return "Server Internal Error";
    case 501:
        return "Not Implemented";
    case 502:
        return "Bad Gateway";
    case 503:
        return "Service Unavailable";
    case 504:
        return "Server Time-out";
    case 505:
        return "Version Not Supported";
    case 513:
        return "Message Too Large";

    case 600:
        return "Busy Everywhere";
    case 603:
        return "Decline";
    case 604:
        return "Does Not Exist Anywhere";
    case 606:
        return "Not Acceptable";

    default:
        break;
    }

    /* The phrase of the class for a code without one of its own */

    switch (code / 100) {

    case 1:
        return "Trying";
    case 2:
        return "OK";
    case 3:
        return "Multiple Choices";
    case 4:
        return "Bad Request";
    case 5:
        return "Server Internal Error";
    case 6:
        return "Busy Everywhere";
    default:
        return "Unknown";
    }
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_add_header_format(ov_sip_message *msg, const char *name,
                                      const char *format, ...) {

    bool result = false;
    char *buffer = NULL;

    va_list args;
    va_list copy;

    va_start(args, format);
    va_copy(copy, args);

    if (!msg || !name || !format)
        goto done;

    int bytes = vsnprintf(NULL, 0, format, args);

    if ((bytes < 0) || ((size_t)bytes > msg->config.header.max_bytes_line))
        goto done;

    buffer = calloc(1, (size_t)bytes + 1);
    if (!buffer)
        goto done;

    if (bytes != vsnprintf(buffer, (size_t)bytes + 1, format, copy))
        goto done;

    result = ov_sip_message_add_header(msg, name, buffer);

done:
    va_end(copy);
    va_end(args);
    free(buffer);
    return result;
}

/*----------------------------------------------------------------------------*/

static bool copy_headers(ov_sip_message *out, const ov_sip_message *in,
                         const char *name) {

    size_t index = 0;
    const ov_sip_header *header = NULL;

    while ((header = ov_sip_message_header_next(in, name, &index))) {

        if (!ov_sip_message_add_header_copy(out, header))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_create_response(const ov_sip_message *request,
                                               uint16_t code,
                                               const char *phrase,
                                               const char *to_tag) {

    ov_sip_message *out = NULL;

    if (!request || ov_sip_message_is_response(request))
        goto error;

    /* Only a request has a method: anything else (e.g. a message which is
     * neither parsed request nor response) is not answered */
    if (!request->request.method.start || (0 == request->request.method.length))
        goto error;

    if ((code < 100) || (code > 699))
        goto error;

    if (!phrase)
        phrase = ov_sip_reason_phrase(code);

    out = ov_sip_create_status(request->config, OV_SIP_VERSION, code, phrase);
    if (!out)
        goto error;

    /* Via: all of them, with their order (8.2.6.2) */

    if (0 == ov_sip_message_header_count(request, OV_SIP_VIA))
        goto error;

    if (!copy_headers(out, request, OV_SIP_VIA) ||
        !copy_headers(out, request, OV_SIP_FROM))
        goto error;

    /* To: with a tag added, if the request has none and this is not
     * the 100, in which it MAY be missing */

    const ov_sip_header *to = ov_sip_message_header(request, OV_SIP_TO);

    ov_sip_address address = {0};

    if (!to || !ov_sip_address_parse(to->value, &address))
        goto error;

    if (to_tag && (0 != to_tag[0]) && (100 != code) &&
        !ov_sip_params_get(&address.params, "tag")) {

        if (!ov_sip_message_add_header_format(out, OV_SIP_TO, "%.*s;tag=%s",
                                              (int)to->value.length,
                                              (const char *)to->value.start,
                                              to_tag))
            goto error;

    } else {

        if (!ov_sip_message_add_header_copy(out, to))
            goto error;
    }

    if (!copy_headers(out, request, OV_SIP_CALL_ID) ||
        !copy_headers(out, request, OV_SIP_CSEQ))
        goto error;

    if ((100 == code) && !copy_headers(out, request, OV_SIP_TIMESTAMP))
        goto error;

    return out;

error:
    ov_sip_message_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_finish(ov_sip_message *msg,
                                      const char *content_type,
                                      ov_memory_pointer body) {

    if (!msg)
        return NULL;

    bool has_body = body.start && (body.length > 0);

    if (has_body) {

        if (!content_type)
            goto error;

        if (!ov_sip_message_add_header(msg, OV_SIP_CONTENT_TYPE, content_type))
            goto error;
    }

    if (!ov_sip_message_add_header_format(msg, OV_SIP_CONTENT_LENGTH, "%zu",
                                          has_body ? body.length : (size_t)0))
        goto error;

    if (!ov_sip_message_close_header(msg))
        goto error;

    if (has_body && !ov_sip_message_add_body(msg, body))
        goto error;

    if (OV_SIP_PARSER_SUCCESS != ov_sip_parse_message(msg, NULL))
        goto error;

    return msg;

error:
    ov_sip_message_free(msg);
    return NULL;
}

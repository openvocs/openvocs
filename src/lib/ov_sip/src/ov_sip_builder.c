/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sip_builder.c
        @author         Markus Töpfer

        @date           2022-03-04

        SIP request/response construction, header/body serialization and ACK/copy helpers.

        ------------------------------------------------------------------------
*/
#include "../include/ov_sip_header.h"
#include "ov_sip_pointer_internal.h"

/* A line end within something which is written to a line of the header would
 * start a new line: content of a peer could add headers or a body. */
static bool has_line_end(const char *string) {

    return string && (NULL != strpbrk(string, "\r\n"));
}

/*----------------------------------------------------------------------------*/

/* Same for the value of a header, which MAY be folded: CRLF followed by space
 * or tab continues the line (RFC 3261 7.3.1). */
static bool is_header_value(const uint8_t *start, size_t length) {

    for (size_t i = 0; i < length; i++) {

        if ('\n' == start[i])
            return false;

        if ('\r' != start[i])
            continue;

        if ((length - i < 3) || ('\n' != start[i + 1]) ||
            ((' ' != start[i + 2]) && ('\t' != start[i + 2])))
            return false;

        i += 2;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool message_set_startline(ov_sip_message *msg, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static bool message_set_startline(ov_sip_message *msg, const char *format,
                                  ...) {

    /* Write the first line of a message, the buffer grows with the line,
     * buffer->length will never be more than what was written. */

    bool result = false;

    va_list args;
    va_list copy;

    va_start(args, format);
    va_copy(copy, args);

    if (!msg || !msg->buffer || !msg->buffer->start || !format)
        goto done;

    int bytes = vsnprintf(NULL, 0, format, args);

    if (bytes < 1)
        goto done;

    if ((size_t)bytes >= msg->buffer->capacity) {

        if (!ov_buffer_extend(msg->buffer,
                              (size_t)bytes + 1 - msg->buffer->capacity))
            goto done;
    }

    memset(msg->buffer->start, 0, msg->buffer->capacity);

    int written = vsnprintf((char *)msg->buffer->start, msg->buffer->capacity,
                            format, copy);

    if ((written != bytes) || ((size_t)written >= msg->buffer->capacity)) {
        msg->buffer->length = 0;
        goto done;
    }

    msg->buffer->length = (size_t)written;
    result = true;

done:
    va_end(copy);
    va_end(args);
    return result;
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_create_status(ov_sip_message_config config,
                                              ov_sip_version version,
                                              uint16_t code,
                                              const char *phrase) {

    ov_sip_message *msg = ov_sip_message_create(config);
    if (!msg)
        goto error;

    if ((NULL == phrase) || has_line_end(phrase))
        goto error;

    if ((code < 100) || (code > 999))
        goto error;

    if (!message_set_startline(msg, "SIP/%i.%i %i %s\r\n", version.major,
                               version.minor, code, phrase))
        goto error;

    return msg;
error:
    ov_sip_message_free(msg);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_create_request(ov_sip_message_config config,
                                               ov_sip_version version,
                                               const char *method,
                                               const char *uri) {

    ov_sip_message *msg = ov_sip_message_create(config);
    if (!msg)
        goto error;

    if (!method || !uri || has_line_end(method) || has_line_end(uri))
        goto error;

    if (strlen(method) > msg->config.header.max_bytes_method_name)
        goto error;

    if (strlen(uri) > PATH_MAX)
        goto error;

    if (!message_set_startline(msg, "%s %s SIP/%i.%i\r\n", method, uri,
                               version.major, version.minor))
        goto error;

    return msg;
error:
    ov_sip_message_free(msg);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Append "name:value\r\n" to a message with a valid start line. name and
 * value are checked by the caller (no line end in name, value a header
 * value). The three ways to add a header differ in nothing else. */
static bool add_header_line(ov_sip_message *msg, const char *name,
                            size_t name_length, const char *value,
                            size_t value_length) {

    if (!msg || !name || !value || (name_length > INT_MAX) ||
        (value_length > INT_MAX))
        goto error;

    if (!msg->buffer || !msg->buffer->start ||
        (msg->buffer->length > msg->buffer->capacity))
        goto error;

    /* Message MUST have some valid startline */

    uint8_t *ptr = NULL;

    /* Checked with local results: the pointers of a start line parsed into
     * msg pointed into the buffer, which is extended (realloc) below, and
     * were read once it was freed (ov_sip_is_request, copy_header). */

    ov_sip_status check_status = {0};
    ov_sip_request check_request = {0};
    ov_sip_version check_version = {0};

    if (OV_SIP_PARSER_SUCCESS != ov_sip_i_parse_status_line(
                                      msg->buffer->start, msg->buffer->length,
                                      &check_status, &check_version, &ptr))
        if (OV_SIP_PARSER_SUCCESS !=
            ov_sip_i_parse_request_line(
                msg->buffer->start, msg->buffer->length, &check_request,
                &check_version, (uint32_t)msg->config.header.max_bytes_method_name,
                &ptr))
            goto error;

    ssize_t open = (ssize_t)(msg->buffer->capacity - msg->buffer->length);
    ssize_t bytes = -1;

    /*  Some headers may have been added previously.
     *
     *  We do NOT recheck the whole buffer for performance,
     *  as it is expected to be done by the user of the function
     *  for final verification of the message, before sending.
     */
    ptr = msg->buffer->start + msg->buffer->length;

    while (true) {

        bytes = snprintf((char *)ptr, (size_t)open, "%.*s:%.*s\r\n",
                         (int)name_length, name, (int)value_length, value);

        if (bytes < 0)
            goto error;

        if (bytes > (ssize_t)msg->config.header.max_bytes_line) {
            memset(ptr, 0, (size_t)open);
            goto error;
        }

        if (bytes < open)
            break;

        open += msg->config.buffer.default_size;

        if (!ov_sip_message_ensure_open_capacity(msg, (size_t)open))
            goto error;

        ptr = msg->buffer->start + msg->buffer->length;
        open = (ssize_t)(msg->buffer->capacity - msg->buffer->length);
    }

    msg->buffer->length += (size_t)bytes;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_add_header(ov_sip_message *msg, const char *key,
                                       const char *val) {

    if (!msg || !key || !val)
        return false;

    size_t length = strlen(val);

    if (has_line_end(key) || !is_header_value((const uint8_t *)val, length))
        return false;

    return add_header_line(msg, key, strlen(key), val, length);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_add_ptr_header(ov_sip_message *msg, const char *key,
                                       const ov_memory_pointer *val) {

    if (!msg || !key || !val || !val->start || (val->length > INT_MAX))
        return false;

    if (has_line_end(key) || !is_header_value(val->start, val->length))
        return false;

    return add_header_line(msg, key, strlen(key), (const char *)val->start,
                           val->length);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_add_header_copy(ov_sip_message *msg, const ov_sip_header *header){

    if (!msg || !header)
        return false;

    if (!header->name.start || (header->name.length > INT_MAX))
        return false;

    if (!header->value.start || (header->value.length > INT_MAX))
        return false;

    if (memchr(header->name.start, '\r', header->name.length) ||
        memchr(header->name.start, '\n', header->name.length))
        return false;

    if (!is_header_value(header->value.start, header->value.length))
        return false;

    return add_header_line(msg, (const char *)header->name.start,
                           header->name.length,
                           (const char *)header->value.start,
                           header->value.length);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_close_header(ov_sip_message *msg) {

    if (!msg || !msg->buffer || !msg->buffer->start ||
        (msg->buffer->length > msg->buffer->capacity))
        goto error;

    uint8_t *ptr = msg->buffer->start + msg->buffer->length;
    ssize_t open = (ssize_t)(msg->buffer->capacity - msg->buffer->length);

    if (open < 3) {

        open += msg->config.buffer.default_size;
        if (!ov_sip_message_ensure_open_capacity(msg, (size_t)open))
            goto error;
        open = (ssize_t)(msg->buffer->capacity - msg->buffer->length);
    }

    ptr = msg->buffer->start + msg->buffer->length;

    ssize_t bytes = snprintf((char *)ptr, open, "\r\n");

    if (bytes != 2)
        goto error;

    msg->buffer->length += (size_t)bytes;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_add_body(ov_sip_message *msg, ov_memory_pointer body) {

    if (!msg || !msg->buffer || !msg->buffer->start ||
        (msg->buffer->length > msg->buffer->capacity))
        goto error;

    if ((NULL == body.start) || (0 == body.length))
        goto error;

    uint8_t *ptr = msg->buffer->start + msg->buffer->length;

    if ((ptr - msg->buffer->start) < 5)
        goto error;

    if (ptr[-1] != '\n')
        goto error;

    if (ptr[-2] != '\r')
        goto error;

    if (ptr[-3] != '\n')
        goto error;

    if (ptr[-4] != '\r')
        goto error;

    if (!ov_sip_message_ensure_open_capacity(msg, body.length))
        goto error;

    ptr = msg->buffer->start + msg->buffer->length;

    if (!memcpy(ptr, body.start, body.length))
        goto error;

    msg->buffer->length += body.length;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_add_body_string(ov_sip_message *msg, const char *body) {

    if (!msg || !body || !msg->buffer || !msg->buffer->start ||
        (msg->buffer->length > msg->buffer->capacity))
        goto error;

    size_t body_len = strlen(body);
    if (0 == body_len)
        goto error;

    uint8_t *ptr = msg->buffer->start + msg->buffer->length;

    if ((ptr - msg->buffer->start) < 5)
        goto error;

    if (ptr[-1] != '\n')
        goto error;

    if (ptr[-2] != '\r')
        goto error;

    if (ptr[-3] != '\n')
        goto error;

    if (ptr[-4] != '\r')
        goto error;

    if (!ov_sip_message_ensure_open_capacity(msg, body_len + 1))
        goto error;

    ptr = msg->buffer->start + msg->buffer->length;
    memcpy(ptr, body, body_len);
    ptr[body_len] = '\0';

    msg->buffer->length += body_len;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* The start line of msg, parsed from its buffer now. msg->request and
 * msg->status point into the buffer as it was when the message was parsed:
 * once a header or body was added the buffer may have been moved
 * (realloc), and they pointed to freed memory. */
static bool current_start_line(const ov_sip_message *msg,
                               ov_sip_status *status,
                               ov_sip_request *request) {

    if (!msg || !msg->buffer || !msg->buffer->start || !status || !request)
        return false;

    *status = (ov_sip_status){0};
    *request = (ov_sip_request){0};

    ov_sip_version version = {0};
    uint8_t *ptr = NULL;

    if (OV_SIP_PARSER_SUCCESS == ov_sip_i_parse_status_line(msg->buffer->start,
                                                   msg->buffer->length, status,
                                                   &version, &ptr))
        return true;

    *status = (ov_sip_status){0};

    return OV_SIP_PARSER_SUCCESS ==
           ov_sip_i_parse_request_line(msg->buffer->start, msg->buffer->length, request,
                              &version,
                              (uint32_t)msg->config.header.max_bytes_method_name, &ptr);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_is_request(const ov_sip_message *msg, const char *method) {

    if (!msg || !method)
        return false;

    /* ov_sip_message_method_is on the start line as it is in the buffer
     * now (the one parsed into msg may point to where the buffer was, or
     * be missing for a message which was built), and only for a request:
     * for a response it would take the method of CSeq */

    ov_sip_message current = *msg;

    if (!current_start_line(msg, &current.status, &current.request))
        return false;

    if (ov_sip_message_is_response(&current))
        return false;

    return ov_sip_message_method_is(&current, method);
}

/*----------------------------------------------------------------------------*/

static __attribute__((unused)) bool ov_sip_message_set_date(ov_sip_message *msg) {

    if (!msg)
        goto error;

    char timestamp[35] = {0};
    if (!ov_imf_write_timestamp(timestamp, 35, NULL))
        goto error;

    if (!ov_sip_message_add_header(msg, "Date", timestamp))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static __attribute__((unused)) bool
ov_sip_message_set_content_length(ov_sip_message *msg, size_t length) {

    char string[25] = {0};
    if (!msg)
        goto error;

    int n = snprintf(string, sizeof(string), "%zu", length);
    if ((n <= 0) || ((size_t)n >= sizeof(string)))
        goto error;

    if (!ov_sip_message_add_header(msg, OV_SIP_CONTENT_LENGTH, string))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_message_add_content_type(ov_sip_message *msg, const char *mime,
                                      const char *charset) {

    if (!msg || !mime)
        return false;

    const char *charset_base = "charset=";
    char *buf = NULL;

    if (charset) {

        /* No array on the stack of a size set from outside: a header
         * line of more than max_bytes_line is refused anyway. */

        size_t len_mime = strlen(mime);
        size_t len_charset = strlen(charset);

        if ((len_mime > msg->config.header.max_bytes_line) ||
            (len_charset > msg->config.header.max_bytes_line))
            goto error;

        size_t size = len_mime + len_charset + strlen(charset_base) + 2;

        buf = calloc(1, size);
        if (!buf)
            goto error;

        int bytes =
            snprintf(buf, size, "%s;%s%s", mime, charset_base, charset);

        if ((bytes < 1) || ((size_t)bytes >= size))
            goto error;

        if (!ov_sip_message_add_header(msg, OV_SIP_CONTENT_TYPE, buf))
            goto error;

    } else {

        if (!ov_sip_message_add_header(msg, OV_SIP_CONTENT_TYPE, mime))
            goto error;
    }

    free(buf);
    return true;
error:
    free(buf);
    return false;
}



static bool header_name_is(const ov_sip_header *header, const char *name) {

    /* The whole name MUST match, header names are case-insensitive */

    if (!header || !header->name.start || !name)
        return false;

    size_t len = strlen(name);

    if (len != header->name.length)
        return false;

    return (0 == strncasecmp(name, (char *)header->name.start, len));
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *sip_request(const char *method, const char *uri) {

    if (!method || !uri || has_line_end(method) || has_line_end(uri))
        return NULL;

    ov_sip_message *msg = ov_sip_message_create((ov_sip_message_config){0});
    if (!msg) return NULL;

    if (!message_set_startline(msg, "%s sip:%s SIP/2.0\r\n", method, uri))
        return ov_sip_message_free(msg);

    return msg;
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_register(const char *uri){

    return sip_request("REGISTER", uri);
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_options(const char *uri){

    return sip_request("OPTIONS", uri);
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_bye(const char *uri){

    return sip_request("BYE", uri);
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_invite(const char *uri){

    return sip_request("INVITE", uri);
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_ack(const char *uri){

    return sip_request("ACK", uri);
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_cancel(const char *uri){

    return sip_request("CANCEL", uri);
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_response(uint64_t code, const char *phrase){

    if (!phrase || (code < 100) || (code > 999) || has_line_end(phrase))
        return NULL;

    ov_sip_message *msg = ov_sip_message_create((ov_sip_message_config){0});
    if (!msg) return NULL;

    if (!message_set_startline(msg, "SIP/2.0 %"PRIu64" %s\r\n", code, phrase))
        return ov_sip_message_free(msg);

    return msg;
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_copy(const ov_sip_message *in){

    ov_sip_message *out = NULL;
    uint8_t *next = NULL;

    if (!in || !in->buffer || !in->buffer->start) return NULL;

    /* A body without Content-Length is the rest of a datagram */
    if (in->body.start && (0 < in->body.length) &&
        !ov_sip_message_header(in, OV_SIP_CONTENT_LENGTH))
        return ov_sip_parse_datagram(in->buffer->start, in->buffer->length,
                                     in->config);

    ov_sip_parse_message_buffer_config(in->buffer->start, in->buffer->length,
                                       in->config, &next, &out);
    
    UNUSED(next);
    return out;
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_copy_header(const ov_sip_message *in){

    ov_sip_message *out = NULL;

    if (!in) goto error;

    ov_sip_status status = {0};
    ov_sip_request request = {0};

    if (!current_start_line(in, &status, &request)) goto error;

    out = ov_sip_message_create((ov_sip_message_config){0});
    if (!out) goto error;

    if (request.method.start && request.uri.start){

        if (!message_set_startline(out, "%.*s %.*s SIP/2.0\r\n",
            (int) request.method.length,
            (char*) request.method.start,
            (int)request.uri.length,
            (char*) request.uri.start)) goto error;

    } else if (status.phrase.start){

        if (!message_set_startline(out, "SIP/2.0 %"PRIu32" %.*s\r\n",
            status.code,
            (int) status.phrase.length,
            (char*) status.phrase.start)) goto error;

    } else {

        goto error;
    }

    const ov_sip_header *header = NULL;
    for (size_t i = 0; i < in->config.header.capacity; i++){

        header = &in->header[i];

        if (!header->name.start)
            continue;

        if (!ov_sip_message_add_header_copy(out, header)) goto error;

    }
    
    return out;
error:
    ov_sip_message_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool process_cseq(const ov_sip_message *msg, uint64_t *cseq){

    /* CSeq = 1*DIGIT LWS Method, read within the value only */

    const ov_sip_header *header = ov_sip_header_get_unique(
        msg->header, msg->config.header.capacity, "CSeq");

    if (!header || !header->value.start) goto error;

    const uint8_t *ptr = header->value.start;
    size_t len = header->value.length;
    size_t i = 0;
    uint64_t cs = 0;

    for (i = 0; i < len; i++){

        if (!isdigit(ptr[i])) break;

        uint64_t digit = ptr[i] - '0';
        if (cs > (UINT64_MAX - digit) / 10) goto error;

        cs = cs * 10 + digit;
    }

    if (0 == i) goto error;
    if (i >= len) goto error;
    if (!ov_sip_i_is_whitespace(ptr[i])) goto error;

    *cseq = cs;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_sip_message *ov_sip_message_ack_from_msg(
    const ov_sip_message *in,
    const char *via){

    ov_sip_message *out = NULL;

    if (!in || !via) goto error;

    if (!in->request.uri.start || (0 == in->request.uri.length)) goto error;

    uint64_t cseq = 0;

    if (!process_cseq(in, &cseq)) goto error;

    out = ov_sip_message_create((ov_sip_message_config){0});
    if (!out) goto error;

    if (!message_set_startline(out, "ACK %.*s SIP/2.0\r\n",
        (int)in->request.uri.length,
        (char*) in->request.uri.start)) goto error;

    const ov_sip_header *header = NULL;
    for (size_t i = 0; i < in->config.header.capacity; i++){

        header = &in->header[i];

        if (!header->name.start)
            continue;

        /* Via and CSeq are set new, in any spelling but as whole name. */

        if (header_name_is(header, "Via") || header_name_is(header, "v"))
            continue;

        if (header_name_is(header, "CSeq"))
            continue;

        /* The ACK is created without the body of the message */

        if (header_name_is(header, OV_SIP_CONTENT_LENGTH) ||
            header_name_is(header, OV_SIP_CONTENT_LENGTH_COMPACT))
            continue;

        if (!ov_sip_message_add_header_copy(out, header)) goto error;

    }

    char string[40] = {0};
    snprintf(string, sizeof(string), "%"PRIu64" ACK", cseq);

    if (!ov_sip_message_add_header(out, "CSeq", string)) goto error;
    if (!ov_sip_message_add_header(out, "Via", via)) goto error;
    if (!ov_sip_message_close_header(out)) goto error;

    if (OV_SIP_PARSER_SUCCESS != ov_sip_parse_message(out, NULL)) goto error;

    return out;
error:
    ov_sip_message_free(out);
    return NULL;
}

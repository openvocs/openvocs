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
        @file           ov_http_builder.c
        @author         Markus Töpfer

        @date           2020-12-10

        HTTP request/status construction and header/body serialization helpers.

        ------------------------------------------------------------------------
*/
#include "ov_http_pointer_internal.h"


static bool http_has_crlf_mem(const uint8_t *p, size_t len) {
    if (!p)
        return false;
    for (size_t i = 0; i < len; i++) {
        if (('\r' == p[i]) || ('\n' == p[i]) || ('\0' == p[i]))
            return true;
    }
    return false;
}

static bool http_has_crlf_str(const char *s) {
    if (!s)
        return false;
    for (const char *p = s; *p; p++) {
        if (('\r' == *p) || ('\n' == *p))
            return true;
    }
    return false;
}

/* RFC 9110 5.5: a field value MUST NOT contain CR, LF or NUL, and other
 * control characters are to be refused as well. The tab is allowed, and so
 * is everything from 0x80 on (obs-text). */
static bool http_is_invalid_value_byte(uint8_t c) {

    return ((c < 0x20) && ('\t' != c)) || (0x7f == c);
}

static bool http_has_invalid_header_value_mem(const uint8_t *p, size_t len) {
    if (!p)
        return false;
    for (size_t i = 0; i < len; i++) {
        if (http_is_invalid_value_byte(p[i]))
            return true;
    }
    return false;
}

static bool http_has_invalid_header_value_str(const char *s) {
    if (!s)
        return false;
    for (const char *p = s; *p; p++) {
        if (http_is_invalid_value_byte((uint8_t)*p))
            return true;
    }
    return false;
}

/* RFC 9110 5.1: a field name is a token, as the parser takes it (see
 * ov_http_header.c). Only CR, LF, NUL, ':', space and tab were refused: a
 * message was built which the own parser (and each other one) refuses, with
 * '(' or a control byte or DEL within a name. */
static bool http_has_invalid_header_name_mem(const uint8_t *p, size_t len) {
    return !ov_http_i_is_token_string(p, len);
}

static bool http_has_invalid_header_name_str(const char *s) {
    if (!s)
        return true;
    return !ov_http_i_is_token_string((const uint8_t *)s, strlen(s));
}

static bool http_version_valid(ov_http_version version) {
    return (version.major <= 9) && (version.minor <= 9);
}

ov_http_message *ov_http_create_status(ov_http_message_config config,
                                       ov_http_version version,
                                       ov_http_status status) {

    ov_http_message *msg = ov_http_message_create(config);
    if (!msg)
        goto error;

    if (!http_version_valid(version))
        goto error;

    if (NULL == status.phrase.start)
        goto error;

    if (0 == status.phrase.length)
        goto error;

    if ((status.code < 100) || (status.code > 999))
        goto error;

    if ((status.phrase.length > INT_MAX) ||
        http_has_crlf_mem(status.phrase.start, status.phrase.length))
        goto error;

    memset(msg->buffer->start, 0, msg->buffer->capacity);

    ssize_t bytes =
        snprintf((char *)msg->buffer->start, msg->buffer->capacity,
                 "HTTP/%i.%i %i %.*s\r\n", version.major, version.minor,
                 status.code, (int)status.phrase.length, status.phrase.start);

    if ((bytes < 0) || ((size_t)bytes >= msg->buffer->capacity))
        goto error;

    msg->buffer->length = (size_t)bytes;
    return msg;
error:
    ov_http_message_free(msg);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_http_message *ov_http_create_status_string(ov_http_message_config config,
                                              ov_http_version version,
                                              uint16_t code,
                                              const char *phrase) {

    ov_http_message *msg = ov_http_message_create(config);
    if (!msg)
        goto error;

    if (!http_version_valid(version))
        goto error;

    if (NULL == phrase)
        goto error;

    if ((code < 100) || (code > 999))
        goto error;

    if (http_has_crlf_str(phrase))
        goto error;

    memset(msg->buffer->start, 0, msg->buffer->capacity);

    ssize_t bytes = snprintf((char *)msg->buffer->start, msg->buffer->capacity,
                             "HTTP/%i.%i %i %s\r\n", version.major,
                             version.minor, code, phrase);

    if ((bytes < 0) || ((size_t)bytes >= msg->buffer->capacity))
        goto error;

    msg->buffer->length = (size_t)bytes;
    return msg;
error:
    ov_http_message_free(msg);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_http_message *ov_http_create_request(ov_http_message_config config,
                                        ov_http_version version,
                                        ov_http_request request) {

    ov_http_message *msg = ov_http_message_create(config);
    if (!msg)
        goto error;

    if (!http_version_valid(version))
        goto error;

    if (NULL == request.method.start)
        goto error;

    if (NULL == request.uri.start)
        goto error;

    if (0 == request.method.length)
        goto error;

    if (0 == request.uri.length)
        goto error;

    if (request.method.length > msg->config.header.max_bytes_method_name)
        goto error;

    if (request.uri.length > OV_HTTP_MAX_URI_BYTES)
        goto error;

    if (http_has_crlf_mem(request.method.start, request.method.length) ||
        http_has_crlf_mem(request.uri.start, request.uri.length))
        goto error;

    for (size_t i = 0; i < request.method.length; i++) {
        uint8_t c = request.method.start[i];
        if ((c <= 0x20) || (c >= 0x7f))
            goto error;
    }
    for (size_t i = 0; i < request.uri.length; i++) {
        uint8_t c = request.uri.start[i];
        if ((c <= 0x20) || (c >= 0x7f))
            goto error;
    }

    memset(msg->buffer->start, 0, msg->buffer->capacity);

    ssize_t bytes =
        snprintf((char *)msg->buffer->start, msg->buffer->capacity,
                 "%.*s %.*s HTTP/%i.%i\r\n", (int)request.method.length,
                 request.method.start, (int)request.uri.length,
                 request.uri.start, version.major, version.minor);

    if ((bytes < 0) || ((size_t)bytes >= msg->buffer->capacity))
        goto error;

    msg->buffer->length = (size_t)bytes;
    return msg;
error:
    ov_http_message_free(msg);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_http_message *ov_http_create_request_string(ov_http_message_config config,
                                               ov_http_version version,
                                               const char *method,
                                               const char *uri) {

    ov_http_message *msg = ov_http_message_create(config);
    if (!msg)
        goto error;

    if (!http_version_valid(version))
        goto error;

    if (!method || !method[0] || !uri || !uri[0])
        goto error;

    size_t method_len = strlen(method);
    size_t uri_len = strlen(uri);

    if (method_len > msg->config.header.max_bytes_method_name)
        goto error;

    if (uri_len > OV_HTTP_MAX_URI_BYTES)
        goto error;

    if (http_has_crlf_str(method) || http_has_crlf_str(uri))
        goto error;

    for (size_t i = 0; i < method_len; i++) {
        uint8_t c = (uint8_t)method[i];
        if ((c <= 0x20) || (c >= 0x7f))
            goto error;
    }
    for (size_t i = 0; i < uri_len; i++) {
        uint8_t c = (uint8_t)uri[i];
        if ((c <= 0x20) || (c >= 0x7f))
            goto error;
    }

    memset(msg->buffer->start, 0, msg->buffer->capacity);

    ssize_t bytes = snprintf((char *)msg->buffer->start, msg->buffer->capacity,
                             "%s %s HTTP/%i.%i\r\n", method, uri, version.major,
                             version.minor);

    if ((bytes < 0) || ((size_t)bytes >= msg->buffer->capacity))
        goto error;

    msg->buffer->length = (size_t)bytes;
    return msg;
error:
    ov_http_message_free(msg);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_http_message_add_header(ov_http_message *msg, ov_http_header header) {

    if (!msg || !msg->buffer || !msg->buffer->start ||
        (msg->buffer->length > msg->buffer->capacity))
        goto error;

    uint8_t *ptr = NULL;

    if ((NULL == header.name.start) || (0 == header.name.length) ||
        (NULL == header.value.start) || (0 == header.value.length))
        goto error;

    if ((header.name.length > INT_MAX) || (header.value.length > INT_MAX) ||
        http_has_invalid_header_name_mem(header.name.start,
                                         header.name.length) ||
        http_has_invalid_header_value_mem(header.value.start,
                                          header.value.length))
        goto error;

    /* Message MUST have some valid startline */

    /* Checked with local results: the pointers of a start line parsed into
     * msg pointed into the buffer, which is extended (realloc) below, and
     * were read once it was freed (ov_http_is_request). */

    ov_http_status check_status = {0};
    ov_http_request check_request = {0};
    ov_http_version check_version = {0};

    if (OV_HTTP_PARSER_SUCCESS != ov_http_pointer_parse_status_line(
                                      msg->buffer->start, msg->buffer->length,
                                      &check_status, &check_version, &ptr))
        if (OV_HTTP_PARSER_SUCCESS !=
            ov_http_pointer_parse_request_line(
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

        bytes = snprintf((char *)ptr, open, "%.*s:%.*s\r\n",
                         (int)header.name.length, header.name.start,
                         (int)header.value.length, header.value.start);

        if (bytes < 0)
            goto error;

        if (bytes > (ssize_t)msg->config.header.max_bytes_line) {
            memset(ptr, 0, open);
            goto error;
        }

        if (bytes < open)
            break;

        size_t step = msg->config.buffer.default_size;
        if (0 == step)
            step = IMPL_DEFAULT_BUFFER_SIZE;
        open += (ssize_t)step;

        if (!ov_http_message_ensure_open_capacity(msg, (size_t)open))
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

bool ov_http_message_add_header_string(ov_http_message *msg, const char *key,
                                       const char *val) {

    if (!msg || !key || !val || !msg->buffer || !msg->buffer->start ||
        (msg->buffer->length > msg->buffer->capacity))
        goto error;

    if (http_has_invalid_header_name_str(key) ||
        http_has_invalid_header_value_str(val))
        goto error;

    /* Message MUST have some valid startline */

    uint8_t *ptr = NULL;

    /* Checked with local results: the pointers of a start line parsed into
     * msg pointed into the buffer, which is extended (realloc) below, and
     * were read once it was freed (ov_http_is_request). */

    ov_http_status check_status = {0};
    ov_http_request check_request = {0};
    ov_http_version check_version = {0};

    if (OV_HTTP_PARSER_SUCCESS != ov_http_pointer_parse_status_line(
                                      msg->buffer->start, msg->buffer->length,
                                      &check_status, &check_version, &ptr))
        if (OV_HTTP_PARSER_SUCCESS !=
            ov_http_pointer_parse_request_line(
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

        bytes = snprintf((char *)ptr, open, "%s:%s\r\n", key, val);

        if (bytes < 0)
            goto error;

        if (bytes > (ssize_t)msg->config.header.max_bytes_line) {
            memset(ptr, 0, open);
            goto error;
        }

        if (bytes < open)
            break;

        size_t step = msg->config.buffer.default_size;
        if (0 == step)
            step = IMPL_DEFAULT_BUFFER_SIZE;
        open += (ssize_t)step;

        if (!ov_http_message_ensure_open_capacity(msg, (size_t)open))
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

bool ov_http_message_close_header(ov_http_message *msg) {

    if (!msg || !msg->buffer || !msg->buffer->start ||
        (msg->buffer->length > msg->buffer->capacity))
        goto error;

    uint8_t *ptr = msg->buffer->start + msg->buffer->length;
    ssize_t open = (ssize_t)(msg->buffer->capacity - msg->buffer->length);

    if (open < 3) {

        open += msg->config.buffer.default_size;
        if (!ov_http_message_ensure_open_capacity(msg, (size_t)open))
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

bool ov_http_message_add_body(ov_http_message *msg, ov_memory_pointer body) {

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

    if (!ov_http_message_ensure_open_capacity(msg, body.length))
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

bool ov_http_message_add_body_string(ov_http_message *msg, const char *body) {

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

    size_t open = msg->buffer->capacity - msg->buffer->length;
    size_t need = body_len + 1;
    if (need > open) {
        size_t step = msg->config.buffer.default_size
                          ? msg->config.buffer.default_size
                          : 1;
        size_t missing = need - open;
        size_t chunks = (missing + step - 1) / step;
        if (!ov_http_message_ensure_open_capacity(msg, open + chunks * step))
            goto error;
    }

    ptr = msg->buffer->start + msg->buffer->length;
    memcpy(ptr, body, body_len);
    ptr[body_len] = '\0';

    msg->buffer->length += body_len;
    return true;
error:
    return false;
}



/* The start line of msg, parsed from its buffer now. msg->request and
 * msg->status point into the buffer as it was when the message was parsed:
 * once a header or body was added the buffer may have been moved
 * (realloc), and they pointed to freed memory. */
static bool current_start_line(const ov_http_message *msg,
                               ov_http_status *status,
                               ov_http_request *request) {

    if (!msg || !msg->buffer || !msg->buffer->start || !status || !request)
        return false;

    *status = (ov_http_status){0};
    *request = (ov_http_request){0};

    ov_http_version version = {0};
    uint8_t *ptr = NULL;

    if (OV_HTTP_PARSER_SUCCESS ==
        ov_http_pointer_parse_status_line(msg->buffer->start,
                                          msg->buffer->length, status,
                                          &version, &ptr))
        return true;

    *status = (ov_http_status){0};

    return OV_HTTP_PARSER_SUCCESS ==
           ov_http_pointer_parse_request_line(
               msg->buffer->start, msg->buffer->length, request, &version,
               (uint32_t)msg->config.header.max_bytes_method_name, &ptr);
}

/*----------------------------------------------------------------------------*/

bool ov_http_is_request(const ov_http_message *msg, const char *method) {

    if (!msg || !method)
        goto error;

    ov_http_status status = {0};
    ov_http_request request = {0};

    if (!current_start_line(msg, &status, &request))
        goto error;

    /* response ? */
    if (status.code != 0)
        goto error;

    if (NULL == request.method.start)
        goto error;

    /* The whole method MUST match, not some prefix of it */
    if (strlen(method) != request.method.length)
        goto error;

    // case-sensitive: "get" is no GET (RFC 9110 9.1)
    if (0 != memcmp(method, request.method.start, request.method.length))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_http_message *ov_http_status_not_found(const ov_http_message *src) {

    size_t size = 1000;
    char buffer[size];
    memset(buffer, 0, size);

    ov_http_message *out = NULL;
    if (!src)
        goto error;

    out = ov_http_create_status_string(src->config, src->version, 404,
                                       OV_HTTP_NOT_FOUND);

    if (!ov_http_message_set_date(out))
        goto error;

    int written = snprintf(buffer, size,
                           "<!doctype html>"
                           "<html lang=\"en\">"
                           "<head>"
                           "<meta charset=\"utf-8\">"
                           "<title>File not found</title>"
                           "</head>"
                           "<body>"
                           "File not found."
                           "</body>");
    if ((written < 0) || ((size_t)written >= size))
        goto error;

    if (!ov_http_message_set_content_length(out, (size_t)written))
        goto error;

    if (!ov_http_message_add_header_string(out, OV_HTTP_KEY_CONTENT_TYPE,
                                           "text/html; charset=utf-8"))
        goto error;

    if (!ov_http_message_close_header(out))
        goto error;

    if (!ov_http_message_add_body_string(out, buffer))
        goto error;

    return out;
error:
    ov_http_message_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_http_message *ov_http_status_forbidden(const ov_http_message *src) {

    ov_http_message *out = NULL;
    if (!src)
        goto error;

    out = ov_http_create_status_string(src->config, src->version, 403,
                                       OV_HTTP_FORBIDDEN);

    if (!ov_http_message_set_date(out))
        goto error;

    if (!ov_http_message_add_header_string(out, OV_HTTP_KEY_CONTENT_LENGTH,
                                           "0"))
        goto error;

    if (!ov_http_message_close_header(out))
        goto error;

    return out;
error:
    ov_http_message_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_http_message_set_date(ov_http_message *msg) {

    if (!msg)
        goto error;

    char timestamp[35] = {0};
    if (!ov_imf_write_timestamp(timestamp, 35, NULL))
        goto error;

    if (!ov_http_message_add_header_string(msg, OV_HTTP_KEY_DATE, timestamp))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_http_message_set_content_length(ov_http_message *msg, size_t length) {

    char string[25] = {0};
    if (!msg)
        goto error;

    int n = snprintf(string, sizeof(string), "%zu", length);
    if ((n <= 0) || ((size_t)n >= sizeof(string)))
        goto error;

    if (!ov_http_message_add_header_string(msg, OV_HTTP_KEY_CONTENT_LENGTH,
                                           string))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_http_message_set_content_range(ov_http_message *msg, size_t length,
                                       size_t from, size_t to) {

    char string[255] = {0};
    if (!msg)
        goto error;

    int n = snprintf(string, sizeof(string), "bytes %zu-%zu/%zu", from, to,
                     length);
    if ((n <= 0) || ((size_t)n >= sizeof(string)))
        goto error;

    if (!ov_http_message_add_header_string(msg, OV_HTTP_KEY_CONTENT_RANGE,
                                           string))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_http_message_add_content_type(ov_http_message *msg, const char *mime,
                                      const char *charset) {

    if (!msg || !mime)
        return false;

    const char *charset_base = "charset=";

    if (charset) {

        size_t size = strlen(mime) + strlen(charset) + strlen(charset_base) + 2;
        if (size > msg->config.header.max_bytes_line)
            return false;

        char *buf = calloc(size, 1);
        if (!buf)
            return false;

        int n = snprintf(buf, size, "%s;%s%s", mime, charset_base, charset);
        bool ok = (n > 0) && ((size_t)n < size) &&
                  ov_http_message_add_header_string(
                      msg, OV_HTTP_KEY_CONTENT_TYPE, buf);
        free(buf);
        return ok;
    }

    return ov_http_message_add_header_string(msg, OV_HTTP_KEY_CONTENT_TYPE,
                                             mime);
}


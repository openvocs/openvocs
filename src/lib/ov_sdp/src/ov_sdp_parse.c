/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sdp_parse.c
        @author         Markus Töpfer

        @ingroup        ov_sdp

        @brief          SDP buffer-masked parser.

        ------------------------------------------------------------------------
*/
#include "ov_sdp_internal.h"

static bool masked_session_connection(ov_sdp_connection *connection,
                                      char *line_start, size_t line_length) {

    /*
     *      connection-field =  'c' "="
     *          nettype SP addrtype SP unicast-address CRLF
     *
     */

    if (!connection || !line_start || line_length < 7)
        goto error;

    char *ptr = line_start;
    char *space = NULL;

    if (line_start[line_length - 2] != '\r')
        goto error;
    if (line_start[line_length - 1] != '\n')
        goto error;

    line_start[line_length - 2] = 0;
    line_start[line_length - 1] = 0;

    space = memchr(ptr, 0x20, line_length);
    if (!space)
        goto error;
    if (!ov_sdp_is_token(ptr, (size_t)(space - ptr)))
        goto error;

    connection->nettype = ptr;

    ptr = space + 1;
    *space = 0;

    space = memchr(ptr, 0x20, line_length - ((size_t)(ptr - line_start)));
    if (!space)
        goto error;
    if (!ov_sdp_is_token(ptr, (size_t)(space - ptr)))
        goto error;

    connection->addrtype = ptr;

    ptr = space + 1;
    *space = 0;

    /*
     *      address end already set above,
     *      the string at ptr MUST be a valid address.
     */
    connection->address = ptr;

    if (!ov_sdp_is_address(connection->address, strlen(connection->address)))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool mask_origin(DefaultSession *session, char *line_start,
                        size_t line_length) {

    /*
     *      origin-field =  %x6f "="
     *                      name SP sess-id SP sess-version SP
     *                      nettype SP addrtype SP unicast-address CRLF
     *
     *
     *      "o=u 1 2 n a x\r\n"
     */

    if (!session || !line_start || line_length < 11)
        goto error;

    char *ptr = NULL;
    char *space = NULL;
    uint64_t nbr = 0;

    if (line_start[0] != 'o')
        goto error;
    if (line_start[1] != '=')
        goto error;

    ptr = line_start + 2;

    space = memchr(ptr, 0x20, line_length - ((size_t)(ptr - line_start)));
    if (!space)
        goto error;

    /*
     *      MASK the name string within the original buffer
     */
    session->public.origin.name = ptr;
    *space = 0;

    /* The name was not checked: a name which is no UTF-8 was parsed to a
     * session which ov_sdp_validate and ov_sdp_stringify refuse (found by
     * fuzz_sdp). */

    if (!ov_sdp_is_username(ptr, (size_t)(space - ptr)))
        goto error;

    ptr = space + 1;
    space = memchr(ptr, 0x20, line_length - ((size_t)(ptr - line_start)));
    if (!space)
        goto error;
    *space = 0;

    /*
     *      Parse the id number
     */

    if (!ov_sdp_parse_number(ptr, (size_t)(space - ptr), &nbr))
        goto error;

    session->public.origin.id = nbr;

    ptr = space + 1;
    space = memchr(ptr, 0x20, line_length - ((size_t)(ptr - line_start)));
    if (!space)
        goto error;
    *space = 0;

    /*
     *      Parse the version number
     */

    if (!ov_sdp_parse_number(ptr, (size_t)(space - ptr), &nbr))
        goto error;

    session->public.origin.version = nbr;

    ptr = space + 1;

    if (!masked_session_connection(&session->public.origin.connection, ptr,
                                   line_length - ((size_t)(ptr - line_start))))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool sdp_node_append(void **head, void **tail, void *item) {

    if (!head || !tail || !item)
        return false;

    ov_node *n = (ov_node *)item;
    n->next = NULL;

    if (!*head || !*tail) {
        n->prev = NULL;
        *head = item;
    } else {
        ov_node *t = (ov_node *)(*tail);
        t->next = n;
        n->prev = t;
    }

    *tail = item;
    return true;
}

static ov_sdp_list *append_list_node(ov_sdp_list **head, ov_sdp_list **tail) {

    ov_sdp_list *list = NULL;

    if (!head || !tail)
        goto error;

    list = ov_sdp_list_create();
    if (!list)
        goto error;

    if (!sdp_node_append((void **)head, (void **)tail, list))
        goto error;

    return list;

error:
    return ov_sdp_list_free(list);
}

/*----------------------------------------------------------------------------*/

static bool create_masked_list(ov_sdp_list **head, char *start, size_t length,
                               char **next, char intro,
                               bool (*match)(const char *, uint64_t)) {
    // input MAY end after any line, never read beyond it
    const char *end = start ? start + length : NULL;


    ov_sdp_list *list = NULL;

    if (!head || !start || length < 5 || !next || !match)
        goto error;

    if (start[0] != intro)
        goto error;
    if (start[1] != '=')
        goto error;

    char *ptr = start;
    char *val = NULL;
    size_t len = 0;
    ov_sdp_list *tail = NULL;
    size_t count = 0;

    while ((ptr < end) && (*ptr == intro)) {

        if (++count > OV_SDP_MAX_LIST_ITEMS)
            goto error;

        val = NULL;
        len = 0;
        list = NULL;

        if (!ov_sdp_parse_content_line(ptr, length - ((size_t)(ptr - start)), &val, &len, &ptr,
                                intro, match))
            goto error;

        if (!val || len < 1)
            goto error;

        list = append_list_node(head, &tail);
        if (!list)
            goto error;

        list->value = val;

        /*
         *      resuse of the val pointer,
         *      to mark the end of the content string
         */

        /* The line ends with \r\n and the value with the \r: the \n
         * was set to 0, each value but the last one (which the caller
         * terminates) kept its \r. */

        val[len] = 0;
        val[len + 1] = 0;
    }

    *next = ptr;

    return true;
error:
    if (head)
        *head = ov_sdp_list_free(*head);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool create_masked_connection(ov_sdp_connection **head,
                                     ov_sdp_connection **tail,
                                     char *line_start, size_t line_length,
                                     bool intro) {

    ov_sdp_connection *connection = NULL;

    /*
     *      connection-field =  'c' "="
     *          nettype SP addrtype SP unicast-address CRLF
     *
     */

    if (!head || !line_start || line_length < 7)
        goto error;

    char *ptr = line_start;
    char *space = NULL;

    if (intro) {

        if (line_start[0] != 'c')
            goto error;
        if (line_start[1] != '=')
            goto error;
        ptr += 2;
    }

    if (line_start[line_length - 2] != '\r')
        goto error;
    if (line_start[line_length - 1] != '\n')
        goto error;

    line_start[line_length - 2] = 0;
    line_start[line_length - 1] = 0;

    /* The length of what is left of the line: the length of the line was
     * used behind its "c=", a last line without a space was read 2 bytes
     * behind the buffer (found by fuzz_sdp). */
    space = memchr(ptr, 0x20, line_length - ((size_t)(ptr - line_start)));
    if (!space)
        goto error;
    if (!ov_sdp_is_token(ptr, (size_t)(space - ptr)))
        goto error;

    connection = ov_sdp_connection_create();
    if (!connection)
        goto error;

    connection->nettype = ptr;

    ptr = space + 1;
    *space = 0;

    space = memchr(ptr, 0x20, line_length - ((size_t)(ptr - line_start)));
    if (!space)
        goto error;
    if (!ov_sdp_is_token(ptr, (size_t)(space - ptr)))
        goto error;

    connection->addrtype = ptr;

    ptr = space + 1;
    *space = 0;

    /*
     *      address end already set above,
     *      the string at ptr MUST be a valid address.
     */
    connection->address = ptr;

    if (!ov_sdp_is_address(connection->address, strlen(connection->address)))
        goto error;

    if (tail) {
        if (!sdp_node_append((void **)head, (void **)tail, connection))
            goto error;
    } else if (!ov_node_push((void **)head, connection)) {
        goto error;
    }

    return true;
error:
    connection = ov_sdp_connection_free(connection);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool create_bandwith_dict(ov_dict **head, char *start, size_t length,
                                 char **next) {
    // input MAY end after any line, never read beyond it
    const char *end = start ? start + length : NULL;


    ov_dict *dict = NULL;
    char *key = NULL;

    if (!head || !start || length < 5 || !next)
        goto error;

    char intro = 'b';

    if (start[0] != intro)
        goto error;
    if (start[1] != '=')
        goto error;

    char *ptr = start;
    char *val = NULL;
    char *col = NULL;
    size_t len = 0;
    uint64_t nbr = 0;
    intptr_t value = 0;

    dict = ov_sdp_bandwidth_create();
    if (!dict)
        goto error;

    *head = dict;
    size_t count = 0;

    while ((ptr < end) && (*ptr == intro)) {

        if (++count > OV_SDP_MAX_LIST_ITEMS)
            goto error;

        val = NULL;
        len = 0;
        col = NULL;

        if (!ov_sdp_parse_content_line(ptr, length - ((size_t)(ptr - start)), &val, &len, &ptr,
                                intro, ov_sdp_is_bandwidth))
            goto error;

        col = memchr(val, ':', len);
        if (!col)
            goto error;
        *col = 0;

        key = strdup(val);
        if (!key)
            goto error;

        len = len - ((size_t)(col + 1 - val));
        val = col + 1;
        col = col + len + 1;
        *col = 0;

        if (!ov_sdp_parse_number(val, len, &nbr))
            goto error;

        if (nbr > (uint64_t)INTPTR_MAX)
            goto error;

        value = (intptr_t)nbr;

        /* A second b= of a type would replace the first one unseen */
        if (ov_dict_is_set(dict, key))
            goto error;

        if (!ov_dict_set(dict, key, (void *)value, NULL))
            goto error;

        key = NULL;
    }

    *next = ptr;
    return true;
error:
    if (key)
        free(key);

    ov_sdp_bandwidth_free(dict);
    if (head)
        *head = NULL;
    return false;
}

/*----------------------------------------------------------------------------*/

static bool create_masked_time(ov_sdp_time **head, char *line, size_t length,
                               char **next) {

    /*
     *  "t=0 0\r\n
     *
     *  time-fields =  1*( %x74 "=" start-time SP stop-time
     *          *(CRLF repeat-fields) CRLF)
     *           [zone-adjustments CRLF]
     */

    ov_sdp_time *data = NULL;
    ov_sdp_list *list = NULL;

    if (!head || !line || length < 7 || !next)
        goto error;

    char *space = NULL;
    char *out = (char *)line;
    char *ptr = NULL;
    char *last = NULL;
    uint64_t nbr = 0;

    // input MAY end right after the time fields
    const char *end = line + length;

    if (out[0] != 't')
        goto error;

    ov_sdp_time *time_tail = NULL;
    size_t time_count = 0;

    while ((out < end) && (out[0] == 't')) {

        if (++time_count > OV_SDP_MAX_LIST_ITEMS)
            goto error;

        /* Terminate the previous line (validated, ends with CRLF) of a
         * further t= block. Otherwise the last r= or z= value of the
         * previous block ran on into this line. */
        if (out > line) {
            out[-1] = 0;
            out[-2] = 0;
        }

        data = ov_sdp_time_create();

        if (!sdp_node_append((void **)head, (void **)&time_tail, data)) {
            data = ov_sdp_time_free(data);
            goto error;
        }

        ptr = out;
        if (!ov_sdp_validate_line(ptr, length - ((size_t)(ptr - line)), &out))
            goto error;

        ptr += 2;
        out[-1] = 0;
        out[-2] = 0;

        space = memchr(ptr, 0x20, ((size_t)(out - ptr)));
        if (!space)
            goto error;

        // a time as in ov_sdp_validate: 0 or at least 10 digits
        if (!ov_sdp_is_time(ptr, ((size_t)(space - ptr))))
            goto error;

        if (!ov_sdp_parse_number(ptr, (size_t)(space - ptr), &nbr))
            goto error;

        data->start = nbr;

        ptr = space + 1;

        if (!ov_sdp_is_time(ptr, ((size_t)(out - 2 - ptr))))
            goto error;

        if (!ov_sdp_parse_number(ptr, ((size_t)(out - 2 - ptr)), &nbr))
            goto error;

        data->stop = nbr;

        ov_sdp_list *repeat_tail = NULL;
        size_t repeat_count = 0;

        while ((out < end) && (out[0] == 'r')) {

            if (++repeat_count > OV_SDP_MAX_LIST_ITEMS)
                goto error;

            /*
             *  "r=repeat-interval SP typed-time 1*(SP
             * typed-time)\r\n"
             *
             *  All array elements in separate lines:
             *
             *  EXAMPLES:
             *      (1) "r=1 1d 1\r\n"
             *      (2) "r=12345678 1d 1h 1m 1s\r\n"
             */

            ptr = out;

            out[-1] = 0;
            out[-2] = 0;

            if (!ov_sdp_validate_line(ptr, length - ((size_t)(ptr - line)), &out))
                goto error;

            // end of this r= line (CRLF), known after ov_sdp_validate_line only
            last = out - 2;

            ptr += 2;

            space = memchr(ptr, 0x20, ((size_t)(last - ptr)));
            if (!space)
                goto error;

            if (!ov_sdp_is_typed_time(ptr, ((size_t)(space - ptr)), false))
                goto error;

            list = append_list_node(&data->repeat, &repeat_tail);
            if (!list)
                goto error;

            list->key = ptr;
            *space = 0;

            ptr = space + 1;

            space = memchr(ptr, 0x20, ((size_t)(last - ptr)));
            if (!space)
                goto error;

            /* value is "<active duration> <offsets>", as written by
             * write_time_entries; it used to start after the duration,
             * which was lost */
            list->value = ptr;

            while (space) {

                if (!ov_sdp_is_typed_time(ptr, ((size_t)(space - ptr)), false))
                    goto error;

                ptr = space + 1;
                space = memchr(ptr, 0x20, ((size_t)(out - ptr)));
            }

            if (!ov_sdp_is_typed_time(ptr, (size_t)((out - ptr) - 2), false))
                goto error;
        }

        if ((out < end) && (out[0] == 'z')) {

            /*
             *  zone-adjustments = %x7a "="
             *      time SP ["-"] typed-time
             * *(SP time SP ["-"] typed-time)
             *
             *  All array elements in one line:
             *
             *  EXAMPLES:
             *      (1) "z=1 -1d\r\n"
             *      (2) "z=1 1d 2 2d 3 3\r\n"
             */

            ptr = out + 2;

            out[-1] = 0;
            out[-2] = 0;

            if (!ov_sdp_validate_line(out, length - ((size_t)(out - line)), &out))
                goto error;

            ov_sdp_list *zone_tail = NULL;
            size_t zone_count = 0;

            do {
                if (++zone_count > OV_SDP_MAX_LIST_ITEMS)
                    goto error;

                space = memchr(ptr, 0x20, ((size_t)(out - ptr)));
                if (!space)
                    goto error;

                if (!ov_sdp_is_adjustment_time(ptr, ((size_t)(space - ptr))))
                    goto error;

                list = append_list_node(&data->zone, &zone_tail);
                if (!list)
                    goto error;

                list->key = ptr;
                *space = 0;

                ptr = space + 1;
                space = memchr(ptr, 0x20, ((size_t)(out - ptr)));
                list->value = ptr;

                if (!space) {

                    if (!ov_sdp_is_typed_time(ptr, (size_t)((out - ptr) - 2), true))
                        goto error;

                } else {

                    if (!ov_sdp_is_typed_time(ptr, ((size_t)(space - ptr)), true))
                        goto error;

                    // terminate the offset, it used to run into the next pair
                    *space = 0;
                    ptr = space + 1;
                }

            } while (space);

            /* z= ends the time fields, it follows the last t= block only
             * (RFC 8866 5: time-fields = 1*(t= *r=) [z=]) */
            break;
        }
    }

    *next = out;

    return true;
error:
    if (head)
        *head = ov_sdp_time_free(*head);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool create_masked_attributes_bounded(ov_sdp_list **head, char *start,
                                             size_t length, char **next,
                                             size_t *total_attrs) {
    // input MAY end after any line, never read beyond it
    const char *end = start ? start + length : NULL;


    ov_sdp_list *list = NULL;

    /*
     *  EXAMPLES:
     *      (1) "a=attribute\r\n"
     *      (2) "a=attribute\r\na=attribute\r\na=attribute\r\n"
     *
     * SPECIFICATION:
     *
     *  attribute-fields =    *(%x61 "=" attribute CRLF)
     *
     *  ; sub-rules of 'a='
     *  attribute =           (att-field ":" att-value) / att-field
     *
     *  att-field =           token
     *
     *  att-value =           byte-string
     */

    if (!head || !start || length < 5 || !next)
        goto error;

    char intro = 'a';

    if (start[0] != intro)
        goto error;
    if (start[1] != '=')
        goto error;

    char *out = (char *)start;
    char *ptr = NULL;
    char *col = NULL;

    if (out[0] != 'a')
        goto error;

    ov_sdp_list *attr_tail = NULL;
    size_t count = 0;

    while ((out < end) && (*out == intro)) {

        if (++count > OV_SDP_MAX_ATTRIBUTES)
            goto error;
        if (total_attrs && (++(*total_attrs) > OV_SDP_MAX_TOTAL_ATTRIBUTES))
            goto error;

        ptr = out + 2;
        if (!ov_sdp_validate_line(out, length - ((size_t)(out - start)), &out))
            goto error;

        out[-1] = 0;
        out[-2] = 0;

        col = memchr(ptr, ':', (size_t)(out - ptr));

        list = append_list_node(head, &attr_tail);
        if (!list)
            goto error;
        list->key = ptr;

        if (col) {

            *col = 0;

            if (!ov_sdp_is_token(ptr, ((size_t)(col - ptr))))
                goto error;

            ptr = col + 1;
            if (!ov_sdp_is_byte_string(ptr, (size_t)((out - ptr) - 2)))
                goto error;

            list->value = ptr;

        } else {

            if (!ov_sdp_is_token(ptr, (size_t)((out - ptr) - 2)))
                goto error;
        }
    }

    *next = out;
    return true;
error:
    if (head)
        *head = ov_sdp_list_free(*head);

    return false;
}

/*----------------------------------------------------------------------------*/

static bool masked_media(ov_sdp_description *desc, const char *start,
                         size_t size, char **next) {

    ov_sdp_list *list = NULL;

    if (!desc || !start || size < 11 || !next)
        goto error;

    if (start[0] != 'm')
        goto error;

    /*
     *  EXAMPLES:
     *      (1) "m=1 0 1 1\r\n"
     *
     * SPECIFICATION:
     *
     *   media-field =      %x6d "=" media SP port ["/" integer]
     *                      SP proto 1*(SP fmt) CRLF
     */

    char *ptr = (char *)start;
    char *space = NULL;
    char *nxt = NULL;
    uint16_t port = 0;
    uint16_t port2 = 0;

    if (!ov_sdp_validate_line(ptr, size - ((size_t)(ptr - start)), &nxt))
        goto error;

    ptr += 2;

    nxt[-1] = 0;
    nxt[-2] = 0;

    *next = nxt;

    space = memchr(ptr, ' ', ((size_t)(nxt - ptr)));
    if (!space)
        goto error;

    if (!ov_sdp_is_token(ptr, (size_t)(space - ptr)))
        goto error;

    *space = 0;
    desc->media.name = ptr;

    ptr = space + 1;

    space = memchr(ptr, ' ', ((size_t)(nxt - ptr)));
    if (!space)
        goto error;
    *space = 0;

    if (!ov_sdp_parse_media_port(ptr, (size_t)(space - ptr), &port, &port2))
        goto error;

    desc->media.port = port;
    desc->media.port2 = port2;

    ptr = space + 1;
    space = memchr(ptr, ' ', ((size_t)(nxt - ptr)));
    if (!space)
        goto error;

    if (!ov_sdp_is_proto(ptr, ((size_t)(space - ptr))))
        goto error;

    *space = 0;
    desc->media.protocol = ptr;

    ptr = space + 1;

    space = memchr(ptr, ' ', ((size_t)(nxt - ptr)));
    ov_sdp_list *fmt_tail = NULL;
    size_t fmt_count = 0;

    while (space) {

        if (++fmt_count >= OV_SDP_MAX_LIST_ITEMS)
            goto error;

        if (!ov_sdp_is_token(ptr, ((size_t)(space - ptr))))
            goto error;

        list = append_list_node(&desc->media.formats, &fmt_tail);
        if (!list)
            goto error;

        *space = 0;
        list->value = ptr;

        ptr = space + 1;
        space = memchr(ptr, ' ', ((size_t)(nxt - ptr)));
    }

    if (!ov_sdp_is_token(ptr, ((size_t)(nxt - 2 - ptr))))
        goto error;

    list = append_list_node(&desc->media.formats, &fmt_tail);
    if (!list)
        goto error;

    list->value = ptr;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool create_masked_descriptions_bounded(ov_sdp_description **head,
                                               char *line, size_t length,
                                               char **next,
                                               size_t *total_attrs) {
    // input MAY end after any line, never read beyond it
    const char *end = line ? line + length : NULL;


    ov_sdp_description *desc = NULL;

    if (!line || !next || length < 11)
        goto error;

    char *ptr = NULL;
    char *out = (char *)line;
    char *val = NULL;
    size_t len = 0;

    if (out[0] != 'm')
        goto error;

    ov_sdp_description *desc_tail = NULL;
    size_t count = 0;

    while ((out < end) && (out[0] == 'm')) {

        if (++count > OV_SDP_MAX_MEDIA)
            goto error;

        ptr = out;
        if (!ov_sdp_validate_line(out, length - ((size_t)(out - line)), &out))
            goto error;

        desc = ov_sdp_description_create();

        if (!sdp_node_append((void **)head, (void **)&desc_tail, desc)) {
            desc = ov_sdp_description_free(desc);
            goto error;
        }

        if (!masked_media(desc, ptr, ((size_t)(out - ptr)), &out))
            goto error;

        ptr = out;

        // OPTIONAL INFO

        if ((ptr < end) && (*ptr == 'i')) {

            if (!ov_sdp_validate_line(ptr, length - ((size_t)(ptr - line)), &out))
                goto error;

            if (!ov_sdp_parse_information(ptr, ((size_t)(out - ptr)), &val, &len))
                goto error;

            desc->info = val;
            val = (char *)desc->info + len + 1;
            *val = 0;

            out[-1] = 0;
            out[-2] = 0;
            ptr = out;
        }

        // OPTIONAL CONNECTIONS

        ov_sdp_connection *conn_tail = NULL;
        size_t conn_count = 0;
        while ((ptr < end) && (*ptr == 'c')) {

            if (++conn_count > OV_SDP_MAX_LIST_ITEMS)
                goto error;

            if (!ov_sdp_validate_line(ptr, length - ((size_t)(ptr - line)), &out))
                goto error;

            if (!create_masked_connection(&desc->connection, &conn_tail, ptr,
                                          ((size_t)(out - ptr)), true))
                goto error;

            out[-1] = 0;
            out[-2] = 0;
            ptr = out;
        }

        // OPTIONAL BANDWIDTH

        if ((ptr < end) && (*ptr == 'b')) {

            if (!create_bandwith_dict(&desc->bandwidth, ptr,
                                      length - ((size_t)(ptr - line)), &out))
                goto error;

            out[-1] = 0;
            out[-2] = 0;
            ptr = out;
        }

        // OPTIONAL KEY

        if ((ptr < end) && (*ptr == 'k')) {

            if (!ov_sdp_parse_content_line(ptr, length - ((size_t)(ptr - line)), &val, &len,
                                    &out, 'k', NULL))
                goto error;

            if (!ov_sdp_is_key(val, len))
                goto error;

            desc->key = val;
            val = (char *)desc->key + len + 1;
            *val = 0;

            out[-1] = 0;
            out[-2] = 0;
            ptr = out;
        }

        // OPTIONAL ATTRIBUTES

        if ((ptr < end) && (*ptr == 'a')) {

            if (!create_masked_attributes_bounded(
                    &desc->attributes, ptr, length - ((size_t)(ptr - line)),
                    &out, total_attrs))
                goto error;

            out[-1] = 0;
            out[-2] = 0;
        }
    }

    // out, ptr is not advanced past the attributes of the last description
    *next = out;
    return true;
error:

    if (head)
        *head = ov_sdp_description_free(*head);
    return false;
}

bool ov_sdp_parse_session(const char *string, size_t length,
                              ov_sdp_session *input) {

    DefaultSession *session = AS_DEFAULT_SESSION(input);
    OV_ASSERT(session);

    // (not a default session: nothing to parse into)
    if (!session)
        return false;

    if (!ov_sdp_session_clear(input))
        goto error;

    /* Without a buffer nothing can be parsed. The session is cleared at
     * this point (it references no memory of the caller any longer), and
     * that is how it is left. */

    session->buffer = ov_sdp_buffer_create();
    if (!session->buffer) {
        ov_log_error("SDP failed to create the session buffer.");
        goto error;
    }

    char *ptr = NULL;
    char *nxt = NULL;
    char *val = NULL;
    size_t len = 0;
    uint64_t nbr = 0;

    if (!string || length < 11)
        goto error;

    /*
     *      We copy the string to the internal buffer and
     *      use only the internal buffer for parsing.
     *
     *      We do now already the content is valid SDP.
     */
    if (!ov_buffer_set(session->buffer, string, length)) {
        ov_log_error("SDP failed to copy the input.");
        goto error;
    }

    ptr = (char *)session->buffer->start;

    /*
     *      Parse the sessions version number
     *      as actual number.
     */

    if (!ov_sdp_parse_content_line(ptr, session->buffer->length, &val, &len, &ptr, 'v',
                            NULL))
        goto error;

    ptr[-1] = 0;
    ptr[-2] = 0;

    if (!ov_sdp_parse_number(val, len, &nbr))
        goto error;

    /* The version of SDP is 0, there is no other (RFC 8866 5.1) and
     * ov_sdp_validate accepts "v=0" only: what is parsed is what is
     * valid. */

    if ((1 != len) || (0 != nbr))
        goto error;

    session->public.version = (uint8_t)nbr;

    /*
     *      Parse the sessions origin within
     *      the content buffer.
     */

    if (!ov_sdp_validate_line(ptr,
                       session->buffer->length -
                           ((size_t)(ptr - (char *)session->buffer->start)),
                       &nxt))
        goto error;

    if (!mask_origin(session, ptr, (size_t)(nxt - ptr)))
        goto error;

    /*
     *      mask the session name
     */

    ptr = nxt;
    ptr[-1] = 0;
    ptr[-2] = 0;

    if (!ov_sdp_validate_line(ptr,
                       session->buffer->length -
                           ((size_t)(ptr - (char *)session->buffer->start)),
                       &nxt))
        goto error;

    if (!ov_sdp_parse_content_line(ptr,
                            session->buffer->length -
                                ((size_t)(ptr - (char *)session->buffer->start)),
                            &val, &len, &ptr, 's', ov_sdp_is_text))
        goto error;

    ptr[-1] = 0;
    ptr[-2] = 0;

    session->public.name = val;
    val = (char *)session->public.name + len + 1;
    *val = 0;

    /*
     *      optional items
     */

    if (!ov_sdp_validate_line(ptr,
                       session->buffer->length -
                           ((size_t)(ptr - (char *)session->buffer->start)),
                       &nxt))
        goto error;

    // OPTIONAL INFO

    if (*ptr == 'i') {

        if (!ov_sdp_parse_information(ptr, ((size_t)(nxt - ptr)), &val, &len))
            goto error;

        session->public.info = val;
        val = (char *)session->public.info + len + 1;
        *val = 0;

        ptr = nxt;
        ptr[-1] = 0;
        ptr[-2] = 0;

        if (!ov_sdp_validate_line(ptr,
                           session->buffer->length -
                               ((size_t)(ptr - (char *)session->buffer->start)),
                           &nxt))
            goto error;
    }

    // OPTIONAL URI

    if (*ptr == 'u') {

        if (!ov_sdp_parse_uri(ptr, ((size_t)(nxt - ptr)), &val, &len))
            goto error;

        session->public.uri = val;
        val = (char *)session->public.uri + len + 1;
        *val = 0;

        ptr = nxt;
        ptr[-1] = 0;
        ptr[-2] = 0;

        if (!ov_sdp_validate_line(ptr,
                           session->buffer->length -
                               ((size_t)(ptr - (char *)session->buffer->start)),
                           &nxt))
            goto error;
    }

    // OPTIONAL EMAIL

    if (*ptr == 'e') {

        if (!create_masked_list(&session->public.email, ptr,
                                session->buffer->length -
                                    ((size_t)(ptr - (char *)session->buffer->start)),
                                &ptr, 'e', ov_sdp_is_email))
            goto error;

        ptr[-1] = 0;
        ptr[-2] = 0;

        if (!ov_sdp_validate_line(ptr,
                           session->buffer->length -
                               ((size_t)(ptr - (char *)session->buffer->start)),
                           &nxt))
            goto error;
    }

    // OPTIONAL PHONE

    if (*ptr == 'p') {

        if (!create_masked_list(&session->public.phone, ptr,
                                session->buffer->length -
                                    ((size_t)(ptr - (char *)session->buffer->start)),
                                &ptr, 'p', ov_sdp_is_phone))
            goto error;

        ptr[-1] = 0;
        ptr[-2] = 0;

        if (!ov_sdp_validate_line(ptr,
                           session->buffer->length -
                               ((size_t)(ptr - (char *)session->buffer->start)),
                           &nxt))
            goto error;
    }

    // OPTIONAL CONNECTION

    if (*ptr == 'c') {

        if (!create_masked_connection(&session->public.connection, NULL, ptr,
                                      ((size_t)(nxt - ptr)), true))
            goto error;

        ptr = nxt;
        ptr[-1] = 0;
        ptr[-2] = 0;

        if (!ov_sdp_validate_line(ptr,
                           session->buffer->length -
                               ((size_t)(ptr - (char *)session->buffer->start)),
                           &nxt))
            goto error;
    }

    // OPTIONAL BANDWIDTH

    if (*ptr == 'b') {

        if (!create_bandwith_dict(&session->public.bandwidth, ptr,
                                  session->buffer->length -
                                      ((size_t)(ptr - (char *)session->buffer->start)),
                                  &ptr))
            goto error;

        ptr[-1] = 0;
        ptr[-2] = 0;

        if (!ov_sdp_validate_line(ptr,
                           session->buffer->length -
                               ((size_t)(ptr - (char *)session->buffer->start)),
                           &nxt))
            goto error;
    }

    // MANDATORY TIME

    if (!create_masked_time(&session->public.time, ptr,
                            session->buffer->length -
                                ((size_t)(ptr - (char *)session->buffer->start)),
                            &ptr))
        goto error;

    ptr[-1] = 0;
    ptr[-2] = 0;

    if (!ov_sdp_validate_line(ptr,
                       session->buffer->length -
                           ((size_t)(ptr - (char *)session->buffer->start)),
                       &nxt))
        goto done;

    // OPTIONAL KEY

    if (*ptr == 'k') {

        if (!ov_sdp_parse_content_line(ptr,
                                session->buffer->length -
                                    ((size_t)(ptr - (char *)session->buffer->start)),
                                &val, &len, &ptr, 'k', NULL))
            goto error;

        if (!ov_sdp_is_key(val, len))
            goto error;

        session->public.key = val;
        val = (char *)session->public.key + len + 1;
        *val = 0;

        ptr[-1] = 0;
        ptr[-2] = 0;

        if (!ov_sdp_validate_line(ptr,
                           session->buffer->length -
                               ((size_t)(ptr - (char *)session->buffer->start)),
                           &nxt))
            goto done;
    }

    // OPTIONAL ATTRIBUTES

    size_t total_attrs = 0;

    if (*ptr == 'a') {

        if (!create_masked_attributes_bounded(
                &session->public.attributes, ptr,
                session->buffer->length -
                    ((size_t)(ptr - (char *)session->buffer->start)),
                &ptr, &total_attrs))
            goto error;

        ptr[-1] = 0;
        ptr[-2] = 0;

        if (!ov_sdp_validate_line(ptr,
                           session->buffer->length -
                               ((size_t)(ptr - (char *)session->buffer->start)),
                           &nxt))
            goto done;
    }

    // OPTIONAL MEDIA DESCRIPTIONS

    if (*ptr == 'm') {

        if (!create_masked_descriptions_bounded(
                &session->public.description, ptr,
                session->buffer->length -
                    ((size_t)(ptr - (char *)session->buffer->start)),
                &ptr, &total_attrs))
            goto error;

        ptr[-1] = 0;
        ptr[-2] = 0;
    }

done:
    /* all input MUST be consumed, a line not part of the grammar used to be
     * ignored together with everything after it */
    if (ptr != (char *)session->buffer->start + session->buffer->length) {
        // (never the content: it has the keys of the media, and passwords)
        ov_log_debug("SDP unparsed content at offset %zu of %zu",
                     (size_t)(ptr - (char *)session->buffer->start),
                     session->buffer->length);
        goto error;
    }

    return true;
error:
    if (session) {
        ov_sdp_cleanse_buffer(session->buffer);
        if (length > IMPL_DEFAULT_BUFFER_SIZE)
            session->buffer = ov_buffer_free(session->buffer);
        ov_sdp_session_clear((ov_sdp_session *)session);
    }
    return false;
}

/*----------------------------------------------------------------------------*/

// OV_SDP_MAX_INPUT_BYTES: ov_sdp_internal.h, shared with ov_sdp_validate

ov_sdp_session *ov_sdp_parse(const char *string, size_t length) {

    ov_sdp_session *session = NULL;
    char *copy = NULL;
    size_t copy_len = 0;

    if (!string || (length < 11) || (length > OV_SDP_MAX_INPUT_BYTES))
        goto error;

    copy = ov_sdp_create_crlf(string, length, &length);
    if (copy) {
        copy_len = length;
        string = copy;
    }

    if (length > OV_SDP_MAX_INPUT_BYTES)
        goto error;

    /* No byte of a session description is 0 (RFC 8866 9, byte-string).
     * The parts of a line are checked as strings: all behind a 0 within
     * a part was not looked at, "IP4 127-\0\0\0" was parsed as the
     * address "127-", which ov_sdp_validate refuses (found by fuzz_sdp). */

    if (0 != memchr(string, 0, length))
        goto error;

    session = ov_sdp_session_create();
    DefaultSession *d = AS_DEFAULT_SESSION(session);

    if (!d) {
        ov_log_error("SDP failed to create SDP session.");
        goto error;
    }

    if (!ov_sdp_parse_session(string, length, session))
        goto error;

    if (copy) {
        ov_arch_explicit_bzero(copy, copy_len);
        free(copy);
    }
    return session;

error:
    if (copy) {
        ov_arch_explicit_bzero(copy, copy_len);
        free(copy);
    }
    session = ov_sdp_session_free(session);
    return NULL;
}

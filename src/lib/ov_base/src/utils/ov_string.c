/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_string.c
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2018-11-08

        @ingroup        ov_basics

        @brief          Implementation of some string functions


        ------------------------------------------------------------------------
*/
#include "../../include/ov_string.h"
#include "../../include/ov_utils.h"
#include "../../include/ov_convert.h"

/*----------------------------------------------------------------------------*/

size_t ov_string_len(char const *str) {

    if (0 == str) {
        return 0;
    }

    return strlen(str);
}

/*----------------------------------------------------------------------------*/

char const *ov_string_chr(char const *str, char c) {

    if (0 == str) {
        return 0;
    } else {
        return strchr(str, c);
    }
}

/*----------------------------------------------------------------------------*/

char *ov_string_copy(char *restrict target, char const *restrict source,
                     size_t max_len) {

    if (0 == source) {
        goto error;
    }

    if ((0 == target) && (0 == max_len)) {
        return ov_string_dup(source);
    }

    if (0 == target) {

        /* A new string of at most max_len bytes, terminator included.
         * No more is written than the block allocated for the string holds:
         * ov_string_copy(0, "ab", 100) writes 3 bytes, not 100. */

        size_t size = strlen(source) + 1;
        if (size > max_len) {
            size = max_len;
        }

        target = calloc(size, sizeof(char));
        if (0 == target) {
            goto error;
        }

        memcpy(target, source, size - 1);
        return target;
    }

    OV_ASSERT(0 != target);

    if (0 == max_len) {
        goto error;
    }

    strncpy(target, source, max_len);
    target[max_len - 1] = 0;

    return target;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

char *ov_string_dup(char const *to_dup) {

    if (0 == to_dup)
        return 0;

    return strdup(to_dup);
}

/*----------------------------------------------------------------------------*/

int ov_string_compare(char const *str1, char const *str2) {

    if (str1 == str2) {
        return 0;
    }
    if (0 == str1) {
        return -1;
    }
    if (0 == str2) {
        return 1;
    }

    return strcmp(str1, str2);
}

/*----------------------------------------------------------------------------*/

bool ov_string_equal(char const *str1, char const *str2) {

    if ((0 == str1) || (0 == str2)) {
        return str1 == str2;
    } else {

        for (; (*str1 != 0) && (*str2 != 0); ++str1, ++str2) {
            if (*str1 != *str2) {
                return false;
            }
        }

        return (0 == *str1) && (0 == *str2);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_string_equal_nocase(char const *str1, char const *str2) {

    if ((0 == str1) || (0 == str2)) {
        return str1 == str2;
    } else {

        for (; (*str1 != 0) && (*str2 != 0); ++str1, ++str2) {
            if (0 != tolower((unsigned char)*str1) -
                         tolower((unsigned char)*str2)) {
                return false;
            }
        }

        return (0 == *str1) && (0 == *str2);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_string_startswith(char const *str, char const *prefix) {

    if (ov_ptr_valid(prefix, "No prefix given") &&
        ov_ptr_valid(str, "No string given")) {

        for (char const *r = str; (*r != 0) && (*prefix != 0); ++prefix, ++r) {

            if (*r != *prefix) {
                return false;
            }
        }

        return 0 == *prefix;

    } else {
        return false;
    }
}

/*----------------------------------------------------------------------------*/

char const *ov_string_sanitize(char const *str) {

    if (0 == str) {
        return "";
    }

    return str;
}

/*----------------------------------------------------------------------------*/

char const *ov_string_ltrim(char const *str, char const *chars_to_skip) {

    char *other = (char *)str;

    if ((0 == str) || (0 == chars_to_skip)) {
        return 0;
    } else {

        while ((0 != *other) && (0 != strchr(chars_to_skip, *other)))
            ++other;

        return other;
    }
}

/*----------------------------------------------------------------------------*/

char *ov_string_rtrim(char *str, char const *chars_to_skip) {

    if ((0 == str) || (0 == chars_to_skip)) {
        return 0;
    } else {

        /* Behind the last character which is kept, the start of the
         * string if none is: a string of characters to skip only becomes
         * empty. */
        char *end = str;

        for (char *iter = str; 0 != *iter; ++iter) {
            if (0 == strchr(chars_to_skip, *iter)) {
                end = iter + 1;
            }
        }

        *end = 0;

        return str;
    }
}

/*----------------------------------------------------------------------------*/

uint16_t ov_string_to_uint16(const char *string, bool *ok) {

    /* Digits only, of a value of the type. Not strtol: a string or ok of 0
     * is no crash, " +12" is no number, and a long of 32 bit has values
     * out of the range of an uint32_t. */

    uint64_t number = 0;

    if (0 != ok)
        *ok = false;

    if ((0 == string) || (0 == ok)) {

        ov_log_error("Got 0 pointer");
        goto error;
    }

    if (0 == string[0]) {

        ov_log_error("Empty string");
        goto error;
    }

    if (!ov_convert_string_to_uint(string, strlen(string), &number,
                                   UINT16_MAX)) {

        ov_log_error("Not an integer of 16 bit: %s", string);
        goto error;
    }

    *ok = true;

    return (uint16_t)number;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

uint32_t ov_string_to_uint32(const char *string, bool *ok) {

    /* Digits only, of a value of the type. Not strtol: a string or ok of 0
     * is no crash, " +12" is no number, and a long of 32 bit has values
     * out of the range of an uint32_t. */

    uint64_t number = 0;

    if (0 != ok)
        *ok = false;

    if ((0 == string) || (0 == ok)) {

        ov_log_error("Got 0 pointer");
        goto error;
    }

    if (0 == string[0]) {

        ov_log_error("Empty string");
        goto error;
    }

    if (!ov_convert_string_to_uint(string, strlen(string), &number,
                                   UINT32_MAX)) {

        ov_log_error("Not an integer of 32 bit: %s", string);
        goto error;
    }

    *ok = true;

    return (uint32_t)number;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

// The following functions are pretty much useless -
//  wrappers around methods, whereby the wrappers don't do anything

bool ov_string_to_uint64(const char *string, uint64_t size, uint64_t *number) {

    if (!string || size < 1 || !number)
        return false;

    return ov_convert_string_to_uint64(string, size, number);
}

/*----------------------------------------------------------------------------*/

bool ov_string_to_int64(const char *string, uint64_t size, int64_t *number) {

    if (!string || size < 1 || !number)
        return false;

    return ov_convert_string_to_int64(string, size, number);
}

/*----------------------------------------------------------------------------*/

bool ov_string_to_double(const char *string, uint64_t size, double *number) {

    if (!string || size < 1 || !number)
        return false;

    return ov_convert_string_to_double(string, size, number);
}

/*****************************************************************************
                            ov_string_value_for_key
 ****************************************************************************/

static char *strip_quotes(char *s) {

    if (!ov_ptr_valid(s, "Invalid string")) {

        return 0;

    } else if ('"' == s[0]) {

        ++s;
        char *endquote = strchr(s, '"');

        if (0 != endquote) {
            *endquote = 0;
            return s;
        } else {
            // (not the value, it may be a secret)
            ov_log_error("Missing final quotes of a value");
            return 0;
        }

    } else {
        return s;
    }
}

/*----------------------------------------------------------------------------*/

static ov_buffer *get_tag_value(char *s, char const *key, char separator) {

    if (ov_ptr_valid(s, "Invalid token") && ov_ptr_valid(key, "Invalid key")) {

        s = (char *)ov_string_ltrim(s, " ");
        char *value = strchr(s, separator);

        if (0 != value) {
            *value = 0;
            ++value; // *value now '"'
            if (0 == strcmp(s, key)) {
                ov_buffer *b = ov_buffer_from_string(strip_quotes(value));
                return b;
            } else {
                return 0;
            }
        } else {
            return 0;
        }

    } else {
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

/* The next item of a list, without empty ones: as strtok_r, but a separator
 * within a quoted value ('key="a,b"') is a part of it */
static char *next_item(char **rest, char assigner, char const *separator) {

    char *start = *rest + strspn(*rest, separator);

    if (0 == *start) {
        return 0;
    }

    char *end = start + strcspn(start, separator);

    // (within the item: searched up to the end of all of them for each item,
    // a long list without assigner took a time quadratic to its length)
    char *value = memchr(start, assigner, (size_t)(end - start));

    if ((0 != value) && ('"' == value[1])) {

        char *closing = strchr(value + 2, '"');

        if (0 != closing) {
            end = closing + strcspn(closing, separator);
        }
    }

    *rest = (0 == *end) ? end : end + 1;
    *end = 0;

    return start;
}

/*----------------------------------------------------------------------------*/

ov_buffer *ov_string_value_for_key(char const *s, char const *key,
                                   char assigner, char const *separator) {

    if (ov_ptr_valid(s, "Invalid token") && ov_ptr_valid(key, "Invalid key") &&
        ov_ptr_valid(separator, "No separator to split key-value list given")) {

        ov_buffer *copy = ov_buffer_from_string(s);
        if (!copy || !copy->start) {
            ov_buffer_free(copy);
            return 0;
        }
        char *rest = (char *)copy->start;
        char *item = 0;

        ov_buffer *value_buf = 0;

        while ((0 == value_buf) &&
               (0 != (item = next_item(&rest, assigner, separator)))) {
            value_buf = get_tag_value(item, key, assigner);
        }

        copy = ov_buffer_free(copy);
        return value_buf;

    } else {
        return 0;
    }
}

/*****************************************************************************
                                OV_DATAFUNCTIONS
 ****************************************************************************/

ov_data_function ov_string_data_functions(void) {

    ov_data_function functions = {

        .clear = ov_string_data_clear,
        .free = ov_string_data_free,
        .copy = ov_string_data_copy,
        .dump = ov_string_data_dump};

    return functions;
}

/*----------------------------------------------------------------------------*/

bool ov_string_data_clear(void *data) {

    if (!data)
        return false;

    char *string = (char *)data;

    string[0] = 0;

    return true;
}

/*----------------------------------------------------------------------------*/

void *ov_string_data_free(void *data) {

    if (data)
        free(data);

    return NULL;
}

/*----------------------------------------------------------------------------*/

void *ov_string_data_copy(void **destination, const void *string) {

    if (!destination || !string)
        return NULL;

    if (*destination == string)
        return *destination;

    char *copy = strndup((const char *)string, SIZE_MAX);
    if (!copy)
        return NULL;

    if (*destination)
        ov_string_data_free(*destination);

    *destination = copy;
    return *destination;
}

/*----------------------------------------------------------------------------*/

bool ov_string_data_dump(FILE *stream, const void *string) {

    if (!stream || !string)
        return false;

    if (fprintf(stream, "%s \n", (const char *)string) > 0)
        return true;

    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *                        STRING PARING
 *
 *      ------------------------------------------------------------------------
 */

const char *ov_string_find(const char *source, size_t sc_len, const char *delim,
                           size_t dm_len) {

    if (!source || !delim || sc_len < 1 || dm_len < 1)
        goto error;

    size_t i = 0;
    size_t k = 0;
    bool valid = false;

    for (i = 0; i < sc_len; i++) {

        if (source[i] != delim[0])
            continue;

        valid = true;
        if (dm_len + i > sc_len)
            goto error;

        for (k = 0; k < dm_len; k++) {

            if (source[i + k] != delim[k]) {
                valid = false;
                break;
            }
        }

        if (valid) {

            if ((i + dm_len) > sc_len)
                break;

            return source + i;
        }
    }

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_list *ov_string_pointer(const char *source, size_t sc_len, const char *delim,
                           size_t dm_len) {

    if (!source || !delim)
        return NULL;

    ov_list *list = ov_list_create((ov_list_config){0});
    if (!list)
        return NULL;

    if ((sc_len < 1) || (dm_len < 1))
        goto error;

    if (dm_len > sc_len)
        goto error;

    char *start = (char *)source;
    char *pointer = (char *)ov_string_find(source, sc_len, delim, dm_len);

    if (!list->push(list, (void *)start))
        goto error;

    while (pointer) {

        start = pointer + dm_len;

        if ((start - source) >= (int64_t)sc_len)
            break;

        if (start[0] == 0)
            break;

        if (!list->push(list, start))
            goto error;

        pointer = (char *)ov_string_find(start, sc_len - ((size_t)(start - source)),
                                         delim, dm_len);
    }

    return list;

error:
    list = list->free(list);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_list *ov_string_split(const char *source, size_t sc_len, const char *delim,
                         size_t dm_len, bool copy_delimiter) {

    if (!source || !delim)
        return NULL;

    if ((sc_len < 1) || (dm_len < 1))
        return NULL;

    void *ptr1 = NULL;
    void *ptr2 = NULL;
    char *string = NULL;
    int64_t length = 0;
    size_t items = 0;

    ov_list *list_pointer = NULL;
    ov_list *list_copies = NULL;

    /* Clamp sc_len to the NUL-terminated prefix so ov_string_pointer and
     * the final-segment length calculation always agree on source bounds. */
    sc_len = strnlen(source, sc_len);
    if (sc_len < 1)
        return NULL;

    list_pointer = ov_string_pointer(source, sc_len, delim, dm_len);
    if (!list_pointer)
        goto error;

    list_copies = ov_list_create((ov_list_config){
        .item = ov_data_string_data_functions(),
    });

    if (!list_copies)
        goto error;

    items = list_pointer->count(list_pointer);

    for (size_t i = 1; i <= items; i++) {

        ptr1 = list_pointer->get(list_pointer, i);
        if (!ptr1)
            goto error;

        if (i < items) {

            ptr2 = list_pointer->get(list_pointer, i + 1);
            if (!ptr2)
                goto error;

            length = ptr2 - ptr1;

            if (!copy_delimiter)
                length -= dm_len;

        } else {

            // the end of the source is at sc_len (already NUL-clamped above)
            ptr2 = (char *)source + sc_len;
            length = ptr2 - ptr1;

            if (length < 0)
                goto error;

            if (ov_string_find(ptr1, (size_t)length, delim, dm_len))
                if (!copy_delimiter)
                    length -= dm_len;
        }

        if (length < 0)
            goto error;

        if (length == 0) {
            list_copies->set(list_copies, i, NULL, NULL);
            continue;
        }

        string = strndup(ptr1, (size_t)length);
        if (!string)
            goto error;

        if (!list_copies->set(list_copies, i, string, NULL)) {
            free(string);
            goto error;
        }
    }

    list_pointer = list_pointer->free(list_pointer);
    return list_copies;

error:
    // both lists MAY be unset here: ov_list_free takes 0
    list_copies = ov_list_free(list_copies);
    list_pointer = ov_list_free(list_pointer);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static size_t str_size(char const *str, size_t maxlen) {

    if (0 == str) {
        return 0;
    } else {
        size_t i = 0;
        for (i = 0; (i < maxlen) && (str[i] != 0); ++i)
            ;
        return i;
    }
}

/*----------------------------------------------------------------------------*/

static bool ensure_capacity(char **in, size_t *current_capacity,
                            size_t required_capacity) {

    if ((0 == in) || (0 == current_capacity)) {
        return false;
    }

    // there is none, whatever a size of before says
    if (0 == *in) {
        *current_capacity = 0;
    }

    if (required_capacity > *current_capacity) {
        char *new_in = calloc(1, required_capacity);
        if (0 == new_in)
            return false;
        // nothing to keep for a string not allocated yet
        if ((0 != *in) && (0 < *current_capacity))
            memcpy(new_in, *in, *current_capacity);
        free(*in);
        *in = new_in;
        *current_capacity = required_capacity;
        return true;
    } else {
        return true;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_string_append(char **dest, size_t *const size, const char *source,
                      size_t len) {

    if ((0 == dest) || (0 == size) || (0 == source) || (0 == len)) {
        return false;
    } else {

        char *target = *dest;

        size_t destlen = str_size(target, *size);
        size_t srclen = str_size(source, len);

        if (srclen > SIZE_MAX - destlen - 1)
            return false;

        size_t total_len = 1 + destlen + srclen;

        // on failure the string of the caller is where and what it was
        if (!ensure_capacity(&target, size, total_len))
            return false;

        for (size_t i = 0; i < srclen; ++i) {
            target[destlen + i] = source[i];
        }

        target[destlen + srclen] = 0;
        *dest = target;

        return true;
    }
}

/*----------------------------------------------------------------------------*/

static bool str_append(char **result, size_t *result_capacity,
                       size_t *write_index, char const *str2, size_t str2_len) {

    if ((0 == result) || (0 == result_capacity) || (0 == write_index) ||
        (0 == str2)) {
        return false;
    } else if (0 == str2_len) {
        return true;
    } else {

        if (str2_len > SIZE_MAX - *write_index - 1)
            return false;

        size_t needed = *write_index + str2_len + 1;
        if (needed > *result_capacity) {
            size_t grow = (*result_capacity > 0) ? *result_capacity : needed;
            while (grow < needed) {
                if (grow > SIZE_MAX / 2) {
                    grow = needed;
                    break;
                }
                grow *= 2;
            }
            if (!ensure_capacity(result, result_capacity, grow))
                return false;
        }

        size_t wri = *write_index;
        char *write_ptr = *result;

        for (size_t i = 0; (i < str2_len) && (0 != str2[i]); ++i, ++wri) {
            write_ptr[wri] = str2[i];
        }

        write_ptr[wri] = 0;
        *write_index = wri;

        return true;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_string_replace_all(char **result, size_t *size, const char *source,
                           size_t sc_len, const char *delim1, size_t d1_len,
                           const char *delim2, size_t d2_len, bool set_last) {

    if ((0 == result) || (0 == size) || (0 == source) || (0 == sc_len) ||
        (0 == delim1) || (0 == d1_len)) {
        return false;
    }

    size_t true_sc_len = strnlen(source, sc_len);

    size_t delim1_len = strnlen(delim1, d1_len);
    size_t delim2_len = str_size(delim2, d2_len);

    // nothing to look for
    if (0 == delim1_len)
        return false;

    /* The result MAY be the buffer of the caller, which is replaced if
     * it is too small: *size is kept in step with it. */

    if (!ensure_capacity(result, size, OV_STRING_DEFAULT_SIZE))
        return false;

    (*result)[0] = 0;

    size_t write_index = 0;

    /* The source is compared with the whole delimiter at each position:
     * a delimiter behind a part of itself is found ("ab" in "aab"). */

    size_t token = 0;
    size_t i = 0;

    while (i + delim1_len <= true_sc_len) {

        if (0 != memcmp(source + i, delim1, delim1_len)) {
            i++;
            continue;
        }

        if ((i > token) &&
            !str_append(result, size, &write_index, source + token,
                        i - token))
            return false;

        // no replacement: the delimiter is removed
        if ((0 < delim2_len) &&
            !str_append(result, size, &write_index, delim2, delim2_len))
            return false;

        i += delim1_len;
        token = i;
    }

    if (token < true_sc_len) {

        /* The rest of the source, up to sc_len and not one byte more: that
         * is the byte behind sc_len if the source is longer. */

        if (!str_append(result, size, &write_index, source + token,
                        true_sc_len - token))
            return false;

        if (set_last && (0 < delim2_len) &&
            !str_append(result, size, &write_index, delim2, delim2_len))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

int64_t ov_string_parse_hex_digits(const char *start, uint64_t size,
                                   char **next) {

    /* The hex digits at the start of the buffer, within size. Not strtoll,
     * which does not know the size: it skips whitespace, takes a sign and
     * 0x, reads on behind size up to the first byte which is no digit, and
     * clamps 16 digits starting with 8 or 9 to INT64_MAX with success. */

    if (next)
        *next = (char *)start;

    if (!start || (0 == size))
        return 0;

    uint64_t number = 0;
    uint64_t i = 0;

    for (i = 0; i < size; i++) {

        uint64_t digit = 0;
        char c = start[i];

        if ((c >= '0') && (c <= '9')) {
            digit = (uint64_t)(c - '0');
        } else if ((c >= 'a') && (c <= 'f')) {
            digit = (uint64_t)(c - 'a') + 10;
        } else if ((c >= 'A') && (c <= 'F')) {
            digit = (uint64_t)(c - 'A') + 10;
        } else {
            break;
        }

        // more than an int64_t holds
        if (number > ((uint64_t)INT64_MAX >> 4))
            return 0;

        number = (number << 4) | digit;
    }

    if (0 == i)
        return 0;

    if (next)
        *next = (char *)(start + i);

    return (int64_t)number;
}

/*----------------------------------------------------------------------------*/

char *ov_string_from_memory_pointer(const ov_memory_pointer *ptr) {

    /* Not copied to an array on the stack of its own size: the length is
     * checked first, longer than OV_STRING_DEFAULT_SIZE is refused. The
     * content ends with the first terminator within its length. */

    if (!ptr)
        return NULL;

    if (!ptr->start || (0 == ptr->length))
        return ov_string_dup("");

    size_t length = strnlen((const char *)ptr->start, ptr->length);

    if (length + 1 > OV_STRING_DEFAULT_SIZE)
        return NULL;

    return strndup((const char *)ptr->start, length);
}

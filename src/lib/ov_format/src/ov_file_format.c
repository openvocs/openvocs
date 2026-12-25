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
        @file           ov_file_format.c
        @author         Markus Töpfer

        @date           2021-01-02


        ------------------------------------------------------------------------
*/
#include "../include/ov_file_format.h"

#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_utils.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../include/ov_format_registry.h"
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_constants.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_utf8.h>

/*----------------------------------------------------------------------------*/

#define OV_FILE_FORMAT_MAGIC_BYTE 0x1f0A

#define OV_FILE_FORMAT_REGISTRY_MAGIC_BYTE 0x7513

/*----------------------------------------------------------------------------*/

struct ov_file_format_registry_struct {

    const uint16_t magic_byte;

    ov_dict *format;
    ov_dict *extensions;

    ov_format_registry *format_handler;
};

/*----------------------------------------------------------------------------*/

static const ov_file_format_registry init_reg = (ov_file_format_registry){

    .magic_byte = OV_FILE_FORMAT_REGISTRY_MAGIC_BYTE};

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_format *ov_file_format_as(ov_format *f, char const *file_type, void *options,
                             ov_file_format_registry *registry) {

    if (!registry || !registry->format_handler)
        return NULL;

    return ov_format_as(f, file_type, options, registry->format_handler);
}

/*----------------------------------------------------------------------------*/

static bool parse_extensions(ov_file_desc *desc, const char *restrict path,
                             const char stop) {

    /*
     *  This function is intendet to be used to parse dot separated strings.
     *  Strings MAY be unicode, UTF8 encoded, ASCII chars or whatever ...
     *  this function will dot separate strings. NOT more NOT less.
     *
     *  This function is OS independent, as the path is ignored but may be input
     *  as stop character set to either / or \ for LINUX, MacOS, WINDOWS or
     *  whatever other OS is using.
     */

    if (!desc || !path)
        goto error;

    /* (1) clean extensions */

    memset(desc->ext, 0, sizeof(desc->ext));

    /* (2) walk extensions from last to first */

    char *start = (char *)path;
    size_t size = strlen(start);
    size_t item = 0;
    size_t len = 0;

    char *last = start + size;
    char *ptr = NULL;

    for (size_t i = size; i > 0; i--) {

        if (0 != stop)
            if (start[i] == stop)
                break;

        if (start[i] != '.')
            continue;

        // i > 0 within the loop
        if (start[i - 1] == '.')
            break;

        ptr = start + i + 1;
        len = (size_t)(last - ptr);

        if (0 == len)
            goto error;

        /* No room for another extension: the last OV_FILE_EXT_MAX ones are
         * kept, nothing is written behind the array. */

        if (item >= OV_FILE_EXT_MAX)
            break;

        // room for the terminating zero
        if (len >= OV_FILE_EXT_STRING_MAX)
            goto error;
        /*
         *  Alternative char based copy?
         *
         *  Could be used, if it is not ensured the 2nd dimension is
         *  some consistent memory area at [i]
         *
         *  for (size_t j = 0; j < len; j++)
         *      desc->ext[item][j] = ptr[j];
         */

        if (!memcpy(desc->ext[item], ptr, len))
            goto error;

        for (size_t x = 0; x < len; x++) {

            if (isalpha((unsigned char)desc->ext[item][x]))
                desc->ext[item][x] = (char)(tolower((unsigned char)desc->ext[item][x]));
        }

        last = start + i;
        item++;
    }

    return true;
error:
    if (desc)
        memset(desc->ext, 0, sizeof(desc->ext));
    return false;
}

/*----------------------------------------------------------------------------*/

ov_file_desc ov_file_desc_from_path(const char *restrict path) {

    ov_file_desc desc = (ov_file_desc){0};

    if (!path)
        goto error;

    desc.bytes = ov_file_read_check_get_bytes(path);
    if (desc.bytes < 0)
        goto error;

    /* valid and readable file */

    if (!parse_extensions(&desc, path, OV_PATH_DELIMITER))
        goto error;

    return desc;
error:
    return (ov_file_desc){.bytes = -1};
}

/*----------------------------------------------------------------------------*/

bool ov_file_encoding_is_utf8(const char *restrict path) {

    int fd = -1;

    /*  NOTE
     *
     *  The file is checked in pieces, it is not loaded into memory: a
     *  potentially huge file is not loaded just to check if the encoding is
     *  some valid UTF-8 sequence. Not mapped either: a mapped file which
     *  another process truncates kills us with SIGBUS.
     *
     *  A character may be split between two pieces: the octets of an
     *  incomplete character at the end of a piece are kept for the next.
     */

    uint8_t buffer[16384];
    size_t carried = 0;

    if (!path)
        goto error;

    // O_NONBLOCK: to open a FIFO without a writer blocked forever
    fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (0 > fd) {

        char errbuf[128] = {0};
        ov_log_error("%s open failed: %s", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto error;
    }

    struct stat statbuf = {0};

    if (0 != fstat(fd, &statbuf)) {

        char errbuf[128] = {0};
        ov_log_error("%s fstat failed: %s", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto error;
    }

    if (!S_ISREG(statbuf.st_mode)) {

        ov_log_error("%s is no regular file", path);
        goto error;
    }

    while (true) {

        ssize_t result =
            read(fd, buffer + carried, sizeof(buffer) - carried);

        if ((0 > result) && (EINTR == errno))
            continue;

        if (0 > result) {

            char errbuf[128] = {0};
            ov_log_error("%s read failed: %s", path,
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            goto error;
        }

        if (0 == result) {

            // an empty file is valid, an incomplete character at its end not
            if (0 != carried) {
                ov_log_error("%s not UTF8", path);
                goto error;
            }

            break;
        }

        size_t length = carried + (size_t)result;

        uint8_t *valid_end = ov_utf8_last_valid(buffer, length, false);

        if (!valid_end) {
            ov_log_error("%s not UTF8", path);
            goto error;
        }

        size_t rest = length - (size_t)(valid_end - buffer);

        /* A character has 4 octets at most: 4 octets which are none is no
         * incomplete character */

        if (rest >= 4) {

            ov_log_error("%s not UTF8", path);
            goto error;
        }

        memmove(buffer, valid_end, rest);
        carried = rest;
    }

    close(fd);
    fd = -1;

    return true;
error:

    // "0 > fd": the descriptor stayed open for each file which is no UTF8
    if (-1 < fd)
        close(fd);

    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      #REGISTER
 *
 *      ------------------------------------------------------------------------
 */

ov_file_format_registry *ov_file_format_registry_cast(void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) == OV_FILE_FORMAT_REGISTRY_MAGIC_BYTE)
        return (ov_file_format_registry *)data;

    return NULL;
}

/*----------------------------------------------------------------------------*/

static void *free_registry(void *data) {

    ov_file_format_registry *reg = ov_file_format_registry_cast(data);
    if (!reg)
        return data;

    reg->format = ov_dict_free(reg->format);
    reg->format_handler = ov_format_registry_clear(reg->format_handler);
    reg->extensions = ov_dict_free(reg->extensions);
    reg = ov_data_pointer_free(reg);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_file_format_registry *create_registry(void) {

    ov_file_format_registry *reg = calloc(1, sizeof(ov_file_format_registry));
    if (!reg)
        goto error;

    if (!memcpy(reg, &init_reg, sizeof(ov_file_format_registry))) {
        reg = ov_data_pointer_free(reg);
        goto error;
    }

    ov_dict_config config = ov_dict_string_key_config(255);
    config.value.data_function.free = ov_data_pointer_free;

    reg->format = ov_dict_create(config);
    reg->format_handler = ov_format_registry_create();

    config.value.data_function.free = NULL;
    reg->extensions = ov_dict_create(config);

    /* A format_handler of 0 is the GLOBAL format registry for
     * ov_format_registry_*: checked, else freeing this registry frees the
     * global one, and registering registers there. */

    if (!reg->format || !reg->extensions || !reg->format_handler)
        goto error;

    OV_ASSERT(ov_file_format_registry_cast(reg));
    OV_ASSERT(ov_dict_cast(reg->format));
    OV_ASSERT(0 != reg->format_handler);
    OV_ASSERT(ov_dict_cast(reg->extensions));

    return reg;
error:
    if (reg) {
        ov_dict_free(reg->format);
        if (reg->format_handler)
            ov_format_registry_clear(reg->format_handler);
        ov_dict_free(reg->extensions);
        free(reg);
    }
    return NULL;
}

/*----------------------------------------------------------------------------*/

struct key_of_value {

    const void *value;
    const void *key;
};

/*----------------------------------------------------------------------------*/

static bool find_key_of_value(const void *key, void *val, void *data) {

    struct key_of_value *found = data;

    if (!key)
        return true;

    if (val != found->value)
        return true;

    found->key = key;
    return false;
}

/*----------------------------------------------------------------------------*/

static void forget_extensions_of(ov_dict *extensions, const void *parameter) {

    if (!extensions || !parameter)
        return;

    struct key_of_value found = {.value = parameter};

    ov_dict_for_each(extensions, &found, find_key_of_value);

    while (found.key) {

        if (!ov_dict_del(extensions, found.key))
            break;

        found.key = NULL;
        ov_dict_for_each(extensions, &found, find_key_of_value);
    }
}

/*----------------------------------------------------------------------------*/

bool ov_file_format_register(ov_file_format_registry **registry,
                             ov_file_format_parameter parameter,
                             size_t file_extension_size,
                             char const *file_extension_array[]) {

    ov_file_format_parameter *val = NULL;
    char *key = 0;

    if (!registry)
        goto error;

    ov_file_format_registry *reg = *registry;

    if (0 == parameter.name[0])
        goto error;

    /* Everything is checked before anything is changed: nothing is left
     * behind of a registration which fails. The extensions are checked
     * before the handler is unregistered, and a name which the format
     * registry refuses (longer than OV_FORMAT_TYPE_MAX_STR_LEN) is refused
     * here already. */

    size_t name_length =
        strnlen(parameter.name, OV_FILE_FORMAT_PARAMETER_NAME_MAX);

    if (name_length > OV_FORMAT_TYPE_MAX_STR_LEN) {

        ov_log_error("Format name %.*s too long: at most %zu chars", 
                     (int)name_length, parameter.name,
                     (size_t)OV_FORMAT_TYPE_MAX_STR_LEN);
        goto error;
    }

    if ((0 != parameter.handler.create_data) &&
        (0 == parameter.handler.free_data)) {

        ov_log_error("Format %s: handler with create_data but no free_data",
                     parameter.name);
        goto error;
    }

    if ((0 < file_extension_size) && (0 == file_extension_array)) {
        ov_log_error("Format %s: null extension array with non-zero size",
                     parameter.name);
        goto error;
    }

    for (size_t i = 0; i < file_extension_size; i++) {

        if (0 == file_extension_array[i])
            break;

        if (strlen(file_extension_array[i]) >= OV_FILE_EXT_STRING_MAX) {

            ov_log_error("Format %s: extension too long", parameter.name);
            goto error;
        }
    }

    if (!reg) {

        reg = create_registry();

        if (!reg)
            goto error;

        *registry = reg;
    }

    ov_file_format_parameter const *replaced =
        ov_dict_get(reg->format, parameter.name);

    if (!ov_format_registry_unregister_type(parameter.name, 0,
                                            reg->format_handler)) {

        ov_log_error("Could not unregister format %s", parameter.name);
        goto error;
    }

    if (!ov_format_registry_register_type(parameter.name, parameter.handler,
                                          reg->format_handler)) {

        ov_log_error("%s failed to register as format", parameter.name);

        // the format replaced stays as it was
        if (replaced) {
            ov_format_registry_register_type(parameter.name, replaced->handler,
                                             reg->format_handler);
        }

        goto error;
    }

    /* Here we will work in override mode and support the latest added
     * format desc parser. */

    if (replaced) {

        ov_log_debug("%s already registered as format - overriding",
                     parameter.name);
    }

    /* Prepare all allocations BEFORE mutating reg->extensions or reg->format
     * so an OOM cannot leave the registry half-updated with deleted extensions. */

    key = strndup(parameter.name, OV_FILE_FORMAT_PARAMETER_NAME_MAX + 1);
    val = calloc(1, sizeof(ov_file_format_parameter));

    if ((0 == key) || (0 == val))
        goto error_restore_handler;

    *val = parameter;

    char **ext_keys = NULL;
    size_t ext_count = 0;

    if (file_extension_size > 0) {
        ext_keys = calloc(file_extension_size, sizeof(char *));
        if (!ext_keys)
            goto error_restore_handler;

        for (size_t i = 0; i < file_extension_size; i++) {

            if (0 == file_extension_array[i])
                break;

            char const *name = file_extension_array[i];

            if (name[0] == '.') {

                ov_log_debug("%s starts with . (dot) - ignoring as extension",
                             name);

                continue;
            }

            char *ek = strndup(name, OV_FILE_EXT_STRING_MAX);
            if (!ek)
                goto error_ext_keys;

            for (size_t k = 0; 0 != ek[k]; k++) {

                if (isalpha((unsigned char)ek[k]))
                    ek[k] = (char)(tolower((unsigned char)ek[k]));
            }

            ext_keys[ext_count++] = ek;
        }
    }

    if (!ov_dict_set(reg->format, key, val, 0))
        goto error_ext_keys;

    /* Key and value are of reg->format from here on.
     *
     * The pointer of val is set in two independent dicts: this enables fast
     * access to ov_file_format_parameter over either the name OR some file
     * extension, but reg->format MUST be valid as long as reg->extensions
     * is. That is why ov_file_format_registry is private only. */

    ov_file_format_parameter *registered = val;
    key = 0;
    val = 0;

    /* Drop stale extension mappings only after the replacement parameter is
     * safely stored in reg->format. */
    forget_extensions_of(reg->extensions, replaced);

    for (size_t i = 0; i < ext_count; i++) {

        if (ov_dict_is_set(reg->extensions, ext_keys[i])) {

            ov_log_debug("%s already registered as extension - overriding",
                         ext_keys[i]);
        }

        if (!ov_dict_set(reg->extensions, ext_keys[i], registered, 0)) {
            for (size_t j = i; j < ext_count; j++)
                free(ext_keys[j]);
            free(ext_keys);
            goto error;
        }

        ext_keys[i] = NULL;
    }

    free(ext_keys);
    return true;

error_ext_keys:

    for (size_t i = 0; i < ext_count; i++)
        free(ext_keys[i]);
    free(ext_keys);

error_restore_handler:

    ov_format_registry_unregister_type(parameter.name, 0, reg->format_handler);
    if (replaced) {
        ov_format_registry_register_type(parameter.name, replaced->handler,
                                         reg->format_handler);
    }

error:

    key = ov_data_pointer_free(key);
    val = ov_data_pointer_free(val);

    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_file_format_free_registry(ov_file_format_registry **registry) {

    if (!registry)
        return true;

    if (!*registry)
        return true;

    if (!ov_file_format_registry_cast(*registry))
        return false;

    ov_file_format_registry *reg = *registry;
    *registry = NULL;

    OV_ASSERT(NULL == free_registry(reg));
    return true;
}

/*----------------------------------------------------------------------------*/

const ov_file_format_parameter *
ov_file_format_get(const ov_file_format_registry *registry, const char *name) {

    if (!registry || !name)
        return NULL;

    return (const ov_file_format_parameter *)ov_dict_get(registry->format,
                                                         name);
}

/*----------------------------------------------------------------------------*/

const ov_file_format_parameter *
ov_file_format_get_ext(const ov_file_format_registry *registry,
                       const char *name) {

    if (!registry || !name)
        return NULL;

    const ov_file_format_parameter *found =
        ov_dict_get(registry->extensions, name);

    if (found)
        return found;

    // FILE.WAV is the same as file.wav
    char lower[OV_FILE_EXT_STRING_MAX] = {0};
    size_t len = strlen(name);

    if (len >= sizeof(lower))
        return NULL;

    for (size_t i = 0; i < len; i++)
        lower[i] = (char)tolower((unsigned char)name[i]);

    return ov_dict_get(registry->extensions, lower);
}

/*----------------------------------------------------------------------------*/

ov_file_format_desc
ov_file_format_get_desc(const ov_file_format_registry *registry,
                        const char *restrict path) {

    ov_file_format_desc format = (ov_file_format_desc){0};

    format.desc = ov_file_desc_from_path(path);
    if (-1 == format.desc.bytes)
        goto error;

    if (0 == format.desc.ext[0][0]) {

        /* Some file request at path without any file extension */

    } else {

        const ov_file_format_parameter *para =
            ov_file_format_get_ext(registry, format.desc.ext[0]);

        if (!para) {

            /* Some unregistered extension used */

        } else if (0 == para->mime[0]) {

            /* No MIME type used during registration */

        } else {

            /* Copy MIME type */
            // format is zeroed: the string ends in any case
            snprintf(format.mime, sizeof(format.mime), "%s", para->mime);
        }
    }

    return format;

error:
    return (ov_file_format_desc){.desc.bytes = -1};
}

/*----------------------------------------------------------------------------*/

static bool check_is_json_string(size_t index, ov_value *val, void *data) {
    UNUSED(index);

    if (ov_value_is_string(val))
        return true;

    ov_log_error("NOT a json string");
    if (data) { /* unused */
    };
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_mime_object(void *val) {

    if (!ov_value_is_object(val)) {
        ov_log_error("... pair content not object");
        goto error;
    }

    size_t count = ov_value_object_count(val);

    if (2 != count) {
        ov_log_error("... pair expected 2 keys | %zu keys present", count);
        goto error;
    }

    ov_value *value = ov_value_object_get(val, OV_KEY_MIME);

    if (!value || !ov_value_is_string(value)) {
        ov_log_error("... pair content %s not string or not set", OV_KEY_MIME);
        goto error;
    }

    value = ov_value_object_get(val, OV_KEY_EXTENSION);

    if (!value || !ov_value_is_array(value)) {
        ov_log_error("... pair content %s not array or not set",
                     OV_KEY_EXTENSION);
        goto error;
    }

    if (!ov_value_array_for_each(value, NULL, check_is_json_string)) {
        ov_log_error("... pair content %s content failure", OV_KEY_EXTENSION);
        goto error;
    }

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_pairs(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    if (data) { /* unused */
    }

    if (!check_mime_object(val)) {
        ov_log_error("Failure in pair %s", (char *)key);
        return false;
    }

    /* What register_pairs() requires: an empty array is refused here, not
     * when the formats are registered - after the formats before it are
     * registered. (ov_file_format_register_values_from_value accepts
     * one, the extensions are optional for ov_file_format_register) */

    size_t extensions =
        ov_value_array_count(ov_value_object_get(val, OV_KEY_EXTENSION));

    if ((1 > extensions) || (255 < extensions)) {
        ov_log_error("Failure in pair %s: %zu extensions, 1 to 255 required",
                     (char *)key, extensions);
        return false;
    }

    // ... and what ov_file_format_register() requires of the lengths

    const char *mime =
        ov_value_get_string(ov_value_object_get(val, OV_KEY_MIME));

    if ((0 == key[0]) || (OV_FORMAT_TYPE_MAX_STR_LEN < strlen(key)) ||
        (mime && (OV_FILE_FORMAT_MIME_MAX <= strlen(mime)))) {
        ov_log_error("Failure in pair %s: no name, or name or mime too long",
                     (char *)key);
        return false;
    }

    for (size_t i = 0; i < extensions; i++) {

        const char *ext = ov_value_get_string(
            ov_value_array_get(ov_value_object_get(val, OV_KEY_EXTENSION), i));

        if (!ext || (OV_FILE_EXT_STRING_MAX <= strlen(ext))) {
            ov_log_error("Failure in pair %s: extension %zu is no string or "
                         "too long",
                         (char *)key, i);
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_file_format_register_values_from_value(
    const ov_value *input, const char *name,
    ov_file_format_parameter *parameter, size_t *size, char *array[]) {

    if (!input || !size || !array || !parameter)
        goto error;

    /* Use desired input data */

    const ov_value *data = ov_value_object_get(input, name);
    if (!data)
        data = input;

    if (!check_mime_object((void *)data))
        goto error;

    const char *mime =
        ov_value_get_string(ov_value_object_get(data, OV_KEY_MIME));
    if (!mime)
        goto error;

    memset(parameter->mime, 0, OV_FILE_FORMAT_MIME_MAX);
    memset(parameter->name, 0, OV_FILE_FORMAT_TYPE_NAME_MAX);

    // ">=": a string of the maximum length would be cut by the snprintf
    if (strlen(mime) >= OV_FILE_FORMAT_MIME_MAX)
        goto error;

    int r = snprintf(parameter->mime, OV_FILE_FORMAT_MIME_MAX, "%s", mime);
    if ((r <= 0) || ((size_t)r >= OV_FILE_FORMAT_MIME_MAX))
        goto error;

    if (name) {

        if (strlen(name) >= OV_FILE_FORMAT_TYPE_NAME_MAX)
            goto error;

        r = snprintf(parameter->name, OV_FILE_FORMAT_TYPE_NAME_MAX, "%s", name);
        if ((r <= 0) || ((size_t)r >= OV_FILE_FORMAT_TYPE_NAME_MAX))
            goto error;
    }

    ov_value *arr = ov_value_object_get(data, OV_KEY_EXTENSION);

    size_t count = ov_value_array_count(arr);

    if (*size < count)
        goto error;

    *size = count;

    for (size_t i = 0; i < count; i++) {
        array[i] = (char *)ov_value_get_string(ov_value_array_get(arr, i));
        if (NULL == array[i])
            goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *
ov_file_format_register_values_to_value(ov_file_format_parameter parameter,
                                       size_t size, char const *array[]) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *arr = NULL;

    if ((0 == size) || (!array))
        goto error;

    out = ov_value_object();
    if (!out)
        goto error;

    val = ov_value_array();
    if (!val)
        goto error;

    if (!ov_value_object_set(out, OV_KEY_EXTENSION, val))
        goto error;

    arr = val;
    val = NULL;

    if (0 != parameter.mime[0]) {

        val = ov_value_string(parameter.mime);

        if (!ov_value_object_set(out, OV_KEY_MIME, val))
            goto error;
    }

    for (size_t i = 0; i < size; i++) {

        if (array[i] == 0)
            break;

        val = ov_value_string(array[i]);
        if (!ov_value_array_push(arr, val))
            goto error;
    }

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool validate_file_content_is_mime_format(const char *key, ov_value *val,
                                                 void *data) {

    if (!key)
        return true;

    /* INPUT will be:
     *
     *  key = filename
     *  val = {
     *          "format1" : {
     *              "mime" : "<mine>",
     *              "extension" : [ ... ]
     *          },
     *          "format2" : { ... },
     *          "format3" : { ... }
     *  }
     */

    if (!ov_value_object_for_each(val, NULL, check_pairs))
        goto error;

    return true;
error:
    if (key)
        ov_log_error("Failure in file %s", (char *)key);

    if (data) { /* ignore */
    };
    return false;
}

/*----------------------------------------------------------------------------*/

static bool register_pairs(const char *key, ov_value *val, void *data) {

    /* INPUT will be:
     *
     *  key = formatname
     *  val = {
     *      "mime" : "<mine>",
     *      "extension" : [ ... ]
     *  }
     */

    if (!key)
        return true;

    if (!data) {
        OV_ASSERT(data);
        ov_log_error("Register pairs without registry");
        return false;
    }

    const char *name = (char *)key;
    const char *mime = ov_value_get_string(ov_value_object_get(val, OV_KEY_MIME));
    if (!mime) {
        ov_log_error("Failure %s key %s not string", name, OV_KEY_MIME);
        return false;
    }

    ov_value *arr = ov_value_object_get(val, OV_KEY_EXTENSION);

    size_t size = ov_value_array_count(arr);

    // the array is on the stack, and one of 0 items is no array
    if ((size < 1) || (size > 255)) {
        ov_log_error("Failed to register %s: %zu extensions", name, size);
        return false;
    }

    char const *items[size];

    for (size_t i = 0; i < size; i++) {
        items[i] = (char *)ov_value_get_string(ov_value_array_get(arr, i));
        if (NULL == items[i])
            goto error;
    }

    ov_file_format_parameter param = {0};

    if (strlen(name) >= OV_FILE_FORMAT_TYPE_NAME_MAX) {
        ov_log_error("%s to long", name);
        goto error;
    }

    if (strlen(mime) >= OV_FILE_FORMAT_MIME_MAX) {
        ov_log_error("%s to long", mime);
        goto error;
    }

    if (!strncat(param.name, name, OV_FILE_FORMAT_TYPE_NAME_MAX - 1)) {
        ov_log_error("Failed to set name %s", name);
        goto error;
    }

    if (!strncat(param.mime, mime, OV_FILE_FORMAT_MIME_MAX - 1)) {
        ov_log_error("Failed to set mime %s", mime);
        goto error;
    }

    if (!ov_file_format_register((ov_file_format_registry **)data, param, size,
                                 items))
        goto error;

    // ov_log_debug("registered format |%s|\n", name);
    return true;
error:
    if (key)
        ov_log_error("Failed to register %s", (char *)key);

    return false;
}

/*----------------------------------------------------------------------------*/

static bool register_file_content(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    if (!val || !data)
        return false;

    /* INPUT will be:
     *
     *  key = filename
     *  val = {
     *          "format1" : {
     *              "mime" : "<mine>",
     *              "extension" : [ ... ]
     *          },
     *          "format2" : { ... },
     *          "format3" : { ... }
     *  }
     */

    return ov_value_object_for_each(val, data, register_pairs);
}

/*----------------------------------------------------------------------------*/

static ov_value *read_json_dir(const char *path, const char *ext) {

    if (!path)
        return NULL;

    DIR *dir = opendir(path);
    if (!dir)
        return NULL;

    ov_value *out = ov_value_object();
    if (!out) {
        closedir(dir);
        return NULL;
    }

    size_t ext_len = ext ? strlen(ext) : 0;
    struct dirent *de = NULL;

    /* A file which is there but cannot be read is an error, as one with a wrong
     * content is: formats must not be missing without a word. */

    while (errno = 0, (de = readdir(dir)) != NULL) {

        if (de->d_name[0] == '.')
            continue;

        size_t nlen = strlen(de->d_name);
        if (ext_len > 0) {
            if (nlen <= ext_len + 1 ||
                de->d_name[nlen - ext_len - 1] != '.' ||
                0 != strcmp(de->d_name + nlen - ext_len, ext)) {
                continue;
            }
        }

        char full[PATH_MAX] = {0};
        int r = snprintf(full, sizeof(full), "%s/%s", path, de->d_name);
        if (r <= 0 || (size_t)r >= sizeof(full)) {
            ov_log_error("path of %s is too long", de->d_name);
            goto error;
        }

        struct stat st = {0};
        if (0 != stat(full, &st)) {
            char errbuf[128] = {0};
            ov_log_error("could not read %s: %s", full,
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            goto error;
        }

        if (!S_ISREG(st.st_mode))
            continue;

        ov_value_error err = {0};
        ov_value *v =
            ov_value_json_read_file(full, ov_value_config_default(), &err);

        /* As for one with a wrong content: an error, not left out without a
         * word */

        if (!v || !ov_value_object_set(out, de->d_name, v)) {

            ov_log_error("could not read %s: %s (line %zu column %zu)", full,
                         v ? "out of memory" : err.message, err.line,
                         err.column);
            ov_value_free(v);
            goto error;
        }
    }

    if (0 != errno) {
        char errbuf[128] = {0};
        ov_log_error("could not read %s: %s", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto error;
    }

    closedir(dir);

    if (0 == ov_value_object_count(out))
        out = ov_value_free(out);

    return out;

error:
    ov_value_free(out);
    closedir(dir);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_file_format_register_from_json_from_path(
    ov_file_format_registry **registry, const char *restrict path,
    const char *ext) {

    ov_value *data = NULL;

    if (!registry || !path)
        goto error;

    data = read_json_dir(path, ext);
    if (!data) {
        ov_log_error("Could not read JSON at %s ext %s", path,
                     OV_OR_DEFAULT(ext, ""));
        goto error;
    }

    if (!ov_value_object_for_each(data, NULL,
                                  validate_file_content_is_mime_format)) {
        ov_log_error("Validate file content failed for %s | %s", path,
                     OV_OR_DEFAULT(ext, ""));
        goto error;
    }

    if (!ov_value_object_for_each(data, registry, register_file_content)) {
        ov_log_error("Register file content failed for %s | %s", path,
                     OV_OR_DEFAULT(ext, ""));
        goto error;
    }

    ov_value_free(data);

    ov_log_debug("registered formats with ext |%s| from path |%s|\n",
                 OV_OR_DEFAULT(ext, ""), path);
    return true;
error:
    ov_value_free(data);
    return false;
}

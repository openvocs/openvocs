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
        @file           ov_value_conformance.c

        Decoder of the conformance tests (see run.sh):

            ov_value_conformance toml <file>    tagged JSON of toml-test
            ov_value_conformance yaml <file>    JSON of the documents, one
                                                line each

        Exit 1 if ov_value refuses the file.

        ------------------------------------------------------------------------
*/
#include <ov_value/ov_value.h>
#include <ov_xml/ov_xml.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

static char *read_file(const char *path, size_t *size) {

    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;

    char *data = NULL;
    size_t len = 0, cap = 0;
    char chunk[4096];
    size_t n = 0;

    while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        if (len + n + 1 > cap) {
            cap = 2 * (len + n + 1);
            char *grown = realloc(data, cap);
            if (!grown) {
                free(data);
                fclose(f);
                return NULL;
            }
            data = grown;
        }
        memcpy(data + len, chunk, n);
        len += n;
    }

    fclose(f);

    if (!data)
        data = calloc(1, 1);
    if (data)
        data[len] = 0;
    *size = len;
    return data;
}

/*----------------------------------------------------------------------------*/

static void print_string(const char *s, size_t len) {

    ov_value *str = ov_value_string_len(s, len);
    char *out = ov_value_json_encode(str);
    fputs(out ? out : "\"\"", stdout);
    free(out);
    ov_value_free(str);
}

/*----------------------------------------------------------------------------*/

static void print_tagged(const ov_value *v);

static bool print_entry(const char *key, ov_value *value, void *data) {

    bool *first = data;
    if (!*first)
        fputc(',', stdout);
    *first = false;
    print_string(key, strlen(key));
    fputc(':', stdout);
    print_tagged(value);
    return true;
}

static bool print_item(size_t index, ov_value *item, void *data) {

    (void)data;
    if (index > 0)
        fputc(',', stdout);
    print_tagged(item);
    return true;
}

/* {"type": "<type>", "value": "<text>"} for each scalar (toml-test) */
static void print_tagged(const ov_value *v) {

    char num[64];

    switch (ov_value_get_type(v)) {

    case OV_VALUE_OBJECT: {
        bool first = true;
        fputc('{', stdout);
        ov_value_object_for_each(v, &first, print_entry);
        fputc('}', stdout);
        break;
    }

    case OV_VALUE_ARRAY:
        fputc('[', stdout);
        ov_value_array_for_each(v, NULL, print_item);
        fputc(']', stdout);
        break;

    case OV_VALUE_STRING: {
        const char *s = ov_value_get_string(v);
        fputs("{\"type\":\"string\",\"value\":", stdout);
        print_string(s, ov_value_get_string_len(v));
        fputc('}', stdout);
        break;
    }

    case OV_VALUE_INT:
        printf("{\"type\":\"integer\",\"value\":\"%lld\"}",
               (long long)ov_value_get_int(v));
        break;

    case OV_VALUE_DOUBLE: {
        double d = ov_value_get_double(v);
        if (isnan(d))
            snprintf(num, sizeof(num), "nan");
        else if (isinf(d))
            snprintf(num, sizeof(num), d < 0 ? "-inf" : "inf");
        else
            snprintf(num, sizeof(num), "%.17g", d);
        printf("{\"type\":\"float\",\"value\":\"%s\"}", num);
        break;
    }

    case OV_VALUE_BOOL:
        printf("{\"type\":\"bool\",\"value\":\"%s\"}",
               ov_value_get_bool(v) ? "true" : "false");
        break;

    default:
        fputs("{\"type\":\"null\",\"value\":\"\"}", stdout);
        break;
    }
}

/*----------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    if (argc != 3) {
        fprintf(stderr, "usage: %s toml|yaml|json|cbor|xml <file>\n", argv[0]);
        return 2;
    }

    size_t size = 0;
    char *data = read_file(argv[2], &size);
    if (!data) {
        perror(argv[2]);
        return 2;
    }

    ov_value_error err = {0};
    ov_value_config cfg = ov_value_config_default();
    int rc = 1;

    if (0 == strcmp(argv[1], "toml")) {

        ov_value *v = ov_value_toml_parse(data, size, cfg, &err);
        if (v) {
            print_tagged(v);
            fputc('\n', stdout);
            rc = 0;
        }
        ov_value_free(v);

    } else if (0 == strcmp(argv[1], "yaml")) {

        /* all documents of the stream, as an array */
        ov_value *v = ov_value_yaml_parse_stream(data, size, cfg, &err);
        if (v) {
            for (size_t i = 0; i < ov_value_array_count(v); i++) {
                char *json = ov_value_json_encode(ov_value_array_get(v, i));
                puts(json ? json : "");
                free(json);
            }
            rc = 0;
        }
        ov_value_free(v);

    } else if (0 == strcmp(argv[1], "json")) {

        ov_value *v = ov_value_json_parse(data, size, cfg, &err);
        if (v) {
            char *json = ov_value_json_encode(v);
            puts(json ? json : "");
            free(json);
            rc = 0;
        }
        ov_value_free(v);

    } else if (0 == strcmp(argv[1], "cbor")) {

        size_t consumed = 0;
        ov_value *v = ov_value_cbor_parse((const uint8_t *)data, size, cfg,
                                          &consumed, &err);
        if (v && (consumed == size)) {
            char *json = ov_value_json_encode(v);
            puts(json ? json : "");
            free(json);
            rc = 0;
        }
        ov_value_free(v);

    } else if (0 == strcmp(argv[1], "xml")) {

        ov_xml_error xerr = {0};
        ov_xml_node *doc =
            ov_xml_parse(data, size, ov_xml_config_default(), &xerr);
        if (doc) {
            char *out = ov_xml_encode(doc);
            if (out) {
                puts(out);
                free(out);
                rc = 0;
            }
            ov_xml_node_free(doc);
        } else {
            snprintf(err.message, sizeof(err.message), "%s", xerr.message);
        }

    } else {
        fprintf(stderr, "unknown format %s\n", argv[1]);
        rc = 2;
    }

    if (1 == rc)
        fprintf(stderr, "refused: %s\n", err.message);

    free(data);
    return rc;
}

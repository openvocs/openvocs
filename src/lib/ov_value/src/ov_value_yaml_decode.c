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
        @file           ov_value_yaml_decode.c
        @author         Markus Töpfer

        @date           2026-12-09

        @ingroup        ov_value

        @brief          YAML 1.2 collection, anchor/alias, directive, document and stream decoder.

        ------------------------------------------------------------------------
*/
#include "ov_value_yaml_internal.h"

static bool skip_block_trivia(YamlParser *p) {

    while (!at_end(p)) {
        if (p->col == 0) {
            size_t saved_pos = p->pos;
            size_t saved_line = p->line;
            bool saw_tab = false;

            while (!at_end(p) && is_blank(peek(p))) {
                if (peek(p) == '\t')
                    saw_tab = true;
                advance(p);
            }

            if (at_end(p))
                return true;
            if (is_break(peek(p))) {
                advance(p);
                continue;
            }
            if (peek(p) == '#') {
                skip_to_eol(p);
                if (!at_end(p))
                    advance(p);
                continue;
            }
            if (saw_tab) {
                p->pos = saved_pos;
                p->line = saved_line;
                p->col = 0;
                yaml_error(p, OV_VALUE_ERR_INDENTATION,
                           "Tab characters are forbidden for block indentation");
                return false;
            }
            return true;
        } else {
            bool saw_blank = is_blank(peek(p));
            skip_blanks(p);
            if (at_end(p))
                return true;
            if (peek(p) == '#') {
                if (!saw_blank && !has_preceding_ws(p)) {
                    yaml_error(p, OV_VALUE_ERR_SYNTAX,
                               "Comment requires preceding whitespace");
                    return false;
                }
                skip_to_eol(p);
                if (!at_end(p))
                    advance(p);
                continue;
            }
            if (is_break(peek(p))) {
                advance(p);
                continue;
            }
            return true;
        }
    }
    return true;
}

static bool skip_flow_ws(YamlParser *p, int min_indent) {
    while (!at_end(p)) {
        uint8_t c = peek(p);
        if (is_blank(c)) {
            advance(p);
        } else if (is_break(c)) {
            advance(p);
            if (at_end(p))
                break;
            if (at_doc_boundary(p)) {
                yaml_error(p, OV_VALUE_ERR_SYNTAX,
                           "Document marker inside flow collection");
                return false;
            }
            size_t spaces = 0;
            while (p->pos + spaces < p->len && p->buf[p->pos + spaces] == ' ')
                spaces++;
            size_t blanks = spaces;
            while (p->pos + blanks < p->len &&
                   is_blank(p->buf[p->pos + blanks]))
                blanks++;
            size_t after = p->pos + blanks;
            if (after < p->len && !is_break(p->buf[after]) &&
                p->buf[after] != '#') {
                if (min_indent >= 0 && (int)spaces <= min_indent) {
                    yaml_error(p, OV_VALUE_ERR_INDENTATION,
                               "Insufficient indentation in flow collection");
                    return false;
                }
            }
            advance_n(p, blanks);
        } else if (c == '#') {
            if (!has_preceding_ws(p)) {
                yaml_error(p, OV_VALUE_ERR_SYNTAX,
                           "Comment in flow context requires preceding whitespace");
                return false;
            }
            skip_to_eol(p);
        } else {
            break;
        }
    }
    return true;
}

static bool consume_line_tail(YamlParser *p, const char *ctx) {
    bool saw_blank = (!at_end(p) && is_blank(peek(p)));
    skip_blanks(p);
    if (!at_end(p) && peek(p) == '#') {
        if (!saw_blank && !has_preceding_ws(p)) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Comment after %s requires preceding whitespace", ctx);
            return false;
        }
        skip_to_eol(p);
    }
    if (!at_end(p) && !is_break(peek(p))) {
        yaml_error(p, OV_VALUE_ERR_SYNTAX, "Trailing content after %s", ctx);
        return false;
    }
    return true;
}


static ov_value *clone_counted(YamlParser *p, const ov_value *src) {

    /* The node limit alone does not bound memory: one node can carry a
     * string of max_string_length bytes, and every alias, merge and anchor
     * copies it again (alias bombs). All data copied this way counts against
     * max_input_size, the expanded document cannot get larger than an input
     * that is allowed. */
    size_t budget = p->cfg.limits.max_input_size;
    size_t left = (p->cloned_bytes < budget) ? budget - p->cloned_bytes : 0;
    size_t bytes = ov_value_data_size(src, left);
    if (bytes > left) {
        yaml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "YAML alias/merge expansion exceeded %zu bytes", budget);
        return NULL;
    }
    p->cloned_bytes += bytes;

    if (p->depth >= p->cfg.limits.max_depth) {
        if (OV_VALUE_ARRAY == src->type || OV_VALUE_OBJECT == src->type) {
            yaml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                       "YAML alias/merge expansion exceeded max depth (%zu)",
                       p->cfg.limits.max_depth);
            return NULL;
        }
    }

    size_t remaining_depth =
        (p->depth < p->cfg.limits.max_depth)
            ? (p->cfg.limits.max_depth - p->depth)
            : 1;

    bool limit_hit = false;
    ov_value *copy = ov_value_clone_counted(
        src, &p->node_count, p->cfg.limits.max_nodes, remaining_depth,
        &limit_hit);
    if (!copy) {
        if (limit_hit)
            yaml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                       "YAML alias/merge expansion exceeded limits");
        else
            yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory cloning value");
    }
    return copy;
}

static bool register_anchor(YamlParser *p, const char *name,
                            const ov_value *val) {

    if (!name || !val)
        return true;

    if (!p->anchors) {
        ov_dict_config dcfg = ov_dict_string_key_config(32);
        dcfg.value.data_function.free = ov_value_free;
        p->anchors = ov_dict_create(dcfg);
        if (!p->anchors) {
            yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
            return false;
        }
    }

    ov_value *copy = clone_counted(p, val);
    if (!copy)
        return false;

    char *key = ov_string_dup(name);
    if (!key || !ov_dict_set(p->anchors, key, copy, NULL)) {
        free(key);
        ov_value_free(copy);
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory registering anchor");
        return false;
    }
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ANCHORS, ALIASES, TAGS, MERGE, COLLECTIONS
 *
 *      ------------------------------------------------------------------------
 */

static char *parse_anchor_name(YamlParser *p) {

    size_t start = p->pos;
    while (!at_end(p)) {
        uint8_t c = peek(p);
        if (is_blank(c) || is_break(c) || is_flow_ind(c))
            break;
        advance(p);
    }
    size_t n = p->pos - start;
    if (0 == n) {
        yaml_error(p, OV_VALUE_ERR_SYNTAX, "Empty anchor/alias name");
        return NULL;
    }
    char *s = malloc(n + 1u);
    if (!s) {
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }
    memcpy(s, p->buf + start, n);
    s[n] = '\0';
    return s;
}

static bool parse_tag(YamlParser *p, YamlTag *out_tag, bool in_flow) {

    size_t start = p->pos;
    while (!at_end(p)) {
        uint8_t c = peek(p);
        if (is_blank(c) || is_break(c) || (in_flow && is_flow_ind(c)))
            break;
        advance(p);
    }
    size_t n = p->pos - start;
    const char *t = (const char *)(p->buf + start);

    if (n == 5 && 0 == memcmp(t, "!!str", 5)) {
        *out_tag = TAG_STR;
        return true;
    }
    if (n == 5 && 0 == memcmp(t, "!!int", 5)) {
        *out_tag = TAG_INT;
        return true;
    }
    if (n == 7 && 0 == memcmp(t, "!!float", 7)) {
        *out_tag = TAG_FLOAT;
        return true;
    }
    if (n == 6 && 0 == memcmp(t, "!!bool", 6)) {
        *out_tag = TAG_BOOL;
        return true;
    }
    if (n == 6 && 0 == memcmp(t, "!!null", 6)) {
        *out_tag = TAG_NULL;
        return true;
    }
    if (n == 5 && 0 == memcmp(t, "!!map", 5)) {
        *out_tag = TAG_MAP;
        return true;
    }
    if (n == 5 && 0 == memcmp(t, "!!seq", 5)) {
        *out_tag = TAG_SEQ;
        return true;
    }

    yaml_error(p, OV_VALUE_ERR_UNSUPPORTED_TAG, "Unsupported YAML tag '%.*s'",
               (int)n, t);
    return false;
}

static bool parse_props(YamlParser *p, YamlProps *props, bool in_flow,
                        int min_indent) {

    props->anchor = NULL;
    props->tag = TAG_NONE;

    for (int i = 0; i < 2 && !at_end(p); i++) {
        if (peek(p) == '&' && !props->anchor) {
            advance(p);
            props->anchor = parse_anchor_name(p);
            if (!props->anchor)
                return false;
            if (in_flow) {
                if (!skip_flow_ws(p, min_indent)) {
                    free(props->anchor);
                    props->anchor = NULL;
                    return false;
                }
            } else {
                skip_blanks(p);
            }
        } else if (peek(p) == '!' && props->tag == TAG_NONE) {
            if (!parse_tag(p, &props->tag, in_flow)) {
                free(props->anchor);
                props->anchor = NULL;
                return false;
            }
            if (in_flow) {
                if (!skip_flow_ws(p, min_indent)) {
                    free(props->anchor);
                    props->anchor = NULL;
                    return false;
                }
            } else {
                skip_blanks(p);
            }
        } else {
            break;
        }
    }
    return true;
}

static ov_value *resolve_alias(YamlParser *p) {

    advance(p); /* '*' */
    char *name = parse_anchor_name(p);
    if (!name)
        return NULL;

    if (p->alias_expansions >= p->cfg.limits.max_alias_expansions) {
        free(name);
        yaml_error(p, OV_VALUE_ERR_LIMIT_EXCEEDED,
                   "Maximum YAML alias expansions (%zu) exceeded",
                   p->cfg.limits.max_alias_expansions);
        return NULL;
    }
    p->alias_expansions++;

    ov_value *target = p->anchors ? ov_dict_get(p->anchors, name) : NULL;
    if (!target) {
        yaml_error(p, OV_VALUE_ERR_UNKNOWN_ANCHOR, "Unknown YAML alias '*%s'",
                   name);
        free(name);
        return NULL;
    }
    free(name);
    return clone_counted(p, target);
}

static bool apply_merge(YamlParser *p, ov_value *target, const ov_value *mv) {

    if (OV_VALUE_OBJECT == mv->type) {
        for (uint32_t i = 0; i < mv->size; i++) {
            const OvValueEntry *e = &mv->as.obj.entries[i];
            if (ov_value_object_get_len(target, e->key, e->key_len))
                continue;
            ov_value *copy = clone_counted(p, e->val);
            if (!copy)
                return false;
            if (!ov_value_object_set_len(target, e->key, e->key_len, copy)) {
                ov_value_free(copy);
                yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                return false;
            }
        }
        return true;
    }

    if (OV_VALUE_ARRAY == mv->type) {
        for (uint32_t i = 0; i < mv->size; i++) {
            const ov_value *item = mv->as.arr.items[i];
            if (OV_VALUE_OBJECT != item->type) {
                yaml_error(p, OV_VALUE_ERR_SYNTAX,
                           "Merge key '<<' sequence must contain only mappings");
                return false;
            }
            if (!apply_merge(p, target, item))
                return false;
        }
        return true;
    }

    yaml_error(p, OV_VALUE_ERR_SYNTAX,
               "Merge key '<<' requires mapping or sequence of mappings");
    return false;
}

static ov_value *parse_flow_node(YamlParser *p, int min_indent);
static ov_value *parse_block_node(YamlParser *p, int min_indent,
                                  bool allow_seq_at_min,
                                  bool allow_block_coll);

static ov_value *parse_flow_sequence(YamlParser *p, int min_indent) {

    if (!enter_depth(p))
        return NULL;
    if (!count_node(p)) {
        leave_depth(p);
        return NULL;
    }
    advance(p); /* '[' */

    ov_value *arr = ov_value_array();
    if (!arr) {
        leave_depth(p);
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    if (!skip_flow_ws(p, min_indent))
        goto fail;
    if (!at_end(p) && peek(p) == ']') {
        advance(p);
        leave_depth(p);
        return arr;
    }

    while (!at_end(p)) {
        if (peek(p) == ',') {
            yaml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Unexpected ',' in flow sequence");
            goto fail;
        }

        ov_value *item = NULL;
        /* YAML 1.2 single-pair mapping with empty key inside flow sequence:
         * [ : value ] */
        if (peek(p) == ':' &&
            (is_ws_or_eof(p, 1) || is_flow_ind(peek_at(p, 1)))) {
            if (!enter_depth(p))
                goto fail;
            advance(p);
            if (!skip_flow_ws(p, min_indent)) {
                leave_depth(p);
                goto fail;
            }
            ov_value *val = NULL;
            if (!at_end(p) && (peek(p) == ',' || peek(p) == ']')) {
                if (!count_node(p)) {
                    leave_depth(p);
                    goto fail;
                }
                val = ov_value_null();
            } else {
                val = parse_flow_node(p, min_indent);
                if (!val) {
                    leave_depth(p);
                    goto fail;
                }
            }
            if (!count_node(p)) {
                ov_value_free(val);
                leave_depth(p);
                goto fail;
            }
            item = ov_value_object();
            if (!item || !ov_value_object_set_len(item, "", 0, val)) {
                ov_value_free(val);
                ov_value_free(item);
                yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                leave_depth(p);
                goto fail;
            }
            leave_depth(p);
        } else {
            uint8_t first_ch = peek(p);
            size_t item_start_line = p->line;
            bool allow_adj_colon =
                (first_ch == '"' || first_ch == '\'');
            /* A plain scalar: its text is the key of a pair, as in a flow
             * mapping, also if it resolved to no string (1, true, ~) */
            bool plain = !strchr("[{\"'*&!", first_ch);
            size_t item_start = p->pos;
            item = parse_flow_node(p, min_indent);
            if (!item)
                goto fail;
            size_t item_end = p->pos;
            if (!skip_flow_ws(p, min_indent)) {
                ov_value_free(item);
                goto fail;
            }
            /* YAML 1.2 single-pair implicit mapping inside flow sequence:
             * [ key: value ] (key and ':' must be on the same line) */
            if (!at_end(p) && peek(p) == ':' &&
                p->line == item_start_line &&
                (allow_adj_colon || is_ws_or_eof(p, 1) ||
                 is_flow_ind(peek_at(p, 1))) &&
                ((item->type == OV_VALUE_STRING) ||
                 (plain && ((item->type == OV_VALUE_NULL) ||
                            (item->type == OV_VALUE_BOOL) ||
                            (item->type == OV_VALUE_INT) ||
                            (item->type == OV_VALUE_DOUBLE))))) {
                if (!enter_depth(p)) {
                    ov_value_free(item);
                    goto fail;
                }
                const char *kstr = ov_value_get_string(item);
                size_t klen = ov_value_get_string_len(item);
                if (item->type != OV_VALUE_STRING) {
                    // one line (see above), the blanks behind are no part
                    while ((item_end > item_start) &&
                           is_blank(p->buf[item_end - 1]))
                        item_end--;
                    kstr = (const char *)p->buf + item_start;
                    klen = item_end - item_start;
                }
                char *key_copy = malloc(klen + 1u);
                if (!key_copy) {
                    ov_value_free(item);
                    yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                    leave_depth(p);
                    goto fail;
                }
                if (klen > 0)
                    memcpy(key_copy, kstr, klen);
                key_copy[klen] = '\0';
                ov_value_free(item);
                item = NULL;

                advance(p); /* ':' */
                if (!skip_flow_ws(p, min_indent)) {
                    free(key_copy);
                    leave_depth(p);
                    goto fail;
                }
                ov_value *val = NULL;
                if (!at_end(p) && (peek(p) == ',' || peek(p) == ']')) {
                    if (!count_node(p)) {
                        free(key_copy);
                        leave_depth(p);
                        goto fail;
                    }
                    val = ov_value_null();
                } else {
                    val = parse_flow_node(p, min_indent);
                    if (!val) {
                        free(key_copy);
                        leave_depth(p);
                        goto fail;
                    }
                }
                if (!count_node(p)) {
                    free(key_copy);
                    ov_value_free(val);
                    leave_depth(p);
                    goto fail;
                }
                item = ov_value_object();
                if (!item ||
                    !ov_value_object_set_len(item, key_copy, klen, val)) {
                    free(key_copy);
                    ov_value_free(val);
                    ov_value_free(item);
                    yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                    leave_depth(p);
                    goto fail;
                }
                free(key_copy);
                leave_depth(p);
            }
        }

        if (!ov_value_array_push(arr, item)) {
            ov_value_free(item);
            yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
            goto fail;
        }
        if (!skip_flow_ws(p, min_indent))
            goto fail;
        if (at_end(p)) {
            yaml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "Unterminated flow sequence");
            goto fail;
        }
        if (peek(p) == ']') {
            advance(p);
            leave_depth(p);
            return arr;
        }
        if (peek(p) != ',') {
            yaml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected ',' or ']' in flow sequence");
            goto fail;
        }
        advance(p);
        if (!skip_flow_ws(p, min_indent))
            goto fail;
        if (!at_end(p) && peek(p) == ']') {
            advance(p);
            leave_depth(p);
            return arr;
        }
    }

    yaml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF, "Unterminated flow sequence");

fail:
    leave_depth(p);
    return ov_value_free(arr);
}

static char *parse_flow_key(YamlParser *p, int min_indent, size_t *out_len,
                            bool *quoted) {
    *quoted = false;
    if (peek(p) == '"') {
        *quoted = true;
        return ov_value_yaml_i_parse_double_quoted(p, min_indent, out_len);
    }
    if (peek(p) == '\'') {
        *quoted = true;
        return ov_value_yaml_i_parse_single_quoted(p, min_indent, out_len);
    }
    if (peek(p) == ':' &&
        (is_ws_or_eof(p, 1) || is_flow_ind(peek_at(p, 1)))) {
        *out_len = 0;
        char *empty = calloc(1, 1);
        if (!empty)
            yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return empty;
    }
    return ov_value_yaml_i_parse_plain_scalar(p, min_indent, true, out_len);
}

static ov_value *parse_flow_mapping(YamlParser *p, int min_indent) {

    if (!enter_depth(p))
        return NULL;
    if (!count_node(p)) {
        leave_depth(p);
        return NULL;
    }
    advance(p); /* '{' */

    ov_value *obj = ov_value_object();
    if (!obj) {
        leave_depth(p);
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    ov_list *merges = NULL;
    if (!skip_flow_ws(p, min_indent))
        goto fail;
    if (!at_end(p) && peek(p) == '}') {
        advance(p);
        leave_depth(p);
        return obj;
    }

    while (!at_end(p)) {
        if (peek(p) == ',') {
            yaml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Unexpected ',' in flow mapping");
            goto fail;
        }
        bool quoted_key = false;
        size_t klen = 0;
        char *key = parse_flow_key(p, min_indent, &klen, &quoted_key);
        if (!key)
            goto fail;

        if (!skip_flow_ws(p, min_indent)) {
            free(key);
            goto fail;
        }

        ov_value *val = NULL;
        if (!at_end(p) && (peek(p) == ',' || peek(p) == '}')) {
            /* YAML 1.2 implicit flow mapping entry with omitted value */
            if (!count_node(p)) {
                free(key);
                goto fail;
            }
            val = ov_value_null();
            if (!val) {
                free(key);
                yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                goto fail;
            }
        } else {
            if (at_end(p) || peek(p) != ':') {
                free(key);
                yaml_error(p, OV_VALUE_ERR_SYNTAX,
                           "Expected ':' in flow mapping");
                goto fail;
            }
            advance(p);
            if (!skip_flow_ws(p, min_indent)) {
                free(key);
                goto fail;
            }

            if (!at_end(p) && (peek(p) == ',' || peek(p) == '}')) {
                if (!count_node(p)) {
                    free(key);
                    goto fail;
                }
                val = ov_value_null();
                if (!val) {
                    free(key);
                    yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                    goto fail;
                }
            } else {
                val = parse_flow_node(p, min_indent);
                if (!val) {
                    free(key);
                    goto fail;
                }
            }
        }

        if (p->cfg.options.enable_merge_key && !quoted_key && klen == 2 &&
            0 == memcmp(key, "<<", 2)) {
            free(key);
            if (!merges) {
                ov_list_config lcfg = {0};
                lcfg.item.free = ov_value_free;
                merges = ov_list_create(lcfg);
                if (!merges) {
                    ov_value_free(val);
                    yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                    goto fail;
                }
            }
            if (!ov_list_push(merges, val)) {
                ov_value_free(val);
                yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                goto fail;
            }
        } else {
            if (p->cfg.options.reject_duplicate_keys &&
                ov_value_object_get_len(obj, key, klen)) {
                yaml_error(p, OV_VALUE_ERR_DUPLICATE_KEY,
                           "Duplicate mapping key '%s'", key);
                free(key);
                ov_value_free(val);
                goto fail;
            }
            if (!ov_value_object_set_len(obj, key, klen, val)) {
                free(key);
                ov_value_free(val);
                yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                goto fail;
            }
            free(key);
        }

        if (!skip_flow_ws(p, min_indent))
            goto fail;
        if (at_end(p)) {
            yaml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
                       "Unterminated flow mapping");
            goto fail;
        }
        if (peek(p) == '}') {
            advance(p);
            goto done;
        }
        if (peek(p) != ',') {
            yaml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected ',' or '}' in flow mapping");
            goto fail;
        }
        advance(p);
        if (!skip_flow_ws(p, min_indent))
            goto fail;
        if (!at_end(p) && peek(p) == '}') {
            advance(p);
            goto done;
        }
    }

    yaml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF, "Unterminated flow mapping");
    goto fail;

done:
    if (merges) {
        size_t n = ov_list_count(merges);
        for (size_t i = 1; i <= n; i++) {
            if (!apply_merge(p, obj, (ov_value *)ov_list_get(merges, i)))
                goto fail;
        }
        merges = ov_list_free(merges);
    }
    leave_depth(p);
    return obj;

fail:
    merges = ov_list_free(merges);
    leave_depth(p);
    return ov_value_free(obj);
}

static ov_value *parse_flow_node(YamlParser *p, int min_indent) {

    if (!skip_flow_ws(p, min_indent))
        return NULL;
    if (at_end(p)) {
        yaml_error(p, OV_VALUE_ERR_UNEXPECTED_EOF,
                   "Unexpected EOF in flow context");
        return NULL;
    }

    if (peek(p) == '*')
        return resolve_alias(p);

    YamlProps props = {0};
    if (!parse_props(p, &props, true, min_indent))
        return NULL;

    ov_value *val = NULL;

    if (!at_end(p) && peek(p) == '*') {
        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                   "Alias cannot carry an anchor or tag");
        goto cleanup;
    } else if (at_end(p) || peek(p) == ',' || peek(p) == ']' ||
               peek(p) == '}') {
        if (!props.anchor && props.tag == TAG_NONE) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Unexpected '%c' in flow context", peek(p));
            goto cleanup;
        }
        val = ov_value_yaml_i_resolve_scalar(p, "", 0, false, props.tag);
    } else if (peek(p) == '[') {
        if (props.tag != TAG_NONE && props.tag != TAG_SEQ) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "Incompatible tag on sequence");
            goto cleanup;
        }
        val = parse_flow_sequence(p, min_indent);
    } else if (peek(p) == '{') {
        if (props.tag != TAG_NONE && props.tag != TAG_MAP) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "Incompatible tag on mapping");
            goto cleanup;
        }
        val = parse_flow_mapping(p, min_indent);
    } else if (peek(p) == '"') {
        size_t len = 0;
        char *s = ov_value_yaml_i_parse_double_quoted(p, min_indent, &len);
        if (s) {
            val = ov_value_yaml_i_resolve_scalar(p, s, len, true, props.tag);
            free(s);
        }
    } else if (peek(p) == '\'') {
        size_t len = 0;
        char *s = ov_value_yaml_i_parse_single_quoted(p, min_indent, &len);
        if (s) {
            val = ov_value_yaml_i_resolve_scalar(p, s, len, true, props.tag);
            free(s);
        }
    } else {
        size_t len = 0;
        char *s =
            ov_value_yaml_i_parse_plain_scalar(p, min_indent, true, &len);
        if (s) {
            val = ov_value_yaml_i_resolve_scalar(p, s, len, false, props.tag);
            free(s);
        }
    }

    if (val && props.anchor && !register_anchor(p, props.anchor, val))
        val = ov_value_free(val);

cleanup:
    free(props.anchor);
    return val;
}

static bool looks_like_mapping_entry(const YamlParser *p) {

    size_t i = p->pos;
    if (i >= p->len)
        return false;

    uint8_t c = p->buf[i];
    if (c == '[' || c == '{' || c == '|' || c == '>' || c == '#' || c == '*' ||
        c == '&' || c == '!')
        return false;
    if (c == '-' &&
        (i + 1 >= p->len || is_blank(p->buf[i + 1]) || is_break(p->buf[i + 1])))
        return false;
    // "? " is an explicit key, which the scalar parser refuses
    if (c == '?' &&
        (i + 1 >= p->len || is_blank(p->buf[i + 1]) || is_break(p->buf[i + 1])))
        return false;
    if (c == ':' && i + 1 < p->len && p->buf[i + 1] == '\t')
        return false;

    if (c == '"' || c == '\'') {
        uint8_t q = c;
        i++;
        while (i < p->len) {
            uint8_t ch = p->buf[i];
            if (is_break(ch))
                return false;
            if (q == '"' && ch == '\\') {
                i += 2;
                continue;
            }
            if (q == '\'' && ch == '\'' && i + 1 < p->len &&
                p->buf[i + 1] == '\'') {
                i += 2;
                continue;
            }
            if (ch == q) {
                i++;
                break;
            }
            i++;
        }
        while (i < p->len && is_blank(p->buf[i]))
            i++;
        return (i < p->len && p->buf[i] == ':' &&
                (i + 1 >= p->len || is_blank(p->buf[i + 1]) ||
                 is_break(p->buf[i + 1])));
    }

    while (i < p->len && !is_break(p->buf[i])) {
        if (p->buf[i] == '#' && i > p->pos && is_blank(p->buf[i - 1]))
            return false;
        if (p->buf[i] == ':' &&
            (i + 1 >= p->len || is_blank(p->buf[i + 1]) ||
             is_break(p->buf[i + 1])))
            return true;
        i++;
    }
    return false;
}

static bool is_seq_here(const YamlParser *p) {
    return !at_end(p) && peek(p) == '-' && is_ws_or_eof(p, 1);
}

static ov_value *parse_block_sequence(YamlParser *p, int seq_indent) {

    if (!enter_depth(p))
        return NULL;
    if (!count_node(p)) {
        leave_depth(p);
        return NULL;
    }

    ov_value *arr = ov_value_array();
    if (!arr) {
        leave_depth(p);
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    while (!at_end(p)) {
        if (!skip_block_trivia(p))
            goto fail;
        if (at_end(p) || at_doc_boundary(p))
            break;
        if ((int)p->col != seq_indent || !is_seq_here(p))
            break;

        advance(p); /* '-' */
        bool saw_tab = false;
        while (!at_end(p) && is_blank(peek(p))) {
            if (peek(p) == '\t')
                saw_tab = true;
            advance(p);
        }

        ov_value *item = NULL;
        if (at_end(p) || is_break(peek(p)) || peek(p) == '#') {
            if (!skip_block_trivia(p))
                goto fail;
            if (at_end(p) || at_doc_boundary(p) || (int)p->col <= seq_indent) {
                if (!count_node(p))
                    goto fail;
                item = ov_value_null();
            } else {
                item = parse_block_node(p, seq_indent, false, true);
                if (!item)
                    goto fail;
            }
        } else {
            if (saw_tab && (is_seq_here(p) || looks_like_mapping_entry(p))) {
                yaml_error(p, OV_VALUE_ERR_INDENTATION,
                           "Tab character forbidden before nested block collection");
                goto fail;
            }
            item = parse_block_node(p, seq_indent, false, true);
            if (!item)
                goto fail;
        }

        if (!ov_value_array_push(arr, item)) {
            ov_value_free(item);
            yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
            goto fail;
        }
    }

    leave_depth(p);
    return arr;

fail:
    leave_depth(p);
    return ov_value_free(arr);
}

static char *parse_block_key(YamlParser *p, size_t *out_len, bool *quoted) {
    *quoted = false;
    if (peek(p) == '"') {
        *quoted = true;
        return ov_value_yaml_i_parse_double_quoted(p, -1, out_len);
    }
    if (peek(p) == '\'') {
        *quoted = true;
        return ov_value_yaml_i_parse_single_quoted(p, -1, out_len);
    }

    ov_buffer *out = ov_buffer_create(32);
    if (!out) {
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }
    while (!at_end(p) && !is_break(peek(p))) {
        if (peek(p) == ':' && is_ws_or_eof(p, 1))
            break;
        if (!buf_byte(out, peek(p), p)) {
            ov_buffer_free(out);
            return NULL;
        }
        advance(p);
    }
    while (out->length > 0 && is_blank(out->start[out->length - 1]))
        out->length--;
    *out_len = out->length;
    char *k = buf_cstr(out, p);
    ov_buffer_free(out);
    return k;
}

/* The anchor of a key: an alias of it is the key as a value of its own */
static bool register_key_anchor(YamlParser *p, const char *name,
                                const char *key, size_t klen, bool quoted) {

    ov_value *val =
        ov_value_yaml_i_resolve_scalar(p, key, klen, quoted, TAG_NONE);
    bool ok = val && register_anchor(p, name, val);
    ov_value_free(val);
    return ok;
}

/* first_key_anchor: anchor in front of the first key, or NULL */
static ov_value *parse_block_mapping(YamlParser *p, int map_indent,
                                     const char *first_key_anchor) {

    if (!enter_depth(p))
        return NULL;
    if (!count_node(p)) {
        leave_depth(p);
        return NULL;
    }

    ov_value *obj = ov_value_object();
    if (!obj) {
        leave_depth(p);
        yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    ov_list *merges = NULL;
    bool first = true;

    while (!at_end(p)) {
        if (!first) {
            if (!skip_block_trivia(p))
                goto fail;
            if (at_end(p) || at_doc_boundary(p) || (int)p->col < map_indent)
                break;
            if ((int)p->col > map_indent) {
                yaml_error(p, OV_VALUE_ERR_INDENTATION,
                           "Unexpected indentation in block mapping");
                goto fail;
            }
        }
        first = false;

        if (!looks_like_mapping_entry(p)) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Expected mapping entry in block mapping");
            goto fail;
        }

        bool quoted_key = false;
        size_t klen = 0;
        char *key = parse_block_key(p, &klen, &quoted_key);
        if (!key)
            goto fail;

        if (first_key_anchor &&
            !register_key_anchor(p, first_key_anchor, key, klen, quoted_key)) {
            free(key);
            goto fail;
        }
        first_key_anchor = NULL;

        skip_blanks(p);
        if (at_end(p) || peek(p) != ':') {
            free(key);
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "Expected ':' after key");
            goto fail;
        }
        advance(p);
        bool saw_tab_after_colon = false;
        while (!at_end(p) && is_blank(peek(p))) {
            if (peek(p) == '\t')
                saw_tab_after_colon = true;
            advance(p);
        }

        ov_value *val = NULL;
        if (at_end(p) || is_break(peek(p)) || peek(p) == '#') {
            if (!skip_block_trivia(p)) {
                free(key);
                goto fail;
            }
            if (at_end(p) || at_doc_boundary(p) || (int)p->col < map_indent) {
                if (!count_node(p)) {
                    free(key);
                    goto fail;
                }
                val = ov_value_null();
                if (!val) {
                    free(key);
                    yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                    goto fail;
                }
            } else if ((int)p->col == map_indent && is_seq_here(p)) {
                val = parse_block_sequence(p, map_indent);
                if (!val) {
                    free(key);
                    goto fail;
                }
            } else if ((int)p->col == map_indent) {
                if (!count_node(p)) {
                    free(key);
                    goto fail;
                }
                val = ov_value_null();
                if (!val) {
                    free(key);
                    yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                    goto fail;
                }
            } else {
                val = parse_block_node(p, map_indent, true, true);
                if (!val) {
                    free(key);
                    goto fail;
                }
            }
        } else {
            if (saw_tab_after_colon &&
                (is_seq_here(p) || looks_like_mapping_entry(p))) {
                free(key);
                yaml_error(p, OV_VALUE_ERR_INDENTATION,
                           "Tab character forbidden before nested block collection");
                goto fail;
            }
            val = parse_block_node(p, map_indent, true,
                                   (klen == 0 && !quoted_key));
            if (!val) {
                free(key);
                goto fail;
            }
        }

        if (p->cfg.options.enable_merge_key && !quoted_key && klen == 2 &&
            0 == memcmp(key, "<<", 2)) {
            free(key);
            if (!merges) {
                ov_list_config lcfg = {0};
                lcfg.item.free = ov_value_free;
                merges = ov_list_create(lcfg);
                if (!merges) {
                    ov_value_free(val);
                    yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                    goto fail;
                }
            }
            if (!ov_list_push(merges, val)) {
                ov_value_free(val);
                yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                goto fail;
            }
        } else {
            if (p->cfg.options.reject_duplicate_keys &&
                ov_value_object_get_len(obj, key, klen)) {
                yaml_error(p, OV_VALUE_ERR_DUPLICATE_KEY,
                           "Duplicate mapping key '%s'", key);
                free(key);
                ov_value_free(val);
                goto fail;
            }
            if (!ov_value_object_set_len(obj, key, klen, val)) {
                free(key);
                ov_value_free(val);
                yaml_error(p, OV_VALUE_ERR_MEMORY, "Out of memory");
                goto fail;
            }
            free(key);
        }
    }

    if (merges) {
        size_t n = ov_list_count(merges);
        for (size_t i = 1; i <= n; i++) {
            if (!apply_merge(p, obj, (ov_value *)ov_list_get(merges, i)))
                goto fail;
        }
        merges = ov_list_free(merges);
    }

    leave_depth(p);
    return obj;

fail:
    merges = ov_list_free(merges);
    leave_depth(p);
    return ov_value_free(obj);
}

static ov_value *parse_block_node(YamlParser *p, int min_indent,
                                  bool allow_seq_at_min,
                                  bool allow_block_coll) {

    if (at_end(p) || at_doc_boundary(p)) {
        if (!count_node(p))
            return NULL;
        return ov_value_null();
    }

    int cur_col = (int)p->col;

    if (peek(p) == '*') {
        ov_value *v = resolve_alias(p);
        if (!v)
            return NULL;
        if (!consume_line_tail(p, "alias"))
            return ov_value_free(v);
        return v;
    }

    YamlProps props = {0};
    if (!parse_props(p, &props, false, min_indent))
        return NULL;

    bool props_on_prev_line = false;
    if ((props.anchor || props.tag != TAG_NONE) &&
        (at_end(p) || is_break(peek(p)) || peek(p) == '#')) {
        if (!skip_block_trivia(p)) {
            free(props.anchor);
            return NULL;
        }
        if (at_end(p) || at_doc_boundary(p) || (int)p->col < min_indent ||
            ((int)p->col == min_indent &&
             !(allow_seq_at_min && is_seq_here(p)))) {
            ov_value *v =
                ov_value_yaml_i_resolve_scalar(p, "", 0, false, props.tag);
            if (v && props.anchor && !register_anchor(p, props.anchor, v))
                v = ov_value_free(v);
            free(props.anchor);
            return v;
        }
        cur_col = (int)p->col;
        props_on_prev_line = true;
        allow_block_coll = true;
    }

    ov_value *val = NULL;

    if (!at_end(p) && peek(p) == '*') {
        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                   "Alias cannot carry an anchor or tag");
        goto cleanup;
    } else if (is_seq_here(p)) {
        if (!allow_block_coll ||
            ((props.anchor || props.tag != TAG_NONE) && !props_on_prev_line)) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Block sequence cannot start on this line");
            goto cleanup;
        }
        if (!(cur_col > min_indent ||
              (allow_seq_at_min && cur_col >= min_indent))) {
            yaml_error(p, OV_VALUE_ERR_INDENTATION,
                       "Invalid block sequence indentation");
            goto cleanup;
        }
        if (props.tag != TAG_NONE && props.tag != TAG_SEQ) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "Incompatible tag on sequence");
            goto cleanup;
        }
        val = parse_block_sequence(p, cur_col);
    } else if (looks_like_mapping_entry(p)) {
        if (!allow_block_coll) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX,
                       "Block mapping cannot start on this line");
            goto cleanup;
        }
        if (props.tag != TAG_NONE && props.tag != TAG_MAP) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "Incompatible tag on mapping");
            goto cleanup;
        }
        /* An anchor on the line of the first key is the one of the key, the
         * one of the mapping is on a line before */
        const char *key_anchor = props_on_prev_line ? NULL : props.anchor;
        val = parse_block_mapping(p, cur_col, key_anchor);
        if (key_anchor) {
            free(props.anchor);
            props.anchor = NULL;
        }
    } else if (peek(p) == '[') {
        if (props.tag != TAG_NONE && props.tag != TAG_SEQ) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "Incompatible tag on sequence");
            goto cleanup;
        }
        val = parse_flow_sequence(p, min_indent);
        if (val && !consume_line_tail(p, "flow sequence"))
            val = ov_value_free(val);
    } else if (peek(p) == '{') {
        if (props.tag != TAG_NONE && props.tag != TAG_MAP) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX, "Incompatible tag on mapping");
            goto cleanup;
        }
        val = parse_flow_mapping(p, min_indent);
        if (val && !consume_line_tail(p, "flow mapping"))
            val = ov_value_free(val);
    } else if (peek(p) == '|' || peek(p) == '>') {
        size_t len = 0;
        char *s = ov_value_yaml_i_parse_block_scalar(p, min_indent, &len);
        if (s) {
            val = ov_value_yaml_i_resolve_scalar(p, s, len, true, props.tag);
            free(s);
        }
    } else if (peek(p) == '"' || peek(p) == '\'') {
        size_t len = 0;
        char *s =
            (peek(p) == '"')
                ? ov_value_yaml_i_parse_double_quoted(p, min_indent, &len)
                : ov_value_yaml_i_parse_single_quoted(p, min_indent, &len);
        if (s) {
            if (!consume_line_tail(p, "quoted string")) {
                free(s);
                goto cleanup;
            }
            val = ov_value_yaml_i_resolve_scalar(p, s, len, true, props.tag);
            free(s);
        }
    } else {
        size_t len = 0;
        char *s = ov_value_yaml_i_parse_plain_scalar(p, min_indent, false, &len);
        if (s) {
            if (!consume_line_tail(p, "plain scalar")) {
                free(s);
                goto cleanup;
            }
            val = ov_value_yaml_i_resolve_scalar(p, s, len, false, props.tag);
            free(s);
        }
    }

    if (val && props.anchor && !register_anchor(p, props.anchor, val))
        val = ov_value_free(val);

cleanup:
    free(props.anchor);
    return val;
}

static bool parse_directives(YamlParser *p, bool *saw_dir) {

    *saw_dir = false;
    bool saw_yaml_dir = false;
    while (!at_end(p)) {
        if (!skip_block_trivia(p))
            return false;
        if (at_end(p) || p->col != 0 || peek(p) != '%')
            break;
        *saw_dir = true;
        if (p->pos + 5 <= p->len && 0 == memcmp(p->buf + p->pos, "%YAML", 5) &&
            is_ws_or_eof(p, 5)) {
            if (saw_yaml_dir) {
                yaml_error(p, OV_VALUE_ERR_SYNTAX,
                           "Duplicate %%YAML directive");
                return false;
            }
            saw_yaml_dir = true;
            advance_n(p, 5);
            skip_blanks(p);
            if (p->pos + 3 > p->len || p->buf[p->pos] != '1' ||
                p->buf[p->pos + 1] != '.' ||
                (p->buf[p->pos + 2] < '0' || p->buf[p->pos + 2] > '9')) {
                yaml_error(p, OV_VALUE_ERR_SYNTAX,
                           "Invalid %%YAML directive version");
                return false;
            }
            advance_n(p, 3);
            while (!at_end(p) && peek(p) >= '0' && peek(p) <= '9')
                advance(p);
            if (!consume_line_tail(p, "YAML directive"))
                return false;
        } else {
            skip_to_eol(p);
        }
        if (!at_end(p))
            advance(p);
    }
    return true;
}

static ov_value *parse_document(YamlParser *p, bool require_explicit_start,
                                bool *ended_with_marker) {

    if (ended_with_marker)
        *ended_with_marker = false;

    if (p->anchors)
        ov_dict_clear(p->anchors);

    bool saw_dir = false;
    if (!parse_directives(p, &saw_dir))
        return NULL;
    if (saw_dir && require_explicit_start) {
        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                   "Directive requires '...' to end previous document");
        return NULL;
    }
    if (!skip_block_trivia(p))
        return NULL;

    if (at_end(p)) {
        if (saw_dir) {
            yaml_error(p, OV_VALUE_ERR_SYNTAX,
                       "YAML directive without '---' marker");
            return NULL;
        }
        if (!count_node(p))
            return NULL;
        return ov_value_null();
    }

    bool content_on_doc_start_line = false;
    if (is_doc_start_at(p, p->pos, p->col)) {
        advance_n(p, 3);
        skip_blanks(p);
        if (!at_end(p) && peek(p) == '#')
            skip_to_eol(p);
        if (!at_end(p) && is_break(peek(p))) {
            advance(p);
            if (!skip_block_trivia(p))
                return NULL;
        } else if (!at_end(p)) {
            content_on_doc_start_line = true;
        }
    } else if (saw_dir) {
        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                   "Expected '---' after YAML directive");
        return NULL;
    } else if (require_explicit_start) {
        yaml_error(p, OV_VALUE_ERR_SYNTAX,
                   "Trailing content after YAML document");
        return NULL;
    }

    ov_value *doc = NULL;
    if (at_end(p) || at_doc_boundary(p)) {
        if (!count_node(p))
            return NULL;
        doc = ov_value_null();
    } else {
        doc = parse_block_node(p, -1, true, !content_on_doc_start_line);
        if (!doc)
            return NULL;
    }

    if (!skip_block_trivia(p))
        return ov_value_free(doc);

    if (is_doc_end_at(p, p->pos, p->col)) {
        advance_n(p, 3);
        if (!consume_line_tail(p, "'...'"))
            return ov_value_free(doc);
        if (!at_end(p))
            advance(p);
        if (ended_with_marker)
            *ended_with_marker = true;
    }

    return doc;
}

static bool init_yaml_parser(YamlParser *p, const char *buffer, size_t size,
                             ov_value_config config, ov_value_error *err) {

    if (err)
        memset(err, 0, sizeof(ov_value_error));

    if (!buffer && size > 0) {
        if (err) {
            err->code = OV_VALUE_ERR_INVALID_ARG;
            err->line = 1;
            err->column = 1;
            snprintf(err->message, sizeof(err->message),
                     "NULL YAML buffer with non-zero size");
        }
        return false;
    }

    ov_value_config cfg = ov_value_normalize_config(config);
    if (size > cfg.limits.max_input_size) {
        if (err) {
            err->code = OV_VALUE_ERR_LIMIT_EXCEEDED;
            err->line = 1;
            err->column = 1;
            snprintf(err->message, sizeof(err->message),
                     "YAML input size (%zu) exceeds limit (%zu)", size,
                     cfg.limits.max_input_size);
        }
        return false;
    }

    if (size > 0 && NULL != memchr(buffer, '\0', size)) {
        if (err) {
            err->code = OV_VALUE_ERR_SYNTAX;
            err->offset =
                (size_t)((const char *)memchr(buffer, '\0', size) - buffer);
            ov_value_position((const uint8_t *)buffer, err->offset, &err->line,
                              &err->column);
            snprintf(err->message, sizeof(err->message),
                     "Embedded NUL byte is forbidden in YAML 1.2");
        }
        return false;
    }

    if (size > 0 && !ov_utf8_validate_sequence((const uint8_t *)buffer, size)) {
        if (err) {
            const uint8_t *last =
                ov_utf8_last_valid((const uint8_t *)buffer, size, false);
            err->code = OV_VALUE_ERR_UTF8;
            err->offset = last ? (size_t)(last - (const uint8_t *)buffer) : 0;
            ov_value_position((const uint8_t *)buffer, err->offset, &err->line,
                              &err->column);
            snprintf(err->message, sizeof(err->message),
                     "YAML input is not valid UTF-8");
        }
        return false;
    }

    memset(p, 0, sizeof(YamlParser));
    p->buf = (const uint8_t *)buffer;
    p->len = size;
    p->line = 1;
    p->col = 0;
    p->cfg = cfg;
    p->err = err;

    if (size >= 3 && p->buf[0] == 0xEF && p->buf[1] == 0xBB &&
        p->buf[2] == 0xBF)
        p->pos = 3;

    return true;
}


/*
 *      ------------------------------------------------------------------------
 *
 *      PUBLIC YAML API
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_value_yaml_parse(const char *buffer, size_t size,
                              ov_value_config config, ov_value_error *err) {

    YamlParser p;
    if (!init_yaml_parser(&p, buffer, size, config, err))
        return NULL;

    ov_value *doc = parse_document(&p, false, NULL);
    if (doc) {
        if (!skip_block_trivia(&p)) {
            doc = ov_value_free(doc);
        } else if (!at_end(&p)) {
            yaml_error(&p, OV_VALUE_ERR_SYNTAX,
                       "Trailing content after YAML document");
            doc = ov_value_free(doc);
        }
    }

    if (p.anchors)
        p.anchors = ov_dict_free(p.anchors);
    return doc;
}

ov_value *ov_value_yaml_parse_stream(const char *buffer, size_t size,
                                     ov_value_config config,
                                     ov_value_error *err) {

    YamlParser p;
    if (!init_yaml_parser(&p, buffer, size, config, err))
        return NULL;

    ov_value *stream = ov_value_array();
    if (!stream) {
        yaml_error(&p, OV_VALUE_ERR_MEMORY, "Out of memory");
        return NULL;
    }

    bool require_explicit_start = false;

    while (true) {
        if (!skip_block_trivia(&p)) {
            stream = ov_value_free(stream);
            break;
        }
        if (at_end(&p))
            break;

        /* "..." without a document before it ends none */
        if (is_doc_end_at(&p, p.pos, p.col)) {
            advance_n(&p, 3);
            if (!consume_line_tail(&p, "'...'")) {
                stream = ov_value_free(stream);
                break;
            }
            if (!at_end(&p))
                advance(&p);
            require_explicit_start = false;
            continue;
        }

        bool ended_with_marker = false;
        ov_value *doc =
            parse_document(&p, require_explicit_start, &ended_with_marker);
        if (!doc) {
            stream = ov_value_free(stream);
            break;
        }
        if (!ov_value_array_push(stream, doc)) {
            ov_value_free(doc);
            yaml_error(&p, OV_VALUE_ERR_MEMORY, "Out of memory");
            stream = ov_value_free(stream);
            break;
        }
        require_explicit_start = !ended_with_marker;
    }

    if (p.anchors)
        p.anchors = ov_dict_free(p.anchors);
    return stream;
}

ov_value *ov_value_yaml_decode(const char *string) {
    if (!string)
        return NULL;
    return ov_value_yaml_parse(string, strlen(string),
                               ov_value_config_default(), NULL);
}

ov_value *ov_value_yaml_read_file(const char *path, ov_value_config config,
                                  ov_value_error *err) {

    if (err)
        memset(err, 0, sizeof(ov_value_error));

    if (!path || 0 == path[0]) {
        if (err) {
            err->code = OV_VALUE_ERR_INVALID_ARG;
            snprintf(err->message, sizeof(err->message), "Invalid file path");
        }
        return NULL;
    }

    ov_value_config cfg = ov_value_normalize_config(config);
    uint8_t *raw = NULL;
    size_t raw_size = 0;
    if (OV_FILE_SUCCESS !=
        ov_file_read_max(path, &raw, &raw_size, cfg.limits.max_input_size)) {
        free(raw);
        if (err) {
            err->code = OV_VALUE_ERR_IO;
            snprintf(err->message, sizeof(err->message),
                     "Failed to read YAML file '%s'", path);
        }
        return NULL;
    }

    ov_value *v = ov_value_yaml_parse(raw ? (const char *)raw : "", raw_size,
                                      config, err);
    free(raw);
    return v;
}


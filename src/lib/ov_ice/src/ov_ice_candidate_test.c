/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ice_candidate_test.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "ov_ice_candidate.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

static ov_ice_candidate *parse(const char *string) {

    /* A copy of exactly the size of the string, without a terminator: the
     * parser is given a length, and whatever reads behind it is seen by
     * the sanitizer. */

    size_t length = strlen(string);

    char *copy = malloc(length ? length : 1);
    if (!copy)
        return NULL;

    memcpy(copy, string, length);

    ov_ice_candidate *candidate = ov_ice_candidate_from_string(copy, length);
    free(copy);

    return candidate;
}

/*----------------------------------------------------------------------------*/

static bool parses(const char *string) {

    ov_ice_candidate *candidate = parse(string);
    if (!candidate)
        return false;

    ov_ice_candidate_free(candidate);
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_ice_candidate_from_string(void) {

    testrun(NULL == ov_ice_candidate_from_string(NULL, 0));
    testrun(NULL == ov_ice_candidate_from_string("1", 0));

    /* No 0, CR or LF within a candidate (found by fuzz_candidate: with a 0
     * in an extension the candidate was written cut, and as something
     * which is no candidate) */

    const char zero[] = "1 1 UDP 1 192.168.1.2 5000 typ host a b\0c d";
    ov_ice_candidate *cut = ov_ice_candidate_from_string(zero, 39);
    testrun(cut);
    testrun(1 == ov_node_count(cut->ext));
    cut = ov_ice_candidate_free(cut);

    testrun(NULL == ov_ice_candidate_from_string(zero, sizeof(zero) - 1));
    testrun(NULL == ov_ice_candidate_from_string(
                        "1 1 UDP 1 192.168.1.2 5000 typ host a b\r\n", 41));
    testrun(NULL == ov_ice_candidate_from_string(
                        "1 1 UDP 1 192.168.1.2 5000 typ host a\nb c", 41));

    ov_ice_candidate *c = parse("1 1 UDP 2122260223 192.168.1.2 5000 typ host");
    testrun(c);
    testrun(0 == strcmp("1", (char *)c->foundation));
    testrun(1 == c->component_id);
    testrun(UDP == c->transport);
    testrun(2122260223 == c->priority);
    testrun(0 == strcmp("192.168.1.2", c->addr));
    testrun(5000 == c->port);
    testrun(OV_ICE_HOST == c->type);
    testrun(0 == c->raddr[0]);
    testrun(0 == c->rport);
    testrun(NULL == c->ext);
    c = ov_ice_candidate_free(c);

    c = parse("abc+/9 1 udp 1694498815 203.0.113.7 65535 typ srflx raddr "
              "10.0.0.1 rport 8998 generation 0 ufrag EsAw network-id 1");
    testrun(c);
    testrun(0 == strcmp("abc+/9", (char *)c->foundation));
    testrun(1694498815 == c->priority);
    testrun(65535 == c->port);
    testrun(OV_ICE_SERVER_REFLEXIVE == c->type);
    testrun(0 == strcmp("10.0.0.1", c->raddr));
    testrun(8998 == c->rport);
    testrun(3 == ov_node_count(c->ext));

    ov_ice_candidate_extension *ext = c->ext;
    testrun(10 == ext->key->length);
    testrun(0 == memcmp("generation", ext->key->start, 10));
    testrun(1 == ext->val->length);
    testrun(0 == memcmp("0", ext->val->start, 1));

    ext = ov_node_next(ext);
    testrun(0 == memcmp("ufrag", ext->key->start, 5));
    testrun(4 == ext->val->length);
    testrun(0 == memcmp("EsAw", ext->val->start, 4));
    c = ov_ice_candidate_free(c);

    // what browsers send for TCP candidates and relays
    c = parse("3 1 udp 41885439 198.51.100.4 3478 typ relay raddr 0.0.0.0 "
              "rport 0");
    testrun(c);
    testrun(OV_ICE_RELAYED == c->type);
    testrun(0 == strcmp("0.0.0.0", c->raddr));
    testrun(0 == c->rport);
    c = ov_ice_candidate_free(c);

    testrun(parses("4 1 UDP 1 2001:db8::1 5000 typ prflx"));
    testrun(parses("4 1 UDP 4294967295 host.example.com 1 typ host"));

    /* A name without a value at the end: the parser read its value
     * behind the string, and wrote to the address 0 */

    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ host generation"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ host "
                    "generation 0 ufrag"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ host raddr"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ host raddr "
                    "10.0.0.1"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ host raddr "
                    "10.0.0.1 rport"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ host raddr "
                    "10.0.0.1 port 5"));

    /* Incomplete */

    testrun(!parses(""));
    testrun(!parses(" "));
    testrun(!parses("1"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ "));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 type host"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ host "));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ host  x 1"));
    testrun(!parses(" 1 1 UDP 2122260223 192.168.1.2 5000 typ host"));
    testrun(!parses("1  1 UDP 2122260223 192.168.1.2 5000 typ host"));

    /* The name of the type, all of it and nothing else: each prefix of a
     * type had been that type, "typ " without a name a host */

    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ h"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ hos"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ hostx"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ HOST"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ unknown"));

    /* Numbers within the range of their field: they had been stored with
     * 8 octets into fields of 2 and 4 */

    testrun(parses("1 65535 UDP 2122260223 192.168.1.2 5000 typ host") ||
            !ov_ice_string_is_component_id("65535", 5));
    testrun(!parses("1 65536 UDP 2122260223 192.168.1.2 5000 typ host"));
    testrun(!parses("1 99999 UDP 2122260223 192.168.1.2 5000 typ host"));
    testrun(!parses("1 1 UDP 4294967296 192.168.1.2 5000 typ host"));
    testrun(!parses("1 1 UDP 9999999999 192.168.1.2 5000 typ host"));
    testrun(!parses("1 1 UDP 99999999999999999999 192.168.1.2 5000 typ host"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 65536 typ host"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 99999 typ host"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ host raddr "
                    "10.0.0.1 rport 65536"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ host raddr "
                    "10.0.0.1 rport 18446744073709551615"));
    testrun(!parses("1 -1 UDP 2122260223 192.168.1.2 5000 typ host"));
    testrun(!parses("1 1 UDP -1 192.168.1.2 5000 typ host"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 -1 typ host"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5000 typ host raddr "
                    "10.0.0.1 rport -1"));
    testrun(!parses("1 1 UDP 0x10 192.168.1.2 5000 typ host"));
    testrun(!parses("1 1 UDP 2122260223 192.168.1.2 5e3 typ host"));

    /* Items which are longer than their field */

    char buffer[3000] = {0};
    char item[1000] = {0};

    memset(item, 'a', 32);
    snprintf(buffer, sizeof(buffer),
             "%s 1 UDP 2122260223 192.168.1.2 5000 typ host", item);
    testrun(parses(buffer));

    memset(item, 'a', 33);
    snprintf(buffer, sizeof(buffer),
             "%s 1 UDP 2122260223 192.168.1.2 5000 typ host", item);
    testrun(!parses(buffer));

    memset(item, 'a', 999);
    snprintf(buffer, sizeof(buffer), "1 1 UDP 2122260223 %s 5000 typ host",
             item);
    testrun(!parses(buffer));

    snprintf(buffer, sizeof(buffer),
             "1 1 UDP 2122260223 192.168.1.2 5000 typ host raddr %s rport 1",
             item);
    testrun(!parses(buffer));

    snprintf(buffer, sizeof(buffer),
             "1 1 %s 2122260223 192.168.1.2 5000 typ host", item);
    testrun(!parses(buffer));

    /* Extensions: as many as a candidate has, not as many as fit into a
     * message */

    size_t used = snprintf(buffer, sizeof(buffer),
                           "1 1 UDP 2122260223 192.168.1.2 5000 typ host");

    for (size_t i = 0; i < IMPL_EXTENSIONS_MAX; i++)
        used += snprintf(buffer + used, sizeof(buffer) - used, " k%zu v", i);

    c = parse(buffer);
    testrun(c);
    testrun(IMPL_EXTENSIONS_MAX == ov_node_count(c->ext));
    c = ov_ice_candidate_free(c);

    snprintf(buffer + used, sizeof(buffer) - used, " one more");
    testrun(!parses(buffer));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_type_from_string(void) {

    testrun(OV_ICE_HOST == ov_ice_candidate_type_from_string("host", 4));
    testrun(OV_ICE_SERVER_REFLEXIVE ==
            ov_ice_candidate_type_from_string("srflx", 5));
    testrun(OV_ICE_PEER_REFLEXIVE ==
            ov_ice_candidate_type_from_string("prflx", 5));
    testrun(OV_ICE_RELAYED == ov_ice_candidate_type_from_string("relay", 5));

    // the length counts
    testrun(OV_ICE_HOST == ov_ice_candidate_type_from_string("host 1", 4));

    testrun(OV_ICE_INVALID == ov_ice_candidate_type_from_string(NULL, 4));
    testrun(OV_ICE_INVALID == ov_ice_candidate_type_from_string("host", 0));
    testrun(OV_ICE_INVALID == ov_ice_candidate_type_from_string("host", 1));
    testrun(OV_ICE_INVALID == ov_ice_candidate_type_from_string("host", 3));
    testrun(OV_ICE_INVALID == ov_ice_candidate_type_from_string("hostx", 5));
    testrun(OV_ICE_INVALID == ov_ice_candidate_type_from_string("relayed", 7));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_to_string(void) {

    testrun(NULL == ov_ice_candidate_to_string(NULL));

    const char *in = "abc 1 udp 1694498815 203.0.113.7 65535 typ srflx raddr "
                     "10.0.0.1 rport 8998 generation 0 ufrag EsAw";

    ov_ice_candidate *c = parse(in);
    testrun(c);

    char *out = ov_ice_candidate_to_string(c);
    testrun(out);
    testrun(0 == strcmp(in, out));
    out = ov_data_pointer_free(out);
    c = ov_ice_candidate_free(c);

    /* Extensions which do not fit into the buffer the string starts with:
     * what was left of the buffer had been compared with all of the
     * buffer, and the extensions written behind it. */

    char buffer[3000] = {0};
    char a[401] = {0};
    char b[101] = {0};
    char d[51] = {0};

    memset(a, 'a', 400);
    memset(b, 'b', 100);
    memset(d, 'd', 50);

    snprintf(buffer, sizeof(buffer),
             "1 1 udp 2122260223 192.168.1.2 5000 typ host x %s y %s z %s", a,
             b, d);

    c = parse(buffer);
    testrun(c);
    testrun(3 == ov_node_count(c->ext));

    out = ov_ice_candidate_to_string(c);
    testrun(out);
    testrun(0 == strcmp(buffer, out));
    out = ov_data_pointer_free(out);

    // the string for the JSON form
    ov_value *json = ov_ice_candidate_to_value(c);
    testrun(json);
    json = ov_value_free(json);

    c = ov_ice_candidate_free(c);

    /* Each length from nothing to more than the buffer */

    for (size_t i = 1; i < 1200; i += 7) {

        char value[1300] = {0};
        memset(value, 'v', i);

        snprintf(buffer, sizeof(buffer),
                 "1 1 udp 2122260223 192.168.1.2 5000 typ host key %s", value);

        c = parse(buffer);
        testrun(c);

        out = ov_ice_candidate_to_string(c);
        testrun(out);
        testrun(0 == strcmp(buffer, out));

        out = ov_data_pointer_free(out);
        c = ov_ice_candidate_free(c);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_copy(void) {

    testrun(NULL == ov_ice_candidate_copy(NULL, NULL));

    ov_ice_candidate *c =
        parse("abc 1 udp 1694498815 203.0.113.7 65535 typ srflx raddr "
              "10.0.0.1 rport 8998 generation 0 ufrag EsAw");
    testrun(c);

    ov_ice_candidate *copy = ov_ice_candidate_copy(c, NULL);
    testrun(copy);
    testrun(copy != c);

    // nothing of the source is used by the copy
    testrun(copy->ext != c->ext);
    testrun(copy->ext->key != c->ext->key);
    testrun(copy->ext->val != c->ext->val);
    testrun(NULL == copy->string);
    testrun(NULL == copy->stream);
    testrun(NULL == copy->base);
    testrun(NULL == copy->node.next);

    c = ov_ice_candidate_free(c);

    testrun(0 == strcmp("abc", (char *)copy->foundation));
    testrun(OV_ICE_SERVER_REFLEXIVE == copy->type);
    testrun(1694498815 == copy->priority);
    testrun(65535 == copy->port);
    testrun(8998 == copy->rport);
    testrun(0 == strcmp("203.0.113.7", copy->addr));
    testrun(0 == strcmp("10.0.0.1", copy->raddr));
    testrun(2 == ov_node_count(copy->ext));
    testrun(0 == memcmp("generation", copy->ext->key->start, 10));

    char *out = ov_ice_candidate_to_string(copy);
    testrun(out);
    testrun(0 == strcmp(out,
                        "abc 1 udp 1694498815 203.0.113.7 65535 typ srflx "
                        "raddr 10.0.0.1 rport 8998 generation 0 ufrag EsAw"));
    out = ov_data_pointer_free(out);

    copy = ov_ice_candidate_free(copy);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_address_family(void) {

    ov_ice_candidate c = {0};

    testrun(AF_UNSPEC == ov_ice_candidate_address_family(NULL));
    testrun(AF_UNSPEC == ov_ice_candidate_address_family(&c));

    strcpy(c.addr, "192.168.1.2");
    testrun(AF_INET == ov_ice_candidate_address_family(&c));

    strcpy(c.addr, "2001:db8::1");
    testrun(AF_INET6 == ov_ice_candidate_address_family(&c));

    strcpy(c.addr, "::1");
    testrun(AF_INET6 == ov_ice_candidate_address_family(&c));

    // names are not resolved
    uint64_t start = ov_time_get_current_time_usecs();

    strcpy(c.addr, "b124cc0e-8a1c-4a0a-9d2f-5a0b0a7d3c11.local");
    testrun(AF_UNSPEC == ov_ice_candidate_address_family(&c));

    strcpy(c.addr, "localhost");
    testrun(AF_UNSPEC == ov_ice_candidate_address_family(&c));

    strcpy(c.addr, "192.168.1");
    testrun(AF_UNSPEC == ov_ice_candidate_address_family(&c));

    testrun(ov_time_get_current_time_usecs() - start < 100 * 1000);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_from_value(void) {

    ov_ice_candidate c = ov_ice_candidate_from_value(NULL);
    testrun(OV_ICE_INVALID == c.type);

    ov_value *o = ov_value_object();
    testrun(ov_value_object_set(o, OV_KEY_TYPE, ov_value_string("host")));
    testrun(ov_value_object_set(o, OV_KEY_FOUNDATION, ov_value_string("abc")));
    testrun(ov_value_object_set(o, OV_KEY_COMPONENT, ov_value_number(1)));
    testrun(ov_value_object_set(o, OV_KEY_PRIORITY, ov_value_number(2122260223)));
    testrun(ov_value_object_set(o, OV_KEY_ADDR, ov_value_string("192.168.1.2")));
    testrun(ov_value_object_set(o, OV_KEY_PORT, ov_value_number(5000)));

    c = ov_ice_candidate_from_value(o);
    testrun(OV_ICE_HOST == c.type);
    testrun(0 == strcmp("abc", (char *)c.foundation));
    testrun(1 == c.component_id);
    testrun(2122260223 == c.priority);
    testrun(0 == strcmp("192.168.1.2", c.addr));
    testrun(5000 == c.port);

    /* A foundation which is longer than its field: copied with its own
     * length it had overwritten the stack */

    char *big = calloc(1, 3001);
    testrun(big);
    memset(big, 'a', 3000);

    testrun(ov_value_object_set(o, OV_KEY_FOUNDATION, ov_value_string(big)));
    c = ov_ice_candidate_from_value(o);
    testrun(OV_ICE_INVALID == c.type);
    testrun(0 == c.foundation[0]);

    big[33] = 0;
    testrun(ov_value_object_set(o, OV_KEY_FOUNDATION, ov_value_string(big)));
    c = ov_ice_candidate_from_value(o);
    testrun(OV_ICE_INVALID == c.type);

    big[32] = 0;
    testrun(ov_value_object_set(o, OV_KEY_FOUNDATION, ov_value_string(big)));
    c = ov_ice_candidate_from_value(o);
    testrun(OV_ICE_HOST == c.type);
    testrun(32 == strlen((char *)c.foundation));

    testrun(ov_value_object_set(o, OV_KEY_FOUNDATION, ov_value_string("abc")));

    /* Addresses which are longer than their field are not cut */

    memset(big, 'a', 3000);
    testrun(ov_value_object_set(o, OV_KEY_ADDR, ov_value_string(big)));
    c = ov_ice_candidate_from_value(o);
    testrun(OV_ICE_INVALID == c.type);

    testrun(ov_value_object_set(o, OV_KEY_ADDR, ov_value_string("192.168.1.2")));
    testrun(ov_value_object_set(o, OV_KEY_RADDR, ov_value_string(big)));
    c = ov_ice_candidate_from_value(o);
    testrun(OV_ICE_INVALID == c.type);

    testrun(ov_value_object_set(o, OV_KEY_RADDR, ov_value_string("10.0.0.1")));
    c = ov_ice_candidate_from_value(o);
    testrun(OV_ICE_HOST == c.type);

    free(big);

    /* Numbers which are no number of the field */

    const char *keys[] = {OV_KEY_COMPONENT, OV_KEY_PRIORITY, OV_KEY_PORT,
                          OV_KEY_RPORT};
    double good[] = {1, 2122260223, 5000, 6000};
    double bad[] = {65536, 4294967296.0, 65536, 1e300};

    for (size_t i = 0; i < 4; i++) {

        testrun(ov_value_object_set(o, keys[i], ov_value_number(bad[i])));
        c = ov_ice_candidate_from_value(o);
        testrun(OV_ICE_INVALID == c.type);

        testrun(ov_value_object_set(o, keys[i], ov_value_number(-1)));
        c = ov_ice_candidate_from_value(o);
        testrun(OV_ICE_INVALID == c.type);

        testrun(ov_value_object_set(o, keys[i], ov_value_string("1")));
        c = ov_ice_candidate_from_value(o);
        testrun(OV_ICE_INVALID == c.type);

        testrun(ov_value_object_set(o, keys[i], ov_value_number(good[i])));
        c = ov_ice_candidate_from_value(o);
        testrun(OV_ICE_HOST == c.type);
    }

    testrun(6000 == c.rport);

    o = ov_value_free(o);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_to_value(void) {

    testrun(NULL == ov_ice_candidate_to_value(NULL));

    /* A candidate without content: what is not set is null, no server */

    ov_ice_candidate empty = {.node.type = OV_ICE_CANDIDATE_MAGIC_BYTES};

    ov_value *json = ov_ice_candidate_to_value(&empty);
    testrun(json);
    testrun(ov_value_is_null(ov_value_object_get(json, OV_KEY_TYPE)));
    testrun(ov_value_is_null(ov_value_object_get(json, OV_KEY_FOUNDATION)));
    testrun(ov_value_is_null(ov_value_object_get(json, OV_KEY_ADDR)));
    testrun(ov_value_is_null(ov_value_object_get(json, OV_KEY_RADDR)));
    testrun(ov_value_is_null(ov_value_object_get(json, OV_KEY_EXTENTIONS)));
    testrun(0 == ov_value_get_number(ov_value_object_get(json, OV_KEY_PORT)));
    testrun(0 == ov_value_get_number(ov_value_object_get(json, OV_KEY_RPORT)));
    testrun(0 ==
            ov_value_get_number(ov_value_object_get(json, OV_KEY_COMPONENT)));
    testrun(0 ==
            ov_value_get_number(ov_value_object_get(json, OV_KEY_PRIORITY)));
    testrun(NULL == ov_value_object_get(json, OV_KEY_SERVER));
    json = ov_value_free(json);

    /* All of a candidate */

    ov_ice_candidate *c =
        parse("abc 2 udp 1694498815 203.0.113.7 65535 typ srflx raddr "
              "10.0.0.1 rport 8998 generation 0 ufrag EsAw");
    testrun(c);

    json = ov_ice_candidate_to_value(c);
    testrun(json);

    testrun(0 == strcmp("srflx", ov_value_get_string(
                                     ov_value_object_get(json, OV_KEY_TYPE))));
    testrun(UDP == ov_socket_transport_from_string(ov_value_get_string(
                       ov_value_object_get(json, OV_KEY_TRANSPORT))));
    testrun(0 == strcmp("abc", ov_value_get_string(ov_value_object_get(
                                   json, OV_KEY_FOUNDATION))));
    testrun(2 ==
            ov_value_get_number(ov_value_object_get(json, OV_KEY_COMPONENT)));
    testrun(1694498815 ==
            ov_value_get_number(ov_value_object_get(json, OV_KEY_PRIORITY)));
    testrun(0 == strcmp("203.0.113.7", ov_value_get_string(ov_value_object_get(
                                           json, OV_KEY_ADDR))));
    testrun(65535 ==
            ov_value_get_number(ov_value_object_get(json, OV_KEY_PORT)));
    testrun(0 == strcmp("10.0.0.1", ov_value_get_string(ov_value_object_get(
                                        json, OV_KEY_RADDR))));
    testrun(8998 ==
            ov_value_get_number(ov_value_object_get(json, OV_KEY_RPORT)));
    testrun(NULL == ov_value_object_get(json, OV_KEY_SERVER));

    // the extensions, each one with all of its value and nothing more
    const ov_value *ext = ov_value_object_get(json, OV_KEY_EXTENTIONS);
    testrun(ov_value_is_object(ext));
    testrun(2 == ov_value_object_count(ext));
    testrun(0 == strcmp("0", ov_value_get_string(
                                 ov_value_object_get(ext, "generation"))));
    testrun(0 == strcmp("EsAw",
                        ov_value_get_string(ov_value_object_get(ext, "ufrag"))));

    /* ... is read again as the same candidate */

    ov_ice_candidate back = ov_ice_candidate_from_value(json);
    testrun(OV_ICE_SERVER_REFLEXIVE == back.type);
    testrun(UDP == back.transport);
    testrun(0 == strcmp("abc", (char *)back.foundation));
    testrun(2 == back.component_id);
    testrun(1694498815 == back.priority);
    testrun(0 == strcmp("203.0.113.7", back.addr));
    testrun(65535 == back.port);
    testrun(0 == strcmp("10.0.0.1", back.raddr));
    testrun(8998 == back.rport);

    json = ov_value_free(json);

    /* The server of a candidate is part of it */

    c->server.socket.type = UDP;
    strcpy(c->server.socket.host, "198.51.100.1");
    c->server.socket.port = 3478;

    json = ov_ice_candidate_to_value(c);
    testrun(json);

    const ov_value *server = ov_value_object_get(json, OV_KEY_SERVER);
    testrun(ov_value_is_object(server));

    ov_socket_configuration config =
        ov_socket_configuration_from_value(server, (ov_socket_configuration){0});
    testrun(0 == strcmp("198.51.100.1", config.host));
    testrun(3478 == config.port);
    testrun(UDP == config.type);

    json = ov_value_free(json);
    c = ov_ice_candidate_free(c);

    /* Something which is no object is no candidate, a type which is
     * unknown is none either */

    json = ov_value_string("host");
    back = ov_ice_candidate_from_value(json);
    testrun(OV_ICE_INVALID == back.type);
    testrun(0 == back.node.type);
    json = ov_value_free(json);

    json = ov_value_object();
    testrun(ov_value_object_set(json, OV_KEY_TYPE, ov_value_string("hos")));
    testrun(ov_value_object_set(json, OV_KEY_TRANSPORT, ov_value_string("TCP")));
    back = ov_ice_candidate_from_value(json);
    testrun(OV_ICE_INVALID == back.type);
    testrun(TCP == back.transport);
    testrun(OV_ICE_CANDIDATE_MAGIC_BYTES == back.node.type);

    // a foundation which is none
    testrun(ov_value_object_set(json, OV_KEY_FOUNDATION, ov_value_string("a b")));
    back = ov_ice_candidate_from_value(json);
    testrun(0 == back.node.type);
    testrun(0 == back.transport);

    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_broken_extension(void) {

    /* An extension without value is nothing to be written, in no form:
     * no part of a candidate is left out silently */

    ov_ice_candidate *c =
        parse("abc 1 udp 1694498815 203.0.113.7 65535 typ host generation 0");
    testrun(c);
    testrun(1 == ov_node_count(c->ext));

    char *out = ov_ice_candidate_to_string(c);
    testrun(out);
    testrun(0 == strcmp(out, "abc 1 udp 1694498815 203.0.113.7 65535 typ host "
                             "generation 0"));
    out = ov_data_pointer_free(out);

    ov_ice_candidate_extension *ext =
        calloc(1, sizeof(ov_ice_candidate_extension));
    testrun(ext);
    ext->key = ov_buffer_create(10);
    testrun(ov_buffer_set(ext->key, "key", 3));
    ext->val = NULL;
    testrun(ov_node_push((void **)&c->ext, ext));
    testrun(2 == ov_node_count(c->ext));

    testrun(NULL == ov_ice_candidate_to_string(c));
    testrun(NULL == ov_ice_candidate_to_value(c));
    testrun(NULL == ov_ice_candidate_copy(c, NULL));

    /* With its value it is written again */

    ext->val = ov_buffer_create(10);
    testrun(ov_buffer_set(ext->val, "val", 3));

    out = ov_ice_candidate_to_string(c);
    testrun(out);
    testrun(0 == strcmp(out, "abc 1 udp 1694498815 203.0.113.7 65535 typ host "
                             "generation 0 key val"));
    out = ov_data_pointer_free(out);

    ov_ice_candidate *copy = ov_ice_candidate_copy(c, NULL);
    testrun(copy);
    testrun(2 == ov_node_count(copy->ext));
    copy = ov_ice_candidate_free(copy);

    /* ... but not without its key */

    ext->key = ov_buffer_free(ext->key);

    testrun(NULL == ov_ice_candidate_to_string(c));
    testrun(NULL == ov_ice_candidate_to_value(c));
    testrun(NULL == ov_ice_candidate_copy(c, NULL));

    // freed with what it has
    testrun(NULL == ov_ice_candidate_free(c));

    /* The transport of the string is the one of the candidate, a
     * candidate without type or transport is not written */

    c = parse("abc 1 udp 1694498815 203.0.113.7 65535 typ host");
    testrun(c);

    c->transport = TCP;
    out = ov_ice_candidate_to_string(c);
    testrun(out);
    testrun(0 ==
            strcmp(out, "abc 1 tcp 1694498815 203.0.113.7 65535 typ host"));
    out = ov_data_pointer_free(out);

    c->transport = TLS;
    out = ov_ice_candidate_to_string(c);
    testrun(out);
    testrun(0 ==
            strcmp(out, "abc 1 tcp 1694498815 203.0.113.7 65535 typ host"));
    out = ov_data_pointer_free(out);

    c->transport = DTLS;
    out = ov_ice_candidate_to_string(c);
    testrun(out);
    testrun(0 ==
            strcmp(out, "abc 1 udp 1694498815 203.0.113.7 65535 typ host"));
    out = ov_data_pointer_free(out);

    c->transport = LOCAL;
    testrun(NULL == ov_ice_candidate_to_string(c));

    c->transport = UDP;
    c->type = OV_ICE_INVALID;
    testrun(NULL == ov_ice_candidate_to_string(c));

    c->type = OV_ICE_RELAYED;
    out = ov_ice_candidate_to_string(c);
    testrun(out);
    testrun(0 ==
            strcmp(out, "abc 1 udp 1694498815 203.0.113.7 65535 typ relay"));
    out = ov_data_pointer_free(out);

    c = ov_ice_candidate_free(c);

    // something else is not freed
    ov_ice_candidate_extension other = {0};
    testrun(&other == ov_ice_candidate_free(&other));
    testrun(NULL == ov_ice_candidate_free(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_info(void) {

    ov_ice_candidate_info info = ov_ice_candidate_info_from_value(NULL);
    testrun(NULL == info.candidate);
    testrun(NULL == info.ufrag);
    testrun(0 == info.SDPMlineIndex);
    testrun(0 == info.SDPMid);

    /* Without ufrag there is nothing which says whose candidate it is */

    testrun(NULL == ov_ice_candidate_info_to_value(info));

    info.candidate = "candidate:1 1 UDP 2122260223 192.168.1.2 5000 typ host";
    testrun(NULL == ov_ice_candidate_info_to_value(info));

    info.ufrag = "EsAw";
    info.SDPMlineIndex = 2;
    info.SDPMid = 3;

    ov_value *json = ov_ice_candidate_info_to_value(info);
    testrun(json);
    testrun(4 == ov_value_object_count(json));
    testrun(0 == strcmp(info.candidate, ov_value_get_string(ov_value_object_get(
                                            json, OV_KEY_CANDIDATE))));
    testrun(0 == strcmp("EsAw", ov_value_get_string(ov_value_object_get(
                                    json, OV_ICE_STRING_UFRAG))));
    testrun(2 == ov_value_get_number(
                     ov_value_object_get(json, OV_ICE_STRING_SDP_MLINEINDEX)));
    testrun(3 == ov_value_get_number(
                     ov_value_object_get(json, OV_ICE_STRING_SDP_MID)));

    /* Read again */

    ov_ice_candidate_info back = ov_ice_candidate_info_from_value(json);
    testrun(0 == strcmp(info.candidate, back.candidate));
    testrun(0 == strcmp("EsAw", back.ufrag));
    testrun(2 == back.SDPMlineIndex);
    testrun(3 == back.SDPMid);

    /* What is no index is 0: negative, a fraction, a string */

    testrun(ov_value_object_set(json, OV_ICE_STRING_SDP_MLINEINDEX,
                                ov_value_number(-1)));
    testrun(ov_value_object_set(json, OV_ICE_STRING_SDP_MID,
                                ov_value_string("3")));
    back = ov_ice_candidate_info_from_value(json);
    testrun(0 == back.SDPMlineIndex);
    testrun(0 == back.SDPMid);
    testrun(0 == strcmp("EsAw", back.ufrag));

    testrun(ov_value_object_set(json, OV_ICE_STRING_SDP_MLINEINDEX,
                                ov_value_number(1e300)));
    testrun(ov_value_object_set(json, OV_ICE_STRING_SDP_MID,
                                ov_value_number(7)));
    back = ov_ice_candidate_info_from_value(json);
    testrun(0 == back.SDPMlineIndex);
    testrun(7 == back.SDPMid);

    json = ov_value_free(json);

    /* The end of candidates: no candidate, but the ufrag */

    info.candidate = NULL;
    json = ov_ice_candidate_info_to_value(info);
    testrun(json);
    testrun(3 == ov_value_object_count(json));
    testrun(NULL == ov_value_object_get(json, OV_KEY_CANDIDATE));

    back = ov_ice_candidate_info_from_value(json);
    testrun(NULL == back.candidate);
    testrun(0 == strcmp("EsAw", back.ufrag));
    json = ov_value_free(json);

    /* The ufrag under the key "user", used if there is no "ufrag" */

    json = ov_value_object();
    testrun(ov_value_object_set(json, OV_KEY_USER, ov_value_string("user")));
    back = ov_ice_candidate_info_from_value(json);
    testrun(0 == strcmp("user", back.ufrag));
    testrun(NULL == back.candidate);
    testrun(0 == back.SDPMlineIndex);
    testrun(0 == back.SDPMid);

    testrun(ov_value_object_set(json, OV_ICE_STRING_UFRAG,
                                ov_value_string("ufrag")));
    back = ov_ice_candidate_info_from_value(json);
    testrun(0 == strcmp("ufrag", back.ufrag));

    json = ov_value_free(json);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_from_value_string(void) {

    const char *line = "candidate:abc 1 UDP 2122260223 192.168.1.2 5000 typ "
                       "host";

    testrun(NULL == ov_ice_candidate_from_value_string(NULL));

    /* The line itself */

    ov_value *json = ov_value_string(line);
    ov_ice_candidate *c = ov_ice_candidate_from_value_string(json);
    testrun(c);
    testrun(OV_ICE_HOST == c->type);
    testrun(0 == strcmp("abc", (char *)c->foundation));
    testrun(0 == strcmp("192.168.1.2", c->addr));
    testrun(5000 == c->port);
    testrun(2122260223 == c->priority);
    c = ov_ice_candidate_free(c);
    json = ov_value_free(json);

    /* The line within an object, as of a browser */

    json = ov_value_object();
    testrun(ov_value_object_set(json, OV_KEY_CANDIDATE, ov_value_string(line)));
    c = ov_ice_candidate_from_value_string(json);
    testrun(c);
    testrun(OV_ICE_HOST == c->type);
    testrun(5000 == c->port);
    c = ov_ice_candidate_free(c);

    /* Not a string, not a candidate line, not a candidate */

    testrun(ov_value_object_set(json, OV_KEY_CANDIDATE, ov_value_number(1)));
    testrun(NULL == ov_ice_candidate_from_value_string(json));

    testrun(ov_value_object_set(json, OV_KEY_CANDIDATE,
                                ov_value_string(line + strlen("candidate:"))));
    testrun(NULL == ov_ice_candidate_from_value_string(json));

    testrun(ov_value_object_set(json, OV_KEY_CANDIDATE,
                                ov_value_string("candidate:1 1")));
    testrun(NULL == ov_ice_candidate_from_value_string(json));

    testrun(ov_value_object_set(json, OV_KEY_CANDIDATE,
                                ov_value_string("candidate:1 1 UDP")));
    testrun(NULL == ov_ice_candidate_from_value_string(json));

    testrun(ov_value_object_set(
        json, OV_KEY_CANDIDATE,
        ov_value_string("Candidate:abc 1 UDP 2122260223 192.168.1.2 5000 typ "
                        "host")));
    testrun(NULL == ov_ice_candidate_from_value_string(json));

    json = ov_value_free(json);

    // an object without candidate
    json = ov_value_object();
    testrun(NULL == ov_ice_candidate_from_value_string(json));
    json = ov_value_free(json);

    /* The same of a string with length */

    testrun(NULL == ov_ice_candidate_from_string_candidate(NULL, 100));
    testrun(NULL == ov_ice_candidate_from_string_candidate(line, 14));
    testrun(NULL == ov_ice_candidate_from_string_candidate(
                        line + 1, strlen(line) - 1));

    c = ov_ice_candidate_from_string_candidate(line, strlen(line));
    testrun(c);
    testrun(OV_ICE_HOST == c->type);
    testrun(5000 == c->port);
    c = ov_ice_candidate_free(c);

    // cut within the candidate
    testrun(NULL ==
            ov_ice_candidate_from_string_candidate(line, strlen(line) - 9));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_calculate_priority(void) {

    /* priority = 2^24 * type preference + 2^8 * local preference +
     * (256 - component id), RFC 8445 5.1.2.1 */

    ov_ice_stream stream = {0};
    stream.node.type = OV_ICE_STREAM_MAGIC_BYTES;

    ov_ice_base base4 = {0};
    base4.node.type = OV_ICE_BASE_MAGIC_BYTES;
    base4.stream = &stream;
    base4.local.data.sa.ss_family = AF_INET;

    ov_ice_base base6 = base4;
    base6.local.data.sa.ss_family = AF_INET6;

    ov_ice_base base0 = base4;
    base0.local.data.sa.ss_family = AF_UNSPEC;

    ov_ice_candidate c[4] = {0};

    for (size_t i = 0; i < 4; i++) {
        c[i].node.type = OV_ICE_CANDIDATE_MAGIC_BYTES;
        c[i].type = OV_ICE_HOST;
        c[i].component_id = 1;
        c[i].base = &base4;
    }

    /* One interface: the highest local preference */

    testrun(ov_ice_candidate_calculate_priority(&c[0], 1));
    testrun(((126u << 24) | (65535u << 8) | 255) == c[0].priority);
    testrun(((110u << 24) | (65535u << 8) | 255) == c[0].priority_prflx);

    c[0].type = OV_ICE_PEER_REFLEXIVE;
    testrun(ov_ice_candidate_calculate_priority(&c[0], 1));
    testrun(((110u << 24) | (65535u << 8) | 255) == c[0].priority);

    c[0].type = OV_ICE_SERVER_REFLEXIVE;
    testrun(ov_ice_candidate_calculate_priority(&c[0], 1));
    testrun(((100u << 24) | (65535u << 8) | 255) == c[0].priority);

    c[0].type = OV_ICE_RELAYED;
    c[0].component_id = 2;
    testrun(ov_ice_candidate_calculate_priority(&c[0], 1));
    testrun(((65535u << 8) | 254) == c[0].priority);

    c[0].type = OV_ICE_INVALID;
    testrun(ov_ice_candidate_calculate_priority(&c[0], 1));
    testrun(((65535u << 8) | 254) == c[0].priority);

    c[0].type = OV_ICE_HOST;
    c[0].component_id = 1;

    /* More interfaces: IPv6 is preferred over IPv4 (RFC 8421), an address
     * family which is none has no preference */

    testrun(ov_ice_candidate_calculate_priority(&c[0], 2));
    testrun(((126u << 24) | (40000u << 8) | 255) == c[0].priority);

    c[0].base = &base6;
    testrun(ov_ice_candidate_calculate_priority(&c[0], 2));
    testrun(((126u << 24) | (50000u << 8) | 255) == c[0].priority);

    c[0].base = &base0;
    testrun(ov_ice_candidate_calculate_priority(&c[0], 2));
    testrun(((126u << 24) | 255) == c[0].priority);

    c[0].base = &base4;

    /* Candidates of the same type and address family within a stream have
     * different priorities: by their position */

    c[2].type = OV_ICE_SERVER_REFLEXIVE;
    c[3].base = &base6;

    for (size_t i = 0; i < 4; i++)
        testrun(ov_node_push((void **)&stream.candidates.local, &c[i]));

    for (size_t i = 0; i < 4; i++)
        testrun(ov_ice_candidate_calculate_priority(&c[i], 2));

    // two IPv4 host candidates
    testrun(((126u << 24) | (40000u << 8) | 255) == c[0].priority);
    testrun(((126u << 24) | (39999u << 8) | 255) == c[1].priority);
    // the only server reflexive one, the only IPv6 one
    testrun(((100u << 24) | (40000u << 8) | 255) == c[2].priority);
    testrun(((126u << 24) | (50000u << 8) | 255) == c[3].priority);

    testrun(c[0].priority > c[1].priority);
    testrun(c[3].priority > c[0].priority);
    testrun(c[1].priority > c[2].priority);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_mutations(void) {

    /* Whatever arrives as candidate is parsed, or it is not - and what is
     * parsed can be written and parsed again with the same result. Run
     * with the address sanitizer this is the fuzzer of the parser. */

    const char *seeds[] = {
        "1 1 UDP 2122260223 192.168.1.2 5000 typ host",
        "abc+/9 1 udp 1694498815 203.0.113.7 65535 typ srflx raddr 10.0.0.1 "
        "rport 8998 generation 0 ufrag EsAw network-id 1",
        "3 1 udp 41885439 198.51.100.4 3478 typ relay raddr 0.0.0.0 rport 0",
        "4 1 UDP 1 2001:db8::1 5000 typ prflx raddr ::1 rport 9 a b",
        "842163049 1 udp 1677729535 host.example.com 46154 typ host "
        "generation 0 ufrag 4ZcD network-cost 999"};

    const char alphabet[] = " 0123456789abcdefghijklmnopqrstuvwxyz.:+/-";

    uint32_t state = 0x12345678;
    size_t parsed = 0;

    for (size_t i = 0; i < 50000; i++) {

        char buffer[400] = {0};

        const char *seed = seeds[i % (sizeof(seeds) / sizeof(seeds[0]))];
        size_t length = strlen(seed);
        memcpy(buffer, seed, length);

        size_t changes = 1 + (i % 4);

        for (size_t k = 0; k < changes; k++) {

            state = state * 1664525 + 1013904223;
            size_t pos = (state >> 8) % length;

            state = state * 1664525 + 1013904223;
            uint32_t what = (state >> 8) % 4;

            state = state * 1664525 + 1013904223;
            uint32_t value = state >> 8;

            switch (what) {

            case 0:
                // some character of the kind candidates are made of
                buffer[pos] = alphabet[value % (sizeof(alphabet) - 1)];
                break;

            case 1:
                // any octet
                buffer[pos] = (char)(value % 256);
                break;

            case 2:
                // cut
                length = pos + 1;
                break;

            case 3:
                // one character twice
                if (length + 1 < sizeof(buffer)) {
                    memmove(buffer + pos + 1, buffer + pos, length - pos);
                    length++;
                }
                break;
            }
        }

        char *copy = malloc(length);
        testrun(copy);
        memcpy(copy, buffer, length);

        ov_ice_candidate *c = ov_ice_candidate_from_string(copy, length);
        free(copy);

        if (!c)
            continue;

        parsed++;

        testrun(OV_ICE_INVALID != c->type);
        testrun(0 != c->foundation[0]);
        testrun(0 != c->addr[0]);
        testrun(strlen((char *)c->foundation) <= 32);
        testrun(strlen(c->addr) < OV_HOST_NAME_MAX);

        char *out = ov_ice_candidate_to_string(c);
        if (!out) {

            /* A transport this library does not know is a candidate (a
             * transport-extension of the grammar), which a stream
             * ignores, but nothing which is written. */

            testrun((UDP != c->transport) && (DTLS != c->transport) &&
                    (TCP != c->transport) && (TLS != c->transport));

            c = ov_ice_candidate_free(c);
            continue;
        }

        ov_ice_candidate *again =
            ov_ice_candidate_from_string(out, strlen(out));
        testrun(again);

        testrun(again->type == c->type);
        testrun(again->priority == c->priority);
        testrun(again->port == c->port);
        testrun(again->rport == c->rport);
        testrun(again->component_id == c->component_id);
        testrun(0 == strcmp(again->addr, c->addr));
        testrun(0 == strcmp(again->raddr, c->raddr));
        testrun(ov_node_count(again->ext) == ov_node_count(c->ext));

        ov_value *json = ov_ice_candidate_to_value(c);
        testrun(json);
        json = ov_value_free(json);

        out = ov_data_pointer_free(out);
        again = ov_ice_candidate_free(again);
        c = ov_ice_candidate_free(c);
    }

    // some of them are candidates
    testrun(parsed > 1000);
    testrun(parsed < 50000);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_extension_limits(void) {

    ov_ice_candidate *c =
        parse("abc 1 udp 1694498815 203.0.113.7 65535 typ host generation 0");
    testrun(c);
    testrun(1 == ov_node_count(c->ext));

    ov_ice_candidate_extension *ext = c->ext;

    /* Buffers of an extension without content: not written, not copied */

    uint8_t *start = ext->key->start;
    ext->key->start = NULL;

    testrun(NULL == ov_ice_candidate_to_string(c));
    testrun(NULL == ov_ice_candidate_to_value(c));
    testrun(NULL == ov_ice_candidate_copy(c, NULL));

    ext->key->start = start;

    start = ext->val->start;
    ext->val->start = NULL;

    testrun(NULL == ov_ice_candidate_to_string(c));
    testrun(NULL == ov_ice_candidate_to_value(c));
    testrun(NULL == ov_ice_candidate_copy(c, NULL));

    ext->val->start = start;

    /* A length which is no length of a string to print */

    size_t length = ext->key->length;
    ext->key->length = (size_t)INT_MAX + 1;
    testrun(NULL == ov_ice_candidate_to_string(c));
    ext->key->length = length;

    length = ext->val->length;
    ext->val->length = (size_t)INT_MAX + 1;
    testrun(NULL == ov_ice_candidate_to_string(c));
    ext->val->length = length;

    char *out = ov_ice_candidate_to_string(c);
    testrun(out);
    testrun(0 == strcmp(out, "abc 1 udp 1694498815 203.0.113.7 65535 typ host "
                             "generation 0"));
    out = ov_data_pointer_free(out);

    /* No extensions, no value of them */

    testrun(NULL == create_candidate_extensions(NULL));

    /* An extension longer than the default buffer is written in full */

    char *big = calloc(1, IMPL_STRING_MAX + 1);
    testrun(big);
    memset(big, 'x', IMPL_STRING_MAX);

    testrun(add_extension(c, "long", 4, big, 2000));
    testrun(2 == ov_node_count(c->ext));

    out = ov_ice_candidate_to_string(c);
    testrun(out);
    testrun(strlen("abc 1 udp 1694498815 203.0.113.7 65535 typ host "
                   "generation 0 long ") +
                2000 ==
            strlen(out));
    testrun('x' == out[strlen(out) - 1]);
    testrun(0 == strncmp(out,
                         "abc 1 udp 1694498815 203.0.113.7 65535 typ host "
                         "generation 0 long xxxx",
                         strlen("abc 1 udp 1694498815 203.0.113.7 65535 typ "
                                "host generation 0 long xxxx")));
    out = ov_data_pointer_free(out);

    /* ... but there is a limit for the string of a candidate */

    testrun(add_extension(c, "huge", 4, big, IMPL_STRING_MAX));
    testrun(3 == ov_node_count(c->ext));
    testrun(NULL == ov_ice_candidate_to_string(c));

    free(big);
    testrun(NULL == ov_ice_candidate_free(c));

    /* Transport and port are checked for what they are */

    testrun(parses("abc 1 udp 1694498815 203.0.113.7 65535 typ host"));
    testrun(!parses("abc 1 u(p 1694498815 203.0.113.7 65535 typ host"));
    testrun(!parses("abc 1 u@p 1694498815 203.0.113.7 65535 typ host"));
    testrun(!parses("abc 1 udp 1694498815 203.0.113.7 65a35 typ host"));
    testrun(!parses("abc 1 udp 1694498815 203.0.113.7 65536 typ host"));
    testrun(!parses("abc 1 udp 1694498815 203.0.113.7 655350 typ host"));
    testrun(!parses("abc 1 udp 1694498815 203.0.113.7 -1 typ host"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_free_without_session(void) {

    /* A candidate is freed with what points to it, whatever is there of
     * stream, base and session */

    ov_ice_session session = {0};
    ov_ice_stream stream = {0};
    ov_ice_base base = {0};

    session.node.type = OV_ICE_SESSION_MAGIC_BYTES;
    stream.node.type = OV_ICE_STREAM_MAGIC_BYTES;
    base.node.type = OV_ICE_BASE_MAGIC_BYTES;

    /* (1) Candidate of a stream without session */

    ov_ice_candidate *c = ov_ice_candidate_create(&stream);
    testrun(c);
    testrun(&stream == c->stream);
    testrun(ov_node_push((void **)&stream.candidates.remote, c));
    testrun(c == stream.candidates.remote);

    ov_ice_candidate *other = ov_ice_candidate_create(&stream);
    testrun(other);
    testrun(ov_node_push((void **)&stream.candidates.remote, other));
    testrun(2 == ov_node_count(stream.candidates.remote));

    testrun(NULL == ov_ice_candidate_free(c));
    testrun(other == stream.candidates.remote);
    testrun(1 == ov_node_count(stream.candidates.remote));

    testrun(NULL == ov_ice_candidate_free(other));
    testrun(NULL == stream.candidates.remote);

    /* (2) Local candidate of a stream without session, with a base
     * without stream: its timers have no loop to be unset at */

    c = ov_ice_candidate_create(&stream);
    testrun(c);
    c->base = &base;
    c->server.timer.keepalive = 4711;
    c->turn.timer_refresh = 4712;
    c->turn.realm = ov_string_dup("realm");
    c->turn.nonce = ov_string_dup("nonce");
    base.relay = c;
    testrun(ov_node_push((void **)&stream.candidates.local, c));

    testrun(NULL == ov_ice_candidate_free(c));
    testrun(NULL == base.relay);
    testrun(NULL == stream.candidates.local);

    /* (3) Candidate without stream: base without stream, base of a
     * stream without session, base of a session without ICE core */

    c = ov_ice_candidate_create(NULL);
    testrun(c);
    testrun(NULL == c->stream);
    c->base = &base;
    c->server.timer.keepalive = 4711;
    base.relay = c;
    testrun(NULL == ov_ice_candidate_free(c));
    testrun(NULL == base.relay);

    base.stream = &stream;

    c = ov_ice_candidate_create(NULL);
    testrun(c);
    c->base = &base;
    c->turn.timer_refresh = 4712;
    base.relay = c;
    testrun(NULL == ov_ice_candidate_free(c));
    testrun(NULL == base.relay);

    stream.session = &session;

    c = ov_ice_candidate_create(NULL);
    testrun(c);
    c->base = &base;
    c->server.timer.keepalive = 4711;
    c->turn.timer_refresh = 4712;
    base.relay = c;
    testrun(NULL == ov_ice_candidate_free(c));
    testrun(NULL == base.relay);

    /* (4) The relay of the base is another candidate: it stays */

    c = ov_ice_candidate_create(&stream);
    other = ov_ice_candidate_create(&stream);
    testrun(c);
    testrun(other);
    c->base = &base;
    other->base = &base;
    base.relay = other;

    testrun(NULL == ov_ice_candidate_free(c));
    testrun(other == base.relay);
    testrun(NULL == ov_ice_candidate_free(other));
    testrun(NULL == base.relay);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_address_canonical(void) {

    const struct {

        const char *addr;
        const char *expect;

    } cases[] = {
        {"192.0.2.1", "192.0.2.1"},
        {"::1", "::1"},
        {"0:0:0:0:0:0:0:1", "::1"},
        {"0000:0000:0000:0000:0000:0000:0000:0001", "::1"},
        {"::0001", "::1"},
        {"::0.0.0.1", "::1"},
        {"2001:DB8::00AB", "2001:db8::ab"},
        {"2001:db8:0:0:1:0:0:1", "2001:db8::1:0:0:1"},
        // mapped: stays IPv6, as the peers of an IPv6 socket
        {"::ffff:192.0.2.1", "::ffff:192.0.2.1"},
        {"::FFFF:C000:0201", "::ffff:192.0.2.1"},
        {"0:0:0:0:0:ffff:192.0.2.1", "::ffff:192.0.2.1"},
        // no plain IP address: as it is
        {"", ""},
        {"fe80::0001%lo0", "fe80::0001%lo0"},
        {"FE80::0001%1", "FE80::0001%1"},
        {"Host.example.com", "Host.example.com"},
        {"6CB8B4A2-0000-4000-8000-000000000000.local",
         "6CB8B4A2-0000-4000-8000-000000000000.local"},
        {"1.2.3", "1.2.3"},
        {"::0001::", "::0001::"},
        {"[::0001]", "[::0001]"},
        {" ::0001", " ::0001"},
    };

    char out[OV_HOST_NAME_MAX] = {0};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        testrun(ov_ice_candidate_address_canonical(cases[i].addr, out,
                                                   sizeof(out)));
        testrun(0 == strcmp(cases[i].expect, out));

        // in place, and once more changes nothing
        testrun(ov_ice_candidate_address_canonical(out, out, sizeof(out)));
        testrun(0 == strcmp(cases[i].expect, out));

        // the filter sees the address it saw before
        testrun(ov_ice_candidate_ip_is_allowed(cases[i].addr, true) ==
                ov_ice_candidate_ip_is_allowed(out, true));
        testrun(ov_ice_candidate_ip_is_allowed(cases[i].addr, false) ==
                ov_ice_candidate_ip_is_allowed(out, false));
    }

    testrun(!ov_ice_candidate_address_canonical(NULL, out, sizeof(out)));
    testrun(!ov_ice_candidate_address_canonical("::1", NULL, sizeof(out)));

    // does not fit: unchanged
    strcpy(out, "x");
    testrun(!ov_ice_candidate_address_canonical("::1", out, 3));
    testrun(!ov_ice_candidate_address_canonical("::1", out, 0));
    testrun(0 == strcmp("x", out));
    testrun(ov_ice_candidate_address_canonical("0:0:0:0:0:0:0:1", out, 4));
    testrun(0 == strcmp("::1", out));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_ice_candidate_ip_is_allowed(void) {

    testrun(!ov_ice_candidate_ip_is_allowed(NULL, false));
    testrun(!ov_ice_candidate_ip_is_allowed("", false));
    testrun(!ov_ice_candidate_ip_is_allowed("example.local", false));
    testrun(!ov_ice_candidate_ip_is_allowed("not-an-ip", true));

    /* Non-unicast / unroutable targets are ALWAYS rejected */
    testrun(!ov_ice_candidate_ip_is_allowed("0.0.0.0", false));
    testrun(!ov_ice_candidate_ip_is_allowed("0.1.2.3", false));
    testrun(!ov_ice_candidate_ip_is_allowed("224.0.0.1", false));
    testrun(!ov_ice_candidate_ip_is_allowed("239.255.255.250", false));
    testrun(!ov_ice_candidate_ip_is_allowed("240.0.0.1", false));
    testrun(!ov_ice_candidate_ip_is_allowed("255.255.255.255", false));
    testrun(!ov_ice_candidate_ip_is_allowed("::", false));
    testrun(!ov_ice_candidate_ip_is_allowed("ff02::1", false));
    testrun(!ov_ice_candidate_ip_is_allowed("::ffff:0.0.0.0", false));
    testrun(!ov_ice_candidate_ip_is_allowed("::ffff:224.0.0.1", false));

    /* Public unicast IPs are allowed regardless of deny_private */
    testrun(ov_ice_candidate_ip_is_allowed("1.1.1.1", false));
    testrun(ov_ice_candidate_ip_is_allowed("1.1.1.1", true));
    testrun(ov_ice_candidate_ip_is_allowed("8.8.8.8", true));
    testrun(ov_ice_candidate_ip_is_allowed("93.184.216.34", true));
    testrun(ov_ice_candidate_ip_is_allowed("2606:4700:4700::1111", false));
    testrun(ov_ice_candidate_ip_is_allowed("2606:4700:4700::1111", true));
    testrun(ov_ice_candidate_ip_is_allowed("::ffff:1.1.1.1", true));

    /* Private / internal / loopback / metadata ranges: allowed when
     * deny_private == false, rejected when deny_private == true */
    const char *priv[] = {
        "127.0.0.1",           "127.255.255.254",
        "10.0.0.1",            "10.255.255.254",
        "172.16.0.1",          "172.31.255.254",
        "192.168.0.1",         "192.168.255.254",
        "169.254.169.254",     "100.64.0.1",
        "100.127.255.254",     "192.0.2.1",
        "198.18.0.1",          "198.51.100.1",
        "203.0.113.1",         "::1",
        "fc00::1",             "fd12:3456:789a::1",
        "fe80::1",             "fec0::1",
        "2001:db8::1",         "::ffff:127.0.0.1",
        "::ffff:10.0.0.1",     "::ffff:169.254.169.254",
        "::ffff:192.168.1.1",  "64:ff9b::10.0.0.1",
        "64:ff9b::127.0.0.1",
        // IPv4 within: compatible, 6to4, Teredo (server, client inverted)
        "::10.0.0.1",          "::192.168.1.1",
        "2002:0a00:0001::1",   "2002:a9fe:a9fe::",
        "2001:0:0a00:1::1",    "2001:0:404:404:0:0:f5ff:fffe",
        // NAT64 local-use prefix
        "64:ff9b:1::8.8.8.8",
    };

    for (size_t i = 0; i < sizeof(priv) / sizeof(priv[0]); i++) {
        testrun(ov_ice_candidate_ip_is_allowed(priv[i], false));
        testrun(!ov_ice_candidate_ip_is_allowed(priv[i], true));
    }

    /* Boundary checks just outside private blocks */
    testrun(ov_ice_candidate_ip_is_allowed("172.15.255.254", true));
    testrun(ov_ice_candidate_ip_is_allowed("172.32.0.1", true));
    testrun(ov_ice_candidate_ip_is_allowed("100.63.255.254", true));
    testrun(ov_ice_candidate_ip_is_allowed("100.128.0.1", true));

    // the same prefixes with public IPv4 addresses
    testrun(ov_ice_candidate_ip_is_allowed("::8.8.8.8", true));
    testrun(ov_ice_candidate_ip_is_allowed("2002:0808:0808::1", true));
    testrun(ov_ice_candidate_ip_is_allowed("2001:0:404:404:0:0:f7f7:f7f7",
                                           true));
    testrun(ov_ice_candidate_ip_is_allowed("2001:4860::8888", true));

    return testrun_log_success();
}

int test_ov_ice_candidate_ufrag(void) {

    const char *line = "1 1 udp 1000 127.0.0.1 5001 typ host";
    ov_ice_candidate *c = ov_ice_candidate_from_string(line, strlen(line));
    testrun(c);

    // none is named
    testrun(!ov_ice_candidate_is_of_ufrag(NULL, "abcd"));
    testrun(ov_ice_candidate_is_of_ufrag(c, NULL));
    testrun(ov_ice_candidate_is_of_ufrag(c, ""));
    testrun(ov_ice_candidate_is_of_ufrag(c, "abcd"));

    testrun(!ov_ice_candidate_set_ufrag(NULL, "abcd"));
    testrun(!ov_ice_candidate_set_ufrag(c, NULL));
    testrun(!ov_ice_candidate_set_ufrag(c, ""));
    testrun(!ov_ice_candidate_set_ufrag(c, "ab cd"));
    testrun(!ov_ice_candidate_set_ufrag(c, "ab\r\n"));
    testrun(NULL == c->ext);

    testrun(ov_ice_candidate_set_ufrag(c, "abcd"));
    testrun(ov_ice_candidate_is_of_ufrag(c, "abcd"));
    testrun(ov_ice_candidate_is_of_ufrag(c, ""));
    testrun(!ov_ice_candidate_is_of_ufrag(c, "abc"));
    testrun(!ov_ice_candidate_is_of_ufrag(c, "abcde"));
    testrun(!ov_ice_candidate_is_of_ufrag(c, "ABCD"));

    // the one of the candidate stays
    testrun(ov_ice_candidate_set_ufrag(c, "wxyz"));
    testrun(1 == ov_node_count(c->ext));
    testrun(ov_ice_candidate_is_of_ufrag(c, "abcd"));
    testrun(NULL == ov_ice_candidate_free(c));

    line = "1 1 udp 1000 127.0.0.1 5001 typ host generation 0 ufrag Ab+/";
    c = ov_ice_candidate_from_string(line, strlen(line));
    testrun(c);
    testrun(ov_ice_candidate_is_of_ufrag(c, "Ab+/"));
    testrun(!ov_ice_candidate_is_of_ufrag(c, "Ab+"));
    testrun(NULL == ov_ice_candidate_free(c));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_ice_candidate_ufrag);
    testrun_test(test_ov_ice_candidate_from_string);
    testrun_test(test_ov_ice_candidate_type_from_string);
    testrun_test(test_ov_ice_candidate_to_string);
    testrun_test(test_ov_ice_candidate_copy);
    testrun_test(test_ov_ice_candidate_address_family);
    testrun_test(test_ov_ice_candidate_address_canonical);
    testrun_test(test_ov_ice_candidate_ip_is_allowed);
    testrun_test(test_ov_ice_candidate_from_value);
    testrun_test(test_ov_ice_candidate_to_value);
    testrun_test(test_ov_ice_candidate_broken_extension);
    testrun_test(test_ov_ice_candidate_info);
    testrun_test(test_ov_ice_candidate_from_value_string);
    testrun_test(test_ov_ice_candidate_calculate_priority);
    testrun_test(test_ov_ice_candidate_extension_limits);
    testrun_test(test_ov_ice_candidate_free_without_session);
    testrun_test(check_mutations);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);

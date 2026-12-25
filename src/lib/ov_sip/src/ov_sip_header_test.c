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
        @file           ov_sip_header_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        Unit tests for ov_sip_header.c, with the examples of RFC 3261
        (19.1.3, 19.1.4, 20) and messages of RFC 4475 (torture tests).

        ------------------------------------------------------------------------
*/
#include "ov_sip_header.c"
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static ov_memory_pointer mp(const char *string) {

    return ov_sip_pointer_from_string(string);
}

/*----------------------------------------------------------------------------*/

static bool uri_valid(const char *string) {

    ov_sip_uri uri = {0};
    return ov_sip_uri_parse_string(string, &uri);
}

/*----------------------------------------------------------------------------*/

static bool uri_equal(const char *a, const char *b) {

    ov_sip_uri ua = {0};
    ov_sip_uri ub = {0};

    if (!ov_sip_uri_parse_string(a, &ua) || !ov_sip_uri_parse_string(b, &ub))
        return false;

    /* symmetric */

    bool one = ov_sip_uri_equal(&ua, &ub);
    bool two = ov_sip_uri_equal(&ub, &ua);

    OV_ASSERT(one == two);

    return one && two;
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *parse(const char *string) {

    return ov_sip_parse_datagram((const uint8_t *)string, strlen(string),
                                 (ov_sip_message_config){0});
}

/*
 *      ------------------------------------------------------------------------
 *
 *      MEMORY POINTER HELPER
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_sip_pointer(void) {

    ov_memory_pointer abc = mp("abc");

    testrun(ov_sip_pointer_equals(abc, "abc"));
    testrun(!ov_sip_pointer_equals(abc, "ABC"));
    testrun(!ov_sip_pointer_equals(abc, "ab"));
    testrun(!ov_sip_pointer_equals(abc, "abcd"));
    testrun(!ov_sip_pointer_equals(abc, NULL));
    testrun(!ov_sip_pointer_equals((ov_memory_pointer){0}, "abc"));
    testrun(!ov_sip_pointer_equals((ov_memory_pointer){0}, ""));

    testrun(ov_sip_pointer_equals_nocase(abc, "abc"));
    testrun(ov_sip_pointer_equals_nocase(abc, "ABC"));
    testrun(!ov_sip_pointer_equals_nocase(abc, "ab"));
    testrun(!ov_sip_pointer_equals_nocase(abc, "abcd"));
    testrun(!ov_sip_pointer_equals_nocase(abc, NULL));

    testrun(ov_sip_pointer_match(abc, mp("abc")));
    testrun(!ov_sip_pointer_match(abc, mp("aBc")));
    testrun(!ov_sip_pointer_match(abc, mp("abcd")));
    testrun(!ov_sip_pointer_match(abc, (ov_memory_pointer){0}));

    testrun(ov_sip_pointer_match_nocase(abc, mp("aBc")));
    testrun(!ov_sip_pointer_match_nocase(abc, mp("aBcd")));

    /* a view of a part of a string */

    ov_memory_pointer part = {.start = (const uint8_t *)"abcdef",
                              .length = 3};

    testrun(ov_sip_pointer_equals(part, "abc"));

    char *dup = ov_sip_pointer_dup(part);
    testrun(dup);
    testrun(0 == strcmp(dup, "abc"));
    free(dup);

    testrun(NULL == ov_sip_pointer_dup((ov_memory_pointer){0}));

    testrun(NULL == ov_sip_pointer_from_string(NULL).start);
    testrun(3 == ov_sip_pointer_from_string("abc").length);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      URI
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_sip_uri_parse(void) {

    ov_sip_uri uri = {0};

    testrun(!ov_sip_uri_parse((ov_memory_pointer){0}, &uri));
    testrun(!ov_sip_uri_parse(mp("sip:a"), NULL));
    testrun(!ov_sip_uri_parse_string(NULL, &uri));
    testrun(!ov_sip_uri_parse_string("", &uri));

    /* the examples of RFC 3261 19.1.3 */

    testrun(ov_sip_uri_parse_string("sip:alice@atlanta.com", &uri));
    testrun(uri.sip);
    testrun(!uri.secure);
    testrun(ov_sip_pointer_equals(uri.scheme, "sip"));
    testrun(ov_sip_pointer_equals(uri.user, "alice"));
    testrun(NULL == uri.password.start);
    testrun(ov_sip_pointer_equals(uri.host, "atlanta.com"));
    testrun(!uri.ipv6);
    testrun(0 == uri.port);
    testrun(0 == uri.params.count);
    testrun(NULL == uri.headers.start);
    testrun(5060 == ov_sip_uri_port(&uri));

    testrun(ov_sip_uri_parse_string(
        "sip:alice:secretword@atlanta.com;transport=tcp", &uri));
    testrun(ov_sip_pointer_equals(uri.user, "alice"));
    testrun(ov_sip_pointer_equals(uri.password, "secretword"));
    testrun(ov_sip_pointer_equals(uri.host, "atlanta.com"));
    testrun(1 == uri.params.count);
    testrun(ov_sip_pointer_equals(uri.params.item[0].name, "transport"));
    testrun(ov_sip_pointer_equals(uri.params.item[0].value, "tcp"));
    testrun(ov_sip_params_get(&uri.params, "TRANSPORT"));
    testrun(!ov_sip_params_get(&uri.params, "transpor"));
    testrun(!ov_sip_params_get(&uri.params, NULL));
    testrun(!ov_sip_params_get(NULL, "transport"));

    testrun(ov_sip_uri_parse_string(
        "sips:alice@atlanta.com?subject=project%20x&priority=urgent", &uri));
    testrun(uri.sip);
    testrun(uri.secure);
    testrun(ov_sip_pointer_equals(uri.headers,
                                  "subject=project%20x&priority=urgent"));
    testrun(5061 == ov_sip_uri_port(&uri));

    testrun(ov_sip_uri_parse_string(
        "sip:+1-212-555-1212:1234@gateway.com;user=phone", &uri));
    testrun(ov_sip_pointer_equals(uri.user, "+1-212-555-1212"));
    testrun(ov_sip_pointer_equals(uri.password, "1234"));
    testrun(ov_sip_pointer_equals(uri.host, "gateway.com"));

    testrun(ov_sip_uri_parse_string("sips:1212@gateway.com", &uri));

    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.4", &uri));
    testrun(ov_sip_pointer_equals(uri.host, "192.0.2.4"));

    testrun(ov_sip_uri_parse_string(
        "sip:atlanta.com;method=REGISTER?to=alice%40atlanta.com", &uri));
    testrun(NULL == uri.user.start);
    testrun(ov_sip_pointer_equals(uri.host, "atlanta.com"));
    testrun(ov_sip_pointer_equals(uri.params.item[0].name, "method"));
    testrun(ov_sip_pointer_equals(uri.headers, "to=alice%40atlanta.com"));

    testrun(ov_sip_uri_parse_string(
        "sip:alice;day=tuesday@atlanta.com", &uri));
    testrun(ov_sip_pointer_equals(uri.user, "alice;day=tuesday"));
    testrun(0 == uri.params.count);

    /* port, parameter without value, IPv6 */

    testrun(ov_sip_uri_parse_string("sip:bob@biloxi.com:5070;lr", &uri));
    testrun(5070 == uri.port);
    testrun(5070 == ov_sip_uri_port(&uri));
    testrun(1 == uri.params.count);
    testrun(ov_sip_pointer_equals(uri.params.item[0].name, "lr"));
    testrun(NULL == uri.params.item[0].value.start);

    testrun(ov_sip_uri_parse_string("sip:bob@[2001:db8::1]:5062;transport=tcp",
                                    &uri));
    testrun(uri.ipv6);
    testrun(ov_sip_pointer_equals(uri.host, "2001:db8::1"));
    testrun(5062 == uri.port);

    testrun(ov_sip_uri_parse_string("sip:[::1]", &uri));
    testrun(uri.ipv6);
    testrun(0 == uri.port);

    testrun(ov_sip_uri_parse_string("sip:host;transport=tls", &uri));
    testrun(5061 == ov_sip_uri_port(&uri));

    testrun(ov_sip_uri_parse_string("SIP:Host.Example.COM.", &uri));
    testrun(uri.sip);

    /* another scheme is valid, but no SIP URI */

    testrun(ov_sip_uri_parse_string("tel:+358-555-1234567;postd=pp22", &uri));
    testrun(!uri.sip);
    testrun(ov_sip_pointer_equals(uri.scheme, "tel"));
    testrun(NULL == uri.host.start);

    testrun(ov_sip_uri_parse_string("http://example.com/path?a=b", &uri));
    testrun(!uri.sip);

    /* invalid */

    testrun(!uri_valid("sip:"));
    testrun(!uri_valid("sip"));
    testrun(!uri_valid(":alice@atlanta.com"));
    testrun(!uri_valid("1sip:alice@atlanta.com"));
    testrun(!uri_valid("sip:@atlanta.com"));
    testrun(!uri_valid("sip:alice@"));
    testrun(!uri_valid("sip:alice@atlanta.com:"));
    testrun(!uri_valid("sip:alice@atlanta.com:0"));
    testrun(!uri_valid("sip:alice@atlanta.com:65536"));
    testrun(!uri_valid("sip:alice@atlanta.com:5o60"));
    testrun(!uri_valid("sip:alice@atlanta..com"));
    testrun(!uri_valid("sip:alice@-atlanta.com"));
    testrun(!uri_valid("sip:alice@atlanta-.com"));
    testrun(!uri_valid("sip:alice@atlanta_com"));
    testrun(!uri_valid("sip:alice@atlanta.com;"));
    testrun(!uri_valid("sip:alice@atlanta.com;=a"));
    testrun(!uri_valid("sip:alice@atlanta.com;a="));
    testrun(!uri_valid("sip:alice@atlanta.com;a=b;a=c"));
    testrun(!uri_valid("sip:alice@atlanta.com;a=b;A=c"));
    testrun(!uri_valid("sip:alice@atlanta.com?"));
    testrun(!uri_valid("sip:alice@atlanta.com?a"));
    testrun(!uri_valid("sip:alice@atlanta.com?=b"));
    testrun(!uri_valid("sip:alice@atlanta.com?a=b&"));
    testrun(!uri_valid("sip:alice@atlanta.com?a=b&&c=d"));
    testrun(!uri_valid("sip:al ice@atlanta.com"));
    testrun(!uri_valid("sip:alice@atlanta.com "));
    testrun(!uri_valid("sip:alice@atlanta.com\r\n"));
    testrun(!uri_valid("sip:al%ice@atlanta.com"));
    testrun(!uri_valid("sip:alice%4@atlanta.com"));
    testrun(!uri_valid("sip:alice%@atlanta.com"));
    testrun(!uri_valid("sip:a<b@atlanta.com"));
    testrun(!uri_valid("sip:a\"b@atlanta.com"));
    testrun(!uri_valid("sip:alice@[2001:db8::1"));
    testrun(!uri_valid("sip:alice@[atlanta.com]"));
    testrun(!uri_valid("sip:alice@[]"));
    testrun(!uri_valid("sip:alice@[::1]5060"));
    testrun(!uri_valid("tel:"));
    testrun(!uri_valid("tel:+1 2"));

    /* valid escapes and the characters of each part */

    testrun(uri_valid("sip:%61lice@atlanta.com"));
    testrun(uri_valid("sip:a&b=c+d$e,f;g?h/i@atlanta.com"));
    testrun(uri_valid("sip:alice:p&=+$,@atlanta.com"));
    testrun(uri_valid("sip:alice:@atlanta.com"));
    testrun(uri_valid("sip:alice@atlanta.com;a=[x]/:&+$"));
    testrun(uri_valid("sip:alice@atlanta.com?a="));
    testrun(uri_valid("sip:alice@atlanta.com?a=[]/?:+$"));

    /* too many parameters are an error, not ignored */

    char many[512] = "sip:host";

    for (size_t i = 0; i < OV_SIP_PARAMS_MAX; i++) {

        char param[16] = {0};
        snprintf(param, sizeof(param), ";p%zu=x", i);
        strcat(many, param);
    }

    testrun(ov_sip_uri_parse_string(many, &uri));
    testrun(OV_SIP_PARAMS_MAX == uri.params.count);

    strcat(many, ";last=x");
    testrun(!ov_sip_uri_parse_string(many, &uri));

    /* nothing is read behind the length */

    testrun(ov_sip_uri_parse(
        (ov_memory_pointer){.start = (const uint8_t *)"sip:a@b:5 0",
                            .length = 9},
        &uri));
    testrun(5 == uri.port);

    testrun(0 == ov_sip_uri_port(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_uri_equal(void) {

    ov_sip_uri uri = {0};

    testrun(!ov_sip_uri_equal(NULL, NULL));
    testrun(!ov_sip_uri_equal(&uri, &uri));

    /* RFC 3261 19.1.4: equivalent */

    testrun(uri_equal("sip:%61lice@atlanta.com;transport=TCP",
                      "sip:alice@AtLanTa.CoM;Transport=tcp"));

    testrun(uri_equal("sip:carol@chicago.com",
                      "sip:carol@chicago.com;newparam=5"));
    testrun(uri_equal("sip:carol@chicago.com",
                      "sip:carol@chicago.com;security=on"));
    testrun(uri_equal("sip:carol@chicago.com;newparam=5",
                      "sip:carol@chicago.com;security=on"));

    testrun(uri_equal(
        "sip:biloxi.com;transport=tcp;method=REGISTER?to=sip:bob%40biloxi.com",
        "sip:biloxi.com;method=REGISTER;transport=tcp?to=sip:bob%40biloxi.com"));

    testrun(uri_equal("sip:alice@atlanta.com?subject=project%20x&priority=urgent",
                      "sip:alice@atlanta.com?priority=urgent&subject=project%20x"));

    /* RFC 3261 19.1.4: not equivalent */

    testrun(!uri_equal("SIP:ALICE@AtLanTa.CoM;Transport=udp",
                       "sip:alice@AtLanTa.CoM;Transport=UDP"));

    testrun(!uri_equal("sip:bob@biloxi.com", "sip:bob@biloxi.com:5060"));

    testrun(!uri_equal("sip:bob@biloxi.com",
                       "sip:bob@biloxi.com;transport=udp"));

    testrun(!uri_equal("sip:bob@biloxi.com", "sip:bob@biloxi.com:6000;"
                                             "transport=tcp"));

    testrun(!uri_equal("sip:carol@chicago.com",
                       "sip:carol@chicago.com?Subject=next%20meeting"));

    testrun(!uri_equal("sip:bob@phone21.boxesbybob.com",
                       "sip:bob@192.0.2.4"));

    /* sip and sips, userinfo, parameters which are never ignored */

    testrun(!uri_equal("sip:bob@biloxi.com", "sips:bob@biloxi.com"));
    testrun(!uri_equal("sip:bob@biloxi.com", "sip:biloxi.com"));
    testrun(!uri_equal("sip:bob@biloxi.com", "sip:bob:pw@biloxi.com"));
    testrun(!uri_equal("sip:bob:pw@biloxi.com", "sip:bob:PW@biloxi.com"));
    testrun(uri_equal("sip:bob:pw@biloxi.com", "sip:bob:pw@biloxi.com"));

    testrun(!uri_equal("sip:bob@biloxi.com", "sip:bob@biloxi.com;user=phone"));
    testrun(!uri_equal("sip:bob@biloxi.com", "sip:bob@biloxi.com;ttl=1"));
    testrun(!uri_equal("sip:bob@biloxi.com",
                       "sip:bob@biloxi.com;method=INVITE"));
    testrun(!uri_equal("sip:bob@biloxi.com",
                       "sip:bob@biloxi.com;maddr=192.0.2.1"));

    testrun(!uri_equal("sip:bob@biloxi.com;a=1", "sip:bob@biloxi.com;a=2"));
    testrun(!uri_equal("sip:bob@biloxi.com;a", "sip:bob@biloxi.com;a=2"));
    testrun(uri_equal("sip:bob@biloxi.com;lr", "sip:bob@biloxi.com;LR"));

    /* an escaped reserved character is not the character itself, the
     * digits of an escape are compared without case */

    testrun(!uri_equal("sip:a%3Bb@biloxi.com", "sip:a;b@biloxi.com"));
    testrun(uri_equal("sip:a%3Bb@biloxi.com", "sip:a%3bb@biloxi.com"));
    testrun(!uri_equal("sip:a%3Bb@biloxi.com", "sip:a%3Cb@biloxi.com"));

    /* some other scheme is never equivalent */

    testrun(!uri_equal("tel:123", "tel:123"));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      HEADER VALUES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_sip_value_next(void) {

    size_t offset = 0;
    ov_memory_pointer item = {0};

    testrun(!ov_sip_value_next((ov_memory_pointer){0}, &offset, &item));
    testrun(!ov_sip_value_next(mp("a"), NULL, &item));
    testrun(!ov_sip_value_next(mp("a"), &offset, NULL));

    ov_memory_pointer value =
        mp("<sip:a@b;x=1,2>;q=1 ,\r\n \"Mr, \\\"X\\\"\" <sip:c@d> , e ,, f,");

    testrun(ov_sip_value_next(value, &offset, &item));
    testrun(ov_sip_pointer_equals(item, "<sip:a@b;x=1,2>;q=1"));

    testrun(ov_sip_value_next(value, &offset, &item));
    testrun(ov_sip_pointer_equals(item, "\"Mr, \\\"X\\\"\" <sip:c@d>"));

    testrun(ov_sip_value_next(value, &offset, &item));
    testrun(ov_sip_pointer_equals(item, "e"));

    /* empty items are skipped */

    testrun(ov_sip_value_next(value, &offset, &item));
    testrun(ov_sip_pointer_equals(item, "f"));

    testrun(!ov_sip_value_next(value, &offset, &item));
    testrun(!ov_sip_value_next(value, &offset, &item));

    /* a single value */

    offset = 0;
    testrun(ov_sip_value_next(mp("  one  "), &offset, &item));
    testrun(ov_sip_pointer_equals(item, "one"));
    testrun(!ov_sip_value_next(mp("  one  "), &offset, &item));

    /* quotes and brackets which do not end */

    offset = 0;
    testrun(!ov_sip_value_next(mp("\"a, b"), &offset, &item));
    offset = 0;
    testrun(!ov_sip_value_next(mp("\"a, b\\"), &offset, &item));
    offset = 0;
    testrun(!ov_sip_value_next(mp("<a, b"), &offset, &item));
    offset = 0;
    testrun(!ov_sip_value_next(mp("a>, b"), &offset, &item));
    offset = 0;
    testrun(!ov_sip_value_next(mp("<<a>, b"), &offset, &item));

    offset = 0;
    testrun(!ov_sip_value_next(mp(""), &offset, &item));
    offset = 0;
    testrun(!ov_sip_value_next(mp(" , ,"), &offset, &item));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_address_parse(void) {

    ov_sip_address address = {0};

    testrun(!ov_sip_address_parse((ov_memory_pointer){0}, &address));
    testrun(!ov_sip_address_parse(mp("sip:a@b"), NULL));
    testrun(!ov_sip_address_parse(mp(""), &address));
    testrun(!ov_sip_address_parse(mp("  "), &address));

    /* the examples of RFC 3261 20.10, 20.20, 20.39 */

    testrun(ov_sip_address_parse(
        mp("\"A. G. Bell\" <sip:agb@bell-telephone.com> ;tag=a48s"),
        &address));
    testrun(ov_sip_pointer_equals(address.display, "A. G. Bell"));
    testrun(ov_sip_pointer_equals(address.uri, "sip:agb@bell-telephone.com"));
    testrun(1 == address.params.count);
    testrun(ov_sip_pointer_equals(
        ov_sip_params_get(&address.params, "tag")->value, "a48s"));
    testrun(!address.wildcard);

    testrun(ov_sip_address_parse(
        mp("sip:+12125551212@server.phone2net.com;tag=887s"), &address));
    testrun(0 == address.display.length);
    testrun(ov_sip_pointer_equals(address.uri,
                                  "sip:+12125551212@server.phone2net.com"));
    testrun(ov_sip_pointer_equals(
        ov_sip_params_get(&address.params, "TAG")->value, "887s"));

    testrun(ov_sip_address_parse(
        mp("Anonymous <sip:c8oqz84zk7z@privacy.org>;tag=hyh8"), &address));
    testrun(ov_sip_pointer_equals(address.display, "Anonymous"));

    testrun(ov_sip_address_parse(
        mp("The Operator <sip:operator@cs.columbia.edu>;tag=287447"),
        &address));
    testrun(ov_sip_pointer_equals(address.display, "The Operator"));

    testrun(ov_sip_address_parse(
        mp("\"Mr. Watson\" <sip:watson@worcester.bell-telephone.com>"
           ";q=0.7; expires=3600"),
        &address));
    testrun(2 == address.params.count);
    testrun(ov_sip_pointer_equals(
        ov_sip_params_get(&address.params, "q")->value, "0.7"));
    testrun(ov_sip_pointer_equals(
        ov_sip_params_get(&address.params, "expires")->value, "3600"));

    /* parameters of the URI are within the brackets, those of the
     * header behind them */

    testrun(ov_sip_address_parse(mp("<sip:alice@atlanta.com;lr>;x=y"),
                                 &address));
    testrun(ov_sip_pointer_equals(address.uri, "sip:alice@atlanta.com;lr"));
    testrun(1 == address.params.count);

    /* without brackets all parameters are those of the header */

    testrun(ov_sip_address_parse(mp("sip:alice@atlanta.com;tag=1;lr"),
                                 &address));
    testrun(ov_sip_pointer_equals(address.uri, "sip:alice@atlanta.com"));
    testrun(2 == address.params.count);

    /* quoted value, whitespace (folded line included) at each place */

    testrun(ov_sip_address_parse(
        mp(" \"a \\\" <b>\"\r\n <sip:a@b> ;\r\n\tx = \"q;u,o\\\"ted\" ; y"),
        &address));
    testrun(ov_sip_pointer_equals(address.display, "a \\\" <b>"));
    testrun(ov_sip_pointer_equals(address.uri, "sip:a@b"));
    testrun(2 == address.params.count);
    testrun(ov_sip_pointer_equals(address.params.item[0].name, "x"));
    testrun(ov_sip_pointer_equals(address.params.item[0].value,
                                  "q;u,o\\\"ted"));
    testrun(ov_sip_pointer_equals(address.params.item[1].name, "y"));
    testrun(NULL == address.params.item[1].value.start);

    testrun(ov_sip_address_parse(mp("<sip:a@[::1]:5060>;received=[::1]"),
                                 &address));

    /* Contact: * */

    testrun(ov_sip_address_parse(mp(" * "), &address));
    testrun(address.wildcard);
    testrun(!ov_sip_address_parse(mp("*;q=1"), &address));

    /* invalid */

    testrun(!ov_sip_address_parse(mp("<sip:a@b"), &address));
    testrun(!ov_sip_address_parse(mp("\"a <sip:a@b>"), &address));
    testrun(!ov_sip_address_parse(mp("\"a\" sip:a@b"), &address));
    testrun(!ov_sip_address_parse(mp("a\"b <sip:a@b>"), &address));
    testrun(!ov_sip_address_parse(mp("<>"), &address));
    testrun(!ov_sip_address_parse(mp("<a@b>"), &address));
    testrun(!ov_sip_address_parse(mp("<sip:a@b> x=y"), &address));
    testrun(!ov_sip_address_parse(mp("<sip:a@b>;"), &address));
    testrun(!ov_sip_address_parse(mp("<sip:a@b>;=y"), &address));
    testrun(!ov_sip_address_parse(mp("<sip:a@b>;x="), &address));
    testrun(!ov_sip_address_parse(mp("<sip:a@b>;x=\"y"), &address));
    testrun(!ov_sip_address_parse(mp("<sip:a@b>;x=y z"), &address));
    testrun(!ov_sip_address_parse(mp("sip:a@b?c=d"), &address));
    testrun(!ov_sip_address_parse(mp("sip:a,b@c"), &address));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_via_parse(void) {

    ov_sip_via via = {0};

    testrun(!ov_sip_via_parse((ov_memory_pointer){0}, &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0/UDP a"), NULL));

    /* the examples of RFC 3261 20.42 */

    testrun(ov_sip_via_parse(
        mp("SIP/2.0/UDP erlang.bell-telephone.com:5060;branch=z9hG4bK87asdks7"),
        &via));
    testrun(ov_sip_pointer_equals(via.transport, "UDP"));
    testrun(ov_sip_pointer_equals(via.host, "erlang.bell-telephone.com"));
    testrun(5060 == via.port);
    testrun(1 == via.params.count);
    testrun(ov_sip_pointer_equals(
        ov_sip_params_get(&via.params, "branch")->value, "z9hG4bK87asdks7"));

    testrun(ov_sip_via_parse(mp("SIP/2.0/UDP 192.0.2.1:5060 ;received=192.0.2.207"
                                ";branch=z9hG4bK77asjd"),
                             &via));
    testrun(ov_sip_pointer_equals(via.host, "192.0.2.1"));
    testrun(2 == via.params.count);
    testrun(ov_sip_pointer_equals(
        ov_sip_params_get(&via.params, "received")->value, "192.0.2.207"));

    testrun(ov_sip_via_parse(
        mp("SIP / 2.0 / UDP first.example.com: 4000;ttl=16"
           ";maddr=224.2.0.1 ;branch=z9hG4bKa7c6a8dlze.1"),
        &via));
    testrun(ov_sip_pointer_equals(via.transport, "UDP"));
    testrun(ov_sip_pointer_equals(via.host, "first.example.com"));
    testrun(4000 == via.port);
    testrun(3 == via.params.count);

    /* without port, rport without value (RFC 3581), IPv6 */

    testrun(ov_sip_via_parse(mp("SIP/2.0/TCP host;rport;branch=z9hG4bKx"),
                             &via));
    testrun(0 == via.port);
    testrun(ov_sip_params_get(&via.params, "rport"));
    testrun(NULL == ov_sip_params_get(&via.params, "rport")->value.start);

    testrun(ov_sip_via_parse(
        mp("SIP/2.0/TLS [2001:db8::9:1]:5061;branch=z9hG4bKx"), &via));
    testrun(via.ipv6);
    testrun(ov_sip_pointer_equals(via.host, "2001:db8::9:1"));
    testrun(5061 == via.port);
    testrun(ov_sip_pointer_equals(via.transport, "TLS"));

    testrun(ov_sip_via_parse(mp("sip/2.0/udp host"), &via));
    testrun(0 == via.params.count);

    testrun(ov_sip_via_parse(mp("SIP/2.0/UDP host;received=[::1]"), &via));

    /* invalid */

    testrun(!ov_sip_via_parse(mp(""), &via));
    testrun(!ov_sip_via_parse(mp("SIP"), &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0"), &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0/UDP"), &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0/UDP "), &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0/UDPhost"), &via));
    testrun(!ov_sip_via_parse(mp("SIP/1.0/UDP host"), &via));
    testrun(!ov_sip_via_parse(mp("HTTP/2.0/UDP host"), &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0//host"), &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0/UDP host:"), &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0/UDP host:0"), &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0/UDP host:70000"), &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0/UDP ho st"), &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0/UDP host branch=x"), &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0/UDP host;"), &via));
    testrun(!ov_sip_via_parse(mp("SIP/2.0/UDP [::1"), &via));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_cseq_parse(void) {

    ov_sip_cseq cseq = {0};

    testrun(!ov_sip_cseq_parse((ov_memory_pointer){0}, &cseq));
    testrun(!ov_sip_cseq_parse(mp("1 INVITE"), NULL));

    testrun(ov_sip_cseq_parse(mp("4711 INVITE"), &cseq));
    testrun(4711 == cseq.number);
    testrun(ov_sip_pointer_equals(cseq.method, "INVITE"));

    testrun(ov_sip_cseq_parse(mp("  0 \t ACK  "), &cseq));
    testrun(0 == cseq.number);
    testrun(ov_sip_pointer_equals(cseq.method, "ACK"));

    /* less than 2**31 */

    testrun(ov_sip_cseq_parse(mp("2147483647 BYE"), &cseq));
    testrun(2147483647 == cseq.number);
    testrun(!ov_sip_cseq_parse(mp("2147483648 BYE"), &cseq));
    testrun(!ov_sip_cseq_parse(mp("99999999999999999999 BYE"), &cseq));

    testrun(!ov_sip_cseq_parse(mp(""), &cseq));
    testrun(!ov_sip_cseq_parse(mp("INVITE"), &cseq));
    testrun(!ov_sip_cseq_parse(mp("1"), &cseq));
    testrun(!ov_sip_cseq_parse(mp("1 "), &cseq));
    testrun(!ov_sip_cseq_parse(mp("1INVITE"), &cseq));
    testrun(!ov_sip_cseq_parse(mp("-1 INVITE"), &cseq));
    testrun(!ov_sip_cseq_parse(mp("1 IN VITE"), &cseq));
    testrun(!ov_sip_cseq_parse(mp("1 INVITE;x"), &cseq));

    uint32_t number = 0;

    testrun(ov_sip_number_parse(mp("70"), &number));
    testrun(70 == number);
    testrun(ov_sip_number_parse(mp("4294967295"), &number));
    testrun(UINT32_MAX == number);
    testrun(!ov_sip_number_parse(mp("4294967296"), &number));
    testrun(!ov_sip_number_parse(mp(""), &number));
    testrun(!ov_sip_number_parse(mp(" 1"), &number));
    testrun(!ov_sip_number_parse(mp("1 "), &number));
    testrun(!ov_sip_number_parse(mp("+1"), &number));
    testrun(!ov_sip_number_parse(mp("1"), NULL));
    testrun(!ov_sip_number_parse((ov_memory_pointer){0}, &number));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      HEADER OF A MESSAGE
 *
 *      ------------------------------------------------------------------------
 */

/* The INVITE of RFC 3261 7.1, with compact forms, folded lines, several
 * values per line and a header in several lines */
static const char *invite =
    "INVITE sip:bob@biloxi.com SIP/2.0\r\n"
    "v: SIP/2.0/UDP pc33.atlanta.com;branch=z9hG4bK776asdhds ,\r\n"
    "  SIP/2.0/TCP proxy.example.com:5070;branch=z9hG4bK2\r\n"
    "Via: SIP/2.0/UDP third.example.com;branch=z9hG4bK3\r\n"
    "Max-Forwards: 70\r\n"
    "t: Bob <sip:bob@biloxi.com>\r\n"
    "F : Alice <sip:alice@atlanta.com>;tag=1928301774\r\n"
    "i: a84b4c76e66710@pc33.atlanta.com\r\n"
    "CSeq: 314159 INVITE\r\n"
    "m: <sip:alice@pc33.atlanta.com>, \"x, y\" <sip:other@pc33.atlanta.com>\r\n"
    "Route: <sip:p1.example.com;lr>\r\n"
    "Subject: one\r\n"
    "ROUTE: <sip:p2.example.com;lr>, <sip:p3.example.com;lr>\r\n"
    "k: 100rel, timer\r\n"
    "Supported: path\r\n"
    "c: application/sdp\r\n"
    "l: 4\r\n"
    "\r\n"
    "v=0\n";

/*----------------------------------------------------------------------------*/

int test_ov_sip_message_header(void) {

    ov_sip_message *msg = parse(invite);
    testrun(msg);

    ov_sip_header header = {.name = mp("v")};

    testrun(ov_sip_header_is(&header, "Via"));
    testrun(ov_sip_header_is(&header, "via"));
    testrun(ov_sip_header_is(&header, "V"));
    testrun(!ov_sip_header_is(&header, "Vi"));
    testrun(!ov_sip_header_is(&header, "To"));
    testrun(!ov_sip_header_is(&header, NULL));
    testrun(!ov_sip_header_is(NULL, "Via"));

    header.name = mp("VIA");
    testrun(ov_sip_header_is(&header, "v"));
    testrun(ov_sip_header_is(&header, "Via"));

    header.name = mp("Subject");
    testrun(ov_sip_header_is(&header, "s"));
    testrun(!ov_sip_header_is(&header, "Supported"));

    testrun(2 == ov_sip_message_header_count(msg, "Via"));
    testrun(2 == ov_sip_message_header_count(msg, "v"));
    testrun(2 == ov_sip_message_header_count(msg, "Route"));
    testrun(2 == ov_sip_message_header_count(msg, "Supported"));
    testrun(1 == ov_sip_message_header_count(msg, "Call-ID"));
    testrun(1 == ov_sip_message_header_count(msg, "Content-Length"));
    testrun(0 == ov_sip_message_header_count(msg, "Record-Route"));
    testrun(0 == ov_sip_message_header_count(NULL, "Via"));
    testrun(0 == ov_sip_message_header_count(msg, NULL));

    testrun(ov_sip_message_header(msg, "Content-Type"));
    testrun(ov_sip_pointer_equals(
        ov_sip_message_header(msg, "Content-Type")->value, "application/sdp"));
    testrun(!ov_sip_message_header(msg, "Expires"));

    /* each value of a header, over lines and lists */

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};
    ov_sip_via via = {0};

    testrun(ov_sip_message_value_next(msg, "Via", &iter, &item));
    testrun(ov_sip_via_parse(item, &via));
    testrun(ov_sip_pointer_equals(via.host, "pc33.atlanta.com"));

    testrun(ov_sip_message_value_next(msg, "Via", &iter, &item));
    testrun(ov_sip_via_parse(item, &via));
    testrun(ov_sip_pointer_equals(via.host, "proxy.example.com"));
    testrun(5070 == via.port);

    testrun(ov_sip_message_value_next(msg, "Via", &iter, &item));
    testrun(ov_sip_via_parse(item, &via));
    testrun(ov_sip_pointer_equals(via.host, "third.example.com"));

    testrun(!ov_sip_message_value_next(msg, "Via", &iter, &item));
    testrun(!ov_sip_message_value_next(msg, "Via", &iter, &item));

    iter = (ov_sip_value_iterator){0};

    testrun(ov_sip_message_value_next(msg, "Route", &iter, &item));
    testrun(ov_sip_pointer_equals(item, "<sip:p1.example.com;lr>"));
    testrun(ov_sip_message_value_next(msg, "Route", &iter, &item));
    testrun(ov_sip_pointer_equals(item, "<sip:p2.example.com;lr>"));
    testrun(ov_sip_message_value_next(msg, "Route", &iter, &item));
    testrun(ov_sip_pointer_equals(item, "<sip:p3.example.com;lr>"));
    testrun(!ov_sip_message_value_next(msg, "Route", &iter, &item));

    iter = (ov_sip_value_iterator){0};

    testrun(ov_sip_message_value_next(msg, "Contact", &iter, &item));
    testrun(ov_sip_pointer_equals(item, "<sip:alice@pc33.atlanta.com>"));
    testrun(ov_sip_message_value_next(msg, "Contact", &iter, &item));
    testrun(ov_sip_pointer_equals(item,
                                  "\"x, y\" <sip:other@pc33.atlanta.com>"));
    testrun(!ov_sip_message_value_next(msg, "Contact", &iter, &item));

    iter = (ov_sip_value_iterator){0};
    testrun(!ov_sip_message_value_next(msg, "Record-Route", &iter, &item));
    testrun(!ov_sip_message_value_next(NULL, "Via", &iter, &item));
    testrun(!ov_sip_message_value_next(msg, NULL, &iter, &item));
    testrun(!ov_sip_message_value_next(msg, "Via", NULL, &item));
    testrun(!ov_sip_message_value_next(msg, "Via", &iter, NULL));

    testrun(ov_sip_message_has_token(msg, "Supported", "100rel"));
    testrun(ov_sip_message_has_token(msg, "Supported", "TIMER"));
    testrun(ov_sip_message_has_token(msg, "Supported", "path"));
    testrun(!ov_sip_message_has_token(msg, "Supported", "pat"));
    testrun(!ov_sip_message_has_token(msg, "Require", "100rel"));
    testrun(!ov_sip_message_has_token(msg, "Supported", NULL));

    /* typed access */

    ov_sip_address address = {0};
    ov_sip_cseq cseq = {0};
    ov_memory_pointer call_id = {0};
    ov_memory_pointer method = {0};
    uint32_t number = 0;

    testrun(!ov_sip_message_is_response(msg));
    testrun(!ov_sip_message_is_response(NULL));

    testrun(ov_sip_message_method(msg, &method));
    testrun(ov_sip_pointer_equals(method, "INVITE"));
    testrun(ov_sip_message_method_is(msg, "INVITE"));
    testrun(!ov_sip_message_method_is(msg, "invite"));
    testrun(!ov_sip_message_method_is(msg, "ACK"));

    testrun(ov_sip_message_get_via(msg, &via));
    testrun(ov_sip_pointer_equals(via.host, "pc33.atlanta.com"));
    testrun(ov_sip_pointer_equals(
        ov_sip_params_get(&via.params, "branch")->value, "z9hG4bK776asdhds"));

    testrun(ov_sip_message_get_from(msg, &address));
    testrun(ov_sip_pointer_equals(address.display, "Alice"));
    testrun(ov_sip_pointer_equals(address.uri, "sip:alice@atlanta.com"));
    testrun(ov_sip_pointer_equals(
        ov_sip_params_get(&address.params, "tag")->value, "1928301774"));

    testrun(ov_sip_message_get_to(msg, &address));
    testrun(ov_sip_pointer_equals(address.uri, "sip:bob@biloxi.com"));
    testrun(!ov_sip_params_get(&address.params, "tag"));

    testrun(ov_sip_message_get_cseq(msg, &cseq));
    testrun(314159 == cseq.number);

    testrun(ov_sip_message_get_call_id(msg, &call_id));
    testrun(ov_sip_pointer_equals(call_id, "a84b4c76e66710@pc33.atlanta.com"));

    testrun(ov_sip_message_get_contact(msg, &address));
    testrun(ov_sip_pointer_equals(address.uri, "sip:alice@pc33.atlanta.com"));

    testrun(ov_sip_message_get_number(msg, "Max-Forwards", &number));
    testrun(70 == number);
    testrun(ov_sip_message_get_number(msg, "Content-Length", &number));
    testrun(4 == number);
    testrun(!ov_sip_message_get_number(msg, "Expires", &number));
    testrun(!ov_sip_message_get_number(msg, "Subject", &number));

    testrun(!ov_sip_message_get_via(NULL, &via));
    testrun(!ov_sip_message_get_via(msg, NULL));
    testrun(!ov_sip_message_get_from(msg, NULL));
    testrun(!ov_sip_message_get_to(NULL, &address));
    testrun(!ov_sip_message_get_cseq(msg, NULL));
    testrun(!ov_sip_message_get_call_id(msg, NULL));
    testrun(!ov_sip_message_get_contact(msg, NULL));
    testrun(!ov_sip_message_method(msg, NULL));
    testrun(!ov_sip_message_method(NULL, &method));

    uint16_t code = 1;

    testrun(ov_sip_message_validate(msg, &code));
    testrun(0 == code);
    testrun(ov_sip_message_validate(msg, NULL));

    msg = ov_sip_message_free(msg);

    /* the method of a response is the one of CSeq */

    msg = parse("SIP/2.0 200 OK\r\n"
                "Via: SIP/2.0/UDP pc33.atlanta.com;branch=z9hG4bK776asdhds\r\n"
                "To: Bob <sip:bob@biloxi.com>;tag=a6c85cf\r\n"
                "From: Alice <sip:alice@atlanta.com>;tag=1928301774\r\n"
                "Call-ID: a84b4c76e66710@pc33.atlanta.com\r\n"
                "CSeq: 314159 INVITE\r\n"
                "Content-Length: 0\r\n\r\n");
    testrun(msg);

    testrun(ov_sip_message_is_response(msg));
    testrun(ov_sip_message_method_is(msg, "INVITE"));
    testrun(ov_sip_message_validate(msg, NULL));

    msg = ov_sip_message_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool valid(const char *string, uint16_t expect) {

    ov_sip_message *msg = parse(string);
    if (!msg)
        return false;

    uint16_t code = 1;
    bool result = ov_sip_message_validate(msg, &code);

    OV_ASSERT(result == (0 == code));

    bool ok = (code == expect);

    ov_sip_message_free(msg);

    return ok;
}

/*----------------------------------------------------------------------------*/

/* A malformed line ends the values, it is not skipped */
int test_ov_sip_message_value_next_malformed(void) {

    ov_sip_message *msg = parse(
        "OPTIONS sip:b@b SIP/2.0\r\n"
        "Via: SIP/2.0/UDP victim>;branch=z9hG4bKa\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1;branch=z9hG4bKb\r\n"
        "Route: <sip:a;lr>, <sip:b;lr\r\n"
        "Route: <sip:c;lr>\r\n"
        "Require: foo\r\n"
        "To: <sip:b@b>\r\nFrom: <sip:a@a>;tag=1\r\nCall-ID: 1@a\r\n"
        "CSeq: 1 OPTIONS\r\n\r\n");
    testrun(msg);

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};

    // the malformed top Via: no Via, not the one behind it
    testrun(!ov_sip_message_value_next(msg, "Via", &iter, &item));
    testrun(ov_sip_value_iterator_malformed(&iter));
    testrun(!ov_sip_message_value_next(msg, "Via", &iter, &item));
    testrun(ov_sip_value_iterator_malformed(&iter));
    testrun(!ov_sip_message_values_valid(msg, "Via"));

    ov_sip_via via = {0};
    testrun(!ov_sip_message_get_via(msg, &via));

    // items before the malformed one are there, nothing behind it
    iter = (ov_sip_value_iterator){0};
    testrun(ov_sip_message_value_next(msg, "Route", &iter, &item));
    testrun(ov_sip_pointer_equals(item, "<sip:a;lr>"));
    testrun(!ov_sip_value_iterator_malformed(&iter));
    testrun(!ov_sip_message_value_next(msg, "Route", &iter, &item));
    testrun(ov_sip_value_iterator_malformed(&iter));
    testrun(!ov_sip_message_values_valid(msg, "Route"));

    // the end is no malformed
    iter = (ov_sip_value_iterator){0};
    testrun(ov_sip_message_value_next(msg, "Require", &iter, &item));
    testrun(!ov_sip_message_value_next(msg, "Require", &iter, &item));
    testrun(!ov_sip_value_iterator_malformed(&iter));
    testrun(ov_sip_message_values_valid(msg, "Require"));
    testrun(ov_sip_message_values_valid(msg, "Record-Route"));

    testrun(!ov_sip_value_iterator_malformed(NULL));
    testrun(!ov_sip_message_values_valid(NULL, "Via"));
    testrun(!ov_sip_message_values_valid(msg, NULL));

    uint16_t code = 0;
    testrun(!ov_sip_message_validate(msg, &code));
    testrun(400 == code);

    msg = ov_sip_message_free(msg);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_message_validate(void) {

    uint16_t code = 0;

    testrun(!ov_sip_message_validate(NULL, &code));
    testrun(400 == code);

#define VIA "Via: SIP/2.0/UDP host;branch=z9hG4bK1\r\n"
#define TO "To: <sip:b@b>\r\n"
#define FROM "From: <sip:a@a>;tag=1\r\n"
#define CALL "Call-ID: 1@a\r\n"
#define CSEQ "CSeq: 1 OPTIONS\r\n"
#define END "\r\n"
#define REQ "OPTIONS sip:b@b SIP/2.0\r\n"

    testrun(valid(REQ VIA TO FROM CALL CSEQ END, 0));

    /* each mandatory header missing, or there twice */

    testrun(valid(REQ TO FROM CALL CSEQ END, 400));
    testrun(valid(REQ VIA FROM CALL CSEQ END, 400));
    testrun(valid(REQ VIA TO CALL CSEQ END, 400));
    testrun(valid(REQ VIA TO FROM CSEQ END, 400));
    testrun(valid(REQ VIA TO FROM CALL END, 400));

    testrun(valid(REQ VIA TO TO FROM CALL CSEQ END, 400));
    testrun(valid(REQ VIA TO FROM FROM CALL CSEQ END, 400));
    testrun(valid(REQ VIA TO FROM CALL CALL CSEQ END, 400));
    testrun(valid(REQ VIA TO FROM CALL CSEQ CSEQ END, 400));

    /* several Via are fine, a broken one is not, wherever it is */

    testrun(valid(REQ VIA VIA TO FROM CALL CSEQ END, 0));
    testrun(valid(REQ VIA "Via: SIP/2.0/UDP\r\n" TO FROM CALL CSEQ END, 400));
    testrun(valid(REQ "Via: SIP/3.0/UDP host\r\n" TO FROM CALL CSEQ END, 400));

    /* a list line which is malformed (brackets, quotes which do not end)
     * was skipped: the Via behind a malformed top one was taken */

    testrun(valid(REQ "Via: SIP/2.0/UDP victim>;branch=z9hG4bKa\r\n" VIA TO
                      FROM CALL CSEQ END,
                  400));
    testrun(valid(REQ VIA "Via: SIP/2.0/UDP x;branch=\"z9hG4bKa\r\n" TO FROM
                      CALL CSEQ END,
                  400));
    testrun(valid(REQ VIA TO FROM CALL CSEQ
                  "Record-Route: <sip:p1;lr>>\r\n"
                  "Record-Route: <sip:p2;lr>\r\n" END,
                  400));
    testrun(valid(REQ VIA TO FROM CALL CSEQ "Route: <sip:p1;lr\r\n" END, 400));
    testrun(valid(REQ VIA TO FROM CALL CSEQ "Require: foo>bar\r\n" END, 400));
    testrun(valid(REQ VIA TO FROM CALL CSEQ "Proxy-Require: <x\r\n" END,
                  400));
    testrun(valid(REQ VIA TO FROM CALL CSEQ "Contact: \"a <sip:a@a>\r\n" END,
                  400));
    testrun(valid(REQ VIA TO FROM CALL CSEQ "Supported: a>\r\n" END, 400));
    testrun(valid(REQ VIA TO FROM CALL CSEQ
                  "Record-Route: <sip:p1;lr>, <sip:p2;lr>\r\n"
                  "Require: foo, bar\r\nContact: \"a, b\" <sip:a@a>\r\n" END,
                  0));

    /* the method of CSeq is the one of the request, with its case */

    testrun(valid(REQ VIA TO FROM CALL "CSeq: 1 INVITE\r\n" END, 400));
    testrun(valid(REQ VIA TO FROM CALL "CSeq: 1 options\r\n" END, 400));
    testrun(valid(REQ VIA TO FROM CALL "CSeq: OPTIONS\r\n" END, 400));

    /* A request without From tag is one of a RFC 2543 element, a
     * response is to have the tag of our request. A tag without value,
     * To and From which are no address are invalid. */

    testrun(valid(REQ VIA TO "From: <sip:a@a>\r\n" CALL CSEQ END, 0));
    testrun(valid("SIP/2.0 200 OK\r\n" VIA TO "From: <sip:a@a>\r\n" CALL
                      CSEQ END,
                  400));
    testrun(valid(REQ VIA TO "From: <sip:a@a>;tag\r\n" CALL CSEQ END, 400));
    testrun(valid(REQ VIA "To: bob\r\n" FROM CALL CSEQ END, 400));
    testrun(valid(REQ VIA "To: *\r\n" FROM CALL CSEQ END, 400));
    testrun(valid(REQ VIA TO FROM "Call-ID: a b\r\n" CSEQ END, 400));

    /* Max-Forwards */

    testrun(valid(REQ VIA TO FROM CALL CSEQ "Max-Forwards: 0\r\n" END, 0));
    testrun(valid(REQ VIA TO FROM CALL CSEQ "Max-Forwards: 255\r\n" END, 0));
    testrun(valid(REQ VIA TO FROM CALL CSEQ "Max-Forwards: 256\r\n" END, 400));
    testrun(valid(REQ VIA TO FROM CALL CSEQ "Max-Forwards: x\r\n" END, 400));
    testrun(valid(
        REQ VIA TO FROM CALL CSEQ "Max-Forwards: 1\r\nMax-Forwards: 1\r\n" END,
        400));

    /* the version */

    testrun(valid("OPTIONS sip:b@b SIP/3.0\r\n" VIA TO FROM CALL CSEQ END, 505));
    testrun(valid("OPTIONS sip:b@b SIP/2.1\r\n" VIA TO FROM CALL CSEQ END, 505));

    /* responses */

    testrun(valid("SIP/2.0 200 OK\r\n" VIA TO FROM CALL CSEQ END, 0));
    testrun(valid("SIP/2.0 699 \r\n" VIA TO FROM CALL CSEQ END, 0));
    /* codes below 100 are not even parsed (000 would be taken for a
     * request), 7xx .. 9xx are parsed and refused */
    testrun(valid("SIP/2.0 700 x\r\n" VIA TO FROM CALL CSEQ END, 400));
    testrun(valid("SIP/2.0 999 x\r\n" VIA TO FROM CALL CSEQ END, 400));
    testrun(!parse("SIP/2.0 099 x\r\n" VIA TO FROM CALL CSEQ END));
    testrun(!parse("SIP/2.0 000 x\r\n" VIA TO FROM CALL CSEQ END));

    /* the validation refuses them still, e.g. in a message changed after
     * parsing */
    ov_sip_message *changed =
        parse("SIP/2.0 200 OK\r\n" VIA TO FROM CALL CSEQ END);
    testrun(changed);
    changed->status.code = 700;
    code = 0;
    testrun(!ov_sip_message_validate(changed, &code));
    testrun(400 == code);
    changed->status.code = 99;
    code = 0;
    testrun(!ov_sip_message_validate(changed, &code));
    testrun(400 == code);
    changed = ov_sip_message_free(changed);
    testrun(valid("SIP/2.0 200 OK\r\n" TO FROM CALL CSEQ END, 400));

#undef VIA
#undef TO
#undef FROM
#undef CALL
#undef CSEQ
#undef END
#undef REQ

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_random_token(void) {

    char a[64] = {0};
    char b[64] = {0};

    testrun(!ov_sip_random_token(NULL, 10, 5));
    testrun(!ov_sip_random_token(a, 5, 5));
    testrun(!ov_sip_random_token(a, 10, 0));

    testrun(ov_sip_random_token(a, 6, 5));
    testrun(5 == strlen(a));

    testrun(ov_sip_random_token(a, sizeof(a), 32));
    testrun(ov_sip_random_token(b, sizeof(b), 32));
    testrun(32 == strlen(a));
    testrun(0 != strcmp(a, b));

    for (size_t i = 0; i < 32; i++)
        testrun(islower(a[i]) || isdigit(a[i]));

    testrun(!ov_sip_branch_create(NULL, 64));
    testrun(!ov_sip_branch_create(a, 10));

    testrun(ov_sip_branch_create(a, sizeof(a)));
    testrun(ov_sip_branch_create(b, sizeof(b)));
    testrun(0 == strncmp(a, OV_SIP_BRANCH_COOKIE, strlen(OV_SIP_BRANCH_COOKIE)));
    testrun(strlen(a) > strlen(OV_SIP_BRANCH_COOKIE) + 16);
    testrun(0 != strcmp(a, b));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      INTERNALS AND EDGES
 *
 *      ------------------------------------------------------------------------
 */

#define B(string) ((const uint8_t *)(string))

int test_header_character_classes(void) {

    /* token */

    testrun(!is_token(NULL, 3));
    testrun(!is_token(B("abc"), 0));
    testrun(is_token(B("abc"), 3));
    testrun(is_token(B("a-b.c!%*_+`'~"), 13));
    testrun(!is_token(B("a b"), 3));
    testrun(!is_token(B("a;b"), 3));
    testrun(!is_token(B("a\"b"), 3));

    /* escapes */

    testrun(escapes_valid(B(""), 0));
    testrun(escapes_valid(B("abc"), 3));
    testrun(escapes_valid(B("%41"), 3));
    testrun(escapes_valid(B("a%2fb%2Fc%00"), 12));
    testrun(!escapes_valid(B("%"), 1));
    testrun(!escapes_valid(B("%4"), 2));
    testrun(!escapes_valid(B("ab%4"), 4));
    testrun(!escapes_valid(B("%g1"), 3));
    testrun(!escapes_valid(B("%1g"), 3));
    testrun(!escapes_valid(B("%41%"), 4));
    testrun(!escapes_valid(B("%%41"), 4));

    /* quoted string */

    const uint8_t *quoted = B("\"a\\\"b\" rest");

    testrun(quoted + 6 == skip_quoted(quoted, quoted + 11));
    testrun(quoted + 6 == skip_quoted(quoted, quoted + 6));
    testrun(NULL == skip_quoted(quoted, quoted + 5));
    testrun(NULL == skip_quoted(quoted, quoted));
    testrun(NULL == skip_quoted(quoted + 1, quoted + 11));

    /* a quoted pair without the byte it escapes */

    testrun(NULL == skip_quoted(quoted, quoted + 3));

    quoted = B("\"\"");
    testrun(quoted + 2 == skip_quoted(quoted, quoted + 2));
    testrun(NULL == skip_quoted(quoted, quoted + 1));

    /* parameter of an URI */

    testrun(!is_uri_param_part(B("a"), 0));
    testrun(is_uri_param_part(B("a"), 1));
    testrun(is_uri_param_part(B("[]/:&+$a-_.!~*'()%41"), 20));
    testrun(!is_uri_param_part(B("a%4"), 3));
    testrun(!is_uri_param_part(B("a=b"), 3));
    testrun(!is_uri_param_part(B("a b"), 3));
    testrun(!is_uri_param_part(B("a;b"), 3));
    testrun(!is_uri_param_part(B("a?b"), 3));
    testrun(!is_uri_param_part(B("a@b"), 3));
    testrun(!is_uri_param_part(B("a,b"), 3));

    /* headers of an URI */

    testrun(!is_uri_headers(B("a=b"), 0));
    testrun(is_uri_headers(B("a=b"), 3));
    testrun(is_uri_headers(B("a="), 2));
    testrun(is_uri_headers(B("a=b&c=d&e="), 10));
    testrun(is_uri_headers(B("[]/?:+$=[]/?:+$"), 15));
    testrun(is_uri_headers(B("a%20b=c%3D"), 10));
    testrun(!is_uri_headers(B("a%2=b"), 5));
    testrun(!is_uri_headers(B("a"), 1));
    testrun(!is_uri_headers(B("=b"), 2));
    testrun(!is_uri_headers(B("&a=b"), 4));
    testrun(!is_uri_headers(B("a&b=c"), 5));
    testrun(!is_uri_headers(B("a=b&"), 4));
    testrun(!is_uri_headers(B("a=b&&c=d"), 8));
    testrun(!is_uri_headers(B("a=b&=d"), 6));
    testrun(!is_uri_headers(B("a=b=c"), 5));
    testrun(!is_uri_headers(B("a b=c"), 5));
    testrun(!is_uri_headers(B("a=b,c"), 5));
    testrun(!is_uri_headers(B("a=b;c"), 5));
    testrun(!is_uri_headers(B("a=b@c"), 5));

    /* hostname */

    char name[300] = {0};

    testrun(!is_hostname(B("a"), 0));
    testrun(is_hostname(B("a"), 1));
    testrun(is_hostname(B("a.b-c.d1"), 8));
    testrun(is_hostname(B("example.com."), 12));
    testrun(is_hostname(B("192.0.2.1"), 9));
    testrun(!is_hostname(B(".a"), 2));
    testrun(!is_hostname(B("a..b"), 4));
    testrun(!is_hostname(B("-a.b"), 4));
    testrun(!is_hostname(B("a.-b"), 4));
    testrun(!is_hostname(B("a-.b"), 4));
    testrun(!is_hostname(B("a.b-"), 4));
    testrun(!is_hostname(B("a_b"), 3));
    testrun(!is_hostname(B("a b"), 3));
    testrun(!is_hostname(B("a:b"), 3));

    memset(name, 'a', sizeof(name) - 1);
    testrun(is_hostname(B(name), 63));
    testrun(!is_hostname(B(name), 64));

    for (size_t i = 63; i < sizeof(name) - 1; i += 64)
        name[i] = '.';

    testrun(is_hostname(B(name), 255));
    testrun(!is_hostname(B(name), 256));

    /* IPv6 reference */

    testrun(!is_ipv6(B(":"), 1));
    testrun(is_ipv6(B("::"), 2));
    testrun(is_ipv6(B("::1"), 3));
    testrun(is_ipv6(B("2001:DB8::aB:1"), 14));
    testrun(is_ipv6(B("::ffff:192.0.2.1"), 16));
    testrun(!is_ipv6(B("1234"), 4));
    testrun(!is_ipv6(B("192.0.2.1"), 9));
    testrun(!is_ipv6(B("::g"), 3));
    testrun(!is_ipv6(B("::1%eth0"), 8));
    testrun(!is_ipv6(B(":: 1"), 4));

    memset(name, ':', sizeof(name) - 1);
    testrun(is_ipv6(B(name), 45));
    testrun(!is_ipv6(B(name), 46));

    /* ... as part of an URI */

    ov_sip_uri uri = {0};

    testrun(ov_sip_uri_parse_string("sip:[::1]:5070", &uri));
    testrun(uri.ipv6);
    testrun(ov_sip_pointer_equals(uri.host, "::1"));
    testrun(5070 == uri.port);

    testrun(!uri_valid("sip:[::1"));
    testrun(!uri_valid("sip:[::1:5070"));
    testrun(!uri_valid("sip:[1234]"));
    testrun(!uri_valid("sip:[::g]"));
    testrun(!uri_valid("sip:[]"));
    testrun(!uri_valid("sip:a-.example.com"));
    testrun(!uri_valid("sip:-a.example.com"));
    testrun(!uri_valid("sip:.example.com"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_header_pointer_edges(void) {

    ov_memory_pointer none = {0};

    testrun(ov_sip_pointer_match_nocase(mp("AbC"), mp("aBc")));
    testrun(ov_sip_pointer_match_nocase(mp(""), mp("")));
    testrun(!ov_sip_pointer_match_nocase(mp("abc"), mp("abd")));
    testrun(!ov_sip_pointer_match_nocase(mp("abc"), mp("ab")));
    testrun(!ov_sip_pointer_match_nocase(mp("ab"), mp("abc")));
    testrun(!ov_sip_pointer_match_nocase(none, mp("")));
    testrun(!ov_sip_pointer_match_nocase(mp(""), none));
    testrun(!ov_sip_pointer_match_nocase(none, none));

    testrun(!ov_sip_pointer_match(none, mp("")));
    testrun(!ov_sip_pointer_match(mp(""), none));
    testrun(!ov_sip_pointer_match(mp("abc"), mp("aBc")));
    testrun(ov_sip_pointer_match(mp("abc"), mp("abc")));

    testrun(NULL == ov_sip_pointer_dup(none));
    testrun(NULL == ov_sip_pointer_dup((ov_memory_pointer){
                        .start = B("abc"), .length = SIZE_MAX}));

    char *copy = ov_sip_pointer_dup(
        (ov_memory_pointer){.start = B("abcdef"), .length = 3});
    testrun(copy);
    testrun(0 == strcmp(copy, "abc"));
    free(copy);

    copy = ov_sip_pointer_dup(mp(""));
    testrun(copy);
    testrun(0 == copy[0]);
    free(copy);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_header_params_limit(void) {

    /* As many parameters as there is place for, and one more */

    char text[1024] = {0};
    size_t used = 0;

    for (size_t i = 0; i < OV_SIP_PARAMS_MAX; i++)
        used += (size_t)snprintf(text + used, sizeof(text) - used, " ; p%zu=%zu",
                                 i, i);

    ov_sip_params params = {0};

    testrun(parse_header_params(B(text), B(text) + used, &params));
    testrun(OV_SIP_PARAMS_MAX == params.count);
    testrun(ov_sip_pointer_equals(params.item[0].name, "p0"));
    testrun(ov_sip_pointer_equals(params.item[0].value, "0"));
    testrun(ov_sip_pointer_equals(params.item[OV_SIP_PARAMS_MAX - 1].name,
                                  "p15"));
    testrun(ov_sip_pointer_equals(params.item[OV_SIP_PARAMS_MAX - 1].value,
                                  "15"));

    const ov_sip_param *param = ov_sip_params_get(&params, "P7");
    testrun(param);
    testrun(ov_sip_pointer_equals(param->value, "7"));
    testrun(NULL == ov_sip_params_get(&params, "p16"));

    used += (size_t)snprintf(text + used, sizeof(text) - used, ";last");

    testrun(!parse_header_params(B(text), B(text) + used, &params));

    /* the same as part of an address */

    char address[1100] = {0};
    ov_sip_address parsed = {0};

    snprintf(address, sizeof(address), "<sip:a@example.com>%s", text);
    testrun(!ov_sip_address_parse(mp(address), &parsed));

    address[strlen(address) - strlen(";last")] = 0;
    testrun(ov_sip_address_parse(mp(address), &parsed));
    testrun(OV_SIP_PARAMS_MAX == parsed.params.count);
    testrun(ov_sip_pointer_equals(parsed.uri, "sip:a@example.com"));

    /* what is no parameter */

    testrun(parse_header_params(B("  "), B("  ") + 2, &params));
    testrun(0 == params.count);
    testrun(!parse_header_params(B("a=b"), B("a=b") + 3, &params));
    testrun(!parse_header_params(B(";"), B(";") + 1, &params));
    testrun(!parse_header_params(B("; =b"), B("; =b") + 4, &params));
    testrun(!parse_header_params(B(";a;;b"), B(";a;;b") + 5, &params));

    testrun(parse_header_params(B(";a ; b"), B(";a ; b") + 6, &params));
    testrun(2 == params.count);
    testrun(NULL == params.item[0].value.start);
    testrun(ov_sip_pointer_equals(params.item[1].name, "b"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_header_uri_edges(void) {

    ov_sip_uri uri = {0};

    /* userinfo: ";", "?" and "/" are of the user, not of the password */

    testrun(ov_sip_uri_parse_string("sip:us;er?x/y:pa&ss=+$,@example.com",
                                    &uri));
    testrun(ov_sip_pointer_equals(uri.user, "us;er?x/y"));
    testrun(ov_sip_pointer_equals(uri.password, "pa&ss=+$,"));
    testrun(ov_sip_pointer_equals(uri.host, "example.com"));

    testrun(!uri_valid("sip:user:pa;ss@example.com"));
    testrun(!uri_valid("sip:user:pa?ss@example.com"));
    testrun(!uri_valid("sip:user:pa/ss@example.com"));
    testrun(!uri_valid("sip:us#er@example.com"));
    testrun(!uri_valid("sip:us er@example.com"));
    testrun(!uri_valid("sip:us%4xr@example.com"));

    /* some other scheme: anything without whitespace, not empty */

    testrun(ov_sip_uri_parse_string("tel:+1-212-555-0101", &uri));
    testrun(!uri.sip);
    testrun(!uri.secure);
    testrun(ov_sip_pointer_equals(uri.scheme, "tel"));

    testrun(ov_sip_uri_parse_string("x-a.b+c:~", &uri));
    testrun(ov_sip_pointer_equals(uri.scheme, "x-a.b+c"));

    testrun(!uri_valid("tel:"));
    testrun(!uri_valid("tel:12 34"));
    testrun(!uri_valid("tel:12\t34"));
    testrun(!uri_valid("tel:12<34"));
    testrun(!uri_valid("tel:12>34"));
    testrun(!uri_valid("tel:12\"34"));
    testrun(!uri_valid("tel:12\x7f"));
    testrun(!uri_valid("tel:12\xc3\xa4"));
    testrun(!uri_valid("1tel:1234"));
    testrun(!uri_valid("t_l:1234"));
    testrun(!uri_valid(":1234"));
    testrun(!uri_valid("tel"));

    /* headers */

    testrun(ov_sip_uri_parse_string("sip:example.com;lr?a=b&c=", &uri));
    testrun(ov_sip_pointer_equals(uri.headers, "a=b&c="));
    testrun(1 == uri.params.count);

    testrun(!uri_valid("sip:example.com?"));
    testrun(!uri_valid("sip:example.com?a"));
    testrun(!uri_valid("sip:example.com?=b"));
    testrun(!uri_valid("sip:example.com?a=b&"));
    testrun(!uri_valid("sip:example.com;lr?a=b c"));

    /* a parameter twice, without case */

    testrun(!uri_valid("sip:example.com;lr;LR"));
    testrun(!uri_valid("sip:example.com;a=1;%61=2"));
    testrun(!uri_valid("sip:example.com;a;%41=1"));
    testrun(uri_valid("sip:example.com;a=1;%62=2"));
    testrun(!uri_valid("sip:example.com;a=1;A=2"));
    testrun(uri_valid("sip:example.com;a=1;b=1"));

    /* next character of escaped content */

    size_t pos = 0;

    testrun('a' == next_unescaped(B("%61b"), 4, &pos));
    testrun(3 == pos);
    testrun('b' == next_unescaped(B("%61b"), 4, &pos));
    testrun(4 == pos);

    /* an escaped reserved character stays an escape */

    pos = 0;
    testrun('%' == next_unescaped(B("%2Fb"), 4, &pos));
    testrun(1 == pos);
    testrun('2' == next_unescaped(B("%2Fb"), 4, &pos));
    testrun(2 == pos);

    /* which is not complete, or none */

    pos = 1;
    testrun('%' == next_unescaped(B("a%6"), 3, &pos));
    testrun(2 == pos);

    pos = 0;
    testrun('%' == next_unescaped(B("%"), 1, &pos));
    testrun(1 == pos);

    pos = 0;
    testrun('%' == next_unescaped(B("%g1"), 3, &pos));
    testrun(1 == pos);

    pos = 0;
    testrun('%' == next_unescaped(B("%1g"), 3, &pos));
    testrun(1 == pos);

    /* escaped content compared */

    ov_memory_pointer none = {0};

    testrun(escaped_equal(none, none, false));
    testrun(!escaped_equal(none, mp(""), false));
    testrun(!escaped_equal(mp(""), none, false));
    testrun(!escaped_equal(none, mp("a"), false));
    testrun(!escaped_equal(mp("a"), none, true));
    testrun(!escaped_equal(
        (ov_memory_pointer){.start = NULL, .length = 1}, none, true));

    testrun(escaped_equal(mp(""), mp(""), false));
    testrun(escaped_equal(mp("alice"), mp("%61lice"), false));
    testrun(escaped_equal(mp("%61lic%65"), mp("alice"), false));
    testrun(!escaped_equal(mp("alice"), mp("Alice"), false));
    testrun(escaped_equal(mp("alice"), mp("Alice"), true));
    testrun(escaped_equal(mp("alice"), mp("%41lice"), true));
    testrun(!escaped_equal(mp("alice"), mp("%41lice"), false));

    testrun(!escaped_equal(mp("abc"), mp("ab"), false));
    testrun(!escaped_equal(mp("ab"), mp("abc"), false));
    testrun(!escaped_equal(mp("ab"), mp("ab%63"), false));
    testrun(!escaped_equal(mp(""), mp("a"), true));

    testrun(escaped_equal(mp("a%2Fb"), mp("a%2fb"), false));
    testrun(!escaped_equal(mp("a%2FB"), mp("a%2fb"), false));
    testrun(!escaped_equal(mp("a%2Fb"), mp("a/b"), false));
    testrun(!escaped_equal(mp("a/b"), mp("a%2Fb"), true));
    testrun(!escaped_equal(mp("a%2Fb"), mp("a%3Fb"), false));

    /* ... as part of URIs */

    testrun(uri_equal("sip:%61lice@example.com", "sip:alice@example.com"));
    testrun(uri_equal("sip:a%2Fb@example.com", "sip:a%2fb@example.com"));
    testrun(!uri_equal("sip:a%2Fb@example.com", "sip:a/b@example.com"));
    testrun(!uri_equal("sip:alice@example.com", "sip:alic@example.com"));
    testrun(!uri_equal("sip:alice@example.com", "sip:alicee@example.com"));
    testrun(!uri_equal("sip:alice:pw@example.com", "sip:alice:PW@example.com"));
    testrun(!uri_equal("sip:alice:pw@example.com", "sip:alice@example.com"));

    /* headers of an URI, one by one */

    size_t offset = 0;
    ov_memory_pointer hname = {0};
    ov_memory_pointer hvalue = {0};
    ov_memory_pointer headers = mp("a=1&bc=&d=x=y");

    testrun(uri_header_next(headers, &offset, &hname, &hvalue));
    testrun(ov_sip_pointer_equals(hname, "a"));
    testrun(ov_sip_pointer_equals(hvalue, "1"));
    testrun(uri_header_next(headers, &offset, &hname, &hvalue));
    testrun(ov_sip_pointer_equals(hname, "bc"));
    testrun(ov_sip_pointer_equals(hvalue, ""));
    testrun(uri_header_next(headers, &offset, &hname, &hvalue));
    testrun(ov_sip_pointer_equals(hname, "d"));
    testrun(ov_sip_pointer_equals(hvalue, "x=y"));
    testrun(!uri_header_next(headers, &offset, &hname, &hvalue));

    offset = 0;
    testrun(!uri_header_next(none, &offset, &hname, &hvalue));
    testrun(!uri_header_next(mp(""), &offset, &hname, &hvalue));
    testrun(!uri_header_next(mp("abc"), &offset, &hname, &hvalue));
    testrun(0 == offset);

    offset = 0;
    testrun(uri_header_next(mp("a=1&b"), &offset, &hname, &hvalue));
    testrun(!uri_header_next(mp("a=1&b"), &offset, &hname, &hvalue));

    /* each header of the one within the other */

    testrun(uri_headers_contained(none, none));
    testrun(uri_headers_contained(none, mp("a=1")));
    testrun(!uri_headers_contained(mp("a=1"), none));
    testrun(uri_headers_contained(mp("a=1"), mp("b=2&A=1")));
    testrun(uri_headers_contained(mp("b=2&a=1"), mp("a=1&b=2")));
    testrun(uri_headers_contained(mp("a=%31"), mp("a=1")));
    testrun(!uri_headers_contained(mp("a=1&c=3"), mp("a=1&b=2")));
    testrun(!uri_headers_contained(mp("a=1"), mp("a=2")));
    testrun(!uri_headers_contained(mp("a=1"), mp("b=1")));

    testrun(uri_equal("sip:example.com?a=1&b=2", "sip:example.com?B=2&A=1"));
    testrun(!uri_equal("sip:example.com?a=1&b=2", "sip:example.com?a=1"));
    testrun(!uri_equal("sip:example.com?a=1", "sip:example.com"));

    /* nothing is equal to what is no SIP URI, or to nothing */

    ov_sip_uri sip = {0};
    ov_sip_uri tel = {0};

    testrun(ov_sip_uri_parse_string("sip:example.com", &sip));
    testrun(ov_sip_uri_parse_string("tel:+1234", &tel));

    testrun(ov_sip_uri_equal(&sip, &sip));
    testrun(!ov_sip_uri_equal(&sip, &tel));
    testrun(!ov_sip_uri_equal(&tel, &sip));
    testrun(!ov_sip_uri_equal(&tel, &tel));
    testrun(!ov_sip_uri_equal(NULL, &sip));
    testrun(!ov_sip_uri_equal(&sip, NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_header_message_getter_edges(void) {

    ov_memory_pointer method = {0};
    ov_sip_address address = {0};
    ov_memory_pointer call_id = {0};
    uint32_t number = 7;

    ov_sip_message *msg = parse("OPTIONS sip:b@b SIP/2.0\r\n"
                                "Via: SIP/2.0/UDP host;branch=z9hG4bK1\r\n"
                                "To: <sip:b@b>\r\n"
                                "From: <sip:a@a>;tag=1\r\n"
                                "Call-ID: 1@a\r\n"
                                "CSeq: 1 OPTIONS\r\n"
                                "Max-Forwards: 70\r\n"
                                "Expires: 12 34\r\n"
                                "\r\n");
    testrun(msg);

    /* method */

    testrun(!ov_sip_message_method(NULL, &method));
    testrun(!ov_sip_message_method(msg, NULL));
    testrun(ov_sip_message_method(msg, &method));
    testrun(ov_sip_pointer_equals(method, "OPTIONS"));
    testrun(ov_sip_message_method_is(msg, "OPTIONS"));
    testrun(!ov_sip_message_method_is(msg, "options"));
    testrun(!ov_sip_message_method_is(msg, NULL));
    testrun(!ov_sip_message_method_is(NULL, "OPTIONS"));

    /* getter without a place for the result */

    testrun(ov_sip_message_get_to(msg, &address));
    testrun(ov_sip_pointer_equals(address.uri, "sip:b@b"));
    testrun(!ov_sip_message_get_to(msg, NULL));
    testrun(!ov_sip_message_get_to(NULL, &address));

    testrun(ov_sip_message_get_from(msg, &address));
    testrun(ov_sip_pointer_equals(address.uri, "sip:a@a"));
    testrun(!ov_sip_message_get_from(msg, NULL));

    testrun(ov_sip_message_get_call_id(msg, &call_id));
    testrun(ov_sip_pointer_equals(call_id, "1@a"));
    testrun(!ov_sip_message_get_call_id(msg, NULL));
    testrun(!ov_sip_message_get_call_id(NULL, &call_id));

    testrun(ov_sip_message_get_number(msg, OV_SIP_MAX_FORWARDS, &number));
    testrun(70 == number);
    testrun(!ov_sip_message_get_number(msg, OV_SIP_MAX_FORWARDS, NULL));
    testrun(!ov_sip_message_get_number(msg, "Expires", &number));
    testrun(!ov_sip_message_get_number(msg, "Min-Expires", &number));
    testrun(70 == number);

    /* a request whose method is not there */

    ov_memory_pointer keep = msg->request.method;
    msg->request.method = (ov_memory_pointer){0};
    method = mp("x");
    testrun(!ov_sip_message_method(msg, &method));
    testrun(ov_sip_pointer_equals(method, "x"));
    msg->request.method = keep;

    msg = ov_sip_message_free(msg);

    /* the method of a response is the one of its CSeq */

    msg = parse("SIP/2.0 200 OK\r\n"
                "Via: SIP/2.0/UDP host;branch=z9hG4bK1\r\n"
                "To: *\r\n"
                "From: *\r\n"
                "Call-ID: 1 @a\r\n"
                "CSeq: 1 REGISTER\r\n"
                "\r\n");
    testrun(msg);

    testrun(ov_sip_message_method(msg, &method));
    testrun(ov_sip_pointer_equals(method, "REGISTER"));
    testrun(ov_sip_message_method_is(msg, "REGISTER"));

    /* "*" is no To and no From, a Call-ID is without whitespace */

    testrun(!ov_sip_message_get_to(msg, &address));
    testrun(!ov_sip_message_get_from(msg, &address));
    testrun(!ov_sip_message_get_call_id(msg, &call_id));

    msg = ov_sip_message_free(msg);

    /* a response without CSeq has no method */

    msg = parse("SIP/2.0 200 OK\r\n"
                "Via: SIP/2.0/UDP host;branch=z9hG4bK1\r\n"
                "Call-ID: 1@a\r\n"
                "\r\n");
    testrun(msg);

    method = mp("x");
    testrun(!ov_sip_message_method(msg, &method));
    testrun(ov_sip_pointer_equals(method, "x"));
    testrun(!ov_sip_message_method_is(msg, "x"));
    testrun(ov_sip_message_get_call_id(msg, &call_id));
    testrun(ov_sip_pointer_equals(call_id, "1@a"));

    msg = ov_sip_message_free(msg);

    /* validate: the tag of From is to be one with content, the code of
     * a response within 100 .. 699 */

    uint16_t code = 0;

    msg = parse("OPTIONS sip:b@b SIP/2.0\r\n"
                "Via: SIP/2.0/UDP host;branch=z9hG4bK1\r\n"
                "To: <sip:b@b>\r\n"
                "From: <sip:a@a>;tag\r\n"
                "Call-ID: 1@a\r\n"
                "CSeq: 1 OPTIONS\r\n"
                "\r\n");
    testrun(msg);
    testrun(!ov_sip_message_validate(msg, &code));
    testrun(400 == code);
    testrun(!ov_sip_message_validate(msg, NULL));
    msg = ov_sip_message_free(msg);

    msg = parse("OPTIONS sip:b@b SIP/2.0\r\n"
                "Via: SIP/2.0/UDP host;branch=z9hG4bK1\r\n"
                "To: <sip:b@b>\r\n"
                "From: <sip:a@a>;tag=\"\"\r\n"
                "Call-ID: 1@a\r\n"
                "CSeq: 1 OPTIONS\r\n"
                "\r\n");

    if (msg) {
        code = 0;
        testrun(!ov_sip_message_validate(msg, &code));
        testrun(400 == code);
        msg = ov_sip_message_free(msg);
    }

    msg = parse("SIP/2.0 200 OK\r\n"
                "Via: SIP/2.0/UDP host;branch=z9hG4bK1\r\n"
                "To: <sip:b@b>;tag=2\r\n"
                "From: <sip:a@a>;tag=1\r\n"
                "Call-ID: 1@a\r\n"
                "CSeq: 1 OPTIONS\r\n"
                "\r\n");
    testrun(msg);

    code = 17;
    testrun(ov_sip_message_validate(msg, &code));
    testrun(0 == code);

    msg->status.code = 99;
    testrun(!ov_sip_message_validate(msg, &code));
    testrun(400 == code);

    msg->status.code = 700;
    testrun(!ov_sip_message_validate(msg, &code));
    testrun(400 == code);

    msg->status.code = 699;
    testrun(ov_sip_message_validate(msg, &code));
    testrun(0 == code);

    msg->status.code = 100;
    testrun(ov_sip_message_validate(msg, NULL));

    msg->version.minor = 1;
    testrun(!ov_sip_message_validate(msg, &code));
    testrun(505 == code);

    msg = ov_sip_message_free(msg);

    code = 0;
    testrun(!ov_sip_message_validate(NULL, &code));
    testrun(400 == code);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_sip_pointer);
    testrun_test(test_ov_sip_uri_parse);
    testrun_test(test_ov_sip_uri_equal);
    testrun_test(test_ov_sip_value_next);
    testrun_test(test_ov_sip_message_value_next_malformed);
    testrun_test(test_ov_sip_address_parse);
    testrun_test(test_ov_sip_via_parse);
    testrun_test(test_ov_sip_cseq_parse);
    testrun_test(test_ov_sip_message_header);
    testrun_test(test_ov_sip_message_validate);
    testrun_test(test_ov_sip_random_token);
    testrun_test(test_header_character_classes);
    testrun_test(test_header_pointer_edges);
    testrun_test(test_header_params_limit);
    testrun_test(test_header_uri_edges);
    testrun_test(test_header_message_getter_edges);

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

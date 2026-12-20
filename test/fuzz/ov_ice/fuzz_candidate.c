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
        @file           fuzz_candidate.c

        The candidate a peer sends (a=candidate of the SDP, trickled as
        string or as JSON).

        What is parsed is a candidate, and a candidate which is written can
        be parsed again with the same result.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_value/ov_value.h>
#include <ov_ice/ov_ice_candidate.h>

static bool datagram(ov_socket_transport transport) {

    return (UDP == transport) || (DTLS == transport);
}

/*----------------------------------------------------------------------------*/

static void check_same(const ov_ice_candidate *a, const ov_ice_candidate *b,
                       bool written) {

    FUZZ_CHECK(a->type == b->type);

    /* A candidate is written with what is on the wire: "udp" for DTLS,
     * "tcp" for TLS */

    if (written) {
        FUZZ_CHECK(datagram(a->transport) == datagram(b->transport));
    } else {
        FUZZ_CHECK(a->transport == b->transport);
    }

    FUZZ_CHECK(a->priority == b->priority);
    FUZZ_CHECK(a->component_id == b->component_id);
    FUZZ_CHECK(a->port == b->port);
    FUZZ_CHECK(a->rport == b->rport);
    FUZZ_CHECK(0 == strcmp(a->addr, b->addr));
    FUZZ_CHECK(0 == strcmp(a->raddr, b->raddr));
    FUZZ_CHECK(0 == strcmp((char *)a->foundation, (char *)b->foundation));
}

/*----------------------------------------------------------------------------*/

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    // not terminated: the parser gets a length
    char *input = (char *)fuzz_copy(data, size);

    ov_ice_candidate *c = ov_ice_candidate_from_string(input, size);

    // the same with "candidate:" in front
    ov_ice_candidate *prefixed =
        ov_ice_candidate_from_string_candidate(input, size);

    if (prefixed) {
        FUZZ_CHECK(size > 10);
        FUZZ_CHECK(0 == memcmp(input, "candidate:", 10));
    }

    prefixed = ov_ice_candidate_free(prefixed);
    free(input);

    if (!c)
        return 0;

    FUZZ_CHECK(OV_ICE_INVALID != c->type);
    FUZZ_CHECK(0 != c->foundation[0]);
    FUZZ_CHECK(0 != c->addr[0]);
    FUZZ_CHECK(strlen((char *)c->foundation) <= 32);
    FUZZ_CHECK(strlen(c->addr) < OV_HOST_NAME_MAX);
    FUZZ_CHECK(strlen(c->raddr) < OV_HOST_NAME_MAX);

    // an address or something else, never undecided
    int family = ov_ice_candidate_address_family(c);
    FUZZ_CHECK((AF_INET == family) || (AF_INET6 == family) ||
               (AF_UNSPEC == family));

    char *out = ov_ice_candidate_to_string(c);

    if (!out) {

        /* A transport the library does not know is a candidate of the
         * grammar, which a stream ignores, but nothing which is written */

        FUZZ_CHECK((UDP != c->transport) && (DTLS != c->transport) &&
                   (TCP != c->transport) && (TLS != c->transport));

    } else {

        ov_ice_candidate *again =
            ov_ice_candidate_from_string(out, strlen(out));

        FUZZ_CHECK(again);
        check_same(c, again, true);
        FUZZ_CHECK(ov_node_count(c->ext) == ov_node_count(again->ext));

        char *out2 = ov_ice_candidate_to_string(again);
        FUZZ_CHECK(out2);
        FUZZ_CHECK(0 == strcmp(out, out2));
        free(out2);

        again = ov_ice_candidate_free(again);

        /* The JSON form */

        ov_value *json = ov_ice_candidate_to_value(c);
        FUZZ_CHECK(json);

        ov_ice_candidate from_json = ov_ice_candidate_from_value(json);
        FUZZ_CHECK(from_json.type == c->type);
        FUZZ_CHECK(from_json.port == c->port);
        FUZZ_CHECK(from_json.priority == c->priority);
        FUZZ_CHECK(0 == strcmp(from_json.addr, c->addr));

        json = ov_value_free(json);

        /* A copy is the same candidate */

        ov_ice_candidate *copy = ov_ice_candidate_copy(c, NULL);
        FUZZ_CHECK(copy);
        check_same(c, copy, false);
        copy = ov_ice_candidate_free(copy);
    }

    free(out);
    c = ov_ice_candidate_free(c);

    return 0;
}

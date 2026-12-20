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
*/
#include "fuzz.h"

#include <ov_auth/ov_auth_throttle.h>
#include <ov_value/ov_value.h>

static void build_ip(uint8_t mode, uint8_t a, uint8_t b, char out[64]) {

    switch (mode % 4) {
    case 0:
        snprintf(out, 64, "10.0.%u.%u", (unsigned)(a % 8), (unsigned)b);
        break;
    case 1:
        snprintf(out, 64, "::ffff:192.0.%u.%u", (unsigned)(a % 4), (unsigned)b);
        break;
    case 2:
        snprintf(out, 64, "2001:db8:%x:%x::%x", (unsigned)(a % 4),
                 (unsigned)(b % 8), (unsigned)b);
        break;
    default:
        snprintf(out, 64, "peer-%u.example", (unsigned)(a % 16));
        break;
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size < 4 || size > 4096)
        return 0;

    ov_auth_throttle_config cfg = {
        .free_failures = (uint32_t)(1 + (data[0] % 6)),
        .first_delay_usec = 1000000ULL,
        .max_delay_usec = 16000000ULL,
        .forget_usec = 60000000ULL,
        .max_entries_per_bucket = (size_t)(2 + (data[1] % 16)),
        .connection_failures_max = (uint32_t)(data[2] % 4),
    };

    ov_auth_throttle *t = ov_auth_throttle_create(cfg);
    FUZZ_CHECK(t != NULL);

    uint64_t now = 100000000ULL;
    size_t i = 3;

    while (i + 4 <= size) {
        uint8_t op = data[i++];
        uint8_t sock_b = data[i++];
        uint8_t ip_a = data[i++];
        uint8_t ip_b = data[i++];

        int sock = (sock_b == 0) ? -1 : (int)(sock_b % 32);
        char ip_buf[64] = {0};
        const char *ip = NULL;
        if ((ip_a & 0x80) == 0) {
            build_ip(ip_a, ip_a & 0x7f, ip_b, ip_buf);
            ip = ip_buf;
        }

        char user_buf[32] = {0};
        const char *user = NULL;
        if ((ip_b & 0x80) == 0) {
            snprintf(user_buf, sizeof(user_buf), " User%u ",
                     (unsigned)(ip_b % 20));
            user = user_buf;
        }

        switch (op % 10) {
        case 0:
            (void)ov_auth_throttle_is_blocked_at(t, sock, ip, user, now);
            break;
        case 1:
            (void)ov_auth_throttle_is_peer_blocked_at(t, sock, ip, now);
            break;
        case 2:
            (void)ov_auth_throttle_peer_failed_at(t, sock, ip, now);
            break;
        case 3:
            (void)ov_auth_throttle_begin_at(t, sock, ip, user, now);
            break;
        case 4:
            ov_auth_throttle_end(t, ip, user);
            break;
        case 5:
            ov_auth_throttle_record_failure_at(t, sock, ip, user, now);
            break;
        case 6:
            ov_auth_throttle_record_success_at(t, sock, ip, user,
                                               (op & 0x10) != 0, now);
            break;
        case 7:
            ov_auth_throttle_connection_closed(t, sock);
            break;
        case 8:
            ov_auth_throttle_cleanup_at(t, now);
            break;
        case 9: {
            char net[OV_AUTH_THROTTLE_NETWORK_MAX] = {0};
            (void)ov_auth_throttle_network(ip, net);
            break;
        }
        }

        uint64_t step = (uint64_t)(op & 0x0f) * 5000000ULL;
        if (now <= UINT64_MAX - step)
            now += step;

        FUZZ_CHECK(ov_auth_throttle_user_count(t) <=
                   cfg.max_entries_per_bucket);
    }

    /* Also exercise JSON secret sanitization on raw bytes */
    ov_value *msg = ov_value_json_parse((const char *)data, size,
                                        ov_value_config_default(), NULL);
    if (msg) {
        ov_value *san = ov_auth_sanitize_request(msg);
        ov_value_free(san);
        ov_auth_cleanse_request_secrets(msg);
        ov_value_free(msg);
    }

    t = ov_auth_throttle_free(t);
    FUZZ_CHECK(t == NULL);
    return 0;
}

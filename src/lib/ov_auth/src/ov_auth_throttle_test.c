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
        @file           ov_auth_throttle_test.c
        @author         Markus Töpfer

        @ingroup        ov_auth

        @brief          Unit tests for unified auth throttling and secret
                        sanitization.

        ------------------------------------------------------------------------
*/
#include "ov_auth_throttle.c"
#include <ov_test/testrun.h>
#include <stdio.h>

static int test_delay_curve(void) {

    ov_auth_throttle_config cfg = {
        .free_failures = 5,
        .first_delay_usec = 5 * 1000000ULL,
        .max_delay_usec = 5 * 60 * 1000000ULL,
        .forget_usec = 60 * 60 * 1000000ULL,
        .max_entries_per_bucket = 16,
    };

    testrun(0 == ov_auth_throttle_delay_usec(&cfg, 0));
    testrun(0 == ov_auth_throttle_delay_usec(&cfg, 4));
    testrun(5 * 1000000ULL == ov_auth_throttle_delay_usec(&cfg, 5));
    testrun(10 * 1000000ULL == ov_auth_throttle_delay_usec(&cfg, 6));
    testrun(20 * 1000000ULL == ov_auth_throttle_delay_usec(&cfg, 7));
    testrun(cfg.max_delay_usec == ov_auth_throttle_delay_usec(&cfg, 35));
    testrun(cfg.max_delay_usec == ov_auth_throttle_delay_usec(&cfg, UINT32_MAX));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_partitioned_buckets_and_eviction(void) {

    ov_auth_throttle_config cfg = {
        .free_failures = 3,
        .first_delay_usec = 1000000ULL,
        .max_delay_usec = 16000000ULL,
        .forget_usec = 60 * 1000000ULL,
        .max_entries_per_bucket = 4,
    };

    ov_auth_throttle *t = ov_auth_throttle_create(cfg);
    testrun(t);

    uint64_t now = 100000000ULL;

    /* Lock out user "alice" and IP "10.0.0.1" */
    for (int i = 0; i < 3; ++i)
        ov_auth_throttle_record_failure_at(t, -1, "10.0.0.1", "alice", now);

    testrun(ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "10.0.0.1", NULL, now));

    /* Spray 20 bogus usernames: must NOT evict locked-out "alice" nor IP */
    for (int i = 0; i < 20; ++i) {
        char u[32] = {0};
        snprintf(u, sizeof(u), "spray%d", i);
        ov_auth_throttle_record_failure_at(t, -1, NULL, u, now + 10);
    }

    testrun(4 == ov_auth_throttle_user_count(t));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now + 10));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "10.0.0.1", NULL, now + 10));

    /* After delay expires, alice is unblocked; after forget_usec, cleaned up */
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice",
                                            now + 1000001ULL));
    ov_auth_throttle_cleanup_at(t, now + 61 * 1000000ULL);
    testrun(0 == ov_auth_throttle_user_count(t));

    t = ov_auth_throttle_free(t);
    testrun(!t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_connection_cap_and_reset_flags(void) {

    ov_auth_throttle_config cfg = {
        .free_failures = 5,
        .first_delay_usec = 1000000ULL,
        .max_delay_usec = 10000000ULL,
        .forget_usec = 60 * 1000000ULL,
        .max_entries_per_bucket = 16,
        .connection_failures_max = 3,
    };

    ov_auth_throttle *t = ov_auth_throttle_create(cfg);
    testrun(t);

    uint64_t now = 1000ULL;
    for (int i = 0; i < 3; ++i)
        ov_auth_throttle_record_failure_at(t, 42, "127.0.0.1", "bob", now);

    testrun(ov_auth_throttle_is_blocked_at(t, 42, NULL, NULL, now));
    testrun(!ov_auth_throttle_is_blocked_at(t, 43, NULL, NULL, now));

    /* Password step succeeded with MFA pending: keep socket, user & IP
     * failures so repeated first-factor logins cannot defeat MFA throttling! */
    ov_auth_throttle_record_success_at(t, 42, "127.0.0.1", "bob", false, now);
    testrun(ov_auth_throttle_is_blocked_at(t, 42, NULL, NULL, now));
    testrun(ov_auth_throttle_has_user(t, "bob"));

    /* Final MFA step succeeded: clear socket and user failures, while
     * keeping shared IP counter intact (decays via forget_usec). */
    ov_auth_throttle_record_success_at(t, 42, "127.0.0.1", "bob", true, now);
    testrun(!ov_auth_throttle_is_blocked_at(t, 42, NULL, NULL, now));
    testrun(!ov_auth_throttle_has_user(t, "bob"));

    /* Cross-account spraying from an IP cannot wipe IP lockout via a valid
     * login to another account. */
    for (int i = 0; i < 6; ++i)
        ov_auth_throttle_record_failure_at(t, 50, "10.9.8.7", "victim", now);
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "10.9.8.7", NULL, now));
    ov_auth_throttle_record_success_at(t, 50, "10.9.8.7", "attacker", true,
                                       now);
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "10.9.8.7", NULL, now));

    /* Connection closed clears socket cap */
    for (int i = 0; i < 3; ++i)
        ov_auth_throttle_record_failure_at(t, 99, NULL, NULL, now);
    testrun(ov_auth_throttle_is_blocked_at(t, 99, NULL, NULL, now));
    ov_auth_throttle_connection_closed(t, 99);
    testrun(!ov_auth_throttle_is_blocked_at(t, 99, NULL, NULL, now));

    t = ov_auth_throttle_free(t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_full_tables_networks(void) {

    /* Full tables of entries in backoff count nothing for new keys: a
     * peer is tracked by its network then, and refused if that cannot be
     * tracked either. One free failure: each entry is in backoff. */

    ov_auth_throttle_config cfg = {
        .free_failures = 1,
        .first_delay_usec = 1000000ULL,
        .max_delay_usec = 16000000ULL,
        .forget_usec = 600 * 1000000ULL,
        .max_entries_per_bucket = 2,
    };

    ov_auth_throttle *t = ov_auth_throttle_create(cfg);
    testrun(t);

    uint64_t now = 100000000ULL;

    // users and IPs full, of entries in backoff
    ov_auth_throttle_record_failure_at(t, -1, "10.0.1.1", "u1", now);
    ov_auth_throttle_record_failure_at(t, -1, "10.0.2.1", "u2", now);
    testrun(2 == ov_auth_throttle_user_count(t));

    /* A new IP of a new network: its IP is not held, its network is. It
     * gets a guess at a name the user table does not hold, counted for
     * its network */
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "2001:db8:a:1::1",
                                            "victim", now));
    ov_auth_throttle_record_failure_at(t, -1, "2001:db8:a:1::1", "victim",
                                       now);
    testrun(!ov_auth_throttle_has_user(t, "victim"));

    // another /64 of the /48 failed before
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "2001:db8:a:2::1",
                                           "victim", now));
    // another /48 did not
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "2001:db8:b:1::1",
                                            "victim", now));

    /* Without a name (a shared secret): the network of a peer the IP
     * table does not hold is blocked after its free failures (16) */
    for (int i = 0; i < 15; ++i) {
        char ip[64] = {0};
        snprintf(ip, sizeof(ip), "2001:db8:a:%x::1", 0x100 + i);
        testrun(!ov_auth_throttle_is_blocked_at(t, -1, ip, NULL, now));
        ov_auth_throttle_record_failure_at(t, -1, ip, NULL, now);
    }
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "2001:db8:a:ffff::1", NULL,
                                           now));
    // an IPv4 address mapped into IPv6 is of its /24
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "::ffff:10.0.9.1", NULL,
                                            now));

    /* Another network in backoff: the network table is full of entries in
     * backoff too, a peer of a new network is counted nowhere: refused */
    for (int i = 0; i < 16; ++i)
        ov_auth_throttle_record_failure_at(t, -1, "192.0.2.1", NULL, now);
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "198.51.100.1", NULL, now));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "198.51.100.1", "victim",
                                           now));
    // a name the user table holds is counted for it: not refused for that
    now += 20 * 1000000ULL; // the backoff of u1 is over
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "198.51.100.1", "u1", now));

    // all of it forgotten
    now += 601 * 1000000ULL;
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "198.51.100.1", "victim",
                                            now));

    testrun(NULL == ov_auth_throttle_free(t));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_network_neighbours(void) {

    /* A network in backoff does not lock its peers without failures out
     * of logins with a name: one host cannot lock out its /24 */

    ov_auth_throttle_config cfg = {
        .free_failures = 1,
        .first_delay_usec = 1000000ULL,
        .max_delay_usec = 16000000ULL,
        .forget_usec = 600 * 1000000ULL,
        .max_entries_per_bucket = 64,
    };

    ov_auth_throttle *t = ov_auth_throttle_create(cfg);
    testrun(t);

    uint64_t now = 100000000ULL;

    // 16 failures of one host: its /24 in backoff
    for (int i = 0; i < 16; ++i)
        ov_auth_throttle_record_failure_at(t, -1, "203.0.113.7", NULL, now);

    // the host itself, any name or none
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "203.0.113.7", "alice", now));

    // a neighbour without failures: with a name yes, a shared secret no
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "203.0.113.8", "alice",
                                            now));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "203.0.113.8", NULL, now));

    // asked for the peer only: the neighbour is not blocked, the host is
    testrun(!ov_auth_throttle_is_peer_blocked_at(t, -1, "203.0.113.8", now));
    testrun(ov_auth_throttle_is_peer_blocked_at(t, -1, "203.0.113.7", now));
    testrun(!ov_auth_throttle_is_peer_blocked_at(NULL, -1, "203.0.113.7", now));
    testrun(!ov_auth_throttle_is_peer_blocked(t, -1, "198.51.100.1"));
    // without an IP the network cannot be told: nothing known, not blocked
    testrun(!ov_auth_throttle_is_peer_blocked_at(t, -1, NULL, now));

    /* a neighbour with a check in work did not fail: its entry (made by
     * begin, without failures) is not "failed before" */
    testrun(ov_auth_throttle_begin_at(t, -1, "203.0.113.10", "dave", now));
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "203.0.113.10", "erin",
                                            now));
    testrun(!ov_auth_throttle_is_peer_blocked_at(t, -1, "203.0.113.10", now));
    // (without a name the network blocks as before)
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "203.0.113.10", NULL, now));
    ov_auth_throttle_end(t, "203.0.113.10", "dave");
    testrun(!ov_auth_throttle_is_peer_blocked_at(t, -1, "203.0.113.10", now));
    // its connection
    ov_auth_throttle_record_failure_at(t, 5, NULL, NULL, now);
    ov_auth_throttle_record_failure_at(t, 5, NULL, NULL, now);
    testrun(ov_auth_throttle_is_peer_blocked_at(t, 5, NULL, now));
    testrun(!ov_auth_throttle_is_peer_blocked_at(t, 6, NULL, now));

    // a neighbour which failed before is blocked by the network
    ov_auth_throttle_record_failure_at(t, -1, "203.0.113.9", "bob", now);
    testrun(ov_auth_throttle_is_peer_blocked_at(t, -1, "203.0.113.9",
                                                now + 1500000ULL));
    now += 1500000ULL; // its own backoff (1 s) is over, the one of the
                       // network (2 s, 17 failures) not
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "203.0.113.9", "carol",
                                           now));

    // another network is not concerned
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "198.51.100.1", NULL, now));

    testrun(NULL == ov_auth_throttle_free(t));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_pending_network_backoff(void) {

    /* A peer without failures in a network in backoff is let through with
     * a name, but with one check in work at a time: else a new address
     * began free_failures x 4 checks before the first failure was counted */

    ov_auth_throttle_config cfg = {
        .free_failures = 5,
        .first_delay_usec = 1000000ULL,
        .max_delay_usec = 16000000ULL,
        .forget_usec = 600 * 1000000ULL,
        .max_entries_per_bucket = 64,
    };

    ov_auth_throttle *t = ov_auth_throttle_create(cfg);
    testrun(t);

    uint64_t now = 100000000ULL;

    // one failure less than the backoff of the network needs: 20 at once
    for (int i = 0; i < 5 * OV_AUTH_THROTTLE_NET_FREE_FACTOR - 1; ++i)
        ov_auth_throttle_record_failure_at(t, -1, "203.0.113.7", NULL, now);

    char name[32] = {0};
    for (int i = 0; i < 20; ++i) {
        snprintf(name, sizeof(name), "user%i", i);
        testrun(ov_auth_throttle_begin_at(t, -1, "203.0.113.8", name, now));
    }
    testrun(!ov_auth_throttle_begin_at(t, -1, "203.0.113.8", "user20", now));
    for (int i = 0; i < 20; ++i) {
        snprintf(name, sizeof(name), "user%i", i);
        ov_auth_throttle_end(t, "203.0.113.8", name);
    }

    // the network in backoff: none in work - begun, one in work - refused
    ov_auth_throttle_record_failure_at(t, -1, "203.0.113.7", NULL, now);

    testrun(ov_auth_throttle_begin_at(t, -1, "203.0.113.8", "dave", now));
    testrun(!ov_auth_throttle_begin_at(t, -1, "203.0.113.8", "erin", now));
    testrun(!ov_auth_throttle_begin_at(t, -1, "203.0.113.8", "dave", now));

    /* nobody is locked out: the peer is not blocked, the refused check was
     * no failure, and it is begun once the first one is ended */
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "203.0.113.8", "erin", now));
    testrun(!ov_auth_throttle_has_user(t, "erin"));
    // another address of the network has its own one
    testrun(ov_auth_throttle_begin_at(t, -1, "203.0.113.9", "erin", now));
    ov_auth_throttle_end(t, "203.0.113.9", "erin");

    ov_auth_throttle_end(t, "203.0.113.8", "dave");
    testrun(ov_auth_throttle_begin_at(t, -1, "203.0.113.8", "erin", now));

    // the one guess failed: the peer failed before, the network blocks it
    ov_auth_throttle_end(t, "203.0.113.8", "erin");
    ov_auth_throttle_record_failure_at(t, -1, "203.0.113.8", "erin", now);
    testrun(!ov_auth_throttle_begin_at(t, -1, "203.0.113.8", "frank",
                                       now + 1500000ULL));

    // another network is not concerned: several at once
    testrun(ov_auth_throttle_begin_at(t, -1, "198.51.100.8", "gina", now));
    testrun(ov_auth_throttle_begin_at(t, -1, "198.51.100.8", "hank", now));
    ov_auth_throttle_end(t, "198.51.100.8", "gina");
    ov_auth_throttle_end(t, "198.51.100.8", "hank");

    // the backoff of the network over: several at once again
    now += 600 * 1000000ULL - 1;
    testrun(ov_auth_throttle_begin_at(t, -1, "203.0.113.10", "gina", now));
    testrun(ov_auth_throttle_begin_at(t, -1, "203.0.113.10", "hank", now));
    ov_auth_throttle_end(t, "203.0.113.10", "gina");
    ov_auth_throttle_end(t, "203.0.113.10", "hank");

    testrun(NULL == ov_auth_throttle_free(t));

    /* A name the full user table cannot take: a peer without failures is
     * let through for it, with one check in work at a time */

    cfg.free_failures = 1;
    cfg.max_entries_per_bucket = 2;
    t = ov_auth_throttle_create(cfg);
    testrun(t);
    now = 100000000ULL;

    ov_auth_throttle_record_failure_at(t, -1, "192.0.2.1", "a", now);
    // (from one address: the IP table is not full)
    ov_auth_throttle_record_failure_at(t, -1, "192.0.2.1", "b", now);
    testrun(2 == ov_auth_throttle_user_count(t));

    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "198.51.100.1", "c", now));
    testrun(ov_auth_throttle_begin_at(t, -1, "198.51.100.1", "c", now));
    testrun(!ov_auth_throttle_begin_at(t, -1, "198.51.100.1", "d", now));
    ov_auth_throttle_end(t, "198.51.100.1", "c");
    testrun(ov_auth_throttle_begin_at(t, -1, "198.51.100.1", "d", now));
    ov_auth_throttle_end(t, "198.51.100.1", "d");

    testrun(NULL == ov_auth_throttle_free(t));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_pending_checks(void) {

    /* Checks in work are counted: as many at once as failures are free */

    ov_auth_throttle_config cfg = {
        .free_failures = 3,
        .first_delay_usec = 1000000ULL,
        .max_delay_usec = 16000000ULL,
        .forget_usec = 600 * 1000000ULL,
        .max_entries_per_bucket = 64,
    };

    ov_auth_throttle *t = ov_auth_throttle_create(cfg);
    testrun(t);

    uint64_t now = 100000000ULL;

    testrun(ov_auth_throttle_begin_at(NULL, -1, NULL, "alice", now));

    // 3 at once for a name, from whatever address
    testrun(ov_auth_throttle_begin_at(t, -1, "192.0.2.1", "alice", now));
    testrun(ov_auth_throttle_begin_at(t, -1, "192.0.2.2", "alice", now));
    testrun(ov_auth_throttle_begin_at(t, -1, "192.0.2.3", "Alice ", now));
    testrun(!ov_auth_throttle_begin_at(t, -1, "192.0.2.4", "alice", now));
    testrun(OV_AUTH_THROTTLE_BUSY ==
            request_at(t, -1, "192.0.2.4", "alice", now));
    testrun(ov_auth_throttle_begin_at(t, -1, "192.0.2.4", "bob", now));
    ov_auth_throttle_end(t, "192.0.2.4", "bob");
    testrun(!ov_auth_throttle_has_user(t, "bob"));

    // one failed: 2 left (one of them in work still), then blocked
    ov_auth_throttle_end(t, "192.0.2.1", "alice");
    ov_auth_throttle_record_failure_at(t, -1, "192.0.2.1", "alice", now);
    testrun(!ov_auth_throttle_begin_at(t, -1, "192.0.2.5", "alice", now));
    ov_auth_throttle_end(t, "192.0.2.2", "alice");
    testrun(ov_auth_throttle_begin_at(t, -1, "192.0.2.5", "alice", now));
    ov_auth_throttle_end(t, "192.0.2.5", "alice");
    ov_auth_throttle_end(t, "192.0.2.3", "alice");

    // a success with nothing in work forgets the name
    ov_auth_throttle_record_success_at(t, -1, "192.0.2.1", "alice", true, now);
    testrun(!ov_auth_throttle_has_user(t, "alice"));

    // an IP: 4 times as many (12), whatever the names
    char name[32] = {0};
    for (int i = 0; i < 12; ++i) {
        snprintf(name, sizeof(name), "user%i", i);
        testrun(ov_auth_throttle_begin_at(t, -1, "198.51.100.7", name, now));
    }
    testrun(OV_AUTH_THROTTLE_BUSY ==
            request_at(t, -1, "198.51.100.7", "user12", now));
    testrun(ov_auth_throttle_begin_at(t, -1, "198.51.100.8", "user12", now));

    // never ended: forgotten after 2 minutes
    now += 121 * 1000000ULL;
    testrun(ov_auth_throttle_begin_at(t, -1, "198.51.100.7", "user12", now));

    // failures are something else than checks in work
    for (int i = 0; i < 4; ++i)
        ov_auth_throttle_record_failure_at(t, -1, "203.0.113.9", "carol", now);
    testrun(OV_AUTH_THROTTLE_BLOCKED ==
            request_at(t, -1, "203.0.113.9", "carol", now));
    testrun(OV_AUTH_THROTTLE_BEGUN ==
            ov_auth_throttle_request(NULL, -1, NULL, "carol"));
    testrun(OV_AUTH_THROTTLE_BEGUN ==
            ov_auth_throttle_request(t, -1, "203.0.113.10", "dave"));
    ov_auth_throttle_end(t, "203.0.113.10", "dave");

    // nothing to end is no error
    ov_auth_throttle_end(t, "203.0.113.1", "nobody");
    ov_auth_throttle_end(NULL, NULL, NULL);
    ov_auth_throttle_end(t, NULL, NULL);

    testrun(NULL == ov_auth_throttle_free(t));

    /* ip_pending_max: many users behind one address (NAT) at once */

    cfg.ip_pending_max = 128;
    cfg.max_entries_per_bucket = 512;
    t = ov_auth_throttle_create(cfg);
    testrun(t);
    testrun(128 == t->config.ip_pending_max);

    for (int i = 0; i < 128; ++i) {
        snprintf(name, sizeof(name), "nat%i", i);
        testrun(ov_auth_throttle_begin_at(t, -1, "198.51.100.20", name, now));
    }
    testrun(OV_AUTH_THROTTLE_BUSY ==
            request_at(t, -1, "198.51.100.20", "nat128", now));
    testrun(ov_auth_throttle_begin_at(t, -1, "198.51.100.21", "nat128", now));
    ov_auth_throttle_end(t, "198.51.100.21", "nat128");

    for (int i = 0; i < 128; ++i) {
        snprintf(name, sizeof(name), "nat%i", i);
        ov_auth_throttle_end(t, "198.51.100.20", name);
    }

    // one failure of the address: 2 of 3 free failures left, 128 * 2 / 3
    ov_auth_throttle_record_failure_at(t, -1, "198.51.100.20", "nat0", now);
    for (int i = 1; i <= 85; ++i) {
        snprintf(name, sizeof(name), "nat%i", i);
        testrun(ov_auth_throttle_begin_at(t, -1, "198.51.100.20", name, now));
    }
    testrun(OV_AUTH_THROTTLE_BUSY ==
            request_at(t, -1, "198.51.100.20", "nat86", now));

    for (int i = 1; i <= 85; ++i) {
        snprintf(name, sizeof(name), "nat%i", i);
        ov_auth_throttle_end(t, "198.51.100.20", name);
    }

    testrun(NULL == ov_auth_throttle_free(t));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_sanitize_request(void) {

    const char *raw =
        "{\"event\":\"login\",\"uuid\":\"1\",\"parameter\":{"
        "\"user\":\"alice\",\"password\":\"s3cr3t\",\"session\":\"tok123\","
        "\"current_password\":\"0ld\"}}";

    ov_value *msg =
        ov_value_json_parse(raw, strlen(raw), ov_value_config_default(), NULL);
    testrun(msg);

    ov_value *san = ov_auth_sanitize_request(msg);
    testrun(san);
    testrun(0 == strcmp("alice", ov_value_get_string(
                                     ov_value_pointer_get(san, "/parameter/user"))));
    testrun(NULL == ov_value_pointer_get(san, "/parameter/password"));
    testrun(NULL == ov_value_pointer_get(san, "/parameter/session"));
    testrun(NULL == ov_value_pointer_get(san, "/parameter/current_password"));

    /* Original still had password & session until cleansed in-place */
    testrun(NULL != ov_value_pointer_get(msg, "/parameter/password"));
    testrun(NULL != ov_value_pointer_get(msg, "/parameter/session"));
    testrun(NULL != ov_value_pointer_get(msg, "/parameter/current_password"));
    ov_auth_cleanse_request_secrets(msg);
    testrun(NULL == ov_value_pointer_get(msg, "/parameter/password"));
    testrun(NULL == ov_value_pointer_get(msg, "/parameter/current_password"));
    testrun(NULL == ov_value_pointer_get(msg, "/parameter/session"));

    ov_value_free(san);
    ov_value_free(msg);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_user_variants(void) {

    ov_auth_throttle_config cfg = {
        .free_failures = 3,
        .first_delay_usec = 1000000ULL,
        .max_delay_usec = 16000000ULL,
        .forget_usec = 60 * 1000000ULL,
        .max_entries_per_bucket = 4,
    };

    ov_auth_throttle *t = ov_auth_throttle_create(cfg);
    testrun(t);

    uint64_t now = 100000000ULL;

    /* Variants of one name share one bucket */
    ov_auth_throttle_record_failure_at(t, -1, NULL, "alice", now);
    ov_auth_throttle_record_failure_at(t, -1, NULL, "Alice", now);
    ov_auth_throttle_record_failure_at(t, -1, NULL, " ALICE\t", now);

    testrun(1 == ov_auth_throttle_user_count(t));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, NULL, "aLiCe", now));
    testrun(ov_auth_throttle_has_user(t, "ALICE "));
    testrun(!ov_auth_throttle_has_user(t, "   "));

    /* After its delay, junk names must not evict alice (who reached the
     * backoff) and so reset her count */
    now += 2000000ULL;
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now));

    for (int i = 0; i < 20; ++i) {
        char u[32] = {0};
        snprintf(u, sizeof(u), "junk%d", i);
        ov_auth_throttle_record_failure_at(t, -1, NULL, u, now);
    }

    testrun(ov_auth_throttle_has_user(t, "alice"));
    ov_auth_throttle_record_failure_at(t, -1, NULL, "alice", now);
    testrun(ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now));

    /* Junk names in backoff themselves fill the table: alice is kept (it
     * was evicted the moment her backoff was over, and her count reset),
     * a name the table does not hold is blocked from a peer which
     * failed before or an unknown one, not from a peer without failures */
    now += 20000000ULL;
    for (int i = 0; i < 3; ++i) {
        char u[32] = {0};
        snprintf(u, sizeof(u), "locked%d", i);
        for (int k = 0; k < 3; ++k)
            ov_auth_throttle_record_failure_at(t, -1, NULL, u, now);
    }
    testrun(4 == ov_auth_throttle_user_count(t));
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now));

    ov_auth_throttle_record_failure_at(t, -1, NULL, "newcomer", now);
    testrun(ov_auth_throttle_has_user(t, "alice"));
    testrun(!ov_auth_throttle_has_user(t, "newcomer"));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, NULL, "newcomer", now));
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "192.0.2.1", "newcomer",
                                            now));
    ov_auth_throttle_record_failure_at(t, -1, "192.0.2.2", "locked0", now);
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "192.0.2.2", "newcomer",
                                           now));

    /* The IP partition does not fail closed: its table full of peers in
     * backoff, a new peer is not blocked */
    for (int i = 0; i < 8; ++i) {
        char ipx[32] = {0};
        snprintf(ipx, sizeof(ipx), "198.51.100.%d", i);
        for (int k = 0; k < 3; ++k)
            ov_auth_throttle_record_failure_at(t, -1, ipx, NULL, now);
    }
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "203.0.113.9", NULL, now));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "198.51.100.0", NULL, now));
    // the table full, the last one is not held, so not blocked
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "198.51.100.7", NULL, now));

    // forgotten, there is room again
    now += 61 * 1000000ULL;
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, NULL, "newcomer", now));

    /* A success of the own account does not clear the failures of the
     * IP: 2 failures for others, a success, and again, block the IP */
    const char *ip = "10.0.0.7";
    for (int round = 0; round < 3; ++round) {
        ov_auth_throttle_record_failure_at(t, -1, ip, "victim", now);
        ov_auth_throttle_record_failure_at(t, -1, ip, "victim2", now);
        ov_auth_throttle_record_success_at(t, -1, ip, "mallory", true, now);
    }
    testrun(ov_auth_throttle_is_blocked_at(t, -1, ip, NULL, now));

    /* The addresses of an IPv6 /64 are one IP, as are an IPv4 address and
     * the same address mapped into IPv6 */
    for (int i = 0; i < 3; ++i) {
        char v6[64] = {0};
        snprintf(v6, sizeof(v6), "2001:db8:7:8::%x", i + 1);
        ov_auth_throttle_record_failure_at(t, -1, v6, NULL, now);
    }
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "2001:db8:7:8:ab::cd", NULL,
                                           now));
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "2001:db8:7:9::1", NULL,
                                            now));

    for (int i = 0; i < 3; ++i)
        ov_auth_throttle_record_failure_at(t, -1, "::ffff:198.51.100.3", NULL,
                                           now);
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "198.51.100.3", NULL, now));

    t = ov_auth_throttle_free(t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static int test_keys(void) {

    char out[IP_KEY_MAX + NET_KEY_MAX + USER_KEY_MAX] = {0};

    // the key of an IP
    testrun(NULL == ip_key(NULL, out));
    testrun(NULL == ip_key("", out));

    const char *v4 = "10.1.2.3";
    testrun(v4 == ip_key(v4, out));

    const char *name = "host.example";
    testrun(name == ip_key(name, out));

    testrun(out == ip_key("::ffff:10.1.2.3", out));
    testrun(0 == strcmp(out, "10.1.2.3"));

    testrun(out == ip_key("2001:db8:1:2:3:4:5:6", out));
    testrun(0 == strcmp(out, "2001:db8:1:2::/64"));

    testrun(out == ip_key("2001:db8:1:2::", out));
    testrun(0 == strcmp(out, "2001:db8:1:2::/64"));

    testrun(out == ip_key("::1", out));
    testrun(0 == strcmp(out, "::/64"));

    // the key of its network
    testrun(NULL == net_key(NULL, out));
    testrun(NULL == net_key("", out));
    testrun(NULL == net_key("host.example", out));
    testrun(NULL == net_key("10.1.2", out));
    testrun(NULL == net_key("10.1.2.3.4", out));

    testrun(out == net_key("10.1.2.3", out));
    testrun(0 == strcmp(out, "10.1.2.0/24"));

    testrun(out == net_key("10.1.2.255", out));
    testrun(0 == strcmp(out, "10.1.2.0/24"));

    testrun(out == net_key("::ffff:10.1.2.3", out));
    testrun(0 == strcmp(out, "10.1.2.0/24"));

    testrun(out == net_key("2001:db8:1:2:3:4:5:6", out));
    testrun(0 == strcmp(out, "2001:db8:1::/48"));

    testrun(out == net_key("2001:db8:1:ffff::1", out));
    testrun(0 == strcmp(out, "2001:db8:1::/48"));

    // the key of a user
    testrun(NULL == user_key(NULL, out));
    testrun(NULL == user_key("", out));
    testrun(NULL == user_key("   ", out));
    testrun(NULL == user_key(" \t \t", out));

    testrun(out == user_key("alice", out));
    testrun(0 == strcmp(out, "alice"));

    testrun(out == user_key(" \tALICE Smith\t ", out));
    testrun(0 == strcmp(out, "alice smith"));

    testrun(out == user_key("Az09_@[`{", out));
    testrun(0 == strcmp(out, "az09_@[`{"));

    // inner runs of blanks are one space
    testrun(out == user_key("Alice \t  Smith", out));
    testrun(0 == strcmp(out, "alice smith"));
    testrun(out == user_key("\xc2\xa0" "Alice\xc2\xa0\xc2\xa0Smith ", out));
    testrun(0 == strcmp(out, "alice smith"));

    // case and accents of Latin-1, Latin Extended-A, Greek and Cyrillic
    testrun(out == user_key("J\xc3\x96RG", out)); // JÖRG
    testrun(0 == strcmp(out, "jorg"));
    testrun(out == user_key("\xc3\x97\xc3\x9f\xc3\x9e", out)); // ×ßÞ
    testrun(0 == strcmp(out, "\xc3\x97ss\xc3\xbe"));
    testrun(out == user_key("\xc5\x81\xc3\xb3" "d\xc5\xba", out)); // Łódź
    testrun(0 == strcmp(out, "\xc5\x82odz"));
    testrun(out == user_key("\xc5\xbb\xc4\x8c\xc5\x81\xc5\xb8", out));
    testrun(0 == strcmp(out, "zc\xc5\x82y"));
    testrun(out == user_key("\xce\xa3\xd0\x96\xd0\x81", out)); // ΣЖЁ
    testrun(0 == strcmp(out, "\xcf\x83\xd0\xb6\xd0\xb5"));

    // bytes which are no UTF-8 are kept
    testrun(out == user_key("A\xff\xc3" "B", out));
    testrun(0 == strcmp(out, "a\xff\xc3" "b"));

    // the same as the folded variants: one bucket
    char other[USER_KEY_MAX] = {0};
    testrun(other == user_key("j\xc3\xb6rg", other));
    testrun(out == user_key("  J\xc3\x96RG ", out));
    testrun(0 == strcmp(out, other));

    // the slots of a table
    testrun(PARTITION_SLOTS_MIN == partition_slots(0));
    testrun(PARTITION_SLOTS_MIN == partition_slots(4 * PARTITION_SLOTS_MIN - 1));
    testrun(1024 == partition_slots(OV_AUTH_THROTTLE_DEFAULT_MAX_ENTRIES));
    testrun(PARTITION_SLOTS_MAX == partition_slots(SIZE_MAX));

    // a name longer than the key is cut
    char long_name[USER_KEY_MAX + 50] = {0};
    memset(long_name, 'A', sizeof(long_name) - 1);
    testrun(out == user_key(long_name, out));
    testrun(USER_KEY_MAX - 1 == strlen(out));
    for (size_t i = 0; i < USER_KEY_MAX - 1; i++)
        testrun('a' == out[i]);

    // a network has some more free failures than an IP
    ov_auth_throttle_config cfg = {.free_failures = 3, .forget_usec = 7};
    ov_auth_throttle_config net = net_config(&cfg);
    testrun(3 * OV_AUTH_THROTTLE_NET_FREE_FACTOR == net.free_failures);
    testrun(7 == net.forget_usec);

    cfg.free_failures = UINT32_MAX / 2;
    net = net_config(&cfg);
    testrun(UINT32_MAX == net.free_failures);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_user_key_unicode(void) {

    char ref[USER_KEY_MAX] = {0};
    char out[USER_KEY_MAX] = {0};

    struct {
        const char *ref;
        const char *variants[12];
    } groups[] = {

        {"alice",
         {"ALICE", "\xef\xbd\x81lice",       // fullwidth a
          "\xef\xbc\xa1\xef\xbc\xac" "ice", // fullwidth A L
          "alice\xe2\x80\x8b",               // + ZWSP
          "al\xc2\xad" "ice",                 // soft hyphen
          "\xef\xbb\xbf" "a\xe2\x80\x8d" "lice\xe2\x81\xa0", // BOM ZWJ WJ
          "\xe2\x80\xae" "alice\xe2\x80\xac", // bidi override
          "a\xef\xb8\x8flice",               // variation selector
          "\xc3\xa1l\xc3\xaf" "ce",          // áliïce
          "a\xcc\x81lice",                    // a + U+0301
          "\xe3\x80\x80" "alice\x01",         // ideographic space, control
          NULL}},

        {"emile",
         {"\xc3\xa9mile",             // precomposed é
          "e\xcc\x81mile",            // e + U+0301
          "\xc3\x89MILE",             // É
          "E\xcc\x81MILE", "\xe1\xba\xb9mile", // ẹ
          NULL}},

        {"\xce\x86lpha",              // Ά
         {"\xce\xac" "LPHA",          // ά
          "\xce\x91lpha",             // Α
          "\xce\xb1\xcc\x81lpha",     // α + U+0301
          "\xe1\xbe\xbb" "lpha",         // Ά of Greek Extended
          NULL}},

        {"\xce\xbf\xce\xb4\xcf\x85\xcf\x83\xcf\x83\xce\xb5\xcf\x8d\xcf\x82", // οδυσσεύς
         {"\xce\x9f\xce\x94\xce\xa5\xce\xa3\xce\xa3\xce\x95\xce\xa5\xce\xa3", // ΟΔΥΣΣΕΥΣ
          "\xce\xbf\xce\xb4\xcf\x85\xcf\x83\xcf\x83\xce\xb5\xcf\x85\xcf\x83", // final σ
          NULL}},

        {"stra\xc3\x9f" "e", {"STRASSE", "Strasse", NULL}},

        {"\xd0\x81\xd0\xb6", // Ёж
         {"\xd0\xb5\xd0\xb6", "\xd0\x95\xcc\x88\xd0\x96", NULL}},

        {"anna smith",
         {"anna\xe2\x80\x83\xe2\x80\x89smith", // em space, thin space
          "  ANNA \n SMITH \xe2\x80\xa8", NULL}},
    };

    for (size_t g = 0; g < sizeof(groups) / sizeof(groups[0]); ++g) {

        testrun(ref == user_key(groups[g].ref, ref));

        for (size_t v = 0; groups[g].variants[v]; ++v) {
            testrun(out == user_key(groups[g].variants[v], out));
            if (0 != strcmp(ref, out)) {
                testrun_log_error("group %zu variant %zu: %s != %s", g, v,
                                  out, ref);
                testrun(false);
            }
        }
    }

    // only ignorables and spaces: no name
    testrun(NULL == user_key("\xe2\x80\x8b\xc2\xad \xcc\x81", out));

    // a different name stays different
    testrun(out == user_key("bob", out));
    testrun(0 == strcmp(out, "bob"));
    testrun(out == user_key("\xd0\x91\xd0\xbe\xd0\xb1", out)); // Боб
    testrun(0 != strcmp(out, "bob"));

    // the tables are sorted (binary search), apart from each other
    for (size_t i = 1; i < sizeof(FOLD_TABLE) / sizeof(FOLD_TABLE[0]); ++i)
        testrun(FOLD_TABLE[i - 1].cp < FOLD_TABLE[i].cp);
    for (size_t i = 1;
         i < sizeof(FOLD_COMPAT_TABLE) / sizeof(FOLD_COMPAT_TABLE[0]); ++i)
        testrun(FOLD_COMPAT_TABLE[i - 1].cp < FOLD_COMPAT_TABLE[i].cp);
    for (size_t i = 0;
         i < sizeof(FOLD_COMPAT_TABLE) / sizeof(FOLD_COMPAT_TABLE[0]); ++i) {
        if ((FOLD_COMPAT_TABLE[i].cp >= 0xC0) &&
            (FOLD_COMPAT_TABLE[i].cp <= 0xFFFF)) {
            for (size_t j = 0; j < sizeof(FOLD_TABLE) / sizeof(FOLD_TABLE[0]);
                 ++j)
                testrun(FOLD_TABLE[j].cp != FOLD_COMPAT_TABLE[i].cp);
        }
    }

    /* Look-alikes of other blocks (the PoC of the review of 4.6.8): KELVIN
     * SIGN, mathematical bold, circled, ordinal indicators, superscript */
    const struct {
        const char *in;
        const char *key;
    } compat[] = {
        {"\xe2\x84\xaa" "arl", "karl"},     // U+212A
        {"\xf0\x9d\x90\xa4" "arl", "karl"}, // U+1D424
        {"\xe2\x93\x9a" "arl", "karl"},     // U+24DA
        {"\xf0\x9d\x90\x8a" "ARL", "karl"}, // U+1D40A bold K
        {"\xc2\xaa" "lice", "alice"},        // U+00AA
        {"b\xc2\xba" "b", "bob"},            // U+00BA
        {"user\xc2\xb9", "user1"},           // U+00B9
        {"\xe2\x85\xa0" "x", "ix"},         // U+2160 ROMAN NUMERAL ONE
        {"\xc2\xb5", "\xce\xbc"},           // micro sign: mu
        {"\xe2\x85\xa7", "viii"},          // U+2167 ROMAN NUMERAL EIGHT
        {"\xe2\x85\xb7", "viii"},          // U+2177, the small one
        {"a \xe2\x91\xbd", "a (10)"},      // U+247D, 4 after a space
    };
    for (size_t i = 0; i < sizeof(compat) / sizeof(compat[0]); ++i) {
        testrun(out == user_key(compat[i].in, out));
        testrun(0 == strcmp(out, compat[i].key));
    }

    // other scripts are kept
    testrun(out == user_key("\xe4\xb8\xad", out)); // U+4E2D
    testrun(0 == strcmp(out, "\xe4\xb8\xad"));

    // the PoC of the review: all variants share one bucket
    ov_auth_throttle *t =
        ov_auth_throttle_create(ov_auth_throttle_config_default());
    testrun(t);

    uint64_t now = 1000000000ULL;
    char ip[32];
    for (int i = 0; i < 8; i++) {
        snprintf(ip, sizeof(ip), "203.0.%d.%d", i, i + 1);
        ov_auth_throttle_record_failure_at(t, -1, ip, "alice", now);
        snprintf(ip, sizeof(ip), "203.0.%d.%d", 10 + i, i + 1);
        ov_auth_throttle_record_failure_at(t, -1, ip, "\xc3\xa9mile", now);
        snprintf(ip, sizeof(ip), "203.0.%d.%d", 20 + i, i + 1);
        ov_auth_throttle_record_failure_at(t, -1, ip, "\xce\x86lpha", now);
    }
    now += 10;

    const char *blocked[] = {
        "alice",           "ALICE",         "\xef\xbd\x81lice",
        "alice\xe2\x80\x8b", "al\xc2\xad" "ice", "\xc3\xa9mile",
        "e\xcc\x81mile",   "\xce\x86lpha", "\xce\xac" "LPHA",
        "\xc2\xaa" "lice",
        "\xf0\x9d\x90\x9a" "lice", "\xe2\x93\x90" "lice",
    };
    for (size_t i = 0; i < sizeof(blocked) / sizeof(blocked[0]); ++i) {
        testrun(ov_auth_throttle_has_user(t, blocked[i]));
        testrun(ov_auth_throttle_is_blocked_at(t, -1, "198.51.100.77",
                                               blocked[i], now));
    }
    testrun(!ov_auth_throttle_has_user(t, "bob"));

    t = ov_auth_throttle_free(t);
    testrun(!t);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_config_defaults(void) {

    ov_auth_throttle_config def = ov_auth_throttle_config_default();
    testrun(OV_AUTH_THROTTLE_DEFAULT_FREE_FAILURES == def.free_failures);
    testrun(OV_AUTH_THROTTLE_DEFAULT_FIRST_DELAY_USEC == def.first_delay_usec);
    testrun(OV_AUTH_THROTTLE_DEFAULT_MAX_DELAY_USEC == def.max_delay_usec);
    testrun(OV_AUTH_THROTTLE_DEFAULT_FORGET_USEC == def.forget_usec);
    testrun(OV_AUTH_THROTTLE_DEFAULT_MAX_ENTRIES == def.max_entries_per_bucket);
    testrun(0 == def.connection_failures_max);
    testrun(0 == def.ip_pending_max);

    // nothing set: the defaults
    ov_auth_throttle *t = ov_auth_throttle_create((ov_auth_throttle_config){0});
    testrun(t);
    testrun(def.free_failures == t->config.free_failures);
    testrun(def.first_delay_usec == t->config.first_delay_usec);
    testrun(def.max_delay_usec == t->config.max_delay_usec);
    testrun(def.forget_usec == t->config.forget_usec);
    testrun(def.max_entries_per_bucket == t->config.max_entries_per_bucket);
    testrun(def.max_entries_per_bucket == t->users.max_entries);
    testrun(def.max_entries_per_bucket == t->ips.max_entries);
    testrun(def.max_entries_per_bucket == t->nets.max_entries);
    testrun(def.free_failures * PENDING_IP_FACTOR == t->config.ip_pending_max);
    testrun(NULL == ov_auth_throttle_free(t));

    // what is set is kept, the max delay is the first one at least
    t = ov_auth_throttle_create((ov_auth_throttle_config){
        .free_failures = 2,
        .first_delay_usec = 500,
        .max_delay_usec = 100,
        .forget_usec = 9000,
        .max_entries_per_bucket = 3,
        .connection_failures_max = 4,
        .ip_pending_max = 7});
    testrun(t);
    testrun(7 == t->config.ip_pending_max);
    testrun(2 == t->config.free_failures);
    testrun(500 == t->config.first_delay_usec);
    testrun(500 == t->config.max_delay_usec);
    testrun(9000 == t->config.forget_usec);
    testrun(3 == t->config.max_entries_per_bucket);
    testrun(4 == t->config.connection_failures_max);
    testrun(NULL == ov_auth_throttle_free(t));
    testrun(NULL == ov_auth_throttle_free(NULL));

    // the delay without config: the one of the default config
    testrun(0 == ov_auth_throttle_delay_usec(NULL, 0));
    testrun(0 == ov_auth_throttle_delay_usec(
                     NULL, OV_AUTH_THROTTLE_DEFAULT_FREE_FAILURES - 1));
    testrun(OV_AUTH_THROTTLE_DEFAULT_FIRST_DELAY_USEC ==
            ov_auth_throttle_delay_usec(
                NULL, OV_AUTH_THROTTLE_DEFAULT_FREE_FAILURES));
    testrun(2 * OV_AUTH_THROTTLE_DEFAULT_FIRST_DELAY_USEC ==
            ov_auth_throttle_delay_usec(
                NULL, OV_AUTH_THROTTLE_DEFAULT_FREE_FAILURES + 1));
    testrun(OV_AUTH_THROTTLE_DEFAULT_MAX_DELAY_USEC ==
            ov_auth_throttle_delay_usec(NULL, 1000));

    // never above the max, even if the next doubling passes it
    ov_auth_throttle_config cfg = {
        .free_failures = 1, .first_delay_usec = 6, .max_delay_usec = 10};
    testrun(0 == ov_auth_throttle_delay_usec(&cfg, 0));
    testrun(6 == ov_auth_throttle_delay_usec(&cfg, 1));
    testrun(10 == ov_auth_throttle_delay_usec(&cfg, 2));
    testrun(10 == ov_auth_throttle_delay_usec(&cfg, 3));

    cfg = (ov_auth_throttle_config){
        .free_failures = 1, .first_delay_usec = 4, .max_delay_usec = 10};
    testrun(4 == ov_auth_throttle_delay_usec(&cfg, 1));
    testrun(8 == ov_auth_throttle_delay_usec(&cfg, 2));
    testrun(10 == ov_auth_throttle_delay_usec(&cfg, 3));

    // a first delay above the max one (a config not created by us)
    cfg = (ov_auth_throttle_config){
        .free_failures = 1, .first_delay_usec = 20, .max_delay_usec = 10};
    testrun(10 == ov_auth_throttle_delay_usec(&cfg, 1));
    testrun(10 == ov_auth_throttle_delay_usec(&cfg, 5));

    // without throttle: nothing is blocked, nothing is known
    testrun(!ov_auth_throttle_is_blocked_at(NULL, 1, "10.0.0.1", "user", 1));
    testrun(!ov_auth_throttle_is_blocked(NULL, 1, "10.0.0.1", "user"));
    testrun(ov_auth_throttle_begin_at(NULL, 1, "10.0.0.1", "user", 1));
    testrun(ov_auth_throttle_begin(NULL, 1, "10.0.0.1", "user"));
    testrun(0 == ov_auth_throttle_user_count(NULL));
    testrun(!ov_auth_throttle_has_user(NULL, "user"));
    testrun(0 == ov_auth_throttle_user_last_seen(NULL, "user"));

    testrun(0 < ov_auth_throttle_now_usec());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_partition_cleanup_full(void) {

    /* A full table is cleaned up once per CLEANUP_INTERVAL_USEC, not for
     * each check: the forgotten entries stay that long, still blocking */

    const uint64_t forget = 1000;
    const uint32_t free_failures = 2;
    ov_auth_throttle_config cfg = {.free_failures = free_failures,
                                   .first_delay_usec = 10,
                                   .max_delay_usec = 100,
                                   .forget_usec = forget};

    ThrottlePartition p = {0};
    testrun(partition_init(&p, 2));

    for (size_t i = 0; i < free_failures; ++i) {
        partition_record_failure(&p, "a", &cfg, 1);
        partition_record_failure(&p, "b", &cfg, 1);
    }
    testrun(2 == partition_count(&p));

    testrun(partition_saturated(&p, 500, forget, free_failures));
    testrun(500 + CLEANUP_INTERVAL_USEC == p.cleanup_next_usec);

    // forgotten, but not cleaned up within the interval: fail closed
    testrun(partition_saturated(&p, 2000, forget, free_failures));
    testrun(NULL == partition_get_or_create(&p, "c", 2000, forget, 2));
    testrun(2 == partition_count(&p));

    // after it
    testrun(!partition_saturated(&p, 500 + CLEANUP_INTERVAL_USEC, forget,
                                 free_failures));
    testrun(0 == partition_count(&p));

    // a time before the last cleanup does not stop it
    partition_record_failure(&p, "a", &cfg, 10);
    partition_record_failure(&p, "a", &cfg, 10);
    partition_record_failure(&p, "b", &cfg, 10);
    partition_record_failure(&p, "b", &cfg, 10);
    testrun(partition_saturated(&p, 20, forget, free_failures));
    testrun(20 + CLEANUP_INTERVAL_USEC == p.cleanup_next_usec);

    partition_clear(&p);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_partition(void) {

    const uint64_t forget = 1000;
    const uint32_t free_failures = 2;
    ov_auth_throttle_config cfg = {.free_failures = free_failures,
                                   .first_delay_usec = 10,
                                   .max_delay_usec = 100,
                                   .forget_usec = forget};

    ThrottlePartition p = {0};
    testrun(partition_init(&p, 3));
    testrun(3 == p.max_entries);
    testrun(0 == partition_count(&p));
    testrun(0 == partition_count(NULL));

    ThrottlePartition none = {0};
    testrun(0 == partition_count(&none));
    testrun(NULL == partition_get(&none, "a", 1, forget));
    testrun(NULL == partition_get_or_create(&none, "a", 1, forget, 2));

    testrun(NULL == partition_get(NULL, "a", 1, forget));
    testrun(NULL == partition_get(&p, NULL, 1, forget));
    testrun(NULL == partition_get(&p, "", 1, forget));
    testrun(NULL == partition_get(&p, "a", 1, forget));

    testrun(NULL == partition_get_or_create(NULL, "a", 1, forget, 2));
    testrun(NULL == partition_get_or_create(&p, NULL, 1, forget, 2));
    testrun(NULL == partition_get_or_create(&p, "", 1, forget, 2));
    testrun(0 == partition_count(&p));

    // entries are kept in the order of their use
    ThrottleEntry *a = partition_get_or_create(&p, "a", 1, forget, 2);
    testrun(a);
    testrun(0 == strcmp(a->key, "a"));
    testrun(1 == a->last_seen_usec);
    testrun(0 == a->failures);
    testrun(p.head == a);
    testrun(p.tail == a);

    ThrottleEntry *b = partition_get_or_create(&p, "b", 2, forget, 2);
    ThrottleEntry *c = partition_get_or_create(&p, "c", 3, forget, 2);
    testrun(b && c);
    testrun(3 == partition_count(&p));
    testrun(p.head == a);
    testrun(a->next == b);
    testrun(b->prev == a);
    testrun(b->next == c);
    testrun(c->prev == b);
    testrun(p.tail == c);
    testrun(NULL == a->prev);
    testrun(NULL == c->next);

    // the same key: the same entry
    testrun(a == partition_get_or_create(&p, "a", 4, forget, 2));
    testrun(a == partition_get(&p, "a", 4, forget));
    testrun(3 == partition_count(&p));

    // a failure: the entry is the one used last
    partition_record_failure(&p, "a", &cfg, 5);
    testrun(1 == a->failures);
    testrun(5 == a->last_seen_usec);
    testrun(0 == a->not_before_usec - 5);
    testrun(p.head == b);
    testrun(NULL == b->prev);
    testrun(p.tail == a);
    testrun(c->next == a);
    testrun(a->prev == c);
    testrun(NULL == a->next);

    // one out of the middle
    partition_record_failure(&p, "c", &cfg, 6);
    testrun(p.head == b);
    testrun(b->next == a);
    testrun(a->prev == b);
    testrun(a->next == c);
    testrun(p.tail == c);

    // nothing recorded without key
    partition_record_failure(NULL, "a", &cfg, 7);
    partition_record_failure(&p, NULL, &cfg, 7);
    partition_record_failure(&p, "", &cfg, 7);
    testrun(1 == a->failures);
    testrun(3 == partition_count(&p));

    // the backoff starts with the free failures used up
    partition_record_failure(&p, "a", &cfg, 8);
    testrun(2 == a->failures);
    testrun(18 == a->not_before_usec);
    partition_record_failure(&p, "a", &cfg, 9);
    testrun(3 == a->failures);
    testrun(29 == a->not_before_usec);

    // no overflow of the counter or of the time
    a->failures = UINT32_MAX;
    a->last_seen_usec = UINT64_MAX - 6;
    partition_record_failure(&p, "a", &cfg, UINT64_MAX - 5);
    testrun(UINT32_MAX == a->failures);
    testrun(UINT64_MAX == a->not_before_usec);
    a->failures = 3;
    a->last_seen_usec = 9;
    a->not_before_usec = 29;

    /* Full: the oldest entry which is within its free failures and has
     * nothing pending goes for a new key (b: no failures, c: one) */

    testrun(b == partition_evictable(&p, free_failures));
    testrun(!partition_saturated(&p, 10, forget, free_failures));

    ThrottleEntry *d = partition_get_or_create(&p, "d", 10, forget, 2);
    testrun(d);
    testrun(3 == partition_count(&p));
    testrun(NULL == partition_get(&p, "b", 10, forget));
    testrun(a == partition_get(&p, "a", 10, forget));
    testrun(c == partition_get(&p, "c", 10, forget));
    testrun(p.tail == d);

    // an entry with something pending is not evicted
    c->pending = 1;
    c->pending_since_usec = 10;
    d->pending = 1;
    d->pending_since_usec = 10;
    testrun(NULL == partition_evictable(&p, free_failures));
    testrun(partition_saturated(&p, 11, forget, free_failures));
    testrun(NULL == partition_get_or_create(&p, "e", 11, forget, 2));
    testrun(3 == partition_count(&p));

    d->pending = 0;
    testrun(d == partition_evictable(&p, free_failures));
    testrun(!partition_saturated(&p, 11, forget, free_failures));

    /* The fewest failures go first, the oldest of them: c and d both one
     * failure - the older one; the newer one none - the newer one */
    c->pending = 0;
    testrun(1 == c->failures);
    ThrottleEntry *older = NULL;
    for (ThrottleEntry *x = p.head; x && !older; x = x->next)
        if ((x == c) || (x == d))
            older = x;
    ThrottleEntry *newer = (older == c) ? d : c;
    testrun(older);
    older->failures = 1;
    newer->failures = 1;
    testrun(older == partition_evictable(&p, free_failures));
    newer->failures = 0;
    testrun(newer == partition_evictable(&p, free_failures));
    c->failures = 1;
    d->failures = 0;
    c->pending = 1;
    c->pending_since_usec = 10;
    testrun(d == partition_evictable(&p, free_failures));
    d->failures = 1;
    testrun(partition_evictable(&p, free_failures)->failures == 1);
    c->pending = 1;
    c->pending_since_usec = 10;
    c->failures = 1;
    d->failures = 0;

    /* entry_pending / entry_is_forgotten */

    testrun(0 == entry_pending(NULL, 1));
    testrun(1 == entry_pending(c, 10));
    testrun(1 == entry_pending(c, 5));
    testrun(1 == entry_pending(c, 10 + PENDING_TIMEOUT_USEC));
    testrun(1 == c->pending);
    testrun(0 == entry_pending(c, 11 + PENDING_TIMEOUT_USEC));
    testrun(0 == c->pending);

    testrun(!entry_is_forgotten(NULL, 5000, forget));
    testrun(!entry_is_forgotten(c, 5000, 0));
    testrun(!entry_is_forgotten(c, 6 + forget, forget));
    testrun(entry_is_forgotten(c, 7 + forget, forget));
    testrun(!entry_is_forgotten(c, 1, forget));

    // not while something is pending - unless that is too long ago
    c->pending = 1;
    c->pending_since_usec = 5000;
    testrun(!entry_is_forgotten(c, 5000, forget));
    testrun(!entry_is_forgotten(c, 4000, forget));
    testrun(!entry_is_forgotten(c, 5000 + PENDING_TIMEOUT_USEC, forget));
    testrun(entry_is_forgotten(c, 5001 + PENDING_TIMEOUT_USEC, forget));
    c->pending = 0;

    /* cleanup: whatever was not seen for forget_usec */

    partition_cleanup(NULL, 5000, forget);
    partition_cleanup(&none, 5000, forget);
    partition_cleanup(&p, 5000, 0);
    testrun(3 == partition_count(&p));

    // c was seen at 6, a at 9, d at 10
    partition_cleanup(&p, 7 + forget, forget);
    testrun(2 == partition_count(&p));
    testrun(NULL == ov_dict_get(p.map, "c"));
    testrun(p.head == a);
    testrun(p.tail == d);
    testrun(a->next == d);
    testrun(d->prev == a);

    // forgotten once asked for
    testrun(NULL == partition_get(&p, "a", 10 + forget, forget));
    testrun(1 == partition_count(&p));
    testrun(p.head == d);
    testrun(p.tail == d);
    testrun(NULL == d->prev);
    testrun(NULL == d->next);

    /* partition_end */

    d->pending = 2;
    partition_end(&p, NULL);
    partition_end(&p, "");
    partition_end(&p, "unknown");
    testrun(2 == d->pending);
    partition_end(&p, "d");
    testrun(1 == d->pending);
    testrun(1 == partition_count(&p));

    // nothing pending and no failure: the entry is gone
    partition_end(&p, "d");
    testrun(0 == partition_count(&p));
    testrun(NULL == p.head);
    testrun(NULL == p.tail);

    // an entry with failures stays
    partition_record_failure(&p, "e", &cfg, 20);
    ThrottleEntry *e = partition_get(&p, "e", 20, forget);
    testrun(e);
    e->pending = 1;
    partition_end(&p, "e");
    testrun(0 == e->pending);
    testrun(1 == partition_count(&p));
    partition_end(&p, "e");
    testrun(0 == e->pending);
    testrun(1 == partition_count(&p));

    // removal
    partition_remove(NULL, e);
    partition_remove(&p, NULL);
    testrun(1 == partition_count(&p));
    partition_remove(&p, e);
    testrun(0 == partition_count(&p));
    testrun(NULL == p.head);
    testrun(NULL == p.tail);

    lru_unlink(NULL, NULL);
    lru_append(NULL, NULL);
    lru_append(&p, NULL);
    testrun(NULL == p.head);

    /* What may be in work at once */

    ThrottleEntry pe = {.failures = 0};
    testrun(5 == pending_allowed(&pe, 5, 1));
    testrun(20 == pending_allowed(&pe, 5, 4));
    pe.failures = 3;
    testrun(2 == pending_allowed(&pe, 5, 1));
    testrun(8 == pending_allowed(&pe, 5, 4));
    pe.failures = 5;
    testrun(1 == pending_allowed(&pe, 5, 1));
    testrun(4 == pending_allowed(&pe, 5, 4));
    pe.failures = 500;
    testrun(4 == pending_allowed(&pe, 5, 4));
    pe.failures = 0;
    testrun(UINT32_MAX == pending_allowed(&pe, UINT32_MAX, 4));
    testrun(0 == pending_allowed(&pe, 5, 0));

    partition_clear(&p);
    testrun(NULL == p.map);
    testrun(NULL == p.head);
    partition_clear(NULL);

    testrun(NULL == entry_free(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_sockets_and_users(void) {

    ov_auth_throttle_config cfg = {
        .free_failures = 2,
        .first_delay_usec = 1000,
        .max_delay_usec = 8000,
        .forget_usec = 1000000,
        .max_entries_per_bucket = 8,
    };

    ov_auth_throttle *t = ov_auth_throttle_create(cfg);
    testrun(t);

    uint64_t now = 5000000;

    /* A connection without known peer or user is throttled by its
     * socket */

    ov_auth_throttle_record_failure_at(t, 7, NULL, NULL, now);
    testrun(!ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now));
    ov_auth_throttle_record_failure_at(t, 7, NULL, NULL, now);
    testrun(ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now));
    testrun(ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now + 999));
    testrun(!ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now + 1000));

    // another socket, or no socket, is not
    testrun(!ov_auth_throttle_is_blocked_at(t, 8, NULL, NULL, now));
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, NULL, NULL, now));
    testrun(0 == ov_auth_throttle_user_count(t));
    testrun(1 == ov_dict_count(t->sockets));

    // doubled with each further failure
    ov_auth_throttle_record_failure_at(t, 7, NULL, NULL, now);
    testrun(ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now + 1999));
    testrun(!ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now + 2000));

    // a success which does not reset anything
    ov_auth_throttle_record_success_at(t, 7, NULL, NULL, false, now);
    testrun(ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now));
    testrun(1 == ov_dict_count(t->sockets));

    ov_auth_throttle_record_success_at(t, 7, NULL, NULL, true, now);
    testrun(!ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now));
    testrun(0 == ov_dict_count(t->sockets));

    // nothing of a closed connection is left for the next one
    ov_auth_throttle_record_failure_at(t, 7, NULL, NULL, now);
    ov_auth_throttle_record_failure_at(t, 7, NULL, NULL, now);
    testrun(ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now));
    ov_auth_throttle_connection_closed(t, -1);
    ov_auth_throttle_connection_closed(NULL, 7);
    ov_auth_throttle_connection_closed(t, 8);
    testrun(ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now));
    ov_auth_throttle_connection_closed(t, 7);
    testrun(!ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now));
    testrun(0 == ov_dict_count(t->sockets));

    // no overflow of the time of the block
    ov_auth_throttle_record_failure_at(t, 9, NULL, NULL, UINT64_MAX - 5);
    ov_auth_throttle_record_failure_at(t, 9, NULL, NULL, UINT64_MAX - 5);
    testrun(ov_auth_throttle_is_blocked_at(t, 9, NULL, NULL, UINT64_MAX - 1));
    ov_auth_throttle_connection_closed(t, 9);

    /* Users */

    testrun(!ov_auth_throttle_has_user(t, NULL));
    testrun(!ov_auth_throttle_has_user(t, ""));
    testrun(!ov_auth_throttle_has_user(t, "   "));
    testrun(!ov_auth_throttle_has_user(t, "alice"));
    testrun(0 == ov_auth_throttle_user_last_seen(t, NULL));
    testrun(0 == ov_auth_throttle_user_last_seen(t, ""));
    testrun(0 == ov_auth_throttle_user_last_seen(t, "   "));
    testrun(0 == ov_auth_throttle_user_last_seen(t, "alice"));

    // a user which is only spaces is no user
    ov_auth_throttle_record_failure_at(t, -1, NULL, "   ", now);
    testrun(0 == ov_auth_throttle_user_count(t));

    ov_auth_throttle_record_failure_at(t, -1, NULL, "alice", now);
    testrun(1 == ov_auth_throttle_user_count(t));
    testrun(ov_auth_throttle_has_user(t, "alice"));
    testrun(ov_auth_throttle_has_user(t, " ALICE "));
    testrun(!ov_auth_throttle_has_user(t, "bob"));
    testrun(now == ov_auth_throttle_user_last_seen(t, "alice"));
    testrun(now == ov_auth_throttle_user_last_seen(t, "Alice\t"));

    ov_auth_throttle_record_failure_at(t, -1, NULL, "alice", now + 10);
    testrun(now + 10 == ov_auth_throttle_user_last_seen(t, "alice"));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now + 10));
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, NULL, "bob", now + 10));

    // a success of somebody else resets nothing of alice
    ov_auth_throttle_record_success_at(t, -1, NULL, "bob", true, now + 10);
    ov_auth_throttle_record_success_at(t, -1, NULL, NULL, true, now + 10);
    ov_auth_throttle_record_success_at(t, -1, NULL, "alice", false, now + 10);
    ov_auth_throttle_record_success_at(NULL, -1, NULL, "alice", true, now + 10);
    testrun(ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now + 10));

    /* A success while other checks of the name are in work: the failures
     * are reset, the entry stays for the checks */

    ThrottleEntry *ue = ov_dict_get(t->users.map, "alice");
    testrun(ue);
    testrun(2 == ue->failures);
    ue->pending = 1;
    ue->pending_since_usec = now + 10;

    ov_auth_throttle_record_success_at(t, -1, NULL, "alice", true, now + 10);
    testrun(ov_auth_throttle_has_user(t, "alice"));
    testrun(ue == ov_dict_get(t->users.map, "alice"));
    testrun(0 == ue->failures);
    testrun(0 == ue->not_before_usec);
    testrun(1 == ue->pending);
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now + 10));

    // the check ends: nothing is left of alice
    ov_auth_throttle_end(t, NULL, "alice");
    testrun(!ov_auth_throttle_has_user(t, "alice"));
    testrun(0 == ov_auth_throttle_user_count(t));
    ov_auth_throttle_end(NULL, NULL, "alice");
    ov_auth_throttle_end(t, NULL, NULL);

    // nothing pending: a success removes the entry
    ov_auth_throttle_record_failure_at(t, -1, NULL, "alice", now);
    testrun(1 == ov_auth_throttle_user_count(t));
    ov_auth_throttle_record_success_at(t, -1, NULL, " Alice", true, now);
    testrun(0 == ov_auth_throttle_user_count(t));

    /* The failures of an IP are not reset by a success of some user */

    ov_auth_throttle_record_failure_at(t, -1, "10.0.0.1", "alice", now);
    ov_auth_throttle_record_failure_at(t, -1, "10.0.0.1", "alice", now);
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "10.0.0.1", NULL, now));
    ov_auth_throttle_record_success_at(t, -1, "10.0.0.1", "alice", true, now);
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "10.0.0.1", NULL, now));
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now));

    // the same host, written as IPv4 mapped address
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "::ffff:10.0.0.1", NULL,
                                           now));
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "::ffff:10.0.9.1", NULL,
                                            now));

    // forgotten after forget_usec
    ov_auth_throttle_cleanup_at(NULL, now);
    ov_auth_throttle_cleanup_at(t, now + cfg.forget_usec);
    testrun(1 == partition_count(&t->ips));
    testrun(1 == partition_count(&t->nets));
    ov_auth_throttle_cleanup_at(t, now + cfg.forget_usec + 1);
    testrun(0 == partition_count(&t->ips));
    testrun(0 == partition_count(&t->nets));

    // an IPv6 host is its /64, its network the /48
    ov_auth_throttle_record_failure_at(t, -1, "2001:db8:1:2::1", NULL, now);
    ov_auth_throttle_record_failure_at(t, -1, "2001:db8:1:2::2", NULL, now);
    testrun(1 == partition_count(&t->ips));
    testrun(1 == partition_count(&t->nets));
    testrun(ov_dict_get(t->ips.map, "2001:db8:1:2::/64"));
    testrun(ov_dict_get(t->nets.map, "2001:db8:1::/48"));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "2001:db8:1:2:3:4:5:6",
                                           NULL, now));
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, "2001:db8:1:3::1", NULL,
                                            now));

    // a peer known by some name only has no network
    ov_auth_throttle_record_failure_at(t, -1, "peer.example", NULL, now);
    ov_auth_throttle_record_failure_at(t, -1, "peer.example", NULL, now);
    testrun(2 == partition_count(&t->ips));
    testrun(1 == partition_count(&t->nets));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, "peer.example", NULL, now));

    t = ov_auth_throttle_free(t);

    /* A max of failures per connection: the connection is done with it,
     * whatever the time */

    cfg.connection_failures_max = 2;
    t = ov_auth_throttle_create(cfg);
    testrun(t);

    ov_auth_throttle_record_failure_at(t, 7, NULL, NULL, now);
    testrun(!ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now));
    ov_auth_throttle_record_failure_at(t, 7, NULL, NULL, now);
    testrun(ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL, now));
    testrun(ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL,
                                           now + 100 * cfg.max_delay_usec));
    testrun(!ov_auth_throttle_begin_at(t, 7, NULL, NULL, now));
    testrun(ov_auth_throttle_begin_at(t, 8, NULL, NULL, now));
    // lazily expired after forget_usec (reused FD)
    testrun(!ov_auth_throttle_is_blocked_at(t, 7, NULL, NULL,
                                            now + cfg.forget_usec + 1));

    t = ov_auth_throttle_free(t);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_begin_and_end(void) {

    ov_auth_throttle_config cfg = {
        .free_failures = 2,
        .first_delay_usec = 1000,
        .max_delay_usec = 8000,
        .forget_usec = 1000000,
        .max_entries_per_bucket = 32,
    };

    ov_auth_throttle *t = ov_auth_throttle_create(cfg);
    testrun(t);

    uint64_t now = 5000000;

    // nothing to count the check for
    testrun(ov_auth_throttle_begin_at(t, -1, NULL, NULL, now));
    testrun(0 == partition_count(&t->users));
    testrun(0 == partition_count(&t->ips));

    // as many checks of a user at once as failures are free
    testrun(ov_auth_throttle_begin_at(t, -1, NULL, "alice", now));
    testrun(ov_auth_throttle_begin_at(t, -1, NULL, "Alice", now));
    testrun(!ov_auth_throttle_begin_at(t, -1, NULL, "alice", now));
    testrun(1 == partition_count(&t->users));

    ThrottleEntry *ue = ov_dict_get(t->users.map, "alice");
    testrun(ue);
    testrun(2 == ue->pending);
    testrun(now == ue->pending_since_usec);

    // one ends, one may begin
    ov_auth_throttle_end(t, NULL, " alice ");
    testrun(1 == ue->pending);
    testrun(ov_auth_throttle_begin_at(t, -1, NULL, "alice", now + 1));
    testrun(2 == ue->pending);
    testrun(now + 1 == ue->pending_since_usec);

    // checks which never end are forgotten after a while
    testrun(!ov_auth_throttle_begin_at(t, -1, NULL, "alice",
                                       now + 1 + PENDING_TIMEOUT_USEC));
    testrun(ov_auth_throttle_begin_at(t, -1, NULL, "alice",
                                      now + 2 + PENDING_TIMEOUT_USEC));

    // the entry was dropped and created again: the old pointer is gone
    ue = ov_dict_get(t->users.map, "alice");
    testrun(ue);
    testrun(1 == ue->pending);
    ov_auth_throttle_end(t, NULL, "alice");
    testrun(0 == partition_count(&t->users));

    /* A check refused for the IP is not counted for the user (and the
     * other way round): an entry created for nothing is removed. */

    for (uint32_t i = 0; i < cfg.free_failures * PENDING_IP_FACTOR; i++) {

        char user[20] = {0};
        snprintf(user, sizeof(user), "user%u", i);
        testrun(ov_auth_throttle_begin_at(t, -1, "10.0.0.1", user, now));
    }

    testrun(cfg.free_failures * PENDING_IP_FACTOR ==
            partition_count(&t->users));
    testrun(1 == partition_count(&t->ips));

    testrun(!ov_auth_throttle_begin_at(t, -1, "10.0.0.1", "another", now));
    testrun(!ov_auth_throttle_has_user(t, "another"));
    testrun(cfg.free_failures * PENDING_IP_FACTOR ==
            partition_count(&t->users));

    // from another address that user may be checked
    testrun(ov_auth_throttle_begin_at(t, -1, "10.0.0.2", "another", now));
    testrun(ov_auth_throttle_has_user(t, "another"));
    testrun(2 == partition_count(&t->ips));

    // a user with all checks in work, from a new address: no entry of it
    testrun(ov_auth_throttle_begin_at(t, -1, "10.0.0.2", "another", now));
    testrun(!ov_auth_throttle_begin_at(t, -1, "10.0.0.3", "another", now));
    testrun(2 == partition_count(&t->ips));
    testrun(NULL == ov_dict_get(t->ips.map, "10.0.0.3"));

    // all of them end: nothing is left
    for (uint32_t i = 0; i < cfg.free_failures * PENDING_IP_FACTOR; i++) {

        char user[20] = {0};
        snprintf(user, sizeof(user), "user%u", i);
        ov_auth_throttle_end(t, "10.0.0.1", user);
    }

    ov_auth_throttle_end(t, "10.0.0.2", "another");
    ov_auth_throttle_end(t, "::ffff:10.0.0.2", "another");

    testrun(0 == partition_count(&t->users));
    testrun(0 == partition_count(&t->ips));

    // an end without begin does no harm
    ov_auth_throttle_end(t, "10.0.0.2", "another");
    testrun(0 == partition_count(&t->users));

    /* With failures: one check at once only, and none while blocked */

    ov_auth_throttle_record_failure_at(t, -1, NULL, "alice", now);
    testrun(ov_auth_throttle_begin_at(t, -1, NULL, "alice", now));
    testrun(!ov_auth_throttle_begin_at(t, -1, NULL, "alice", now));
    ov_auth_throttle_end(t, NULL, "alice");
    testrun(ov_auth_throttle_has_user(t, "alice"));

    ov_auth_throttle_record_failure_at(t, -1, NULL, "alice", now);
    testrun(!ov_auth_throttle_begin_at(t, -1, NULL, "alice", now));
    testrun(!ov_auth_throttle_begin_at(t, -1, NULL, "alice", now + 999));
    testrun(ov_auth_throttle_begin_at(t, -1, NULL, "alice", now + 1000));
    testrun(!ov_auth_throttle_begin_at(t, -1, NULL, "alice", now + 1000));

    t = ov_auth_throttle_free(t);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_peer_ip_and_secrets(void) {

    char out[OV_HOST_NAME_MAX] = {0};

    testrun(!ov_auth_peer_ip(-1, out));
    testrun(!ov_auth_peer_ip(0, NULL));
    testrun(0 == out[0]);

    // a connection at localhost
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    testrun(-1 < listener);

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    socklen_t len = sizeof(addr);

    testrun(0 == bind(listener, (struct sockaddr *)&addr, len));
    testrun(0 == listen(listener, 1));
    testrun(0 == getsockname(listener, (struct sockaddr *)&addr, &len));

    int client = socket(AF_INET, SOCK_STREAM, 0);
    testrun(-1 < client);
    testrun(0 == connect(client, (struct sockaddr *)&addr, len));

    int accepted = accept(listener, NULL, NULL);
    testrun(-1 < accepted);

    testrun(ov_auth_peer_ip(accepted, out));
    testrun(0 == strcmp(out, "127.0.0.1"));

    memset(out, 0, sizeof(out));
    testrun(ov_auth_peer_ip(client, out));
    testrun(0 == strcmp(out, "127.0.0.1"));

    close(accepted);
    close(client);
    close(listener);

    /* ov_auth_cleanse_request_secrets: password and session are gone, within
     * the message itself */

    ov_auth_cleanse_request_secrets(NULL);

    const char *in = "{\"event\":\"login\",\"parameter\":{\"user\":\"name\","
                     "\"password\":\"hidden\",\"session\":\"secret_tok\"}}";

    ov_value *msg =
        ov_value_json_parse(in, strlen(in), ov_value_config_default(), NULL);
    testrun(msg);

    ov_auth_cleanse_request_secrets(msg);
    testrun(NULL == ov_value_pointer_get(msg, "/parameter/password"));
    testrun(NULL == ov_value_pointer_get(msg, "/parameter/session"));
    testrun(0 == strcmp("name", ov_value_get_string(ov_value_pointer_get(
                                    msg, "/parameter/user"))));
    testrun(0 == strcmp("login", ov_value_get_string(
                                     ov_value_object_get(msg, "event"))));

    // twice does no harm
    ov_auth_cleanse_request_secrets(msg);
    testrun(1 == ov_value_object_count(
                     ov_value_object_get(msg, "parameter")));
    msg = ov_value_free(msg);

    // parameter which are no object are left alone
    in = "{\"event\":\"login\",\"parameter\":\"password\",\"password\":\"x\"}";
    msg = ov_value_json_parse(in, strlen(in), ov_value_config_default(), NULL);
    testrun(msg);
    ov_auth_cleanse_request_secrets(msg);
    testrun(0 == strcmp("password", ov_value_get_string(ov_value_object_get(
                                        msg, "parameter"))));
    testrun(0 == strcmp("x", ov_value_get_string(
                                 ov_value_object_get(msg, "password"))));

    ov_value *copy = ov_auth_sanitize_request(msg);
    testrun(copy);
    testrun(copy != msg);
    testrun(3 == ov_value_object_count(copy));
    copy = ov_value_free(copy);
    msg = ov_value_free(msg);

    testrun(NULL == ov_auth_sanitize_request(NULL));

    return testrun_log_success();
}

/* What a broker login asks: whether the peer itself
 * failed, and the network of an IP */
static int test_peer_failed_and_network(void) {

    ov_auth_throttle *t =
        ov_auth_throttle_create(ov_auth_throttle_config_default());
    testrun(t);

    uint64_t now = 1000ULL * 1000 * 1000;

    testrun(!ov_auth_throttle_peer_failed_at(NULL, 1, "192.0.2.1", now));
    // cannot be told without an IP
    testrun(ov_auth_throttle_peer_failed_at(t, 1, NULL, now));
    testrun(!ov_auth_throttle_peer_failed_at(t, 1, "192.0.2.1", now));

    // a neighbour fails: not the peer
    ov_auth_throttle_record_failure_at(t, -1, "192.0.2.2", NULL, now);
    testrun(!ov_auth_throttle_peer_failed_at(t, 1, "192.0.2.1", now));
    testrun(ov_auth_throttle_peer_failed_at(t, -1, "192.0.2.2", now));

    // its connection, or its /64
    ov_auth_throttle_record_failure_at(t, 1, NULL, NULL, now);
    testrun(ov_auth_throttle_peer_failed_at(t, 1, "192.0.2.1", now));
    testrun(!ov_auth_throttle_peer_failed_at(t, 2, "192.0.2.1", now));

    ov_auth_throttle_record_failure_at(t, -1, "2001:db8:1:2::1", NULL, now);
    testrun(ov_auth_throttle_peer_failed_at(t, -1, "2001:db8:1:2::99", now));
    testrun(!ov_auth_throttle_peer_failed_at(t, -1, "2001:db8:1:3::1", now));

    // forgotten
    uint64_t later = now + OV_AUTH_THROTTLE_DEFAULT_FORGET_USEC + 1;
    testrun(!ov_auth_throttle_peer_failed_at(t, -1, "192.0.2.2", later));

    t = ov_auth_throttle_free(t);

    char net[OV_AUTH_THROTTLE_NETWORK_MAX] = {0};
    testrun(!ov_auth_throttle_network(NULL, net));
    testrun(!ov_auth_throttle_network("host.example", net));
    testrun(!ov_auth_throttle_network("192.0.2.1", NULL));
    testrun(ov_auth_throttle_network("192.0.2.77", net));
    testrun(0 == strcmp("192.0.2.0/24", net));
    testrun(ov_auth_throttle_network("::ffff:192.0.2.77", net));
    testrun(0 == strcmp("192.0.2.0/24", net));
    testrun(ov_auth_throttle_network("2001:db8:1:2::1", net));
    testrun(0 == strcmp("2001:db8:1::/48", net));
    // the longest
    testrun(ov_auth_throttle_network(
        "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff", net));
    testrun(0 == strcmp("ffff:ffff:ffff::/48", net));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The throttle of a login: 3 failures free, 1 s to 30 s */
static ov_auth_throttle_config reserve_config(void) {

    return (ov_auth_throttle_config){
        .free_failures = 3,
        .first_delay_usec = 1000000ULL,
        .max_delay_usec = 30 * 1000000ULL,
        .forget_usec = 900 * 1000000ULL,
        .max_entries_per_bucket = 4096,
    };
}

/* One check from ip: begun and, if so, ended with the wrong password */
static bool guess(ov_auth_throttle *t, const char *ip, const char *user,
                  uint64_t now) {

    if (!ov_auth_throttle_begin_at(t, -1, ip, user, now))
        return false;

    ov_auth_throttle_end(t, ip, user);
    ov_auth_throttle_record_failure_at(t, -1, ip, user, now);
    return true;
}

static int test_reserved_check(void) {

    ov_auth_throttle *t = ov_auth_throttle_create(reserve_config());
    testrun(t);

    const char *attacker = "203.0.113.9";
    const char *victim = "198.51.100.1";
    uint64_t now = 1000000000ULL;

    for (size_t i = 0; i < 10; ++i)
        ov_auth_throttle_record_failure_at(t, -1, attacker, "alice", now);

    /* Anybody can keep a name in backoff: a peer without failures logs in
     * nevertheless */
    testrun(ov_auth_throttle_is_blocked_at(t, 7, victim, "alice", now));

    // not the one which failed. Its network has a reserved check of its own
    testrun(!ov_auth_throttle_begin_at(t, -1, attacker, "alice", now));
    testrun(ov_auth_throttle_begin_at(t, -1, "203.0.113.10", "alice", now));
    ov_auth_throttle_end(t, "203.0.113.10", "alice");
    testrun(!ov_auth_throttle_begin_at(t, -1, "203.0.113.11", "alice", now));

    // nor one which cannot be told, or whose connection failed
    testrun(!ov_auth_throttle_begin_at(t, -1, NULL, "alice", now));
    testrun(!ov_auth_throttle_begin_at(t, -1, "host.example", "alice", now));
    ov_auth_throttle_record_failure_at(t, 8, NULL, NULL, now);
    testrun(!ov_auth_throttle_begin_at(t, 8, victim, "alice", now));

    testrun(ov_auth_throttle_begin_at(t, 7, victim, "alice", now));

    // one within max_delay_usec, over all peers
    testrun(!ov_auth_throttle_begin_at(t, -1, victim, "alice", now));
    testrun(!ov_auth_throttle_begin_at(t, -1, "192.0.2.1", "alice", now));

    /* The login of alice does not give the free failures of the name back
     * to the attacker: it may be complete (second factor) after the
     * backoff the check was begun in */
    ov_auth_throttle_end(t, victim, "alice");
    ov_auth_throttle_record_success_at(t, 7, victim, "alice", true, now);
    testrun(ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now));

    now += 31 * 1000000ULL;
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now));
    ov_auth_throttle_record_success_at(t, 7, victim, "alice", true, now);
    testrun(guess(t, attacker, "alice", now));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now));
    testrun(ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice",
                                           now + 29 * 1000000ULL));

    // the next interval
    testrun(ov_auth_throttle_begin_at(t, 7, victim, "alice", now));
    ov_auth_throttle_end(t, victim, "alice");

    /* All checks of the name are in work: the same */
    now += 31 * 1000000ULL;
    testrun(!ov_auth_throttle_is_blocked_at(t, -1, NULL, "alice", now));
    testrun(ov_auth_throttle_begin_at(t, -1, "192.0.2.1", "alice", now));
    testrun(ov_auth_throttle_begin_at(t, 7, victim, "alice", now));
    testrun(!ov_auth_throttle_begin_at(t, -1, "192.0.3.1", "alice", now));
    ov_auth_throttle_end(t, victim, "alice");
    ov_auth_throttle_end(t, "192.0.2.1", "alice");

    // forgotten once nobody guesses any more
    testrun(guess(t, "192.0.4.1", "alice", now));
    ov_auth_throttle_cleanup_at(t, now + 901 * 1000000ULL);
    testrun(!ov_auth_throttle_has_user(t, "alice"));

    t = ov_auth_throttle_free(t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* One host guesses the password of alice whenever the throttle lets it,
 * alice logs in from elsewhere at times: she is let in, each time */
static bool login_while_name_is_attacked(const char *alice) {

    ov_auth_throttle *t = ov_auth_throttle_create(reserve_config());

    const uint64_t step = 100 * 1000ULL;
    uint64_t now = 1000000000ULL;
    bool ok = (NULL != t);

    for (size_t i = 0; ok && (i < 36000); ++i, now += step) {

        guess(t, "203.0.113.9", "alice", now);

        if ((i < 600) || (0 != (i % 350)))
            continue;

        ok = ov_auth_throttle_begin_at(t, -1, alice, "alice", now);
        ov_auth_throttle_end(t, alice, "alice");
        ov_auth_throttle_record_success_at(t, -1, alice, "alice", true, now);
    }

    t = ov_auth_throttle_free(t);
    return ok;
}

static int test_login_while_name_is_attacked(void) {

    // of another network, and of the one of the attacker
    testrun(login_while_name_is_attacked("198.51.100.1"));
    testrun(login_while_name_is_attacked("203.0.113.1"));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Each guess from a network of its own: the bound of the guesses at one
 * name is the documented one, whatever the number of networks */
static int test_distributed_guesses_bounded(void) {

    ov_auth_throttle_config cfg = reserve_config();
    ov_auth_throttle *t = ov_auth_throttle_create(cfg);
    testrun(t);

    const uint64_t step = 100 * 1000ULL;
    const size_t hours = 6;
    uint64_t now = 1000000000ULL;
    uint32_t net = 0;
    size_t guesses = 0;

    for (size_t i = 0; i < hours * 36000; ++i, now += step) {

        for (size_t k = 0; k < 4; ++k) {

            char ip[32] = {0};
            snprintf(ip, sizeof(ip), "%u.%u.%u.1", 11 + (net >> 16),
                     (net >> 8) & 0xff, net & 0xff);

            // (a network refused did not fail: used for the next guess)
            if (guess(t, ip, "alice", now)) {
                guesses++;
                net++;
            }
        }
    }

    size_t intervals = hours * 3600 * 1000000ULL / cfg.max_delay_usec;

    // two per interval, the free failures and 1, 2, 4, 8 and 16 s once
    testrun(guesses <= 2 * intervals + cfg.free_failures + 6);
    // (no less than the backoff alone)
    testrun(guesses > intervals);

    t = ov_auth_throttle_free(t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_sockets_cap_and_cleanup(void) {

    ov_auth_throttle_config cfg = {
        .free_failures = 2,
        .first_delay_usec = 1000000ULL,
        .max_delay_usec = 8000000ULL,
        .forget_usec = 60 * 1000000ULL,
        .max_entries_per_bucket = 4,
    };

    ov_auth_throttle *t = ov_auth_throttle_create(cfg);
    testrun(t);

    uint64_t now = 100000000ULL;

    /* Socket table must stay bounded at max_entries_per_bucket even without
     * connection_closed calls */
    for (int s = 1; s <= 50; ++s) {
        ov_auth_throttle_record_failure_at(t, s, NULL, NULL, now + (uint64_t)s);
        testrun((int64_t)cfg.max_entries_per_bucket >=
                ov_dict_count(t->sockets));
    }
    testrun(4 == ov_dict_count(t->sockets));

    /* Active (recent) sockets survive cleanup, while stale sockets (> forget_usec)
     * are purged cleanly (and expired FD 50 resets its failure count lazily) */
    uint64_t recent = now + cfg.forget_usec + 100;
    ov_auth_throttle_record_failure_at(t, 50, NULL, NULL, recent);
    ov_auth_throttle_record_failure_at(t, 50, NULL, NULL, recent);
    ov_auth_throttle_cleanup_at(t, recent + 10);
    testrun(1 == ov_dict_count(t->sockets));
    testrun(ov_auth_throttle_is_blocked_at(t, 50, NULL, NULL, recent + 10));

    ov_auth_throttle_cleanup_at(t, recent + cfg.forget_usec + 1);
    testrun(0 == ov_dict_count(t->sockets));
    testrun(NULL == t->sockets_head);
    testrun(NULL == t->sockets_tail);

    /* Lazy expiry on socket lookups: reused FD expires cleanly after
     * forget_usec without needing explicit cleanup */
    uint64_t t0 = recent + cfg.forget_usec + 1000000ULL;
    ov_auth_throttle_record_failure_at(t, 77, NULL, NULL, t0);
    ov_auth_throttle_record_failure_at(t, 77, NULL, NULL, t0);
    testrun(ov_auth_throttle_is_blocked_at(t, 77, NULL, NULL, t0));
    testrun(ov_auth_throttle_peer_failed_at(t, 77, "192.0.2.1", t0));
    uint64_t t_exp = t0 + cfg.forget_usec + 1;
    testrun(!ov_auth_throttle_is_blocked_at(t, 77, NULL, NULL, t_exp));
    testrun(0 == ov_dict_count(t->sockets));

    /* Fail-closed when sockets table is full of throttled/capped entries:
     * existing throttled sockets are NOT evicted and unknown sockets fail closed */
    uint64_t t1 = t_exp + 10000000ULL;
    for (int s = 100; s < 104; ++s) {
        ov_auth_throttle_record_failure_at(t, s, NULL, NULL, t1);
        ov_auth_throttle_record_failure_at(t, s, NULL, NULL, t1);
    }
    testrun(4 == ov_dict_count(t->sockets));
    testrun(!sockets_evict_one(t));
    testrun(4 == ov_dict_count(t->sockets));
    /* New socket fails closed when table is saturated */
    testrun(ov_auth_throttle_is_blocked_at(t, 200, NULL, NULL, t1));
    testrun(ov_auth_throttle_peer_failed_at(t, 200, "198.51.100.1", t1));
    /* Recording failure on new socket must not evict existing throttled ones */
    ov_auth_throttle_record_failure_at(t, 200, NULL, NULL, t1);
    testrun(4 == ov_dict_count(t->sockets));
    testrun(ov_auth_throttle_is_blocked_at(t, 100, NULL, NULL, t1));

    /* Rate-limited sockets_cleanup_full: within CLEANUP_INTERVAL_USEC,
     * table remains full; after forget_usec and CLEANUP_INTERVAL_USEC it clears */
    uint64_t t2 = t1 + cfg.forget_usec + 1;
    testrun(!ov_auth_throttle_is_blocked_at(t, 200, NULL, NULL, t2));
    testrun(0 == ov_dict_count(t->sockets));

    t = ov_auth_throttle_free(t);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int all_tests(void) {

    testrun_init();
    testrun_test(test_delay_curve);
    testrun_test(test_partitioned_buckets_and_eviction);
    testrun_test(test_connection_cap_and_reset_flags);
    testrun_test(test_user_variants);
    testrun_test(test_full_tables_networks);
    testrun_test(test_network_neighbours);
    testrun_test(test_pending_checks);
    testrun_test(test_pending_network_backoff);
    testrun_test(test_sanitize_request);
    testrun_test(test_keys);
    testrun_test(test_user_key_unicode);
    testrun_test(test_config_defaults);
    testrun_test(test_partition);
    testrun_test(test_partition_cleanup_full);
    testrun_test(test_sockets_and_users);
    testrun_test(test_begin_and_end);
    testrun_test(test_peer_ip_and_secrets);
    testrun_test(test_peer_failed_and_network);
    testrun_test(test_reserved_check);
    testrun_test(test_login_while_name_is_attacked);
    testrun_test(test_distributed_guesses_bounded);
    testrun_test(test_sockets_cap_and_cleanup);
    return testrun_counter;
}

testrun_run(all_tests);

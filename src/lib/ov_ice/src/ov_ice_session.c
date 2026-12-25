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
        @file           ov_ice_session.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "ov_ice_internal.h"
#include "ov_ice_session_internal.h"

#include <ov_base/ov_random.h>
#include <ov_sdp/ov_sdp_attribute.h>
#include <ov_base/ov_time.h>

/*----------------------------------------------------------------------------*/

/* Streams of a session. Each one gathers sockets and runs checks, and their
 * number is the number of media descriptions of an SDP, which may be the SDP
 * of a peer. */
#define OV_ICE_SESSION_STREAMS_MAX 32

/*----------------------------------------------------------------------------*/

static void start_checks(ov_ice_session *session);

/*----------------------------------------------------------------------------*/

bool ov_ice_session_i_change_tie_breaker(ov_ice_session *session, uint64_t min,
                               uint64_t max) {

    if (!session || (min >= max))
        goto error;

    uint64_t next_val = session->tiebreaker;

    for (int i = 0; (i < 16) && (next_val == session->tiebreaker); i++) {
        next_val = ov_random_range(min, max);
    }

    if (next_val == session->tiebreaker)
        next_val = (session->tiebreaker < max) ? (session->tiebreaker + 1) : min;

    session->tiebreaker = next_val;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool timeout_session(uint32_t id, void *s) {

    UNUSED(id);

    ov_ice_session *session = ov_ice_session_cast(s);
    if (!session)
        return false;

    session->timer.session_timeout = OV_TIMER_INVALID;

    OV_ASSERT(session->ice);

    ov_ice_drop_session(session->ice, session->uuid);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool drop_session(uint32_t id, void *s) {

    UNUSED(id);

    ov_ice_session *session = ov_ice_session_cast(s);
    if (!session)
        return false;

    session->timer.drop = OV_TIMER_INVALID;

    OV_ASSERT(session->ice);

    ov_ice_drop_session(session->ice, session->uuid);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_drop_later(ov_ice_session *session) {

    /* Drop the session out of the loop, when nothing of what runs now
     * works on it any longer. A timer of its own: session_timeout was
     * used, which is unset when the session completes, and the session,
     * marked to be dropped, was never dropped at all. (Its session_timeout
     * is kept: a drop which cannot be set leaves it to the timeout.) */

    if (!session)
        return false;

    ov_event_loop *loop = ov_ice_get_event_loop(session->ice);
    if (!loop)
        return false;

    if (session->drop_pending)
        return true;

    session->timer.drop = loop->timer.set(loop, 1000, session, drop_session);

    if (OV_TIMER_INVALID == session->timer.drop)
        return false;

    session->drop_pending = true;
    return true;
}

/*----------------------------------------------------------------------------*/

/* With an empty one no check is ever sent: the session was kept until its
 * timeout, instead of refused */
static bool credentials_are_valid(const char *user, const char *pass) {

    return (OV_ICE_STUN_USER_MIN <= strlen(user)) &&
           (OV_ICE_STUN_PASS_MIN <= strlen(pass));
}

/*----------------------------------------------------------------------------*/

static bool copy_string(char *dest, size_t size, const char *source) {

    /* All of the string, terminated - or nothing */

    if (!dest || !source)
        return false;

    size_t len = strlen(source);
    if (len >= size)
        return false;

    memset(dest, 0, size);
    memcpy(dest, source, len + 1);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool is_end_of_candidates(const char *key) {

    /* The attribute of SDP is a=end-of-candidates (RFC 8840 8.2). The name
     * of the event of the signaling was the only one known here, so it is
     * still taken: whoever sent it, meant it. */

    return (0 == strcmp(key, OV_ICE_STRING_SDP_END_OF_CANDIDATES)) ||
           (0 == strcmp(key, OV_ICE_STRING_END_OF_CANDIDATES));
}

/*----------------------------------------------------------------------------*/

static bool parse_ssrc_cname(const char *value, uint32_t *ssrc) {

    /* a=ssrc:<ssrc> cname:<name> */

    const char *space = strchr(value, ' ');
    if (!space)
        return false;

    uint32_t number = 0;

    if (!ov_convert_string_to_uint32(value, ((size_t)(space - value)), &number))
        return false;

    const char *name = space + 1;
    const char *colon = strchr(name, ':');

    if (!colon || ((size_t)(colon - name) != strlen(OV_ICE_STRING_CNAME)) ||
        (0 != strncmp(name, OV_ICE_STRING_CNAME, (size_t)(colon - name))))
        return true;

    *ssrc = number;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool start_trickling(uint32_t timer_id, void *data) {

    ov_ice_session *session = ov_ice_session_cast(data);
    if (!session)
        goto error;
    UNUSED(timer_id);
    session->timer.trickling = OV_TIMER_INVALID;
    session->trickling_started = true;

    ov_ice_stream *stream = session->streams;
    while (stream) {

        ov_ice_stream_trickle_candidates(stream);
        stream = ov_node_next(stream);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_i_has_gathering(const ov_ice_stream *stream,
                                    ov_ice_candidate_gathering gathering) {

    if (!stream)
        return false;

    for (ov_ice_candidate *c = stream->candidates.local; c; c = ov_node_next(c)) {

        if (gathering == c->gathering)
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool nominate_timer_set(ov_ice_session *session);

static bool start_nominate(uint32_t timer_id, void *data) {

    /* Runs again until no candidate waits for its server: candidates are
     * trickled as soon as they are gathered, and the nomination does not
     * wait for them. The end of the candidates of a stream is told once all
     * of its servers answered or failed. */

    ov_ice_session *session = ov_ice_session_cast(data);
    if (!session)
        goto error;
    UNUSED(timer_id);
    session->timer.nominate_timeout = OV_TIMER_INVALID;

    bool first = !session->nominate_started;
    bool gathering = false;

    session->nominate_started = true;

    ov_ice_stream *stream = session->streams;
    while (stream) {

        if (ov_ice_session_i_has_gathering(stream, OV_ICE_GATHERING)) {

            gathering = true;
            stream->local.gathered = true;

        } else if (first || ov_ice_session_i_has_gathering(
                                stream, OV_ICE_GATHERING_FAILED)) {

            ov_ice_stream_gathering_stop(stream);
        }

        stream = ov_node_next(stream);
    }

    if (gathering && (OV_ICE_RUNNING == session->state) &&
        !nominate_timer_set(session))
        ov_ice_i_timer_lost(session->ice);

    ov_ice_session_update(session);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool nominate_timer_set(ov_ice_session *session) {

    const ov_ice_config *config = ov_ice_config_of(session->ice);

    session->timer.nominate_timeout = ov_event_loop_timer_set(
        config->loop, config->limits.stun.connectivity_pace_usecs * 10, session,
        start_nominate);

    return (OV_TIMER_INVALID != session->timer.nominate_timeout);
}

/*----------------------------------------------------------------------------*/

static bool trickling_timer_set(ov_ice_session *session) {

    const ov_ice_config *config = ov_ice_config_of(session->ice);

    session->timer.trickling = ov_event_loop_timer_set(
        config->loop, config->limits.stun.connectivity_pace_usecs, session,
        start_trickling);

    return (OV_TIMER_INVALID != session->timer.trickling);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_i_timers_ensure(ov_ice_session *session) {

    if (!session || session->drop_pending || (OV_ICE_FAILED == session->state))
        return true;

    bool ok = true;
    bool gathering = false;

    for (ov_ice_stream *stream = session->streams; stream;
         stream = ov_node_next(stream)) {

        if (ov_ice_session_i_has_gathering(stream, OV_ICE_GATHERING))
            gathering = true;

        for (ov_ice_pair *pair = stream->pairs; pair; pair = ov_node_next(pair))
            if (!ov_ice_pair_i_timers_ensure(pair))
                ok = false;
    }

    // (a session which is completed has unset them)
    if (OV_ICE_RUNNING != session->state)
        return ok;

    if (!session->trickling_started &&
        (OV_TIMER_INVALID == session->timer.trickling) &&
        !trickling_timer_set(session))
        ok = false;

    if ((!session->nominate_started || gathering) &&
        (OV_TIMER_INVALID == session->timer.nominate_timeout) &&
        !nominate_timer_set(session))
        ok = false;

    return ok;
}

/*----------------------------------------------------------------------------*/

static ov_ice_session *create_session(ov_ice *ice) {

    ov_ice_session *session = NULL;

    if (!ice)
        goto error;

    session = calloc(1, sizeof(ov_ice_session));
    if (!session)
        goto error;

    session->node.type = OV_ICE_SESSION_MAGIC_BYTES;
    ov_id_fill_with_uuid(session->uuid);

    session->ice = ice;
    session->state = OV_ICE_RUNNING;
    session->controlling = true;

    ov_ice_session_i_change_tie_breaker(session, UINT32_MAX, UINT64_MAX);

    srtp_err_status_t r = srtp_create(&session->srtp.session, NULL);

    switch (r) {

    case srtp_err_status_ok:
        break;

    default:
        ov_log_error("ICE session %s srtp failed %i", session->uuid, r);
        session->srtp.session = NULL;
        goto error;
    }

    const ov_ice_config *config = ov_ice_config_of(ice);

    session->timer.session_timeout = ov_event_loop_timer_set(
        config->loop, config->limits.stun.session_timeout_usecs, session,
        timeout_session);

    // without it a session which does not complete stays forever
    if (OV_TIMER_INVALID == session->timer.session_timeout)
        goto error;

    // without them no candidate is trickled, and no pair nominated
    const bool trickling = trickling_timer_set(session);
    const bool nominate = nominate_timer_set(session);

    if (!trickling || !nominate)
        ov_ice_i_timer_lost(ice);

    return session;

error:
    ov_ice_session_free(session);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* true if value is memory of the session, or the buffer of the SSRC of the
 * caller */
static bool sdp_value_is_of_session(const char *value,
                                    const ov_ice_session *session,
                                    const char *ssrc) {

    if (!value)
        return false;

    if (value == ssrc)
        return true;

    for (const ov_ice_stream *stream = session->streams; stream;
         stream = ov_node_next((void *)stream)) {

        if ((value == stream->uuid) || (value == stream->local.pass))
            return true;

        for (const ov_ice_candidate *c = stream->candidates.local; c;
             c = ov_node_next((void *)c))
            if (value == c->addr)
                return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Until it is persisted the SDP refers to memory of the session and of the
 * stack of the caller (ov_sdp_session_persist). A session which fails is
 * freed: nothing of it is left in the SDP. (A persist which failed left
 * the SDP as it was, with those references.) */
static void sdp_forget_session(ov_sdp_session *sdp,
                               const ov_ice_session *session,
                               const char *ssrc) {

    if (!sdp || !session)
        return;

    if (sdp->name == session->uuid)
        sdp->name = "-";

    for (ov_sdp_description *d = sdp->description; d; d = ov_node_next(d)) {

        ov_sdp_list *attr = d->attributes;

        while (attr) {

            ov_sdp_list *next = ov_node_next(attr);

            if (sdp_value_is_of_session(attr->value, session, ssrc) &&
                ov_node_unplug((void **)&d->attributes, attr))
                ov_sdp_list_free(attr);

            attr = next;
        }

        if (d->connection &&
            sdp_value_is_of_session(d->connection->address, session, ssrc))
            d->connection->address = "0.0.0.0";
    }
}

/*----------------------------------------------------------------------------*/

ov_ice_session *ov_ice_session_create_offer(ov_ice *ice, ov_sdp_session *sdp) {

    char ssrc[OV_UDP_PAYLOAD_OCTETS] = {0};

    ov_ice_session *session = NULL;

    if (!ice || !sdp)
        goto error;

    if (ov_node_count(sdp->description) > OV_ICE_SESSION_STREAMS_MAX) {
        ov_log_error("SDP with more than %i media descriptions refused",
                     OV_ICE_SESSION_STREAMS_MAX);
        goto error;
    }

    session = create_session(ice);
    if (!session)
        goto error;

    uint32_t count = (uint32_t)ov_node_count(sdp->description);

    sdp->name = session->uuid;
    sdp->origin.name = "-";
    sdp->origin.id = ov_time_get_current_time_usecs();
    sdp->origin.version = ov_time_get_current_time_usecs();

    sdp->origin.connection.nettype = "IN";
    sdp->origin.connection.addrtype = "IP4";
    sdp->origin.connection.address = "0.0.0.0";

    if (!ov_sdp_attribute_add(&sdp->attributes, OV_ICE_STRING_OPTIONS,
                              OV_ICE_STRING_TRICKLE))
        goto error;

    if (!ov_sdp_session_persist(sdp))
        goto error;

    ov_ice_stream *stream = NULL;
    ov_sdp_description *description = NULL;

    for (size_t i = 0; i < count; i++) {

        stream = ov_ice_stream_create(session, (int)i);
        if (!stream)
            goto error;

        description = ov_node_get(sdp->description, i + 1);
        if (!description)
            goto error;

        /*
         *      Set stream parameter
         */

        if (!ov_sdp_attribute_add(&description->attributes, OV_ICE_STRING_USER,
                                  stream->uuid))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_ICE_STRING_PASS,
                                  stream->local.pass))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_KEY_SETUP,
                                  OV_ICE_STRING_ACTIVE_PASSIVE))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_KEY_RTCP_MUX,
                                  NULL))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_KEY_FINGERPRINT,
                                  ov_ice_get_fingerprint(stream->session->ice)))
            goto error;

        /*
         *      Add SSRC and CNAME
         *
         *      We use RFC 7022 long term cname,
         *      but set the session uuid instead of
         *      a persistant uuid.
         */

        if (!memset(ssrc, 0, OV_UDP_PAYLOAD_OCTETS))
            goto error;

        int ssrc_len = snprintf(ssrc, OV_UDP_PAYLOAD_OCTETS, "%" PRIu32 " cname:%s",
                                stream->local.ssrc, stream->uuid);
        if ((ssrc_len < 0) || ((size_t)ssrc_len >= OV_UDP_PAYLOAD_OCTETS))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_KEY_SSRC, ssrc))
            goto error;

        /* One c= of ours: one given before is replaced, not lost */

        description->connection =
            ov_sdp_connection_free(description->connection);
        description->connection = ov_sdp_connection_create();
        if (!description->connection)
            goto error;

        ov_sdp_connection connection =
            ov_ice_stream_get_connection(stream, description);

        description->connection->nettype = connection.nettype;
        description->connection->addrtype = connection.addrtype;
        description->connection->address = connection.address;

        /* A stream without a candidate so far (none gathered yet, or no
         * interface): the address of trickle ICE without candidates (RFC
         * 8840 4.2). Without address the SDP is not written, nor persisted. */
        if (!description->connection->address) {
            description->connection->nettype = "IN";
            description->connection->addrtype = "IP4";
            description->connection->address = "0.0.0.0";
            description->media.port = 9;
        }

        if (!ov_sdp_session_persist(sdp))
            goto error;
    }

    return session;

error:
    sdp_forget_session(sdp, session, ssrc);
    ov_ice_session_free(session);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void stream_set_remote_ssrc(ov_ice_stream *stream, uint32_t ssrc);

ov_ice_session *ov_ice_session_create_answer(ov_ice *ice, ov_sdp_session *sdp) {

    char ssrc[128] = {0};

    ov_ice_session *session = NULL;

    if (!ice || !sdp)
        goto error;

    if (ov_node_count(sdp->description) > OV_ICE_SESSION_STREAMS_MAX) {
        ov_log_error("SDP with more than %i media descriptions refused",
                     OV_ICE_SESSION_STREAMS_MAX);
        goto error;
    }

    session = create_session(ice);
    if (!session)
        goto error;

    /* Whoever sent the offer is the controlling agent (RFC 8445 6.1.1) */

    session->controlling = false;

    uint32_t count = (uint32_t)ov_node_count(sdp->description);

    sdp->name = session->uuid;
    sdp->origin.name = "-";
    sdp->origin.id = ov_time_get_current_time_usecs();
    sdp->origin.version = ov_time_get_current_time_usecs();

    sdp->origin.connection.nettype = "IN";
    sdp->origin.connection.addrtype = "IP4";
    sdp->origin.connection.address = "0.0.0.0";

    ov_ice_stream *stream = NULL;
    ov_sdp_description *description = NULL;

    for (size_t i = 0; i < count; i++) {

        /* Everything is of this media description: nothing is left of the
         * one before. The values of the session are read again in each
         * pass: they point into the buffer of the SDP, which the persist
         * at the end of a pass frees (read once before the loop, the
         * second stream read freed memory). */

        const char *fingerprint_session =
            ov_sdp_attribute_get(sdp->attributes, OV_KEY_FINGERPRINT);

        const char *user_session =
            ov_sdp_attribute_get(sdp->attributes, OV_ICE_STRING_USER);
        const char *pass_session =
            ov_sdp_attribute_get(sdp->attributes, OV_ICE_STRING_PASS);

        const char *fingerprint = NULL;
        const char *user = NULL;
        const char *pass = NULL;
        const char *setup_answer = NULL;
        uint32_t remote_ssrc = 0;
        bool end_of_candidates = false;

        stream = ov_ice_stream_create(session, (int)i);
        if (!stream)
            goto error;

        description = ov_node_get(sdp->description, i + 1);
        if (!description)
            goto error;

        fingerprint =
            ov_sdp_attribute_get(description->attributes, OV_KEY_FINGERPRINT);

        if (!fingerprint)
            fingerprint = fingerprint_session;

        if (!ov_sdp_attribute_is_set(description->attributes, OV_KEY_RTCP_MUX))
            goto error;

        user =
            ov_sdp_attribute_get(description->attributes, OV_ICE_STRING_USER);
        pass =
            ov_sdp_attribute_get(description->attributes, OV_ICE_STRING_PASS);

        if (!user && !pass) {
            user = user_session;
            pass = pass_session;
        }

        if (!fingerprint || !user || !pass || !credentials_are_valid(user, pass))
            goto error;

        if (!copy_string(stream->remote.user, sizeof(stream->remote.user),
                         user) ||
            !copy_string(stream->remote.pass, sizeof(stream->remote.pass),
                         pass) ||
            !copy_string(stream->remote.fingerprint,
                         sizeof(stream->remote.fingerprint), fingerprint))
            goto error;

        /* Without a=setup the offerer is active (RFC 4145 4.1), as the
         * ICE proxy takes it */
        const char *setup =
            ov_sdp_attribute_get(description->attributes, OV_KEY_SETUP);
        if (!setup)
            setup = OV_ICE_STRING_ACTIVE;

        /* The answer is a=setup:active or a=setup:passive (RFC 4145 4.1) */

        if (0 == ov_string_compare(setup, OV_ICE_STRING_ACTIVE_PASSIVE)) {

            setup_answer = OV_ICE_STRING_ACTIVE;
            ov_ice_stream_set_active(stream, fingerprint);

        } else if (0 == ov_string_compare(setup, OV_ICE_STRING_ACTIVE)) {

            setup_answer = OV_ICE_STRING_PASSIVE;
            ov_ice_stream_set_passive(stream);

        } else if (0 == ov_string_compare(setup, OV_ICE_STRING_PASSIVE)) {

            setup_answer = OV_ICE_STRING_ACTIVE;
            ov_ice_stream_set_active(stream, fingerprint);

        } else {

            goto error;
        }

        for (ov_sdp_list *attr = description->attributes; attr;
             attr = ov_node_next(attr)) {

            if (!attr->key)
                continue;

            if ((0 == remote_ssrc) && (0 == strcmp(attr->key, OV_KEY_SSRC))) {

                if (!attr->value ||
                    !parse_ssrc_cname(attr->value, &remote_ssrc))
                    goto error;

                continue;
            }

            if (is_end_of_candidates(attr->key))
                end_of_candidates = true;
        }

        // (not one which is in use within the session)
        stream_set_remote_ssrc(stream, remote_ssrc);

        const char *out = NULL;

        ov_sdp_list *attribute = description->attributes;
        while (ov_sdp_attributes_iterate(&attribute, OV_KEY_CANDIDATE, &out)) {

            if (!out)
                continue;

            ov_ice_candidate *c =
                ov_ice_candidate_from_string(out, strlen(out));
            if (!c)
                continue;

            ov_ice_stream_candidate(stream, c);
            c = ov_ice_candidate_free(c);
        }

        if (end_of_candidates)
            stream->remote.gathered = true;

        ov_sdp_attribute_del(&description->attributes, OV_ICE_STRING_USER);
        ov_sdp_attribute_del(&description->attributes, OV_ICE_STRING_PASS);
        ov_sdp_attribute_del(&description->attributes, OV_KEY_FINGERPRINT);
        ov_sdp_attribute_del(&description->attributes, OV_KEY_SSRC);
        ov_sdp_attribute_del(&description->attributes, OV_KEY_CANDIDATE);
        ov_sdp_attribute_del(&description->attributes, OV_KEY_SETUP);
        ov_sdp_attribute_del(&description->attributes, OV_KEY_RTCP_MUX);
        ov_sdp_attribute_del(&description->attributes,
                             OV_ICE_STRING_SDP_END_OF_CANDIDATES);
        ov_sdp_attribute_del(&description->attributes,
                             OV_ICE_STRING_END_OF_CANDIDATES);

        /*
         *      Set stream parameter
         */

        if (!ov_sdp_attribute_add(&description->attributes, OV_ICE_STRING_USER,
                                  stream->uuid))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_ICE_STRING_PASS,
                                  stream->local.pass))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_KEY_SETUP,
                                  setup_answer))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_KEY_RTCP_MUX,
                                  NULL))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_KEY_FINGERPRINT,
                                  ov_ice_get_fingerprint(stream->session->ice)))
            goto error;

        /*
         *      Add SSRC and CNAME
         *
         *      We use RFC 7022 long term cname,
         *      but set the session uuid instead of
         *      a persistant uuid.
         */

        memset(ssrc, 0, sizeof(ssrc));

        int ssrc_len = snprintf(ssrc, sizeof(ssrc), "%" PRIu32 " cname:%s",
                                stream->local.ssrc, stream->uuid);
        if ((ssrc_len < 0) || ((size_t)ssrc_len >= sizeof(ssrc)))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_KEY_SSRC, ssrc))
            goto error;

        /* One c= of ours, none of the offerer: a copy of the struct over the
         * first of two or more cleared its link, the others were lost. */

        description->connection =
            ov_sdp_connection_free(description->connection);
        description->connection = ov_sdp_connection_create();
        if (!description->connection)
            goto error;

        ov_sdp_connection connection =
            ov_ice_stream_get_connection(stream, description);

        description->connection->nettype = connection.nettype;
        description->connection->addrtype = connection.addrtype;
        description->connection->address = connection.address;

        /* A stream without a candidate so far (none gathered yet, or no
         * interface): the address of trickle ICE without candidates (RFC
         * 8840 4.2). Without address the SDP is not written, nor persisted. */
        if (!description->connection->address) {
            description->connection->nettype = "IN";
            description->connection->addrtype = "IP4";
            description->connection->address = "0.0.0.0";
            description->media.port = 9;
        }

        if (!ov_sdp_session_persist(sdp))
            goto error;
    }

    /* The values of the offerer at session level are not ours: kept in the
     * answer, they apply at the peer to every media description without its
     * own (RFC 8839 5.4, RFC 8122 5). Each media description has ours. Only
     * nodes go, the strings stay in the buffer of the SDP. */

    ov_sdp_attribute_del(&sdp->attributes, OV_KEY_FINGERPRINT);
    ov_sdp_attribute_del(&sdp->attributes, OV_ICE_STRING_USER);
    ov_sdp_attribute_del(&sdp->attributes, OV_ICE_STRING_PASS);

    /* Without media description no pass persisted the SDP: its name was
     * the uuid of the session, which the SDP would outlive. */
    if ((0 == count) && !ov_sdp_session_persist(sdp))
        goto error;

    /* The offer had the credentials and the candidates of the peer: our
     * checks start now (RFC 8445 6.1.4). They were sent as answers to the
     * checks of the peer only, a peer which waited for ours never got any. */
    ov_ice_session_i_checks_schedule(session);

    return session;

error:
    sdp_forget_session(sdp, session, ssrc);
    ov_ice_session_free(session);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice_session *ov_ice_session_cast(const void *data) {

    if (!data)
        goto error;

    ov_node *node = (ov_node *)data;

    if (node->type == OV_ICE_SESSION_MAGIC_BYTES)
        return (ov_ice_session *)data;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

void *ov_ice_session_free(void *self) {

    ov_ice_session *session = ov_ice_session_cast(self);
    if (!session)
        return self;

    ov_event_loop *loop = ov_ice_get_event_loop(session->ice);

    // nothing sets a timer for the session from here on
    session->drop_pending = true;

    if (OV_TIMER_INVALID != session->timer.session_timeout) {

        ov_event_loop_timer_unset(loop, session->timer.session_timeout, NULL);

        session->timer.session_timeout = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != session->timer.nominate_timeout) {

        ov_event_loop_timer_unset(loop, session->timer.nominate_timeout, NULL);

        session->timer.nominate_timeout = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != session->timer.trickling) {

        ov_event_loop_timer_unset(loop, session->timer.trickling, NULL);

        session->timer.trickling = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != session->timer.connectivity) {

        ov_event_loop_timer_unset(loop, session->timer.connectivity, NULL);

        session->timer.connectivity = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != session->timer.cleanup) {

        ov_event_loop_timer_unset(loop, session->timer.cleanup, NULL);

        session->timer.cleanup = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != session->timer.drop) {

        ov_event_loop_timer_unset(loop, session->timer.drop, NULL);

        session->timer.drop = OV_TIMER_INVALID;
    }

    if (session->srtp.session) {

        if (srtp_err_status_ok != srtp_dealloc(session->srtp.session))
            ov_log_error("ICE %s failed to deallocate SRTP session",
                         session->uuid);

        session->srtp.session = NULL;
    }

    ov_ice_session_drop_callback(session->ice, session->uuid);

    ov_ice_stream *stream = ov_node_pop((void **)&session->streams);

    while (stream) {

        stream = ov_ice_stream_free(stream);
        stream = ov_node_pop((void **)&session->streams);
    }

    session = ov_data_pointer_free(session);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool sdp_verify_input(ov_ice_session *session,
                             const ov_sdp_session *sdp) {

    if (!session || !sdp)
        goto error;

    if (ov_node_count(sdp->description) != ov_node_count(session->streams))
        goto error;

    bool sendonly = false;
    bool recvonly = false;
    bool sendrecv = false;

    ov_sdp_description *desc = sdp->description;

    while (desc) {

        sendonly = false;
        recvonly = false;
        sendrecv = false;

        if (!desc->media.protocol ||
            ((0 != strcmp(desc->media.protocol, OV_KEY_PROTOCOL_SAVPF)) &&
             (0 != strcmp(desc->media.protocol, OV_KEY_PROTOCOL_SAVP)))) {
            goto error;
        }

        if (ov_sdp_attribute_is_set(desc->attributes, OV_KEY_RECV_ONLY))
            recvonly = true;

        if (ov_sdp_attribute_is_set(desc->attributes, OV_KEY_SEND_ONLY))
            sendonly = true;

        if (ov_sdp_attribute_is_set(desc->attributes, OV_KEY_SEND_RECV))
            sendrecv = true;

        if (sendrecv)
            if (recvonly || sendonly)
                goto error;

        if (recvonly && sendonly)
            goto error;

        desc = ov_node_next(desc);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_ice_trickle(const ov_sdp_list *attributes, bool *trickle) {

    if (!trickle)
        return false;
    *trickle = false;

    if (!attributes)
        return true;

    const char *ptr = ov_sdp_attribute_get(attributes, OV_ICE_STRING_OPTIONS);
    if (!ptr)
        return true;

    // others, e.g. "ice2", change nothing here
    *trickle = ov_ice_string_has_option(ptr, OV_ICE_STRING_TRICKLE);
    return true;
}

/*----------------------------------------------------------------------------*/

/* true if the SSRC is one of the session already: the one a stream sends
 * with, or the one of the peer of another stream (announced, or seen) */
static bool ssrc_is_of_session(const ov_ice_stream *stream, uint32_t ssrc) {

    if (!stream->session)
        return (ssrc == stream->local.ssrc);

    for (const ov_ice_stream *other = stream->session->streams; other;
         other = ov_node_next((void *)other)) {

        if (ssrc == other->local.ssrc)
            return true;

        if (other == stream)
            continue;

        if ((0 != other->remote.ssrc) && (ssrc == other->remote.ssrc))
            return true;

        if (other->remote.ssrc_is_seen && (ssrc == other->remote.ssrc_seen))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static void stream_set_remote_ssrc(ov_ice_stream *stream, uint32_t ssrc) {

    /* An answer is processed again while media runs, if the signaling
     * repeats or updates it. With the SSRC it had before nothing changes:
     * the SSRC a peer without one was seen with was forgotten here, but
     * its keys stayed within libsrtp - they were added again for its next
     * packet, with a new replay window. */

    /* An SSRC which is in use within the session is not the one of this
     * stream: libsrtp has one set of keys for an SSRC, so none are added
     * for it here. Noted as the SSRC of the stream nevertheless, the next
     * answer removed "its" keys - the ones of the other stream, or the
     * ones this side sends with. The stream is one without an SSRC
     * announced then (packets with an SSRC in use are not taken for it,
     * see io_external_rtp). */

    if ((0 != ssrc) && ssrc_is_of_session(stream, ssrc)) {

        ov_log_warning("ICE %s|%i SSRC %" PRIu32 " of the answer is in use "
                       "within the session - ignored",
                       stream->session ? stream->session->uuid : "",
                       stream->index, ssrc);
        ssrc = 0;
    }

    if (ssrc == stream->remote.ssrc)
        return;

    srtp_t srtp = stream->session ? stream->session->srtp.session : NULL;
    bool has_keys = (NULL != srtp) && (OV_ICE_COMPLETED == stream->srtp);

    /* The SSRC the peer was seen with is announced now: its keys within
     * libsrtp are the keys of the stream already. They are kept as they
     * are - added again, they lost the rollover counter and the replay
     * window, and no packet of the peer was decrypted after the first
     * wrap of its sequence number. */

    if (has_keys && (0 != ssrc) && stream->remote.ssrc_is_seen &&
        (ssrc == stream->remote.ssrc_seen)) {

        stream->remote.ssrc = ssrc;
        stream->remote.ssrc_seen = 0;
        stream->remote.ssrc_is_seen = false;
        ov_ice_srtp_probe_free(&stream->remote.ssrc_probe);

        stream->local.policy.ssrc.type = ssrc_specific;
        stream->local.policy.ssrc.value = ssrc;
        stream->local.policy.next = NULL;
        return;
    }

    /* Another SSRC: the keys of the stream are no longer the keys of the
     * old one (announced, or seen), but of the one announced now. Without
     * one they are added for the first SSRC authenticated, see
     * io_external_rtp. */

    if (has_keys) {

        if (0 != stream->remote.ssrc)
            srtp_remove_stream(srtp, htonl(stream->remote.ssrc));

        if (stream->remote.ssrc_is_seen)
            srtp_remove_stream(srtp, htonl(stream->remote.ssrc_seen));
    }

    stream->remote.ssrc = ssrc;
    stream->remote.ssrc_seen = 0;
    stream->remote.ssrc_is_seen = false;
    ov_ice_srtp_probe_free(&stream->remote.ssrc_probe);

    if (!has_keys)
        return;

    if (0 == ssrc) {
        stream->local.policy.ssrc.type = ssrc_any_inbound;
        stream->local.policy.ssrc.value = 0;
        return;
    }

    stream->local.policy.ssrc.type = ssrc_specific;
    stream->local.policy.ssrc.value = ssrc;
    stream->local.policy.next = NULL;

    // not in use within the session, see above
    if (srtp_err_status_ok != srtp_add_stream(srtp, &stream->local.policy))
        ov_log_error("ICE %s|%i no SRTP keys for the SSRC of the answer",
                     stream->session->uuid, stream->index);
}

/*----------------------------------------------------------------------------*/

/* What an answer says for one stream, checked: pointers into the SDP */
typedef struct {

    const char *user;
    const char *pass;
    const char *fingerprint;

    // the role of this side
    bool active;

    // 0: not announced
    uint32_t ssrc;

    bool end_of_candidates;

} answer_stream;

/*----------------------------------------------------------------------------*/

/* Reads and checks the media description of an answer for a stream.
 * Nothing of the stream is changed. */
static bool answer_stream_read(const ov_sdp_session *sdp,
                               const ov_sdp_description *desc,
                               const ov_ice_stream *stream,
                               bool trickle_session, answer_stream *out) {

    const char *user = NULL;
    const char *pass = NULL;
    const char *setup = NULL;
    const char *fingerprint = NULL;
    const char *end_of_candidates = NULL;

    uint32_t ssrc = 0;

    // of this media description: the one before does not count for it
    bool trickle_stream = false;

    ov_sdp_list *attr = NULL;
    ov_sdp_list *next = desc->attributes;

    while (next) {

        attr = next;
        next = ov_node_next(next);

        if (!attr->key)
            continue;

        if (!user && (0 == strcmp(attr->key, OV_ICE_STRING_USER))) {
            user = attr->value;
            continue;
        }

        if (!pass && (0 == strcmp(attr->key, OV_ICE_STRING_PASS))) {
            pass = attr->value;
            continue;
        }

        if (!setup && (0 == strcmp(attr->key, OV_KEY_SETUP))) {
            setup = attr->value;
            continue;
        }

        if (!fingerprint && (0 == strcmp(attr->key, OV_KEY_FINGERPRINT))) {
            fingerprint = attr->value;
            continue;
        }

        if (!trickle_stream &&
            (0 == strcmp(attr->key, OV_ICE_STRING_OPTIONS))) {

            if (NULL == attr->value)
                return false;

            // others, e.g. "ice2", change nothing here (as in the session)
            trickle_stream =
                ov_ice_string_has_option(attr->value, OV_ICE_STRING_TRICKLE);
            continue;
        }

        if ((0 == ssrc) && (0 == strcmp(attr->key, OV_KEY_SSRC))) {

            if (!attr->value || !parse_ssrc_cname(attr->value, &ssrc))
                return false;

            continue;
        }

        if (!end_of_candidates && is_end_of_candidates(attr->key)) {
            end_of_candidates = attr->key;
            continue;
        }
    }

    if (!fingerprint)
        fingerprint = ov_sdp_attribute_get(sdp->attributes, OV_KEY_FINGERPRINT);

    if (!setup || !fingerprint)
        return false;

    /* The answerer decides: actpass is no answer (RFC 5763 5), the role of
     * DTLS was open on both sides */
    if (0 == ov_string_compare(setup, OV_ICE_STRING_PASSIVE)) {

        out->active = true;

    } else if (0 == ov_string_compare(setup, OV_ICE_STRING_ACTIVE)) {

        out->active = false;

    } else {

        return false;
    }

    if (!trickle_session && !trickle_stream)
        return false;

    if (!user) {

        if (pass)
            return false;

        user = ov_sdp_attribute_get(sdp->attributes, OV_ICE_STRING_USER);
        pass = ov_sdp_attribute_get(sdp->attributes, OV_ICE_STRING_PASS);
    }

    if (!user || !pass || !credentials_are_valid(user, pass))
        return false;

    // what does not fit is not used in parts
    if ((strlen(user) >= sizeof(stream->remote.user)) ||
        (strlen(pass) >= sizeof(stream->remote.pass)) ||
        (strlen(fingerprint) >= sizeof(stream->remote.fingerprint)))
        return false;

    out->user = user;
    out->pass = pass;
    out->fingerprint = fingerprint;
    out->ssrc = ssrc;
    out->end_of_candidates = (NULL != end_of_candidates);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_process_answer_in(ov_ice_session *session,
                                      const ov_sdp_session *sdp) {

    answer_stream *answers = NULL;

    if (!session || !sdp)
        goto error;

    // as many media descriptions as streams
    if (!sdp_verify_input(session, sdp))
        goto error;

    bool trickle_session = false;

    if (!check_ice_trickle(sdp->attributes, &trickle_session))
        goto error;

    /* All of the answer is checked before anything of it is used. An
     * answer which was refused for a later stream, or for a later
     * attribute, was used up to there: role and fingerprint of DTLS, SSRC
     * and keys of SRTP of a session whose media runs were the ones of an
     * answer its user was told to be refused. */

    size_t count = ov_node_count(sdp->description);

    if (count > 0) {

        answers = calloc(count, sizeof(answer_stream));
        if (!answers)
            goto error;
    }

    ov_sdp_description *desc = sdp->description;
    ov_ice_stream *stream = session->streams;

    for (size_t i = 0; i < count; i++) {

        if (!desc || !stream)
            goto error;

        if (!answer_stream_read(sdp, desc, stream, trickle_session,
                                &answers[i]))
            goto error;

        desc = ov_node_next(desc);
        stream = ov_node_next(stream);
    }

    desc = sdp->description;
    stream = session->streams;

    for (size_t i = 0; i < count; i++) {

        const answer_stream *answer = &answers[i];

        if (answer->active) {
            ov_ice_stream_set_active(stream, answer->fingerprint);
        } else {
            ov_ice_stream_set_passive(stream);
        }

        // 0: not announced, whatever SSRC the peer uses is accepted
        stream_set_remote_ssrc(stream, answer->ssrc);

        // checked to fit
        copy_string(stream->remote.user, sizeof(stream->remote.user),
                    answer->user);
        copy_string(stream->remote.pass, sizeof(stream->remote.pass),
                    answer->pass);
        copy_string(stream->remote.fingerprint,
                    sizeof(stream->remote.fingerprint), answer->fingerprint);

        for (ov_ice_pair *pair = stream->pairs; pair;
             pair = ov_node_next(pair))
            ov_ice_pair_fingerprint_known(pair);

        /* add ICE candidates */

        const char *value = NULL;

        // the iterator moves the pointer it is given: not the list itself
        ov_sdp_list *candidates = desc->attributes;

        while (ov_sdp_attributes_iterate(&candidates, OV_ICE_STRING_CANDIDATE,
                                         &value)) {

            if (!value)
                continue;

            ov_ice_candidate *c =
                ov_ice_candidate_from_string(value, strlen(value));
            if (!c)
                continue;

            ov_ice_stream_candidate(stream, c);
            c = ov_ice_candidate_free(c);
        }

        if (answer->end_of_candidates)
            stream->remote.gathered = true;

        ov_ice_stream_order(stream);
        ov_ice_stream_prune(stream);

        desc = ov_node_next(desc);
        stream = ov_node_next(stream);
    }

    free(answers);

    start_checks(session);
    return true;

error:
    free(answers);
    return false;
}

/*----------------------------------------------------------------------------*/

static void start_checks(ov_ice_session *session) {

    /* An agent starts its checks once it has candidates and the
     * credentials of the peer (RFC 8445 6.1.4). Checks had been sent as
     * answer to checks of the peer only: two agents of this kind waited
     * for each other. */

    if (!session || (OV_ICE_RUNNING != session->state))
        return;

    if (OV_TIMER_INVALID != session->timer.connectivity)
        return;

    for (ov_ice_stream *stream = session->streams; stream;
         stream = ov_node_next(stream)) {

        if ((0 == stream->remote.user[0]) || (0 == stream->remote.pass[0]))
            return;
    }

    ov_ice_session_checklists_run(session);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_candidate(ov_ice_session *session, int stream_id,
                              const ov_ice_candidate *candidate) {

    if (!session || !candidate)
        return false;

    ov_ice_stream *stream =
        ov_node_get(session->streams, (uint64_t)stream_id + 1);

    // of another generation of the peer (RFC 8838 11): ignored
    if (stream &&
        !ov_ice_candidate_is_of_ufrag(candidate, stream->remote.user)) {
        ov_log_info("ICE %s|%i candidate of another ufrag ignored",
                    session->uuid, stream_id);
        return true;
    }

    if (!ov_ice_stream_candidate(stream, candidate))
        return false;

    start_checks(session);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_session_end_of_candidates(ov_ice_session *session, int stream_id) {

    if (!session)
        return false;

    return ov_ice_stream_end_of_candidates(
        ov_node_get(session->streams, (uint64_t)stream_id + 1));
}

/*----------------------------------------------------------------------------*/

uint32_t ov_ice_session_get_stream_ssrc(ov_ice_session *session,
                                        int stream_id) {

    if (!session)
        return 0;

    return ov_ice_stream_get_stream_ssrc(
        ov_node_get(session->streams, (uint64_t)stream_id + 1));
}

/*----------------------------------------------------------------------------*/

ssize_t ov_ice_session_stream_send(ov_ice_session *session, int stream_id,
                                   const uint8_t *buffer, size_t size) {

    if (!session)
        return -1;

    return ov_ice_stream_send_stream(
        ov_node_get(session->streams, (uint64_t)stream_id + 1), buffer, size);
}

/*----------------------------------------------------------------------------*/


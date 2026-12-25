/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)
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
#include "ov_ice_proxy_multiplexing_internal.h"

static ov_sdp_connection get_connection(ov_ice_proxy *self,
                                        ov_sdp_description *desc) {

    ov_sdp_connection c = {0};
    if (!self || !desc)
        goto error;

    switch (self->local.sa.ss_family) {

    case AF_INET:
        c.addrtype = "IP4";
        break;

    case AF_INET6:
        c.addrtype = "IP6";
        break;

    default:
        goto error;
    }

    desc->media.port = self->local.port;
    c.nettype = "IN";
    c.address = self->local.host;

    return c;

error:
    return (ov_sdp_connection){0};
}

/*----------------------------------------------------------------------------*/

/* true if value is memory of the session, or the buffer of the SSRC of the
 * caller */
static bool sdp_value_is_of_session(const char *value, const Session *session,
                                    const char *ssrc) {

    if (!value)
        return false;

    if (value == ssrc)
        return true;

    for (const Stream *stream = session->streams; stream;
         stream = ov_node_next((void *)stream)) {

        if ((value == stream->uuid) || (value == stream->local.pass))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Until it is persisted the SDP refers to memory of the session and of the
 * stack of the caller (ov_sdp_session_persist, which leaves the SDP as it
 * was if it fails). A session which fails is dropped: nothing of it is left
 * in the SDP. */
static void sdp_forget_session(ov_sdp_session *sdp, const Session *session,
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
    }
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL const char *ov_ice_proxy_create_session(ov_ice_proxy_generic *generic,
                                        ov_sdp_session *sdp) {

    char ssrc[OV_UDP_PAYLOAD_OCTETS] = {0};
    ov_ice_proxy *self = as_ice_proxy(generic);
    Session *session = NULL;

    if (!self || !sdp)
        goto error;

    uint32_t count = (uint32_t)ov_node_count(sdp->description);

    Stream *stream = NULL;
    session = session_create(self);
    if (!session)
        goto error;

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

    ov_sdp_description *description = NULL;

    if (!ov_sdp_session_persist(sdp))
        goto error;

    for (size_t i = 0; i < count; i++) {

        stream = stream_create(session, (int)i);
        if (!stream)
            goto error;

        description = ov_node_get(sdp->description, i + 1);
        if (!description)
            goto error;

        // the formats of the first description were used for all streams
        ov_sdp_list *formats = description->media.formats;
        if (!formats || (ov_node_count(formats) != 1) || !formats->value)
            goto error;

        const char *fmt = formats->value;
        if (!ov_convert_string_to_uint16(fmt, strlen(fmt), &stream->format) ||
            (stream->format > 127))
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
                                  OV_ICE_STRING_PASSIVE))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_KEY_RTCP_MUX,
                                  NULL))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_KEY_FINGERPRINT,
                                  self->dtls.fingerprint))
            goto error;

        if (description->connection)
            description->connection =
                ov_sdp_connection_free(description->connection);

        description->connection = ov_sdp_connection_create();
        if (!description->connection)
            goto error;

        *description->connection = get_connection(self, description);

        /*
         *      Add SSRC and CNAME
         *
         *      We use RFC 7022 long term cname,
         *      but set the session uuid instead of
         *      a persistant uuid.
         */

        memset(ssrc, 0, OV_UDP_PAYLOAD_OCTETS);

        int n = snprintf(ssrc, OV_UDP_PAYLOAD_OCTETS, "%" PRIu32 " cname:%s",
                         stream->local.ssrc, stream->uuid);
        if ((n <= 0) || (n >= OV_UDP_PAYLOAD_OCTETS))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_KEY_SSRC, ssrc))
            goto error;

        if (!ov_sdp_attribute_add(&description->attributes, OV_KEY_CANDIDATE,
                                  self->candidate.string))
            goto error;

        // was "end_of_candidates", unknown to the peer
        if (!ov_sdp_attribute_add(&description->attributes,
                                  OV_ICE_PROXY_SDP_END_OF_CANDIDATES, NULL))
            goto error;

        if (!ov_sdp_session_persist(sdp))
            goto error;
    }

    return session->uuid;

error:
    /* The session stayed in the sessions until its timeout. The SDP is
     * persisted first, so that nothing in it refers to the session; if
     * that fails, what refers to it is taken out. */

    if (session) {
        if (!ov_sdp_session_persist(sdp))
            sdp_forget_session(sdp, session, ssrc);

        // the id is not returned: no drop is reported for it
        session->unreturned = true;
        ov_dict_del(self->sessions, session->uuid);
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool ov_ice_proxy_session_drop(ov_ice_proxy_generic *generic,
                                      const char *session_id) {

    ov_ice_proxy *self = as_ice_proxy(generic);

    if (!self || !session_id)
        goto error;

    if (!ov_dict_is_set(self->sessions, session_id))
        goto error;

    return ov_dict_del(self->sessions, session_id);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool sdp_verify_input(Session *session, const ov_sdp_session *sdp) {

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

        /* We are passive, the peer MUST be active (RFC 5763 5). A passive
         * peer was accepted, and no side started the handshake. The
         * attribute of the session is the one of each media without one, and
         * without any the peer is active (RFC 4145 4). */

        const char *setup =
            ov_sdp_attribute_get(desc->attributes, OV_KEY_SETUP);
        if (!setup && !ov_sdp_attribute_is_set(desc->attributes, OV_KEY_SETUP))
            setup = ov_sdp_attribute_get(sdp->attributes, OV_KEY_SETUP);
        if (setup && (0 != strcmp(setup, OV_ICE_STRING_ACTIVE)))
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

static bool stream_add_candidate(Stream *stream, const ov_ice_candidate *c) {

    if (!stream || !c)
        goto error;

    if ((0 == c->addr[0]) || (0 == c->port))
        goto error;

    /* This multiplexing proxy handles UDP RTP/RTCP component 1 only. */
    if ((0 != c->component_id) && (1 != c->component_id))
        goto error;

    if ((NETWORK_TRANSPORT_TYPE_ERROR != c->transport) && (UDP != c->transport))
        goto error;

    OV_ASSERT(stream->session);
    OV_ASSERT(stream->session->proxy);

    bool deny_private =
        stream->session->proxy->public.config.config.limits.deny_private_candidates;

    /* Spelled as the source of the packets of the peer, which it is
     * compared with */
    char addr[OV_HOST_NAME_MAX] = {0};
    if (!ov_ice_candidate_address_canonical(c->addr, addr, sizeof(addr)))
        goto error;

    if (!ov_ice_candidate_ip_is_allowed(addr, deny_private))
        goto error;

    /* Candidates of other streams are no longer refused: addresses are
     * registered once authenticated, see register_pair */

    Pair *pair = get_pair_by_candidate(stream, c);
    if (pair)
        return true;

    // NULL with the maximum of pairs reached, was used anyway
    pair = pair_create(stream);
    if (!pair)
        goto error;

    pair->local.type = OV_ICE_HOST;
    pair->remote.socket.port = c->port;
    snprintf(pair->remote.socket.host, OV_HOST_NAME_MAX, "%s", addr);
    pair->remote.priority = c->priority;

    pair_calculate_local_priority(pair);
    pair_calculate_priority(pair);

    ov_log_debug("%s added pair for %s:%i", stream->uuid, addr, c->port);

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* What a media description of the peer gives a stream */
typedef struct {

    const char *user;
    const char *pass;
    const char *fingerprint;
    uint32_t ssrc;
    bool ssrc_known;
    bool end_of_candidates;

} RemoteDescription;

/*----------------------------------------------------------------------------*/

/* Reads and checks the values of the peer of one media description, with
 * the values of the session level as defaults. Changes nothing. */
static bool read_description(const ov_sdp_description *desc,
                             const ov_sdp_session *sdp, bool trickle_session,
                             RemoteDescription *out) {

    const char *fingerprint_stream = NULL;
    const char *cname = NULL;
    const char *ptr = NULL;
    const char *end_of_candidates = NULL;
    bool trickle_stream = false;
    bool ssrc_announced = false;

    if (!desc || !sdp || !out)
        goto error;

    *out = (RemoteDescription){0};

    const char *fingerprint_session =
        ov_sdp_attribute_get(sdp->attributes, OV_KEY_FINGERPRINT);

    const char *user_session =
        ov_sdp_attribute_get(sdp->attributes, OV_ICE_STRING_USER);
    const char *pass_session =
        ov_sdp_attribute_get(sdp->attributes, OV_ICE_STRING_PASS);

    const ov_sdp_list *attr = NULL;
    const ov_sdp_list *next = desc->attributes;

    while (next) {

        attr = next;
        next = ov_node_next((void *)next);

        if (!attr->key)
            goto error;

        if (!out->user && (0 == strcmp(attr->key, OV_ICE_STRING_USER))) {
            out->user = attr->value;
            continue;
        }

        if (!out->pass && (0 == strcmp(attr->key, OV_ICE_STRING_PASS))) {
            out->pass = attr->value;
            continue;
        }

        if (!fingerprint_stream &&
            (0 == strcmp(attr->key, OV_KEY_FINGERPRINT))) {
            fingerprint_stream = attr->value;
            continue;
        }

        if (!trickle_stream && (0 == strcmp(attr->key, OV_ICE_STRING_OPTIONS))) {

            if (NULL == attr->value)
                goto error;

            // others, e.g. "ice2", change nothing here
            trickle_stream =
                ov_ice_string_has_option(attr->value, OV_ICE_STRING_TRICKLE);
            continue;
        }

        if (!cname && (0 == strcmp(attr->key, OV_KEY_SSRC))) {

            ssrc_announced = true;

            if (!attr->value)
                goto error;

            cname = memchr(attr->value, ' ', strlen(attr->value));
            if (!cname)
                goto error;

            if (!ov_convert_string_to_uint32(
                    attr->value, ((size_t)(cname - attr->value)), &out->ssrc))
                goto error;

            cname++;

            ptr = memchr(cname, ':',
                         strlen(attr->value) - ((size_t)(cname - attr->value)));
            if (!ptr) {
                cname = NULL;
                out->ssrc = 0;
                continue;
            }

            if (((size_t)(ptr - cname) == strlen(OV_ICE_STRING_CNAME)) &&
                (0 == strncmp(cname, OV_ICE_STRING_CNAME,
                              (size_t)(ptr - cname)))) {
                cname = ptr + 1;
            } else {
                cname = NULL;
                out->ssrc = 0;
            }
        }

        // "end_of_candidates" was the only name known
        if (!end_of_candidates &&
            ((0 == strcmp(attr->key, OV_ICE_PROXY_SDP_END_OF_CANDIDATES)) ||
             (0 == strcmp(attr->key, OV_ICE_STRING_END_OF_CANDIDATES)))) {
            end_of_candidates = attr->key;
            continue;
        }
    }

    /* Check required attributes are set */

    if (!trickle_session && !trickle_stream)
        goto error;

    if (!out->user) {

        if (out->pass)
            goto error;

        if (!user_session || !pass_session)
            goto error;

        out->user = user_session;
        out->pass = pass_session;

    } else {

        if (!out->pass)
            goto error;
    }

    out->fingerprint = fingerprint_stream ? fingerprint_stream
                                          : fingerprint_session;

    // (setup is checked by sdp_verify_input)
    if (!out->fingerprint)
        goto error;

    /* A media description without a=ssrc is fine: e.g. recvonly of a
     * browser without microphone. The SSRC is learned from the media
     * then. An a=ssrc without cname is refused. */
    if (ssrc_announced && !cname)
        goto error;

    out->ssrc_known = (NULL != cname);

    /* strncpy with the size of the buffer: the longest values were
     * not terminated, and read into the following fields */

    if ((strlen(out->user) < OV_ICE_UFRAG_MIN) ||
        (strlen(out->user) >= OV_ICE_UFRAG_MAX) ||
        (strlen(out->pass) < OV_ICE_PASS_MIN) ||
        (strlen(out->pass) >= OV_ICE_PASS_MAX) ||
        (strlen(out->fingerprint) >= OV_ICE_DTLS_FINGERPRINT_MAX))
        goto error;

    out->end_of_candidates = (NULL != end_of_candidates);
    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static void stream_apply_description(Stream *stream,
                                     const ov_sdp_description *desc,
                                     const RemoteDescription *remote) {

    /* An SSRC in use within the session is not the one of this stream:
     * libsrtp has one set of keys for an SSRC, and the keys of the other
     * stream (or media of our own, reflected) were taken for it. The
     * stream is one without an SSRC announced then: its SSRC is learned
     * from the media, where an SSRC in use is not taken either. */

    uint32_t ssrc = remote->ssrc;
    bool ssrc_known = remote->ssrc_known;

    if (ssrc_known && session_ssrc_in_use(stream->session, stream, ssrc)) {

        ov_log_warning("Session %s stream %i SSRC %" PRIu32 " of the answer "
                       "is in use within the session - ignored",
                       stream->session ? stream->session->uuid : "",
                       stream->index, ssrc);

        ssrc = 0;
        ssrc_known = false;
    }

    stream->remote.ssrc = ssrc;
    stream->remote.ssrc_known = ssrc_known;
    stream_update_remote_ssrc(stream);

    memset(stream->remote.user, 0, OV_ICE_UFRAG_MAX);
    memset(stream->remote.pass, 0, OV_ICE_PASS_MAX);
    memset(stream->remote.fingerprint, 0, OV_ICE_DTLS_FINGERPRINT_MAX);

    snprintf(stream->remote.user, sizeof(stream->remote.user), "%s",
             remote->user);
    snprintf(stream->remote.pass, sizeof(stream->remote.pass), "%s",
             remote->pass);
    snprintf(stream->remote.fingerprint, sizeof(stream->remote.fingerprint),
             "%s", remote->fingerprint);

    /* Add ICE candidates: one which cannot be read or used is left out,
     * it fails nothing. */

    const char *value = NULL;

    /* The iteration moves the pointer given: it moved the head of the
     * attributes of the SDP of the caller, which lost all of them up to
     * the last candidate */

    ov_sdp_list *candidates = desc->attributes;

    while (ov_sdp_attributes_iterate(&candidates, OV_ICE_STRING_CANDIDATE,
                                     &value)) {

        if (!value)
            continue;

        ov_ice_candidate *c = ov_ice_candidate_from_string(value, strlen(value));
        if (!c)
            continue;

        stream_add_candidate(stream, c);
        c = ov_ice_candidate_free(c);
    }

    if (remote->end_of_candidates)
        stream->remote.gathered = true;

    stream_order(stream);
    stream_prune(stream);
}

/*----------------------------------------------------------------------------*/

/* Our checks start once the peer told its credentials and candidates (RFC
 * 8445 6.1.4). They were sent as answers to the checks of the peer only: a
 * peer which waited for ours never got any. */
static void session_start_checks(Session *session) {

    if (OV_ICE_PROXY_GENERIC_RUNNING != session->state)
        return;

    for (Stream *stream = session->streams; stream;
         stream = ov_node_next(stream)) {

        if ((0 == stream->remote.user[0]) || (0 == stream->remote.pass[0]))
            return;
    }

    session_checklists_run(session);
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool ov_ice_proxy_session_update(ov_ice_proxy_generic *generic,
                                        const char *session_id,
                                        const ov_sdp_session *sdp) {

    ov_ice_proxy *self = as_ice_proxy(generic);

    if (!self || !session_id || !sdp)
        goto error;

    Session *session = ov_dict_get(self->sessions, session_id);
    if (!session)
        goto error;

    if (!sdp_verify_input(session, sdp))
        goto error;

    bool trickle_session = false;

    if (!check_ice_trickle(sdp->attributes, &trickle_session))
        goto error;

    RemoteDescription remote = {0};

    /* All media descriptions are checked before any stream is changed:
     * an error in one of them left the streams before it changed, with
     * the values of an SDP refused. */

    for (const ov_sdp_description *desc = sdp->description; desc;
         desc = ov_node_next((void *)desc)) {

        if (!read_description(desc, sdp, trickle_session, &remote))
            goto error;
    }

    const ov_sdp_description *desc = sdp->description;
    Stream *stream = session->streams;

    while (desc && stream) {

        // checked above, nothing between could change it
        if (!read_description(desc, sdp, trickle_session, &remote))
            goto error;

        stream_apply_description(stream, desc, &remote);
        dtls_answer_known(stream);

        desc = ov_node_next((void *)desc);
        stream = ov_node_next(stream);
    }

    session_start_checks(session);
    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool
ov_ice_proxy_stream_candidate_in(ov_ice_proxy_generic *generic,
                                 const char *session_id, uint32_t stream_id,
                                 const ov_ice_candidate *candidate) {

    ov_ice_proxy *self = as_ice_proxy(generic);
    if (!self || !session_id || !candidate)
        goto error;

    Session *session = ov_dict_get(self->sessions, session_id);
    if (!session)
        goto error;

    OV_ASSERT(session->proxy);
    OV_ASSERT(session->proxy == self);

    Stream *stream = ov_node_get(session->streams, stream_id + 1);
    if (!stream)
        goto error;

    OV_ASSERT(stream->session == session);
    OV_ASSERT(stream->session->proxy == self);

    // of another generation of the peer (RFC 8838 11): ignored
    if (!ov_ice_candidate_is_of_ufrag(candidate, stream->remote.user)) {
        ov_log_info("Session %s stream %" PRIu32
                    " candidate of another ufrag ignored",
                    session->uuid, stream_id);
        return true;
    }

    if (!stream_add_candidate(stream, candidate))
        goto error;

    session_start_checks(session);
    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

OV_ICE_MUX_INTERNAL bool ov_ice_proxy_stream_end_of_candidates_in(
    ov_ice_proxy_generic *generic, const char *session_id, uint32_t stream_id) {

    ov_ice_proxy *self = as_ice_proxy(generic);
    if (!self || !session_id)
        goto error;

    Session *session = ov_dict_get(self->sessions, session_id);
    if (!session)
        goto error;

    Stream *stream = ov_node_get(session->streams, stream_id + 1);
    if (!stream)
        goto error;

    stream->remote.gathered = true;
    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/


/***
    ---------------------------------------------------------------------------

    Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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

    ---------------------------------------------------------------------------
*//**
    @file           ov_vocs.js

    @ingroup        ov_lib

    @brief          Implements openvocs vocs protocol for the signaling
                    connection.

    ---------------------------------------------------------------------------
*/
import * as ov_Connection from "./ov_connection.js";
import * as ov_DB from "./ov_db.js";

const LOOP_STATE_TALK = "send";

export var EVENT = {
    MEDIA: "media",
    CANDIDATE: "candidate",
    END_OF_CANDIDATES: "end_of_candidates",
    MEDIA_READY: "media_ready",

    SWITCH_LOOP_STATE: "client_switch_loop_state",
    SWITCH_LOOP_VOLUME: "client_switch_loop_volume",
    TALKING: "client_talking",
    VAD: "vad",

    MERGE_LOOPS: "merge_loops",
    UNMERGE_LOOPS: "unmerge_loops",
    LOOP_MERGES: "loop_merges",

    IS_MODULE_ENABLED: "is_module_enabled",

    GET_ICE_SERVERS: "get_ice_servers"
};

// an older vocs may not answer an event it does not know
const MODULE_TIMEOUT_MS = 3000;

// an older vocs does not know get_ice_servers, and does not answer it
const ICE_SERVERS_TIMEOUT_MS = 3000;

// changed: indexes of the pages whose loops are stored. Those of the others stay as
// they are, another client of the user may have changed them, and are set in
// role_settings. All are stored without it.
export async function update_user_role_settings(role_settings, websocket = ov_Connection.websocket, changed) {
    if (!websocket)
        return false;
    let parameter = await ov_DB.collect_user_settings(websocket);
    if (!parameter)
        return false;
    if (!parameter.roles)
        parameter.roles = {};
    if (changed)
        for (const [role, settings] of Object.entries(role_settings))
            settings.loops = merge_page_loops(parameter.roles[role]?.loops, settings.loops, changed);
    Object.assign(parameter.roles, role_settings); // merge
    return await ov_DB.update_user_settings(parameter, websocket);
}

// The loops of the pages changed, those of all others as they are known
export function merge_page_loops(known, loops, changed) {
    const merged = { ...known };
    for (const page of changed)
        if (loops && loops[page])
            merged[page] = loops[page];
    return merged;
}

// on_answer(response, error) is called before the start of talking is told: the
// server may change the state again meanwhile
export async function switch_loop_state(loop_id, old_state, new_state, audio_activity, websocket = ov_Connection.websocket, on_answer) {
    if (!websocket)
        return { response: {}, error: true };
    let response, response_error = false;
    let activity = false;
    let answered = true;

    if (audio_activity && old_state === LOOP_STATE_TALK)
        activity = await talk_in_loop(loop_id, false, websocket);

    try {
        console.log(log_prefix(websocket) + "switch loop state...");
        let parameter = { loop: loop_id, state: new_state };
        response = await websocket.send_event(EVENT.SWITCH_LOOP_STATE, parameter);
        if (!response || typeof response !== "object")
            response = {};
        console.log(log_prefix(websocket) + "switched state of loop " + response.loop + " to " + response.state);
    } catch (error) {
        console.warn(log_prefix(websocket) + "switch loop state failed.", error && error.error);
        response = (error && error.response && typeof error.response === "object") ? error.response : {};
        response_error = true;
        // (an error of the server has a code: else nobody knows what became of it)
        answered = !!error && !!error.error && typeof error.error === "object";
    }

    if (on_answer)
        on_answer(response, response_error);

    if (audio_activity && response.state === LOOP_STATE_TALK)
        activity = await talk_in_loop(loop_id, true, websocket);

    response.activity = activity;

    return { response: response, error: response_error, answered: answered };
}

export async function switch_loop_volume(loop_id, volume, websocket = ov_Connection.websocket) {
    if (!websocket)
        return false;
    try {
        console.log(log_prefix(websocket) + "switching loop volume...");
        let parameter = { loop: loop_id, volume: volume };
        let response = await websocket.send_event(EVENT.SWITCH_LOOP_VOLUME, parameter);
        console.log(log_prefix(websocket) + "switched volume of loop " + (response && response.loop) + " to " + (response && response.volume));
        return response;
    } catch (error) {
        console.warn(log_prefix(websocket) + "switch loop volume failed.", error && error.error);
        return false;
    }
}

export async function talk_in_loop(loop_id, ptt, websocket = ov_Connection.websocket) {
    if (!websocket)
        return false;
    try {
        console.log(log_prefix(websocket) + "signal talking in loop...");
        let parameter = { loop: loop_id, state: ptt };
        let response = await websocket.send_event(EVENT.TALKING, parameter);
        console.log(log_prefix(websocket) + "signaled talking in loop " + (response && response.loop));
        return response;
    } catch (error) {
        console.warn(log_prefix(websocket) + "signaling talking in loop failed.", error && error.error);
        return false;
    }
}

// All merges of loops. From now on the server sends the event LOOP_MERGES
// whenever they are changed.
export async function collect_loop_merges(websocket = ov_Connection.websocket) {
    return await merge_request(EVENT.LOOP_MERGES, undefined, websocket);
}

// Whatever is said in one of the loops is heard in the other one, too.
// response: { id }, error: { code, description }
export async function merge_loops(loop_id, other_loop_id, websocket = ov_Connection.websocket) {
    return await merge_request(EVENT.MERGE_LOOPS, { loops: [loop_id, other_loop_id] }, websocket);
}

export async function unmerge_loops(merge_id, websocket = ov_Connection.websocket) {
    return await merge_request(EVENT.UNMERGE_LOOPS, { id: merge_id }, websocket);
}

async function merge_request(event, parameter, websocket) {
    if (!websocket)
        return { response: undefined, error: { description: "not connected" } };
    try {
        const response = await websocket.send_event(event, parameter);
        console.log(log_prefix(websocket) + event + " done");
        return { response: response, error: undefined };
    } catch (error) {
        console.warn(log_prefix(websocket) + event + " failed.", error && error.error);
        // of the server an object, of the connection a text
        const reason = (error && error.error) || "no answer";
        return { response: undefined, error: typeof reason === "object" ? reason : { description: String(reason) } };
    }
}

// The TURN server(s) with a username and a credential which end, see
// ov_vocs_turn.h. undefined if the vocs has none: ICE_SERVERS of the config
// are used then.
export async function get_ice_servers(websocket = ov_Connection.websocket) {
    if (!websocket)
        return undefined;
    let timeout;
    try {
        const req = websocket.send_event(EVENT.GET_ICE_SERVERS);
        // Prevent unhandled rejection if the 3s timeout wins before req rejects
        req.catch(() => { });
        let response = await Promise.race([
            req,
            new Promise((resolve) => {
                timeout = setTimeout(() => resolve(undefined), ICE_SERVERS_TIMEOUT_MS);
            })
        ]);
        if (response && Array.isArray(response.ice_servers) &&
            response.ice_servers.length > 0) {
            console.log(log_prefix(websocket) + "using the ICE servers of the server, valid for " +
                response.ttl + " s");
            return response.ice_servers;
        }
        console.log(log_prefix(websocket) + "no ICE servers of the server, using ICE_SERVERS");
    } catch (error) {
        console.log(log_prefix(websocket) + "no ICE servers of the server, using ICE_SERVERS", error && error.error);
    } finally {
        clearTimeout(timeout);
    }
    return undefined;
}

// Whether the vocs loaded a module, e.g. "ov_recorder_plugin". To be asked
// after the login. undefined if there is no answer.
export async function is_module_enabled(name, websocket = ov_Connection.websocket) {
    if (!websocket)
        return undefined;
    let timeout;
    try {
        const req = websocket.send_event(EVENT.IS_MODULE_ENABLED, { name: name });
        // Prevent unhandled rejection if the timeout wins before req rejects
        req.catch(() => { });
        const response = await Promise.race([
            req,
            new Promise((resolve) => {
                timeout = setTimeout(() => resolve(undefined), MODULE_TIMEOUT_MS);
            })
        ]);
        return response && typeof response.enabled === "boolean" ? response.enabled : undefined;
    } catch (error) {
        console.warn(log_prefix(websocket) + "is_module_enabled failed.", error && error.error);
        return undefined;
    } finally {
        clearTimeout(timeout);
    }
}

// on_error is called with the reason if there is none
export async function request_media_connection(websocket = ov_Connection.websocket, on_error) {
    if (!websocket)
        return false;
    try {
        console.log(log_prefix(websocket) + "requesting media connection...");
        let media_string = await websocket.send_event(EVENT.MEDIA, { type: "request" });
        console.log(log_prefix(websocket) + "received media string");
        return media_string;
    } catch (error) {
        console.warn(log_prefix(websocket) + "requesting media connection failed.", error && error.error);
        if (on_error)
            on_error(error && error.error);
        return false;
    }
}

export async function send_media_answer(sdp, websocket = ov_Connection.websocket) {
    if (!websocket)
        return false;
    try {
        console.log(log_prefix(websocket) + "send media answer...");
        await websocket.send_event(EVENT.MEDIA, { type: "answer", sdp: sdp });
        console.log(log_prefix(websocket) + "media answer send");
        return true;
    } catch (error) {
        console.warn(log_prefix(websocket) + "sending media answer failed.", error && error.error);
        return false;
    }
}

export async function send_ice_candidate(candidate, sdpMid, sdpMLineIndex, ufrag, websocket = ov_Connection.websocket) {
    if (!websocket)
        return false;
    try {
        console.log(log_prefix(websocket) + "send ice candidate...");
        let parameter = {
            candidate: candidate,
            sdpMid: sdpMid,
            sdpMLineIndex: sdpMLineIndex,
            ufrag: ufrag
        };
        await websocket.send_event(EVENT.CANDIDATE, parameter);
        console.log(log_prefix(websocket) + "ice candidate send");
        return true;
    } catch (error) {
        console.warn(log_prefix(websocket) + "sending ice candidate failed.", error && error.error);
        return false;
    }
}

export async function send_end_of_ice_candidates(websocket = ov_Connection.websocket) {
    if (!websocket)
        return false;
    try {
        console.log(log_prefix(websocket) + "send end of ice candidates...");
        await websocket.send_event(EVENT.END_OF_CANDIDATES);
        console.log(log_prefix(websocket) + "end of ice candidates send");
        return true;
    } catch (error) {
        console.warn(log_prefix(websocket) + "sending end of ice candidates failed.", error && error.error);
        return false;
    }
}

//-----------------------------------------------------------------------------
// logging
//-----------------------------------------------------------------------------
function log_prefix(ws) {
    return "(" + (ws ? ws.server_name : "disconnected") + " vocs) ";
}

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
    @file           ov_auth.js

    @ingroup        ov_lib

    @brief          Implements openvocs auth protocol for the signaling
                    connection.

    ---------------------------------------------------------------------------
*/

import ov_Websocket from "./ov_websocket.js";
import * as ov_Connection from "./ov_connection.js";
import * as ov_Web_Storage from "./ov_utils/ov_web_storage.js";
import { config } from "./ov_config.js";

export async function connect(websocket = ov_Connection.websocket) {
    if (!websocket)
        return false;
    let result = websocket.connected;
    if (!result) {
        try {
            console.log(log_prefix(websocket) + "connect to server...");
            result = await websocket.connect();
        } catch (error) {
            console.warn(log_prefix(websocket) + "failed to connect to server");
            return false;
        }
    }
    return result;
}

export async function login(username, password, websocket = ov_Connection.websocket) {
    if (!await connect(websocket))
        return { authenticated: false, error: { description: "Not connected to server." } };

    if (!websocket.authenticated) {
        try {
            console.log(log_prefix(websocket) + "logging in...");
            await websocket.login(username, password);
            if (websocket.mfa_pending) {
                // MFA of the server: the authenticator is the second factor
                console.log(log_prefix(websocket) + "second factor...");
                await websocket.mfa_complete();
            }
            console.log(log_prefix(websocket) + "authenticated as " + websocket.user.id);
        } catch (error) {
            // of the server, or of the browser (WebAuthn: e.g. cancelled)
            const reason = error.error || { description: error.message || String(error) };
            console.warn(log_prefix(websocket) + "failed to login.", reason);
            return { authenticated: false, error: reason };
        }
    }

    try {
        console.log(log_prefix(websocket) + "collecting user information...");
        await websocket.send_event(ov_Websocket.EVENT.GET, { type: "user", id: username });
        console.log(log_prefix(websocket) + "received user information for user " + websocket.user.id);
        return { authenticated: true };
    } catch (error) {
        const reason = (error && error.error) || { description: (error && error.message) || String(error) };
        console.warn(log_prefix(websocket) + "collect user information failed.", reason);
        return { authenticated: false, error: reason };
    }
}

export async function authorize_role(role_id, websocket = ov_Connection.websocket) {
    if (!websocket)
        return { authorized: false, error: { description: "Not connected to server." } };
    try {
        console.log(log_prefix(websocket) + "authorize role...");
        if (!role_id)
            role_id = websocket.session ? websocket.session.role : undefined;
        if (!role_id)
            return { authorized: false, error: { description: "No role specified." } };
        await websocket.send_event(ov_Websocket.EVENT.AUTHORIZE_ROLE, { role: role_id });
        console.log(log_prefix(websocket) + "role " + websocket.user.role + " authorized");
        return { authorized: true };
    } catch (error) {
        const reason = (error && error.error) || { description: (error && error.message) || String(error) };
        console.warn(log_prefix(websocket) + "authorize role failed.", reason);
        return { authorized: false, error: reason };
    }
}

// The session is of no use any more. Without an answer, or if the server is busy or
// cannot check it now, it is to be tried again: the user would have to log in.
export function is_session_refused(error) {
    if (typeof error === "string") // (no answer, or the connection is lost)
        return false;
    const code = error && error.code;
    return !code || (code >= 5000 && code <= 5005);
}

export async function logout(websocket = ov_Connection.websocket) {
    if (!websocket)
        return true;
    try {
        await websocket.logout();
    } catch (error) {
        if (error.error !== "server disconnected")
            console.error(error.error);
    }
    clear_session(websocket);
    return !websocket.authenticated;
}

export function clear_session(websocket = ov_Connection.websocket) {
    if (websocket) {
        if (typeof websocket.clear_session === "function")
            websocket.clear_session();
        else
            ov_Web_Storage.clear(config.APP, websocket.websocket_url);
    }
}

export function has_valid_session(websocket = ov_Connection.websocket) {
    if (!websocket)
        return false;
    return Boolean(websocket.session || ov_Web_Storage.get_session(config.APP, websocket.websocket_url) !== null);
}

//-----------------------------------------------------------------------------
// logging
//-----------------------------------------------------------------------------
function log_prefix(ws) {
    return "(" + ws.server_name + " auth) ";
}

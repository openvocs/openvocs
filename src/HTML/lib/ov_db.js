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
    @file           ov_db.js

    @ingroup        ov_lib

    @brief          Implements openvocs db protocol for the Voice Client
                    signaling connection.

    ---------------------------------------------------------------------------
*/

import ov_Websocket from "./ov_websocket.js";
import * as ov_Connection from "./ov_connection.js";

export async function collect_roles(ws = ov_Connection.websocket) {
    if (!ws)
        return { roles_collected: false, error: { description: "Not connected to server." } };
    try {
        console.log(log_prefix(ws) + "collecting user roles...");
        let roles = await ws.send_event(ov_Websocket.EVENT.USER_ROLES);
        console.log(log_prefix(ws) + "received " + (roles ? roles.length : 0) + " roles: " + String(roles));
        return { roles_collected: true };
    } catch (error) {
        console.warn(log_prefix(ws) + "collect user roles failed.", error && error.error);
        return { roles_collected: false, error: error && error.error };
    }
}

export async function collect_loops(ws = ov_Connection.websocket) {
    if (!ws)
        return false;
    try {
        console.log(log_prefix(ws) + "collecting role loops...");
        let result = await ws.send_event(ov_Websocket.EVENT.ROLE_LOOPS);
        console.log(log_prefix(ws) + "received loops");
        return result && result.loops;
    } catch (error) {
        console.warn(log_prefix(ws) + "collect role loops failed.", error && error.error);
        return false;
    }
}

export async function collect_keyset_layout(layout_id, ws = ov_Connection.websocket) {
    if (!ws)
        return false;
    if (!layout_id)
        layout_id = "default";
    try {
        console.log(log_prefix(ws) + "collecting keyset layout...");
        let domain = ws.user ? ws.user.domain : undefined;
        let result = await ws.send_event(ov_Websocket.EVENT.KEYSET_LAYOUT, { domain: domain, layout: layout_id });
        console.log(log_prefix(ws) + "received settings for layout " + layout_id);
        return result && result.layout;
    } catch (error) {
        console.warn(log_prefix(ws) + "collect keyset layout failed.", error && error.error);
        return false;
    }
}

export async function update_user_settings(parameter, ws = ov_Connection.websocket) {
    if (!ws)
        return false;
    try {
        console.log(log_prefix(ws) + "update user settings...");
        let result = await ws.send_event(ov_Websocket.EVENT.UPDATE_USER_SETTINGS, parameter);
        console.log(log_prefix(ws) + "updated user settings");
        return result;
    } catch (error) {
        console.warn(log_prefix(ws) + "update user settings failed.", error && error.error);
        return false;
    }
}

export async function collect_user_settings(ws = ov_Connection.websocket) {
    if (!ws)
        return false;
    try {
        console.log(log_prefix(ws) + "collecting user settings...");
        let result = await ws.send_event(ov_Websocket.EVENT.USER_SETTINGS);
        console.log(log_prefix(ws) + "received user settings");
        return result && result.data;
    } catch (error) {
        console.warn(log_prefix(ws) + "collect user settings failed.", error && error.error);
        return false;
    }
}

//-----------------------------------------------------------------------------
// logging
//-----------------------------------------------------------------------------
function log_prefix(ws) {
    return "(" + (ws ? ws.server_name : "disconnected") + " db) ";
}

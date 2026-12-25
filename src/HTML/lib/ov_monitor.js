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
    @file           ov_monitor.js

    @ingroup        ov_lib

    @brief          Implements openvocs monitor protocol for the signaling
                    connection.

    ---------------------------------------------------------------------------
*/
import ov_Websocket from "./ov_websocket.js";
import * as ov_Connection from "./ov_connection.js";

export async function broadcast_update(ws = ov_Connection.websocket) {
    if (!ws)
        return false;
    try {
        console.log(log_prefix(ws) + "broadcast update page...");
        let params = { type: "page_update" };
        await ws.send_event(ov_Websocket.EVENT.BROADCAST, params);
        console.log(log_prefix(ws) + "page update broadcast successful");
        return true;
    } catch (error) {
        console.warn(log_prefix(ws) + "broadcast update page failed.", error && error.error);
        return false;
    }
}

//-----------------------------------------------------------------------------
// logging
//-----------------------------------------------------------------------------
function log_prefix(ws) {
    return "(" + (ws ? ws.server_name : "disconnected") + " monitor) ";
}

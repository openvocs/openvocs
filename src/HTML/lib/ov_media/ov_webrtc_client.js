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
    @file           ov_webrtc_client.js

    @ingroup        ov_lib/ov_media

    @brief          Single-server ov_WebRTC connection manager.

    ---------------------------------------------------------------------------
*/
import * as ov_Connection from "../ov_connection.js";
import ov_WebRTC from "./ov_webrtc.js";

export var connection;

var interruption_handler;

export function setup_connection(websocket = ov_Connection.websocket) {
    if (!websocket)
        return undefined;
    if (connection) {
        const previous = connection;
        connection = undefined;
        previous.on_disconnect(undefined);
        previous.disconnect();
    }
    connection = new ov_WebRTC(websocket);
    connection.on_disconnect(() => {
        console.log("(" + websocket.server_name + " webRTC) media disconnected");
        if (websocket.connecting || websocket.connected)
            websocket.disconnect();
    });
    connection.on_interruption((interrupted) => {
        if (interruption_handler)
            interruption_handler(interrupted);
    });
    return connection;
}

// handler is called with true once the connection in use does not answer any
// more, with false once it does again. It is not called for one which is closed.
export function on_interruption(handler) {
    interruption_handler = handler;
}

export function get() {
    return connection;
}

export function mute_outbound_stream(mute) {
    if (ov_WebRTC.local_stream)
        ov_WebRTC.local_stream.mute = mute;
    if (connection)
        connection.mute_outbound_stream(mute);
}

export function local_stream() {
    return ov_WebRTC.local_stream;
}

export async function create_local_media_stream() {
    await ov_WebRTC.create_local_media_stream();
}

// handler is called once the microphone in use ended by itself
export function on_input_ended(handler) {
    ov_WebRTC.on_input_ended(handler);
}

// handler is called once the browser or the system mutes the microphone, or
// does not any more (silenced of the local stream)
export function on_input_silenced(handler) {
    ov_WebRTC.on_input_silenced(handler);
}

// closes the microphone, until set_input_device
export function stop_input() {
    ov_WebRTC.stop_input();
}

// microphone to send (empty id: the default one)
export async function set_input_device(device_id) {
    await ov_WebRTC.set_input_device(device_id);
}

// speaker to play the loops on (empty id: the default one)
export async function set_output_device(device_id) {
    await ov_WebRTC.set_output_device(device_id);
}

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
    @file           ov_webrtc_list.js

    @ingroup        ov_lib/ov_media

    @brief          an array of ov_webrtc connections

    ---------------------------------------------------------------------------
*/
import * as ov_Websockets from "/lib/ov_websocket_list.js";
import ov_WebRTC from "/lib/ov_media/ov_webrtc.js";

export var list;
export var microphones;
export var speakers;
export var selected_microphones;

export function setup_connections() {
    list = new Map();

    for (let ws of ov_Websockets.list) {
        let media = new ov_WebRTC(ws);
        media.on_disconnect(() => {
            console.log(log_prefix(ws) + "media disconnected");
            if (ws.connecting || ws.connected)
                ws.disconnect();
        });
        list.set(ws.client_id, media);
    }
}

export function get(websocket) {
    return list.get(websocket.client_id);
}

export function get_lead() {
    return list.get(ov_Websockets.current_lead_websocket.client_id);
}

export function selected_speaker(){
    return get_lead().output_device;
};

export function mute_outbound_stream(mute, force) {
    ov_WebRTC.local_stream.mute = mute;
    if (SHARED_MULTICAST_ADDRESSES && !force) {
        get_lead().mute_outbound_stream(mute);
    } else {
        for (let media of list.values()) {
            media.mute_outbound_stream(mute);
        }
    }
}

export function local_stream() {
    return ov_WebRTC.local_stream;
}

export async function create_local_media_stream() {
    await ov_WebRTC.create_local_media_stream();
    //await find_audio_devices();
}

export async function switch_local_media_stream(device_id) {
    console.log("mic", local_stream().stream.getAudioTracks()[0].getSettings());
    await ov_WebRTC.switch_local_media_stream(device_id);
    console.log("mic", local_stream().stream.getAudioTracks()[0].getSettings());
    // for (let webRTC of list.values()) {
    //     webRTC.update_outbound_stream();
    // }
}

export async function find_audio_devices() {
    const devices = await navigator.mediaDevices.enumerateDevices();
    microphones = devices.filter(device => device.kind === 'audioinput');
    speakers = devices.filter(device => device.kind === 'audiooutput');
    selected_microphones = [];
    // let senders = get_lead().peer_connection.getSenders().filter(sender => sender.track && sender.track.kind === 'audio');
    // if (senders.length !== 0)
    //     for (let sender of senders)
    //         select_microphone(sender.track.getSettings().deviceId);
}

export function select_speaker(device_id) {
    if (speakers.find((element) => element.deviceId === device_id)) {
        console.log("found device")
        for (let webRTC of list.values()) {
            webRTC.output_device = select_speaker;
        }
    }
}

export function select_microphone(device_id) {
    if (!selected_microphones.includes(device_id) && microphones.find((element) => element.deviceId === device_id)) {
        selected_microphones.push(device_id);
    }
}

export function deselect_microphone(device_id) {
    if (selected_microphones.includes(device_id)) {
        selected_microphones.splice(selected_microphones.indexOf(device_id), 1);
    }
}

function log_prefix(websocket) {
    return "(" + websocket.server_name + " webRTC) ";
}
/***
    ---------------------------------------------------------------------------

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

    ---------------------------------------------------------------------------
*//**
    @file           ov_audio_devices.js

    @ingroup        ov_media

    @brief          audio input and output devices of the browser and the
                    devices chosen by the user (kept in the local storage)

    ---------------------------------------------------------------------------
*/

const STORAGE_KEY = {
    input: "ov_audio_input_device",
    output: "ov_audio_output_device"
};

// an empty id means the default device of the system
const DEFAULT_ID = "";

function storage() {
    try {
        if (typeof window !== "undefined" && window.localStorage)
            return window.localStorage;
    } catch (e) { } // storage may be blocked
    return undefined;
}

function load(key) {
    const store = storage();
    const value = store ? store.getItem(key) : null;
    return value ? value : DEFAULT_ID;
}

function save(key, value) {
    const store = storage();
    if (!store)
        return;
    if (value)
        store.setItem(key, value);
    else
        store.removeItem(key);
}

export function input_device() {
    return load(STORAGE_KEY.input);
}

export function set_input_device(device_id) {
    save(STORAGE_KEY.input, device_id);
}

export function output_device() {
    return load(STORAGE_KEY.output);
}

export function set_output_device(device_id) {
    save(STORAGE_KEY.output, device_id);
}

// true if the browser can play audio on another device than the default one
export function output_selection_supported() {
    return typeof HTMLMediaElement !== "undefined" &&
        typeof HTMLMediaElement.prototype.setSinkId === "function";
}

// true if the browser lists a speaker only once the user chose it in a dialog
// of the browser (e.g. Firefox)
export function output_dialog_supported() {
    return output_selection_supported() && Boolean(navigator.mediaDevices) &&
        typeof navigator.mediaDevices.selectAudioOutput === "function";
}

// Asks the user, to be called for a click. The id of the device, undefined if
// none was chosen. With the id of a device chosen in a former session the
// browser may allow it again without asking: only then setSinkId takes it.
export async function ask_output_device(device_id) {
    try {
        return (await navigator.mediaDevices.selectAudioOutput(
            device_id ? { deviceId: device_id } : undefined)).deviceId;
    } catch (error) {
        console.warn("(ov) audio devices: no speaker chosen", error);
        return undefined;
    }
}

// { inputs: [{id, label, group}], outputs: [...] }, group: of the device, if told.
// The default device first
export async function list() {
    const result = { inputs: [], outputs: [] };
    if (!navigator.mediaDevices || typeof navigator.mediaDevices.enumerateDevices !== "function")
        return result;

    let devices = [];
    try {
        devices = await navigator.mediaDevices.enumerateDevices();
    } catch (error) {
        console.warn("(ov) audio devices: failed to list devices", error);
        return result;
    }

    const add = (target, device, name) => {
        // "default" (and "communications" in Chrome) are aliases of the
        // system default, covered by the entry with the empty id
        if (!device.deviceId || device.deviceId === "default" || device.deviceId === "communications")
            return;
        if (target.some((entry) => entry.id === device.deviceId))
            return;
        target.push({
            id: device.deviceId,
            group: device.groupId,
            label: device.label || (name + " " + (target.length))
        });
    };

    result.inputs.push({ id: DEFAULT_ID, label: "System default" });
    result.outputs.push({ id: DEFAULT_ID, label: "System default" });

    for (const device of devices) {
        if (device.kind === "audioinput")
            add(result.inputs, device, "Microphone");
        else if (device.kind === "audiooutput")
            add(result.outputs, device, "Speaker");
    }
    return result;
}

export function on_change(callback) {
    if (navigator.mediaDevices && typeof navigator.mediaDevices.addEventListener === "function")
        navigator.mediaDevices.addEventListener("devicechange", callback);
}

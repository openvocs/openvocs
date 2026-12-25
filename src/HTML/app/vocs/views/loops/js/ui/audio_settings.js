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
    @file           audio_settings.js

    @ingroup        vocs

    @brief          audio options of the menu slider: choice of speaker and
                    microphone, speaker test and microphone level

    ---------------------------------------------------------------------------
*/
import ov_Audio from "/lib/ov_media/ov_audio.js";
import * as ov_Audio_Devices from "/lib/ov_media/ov_audio_devices.js";
import * as ov_WebRTC_Client from "/lib/ov_media/ov_webrtc_client.js";
import * as ov_Connection from "/lib/ov_connection.js";

import * as PTT_Bar from "./ptt_bar.js";

const DOM = {};

const MICROPHONE_LOST = "Your microphone does not work any more, nobody hears you! " +
    "Connect one, allow the browser to use it, or choose another one in the menu.";
// (no other one is taken by itself)
const MICROPHONE_LOST_SECURE = "Your microphone is not available, nobody hears you! " +
    "Connect it again, allow the browser to use it, or choose another one in the menu.";
const MICROPHONE_SILENCED = "Your microphone is muted by the browser or the system, nobody hears you! " +
    "Unmute it there, or choose another one in the menu.";
const SPEAKER_MISSING = "The chosen speaker is not available, the default one is used.";
const SPEAKER_CHOOSE_AGAIN = " Press \"Choose speaker\" to use it again.";

var mic_vis;
var mic_audio;
var speaker_missing = false; // the chosen one is not listed

export function init() {
    DOM.slider = document.getElementById("menu_slider");
    DOM.audio_details = DOM.slider.querySelector("#audio_options");
    DOM.toggle_audio_test = DOM.slider.querySelector("#speaker_test");
    DOM.test_audio = DOM.slider.querySelector("#speaker_test_audio");
    DOM.mic_oscillation = DOM.slider.querySelector("#microphone_test").querySelector("canvas");
    DOM.mic_list = DOM.slider.querySelector("#microphone_list");
    DOM.speaker_list = DOM.slider.querySelector("#speaker_list");
    DOM.speaker_choose = DOM.slider.querySelector("#speaker_choose");
    DOM.speaker_hint = DOM.slider.querySelector("#speaker_hint");
    DOM.microphone_warning = document.getElementById("microphone_warning");

    DOM.audio_details.addEventListener("toggle", update_visibility);
    // the menu slider is opened and closed in several ways (menu button,
    // close button, backdrop): follow its open attribute
    new MutationObserver(update_visibility).observe(DOM.slider,
        { attributes: true, attributeFilter: ["open"] });

    DOM.toggle_audio_test.addEventListener("click", function () {
        if (DOM.test_audio.paused) {
            DOM.test_audio.play();
            DOM.toggle_audio_test.classList.add("play");
        } else {
            DOM.test_audio.pause();
            DOM.toggle_audio_test.classList.remove("play");
        }
    });

    DOM.mic_list.addEventListener("change", (event) => {
        if (event.target.name === "microphone")
            select_microphone(event.target.value);
    });

    DOM.speaker_list.addEventListener("change", (event) => {
        if (event.target.name === "speaker")
            select_speaker(event.target.value);
    });

    if (ov_Audio_Devices.output_dialog_supported()) {
        DOM.speaker_choose.classList.remove("removed");
        DOM.speaker_choose.addEventListener("click", async () => {
            // the missing one first; one in use is changed for another one
            const device_id = await ov_Audio_Devices.ask_output_device(
                speaker_missing ? ov_Audio_Devices.output_device() : undefined);
            if (device_id !== undefined)
                await select_speaker(device_id);
        });
    }

    ov_Audio_Devices.on_change(handle_device_change);
    ov_WebRTC_Client.on_input_ended(handle_input_ended);
    ov_WebRTC_Client.on_input_silenced(handle_input_silenced);
    watch_microphone_permission();
    apply_test_audio_output(ov_Audio_Devices.output_device());
    show_microphone_state(); // (muted since before the page was there)
    if (PTT_Bar.hardware_mutes())
        check_microphone(); // the default one was opened if the chosen one is missing
}

let mic_start_id = 0;

function visible() {
    return DOM.slider.open && DOM.audio_details.open;
}

function update_visibility() {
    if (visible()) {
        update_device_lists();
        start_mic_oscillation();
    } else {
        stop_mic_oscillation();
        stop_speaker_test();
    }
}

function stop_speaker_test() {
    if (!DOM.test_audio.paused)
        DOM.test_audio.pause();
    DOM.toggle_audio_test.classList.remove("play");
}

function stop_mic_oscillation() {
    mic_start_id++;
    if (mic_vis) {
        mic_vis.stop();
        mic_vis = undefined;
    }
    if (mic_audio) {
        mic_audio.dispose();
        mic_audio = undefined;
    }
}

async function start_mic_oscillation() {
    stop_mic_oscillation();
    const run_id = mic_start_id;
    if (microphone_lost())
        return; // (no signal of another one)
    try {
        const audio = await ov_Audio.media_stream_from_microphone(ov_Audio_Devices.input_device());
        if (run_id !== mic_start_id || !visible()) {
            audio.dispose();
            return;
        }
        mic_audio = audio;
        mic_vis = audio.create_visualization(DOM.mic_oscillation);
    } catch (error) {
        console.warn("Can't display microphone visualization.", error);
    }
}

//-----------------------------------------------------------------------------
// audio devices
//-----------------------------------------------------------------------------
var device_list_run = 0;

async function update_device_lists() {
    const run_id = ++device_list_run;
    const devices = await ov_Audio_Devices.list();
    if (run_id !== device_list_run)
        return devices;

    // none is in use: each one can be chosen, the default one as well
    draw_device_list(DOM.mic_list, "microphone", devices.inputs,
        microphone_lost() ? undefined : ov_Audio_Devices.input_device());

    if (ov_Audio_Devices.output_selection_supported() && devices.outputs.length > 1) {
        DOM.speaker_list.classList.remove("removed");
        draw_device_list(DOM.speaker_list, "speaker", devices.outputs, ov_Audio_Devices.output_device());
    } else {
        // the browser plays on the default device only (e.g. Safari)
        DOM.speaker_list.classList.add("removed");
        DOM.speaker_list.replaceChildren();
    }

    const speaker = ov_Audio_Devices.output_device();
    speaker_missing = ov_Audio_Devices.output_selection_supported() &&
        !devices.outputs.some((device) => device.id === speaker);
    DOM.speaker_hint.textContent = !speaker_missing ? "" : SPEAKER_MISSING +
        (ov_Audio_Devices.output_dialog_supported() ? SPEAKER_CHOOSE_AGAIN : "");
    return devices;
}

function draw_device_list(element, name, devices, selected_id) {
    if (selected_id !== undefined && !devices.some((device) => device.id === selected_id))
        selected_id = "";
    const children = [];
    devices.forEach((device, index) => {
        const input = document.createElement("input");
        input.type = "radio";
        input.name = name;
        input.id = name + "_device_" + index;
        input.value = device.id;
        input.checked = device.id === selected_id;

        const label = document.createElement("label");
        label.htmlFor = input.id;
        label.textContent = device.label;
        label.title = device.label;

        children.push(input, label);
    });
    element.replaceChildren(...children);
}

// The microphone is changed, and which one is chosen is looked at, by one at a
// time: a change of the devices while the user chooses another microphone saw the
// former choice, and took that one again.
var microphone_change = Promise.resolve();
var selecting = 0;

function in_turn(fn) {
    const run = microphone_change.then(fn);
    microphone_change = run.catch(() => { });
    return run;
}

async function select_microphone(device_id) {
    DOM.mic_list.classList.add("working");
    selecting++;
    try {
        await in_turn(async () => {
            await ov_WebRTC_Client.set_input_device(device_id);
            ov_Audio_Devices.set_input_device(device_id);
        });
        show_microphone_state();
    } catch (error) {
        // the list shows the previous microphone again
        console.error("(vc) failed to switch microphone", error);
    } finally {
        selecting--;
    }
    DOM.mic_list.classList.remove("working");
    await update_device_lists();
    if (visible())
        start_mic_oscillation();
}

async function select_speaker(device_id) {
    ov_Audio_Devices.set_output_device(device_id);
    await ov_WebRTC_Client.set_output_device(device_id);
    await apply_test_audio_output(device_id);
    await update_device_lists();
}

async function apply_test_audio_output(device_id) {
    if (!ov_Audio_Devices.output_selection_supported())
        return;
    try {
        await DOM.test_audio.setSinkId(device_id);
    } catch (error) {
        try {
            await DOM.test_audio.setSinkId("");
        } catch (e) { }
    }
}

// A device plugged in or out. A chosen microphone or speaker that is gone is
// replaced by the default one (but see check_microphone); the choice is kept and
// taken again once it is back.
async function handle_device_change() {
    const devices = await update_device_lists();

    // The browser keeps the id of a speaker which is gone, and stays silent:
    // the default one has to be asked for
    const speaker = ov_Audio_Devices.output_device();
    const output_id = devices.outputs.some((device) => device.id === speaker) ? speaker : "";
    await ov_WebRTC_Client.set_output_device(output_id);
    await apply_test_audio_output(output_id);

    await check_microphone();

    if (visible())
        start_mic_oscillation();
}

// The microphone ended by itself, maybe without a change of the devices (e.g.
// the permission was withdrawn)
async function handle_input_ended() {
    await check_microphone();
    if (visible())
        start_mic_oscillation();
}

// Muted by the browser or the system (a call on a phone, a key of the headset),
// or not any more: nothing to be replaced
function handle_input_silenced() {
    if (!show_microphone_state())
        PTT_Bar.microphone_changed();
}

// allowed again: there is no change of the devices either
var microphone_permission;

async function watch_microphone_permission() {
    try {
        microphone_permission = await navigator.permissions.query({ name: "microphone" });
        microphone_permission.onchange = () => check_microphone();
    } catch (error) {
        // (not told by this browser)
    }
}

// Takes the chosen microphone if it is there, and another one for one which
// ended. One at a time: its end and the change of the devices are both told.
// Secure voice PTT: no other one is taken, no hardware would mute it.
export const check_microphone = ov_Connection.one_at_a_time(async () => {
    // before anything else: the browser may ask the user
    if (0 === selecting)
        stop_replacement();
    show_microphone_state();

    await in_turn(check_microphone_now);
});

// Secure voice PTT: another microphone than the chosen one is closed
function stop_replacement() {
    if (PTT_Bar.hardware_mutes() && replaces_chosen(ov_WebRTC_Client.local_stream()))
        ov_WebRTC_Client.stop_input();
}

async function check_microphone_now() {
    stop_replacement(); // (the choice may be another one by now)
    const local = ov_WebRTC_Client.local_stream();

    if (!local || !local.stream || local.stream.getAudioTracks().length === 0)
        return;
    const devices = await ov_Audio_Devices.list();
    const chosen = ov_Audio_Devices.input_device();
    const is_there = (id) => devices.inputs.some((device) => device.id === id);
    const wanted = is_there(chosen) ? chosen : "";

    let device_ids = [];
    if (local.ended && PTT_Bar.hardware_mutes()) {
        // none chosen: the one which was used, if it is told which one that was
        const own = chosen !== "" ? chosen : used_device(local, devices.inputs);
        device_ids = own && is_there(own) ? [own] : [];
    } else if (local.ended)
        device_ids = wanted !== "" ? [wanted, ""] : [""];
    else if (wanted !== "" && local.device_id !== wanted)
        device_ids = [wanted];

    for (const device_id of device_ids) {
        try {
            await ov_WebRTC_Client.set_input_device(device_id);
            break;
        } catch (error) {
            console.error("(vc) failed to switch microphone", error);
        }
    }
    show_microphone_state();
}

// Id of the microphone which was used without a choice. Chrome tells "default",
// which may be another one by now: found by its group, if that has one only.
function used_device(local, inputs) {
    if (inputs.some((device) => device.id !== "" && device.id === local.device_id))
        return local.device_id;
    const same = inputs.filter((device) => device.id !== "" && device.group &&
        device.group === local.device_group);
    return same.length === 1 ? same[0].id : undefined;
}

// another microphone than the chosen one is open
function replaces_chosen(local) {
    const chosen = ov_Audio_Devices.input_device();
    return Boolean(local) && !local.ended && chosen !== "" &&
        local.device_id !== undefined && local.device_id !== chosen;
}

function microphone_lost() {
    const local = ov_WebRTC_Client.local_stream();
    return Boolean(local && local.ended);
}

// (secure voice: the hardware mutes as it should, maybe told as muted)
function microphone_message() {
    if (microphone_lost())
        return PTT_Bar.hardware_mutes() ? MICROPHONE_LOST_SECURE : MICROPHONE_LOST;
    const local = ov_WebRTC_Client.local_stream();
    return (local && local.silenced && !PTT_Bar.hardware_mutes()) ? MICROPHONE_SILENCED : "";
}

// @returns false if it is shown already
function show_microphone_state() {
    const message = microphone_message();
    if (DOM.microphone_warning.textContent === message)
        return false;
    DOM.microphone_warning.textContent = message;
    PTT_Bar.microphone_changed();
    if (visible())
        update_device_lists();
    return true;
}

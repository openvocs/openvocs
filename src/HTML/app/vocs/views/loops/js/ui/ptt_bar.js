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
    @file           ptt_view.js

    @ingroup        vocs

    @brief          handel and display ptt view

    ---------------------------------------------------------------------------
*/
import * as ov_WebRTC_Client from "/lib/ov_media/ov_webrtc_client.js";
import * as ov_Connection from "/lib/ov_connection.js";
import { config } from "/lib/ov_config.js";

import * as Loop_View from "./loop_view.js";

export const DOM = {
    CLASS: {
        ptt_active: "active"
    }
};

const KEYBOARD_ESCAPE = "Escape";
const MOUSE_MIDDLE_CLICK = 1;

const GAMEPAD_POLL_MS = 100;
const HID_WATCH_MS = 100;
const HID_PRESSED = 32;

var mouse_middle_click = config.MUTE_ON_MOUSE_MIDDLE_CLICK;
var key_press = config.MUTE_KEY;
var use_ptt = config.PTT;
var in_form = false;
var soft_mic_active = true;
var soft_ptt_enabled = true; // false: secure voice, the hardware (un)mutes
var audio_output_indicator;

// the microphone is open (secure voice: there is a signal), and whether it is
// of any effect: without a connection, or with a microphone which is gone,
// nobody hears it
var talking = false;
var connected = true;
var interrupted = false; // the server is there, but no audio reaches it

// What is pressed right now, by the input which pressed it: "mouse", "key",
// "touch_button", "touch_area", "gamepad_<index>" or the entry of a HID device.
// With PTT the microphone is open as long as one of them is in here.
const pressed = new Set();
var pressed_mouse_button;
var pressed_key_code;

const gamepad_loops = new Map(); // index -> interval, one for each gamepad
const hid_devices = new Map(); // HIDDevice -> its entry, one for each device

var listeners = []; // of targets which outlive the view, see remove
var view_id = 0;

function listen(target, type, fn, options) {
    target.addEventListener(type, fn, options);
    listeners.push([target, type, fn, options]);
}

export function init() {
    remove(); // (nothing of a former view is left)

    DOM.fptt_wrapper = document.getElementById("menu_fullscreen_option");
    DOM.fptt_area = document.getElementById("fptt_area");
    DOM.fptt_checkbox = document.getElementById("menu_fullscreen_checkbox");
    DOM.ptt_button = document.getElementById("push_to_talk_button");
    DOM.mute_button = document.getElementById("toggle_to_talk_button");
    DOM.audio_output_indicator = document.getElementById("audio_input_visualization");
    DOM.loop_pagination = document.getElementById("pagination");
    DOM.loading_screen = document.getElementById("loading_screen");

    in_form = false;
    soft_mic_active = true;
    soft_ptt_enabled = true;
    talking = false;
    connected = true;
    interrupted = false;

    // PTT --------------------------------------------------------------------
    listen(DOM.ptt_button, "mousedown", mouse_down);
    listen(DOM.ptt_button, "mouseup", mouse_up);

    listen(DOM.ptt_button, "mouseout", function (event) {
        // deactivate PTT when user moves out of the element, not when the
        // loading screen covers it or for its icon: it is still held, mouseup
        // ends it
        const to = event.relatedTarget;
        if (use_ptt && !(to && (to === DOM.loading_screen || DOM.ptt_button.contains(to))))
            input_lost("mouse");
    });

    listen(DOM.ptt_button, "touchstart", function (event) {
        event.preventDefault();
        input_pressed("touch_button");
    });

    listen(DOM.ptt_button, "touchend", function (event) {
        event.preventDefault();
        input_released("touch_button");
    });

    listen(DOM.ptt_button, "touchcancel", function () {
        input_lost("touch_button");
    });

    // no release arrives for sure any more: the window lost the focus, the
    // page is hidden or left
    listen(window, "blur", all_inputs_lost);
    listen(window, "pagehide", all_inputs_lost);
    listen(document, "visibilitychange", function () {
        if (document.hidden)
            all_inputs_lost();
    });

    // mute -------------------------------------------------------------------
    listen(DOM.mute_button, "click", toggle_mic_soft);

    // FPTT -------------------------------------------------------------------
    DOM.fptt_area.classList.add("hidden");

    listen(DOM.fptt_area, "mousedown", mouse_down);
    listen(DOM.fptt_area, "mouseup", mouse_up);

    listen(DOM.fptt_area, "touchstart", function (event) {
        input_pressed("touch_area");
        event.preventDefault()
    });

    listen(DOM.fptt_area, "touchend", function (event) {
        input_released("touch_area");
        event.preventDefault();
    });

    listen(DOM.fptt_area, "touchcancel", function () {
        input_lost("touch_area");
    });

    listen(document, "keydown", function (event) {
        if (event.key === KEYBOARD_ESCAPE) {
            DOM.fptt_area.classList.add("hidden");
            release_all();
            DOM.fptt_checkbox.checked = false;
        }
    }, true);

    listen(DOM.fptt_checkbox, "change", function () {
        if (DOM.fptt_checkbox.checked) {
            DOM.fptt_area.classList.remove("hidden");
        } else {
            DOM.fptt_area.classList.add("hidden");
            release_all();
        }
    });

    // mute/PTT on key press --------------------------------------------------
    listen(document, "keydown", function (event) {
        // macOS tells no keyup of a key released while the command key is down
        if (event.key === "Meta" && config.MUTE_KEY_DEF !== "Meta")
            input_lost("key");

        if (key_press && !in_form && event.key === config.MUTE_KEY_DEF) {
            // (a repeat is no press: it would undo a release of all inputs)
            if (!event.repeat && (!event.metaKey || event.key === "Meta")) {
                pressed_key_code = event.code;
                input_pressed("key");
            }
            event.preventDefault();
            return false; // prevent scroll down
        }
    }, true);

    // The release counts wherever the focus went since the press, and if
    // another modifier changed the name of the key ("a" -> "A")
    listen(document, "keyup", function (event) {
        const is_key = event.key === config.MUTE_KEY_DEF;
        const releases = pressed.has("key") &&
            (is_key || (event.code && event.code === pressed_key_code));
        if (releases)
            input_released("key");
        if (releases || (key_press && !in_form && is_key)) {
            event.preventDefault();
            return false; // prevent scroll down
        }
    }, true);

    // deactivate Shortcuts in forms
    for (let form of document.querySelectorAll("form")) {
        listen(form, "focusin", function () {
            in_form = true;
        });

        listen(form, "focusout", function () {
            in_form = false;
        });
    }

    // mute/PTT on middle mouse -----------------------------------------------
    listen(document, "mousedown", function (mouseEvent) {
        if (mouse_middle_click && mouseEvent.button === MOUSE_MIDDLE_CLICK)
            mouse_down(mouseEvent);
    });

    // Of each press of the mouse: the loading screen may cover the element
    // which was pressed by now (e.g. while the connection is repaired)
    listen(document, "mouseup", mouse_up, true);

    // a context menu takes the mouseup
    listen(document, "contextmenu", function () {
        input_lost("mouse");
    }, true);

    // mute/PTT with Gamepad API ----------------------------------------------
    console.log("Navigator supports Gamepads: " + !!(navigator.getGamepads));
    if (!!navigator.getGamepads) {
        for (const device of navigator.getGamepads())
            if (device)
                connect_gamepad(device);

        listen(window, "gamepadconnected", (event) => {
            connect_gamepad(event.gamepad);
        });

        listen(window, "gamepaddisconnected", (event) => {
            disconnect_gamepad(event.gamepad.index);
            console.log("Gamepad at index %d: %s disconnected.", event.gamepad.index, event.gamepad.id);
        });
    }

    // mute/PTT with WebHDI API -----------------------------------------------
    console.log("Navigator supports HID Devices: " + !!(navigator.hid));
    if (!!navigator.hid) {

        listen(window, "new_hid", (device) => {
            connect_hid_device(device.detail);
        });

        // connect all registered HID devices
        const id = view_id;
        navigator.hid.getDevices().then((devices) => {
            if (id !== view_id)
                return; // view left
            devices.forEach((device) => {
                connect_hid_device(device);
            });
        }).catch((error) => {
            console.error("HID devices not available: ", error);
        });

        listen(navigator.hid, "connect", (event) => {
            connect_hid_device(event.device);
        });

        listen(navigator.hid, "disconnect", (event) => {
            console.log("HID disconnected: " + event.device.productName, event);
            disconnect_hid_device(event.device);
        });
    }

    // stream activity --------------------------------------------------------
    if (ov_WebRTC_Client.local_stream()) {
        audio_output_indicator = ov_WebRTC_Client.local_stream().create_visualization(DOM.audio_output_indicator, "rgb(127, 127, 127)");

        ov_WebRTC_Client.local_stream().on_activity_detection = set_talking;
    }

    // configure Mute/PTT behavior --------------------------------------------
    if (!config.SECURE_VOICE_PTT) {
        if (ov_WebRTC_Client.local_stream())
            ov_WebRTC_Client.mute_outbound_stream(true);
        enable_FPTT_Button(config.MUTE_FULLSCREEN_BUTTON);
        enable_PTT_button(config.PTT);
        enable_mouse_middle_click(config.MUTE_ON_MOUSE_MIDDLE_CLICK);
        enable_key_press(config.MUTE_KEY);
    } else {
        enable_FPTT_Button(false);
        enable_PTT_button(true); // display PTT button not mute button
        enable_mouse_middle_click(false);
        enable_key_press(false);
    }
    enable_soft_PTT_button(!config.SECURE_VOICE_PTT);
}

// The view is left: nothing polls or listens any more, the microphone is muted
export function remove() {
    view_id++;
    for (const [target, type, fn, options] of listeners)
        target.removeEventListener(type, fn, options);
    listeners = [];
    for (const index of [...gamepad_loops.keys()])
        disconnect_gamepad(index);
    for (const device of [...hid_devices.keys()])
        disconnect_hid_device(device);

    if (!DOM.ptt_button)
        return; // no view yet
    release_all();
    const local_stream = ov_WebRTC_Client.local_stream();
    if (local_stream) {
        local_stream.on_activity_detection = undefined;
        local_stream.stop_activity_analyses();
        ov_WebRTC_Client.mute_outbound_stream(true);
    }
}

//-----------------------------------------------------------------------------
// gamepads
//-----------------------------------------------------------------------------
function connect_gamepad(gamepad) {
    const index = gamepad.index;
    const input = "gamepad_" + index;
    console.log(
        "Gamepad connected at index %d: %s. %d buttons, %d axes.",
        gamepad.index,
        gamepad.id,
        gamepad.buttons.length,
        gamepad.axes.length,
    );

    // one interval for each index: a gamepad there at init is told again
    disconnect_gamepad(index);

    let saved_button_pressed = false;

    gamepad_loops.set(index, setInterval(function () {
        if (document.hidden)
            return; // the browser does not update gamepads of a hidden page
        try {
            const gp = navigator.getGamepads()[index];
            if (!gp || gp.connected === false || !gp.buttons || !gp.buttons[0]) {
                // gone without an event
                saved_button_pressed = false;
                input_lost(input);
                return;
            }
            const current_button_pressed = gp.buttons[0].pressed;
            if (current_button_pressed !== saved_button_pressed) {
                saved_button_pressed = current_button_pressed;
                if (current_button_pressed)
                    input_pressed(input);
                else
                    input_released(input);
            }
        } catch (error) {
            if (pressed.has(input))
                console.error("Gamepad at index " + index + " failed: ", error);
            saved_button_pressed = false;
            input_lost(input);
        }
    }, GAMEPAD_POLL_MS));
}

function disconnect_gamepad(index) {
    clearInterval(gamepad_loops.get(index));
    gamepad_loops.delete(index);
    input_lost("gamepad_" + index);
}

//-----------------------------------------------------------------------------
// HID devices
//-----------------------------------------------------------------------------
async function connect_hid_device(device) {
    // told more than once (getDevices, connect, new_hid): connected once
    const known = hid_devices.get(device);
    if (known && (known.opening || device.opened !== false))
        return;
    disconnect_hid_device(device); // (closed since)

    const entry = { opening: true };
    hid_devices.set(device, entry);
    try {
        if (!device.opened)
            await device.open();
        entry.opening = false;
        if (hid_devices.get(device) !== entry)
            return; // disconnected meanwhile, or the view was left

        entry.on_report = (event) => {
            try {
                if (event.data.getUint8(0) === HID_PRESSED) {
                    input_pressed(entry);
                    watch_hid_device(device, entry);
                } else {
                    clearInterval(entry.watch);
                    input_released(entry);
                }
            } catch (error) {
                console.error("HID report not readable: ", error);
                clearInterval(entry.watch);
                input_lost(entry);
            }
        };
        device.addEventListener("inputreport", entry.on_report);
        console.log("HID connected: " + device.productName);
    } catch (error) {
        console.error("HID connection failed: ", error);
        if (hid_devices.get(device) === entry)
            disconnect_hid_device(device);
    }
}

// There is no event for a device which is closed (it failed, or its permission
// was withdrawn): looked at while it is pressed
function watch_hid_device(device, entry) {
    clearInterval(entry.watch);
    entry.watch = setInterval(() => {
        if (!pressed.has(entry))
            clearInterval(entry.watch);
        else if (device.opened === false) {
            console.warn("HID closed while pressed: " + device.productName);
            disconnect_hid_device(device);
        }
    }, HID_WATCH_MS);
}

function disconnect_hid_device(device) {
    const entry = hid_devices.get(device);
    if (!entry)
        return;
    hid_devices.delete(device);
    clearInterval(entry.watch);
    if (entry.on_report)
        device.removeEventListener("inputreport", entry.on_report);
    input_lost(entry);
}

//-----------------------------------------------------------------------------
// press and release of the inputs
//-----------------------------------------------------------------------------
function mouse_down(event) {
    if (pressed.has("mouse"))
        return; // (told by the element and by the document, or another button)
    pressed_mouse_button = event.button;
    input_pressed("mouse");
}

function mouse_up(event) {
    if (event.button === pressed_mouse_button || event.buttons === 0)
        input_released("mouse");
}

function input_pressed(input) {
    if (!soft_ptt_enabled)
        return;
    pressed.add(input);
    if (use_ptt)
        activate_mic_soft();
}

function input_released(input) {
    if (!pressed.delete(input))
        return; // not pressed, or lost since
    if (!use_ptt)
        toggle_mic_soft();
    else if (pressed.size === 0)
        release_mic_soft();
}

// The input is gone, or its release will not be told: what it holds open is
// closed. No release: nothing is toggled.
function input_lost(input) {
    if (pressed.delete(input) && use_ptt && pressed.size === 0)
        release_mic_soft();
}

function all_inputs_lost() {
    if (use_ptt)
        release_all();
}

function release_all() {
    pressed.clear();
    release_mic_soft();
}

function toggle_mic_soft() {
    if (soft_mic_active)
        release_mic_soft();
    else
        activate_mic_soft();
}

let soft_mic_seq = 0;

async function activate_mic_soft() {
    if (soft_ptt_enabled && !soft_mic_active) {
        soft_mic_active = true;
        const seq = ++soft_mic_seq;
        if (ov_WebRTC_Client.local_stream()){
            await ov_Connection.sleep(config.DELAY_STREAM_UNMUTE);
            if (!soft_mic_active || seq !== soft_mic_seq)
                return;
            ov_WebRTC_Client.mute_outbound_stream(false);
        }
        if (!soft_mic_active || seq !== soft_mic_seq)
            return;
        set_talking(true);
    }
}

function release_mic_soft() {
    soft_mic_seq++;
    if (soft_ptt_enabled && soft_mic_active) {
        soft_mic_active = false;
        if (ov_WebRTC_Client.local_stream())
            ov_WebRTC_Client.mute_outbound_stream(true);
        set_talking(false);
    }
}

//-----------------------------------------------------------------------------
// what is shown and told to the server
//-----------------------------------------------------------------------------
function set_talking(value) {
    talking = !!value;
    console.log("(vc) " + (talking ? "" : "de") + "activate audio transfer");
    show_talking();
    // (without a connection there is nobody to tell)
    if (connected)
        Loop_View.talk(is_heard());
}

function is_heard() {
    const local_stream = ov_WebRTC_Client.local_stream();
    return talking && connected && !interrupted &&
        !(local_stream && (local_stream.ended || local_stream.silenced));
}

function show_talking() {
    const heard = is_heard();
    for (const element of [DOM.ptt_button, DOM.mute_button, DOM.fptt_area]) {
        if (heard)
            element.classList.add(DOM.CLASS.ptt_active, "dark");
        else
            element.classList.remove(DOM.CLASS.ptt_active, "dark");
    }
    if (audio_output_indicator && soft_ptt_enabled)
        audio_output_indicator.waveform_color = heard ? "rgb(23, 142, 53)" : "rgb(127, 127, 127)";
}

// The microphone (or the way to the server) is gone, or works again: a trigger may be held meanwhile
export function microphone_changed() {
    show_talking();
    if (connected && talking)
        Loop_View.talk(is_heard());
}

// The microphone follows the inputs without a connection as well: once it is
// back, a trigger still held is shown again. The server is told by the loops,
// which join again (update_loop_state of loop_view.js).
export function set_connected(value) {
    connected = !!value;
    interrupted = false;
    Loop_View.set_interrupted(false);
    show_talking();
}

// The media connection does not answer, it may come back by itself. The loops
// stay joined: who is there is told that we are not heard, and once we are.
// @returns false without a connection to the server, which tells more
export function set_interrupted(value) {
    if (!connected)
        return false;
    if (interrupted !== !!value) {
        interrupted = !!value;
        Loop_View.set_interrupted(interrupted);
        microphone_changed();
    }
    return true;
}

export function enable_PTT_button(value) {
    if (!value) {
        if (use_ptt && pressed.size > 0)
            release_all(); // a press of PTT is no first half of a toggle
        use_ptt = false;
        DOM.ptt_button.classList.add("removed");
        DOM.mute_button.classList.remove("removed");
    } else {
        use_ptt = true;
        DOM.mute_button.classList.add("removed");
        DOM.ptt_button.classList.remove("removed");
        release_all();
    }
}

export function enable_FPTT_Button(value) {
    if (!value)
        DOM.fptt_wrapper.classList.add("removed");
    else {
        DOM.fptt_wrapper.classList.remove("removed");
        DOM.fptt_checkbox.checked = false;
    }
}

export function enable_mouse_middle_click(value) {
    mouse_middle_click = value;
}

export function enable_key_press(value) {
    key_press = value;
}

// Secure voice PTT: the microphone is always open, its hardware mutes it
export function hardware_mutes() {
    return !soft_ptt_enabled;
}

export function enable_soft_PTT_button(value) {
    DOM.ptt_button.disabled = !value;
    DOM.mute_button.disabled = !value;
    pressed.clear();
    Loop_View.set_hardware_mutes(!value);
    if (value) {
        if (!soft_ptt_enabled) {
            // the hardware muted until now, the stream itself is open
            soft_ptt_enabled = true;
            soft_mic_active = true;
        }
        release_mic_soft();
        if (ov_WebRTC_Client.local_stream())
            ov_WebRTC_Client.local_stream().stop_activity_analyses();
    } else {
        soft_ptt_enabled = false;
        soft_mic_active = false;
        soft_mic_seq++;
        if (ov_WebRTC_Client.local_stream()) {
            ov_WebRTC_Client.mute_outbound_stream(false);
            ov_WebRTC_Client.local_stream().start_activity_analyses();
        }
    }
}

let setups = 0;

export async function setup_pages() {
    const present = ++setups; // (once more meanwhile: each page had two buttons)
    let number = (Loop_View.pages || []).length;
    DOM.loop_pagination.onchange = null; // (not for the page which is shown anyway)
    DOM.loop_pagination.clear();
    for (let i = 0; i < number; i++) {
        await DOM.loop_pagination.add_item("page_" + i, i + 1, i);
        if (present !== setups)
            return;
    }

    let page = await Loop_View.show_page();
    if (present !== setups)
        return;
    DOM.loop_pagination.value = page;

    DOM.loop_pagination.onchange = () => {
        if (DOM.loop_pagination.value !== undefined)
            Loop_View.show_page(DOM.loop_pagination.value);
    };
}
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
    @file           settings_slider.js

    @ingroup        vocs

    @brief          handel display of settings slider with admin options
    	
    ---------------------------------------------------------------------------
*/
import { config } from "/lib/ov_config.js";


import * as PTT_Bar from "./ptt_bar.js";
import * as Audio_Settings from "./audio_settings.js";

import ov_Dialog from "/components/dialog/dialog.js";

const DOM = {};

export async function init() {
    DOM.menu_button = document.getElementById("open_menu_button");
    DOM.slider_button = document.getElementById("open_settings_button");

    DOM.slider = document.getElementById("settings_slider");

    DOM.multi_talk_checkbox = document.getElementById("multi_talk_checkbox");
    DOM.mute_hardware_checkbox = document.getElementById("hardware_checkbox");
    DOM.mute_browser_options = document.getElementById("ptt_mute_options");
    DOM.ptt_checkbox = document.getElementById("ptt_checkbox");
    DOM.fptt_checkbox = document.getElementById("fullscreen_checkbox");
    DOM.mute_key_checkbox = document.getElementById("key_checkbox");
    DOM.mute_mousewheel_checkbox = document.getElementById("mousewheel_checkbox");
    DOM.add_HID = document.getElementById("add_HID");
    DOM.hid_list = document.getElementById("hid_devices");

    hide_slider();

    DOM.slider_button.addEventListener("click", function () {
        if (!DOM.slider.open)
            DOM.slider.show();
        else
            hide_slider();
    });
    DOM.menu_button.addEventListener("click", hide_slider);

    document.getElementById("version_number").innerText = config.VERSION_NUMBER;

    //-------------------------------------------------------------------------
    // ui options
    //-------------------------------------------------------------------------
    // ptt options ------------------------------------------------------------
    DOM.mute_hardware_checkbox.checked = config.SECURE_VOICE_PTT;
    DOM.mute_hardware_checkbox.addEventListener("change", function () {
        let checked = DOM.mute_hardware_checkbox.checked;
        if (checked) {
            DOM.mute_browser_options.classList.add("removed");
            PTT_Bar.enable_mouse_middle_click(false);
            PTT_Bar.enable_key_press(false);
            PTT_Bar.enable_PTT_button(true);
            PTT_Bar.enable_FPTT_Button(false);
        } else {
            DOM.mute_browser_options.classList.remove("removed");
            PTT_Bar.enable_mouse_middle_click(DOM.mute_mousewheel_checkbox.checked);
            PTT_Bar.enable_key_press(DOM.mute_key_checkbox.checked);
            PTT_Bar.enable_PTT_button(!DOM.ptt_checkbox.checked);
            PTT_Bar.enable_FPTT_Button(DOM.fptt_checkbox.checked);
        }
        PTT_Bar.enable_soft_PTT_button(!checked);
        Audio_Settings.check_microphone(); // (which one may be used)
    });

    DOM.fptt_checkbox.checked = config.MUTE_FULLSCREEN_BUTTON;
    DOM.fptt_checkbox.addEventListener("change", function () {
        PTT_Bar.enable_FPTT_Button(DOM.fptt_checkbox.checked);
    });

    DOM.ptt_checkbox.checked = !config.PTT;
    DOM.ptt_checkbox.addEventListener("change", function () {
        PTT_Bar.enable_PTT_button(!DOM.ptt_checkbox.checked);
    });

    DOM.mute_mousewheel_checkbox.checked = config.MUTE_ON_MOUSE_MIDDLE_CLICK;
    DOM.mute_mousewheel_checkbox.addEventListener("change", function () {
        PTT_Bar.enable_mouse_middle_click(DOM.mute_mousewheel_checkbox.checked);
    });

    document.querySelector("#key_checkbox_label").textContent = config.MUTE_KEY_NAME;
    DOM.mute_key_checkbox.checked = config.MUTE_KEY;
    DOM.mute_key_checkbox.addEventListener("change", function () {
        PTT_Bar.enable_key_press(DOM.mute_key_checkbox.checked);
    });

    if (!navigator.hid)
        DOM.add_HID.disabled = true;
    DOM.add_HID.addEventListener("click", function () {
        navigator.hid.requestDevice({ filters: config.HID_FILTERS }).then((devices) => {
            if (devices && devices.length > 0) {
                window.dispatchEvent(new CustomEvent("new_hid", {
                    detail: devices[0]
                }));
            }
            update_hid_device_list();
        });
    });
    update_hid_device_list();


    if (config.SECURE_VOICE_PTT)
        DOM.mute_browser_options.classList.add("removed");
    else
        DOM.mute_browser_options.classList.remove("removed");

    const urlParams = new URLSearchParams(window.location.search);
    // a name of a key set, no text of whoever made the link
    const keyset = urlParams.get('keysetname');
    document.getElementById("keyset_name").innerText =
        (keyset && /^[\w .-]{0,40}$/.test(keyset)) ? keyset : "";
}

function update_hid_device_list() {
    if (navigator.hid)
        navigator.hid.getDevices().then((devices) => {
            const device_names = devices.map(device => {
                return device.productName || "Unknown Device";
            }).join(", ");
            DOM.hid_list.innerText = device_names ? device_names : "-";
        });
}

function hide_slider() {
    if (DOM.slider.open)
        DOM.slider.hide();
}

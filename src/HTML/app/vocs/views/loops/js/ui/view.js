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
    @file           view.js

    @ingroup        vocs

    @brief          init and load the voice client view
    	
    ---------------------------------------------------------------------------
*/
import * as Loop_View from "./loop_view.js";
import * as Menu_Slider from "./menu_slider.js";
import * as Settings_Slider from "./settings_slider.js";
import * as Audio_Settings from "./audio_settings.js";
import * as Loop_Merges from "./loop_merges.js";
import * as PTT_Bar from "./ptt_bar.js";
import { config } from "/lib/ov_config.js";

import ov_Loading from "/components/loading/loading_screen.js";
import ov_Nav from "/components/nav/nav.js";

var DOM = {

};

export async function init() {
    Loop_View.init();
    Loop_Merges.init();
    Menu_Slider.init();
    PTT_Bar.init();
    Settings_Slider.init();
    Audio_Settings.init();

    document.documentElement.className = config.COLOR_MODE;

    draw_user();

    DOM.loading_screen = document.querySelector("#loading_screen");

    DOM.loading_screen.addEventListener("loading_button_clicked", () => {
        Menu_Slider.open_slider();
    });

    if (!document.adoptedStyleSheets.includes(await ov_Nav.style_sheet))
        document.adoptedStyleSheets = [...document.adoptedStyleSheets, await ov_Nav.style_sheet];

    if(config.HIDE_PTT_MENU)
        document.getElementById("push_to_talk_menu").style.visibility = "hidden";
}

export function remove() {
    PTT_Bar.remove();
}

function draw_user() {
    Menu_Slider.redraw_user();
    Menu_Slider.redraw_roles();
}

export { talk } from "./loop_view.js";

export async function draw_loops() {
    await Loop_View.draw();
    Loop_Merges.draw(); // (not waited for: the loops can be used without)
    PTT_Bar.setup_pages();
}

// The media connection does not answer, or does again
export function indicate_interruption(value) {
    if (!PTT_Bar.set_interrupted(value))
        return; // (the notice of the lost connection stays)
    if (value)
        DOM.loading_screen.show_notice("Audio connection interrupted, nobody hears you! Waiting for it...");
    else
        DOM.loading_screen.hide_notice();
}

// No connection to the server: shown until there is one again, whatever else
// the loading screen shows and hides meanwhile
export function indicate_loading(value, message) {
    PTT_Bar.set_connected(!value);
    if (value)
        DOM.loading_screen.show_notice(message);
    else
        DOM.loading_screen.hide_notice();
}
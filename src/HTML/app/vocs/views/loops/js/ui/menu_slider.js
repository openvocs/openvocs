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
    @file           menu_slider.js

    @ingroup        vocs

    @brief          handle display of menu slider with user options

    ---------------------------------------------------------------------------
*/
import * as Loop_View from "./loop_view.js";

import * as ov_Connection from "/lib/ov_connection.js";
import * as ov_Auth from "/lib/ov_auth.js";
import { config } from "/lib/ov_config.js";

import * as ov_Web_Storage from "/lib/ov_utils/ov_web_storage.js";

import ov_Dialog from "/components/dialog/dialog.js";

const DOM = {
    CLASS: {
        working: "working",
        disconnected: "disconnected",
    }
};

export function init() {
    DOM.slider_button = document.getElementById("open_menu_button");

    DOM.slider = document.getElementById("menu_slider");
    DOM.role_select = document.getElementById("switch_role_select");
    DOM.server_status = document.getElementById("server_status");
    DOM.server_name = document.getElementById("server_name");
    DOM.logout_button = document.getElementById("logout_button");

    DOM.loading_screen = document.querySelector("#loading_screen");

    DOM.slider_button.addEventListener("click", function () {
        if (DOM.slider.open)
            close_slider();
        else
            open_slider();
    });

    DOM.role_select.addEventListener("click", async function (event) {
        if (event.target.tagName === "INPUT") {
            await Loop_View.talk(false);
            ov_Web_Storage.add_role_to_session(config.APP, ov_Connection.websocket.websocket_url, event.target.value);
            ov_Connection.reload_page(); // reload page to auto-login in new role
        }
    });

    DOM.logout_button.addEventListener("click", async function () {
        await Loop_View.talk(false);
        try {
            DOM.loading_screen.show("Saving data and logging out...");
            await ov_Auth.logout();
            DOM.loading_screen.hide();
            console.log("(vc) logged out");
            ov_Connection.reload_page();
        } catch (error) {
            console.warn("(vc) failed to log out, error:", error);
        }
    });

    document.querySelector("#page_reload_button").addEventListener("click", () => {
        ov_Connection.reload_page();
    });

    if (DOM.server_name)
        DOM.server_name.textContent = ov_Connection.server_name();
}

var interval_id;

export function open_slider() {
    redraw_server_status();
    DOM.slider.show();
    stop_redraw();
    interval_id = setInterval(() => {
        // closed in several ways: menu button, close button, backdrop
        if (DOM.slider.open)
            redraw_server_status();
        else
            stop_redraw();
    }, 500);
}

function stop_redraw() {
    clearInterval(interval_id);
    interval_id = undefined;
}

function close_slider() {
    stop_redraw();
    DOM.slider.hide();
}

export function redraw_user() {
    if (ov_Connection.user())
        DOM.slider.value = ov_Connection.user().name;
}

export async function redraw_roles() {
    DOM.role_select.clear();
    const user = ov_Connection.user();
    if (user && user.roles) {
        for (let role of user.roles.values) {
            if (role.id !== "admin") {
                let name = role.name;
                if (!name)
                    name = role.id;
                await DOM.role_select.add_item(role.dom_id, name, role.id);
            }
        }
        DOM.role_select.value = user.role;
    }
}

function redraw_server_status() {
    const ws = ov_Connection.websocket;
    if (!DOM.server_status || !ws)
        return;
    if (!ws.authorized) {
        DOM.server_status.classList.remove(DOM.CLASS.working);
        DOM.server_status.classList.add(DOM.CLASS.disconnected);
    } else if (ws.server_error) {
        DOM.server_status.classList.add(DOM.CLASS.working);
        DOM.server_status.classList.remove(DOM.CLASS.disconnected);
    } else {
        DOM.server_status.classList.remove(DOM.CLASS.working);
        DOM.server_status.classList.remove(DOM.CLASS.disconnected);
    }
}

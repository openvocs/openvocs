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
    @file           auth.js

    @ingroup        vocs/views/auth

    @brief          init and load auth view

    ---------------------------------------------------------------------------
*/
import * as ov_Connection from "/lib/ov_connection.js";
import * as ov_Auth from "/lib/ov_auth.js";
import { config } from "/lib/ov_config.js";
import * as View from "./view.js";

export const VIEW_ID = "authentication_authorization";
var view_container;

export async function render(container) {
    view_container = container;
    // (both, or nothing: a part of it was taken for the view)
    const parts = [await loadCSS(), await loadHtml()];
    view_container.replaceChildren(...parts);

    ov_Connection.on_disconnect(disconnect_handler);

    let authenticated = Boolean(ov_Connection.websocket && ov_Connection.websocket.authenticated);
    View.init(VIEW_ID, authenticated);

    console.log("(auth) View rendered");

    ov_Connection.addEventListener("broadcast", async (event) => {
        if (event.detail?.message?.type === "page_update") {
            if ('caches' in window) {
                try {
                    const cache_name_list = await caches.keys();
                    await Promise.all(cache_name_list.map((cache_name) => caches.delete(cache_name)));
                } catch (err) {
                    console.warn("(auth) failed to clear caches on page_update", err);
                }
            }
            ov_Connection.reload_page();
        }
    });
}

export function remove() {
    console.log("(auth) Unload view");
    ov_Connection.removeEventListeners();
    if (view_container)
        view_container.replaceChildren();
}

window.onbeforeunload = function () {
    remove();
};

async function loadHtml() {
    const response = await fetch('/app/vocs/views/auth/auth.html');
    const dom = new DOMParser().parseFromString(await response.text(), 'text/html');
    const view = dom.querySelector('.view');
    if (!view)
        throw new Error("no view received, status " + response.status);
    return view;
}

// a stylesheet of the server, no <style>: the CSP allows no inline style
async function loadCSS() {
    await fetch('/app/vocs/views/auth/auth.css'); // (in the cache before it is linked)
    const style = document.createElement('link');
    style.rel = 'stylesheet';
    style.href = '/app/vocs/views/auth/auth.css';
    return style;
}

let disconnects = 0;

async function disconnect_handler(websocket, error) {
    const latest = ++disconnects;
    console.log("(auth) Logged out");
    console.warn("(auth) Server disconnected.");
    View.display_disconnect_notice(error);

    if (error && error.code === 5000) {
        ov_Auth.connect(websocket);
        return;
    }

    await ov_Connection.sleep(config.PERS_ERROR_TIMEOUT);
    // (a later one waits as well, or somebody logged in by hand meanwhile)
    if (latest !== disconnects || websocket.authenticated)
        return;
    if (await ov_Auth.connect(websocket)) {
        View.set_message("");
        let session = websocket.session;
        if (!session) {
            View.display_authentication();
        } else {
            const res = await ov_Auth.login(session.user, session.session, websocket);
            if (!res || !res.authenticated) {
                View.display_authentication();
                if (res && res.error)
                    View.display_disconnect_notice(res.error);
            } else if (session.role && (await ov_Auth.authorize_role(session.role, websocket)).authorized) {
                // as without the interruption, e.g. the page was loaded meanwhile
                view_container.dispatchEvent(new CustomEvent("switch_view"));
            } else
                View.display_authorization();
        }
    }
}

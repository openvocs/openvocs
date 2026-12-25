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
    @file           vocs.js

    @ingroup        vocs

    @brief          init and load the voice client

    ---------------------------------------------------------------------------
*/

import * as View from "./ui/view.js";

import ov_Websocket from "/lib/ov_websocket.js";
import * as ov_Connection from "/lib/ov_connection.js";
import * as ov_WebRTC_Client from "/lib/ov_media/ov_webrtc_client.js";
import * as ov_Auth from "/lib/ov_auth.js";
import { config } from "/lib/ov_config.js";

var view_container;
var refused; // why the server gave no media connection, until this is shown

export async function render(container) {
    view_container = container;
    // (both, or nothing: a part of it was taken for the view)
    const parts = [await loadCSS(), await loadHtml()];
    view_container.replaceChildren(...parts);

    console.log("(vc) voice client loaded");

    window.addEventListener("beforeunload", function () {
        // at this point the event loop (async content) is no longer available
        // console output is displayed on reloaded page
        const ws = ov_Connection.websocket;
        const rtc = ov_WebRTC_Client.get();
        if (ws && ws.connected && rtc && rtc.is_connected) {
            View.talk(false);
            console.log("(vc) unload voice client");
        }
    });

    ov_Connection.addEventListener("broadcast", async (event) => {
        if (event.detail?.message?.type === "page_update") {
            if ('caches' in window) {
                try {
                    const cache_name_list = await caches.keys();
                    await Promise.all(cache_name_list.map((cache_name) => caches.delete(cache_name)));
                } catch (err) {
                    console.warn("(vc) failed to clear caches on page_update", err);
                }
            }
            ov_Connection.reload_page();
        }
    });

    // init app parts ---------------------------------------------------------
    const ws = ov_Connection.websocket;
    try {
        await ov_WebRTC_Client.create_local_media_stream();
        ws.log_incoming_events = config.DEBUG_LOG_INCOMING_EVENTS;
        ws.log_outgoing_events = config.DEBUG_LOG_OUTGOING_EVENTS;
        ws.resend_events_after_timeout = false;
        ov_WebRTC_Client.setup_connection(ws);

        await View.init();
        View.indicate_loading(true, "Establishing connection to server...");
    } catch (error) {
        await View.init();
        View.indicate_loading(true, "Please connect a microphone to your device and reload the page!");
        return;
    }

    ov_Connection.on_disconnect(async (websocket, error) => {
        console.error(log_prefix(websocket) + "disconnected from signaling server");

        let media = ov_WebRTC_Client.get();
        if (media && !media.disposed)
            media.disconnect();

        let message;
        if (refused)
            message = "No audio connection: " + refused + ". Trying again...";
        else if (!error)
            message = "Server closed connection. Trying to reconnect...";
        else {
            message = "Client disconnected! Trying to repair connection...\n";
            if (error.description)
                message = message + " ERROR: " + error.description;
            if (error.code)
                message = message + " CODE: " + error.code;
        }
        refused = undefined;
        View.indicate_loading(true, message);

        if (!websocket.authorized && !ov_Auth.has_valid_session(websocket)) {
            ov_Connection.reload_page();
            return;
        }

        console.log(log_prefix(websocket) + "attempt relogin after time out");
        const delay = ov_Connection.reconnect_delay(error, config.PERS_ERROR_TIMEOUT);
        if (delay > 0)
            await ov_Connection.sleep(delay);

        console.log(log_prefix(websocket) + "reconnect");
        await ov_Auth.connect(websocket);

        if (websocket.connected) {
            let session = websocket.session;
            if (session && session.role) { // auto login with session
                let result = await ov_Auth.login(session.user, session.session, websocket);
                if (websocket.authenticated)
                    result = await ov_Auth.authorize_role(session.role, websocket);
                // (lost again meanwhile: this is called once more. A page loaded
                // now would not find the server either.)
                if (websocket.authorized || !websocket.connected)
                    return;
                if (!ov_Auth.is_session_refused(result.error)) {
                    websocket.disconnect(); // (tried again after a while)
                    return;
                }
            }

            if (session && websocket.connected) {
                console.error("Incomplete or invalid session information. Clear session.");
                ov_Auth.clear_session(websocket);
            }

            ov_Connection.reload_page();
        }
    });

    ov_WebRTC_Client.on_interruption(View.indicate_interruption);
    ov_Connection.addEventListener(ov_Websocket.EVENT.AUTHORIZE_ROLE, authorization_event_handler);
    establish_media_connection(ws);
}

const authorization_event_handler = (event) => {
    if (event.detail && event.detail.error)
        return;
    establish_media_connection(event.target.websocket);
};

async function establish_media_connection(websocket) {
    if (websocket.authorized) {
        let media = ov_WebRTC_Client.get();
        if (!media || media.disposed || !media.outbound_stream)
            media = ov_WebRTC_Client.setup_connection(websocket);
        if (media && !media.is_connected)
            await media.init_media_connection();
        if (media && media.is_connected) {
            console.log(log_prefix(websocket) + "connected to server - redraw frontend");
            media.start_playback();
            View.draw_loops();
            View.indicate_loading(false);
            return;
        }
        // (closed by us: the reason is a better one to show than this)
        if (media && media.refused && media.refused.description)
            refused = media.refused.description;
    }
    websocket.disconnect();
}

async function loadHtml() {
    const response = await fetch('/app/vocs/views/loops/vocs.html');
    const dom = new DOMParser().parseFromString(await response.text(), 'text/html');
    const view = dom.querySelector(".view");
    if (!view)
        throw new Error("no view received, status " + response.status);
    return view;
}

// a stylesheet of the server, no <style>: the CSP allows no inline style
async function loadCSS() {
    await fetch('/app/vocs/views/loops/vocs.css'); // (in the cache before it is linked)
    const style = document.createElement('link');
    style.rel = 'stylesheet';
    style.href = '/app/vocs/views/loops/vocs.css';
    return style;
}

export function remove() {
    console.log("(vc) unload");
    View.remove();
    ov_Connection.removeEventListeners();
    if (view_container)
        view_container.replaceChildren();
}

function log_prefix(websocket) {
    return "(" + websocket.server_name + " vocs) ";
}

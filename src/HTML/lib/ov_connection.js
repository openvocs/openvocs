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
    @file           ov_connection.js

    @ingroup        ov_lib

    @brief          Single-server ov_Websocket connection manager.

    ---------------------------------------------------------------------------
*/

import * as ov_Web_Storage from "./ov_utils/ov_web_storage.js";
import { config } from "./ov_config.js";

export var websocket;

var disconnect_callback;
var websocket_events = [];

/**
 * Create the single signaling connection to the server serving this page
 * (wss://<host>/api unless overridden via options.url).
 *
 * @param {typeof import("./ov_websocket.js").default} ov_Websocket_cls
 * @param {{ url?: string, name?: string }} [options]
 */
export function setup_connection(ov_Websocket_cls, options = {}) {
    const previous = websocket;
    removeEventListeners();
    if (previous && (previous.connected || previous.connecting) &&
        typeof previous.disconnect === "function") {
        try {
            previous.disconnect();
        } catch (e) { }
    }

    const host = (typeof window !== "undefined" && window.location && window.location.host)
        ? window.location.host
        : "localhost";
    const websocket_address = options.url || ("wss://" + host + "/api");
    const name = options.name || host;

    let session = ov_Web_Storage.get_session(config.APP, websocket_address);
    if (!session || session.client === undefined)
        session = undefined;

    console.log("connect server '" + name + "' -> " + websocket_address);
    const ws = new ov_Websocket_cls(name, websocket_address, session);
    ws.log_incoming_events = config.DEBUG_LOG_INCOMING_EVENTS;
    ws.log_outgoing_events = config.DEBUG_LOG_OUTGOING_EVENTS;
    ws.resend_events_after_timeout = false;

    websocket = ws;

    // The error of the websocket as it is (its code, e.g. 5000), undefined
    // for a connection closed without one (e.g. by the server)
    ws.addEventListener("disconnected", (event) => {
        if (websocket === ws && disconnect_callback) {
            const detail = (event && event.detail && typeof event.detail === "object")
                ? event.detail
                : undefined;
            disconnect_callback(ws, detail);
        }
    });

    return ws;
}

/**
 * Hold the id of the client as long as this page is there. A tab which is
 * duplicated copies the sessionStorage, and the id with it.
 *
 * @param {string} client_id
 * @param {number} [timeout] milliseconds: a page which is loaded again may be
 *                           held by its former self for a moment
 * @returns {Promise<boolean>} false: another tab has it
 */
export function hold_client_id(client_id, timeout = 1000) {
    const locks = typeof navigator !== "undefined" ? navigator.locks : undefined;
    if (!locks || typeof locks.request !== "function")
        return Promise.resolve(true);

    return new Promise(resolve => {
        const controller = new AbortController();
        const timer = setTimeout(() => {
            controller.abort();
            resolve(false);
        }, timeout);
        locks.request("openvocs_client_" + client_id, { signal: controller.signal }, () => {
            clearTimeout(timer);
            resolve(true);
            return new Promise(() => { }); // until the page is gone
        }).catch(error => {
            clearTimeout(timer);
            // not allowed at all: as without locks (after the timeout it is told)
            console.warn("client id not held:", error && error.name);
            resolve(true);
        });
    });
}

export function on_disconnect(callback) { // only one callback function can be registered
    disconnect_callback = (typeof callback === "function") ? callback : undefined;
}

export function server_url() {
    return websocket ? websocket.server_url : "";
}

export function server_name() {
    return websocket ? websocket.server_name : "";
}

export function user() {
    return websocket ? websocket.user : undefined;
}

export function addEventListener(event, listener) {
    websocket_events.push({ event: event, listener: listener });
    if (websocket)
        websocket.addEventListener(event, listener);
}

export function removeEventListeners() {
    if (websocket) {
        for (let entry of websocket_events)
            websocket.removeEventListener(entry.event, entry.listener);
    }
    websocket_events = [];
}

export function reload_page() {
    if (typeof window !== "undefined" && window.location &&
        typeof window.location.reload === "function") {
        window.location.reload();
    }
}

export function sleep(time) {
    return new Promise(resolve => {
        setTimeout(resolve, time);
    });
}

/**
 * The wait before a reconnect after a disconnect: none once the session
 * expired (error 5000: a login is due at once), the timeout otherwise, a
 * clean close (no error) included - an immediate reconnect after each one
 * reconnected without pause.
 *
 * @param {{ code?: number } | undefined} error of the disconnect
 * @param {number} timeout PERS_ERROR_TIMEOUT
 * @returns {number} milliseconds to wait
 */
export function reconnect_delay(error, timeout) {
    return (error && error.code === 5000) ? 0 : timeout;
}

/**
 * fn, of which one call runs at a time: two reconnects in a row rendered a
 * view twice. A call while one runs is run once that one ended (the last of
 * such calls, with its arguments): none is lost, none runs in parallel.
 *
 * @param {Function} fn async function
 * @returns {Function} returns the promise of the call running
 */
export function one_at_a_time(fn) {
    let running = null;
    let next = null; // the arguments of the last call while one ran

    const run = (args) => {
        running = (async () => {
            try {
                return await fn(...args);
            } finally {
                running = null;
                if (next) {
                    const again = next;
                    next = null;
                    run(again).catch(error => console.error(error));
                }
            }
        })();
        return running;
    };

    return (...args) => {
        if (running) {
            next = args;
            return running;
        }
        return run(args);
    };
}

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
    @file           ov_log.js
    @author         Markus Töpfer

    @ingroup        ov_lib

    @brief          forwards whatever is written to the console to ov_cc

                    The messages are sent with the event "log" to ov_cc_vocs,
                    which passes them to ov_cc. There they are stored by host
                    and pid of the client. They are kept until some server is
                    logged in.

                    A web page can read neither the name of the host nor a pid:

                    host    parameter "host" of the URL, e.g. /app/vocs/?host=console1,
                            which is remembered. Else a random name
                            (browser-1234abcd), the same one for each start.
                    pid     random number, a new one each time the page is loaded

    ---------------------------------------------------------------------------
*/
import create_uuid from "./ov_utils/ov_uuid.js";

export const EVENT = "log";

const HOST_KEY = "ov_log_host";
const INTERVAL = 1000; // ms
const MAX_WAITING = 1000; // messages, the oldest ones are dropped

// limits of the server, see ov_vocs_api_log.c
const MAX_MESSAGES = 100;
const MAX_TEXT = 8000; // bytes
const MAX_NAME = 80; // characters
const TOO_MANY = 1002;

const LEVELS = { debug: "debug", log: "info", info: "info", warn: "warning", error: "error" };

var process; // what each message begins with
var servers;
var waiting = [];
var lost = 0;
var sending = false;

/**
 * Start to forward the console, errors nobody catches as well.
 *
 * @param {string} application
 * @param {function} websockets returns the ov_websockets, the preferred one first
 */
export function start(application, websockets) {
    if (process)
        return;

    process = { host: host_name(), pid: random(0x7fffffff) + 1, application: application };
    servers = websockets;

    for (let name in LEVELS) {
        let write = console[name].bind(console);
        console[name] = (...args) => {
            write(...args);
            add(LEVELS[name], args, caller(new Error().stack));
        };
    }

    window.addEventListener("error", (event) => {
        // (without an error: an element could not be loaded)
        add("error", [event.error || event.message], {
            file: base_name(event.filename), function: "", line: event.lineno || 0
        });
    });
    window.addEventListener("unhandledrejection", (event) => {
        add("error", ["not handled:", event.reason], caller(event.reason && event.reason.stack, 0));
    });
    window.addEventListener("pagehide", send);

    setInterval(send, INTERVAL);
}

/** JSON text without passwords, session ids and the credentials of TURN
 * servers (get_ice_servers), which are as good as passwords */
export function mask(text) {
    return text.replace(/"(password|session|credential)"\s*:\s*"(?:[^"\\]|\\.)*"/g, '"$1":"***"')
        .replace(/(a=ice-pwd:)[A-Za-z0-9+\/]+/g, "$1***");
}

//-----------------------------------------------------------------------------
// messages
//-----------------------------------------------------------------------------
function add(level, args, source) {
    waiting.push({
        uuid: create_uuid(),
        time: new Date().toISOString(),
        ...process,
        level: level,
        ...source,
        message: cut(mask(args.map(to_text).join(" ")))
    });

    while (waiting.length > MAX_WAITING) {
        waiting.shift();
        lost++;
    }
}

function to_text(value) {
    if (typeof value === "string")
        return value;
    if (value instanceof Error) {
        // the stack begins with name and message, but not in each browser
        let text = value.name + ": " + value.message;
        let stack = value.stack || "";
        return stack.startsWith(text) ? stack : text + "\n" + stack;
    }
    try {
        // (undefined, functions and the like have no JSON)
        return JSON.stringify(value) || String(value);
    } catch (error) {
        return String(value);
    }
}

function cut(text) {
    let bytes = new TextEncoder().encode(text);
    return new TextDecoder().decode(bytes.subarray(0, MAX_TEXT));
}

/* Where the message was written: the second line about a script, as the first
 * one is about this file. "at name (url:line:column)" or "name@url:line:column" */
function caller(stack, skip = 1) {
    let lines = String(stack || "").split("\n").filter(line => /:\d+:\d+\)?\s*$/.test(line));
    let line = lines[skip] || "";
    let place = line.match(/([^\/\s(@]+):(\d+):\d+\)?\s*$/);
    let name = line.match(/^\s*at (?:async )?(.+) \(/) || line.match(/^([^@]+)@/);

    return {
        file: place ? base_name(place[1]) : "",
        function: name ? name[1].slice(0, MAX_NAME) : "",
        line: place ? Number(place[2]) : 0
    };
}

function base_name(url) {
    return String(url || "").split(/[?#]/)[0].split("/").pop().slice(0, MAX_NAME);
}

//-----------------------------------------------------------------------------
// this client
//-----------------------------------------------------------------------------
function random(max) {
    return crypto.getRandomValues(new Uint32Array(1))[0] % max;
}

// The name of the console in the logs. One of the URL (?host=) is used for
// this page only: a link would else rename the console for good.
function host_name() {
    let url_host = new URLSearchParams(window.location.search).get("host");
    if (url_host)
        return url_host.slice(0, MAX_NAME);
    let host = null;
    try {
        host = localStorage.getItem(HOST_KEY);
        if (!host) {
            host = "browser-" + random(0xffffffff).toString(16).padStart(8, "0");
            localStorage.setItem(HOST_KEY, host);
        }
    } catch (error) {
        // no storage: it is another name the next time
        host = host || "browser";
    }
    return host.slice(0, MAX_NAME);
}

//-----------------------------------------------------------------------------
// send
//-----------------------------------------------------------------------------
async function send() {
    let websocket = (servers() || []).find(ws => ws && ws.authenticated);
    if (sending || !websocket)
        return;

    if (lost > 0) {
        let count = lost;
        lost = 0;
        add("warning", [count + " log messages lost: no server to send them to"], { file: "ov_log.js", function: "send", line: 0 });
    }

    if (waiting.length === 0)
        return;

    let messages = waiting.splice(0, MAX_MESSAGES);
    sending = true;
    try {
        await websocket.send_event(EVENT, { messages: messages });
    } catch (error) {
        // refused by the server: not better the next time, except for too many
        let code = error && error.error && error.error.code;
        if (!code || code === TOO_MANY)
            waiting = messages.concat(waiting);
    }
    sending = false;
}

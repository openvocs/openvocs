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
    @file           ov_config.js

    @ingroup        ov_lib

    @brief          Centralized ES-module configuration store for the OpenVOCS
                    Voice Client (single-server mode). A site may override
                    the defaults in /config_vocs.js (optional ES module).

    ---------------------------------------------------------------------------
*/

export const DEFAULT_CONFIG = Object.freeze({
    // Application & signaling ------------------------------------------------
    APP: "vocs",
    SIGNALING_REQUEST_TIMEOUT: 10000,
    PERS_ERROR_TIMEOUT: 5000,
    TEMP_ERROR_TIMEOUT: 4000,
    BROADCAST_REGISTRATION: true,

    // WebRTC / ICE -----------------------------------------------------------
    ICE_SERVERS: Object.freeze([]),
    ICE_DISCONNECTED_GRACE_MS: 10000,

    // UI options -------------------------------------------------------------
    COLOR_MODE: "dark",
    ACTIVITY_CONTENT: "display_name",
    LOOP_GRID_MIN_ROWS: 1,
    LOOP_GRID_MIN_COLUMNS: 1,
    DEFAULT_LOOP_VOLUME: "50",
    SCREEN_KEYBOARD: false,

    // Voice / PTT controls ---------------------------------------------------
    SECURE_VOICE_PTT: false,
    PTT: true,
    HIDE_PTT_MENU: false,
    DELAY_STREAM_UNMUTE: 0,
    MUTE_ON_MOUSE_MIDDLE_CLICK: true,
    MUTE_KEY: true,
    MUTE_KEY_DEF: " ",
    MUTE_KEY_NAME: "space bar",
    MUTE_FULLSCREEN_BUTTON: false,
    MULTI_TALK: false,
    HID_FILTERS: Object.freeze([]),

    // Debug options ----------------------------------------------------------
    DEBUG_LOG_INCOMING_EVENTS: false,
    DEBUG_LOG_OUTGOING_EVENTS: false,
    DEBUG_USE_MEDIA_STREAM_FROM_FILE: false,
    DEBUG_MEDIA_STREAM_FILE: "/app/vocs/resources/sounds/speaker_test.wav",

    // Build version (populated from VERSION.js if loaded) --------------------
    VERSION_NUMBER: "",
});

const KNOWN_KEYS = Object.keys(DEFAULT_CONFIG);

function clone_value(value) {
    if (Array.isArray(value))
        return value.map(clone_value);
    if (value && typeof value === "object") {
        const copy = {};
        for (const [k, v] of Object.entries(value))
            copy[k] = clone_value(v);
        return copy;
    }
    return value;
}

function build_default_state() {
    const state = {};
    for (const key of KNOWN_KEYS)
        state[key] = clone_value(DEFAULT_CONFIG[key]);
    return state;
}

/**
 * Live configuration object imported by Voice Client ES modules.
 */
export const config = build_default_state();

/**
 * Merge a partial configuration object into the active configuration.
 * Unknown keys are ignored to keep the schema well-defined.
 *
 * @param {Record<string, unknown>} overrides
 * @returns {typeof config}
 */
export function configure(overrides) {
    if (!overrides || typeof overrides !== "object")
        return config;
    for (const key of KNOWN_KEYS) {
        if (Object.prototype.hasOwnProperty.call(overrides, key) &&
            overrides[key] !== undefined) {
            config[key] = clone_value(overrides[key]);
        }
    }
    return config;
}

/**
 * Reset the active configuration back to DEFAULT_CONFIG (useful in tests).
 *
 * @returns {typeof config}
 */
export function reset_config() {
    for (const key of KNOWN_KEYS)
        config[key] = clone_value(DEFAULT_CONFIG[key]);
    return config;
}

/**
 * Load the optional site configuration: an ES module whose default export
 * is an object for configure(). A missing or broken file is logged and the
 * defaults stay (e.g. a config_vocs.js of 4.5, which set global variables).
 *
 * @param {string} url
 * @returns {Promise<boolean>} true if the file was applied
 */
export async function load_site_config(url) {
    let module;
    try {
        module = await import(url);
    } catch (error) {
        console.log("site config " + url + " not loaded, using defaults:",
            error && error.message ? error.message : error);
        return false;
    }
    const overrides = module && module.default;
    if (!overrides || typeof overrides !== "object" || Array.isArray(overrides)) {
        console.warn("site config " + url + " has no default export object, ignored");
        return false;
    }
    const unknown = Object.keys(overrides).filter(k => !KNOWN_KEYS.includes(k));
    if (unknown.length > 0)
        console.warn("site config " + url + ": unknown keys ignored: " + unknown.join(", "));
    configure(overrides);
    return true;
}

// Pick up build-time VERSION_NUMBER from auto-generated /VERSION.js if loaded.
if (typeof globalThis.VERSION_NUMBER === "string")
    config.VERSION_NUMBER = globalThis.VERSION_NUMBER;

// In a page served by a web server: apply /config_vocs.js before any module
// importing this one runs (top-level await), so values they read at load
// (e.g. ptt_bar.js) are the ones of the site. Not in headless tests.
if (/^https?:$/.test(globalThis.location?.protocol || ""))
    await load_site_config("/config_vocs.js");

export default config;

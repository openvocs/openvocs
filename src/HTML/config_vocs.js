/***
    ---------------------------------------------------------------------------

    Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
    @file           config_vocs.js

    @brief          Site settings of the Voice Client (optional).

    An ES module: its default export overrides the defaults of
    /lib/ov_config.js (DEFAULT_CONFIG lists all keys, unknown keys are
    ignored). Without this file, or if it fails to load, the defaults are
    used. Anybody who can load the page can read this file: no passwords.

    The format of 4.5 and before (global variables such as
    SIGNALING_SERVERS = [...]) is not read any more; the client always
    connects to the server of the page.

    ---------------------------------------------------------------------------
*/

export default {
    // ACTIVITY_CONTENT: "display_name",   // or "username"
    // COLOR_MODE: "dark",

    // SECURE_VOICE_PTT: false,            // e.g. hardware PTT with secure voice
    // PTT: true,                          // false: a mute/unmute button
    // MULTI_TALK: false,                  // talk in several loops at once
    // MUTE_ON_MOUSE_MIDDLE_CLICK: true,
    // MUTE_KEY: true,
    // MUTE_KEY_DEF: " ",
    // MUTE_KEY_NAME: "space bar",
    // MUTE_FULLSCREEN_BUTTON: false,
    // SCREEN_KEYBOARD: false,

    // STUN/TURN servers if the vocs hands out no TURN credentials ("turn"
    // of ov_cc_vocs). A STUN server of a third party learns the address of
    // each console.
    // ICE_SERVERS: [{ urls: "stun:stun.example.org:3478" }],
};

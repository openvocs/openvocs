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
    @file           loop_view.js

    @ingroup        vocs

    @brief          handel display of loops

    ---------------------------------------------------------------------------
*/
import ov_Websocket from "/lib/ov_websocket.js";
import * as ov_Connection from "/lib/ov_connection.js";
import * as ov_WebRTC_Client from "/lib/ov_media/ov_webrtc_client.js";
import * as ov_Vocs from "/lib/ov_vocs.js";
import * as ov_DB from "/lib/ov_db.js";
import { config } from "/lib/ov_config.js";

import ov_Loop_Pages from "/components/loops/pages/loop_pages.js";
import ov_Loop from "/components/loops/loop/loop.js";

//-----------------------------------------------------------------------------
// Enum for loop layout options
//-----------------------------------------------------------------------------
// export const LAYOUT = {
//     GRID: "grid",
//     AUTO: "auto",
//     LIST: "list"
// }

//-----------------------------------------------------------------------------
// init
//-----------------------------------------------------------------------------
const DOM = {};

export var pages;
export var role_loops = {}; // id -> data, all loops of the role
var current_talk_loop;
var loop_settings;

export async function init() {
    DOM.loops = document.getElementById("loops");

    DOM.loading_screen = document.querySelector("#loading_screen");

    DOM.loop_pagination = document.getElementById("pagination");

    DOM.loops.addEventListener("state_change", (event) => {
        // (the page is left already: the loop was joined and not shown. While the
        // loops are drawn again theirs are asked for, after the states of the DB)
        if (drawing || !is_shown(event.detail.loop.loop_id))
            return;
        if (!is_unfinished())
            remember_page();
        update_loop_state(event.detail.loop, event.detail.new_state);
    });

    DOM.loops.addEventListener("volume_change", async (event) => {
        show_loading("Updating loop volume...");
        try {
            const loop = event.detail.loop;
            const response = await ov_Vocs.switch_loop_volume(loop.loop_id, parseInt(event.detail.value));
            const known = role_loops && role_loops[loop.loop_id];
            if (response) {
                loop.volume = response.volume;
                if (known)
                    known.volume = response.volume;
            } else if (known && known.volume !== undefined)
                loop.volume = known.volume; // refused: the slider shows it already
        } finally {
            hide_loading();
        }
    });

    ov_Connection.addEventListener(ov_Vocs.EVENT.SWITCH_LOOP_STATE, handle_switch_loop_state);
    ov_Connection.addEventListener(ov_Vocs.EVENT.TALKING, handle_talk_in_loop);
    ov_Connection.addEventListener(ov_Vocs.EVENT.SWITCH_LOOP_VOLUME, handle_volume_change);
    ov_Connection.addEventListener(ov_Vocs.EVENT.VAD, handle_vad_in_loop);
    ov_Connection.addEventListener(ov_Websocket.EVENT.UPDATE_USER_SETTINGS, handle_settings);
}

//-----------------------------------------------------------------------------
// loading screen: hidden once the last one who showed it is done
//-----------------------------------------------------------------------------
let loading = 0;

function show_loading(message) {
    loading++;
    DOM.loading_screen.show(message);
}

function hide_loading() {
    loading--;
    if (loading === 0)
        DOM.loading_screen.hide();
}

//-----------------------------------------------------------------------------
// draw
//-----------------------------------------------------------------------------
let drawing; // the last draw(), until the states wanted are asked for: { end, ended }

export async function draw() {
    let asked = [];
    const present = { told: new Map() }; // what another client of the user did meanwhile
    present.ended = new Promise(resolve => { present.end = resolve; });
    if (drawing)
        drawing.end(); // (who waits for it waits for this one)
    drawing = present;
    try {
        asked = await draw_loops(present);
    } finally {
        if (drawing === present)
            drawing = undefined;
        present.end();
    }
    await Promise.allSettled(asked);

    if (loading === 0)
        DOM.loading_screen.hide();
}

// Drawn once more meanwhile: that one goes on, this one would put its elements next
// to the ones of it.
// @returns the requests for the loops of the page
async function draw_loops(present) {
    current_talk_loop = undefined;
    changes_told.clear(); // (some may have been missed)

    let loops_data = await ov_DB.collect_loops();
    if (drawing !== present)
        return [];
    // The connection is lost again: the pages stay, to be drawn once it is back.
    // Without loops the page would be stored as one without any.
    if (!loops_data && !ov_Connection.websocket.authorized && pages && pages.length > 0)
        return [];
    // Not told, though connected: an empty page, and nobody asked for it again
    if (loops_data === false && ov_Connection.websocket.authorized) {
        ov_Connection.websocket.disconnect();
        return [];
    }
    role_loops = loops_data || {};

    let settings = await ov_DB.collect_keyset_layout(ov_Connection.user().project);
    if (drawing !== present)
        return [];

    await DOM.loops.draw(loops_data, settings, ov_Connection.server_name());
    if (drawing !== present)
        return [];

    const drawn = DOM.loops.pages || [];
    const user_settings = await ov_DB.collect_user_settings();
    if (drawing !== present)
        return [];
    take_settings(user_settings);
    pages = drawn;
    if (drawn.length === 0)
        return [];
    // The connection is lost again, and nothing is known: drawn once it is back. A
    // page changed until then would be stored without its loops.
    if (user_settings === false && !ov_Connection.websocket.authorized && !is_unfinished())
        return [];

    let shown = is_unfinished() ? unfinished : undefined;
    if (!shown) {
        // (not told: the ones known before)
        const page = stored_page(user_settings === false ? loop_settings : user_settings, drawn.length);
        const wanted = new Map(drawn[page].values.map(loop => [loop.loop_id, loop.state]));
        shown = { ...present_user(), page: page, settings: undefined, wanted: wanted, lost: new Set() };
        // (kept if the settings were not told: the page to be shown is this one)
        unfinished = loops_data ? shown : undefined;
    }
    shown.done = false; // (its page is not stored before the change which follows)
    shown.lost.clear(); // (asked for again)
    const page_shown = drawn[valid_page(shown.page, drawn.length)];
    const wanted = shown.wanted;

    let promises = [];
    for (let page of pages) {
        for (let loop of page.values) {
            // The state of the DB is the one which is asked for. The server may
            // refuse it: not joined until it answers.
            const id = loop.loop_id;
            const state = allowed_state(loop, present.told.get(id) || wanted.get(id) || loop.state);
            loop.state = ov_Loop.STATE.NONE;
            // The DB may have loops of another page, if the connection was lost
            // while the page was changed: nobody would see that they are joined
            // (once, also if it is on another page as well)
            if (page === page_shown)
                promises.push(update_loop_state(loop, state));
        }
    }
    return promises;
}

// export function resize(settings) {
//     if (DOM.loops)
//         DOM.loops.resize(settings);
// }

// ----------------------------------------------------------------------------
// handel incoming events from server (server or peer messages)
// ----------------------------------------------------------------------------
async function handle_switch_loop_state(event) {
    const detail = event && event.detail;
    if (!detail || detail.error || !detail.message || !detail.sender)
        return;
    const msg = detail.message;
    const participants_count = Array.isArray(msg.participants) ? msg.participants.length : 0;
    // (of this client as well: the others follow it)
    const is_echo = detail.sender.message_type === ov_Websocket.MESSAGE_TYPE.USER_BROADCAST &&
        !!detail.sender.client && msg.role === ov_Connection.user().role &&
        is_echo_of_change(msg.loop, msg.state, detail.sender.client);

    // a client whose connection was lost does not tell that it stopped talking
    if (Array.isArray(msg.participants))
        remove_absent_speakers(msg.loop, msg.participants);

    if (detail.sender.client !== ov_Connection.websocket.client_id) { //peer message
        let success = false;
        let is_first = true; // (a loop on several pages is asked for once)
        if (pages)
            // the page shown first
            for (let page of [...pages].sort((a, b) => !!b.active - !!a.active)) {
                let loop = page.find(msg.loop);
                if (loop) {
                    const first = is_first;
                    is_first = false;
                    success = true;
                    // Nobody asked for it: the server did it, e.g. as the right was
                    // taken away. To ask for it again would be refused.
                    if (detail.sender.message_type === ov_Websocket.MESSAGE_TYPE.USER_BROADCAST &&
                        !detail.sender.client) {
                        if (msg.role === ov_Connection.user().role) {
                            if (!first)
                                continue;
                            // (on all pages, before anything is asked for)
                            for (const each of on_all_pages(loop))
                                apply_loop_state(each, msg);
                            // joined again, e.g. with another group: the others
                            // were told that we are gone
                            if (loop.state !== ov_Loop.STATE.NONE && !drawing && !is_shown(msg.loop)) {
                                // the page was changed meanwhile, as it was not joined
                                await update_loop_state(loop, ov_Loop.STATE.NONE);
                            } else if (loop.state === ov_Loop.STATE.TALK && !config.MULTI_TALK &&
                                current_talk_loop && current_talk_loop.loop_id !== msg.loop) {
                                // the user talks in another one meanwhile
                                await update_loop_state(loop, ov_Loop.STATE.MONITOR);
                            } else if (loop.state === ov_Loop.STATE.TALK) {
                                current_talk_loop = loop;
                                if (is_mic_open())
                                    await update_activity(loop, true);
                            }
                        }
                    // if this is a user broadcast, check if we need to change state
                    } else if (detail.sender.message_type === ov_Websocket.MESSAGE_TYPE.USER_BROADCAST) {
                        // Another client of the user, which may show another page:
                        // a loop which is not shown here is not joined
                        if (msg.role === ov_Connection.user().role &&
                            (drawing || (msg.state !== ov_Loop.STATE.NONE && !is_shown(msg.loop)))) {
                            if (drawing && !is_echo) // (the DB may have been read before)
                                drawing.told.set(msg.loop, msg.state);
                            loop.participants = participants_count;
                        } else if (msg.role === ov_Connection.user().role && !is_echo && first &&
                            !requests.get(msg.loop)?.own && wanted_state(loop) !== msg.state) {
                            // (own: it is told after this one, and the other client follows)
                            if (success)
                                success = await update_loop_state(loop, msg.state, true);
                            console.log("sync loop state");
                        }
                    } else if (Array.isArray(msg.participants)) { // otherwise only update participants
                        loop.participants = participants_count;
                        // who listens does not talk, e.g. joined again after a lost connection
                        if (msg.state === ov_Loop.STATE.MONITOR && loop.is_active_speaker(detail.sender.client)) {
                            loop.remove_active_speaker(detail.sender.client);
                            show_loop_activity(msg.loop, false);
                        }
                    }
                }
            }
        if (!success)
            console.error("loop " + msg.loop + " not found, failed to switch state");
    } else {
        // The end of a former connection of this client, which the server noticed
        // after the present one joined: the state is the one of the latter.
        const former = detail.sender.message_type === ov_Websocket.MESSAGE_TYPE.LOOP_BROADCAST &&
            msg.state === ov_Loop.STATE.NONE && Array.isArray(msg.participants) &&
            msg.participants.some(participant => participant.client === detail.sender.client);

        // The same for its talk: who joined it once more is the present one, and is
        // told a change of its own as an answer or for the user
        const is_former = former || (msg.state === ov_Loop.STATE.MONITOR &&
            detail.sender.message_type === ov_Websocket.MESSAGE_TYPE.LOOP_BROADCAST);

        let late; // the answer was not waited for any longer, and is told now
        if (pages)
            for (let page of [...pages].sort((a, b) => !!b.active - !!a.active)) {
                let loop = page.find(msg.loop);
                // (on each page: only the one which was clicked knows it)
                if (loop && !former && msg.state !== ov_Loop.STATE.TALK &&
                    !(is_former && loop.state === ov_Loop.STATE.TALK))
                    loop.remove_active_speaker(detail.sender.client);
                if (loop && loop.state !== msg.state) {
                    if (!former && !(is_former && loop.state === ov_Loop.STATE.TALK)) {
                        loop.state = msg.state;
                        late = late || loop;
                    }
                    if (Array.isArray(msg.participants))
                        loop.participants = participants_count;
                }
            }
        if (late && late.state !== ov_Loop.STATE.TALK && current_talk_loop?.loop_id === msg.loop)
            current_talk_loop = undefined;
        if (late && !drawing && !requests.has(msg.loop)) {
            if (late.state !== ov_Loop.STATE.NONE && !is_shown(msg.loop)) {
                await update_loop_state(late, ov_Loop.STATE.NONE);
            } else {
                take_talk(late);
                if (current_talk_loop === late && is_mic_open())
                    await update_activity(late, true);
            }
        }
    }
}

function remove_absent_speakers(loop_id, participants) {
    let removed = false;
    for (let page of pages || []) {
        let loop = page.find(loop_id);
        if (loop && loop.remove_absent_speakers(participants))
            removed = true;
    }
    if (removed)
        show_loop_activity(loop_id, false);
}

function handle_volume_change(event) {
    const detail = event && event.detail;
    if (!detail || detail.error || !detail.message || !detail.sender)
        return;
    const msg = detail.message;
    if (pages && detail.sender.message_type === ov_Websocket.MESSAGE_TYPE.USER_BROADCAST &&
        msg.role === ov_Connection.user().role) {
        // volume update already applied on server side, we only need a visual update
        for (let page of pages) {
            let loop = page.find(msg.loop);
            if (loop && loop.volume !== msg.volume)
                loop.volume = msg.volume;
        }
        if (role_loops && role_loops[msg.loop])
            role_loops[msg.loop].volume = msg.volume;
    }
}

function handle_talk_in_loop(event) {
    const detail = event && event.detail;
    if (!detail || detail.error || !detail.message)
        return;
    const msg = detail.message;
    // the end of a former connection of this client: the present one talks
    if (!msg.state && msg.client === ov_Connection.websocket.client_id && is_mic_open() &&
        (pages || []).some(page => page.find(msg.loop)?.state === ov_Loop.STATE.TALK))
        return;
    if (pages) {
        // we only need a visual update
        for (let page of pages) {
            let loop = page.find(msg.loop);
            if (loop) {
                if (msg.user || msg.role) {
                    if (msg.state)
                        loop.add_active_speaker(msg.client, msg);
                    else
                        loop.remove_active_speaker(msg.client);
                }
            }
        }
    }
    show_loop_activity(msg.loop, msg.state);
}

function handle_vad_in_loop(event) {
    const detail = event && event.detail;
    if (!detail || detail.error || !detail.message)
        return;
    const msg = detail.message;
    if (pages) {
        // we only need a visual update
        for (let page of pages) {
            let loop = page.find(msg.loop);
            if (loop)
                loop.vad(msg.on);
        }
    }
    show_loop_activity(msg.loop, msg.on);
}

function show_loop_activity(loop_id, state) {
    // we only need a visual update
    const current_page = (pages || [])[DOM.loop_pagination.value];
    for (const [index, page] of (pages || []).entries()) {
        if (!page.has(loop_id))
            continue;
        if (!state) {
            // (also of the page shown: it may be highlighted since before)
            if (!page.values.some(loop => loop.is_highlighted))
                DOM.loop_pagination.highlight("page_" + index, false);
        } else if (!page.active && !(current_page && current_page.has(loop_id)))
            DOM.loop_pagination.highlight("page_" + index, true);
    }
}

//-----------------------------------------------------------------------------
// state switch mechanics
//-----------------------------------------------------------------------------
var hardware_mutes = false;
var interrupted = false;

// No audio reaches the server at the moment, whether the microphone is open or not
export function set_interrupted(value) {
    interrupted = !!value;
}

// Secure voice PTT: the stream is always open, its signal tells whether the
// hardware lets the voice through
export function set_hardware_mutes(value) {
    hardware_mutes = !!value;
}

function is_mic_open() {
    if (interrupted)
        return false;
    const local_stream = ov_WebRTC_Client.local_stream();
    if (!local_stream)
        return true;
    if (local_stream.mute || local_stream.ended || local_stream.silenced)
        return false;
    return !hardware_mutes || !!local_stream.current_activity;
}

// Never more than the role may do: the state wanted is a former one, which the
// server refuses as a whole
function allowed_state(loop, state) {
    return (state === ov_Loop.STATE.TALK && loop.permission === ov_Loop.STATE.MONITOR) ?
        ov_Loop.STATE.MONITOR : state;
}

// The elements of a loop: it may be on several pages
function on_all_pages(loop) {
    return new Set([loop, ...(pages || []).map(page => page.find(loop.loop_id)).filter(Boolean)]);
}

// The state of a loop as the server tells it
function apply_loop_state(loop, data) {
    loop.state = data.state;

    if (loop.state !== ov_Loop.STATE.TALK) {
        if (current_talk_loop && current_talk_loop.loop_id === loop.loop_id)
            current_talk_loop = null;
        loop.remove_active_speaker(ov_Connection.websocket.client_id);
    }

    loop.participants = Array.isArray(data.participants) ? data.participants.length : 0;
}

// An error tells the state of the loop as well if the change failed halfway
function told_state(loop, response) {
    return response.loop === loop.loop_id && Array.isArray(response.participants) &&
        ov_Loop.validate_state(response.state);
}

// Clients of one user and role follow each other, and each one tells what it did.
// Who follows is late: taken for a change of its own, two clients switched a loop
// for ever. All of them are told the changes in the same order, with the client:
// one which tells a state it was told by another one before only followed.
const CHANGE_KEPT_MS = 10000;
// Who follows a change does so within this time, once the next one was told. Later
// it is a change of its own: it did not follow, as it showed another page.
const FOLLOWED_MS = 5000;
const changes_told = new Map(); // loop id -> [{ state, time, clients: who has it }]

function is_echo_of_change(loop_id, state, client) {
    const now = Date.now();
    const changes = (changes_told.get(loop_id) || []).filter(change =>
        Math.abs(now - change.time) < CHANGE_KEPT_MS);
    changes_told.set(loop_id, changes);

    const found = changes.findIndex((change, i) => change.state === state && !change.clients.has(client) &&
        (i === changes.length - 1 || Math.abs(now - changes[i + 1].time) < FOLLOWED_MS));
    // (those before are done as well: it does one after the other)
    changes.slice(0, found < 0 ? changes.length : found + 1).forEach(change => change.clients.add(client));
    if (found >= 0)
        return true;

    changes.push({ state: state, time: now, clients: new Set([client]) });
    return false;
}

// follows: another client of the user did it, else it is asked for here
export async function update_loop_state(loop, new_state, follows = false) {
    const id = loop.loop_id;
    const page = unfinished;
    const lowered = [];
    if (page && page.wanted.has(id)) {
        // of two in talk the last one stays
        if (new_state === ov_Loop.STATE.TALK && !config.MULTI_TALK)
            for (const [other, state] of page.wanted)
                if (state === ov_Loop.STATE.TALK && other !== id) {
                    page.wanted.set(other, ov_Loop.STATE.MONITOR);
                    lowered.push(other);
                }
        page.wanted.set(id, new_state);
    }
    if (new_state === ov_Loop.STATE.TALK)
        talk_asked.set(id, ++talks_asked);

    // one after the other: they overtook each other, as the end of talking is
    // told first
    const former = requests.get(id);
    const request = { state: new_state, own: !follows || !!former?.own };
    requests.set(id, request);
    request.done = former ? former.done.catch(() => {}).then(() => change_loop_state(loop, new_state, request)) :
        change_loop_state(loop, new_state, request);

    show_loading("Updating loop state...");
    try {
        return await request.done;
    } finally {
        if (request.answered && new_state === ov_Loop.STATE.TALK && loop.state !== ov_Loop.STATE.TALK)
            // refused: the one before is in talk still
            for (const other of lowered)
                if (!requests.has(other) && page.wanted.get(other) === ov_Loop.STATE.MONITOR &&
                    pages.some(shown => shown.find(other)?.state === ov_Loop.STATE.TALK))
                    page.wanted.set(other, ov_Loop.STATE.TALK);
        if (page && page.wanted.has(id)) {
            // (without an answer nobody knows: asked for again after a reconnect)
            if (request.answered)
                page.lost.delete(id);
            else
                page.lost.add(id);
        }
        if (requests.get(id) === request) {
            requests.delete(id);
            // refused: it is what the server told
            if (request.answered && page && page.done && page.wanted.has(id))
                page.wanted.set(id, loop.state);
        }
        if (request.answered)
            forget_page(page);
        hide_loading();
    }
}

const requests = new Map(); // loop id -> the last one which is not answered
const talk_asked = new Map(); // loop id -> number of the last request to talk
let talks_asked = 0;
let talk_done = 0; // number of the last one which was in talk

// What was asked for last, whether it is answered or not
function wanted_state(loop) {
    const request = requests.get(loop.loop_id);
    return request ? request.state : loop.state;
}

// The page which is shown, or will be once its change is done, has this loop
function is_shown(loop_id) {
    return is_unfinished() ? unfinished.wanted.has(loop_id) :
        (pages || []).some(page => page.active && page.has(loop_id));
}

// The only one in talk from now on, unless something else is asked for already
function take_talk(loop) {
    if (loop.state !== ov_Loop.STATE.TALK || wanted_state(loop) !== ov_Loop.STATE.TALK)
        return;
    // Another one was asked for later and was in talk, whether it is still or not
    if (!config.MULTI_TALK && talk_asked.get(loop.loop_id) < talk_done) {
        update_loop_state(loop, ov_Loop.STATE.MONITOR);
        return;
    }
    if (!config.MULTI_TALK && current_talk_loop && current_talk_loop.loop_id !== loop.loop_id) {
        const other = current_talk_loop;
        // whichever is answered first: the one asked for last stays
        if (other.state === ov_Loop.STATE.TALK && wanted_state(other) === ov_Loop.STATE.TALK &&
            talk_asked.get(other.loop_id) > talk_asked.get(loop.loop_id)) {
            update_loop_state(loop, ov_Loop.STATE.MONITOR);
            return;
        }
        // (not if it is left meanwhile: that joined it again)
        if (wanted_state(other) !== ov_Loop.STATE.NONE)
            update_loop_state(other, ov_Loop.STATE.MONITOR);
    }
    current_talk_loop = loop;
    talk_done = Math.max(talk_done, talk_asked.get(loop.loop_id) || 0);
}

async function change_loop_state(loop, new_state, request) {
    const was_talk = loop.state === ov_Loop.STATE.TALK;
    const was_open = is_mic_open();
    let known = false;

    const apply = (answer, error) => {
        // an error which tells no state changed nothing: state and participants
        // stay as they are
        known = !error || told_state(loop, answer);
        request.own = false; // (told already: another client which changes it now is followed)
        if (!known)
            return;

        for (const each of on_all_pages(loop))
            apply_loop_state(each, answer);
        take_talk(loop);
    };

    const own = request.own;
    let response = await ov_Vocs.switch_loop_state(loop.loop_id, loop.state, new_state, was_open,
        undefined, apply);

    // The right to talk was taken away since the loops were drawn: to listen may
    // be allowed still
    if (response.error && response.answered && new_state === ov_Loop.STATE.TALK &&
        loop.state === ov_Loop.STATE.NONE && requests.get(loop.loop_id) === request) {
        request.state = new_state = ov_Loop.STATE.MONITOR;
        request.own = own;
        response = await ov_Vocs.switch_loop_state(loop.loop_id, loop.state, new_state, false,
            undefined, apply);
    }
    // Not lowered: once more, else two are in talk
    if (response.error && response.answered && new_state !== ov_Loop.STATE.TALK && !config.MULTI_TALK &&
        loop.state === ov_Loop.STATE.TALK && current_talk_loop && current_talk_loop.loop_id !== loop.loop_id &&
        requests.get(loop.loop_id) === request)
        response = await ov_Vocs.switch_loop_state(loop.loop_id, loop.state, new_state, false,
            undefined, apply);
    request.answered = response.answered;

    if (!known) // (the answer is lost, but the state was told to all)
        take_talk(loop);

    const activity = known && response.response.activity;
    if (activity) {
        if (!activity.state)
            loop.remove_active_speaker(activity.client);
        else if (loop.state === ov_Loop.STATE.TALK) // (still)
            loop.add_active_speaker(activity.client, activity);
    }

    // What the server was told last: without an answer the end of talking, if any.
    // A press or a release while it answered did not reach this loop.
    const told_open = known && was_open;
    if (loop.state === ov_Loop.STATE.TALK && is_mic_open() !== told_open)
        await update_activity(loop, is_mic_open());

    return !response.error;
}

export async function talk(unmute) {
    if (pages) {
        let promises = [];
        const told = new Set(); // (once, also if it is on several pages)
        for (let page of [...pages].sort((a, b) => !!b.active - !!a.active)) {
            for (const loop of page.values) {
                if (loop.state === ov_Loop.STATE.TALK && !told.has(loop.loop_id)) {
                    told.add(loop.loop_id);
                    promises.push(update_activity(loop, unmute));
                }
            }
        }
        await Promise.allSettled(promises);
    }
}

async function update_activity(loop, unmute) {
    show_loading("Updating loop activity...");

    try {
        let response = await ov_Vocs.talk_in_loop(loop.loop_id, !!unmute);
        if (response) {
            for (const each of on_all_pages(loop)) {
                if (response.state)
                    each.add_active_speaker(response.client, response);
                else
                    each.remove_active_speaker(response.client);
            }
            return true;
        }
        return false;
    } finally {
        hide_loading();
    }
}

// The page the user had at last, the first one if there is none like that
function stored_page(settings, count) {
    const role = settings && settings.roles && settings.roles[ov_Connection.user().role];
    return valid_page(role && role.page, count);
}

function valid_page(page, count) {
    const index = Number(page);
    return Number.isInteger(index) && index >= 0 && index < count ? index : 0;
}

// Another client of the user stored the loops of a page: the ones known here would
// be shown, and stored, instead
function handle_settings(event) {
    const { message, sender, error } = event.detail || {};
    if (!error && message && message.data && sender &&
        sender.message_type === ov_Websocket.MESSAGE_TYPE.USER_BROADCAST &&
        sender.client !== ov_Connection.websocket.client_id)
        take_settings(message.data);
}

let settings_user; // whom loop_settings are of

// The settings of the server. They stay as they are if it did not tell them: the
// loops of all other pages were lost with the next change of the page
function take_settings(settings) {
    const user = ov_Connection.user().id;
    if (settings !== false || settings_user !== user)
        loop_settings = settings;
    settings_user = (loop_settings === false) ? undefined : user;
}

// What the user wants, from the begin of a change of the page or of draw() until
// the server did all of it: { user, role, page, settings, wanted: state of each
// loop of the page, done: nothing but clicks is left to be answered, lost: loops whose
// request was not answered }. If the connection is lost meanwhile the DB is of no use, it
// has each step the server did: a loop in talk is one to listen to before it is left.
let unfinished;

function present_user() {
    const user = ov_Connection.user();
    return { user: user.id, role: user.role };
}

function is_unfinished() {
    const user = present_user();
    return !!unfinished && unfinished.user === user.user && unfinished.role === user.role;
}

// A loop of the page shown is clicked: known until it is answered
function remember_page() {
    const wanted = new Map();
    for (const page of pages || [])
        if (page.active)
            for (const loop of page.values)
                wanted.set(loop.loop_id, wanted_state(loop));
    unfinished = { ...present_user(), page: DOM.loops.page_index, settings: undefined, wanted: wanted,
        lost: new Set(), done: true };
}

// The server did all of it, and the DB has it
function forget_page(page) {
    if (page && page === unfinished && page.done && page.lost.size === 0 && requests.size === 0 &&
        ov_Connection.websocket.authorized)
        unfinished = undefined;
}

let page_change = Promise.resolve(); // ends with the last change asked for
let page_changes = 0;

/**
 * One change at a time, of those which wait only the last one: a page which is
 * left while its loops are still joined kept them, in talk and not shown.
 *
 * @returns {Promise<number>} index of the page shown
 */
export function show_page(new_page) {
    // (without a page it is drawn again: one the user asked for meanwhile counts)
    const change = new_page === undefined ? page_changes : ++page_changes;
    const shown = page_change.then(() =>
        new_page === undefined || change === page_changes ? change_page(new_page) : DOM.loops.page_index);
    page_change = shown.catch(() => {}); // (told to the caller)
    return shown;
}

async function change_page(new_page) {
    show_loading("Switching Page...");
    const changes = [];
    while (drawing) // (the pages are replaced: loops of the former ones were joined)
        await drawing.ended;
    const drawn = pages;
    let told; // false: the connection is lost, though nobody noticed it yet
    try {
        if (!pages || pages.length === 0)
            return 0;

        let role = ov_Connection.user().role;
        const asked = new_page !== undefined; // by the user, else the stored one

        const resumed = is_unfinished() ? unfinished : undefined;

        if (!asked || settings_user !== ov_Connection.user().id) {
            told = await ov_DB.collect_user_settings();
            take_settings(told);
        }
        if (!asked) {
            new_page = resumed ? resumed.page : stored_page(loop_settings, pages.length);
        }
        new_page = valid_page(new_page, pages.length);

        // (kept for the next call as well, if nothing is stored yet)
        if (!loop_settings || typeof loop_settings !== "object")
            loop_settings = {};
        if (!loop_settings.roles)
            loop_settings.roles = {};
        if (!loop_settings.roles[role])
            loop_settings.roles[role] = {};
        // (those of the change which was interrupted did not reach the server)
        const changed = new Set(resumed && resumed.changed); // the pages to be stored
        if (resumed && resumed.settings)
            loop_settings.roles[role] = { ...resumed.settings, loops: ov_Vocs.merge_page_loops(
                loop_settings.roles[role].loops, resumed.settings.loops, changed) };
        let role_settings = loop_settings.roles[role];
        role_settings.page = new_page;
        if (!role_settings.loops)
            role_settings.loops = {};

        const { NONE, MONITOR, TALK } = ov_Loop.STATE;
        const target = pages[new_page];

        // The page which is left: its loops are stored as they are. (Drawn again
        // nobody left it, and the states are the ones of the DB.) That is the one of
        // a change which never came to show it: the one shown was left before, or is
        // drawn by accident, and none of its loops is joined.
        const active = resumed ? resumed.page : pages.findIndex(page => page.active);
        if (asked && pages[active]) {
            const states = role_settings.loops[active] = {};
            changed.add(active);
            for (const loop of pages[active].values) {
                const state = resumed && resumed.wanted.has(loop.loop_id) ?
                    resumed.wanted.get(loop.loop_id) : wanted_state(loop);
                if (state !== NONE)
                    states[loop.loop_id] = state;
            }
        }

        const left = new Map();
        for (const page of pages)
            for (const loop of page.values)
                if ((loop.state !== NONE || wanted_state(loop) !== NONE) && !target.has(loop.loop_id))
                    left.set(loop.loop_id, loop);

        const wanted = new Map();
        const joined = [];
        const stored = (asked && role_settings.loops[new_page]) || {};
        for (const loop of target.values) {
            const id = loop.loop_id;
            const present = wanted_state(loop);
            let state = present;
            // (interrupted: the state may be a step on the way to the one wanted)
            if (asked && resumed && resumed.wanted.has(id))
                state = allowed_state(loop, resumed.wanted.get(id));
            else if (stored[id] && (state === NONE || resumed))
                state = allowed_state(loop, stored[id]);
            else if (asked && resumed && resumed.settings && role_settings.loops[new_page])
                state = NONE; // (left before, which the server was not told)
            if (state !== present) {
                if (state === TALK && !config.MULTI_TALK && current_talk_loop && current_talk_loop.loop_id !== id &&
                    target.has(current_talk_loop.loop_id))
                    state = MONITOR;
                joined.push(loop);
            }
            wanted.set(id, state);
        }

        if (asked)
            unfinished = { ...present_user(), page: new_page, settings: role_settings, changed: changed,
                wanted: wanted, lost: new Set() };

        for (const loop of left.values()) {
            // If a loop of the new page is in talk before this is answered, this
            // one is not to be switched to monitor, which joined it again
            if (current_talk_loop && current_talk_loop.loop_id === loop.loop_id)
                current_talk_loop = undefined;
            changes.push(update_loop_state(loop, NONE));
        }
        for (const loop of joined)
            changes.push(update_loop_state(loop, wanted.get(loop.loop_id)));

        if (DOM.loops.page_index !== new_page || (resumed && resumed.settings)) {
            let settings = {};
            settings[role] = role_settings;
            told = await ov_Vocs.update_user_role_settings(settings, undefined, changed);
        }

        // drawn again meanwhile (reconnected): the change of that page follows
        if (drawn !== pages)
            return DOM.loops.page_index;

        DOM.loops.show_page(new_page);
        console.log("show page", new_page);

        // the next change has to know which loops are joined
        await Promise.allSettled(changes);

        // refused: once more, nobody sees that it is still joined
        const refused = [...left.values()].filter(loop => drawn === pages &&
            ov_Connection.websocket.authorized && loop.state !== NONE && !requests.has(loop.loop_id));
        await Promise.allSettled(refused.map(loop => update_loop_state(loop, NONE)));
        for (const loop of refused)
            if (loop.state !== NONE)
                console.error("loop " + loop.loop_id + " is still joined, the server refuses to leave it");

        if (drawn === pages && unfinished && told !== false) {
            unfinished.done = true;
            forget_page(unfinished);
        }

        return new_page;
    } finally {
        hide_loading();
    }
}
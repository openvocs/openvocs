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
    @file           loop.js

    @ingroup        components/loops/loop

    @brief          custom web component

    ---------------------------------------------------------------------------
*/
import * as CSS from "../../../css/css.js";

import ov_User from "../../../lib/ov_object_model/ov_user_model.js";
import { config } from "../../../lib/ov_config.js";

import ov_Dialog from "../../dialog/dialog.js";

export default class ov_Loop extends HTMLElement {
    // attributes
    #state;

    // properties
    #loop_id;
    #type;
    #name;
    #project;
    #permission;
    #volume;
    #highlight_color;
    #layout_page;
    #layout_row;
    #layout_column;
    #participants;
    #active_speakers;
    #links;
    #merge;

    static CONTENT = {
        ACTIVITY: "loop_activity",
        PARTICIPANTS: "loop_participants",
        PERMISSION: "loop_permission",
        LEAVE: "leave_loop",
        NAME: "loop_name",
        VOLUME: "loop_volume"
    }

    static STATE = {
        TALK: "send",
        MONITOR: "recv",
        NONE: "none"
    }

    constructor() {
        super();
        this.attachShadow({ mode: 'open' });
        this.#active_speakers = new Map();
    }

    toString() {
        return this.#loop_id;
    }

    // attributes -------------------------------------------------------------
    static get observedAttributes() {
        return ["state", "name", "permission", "color", "volume"];
    }

    attributeChangedCallback(name, oldValue, newValue) {
        if (oldValue === newValue)
            return;
        if (name === "state") {
            this.#state = newValue;
            if (this.shadowRoot.isConnected) {
                this.update_state();
            }
        }
        if (name === "name") {
            this.#name = newValue ? newValue.replace(/\\n/g, "\n") : "";
            if (this.shadowRoot.isConnected)
                this.update_name();
        }
        if (name === "permission") {
            this.#permission = newValue;
        }

        if (name === "color") {
            this.#highlight_color = newValue;
        }

        if (name === "volume") {
            this.#volume = newValue;
        }
    }

    set state(state) {
        if (ov_Loop.validate_state(state))
            this.setAttribute("state", state);
        else
            console.warn("loop: tried to set state of loop " +
                this.loop_id + " to invalid value " + state + ". Loop remains in state " +
                this.state);
    }

    get state() {
        return this.#state;
    }

    set loop_id(id) {
        this.#loop_id = id;
    }

    get loop_id() {
        return this.#loop_id;
    }

    set type(type) {
        this.#type = type;
    }

    get type() {
        return this.#type;
    }

    set name(name) {
        if (name === "undefined" || !name || name === " ")
            name = this.#loop_id;

        this.setAttribute("name", name);
    }

    get name() {
        return this.#name;
    }

    set project(project) {
        this.#project = project;
    }

    get project() {
        return this.#project;
    }

    set permission(permission) {
        this.setAttribute("permission", permission);
    }

    get permission() {
        return this.#permission;
    }

    set volume(volume) {
        this.setAttribute("volume", volume);
        let vol_slider = this.shadowRoot.querySelector("#loop_volume_input");
        if (vol_slider) 
            vol_slider.value = this.#volume;
    }

    get volume() {
        return this.#volume;
    }

    set highlight_color(color) {
        this.setAttribute("color", color);
    }

    get highlight_color() {
        return this.#highlight_color;
    }

    set layout_pos(layout_pos) {
        //this.#layout_pos = parseInt(layout_pos);
        this.#layout_page = parseInt(layout_pos.page);
        this.#layout_column = parseInt(layout_pos.column);
        this.#layout_row = parseInt(layout_pos.row);
    }

    get layout_pos() {
        return { page: this.#layout_page, column: this.#layout_column, row: this.#layout_row };
    }

    set participants(participants) {
        if (!participants)
            participants = 0;
        this.#participants = participants;
        if (this.shadowRoot.isConnected) {
            const indicator = this.shadowRoot.querySelector("#loop_participants_indicator_value");
            if (indicator)
                indicator.textContent = this.#participants;
            console.log("number of participants in loop " + this.#loop_id + " changed to " + this.#participants);
        }
    }

    get participants() {
        if (!this.#participants)
            return 0;
        return this.#participants;
    }

    add_active_speaker(key, active_speaker) {
        if (!(active_speaker instanceof ov_User)) {
            let role = active_speaker.role;
            active_speaker = ov_User.parse(active_speaker.user, active_speaker);
            active_speaker.role = role;
        }
        this.#active_speakers.set(key, active_speaker);
        this.update_active_speakers_list();

        console.log("voice activity: " + active_speaker.id + " starts speaking in loop " + this.#loop_id);
    }

    is_active_speaker(key) {
        return this.#active_speakers.has(key);
    }

    remove_active_speaker(key) {
        if (key) {
            this.#active_speakers.delete(key);
            this.update_active_speakers_list();
            console.log("voice activity: " + key + " finished speaking in loop " + this.#loop_id);
        }
    }

    // Who speaks is in the loop: the others are gone. By the id of the client, a
    // user may be there with several. True if one was removed.
    remove_absent_speakers(participants) {
        const clients = new Set(participants.map(participant => participant.client));
        const absent = [...this.#active_speakers.keys()].filter(key => !clients.has(key));
        for (const key of absent)
            this.remove_active_speaker(key);
        return absent.length > 0;
    }

    update_active_speakers_list() {
        let value;
        if (config.ACTIVITY_CONTENT === "display_name")
            value = this.active_speakers.map(participant => participant["name"]).toString();
        else
            value = this.active_speakers.map(participant => participant["id"]).toString();
        if (this.shadowRoot.isConnected) {
            const activity = this.shadowRoot.querySelector("#loop_activity");
            if (activity)
                activity.textContent = value;
        }
        this.shadowRoot.host.classList.toggle("activity", this.has_active_speakers());
    }

    vad(value) {
        this.shadowRoot.host.classList.toggle("vad", value);
    }

    // the loop this one is merged with, { name, active }, or null
    set merge(merge) {
        this.#merge = merge || null;
        this.update_merge();
    }

    get merge() {
        return this.#merge || null;
    }

    update_merge() {
        const element = this.shadowRoot.isConnected && this.shadowRoot.querySelector("#loop_merge");
        if (element) // (also shown to who does not see the icon)
            element.textContent = this.#merge ?
                (this.#merge.active ? "" : "no audio: ") + "merged with " + this.#merge.name : "";
        this.classList.toggle("merged", !!this.#merge);
        this.classList.toggle("merge_inactive", !!this.#merge && !this.#merge.active);
    }

    get is_highlighted() {
        return (this.shadowRoot.host.classList.contains("vad") || this.has_active_speakers()) && this.state !== ov_Loop.STATE.NONE;
    }

    get active_speakers() {
        return Array.from(this.#active_speakers.values());
    }

    has_active_speakers() {
        return this.#active_speakers.size > 0;
    }

    set roles(links) {
        this.#links = links;
    }

    get roles() {
        return this.#links;
    }

    // -----------------------------------------------------------------
    async connectedCallback() {
        await this.#render();

        this.setup();
    }

    setup() {
        this.update_name();
        this.participants = this.#participants;
        this.volume = this.#volume;
        this.update_state();
        this.update_merge();
        if (this.#highlight_color)
            this.highlight_color = this.#highlight_color;

        this.shadowRoot.querySelector("#join_loop").onclick = () => {
            let next_state = this.#determine_next_loop_state();
            this.dispatchEvent(new CustomEvent("state_change", {
                bubbles: true,
                composed: true,
                detail: {
                    loop: this,
                    new_state: next_state
                }
            }));
        }

        this.shadowRoot.querySelector("#leave_loop").onclick = () => {
            this.dispatchEvent(new CustomEvent("state_change", {
                bubbles: true,
                composed: true,
                detail: {
                    loop: this,
                    new_state: ov_Loop.STATE.NONE
                }
            }));
        }

        this.shadowRoot.querySelector("#loop_volume_input_container").onchange = (event) => {
            this.dispatchEvent(new CustomEvent("volume_change", {
                bubbles: true,
                composed: true,
                detail: {
                    loop: this,
                    value: event.target.value
                }
            }));
        };

        this.shadowRoot.querySelector("#loop_volume_input").oninput = (event) => {
            // only update view
            this.volume = event.target.value;
        };
    }

    update_name() {
        let element = this.shadowRoot.querySelector("#loop_name");
        let string = this.name || "";
        if (string.length > 30)
            string = string.slice(0, 30) + "...";
        if (element) {
            const parts = string.split("\n");
            const nodes = [];
            for (let i = 0; i < parts.length; i++) {
                if (i > 0)
                    nodes.push(document.createElement("br"));
                nodes.push(document.createTextNode(parts[i]));
            }
            element.replaceChildren(...nodes);
        }
    }

    update_state() {
        let leave_button = this.shadowRoot.querySelector("#leave_loop");
        let volume_button = this.shadowRoot.querySelector("#loop_volume");
        let volume_slider = this.shadowRoot.querySelector("#loop_volume_input");
        if (leave_button && volume_button) {
            console.log("state of loop " + this.#loop_id + " changed to " + this.#state);
            if (this.#state === ov_Loop.STATE.MONITOR || this.#state === ov_Loop.STATE.TALK) {
                this.shadowRoot.host.classList.add("dark");
                leave_button.disabled = false;
                volume_slider.disabled = false;
                volume_button.classList.remove("disabled");
            } else {
                this.shadowRoot.host.classList.remove("dark");
                leave_button.disabled = true;
                volume_slider.disabled = true;
                volume_button.classList.add("disabled");
            }
        }
    }

    /* if loop not joined, press loop to
     * join (monitor)
     * if in monitor mode, press loop to
     * A) switch to talk if permission allows it
     * B) leave loop otherwise
     * if in talk mode, press loop to
     * switch to monitor mode
     */
    #determine_next_loop_state() {
        let next_state;
        if (this.state == ov_Loop.STATE.NONE) {
            next_state = ov_Loop.STATE.MONITOR;
        } else if (this.state == ov_Loop.STATE.MONITOR) {
            if (this.permission == ov_Loop.STATE.MONITOR)
                next_state = ov_Loop.STATE.NONE;
            else
                next_state = ov_Loop.STATE.TALK;
        } else if (this.state == ov_Loop.STATE.TALK)
            next_state = ov_Loop.STATE.MONITOR;
        return next_state;
    }

    parse(id, json, position) {
        if (!json.hasOwnProperty("name"))
            json.name = id;

        if (!json.hasOwnProperty("state"))
            json.state = ov_Loop.STATE.NONE;

        if (!json.hasOwnProperty("permission"))
            json.permission = ov_Loop.STATE.MONITOR;

        if (!json.hasOwnProperty("volume"))
            json.volume = config.DEFAULT_LOOP_VOLUME;

        if (!position)
            position = 0;

        this.loop_id = id;
        this.type = json.type;
        this.name = json.name;
        this.project = json.project;
        this.participants = json.participants;
        this.state = json.state;
        this.permission = json.permission;
        this.volume = json.volume;

        if (json.highlight_color)
            this.highlight_color = json.highlight_color;

        if (typeof position !== "object") {
            this.layout_pos = {};
        } else {
            this.layout_pos = position;
        }
    }

    static validate_state(state) {
        if (!(state === ov_Loop.STATE.NONE || state === ov_Loop.STATE.MONITOR || state === ov_Loop.STATE.TALK))
            return false;
        return true;
    }

    async #render() {
        this.shadowRoot.adoptedStyleSheets = [await CSS.normalize_style_sheet, await CSS.ov_basic_style_sheet, await ov_Loop.style_sheet];
        this.shadowRoot.replaceChildren((await ov_Loop.template).content.cloneNode(true));
    }

    static style_sheet = CSS.fetch_style_sheet("/components/loops/loop/loop.css");
    static template = CSS.fetch_template('/components/loops/loop/loop.html');
}

customElements.define('ov-loop', ov_Loop);
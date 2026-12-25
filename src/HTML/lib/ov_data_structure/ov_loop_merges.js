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
    @file           ov_loop_merges.js

    @ingroup        ov_lib

    @brief          The merges of loops the vocs told: whatever is said in one
                    of both loops is heard in the other one as well.

    ---------------------------------------------------------------------------
*/

const PERMISSION_TALK = "send";

export default class ov_Loop_Merges {

    #revision;
    #merges;
    #enabled;
    #available;

    constructor() {
        this.reset();
    }

    // e.g. after another connect: the vocs may count from the start again
    reset() {
        this.#revision = -1;
        this.#merges = [];
        this.#enabled = false;
        this.#available = false;
    }

    // message: "loop_merges" of the vocs, always all merges. Messages may
    // overtake each other, the highest revision counts.
    // returns false if the message is none, or an old one
    update(message) {
        if (!message || !Array.isArray(message.merges))
            return false;
        const revision = Number(message.revision) || 0;
        if (revision < this.#revision)
            return false;
        this.#revision = revision;
        this.#merges = message.merges.filter(merge =>
            merge && typeof merge.id === "string" &&
            Array.isArray(merge.loops) && merge.loops.length === 2 &&
            merge.loops.every(loop => loop && loop.id));
        this.#enabled = message.enabled === true;
        this.#available = message.available === true;
        return true;
    }

    // false: the vocs has no merges
    get enabled() {
        return this.#enabled;
    }

    // false: the service which forwards the audio is gone
    get available() {
        return this.#available;
    }

    get list() {
        return this.#merges;
    }

    // audio is forwarded
    is_active(merge) {
        return this.#available && merge.active === true;
    }

    // the loop this one is merged with: { name, active }, or null
    partner_of(loop_id) {
        for (const merge of this.#merges) {
            const index = merge.loops.findIndex(loop => loop.id === loop_id);
            if (index !== -1) {
                const partner = merge.loops[1 - index];
                return { name: ov_Loop_Merges.name_of(partner), active: this.is_active(merge) };
            }
        }
        return null;
    }

    // the loops of the role ({ id: { name, permission } }) which can be merged:
    // the ones the user may talk in, and which are no part of a merge
    mergeable(loops) {
        return Object.entries(loops || {})
            .filter(([id, loop]) => loop && loop.permission === PERMISSION_TALK && !this.partner_of(id))
            .map(([id, loop]) => ({ id: id, name: ov_Loop_Merges.name_of({ id: id, name: loop.name }) }))
            .sort((a, b) => a.name.localeCompare(b.name));
    }

    // names have line breaks for the tiles
    static name_of(loop) {
        return String(loop.name || loop.id).replace(/\\n|\n/g, " ");
    }
}

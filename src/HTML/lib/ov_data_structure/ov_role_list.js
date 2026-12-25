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
    @file           ov_role_list.js
    
    @ingroup        lib

    @brief          Data structure to handel Roles

    ---------------------------------------------------------------------------
*/

import ov_Role from "../ov_object_model/ov_role_model.js";

const ADMIN_ROLE = "admin"; // of each domain and project

export default class ov_Role_List {
    #roles;

    constructor() {
        this.reset();
    }

    get values() {
        return Array.from(this.#roles.values());
    }

    add(role) {
        this.#roles.set(role.id, role);
    }

    find(id) {
        return this.#roles.get(id);
    }

    sort() {
        this.#roles = new Map([...this.#roles].sort((a, b) => {
            const pa = String(a[1].project ?? "");
            const pb = String(b[1].project ?? "");
            if (pa !== pb) return pa > pb ? 1 : -1;
            const na = String(a[1].name ?? "");
            const nb = String(b[1].name ?? "");
            return na > nb ? 1 : (nb > na ? -1 : 0);
        }));
    }

    reset() {
        this.#roles = new Map();
    }

    toString() {
        return Array.from(this.#roles.keys()).toString();
    }

    get length() {
        return this.#roles.size;
    }

    static parse(json) {
        let roles = new this();
        if (!json || typeof json !== "object")
            return roles;
        for (let id of Object.keys(json)) {
            let role = ov_Role.parse(id, json[id]);
            // Without a layout the loops are placed one after the other. The
            // role of the admins grants no loop.
            if (role.has_layout || id !== ADMIN_ROLE)
                roles.add(role);
        }
        return roles;
    }
}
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
    @file           ov_web_storage.js

    @ingroup        ov_lib

    @brief          Tab-scoped sessionStorage wrapper with TTL expiry.

    ---------------------------------------------------------------------------
*/

const SESSION_ID_DURATION = 3000000; // ms = 50 min

function get_store() {
    try {
        if (typeof window !== "undefined" && window.sessionStorage)
            return window.sessionStorage;
        if (typeof globalThis.sessionStorage !== "undefined")
            return globalThis.sessionStorage;
    } catch (error) {
        // Storage unavailable (e.g. private mode / sandbox)
    }
    return null;
}

function remove_former(id) {
    try {
        if (typeof window !== "undefined" && window.localStorage)
            window.localStorage.removeItem(id);
    } catch (error) {
        // no storage: nothing kept
    }
}

function read_json(store, id) {
    if (!store)
        return null;
    try {
        const item_string = store.getItem(id);
        if (!item_string)
            return null;
        const parsed = JSON.parse(item_string);
        if (!parsed || typeof parsed !== "object") {
            store.removeItem(id);
            return null;
        }
        return parsed;
    } catch (error) {
        try {
            store.removeItem(id);
        } catch (e) { }
        return null;
    }
}

function write_json(store, id, item) {
    if (!store)
        return;
    try {
        store.setItem(id, JSON.stringify(item));
    } catch (error) {
        console.warn("(ov) web_storage: failed to write session", error);
    }
}

export function set_session(app, url, client_id, user_id, session_id) {
    let id = app + "_" + url;
    // not the session id: whoever knows it is logged in
    console.log("set session", id, client_id, user_id);
    let current_time = new Date().getTime();
    let item = {
        user: user_id,
        session: session_id,
        client: client_id,
        expiration: current_time + SESSION_ID_DURATION
    };
    write_json(get_store(), id, item);
    return item;
}

export function get_session(app, url) {
    let id = app + "_" + url;
    remove_former(id);
    const store = get_store();
    let item = read_json(store, id);
    if (!item)
        return null;
    let current_time = new Date().getTime();
    if (typeof item.expiration !== "number" || current_time > item.expiration) {
        try {
            if (store)
                store.removeItem(id);
        } catch (e) { }
        return null;
    }
    console.log("got session", id, item.client, item.user);
    return item;
}

export function extend_session(app, url, client_id, user_id, session_id) {
    let id = app + "_" + url;
    let session = get_session(app, url);
    if (session === null) {
        session = set_session(app, url, client_id, user_id, session_id);
    } else {
        let current_time = new Date().getTime();
        if (session.user !== user_id)
            delete session.role; // (the one of another user)
        session.user = user_id;
        session.session = session_id;
        session.client = client_id;
        session.expiration = current_time + SESSION_ID_DURATION;
        console.log("new session information", id, client_id, user_id);
        write_json(get_store(), id, session);
    }
    return session;
}

export function add_role_to_session(app, url, role_id) {
    let id = app + "_" + url;
    const store = get_store();
    let item = read_json(store, id);
    if (!item)
        return null;
    item.role = role_id;
    console.log("new session information", id, item.client, item.user, item.role);
    write_json(store, id, item);
    return item;
}

export function clear(app, url) {
    let id = app + "_" + url;
    remove_former(id);
    console.log("clear session", id);
    const store = get_store();
    if (store) {
        try {
            store.removeItem(id);
        } catch (e) { }
    }
}

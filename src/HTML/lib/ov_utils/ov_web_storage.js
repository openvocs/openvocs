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

    @brief          save to local web storage

    ---------------------------------------------------------------------------
*/

const SESSION_ID_DURATION = 3000000;//ms = 50min

/* The session id logs in whoever knows it, for as long as the server keeps
 * the session (24 h): it is kept in the storage of this tab, which is gone
 * with the tab, not on the disk of the console for whoever uses it next.
 * Ids of former versions there are removed. */
const session_store = window.sessionStorage;

function remove_former(id) {
    try {
        window.localStorage.removeItem(id);
    } catch (error) {
        // no storage: nothing kept
    }
}

/* based on https://www.sohamkamani.com/javascript/localstorage-with-ttl-expiry/ */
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
    }
    session_store.setItem(id, JSON.stringify(item));
    return item;
}

/* based on https://www.sohamkamani.com/javascript/localstorage-with-ttl-expiry/ */
export function get_session(app, url) {
    let id = app + "_" + url;
    remove_former(id);
    let item_string = session_store.getItem(id);
    if (!item_string)
        return null;
    let item = JSON.parse(item_string);
    let current_time = new Date().getTime();
    if (current_time > item.expiration) {
        session_store.removeItem(id);
        return null;
    }
    console.log("got session", id, item.client, item.user);
    return item;
}

export function extend_session(app, url, client_id, user_id, session_id) {
    let id = app + "_" + url;
    let session = get_session(app, url);
    if (session === null)
        session = set_session(app, url, client_id, user_id, session_id);
    else {
        let current_time = new Date().getTime();
        session.user = user_id;
        session.session = session_id;
        session.client = client_id;
        session.expiration = current_time + SESSION_ID_DURATION;
        console.log("new session information", id, client_id, user_id);
        session_store.setItem(id, JSON.stringify(session));
    }
    return session;
}

export function add_role_to_session(app, url, role_id) {
    let id = app + "_" + url;
    let item_string = session_store.getItem(id);
    if (!item_string)
        return null;
    let item = JSON.parse(item_string);
    item.role = role_id;
    console.log("new session information", id, item.client, item.user, item.role);
    session_store.setItem(id, JSON.stringify(item));
    return item;
}

export function add_anchor_to_session(app, url, domain, project, page) {
    let id = app + "_" + url;
    let item_string = session_store.getItem(id);
    if (!item_string)
        return null;
    let item = JSON.parse(item_string);
    item.project = project;
    item.domain = domain;
    item.page = page;
    console.log("new session information", id, item.client, item.user, domain, project, page);
    session_store.setItem(id, JSON.stringify(item));
    return item;
}

export function clear(app, url) {
    let id = app + "_" + url;
    remove_former(id);
    console.log("clear session", id);
    session_store.removeItem(id);
}
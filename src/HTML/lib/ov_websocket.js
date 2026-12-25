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
    @file           ov_Websocket.js

    @ingroup        ov_lib

    @brief          implements openvocs signaling protocol and wraps it
                    around a websocket

    ---------------------------------------------------------------------------
*/
import create_uuid from "./ov_utils/ov_uuid.js";
import * as ov_Log from "./ov_log.js";
import { config } from "./ov_config.js";

import * as ov_Web_Storage from "./ov_utils/ov_web_storage.js";
import ov_User from "./ov_object_model/ov_user_model.js";
import ov_Role_List from "./ov_data_structure/ov_role_list.js";
import ov_Project_Map from "./ov_data_structure/ov_project_map.js";
import ov_Domain_Map from "./ov_data_structure/ov_domain_map.js";

/* WebAuthn: the server sends and takes binary data as base64url */
function base64url_to_buffer(text) {
    const base64 = text.replace(/-/g, "+").replace(/_/g, "/");
    const binary = atob(base64 + "=".repeat((4 - base64.length % 4) % 4));
    return Uint8Array.from(binary, c => c.charCodeAt(0)).buffer;
}

function buffer_to_base64url(buffer) {
    let binary = "";
    for (const byte of new Uint8Array(buffer))
        binary += String.fromCharCode(byte);
    return btoa(binary).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

export default class ov_Websocket {
    static EVENT = {
        EVENTS: "get_events",

        //auth events
        LOGIN: "login",
        MFA_CHALLENGE: "login_request_mfa_challenge",
        MFA_REGISTER: "login_register_mfa_credential",
        MFA_REQUEST_LOGIN: "login_request_mfa_login",
        MFA_LOGIN: "login_perform_mfa_login",
        EXTEND_SESSION: "extend_login_session",
        AUTHORIZE_ROLE: "authorize",
        LOGOUT: "logout",

        //system events
        REGISTER: "register",
        BROADCAST: "broadcast",
        LDAP_CHECK: "is_ldap_enabled",

        //DB events (changes are up to ov_cc)
        CHECK_ID: "db_check_id_exists",




        GET: "db_get", //domain, project, user details
        GET_KEY: "db_get_key",
        USER_ROLES: "db_get_user_roles",
        LOOPS: "db_get_all_loops",
        ROLE_LOOPS: "db_get_role_loops",
        ADMIN_DOMAINS: "db_get_admin_domains",
        ADMIN_PROJECTS: "db_get_admin_projects",
        HIGHEST_MULTICAST_PORT: "db_get_highest_port",

        KEYSET_LAYOUT: "db_get_keyset_layout",

        UPDATE_USER_SETTINGS: "db_set_user_data",
        USER_SETTINGS: "db_get_user_data",

    };

    static REQUEST_SCOPE = {
        DOMAIN: "domain",
        PROJECT: "project",
        USER: "user",
        LOOP: "loop",
        ROLE: "role"
    };

    static MESSAGE_TYPE = {
        UNICAST: "unicast",
        LOOP_BROADCAST: "loop_broadcast",
        USER_BROADCAST: "user_broadcast"
    };

    /* periods of SIGNALING_REQUEST_TIMEOUT a request waits for its answer,
     * then it fails */
    static REQUEST_ATTEMPTS_MAX = 6;

    /* A server which is not there does not answer the close: browsers wait up
     * to a minute for it, as if there was a connection. Not longer than this. */
    static CLOSE_TIMEOUT_MS = 1000;

    static WEBSOCKET_STATE = {
        DISCONNECTED: 0,
        CONNECTING: 1,
        CONNECTED: 2,
        AUTHENTICATING: 3,
        AUTHENTICATED: 4,
        AUTHORIZING: 5,
        AUTHORIZED: 6
    }

    static #EXTEND_SESSION_INTERVAL = 1800000; // 30min
    #extend_session_interval_id;

    #client_id;

    #user;

    #name;
    #url;
    #error;

    #websocket = null;
    #close_timer;
    #reject_connect;
    #ws_state;
    #session;

    // after the password with MFA of the server: the options of the second
    // factor, null for none (no authenticator yet), false for used ones,
    // undefined if not asked
    #mfa;

    #resend_events;

    #log_incoming_events;
    #log_outgoing_events;

    #event_target;

    constructor(name, url, session) {
        this.#name = name;
        this.#url = url;
        this.#session = session;
        this.#client_id = session ? session.client : create_uuid();
        this.resend_events_after_timeout = false;
        this.log_incoming_events = false;
        this.log_outgoing_events = false;
        this.#ws_state = ov_Websocket.WEBSOCKET_STATE.DISCONNECTED;

        this.#event_target = new EventTarget();
        this.#event_target.websocket = this;
        this.addEventListener = this.#event_target.addEventListener.bind(this.#event_target);
        this.removeEventListener = this.#event_target.removeEventListener.bind(this.#event_target);
    }

    /**
    * @param {boolean} val
    */
    set resend_events_after_timeout(val) {
        this.#resend_events = !!val;
    }

    /**
     * @param {boolean} incoming
     */
    set log_incoming_events(incoming) {
        this.#log_incoming_events = incoming;
    }

    /**
     * @param {boolean} outgoing
     */
    set log_outgoing_events(outgoing) {
        this.#log_outgoing_events = outgoing;
    }

    get client_id() {
        return this.#client_id;
    }

    get server_name() {
        return this.#name;
    }

    get server_url() {
        if (!this.#url)
            return "";
        const base = this.#url.slice(0, this.#url.lastIndexOf("/") + 1);
        return base.replace(/^ws(s?):\/\//i, "http$1://");
    }

    get websocket_url() {
        return this.#url;
    }

    get disconnected() {
        return this.#ws_state === ov_Websocket.WEBSOCKET_STATE.DISCONNECTED;
    }

    get connecting() {
        return this.#ws_state === ov_Websocket.WEBSOCKET_STATE.CONNECTING;
    }

    get connected() {
        return this.#ws_state > ov_Websocket.WEBSOCKET_STATE.CONNECTING;
    }

    get authenticated() {
        return this.#ws_state > ov_Websocket.WEBSOCKET_STATE.AUTHENTICATING;
    }

    get authorized() {
        return this.#ws_state > ov_Websocket.WEBSOCKET_STATE.AUTHORIZING;
    }

    get server_error() {
        return this.#error;
    }

    get user() {
        return this.#user;
    }

    get session() {
        if (this.#session) {
            let current_time = new Date().getTime();
            if (current_time > this.#session.expiration)
                this.#session = null;
        }
        return this.#session;
    }

    //-----------------------------------------------------------------------------
    // websocket
    //-----------------------------------------------------------------------------
    #connect_promise;
    connect() {
        if (this.connected)
            return Promise.resolve(true);
        if (this.connecting && this.#connect_promise)
            return this.#connect_promise;

        this.#connect_promise = new Promise((resolve, reject) => {
            console.log(this.#log_prefix() + "client id: " + this.#client_id);
            console.log(this.#log_prefix() + "connect to websocket " + this.#url);

            let error;
            this.#ws_state = ov_Websocket.WEBSOCKET_STATE.CONNECTING;
            this.#clear_close_timer(); // (of the former one)
            let ws;
            try {
                ws = new WebSocket(this.#url);
            } catch (err) {
                console.error(this.#log_prefix() + "failed to construct websocket", err);
                this.#ws_state = ov_Websocket.WEBSOCKET_STATE.DISCONNECTED;
                this.#connect_promise = undefined;
                reject(false);
                return;
            }
            this.#websocket = ws;
            this.#reject_connect = reject;

            ws.onclose = (event) => {
                if (this.#websocket !== ws)
                    return;
                this.#clear_close_timer();
                this.#connect_promise = undefined;
                this.#handle_close_websocket(event, error);
                reject(false);
            };

            ws.onmessage = (response) => {
                if (this.#websocket !== ws)
                    return;
                let event;
                try {
                    event = JSON.parse(response.data);
                } catch (e) {
                    console.error(this.#log_prefix() + "message is no JSON, ignored");
                    return;
                }
                if (event && typeof event === "object")
                    this.#handle_websocket_event(event);
            };

            ws.onopen = async () => {
                if (this.#websocket !== ws)
                    return;
                console.log(this.#log_prefix() + "connected");
                this.#ws_state = ov_Websocket.WEBSOCKET_STATE.CONNECTED;
                this.#connect_promise = undefined;
                this.#event_target.dispatchEvent(new CustomEvent("connected"));
                this.#error = undefined;
                resolve(true);
            };

            ws.onerror = () => {
                if (this.#websocket !== ws)
                    return;
                console.error(this.#log_prefix() + "websocket error");
                this.#ws_state = ov_Websocket.WEBSOCKET_STATE.DISCONNECTED;
                this.#connect_promise = undefined;
                error = { description: "Websocket Error" };
                reject(false);
            };
        });
        return this.#connect_promise;
    }

    clear_session() {
        this.#session = null;
        ov_Web_Storage.clear(config.APP, this.#url);
    }

    disconnect() {
        console.log(this.#log_prefix() + "disconnect websocket");
        const ws = this.#websocket;
        if (!ws)
            return;
        ws.close();
        if (this.disconnected || this.#close_timer !== undefined)
            return; // (closed, or told soon)
        this.#close_timer = setTimeout(() => {
            this.#close_timer = undefined;
            if (this.#websocket !== ws)
                return;
            console.warn(this.#log_prefix() + "no answer to the close, connection given up");
            this.#websocket = null; // whatever it tells later is of no interest
            this.#connect_promise = undefined;
            const reject = this.#reject_connect; // (whoever is told may connect again)
            this.#handle_close_websocket();
            reject(false);
        }, ov_Websocket.CLOSE_TIMEOUT_MS);
    }

    #clear_close_timer() {
        clearTimeout(this.#close_timer);
        this.#close_timer = undefined;
    }

    #handle_close_websocket(event, error) {
        if (event)
            console.warn(this.#log_prefix() + "Websocket closed. Code: " + event.code +
                ", reason: " + event.reason + ", clean: " + event.wasClean);
        else
            console.warn(this.#log_prefix() + "Websocket closing. Triggered by client.");
        this.#ws_state = ov_Websocket.WEBSOCKET_STATE.DISCONNECTED;
        this.#mfa = undefined;

        // (no password: it is never kept, a new login asks for it)
        if (this.#user) {
            let id = this.#user.id;
            let role = this.#user.role;
            this.#user = new ov_User(id);
            this.#user.role = role;
        }

        clearInterval(this.#extend_session_interval_id);

        this.#event_target.dispatchEvent(new CustomEvent("disconnected", { detail: error }));

    }

    //-----------------------------------------------------------------------------
    // response handling
    //-----------------------------------------------------------------------------
    async #handle_websocket_event(event) {
        // (log messages are not logged: each one would cause the next one)
        if (this.#log_incoming_events && event?.event !== ov_Log.EVENT)
            console.log(this.#log_prefix() + "incoming event", ov_Log.mask(JSON.stringify(event)));

        // (JSON of null, a number or an array is no event either)
        if (!event || typeof event !== "object" || !Object.hasOwn(event, "event")) {
            console.error(this.#log_prefix() + "No event ID in incoming event.");
            return;
        }

        let sender = {
            message_id: event.uuid,
            client: event.client,
            message_type: event.type
        }

        if (event.type === ov_Websocket.MESSAGE_TYPE.LOOP_BROADCAST ||
            event.type === ov_Websocket.MESSAGE_TYPE.USER_BROADCAST) {
            if (event.parameter)
                sender.client = event.parameter.client;
        }

        let error;
        this.#error = undefined;
        if (Object.hasOwn(event, "error") && event.error != null) {
            this.#error = event.error;
            error = event.error;
            if (event.event !== ov_Log.EVENT)
                console.error(this.#log_prefix() + "Error " + error.code + ": " + error.description);

            if (error.code === 5000) { // Auth error
                console.log("(" + this.#url + ") clear session");
                this.clear_session();
            }
        } else if (!Object.hasOwn(event, "response") && !Object.hasOwn(event, "parameter")) {
            console.error(this.#log_prefix() + "received no response or parameter in " + event.event);
            if (this.#client_id === event.client) {// answer to request
                if (!error)
                    error = new Format_Error();
                this.#event_target.dispatchEvent(new CustomEvent(event.event, { detail: { message: null, sender: sender, error: error } }));
            }
            return;
        }

        let message = await this.#process_incoming_event(event, error);
        if (error)
            this.#event_target.dispatchEvent(new CustomEvent(event.event, { detail: { message: message, sender: sender, error: error } }));
        else
            this.#event_target.dispatchEvent(new CustomEvent(event.event, { detail: { message: message, sender: sender } }));
    }

    //-----------------------------------------------------------------------------
    // request handling
    //-----------------------------------------------------------------------------
    #send_event(event) {
        if (this.#websocket && this.#websocket.readyState === WebSocket.OPEN) {
            let message = JSON.stringify(event);
            if (this.#log_outgoing_events && event.event !== ov_Log.EVENT)
                console.log(this.#log_prefix() + "outgoing event", ov_Log.mask(message));
            if (event.event === ov_Websocket.EVENT.LOGIN)
                this.#ws_state = ov_Websocket.WEBSOCKET_STATE.AUTHENTICATING;
            if (event.event === ov_Websocket.EVENT.AUTHORIZE_ROLE)
                this.#ws_state = ov_Websocket.WEBSOCKET_STATE.AUTHORIZING;
            this.#websocket.send(message);
            return true;
        }
        console.error(this.#log_prefix() + "WebSocket is not open - WebSocket readyState is " +
            (this.#websocket ? this.#websocket.readyState : "null"));
        return false;
    }

    #create_event(event_name, parameter) {
        let event = {
            event: event_name,
            uuid: create_uuid(),
            client: this.#client_id,
            type: ov_Websocket.MESSAGE_TYPE.UNICAST
        };
        if (!parameter)
            parameter = {};
        event.parameter = parameter;
        return event;
    }

    #request(event) {
        return new Promise((resolve, reject) => {
            let timeout;
            let waited = 0;
            let timeout_handler = () => {
                // not forever: a request without an answer fails at last
                waited++;
                if (waited >= ov_Websocket.REQUEST_ATTEMPTS_MAX) {
                    console.error(this.#log_prefix() + "No response, given up", event.event, event.uuid);
                    this.removeEventListener(event.event, event_handler);
                    this.removeEventListener("disconnected", disconnect_handler);
                    reject({ error: "no response of the server" });
                    return;
                }
                if (this.#resend_events) {
                    console.warn(this.#log_prefix() + "Still waiting for response. Resending event...",
                        event.event, event.uuid);
                    this.#send_event(event);
                } else if (event.event !== ov_Websocket.EVENT.LOGOUT) {
                    console.warn(this.#log_prefix() + "Still waiting for response...", event.event, event.uuid);
                }
                timeout = setTimeout(timeout_handler, config.SIGNALING_REQUEST_TIMEOUT);
            };

            let event_handler = (ev) => {
                // the answer to this request only: a message without a type is a unicast as well
                const sender = ev.detail.sender;
                if (sender.client === event.client && sender.message_id === event.uuid &&
                    (sender.message_type === ov_Websocket.MESSAGE_TYPE.UNICAST || sender.message_type === undefined)) {
                    if (timeout)
                        clearTimeout(timeout);
                    this.removeEventListener(event.event, event_handler);
                    this.removeEventListener("disconnected", disconnect_handler);
                    if (!ev.detail.error) {//error from server
                        resolve(ev.detail.message);
                    } else
                        reject({ error: ev.detail.error, response: ev.detail.message });
                }
            };

            let disconnect_handler = () => {
                if (timeout) {
                    clearTimeout(timeout);
                    timeout = undefined;
                }
                this.removeEventListener(event.event, event_handler);
                this.removeEventListener("disconnected", disconnect_handler);
                reject({ error: "server disconnected" });
            };

            if (!this.connected) {
                reject({ error: "not connected to server" });
                return;
            }

            this.addEventListener(event.event, event_handler);
            this.addEventListener("disconnected", disconnect_handler);
            if (!this.#send_event(event)) {
                this.removeEventListener(event.event, event_handler);
                this.removeEventListener("disconnected", disconnect_handler);
                reject({ error: "websocket is not open" });
                return;
            }

            if (!!config.SIGNALING_REQUEST_TIMEOUT)
                timeout = setTimeout(timeout_handler, config.SIGNALING_REQUEST_TIMEOUT);
        });
    }

    //-----------------------------------------------------------------------------
    // implementation of ov signaling protocol
    //-----------------------------------------------------------------------------
    async #process_incoming_event(event, error) {
        let message = !!event.response || event.response === false ? event.response : event.parameter;

        if (event.type !== ov_Websocket.MESSAGE_TYPE.LOOP_BROADCAST) {
            if (!message || typeof message !== "object")
                message = { response: message };
            message["client"] = event.client;
        }

        switch (event.event) {
            case ov_Websocket.EVENT.LOGIN:
                if (!error && message.mfa_required) {
                    // the password only: the second factor is to follow
                    this.#ws_state = ov_Websocket.WEBSOCKET_STATE.CONNECTED;
                    this.#mfa = message.mfa || null;
                } else if (!error && !message.session) {
                    // neither a session nor MFA: nothing to go on with
                    console.error(this.#log_prefix() + "login without a session");
                    this.#mfa = undefined;
                    this.#ws_state = ov_Websocket.WEBSOCKET_STATE.CONNECTED;
                } else if (!error) {
                    this.#mfa = undefined;
                    this.#authenticated(message.session);
                } else {
                    this.#mfa = undefined;
                    this.#ws_state = ov_Websocket.WEBSOCKET_STATE.CONNECTED;
                }
                break;
            case ov_Websocket.EVENT.MFA_LOGIN:
                if (!error && !message.session) {
                    console.error(this.#log_prefix() + "MFA login without a session");
                    this.#mfa = undefined;
                    this.#ws_state = ov_Websocket.WEBSOCKET_STATE.CONNECTED;
                } else if (!error) {
                    this.#mfa = undefined;
                    this.#authenticated(message.session);
                } else {
                    this.#mfa = undefined;
                }
                break;
            case ov_Websocket.EVENT.AUTHORIZE_ROLE:
                if (!error && this.#user) {
                    this.#ws_state = ov_Websocket.WEBSOCKET_STATE.AUTHORIZED;
                    this.#user.role = message.id;
                    if (!this.#user.roles) {
                        try {
                            await this.send_event(ov_Websocket.EVENT.USER_ROLES);
                        } catch (e) {
                            console.warn(this.#log_prefix() + "failed to load user roles after authorization", e);
                        }
                    }
                    if (this.#user.roles) {
                        let role = this.#user.roles.find(this.#user.role);
                        if (role && role.project)
                            this.#user.project = role.project;
                    }
                    const stored_session = ov_Web_Storage.add_role_to_session(config.APP, this.#url, this.#user.role);
                    if (stored_session)
                        this.#session = stored_session;
                    else if (this.#session)
                        this.#session.role = this.#user.role;
                } else
                    this.#ws_state = ov_Websocket.WEBSOCKET_STATE.AUTHENTICATED;
                break;
            case ov_Websocket.EVENT.LOGOUT: {
                this.#ws_state = ov_Websocket.WEBSOCKET_STATE.DISCONNECTED;
                clearInterval(this.#extend_session_interval_id);
                const old_ws = this.#websocket;
                this.#websocket = undefined;
                if (old_ws)
                    old_ws.close();
                break;
            }

            case ov_Websocket.EVENT.GET:
                if (!error && this.#user && message && message.data &&
                    message.type === ov_Websocket.REQUEST_SCOPE.USER &&
                    message.data.id === this.#user.id) {
                    this.#user.parse_values(message.data);
                }
                break;
            case ov_Websocket.EVENT.ADMIN_DOMAINS:
                if (!error && this.#user && message && message.domains)
                    this.#user.domains = ov_Domain_Map.parse(message.domains);
                break;
            case ov_Websocket.EVENT.ADMIN_PROJECTS:
                if (!error && this.#user && message && message.projects)
                    this.#user.projects = ov_Project_Map.parse(message.projects);
                break;
            case ov_Websocket.EVENT.USER_ROLES:
                if (!error && this.#user && message && message.roles) {
                    this.#user.roles = ov_Role_List.parse(message.roles);
                    message = this.#user.roles;
                }
                break;
        }
        return message;
    }

    #authenticated(session) {
        this.#ws_state = ov_Websocket.WEBSOCKET_STATE.AUTHENTICATED;
        this.#session = ov_Web_Storage.extend_session(config.APP, this.#url, this.#client_id, this.#user.id, session);
        // the messages of the admins: refused before the login, and with it the
        // stored session was cleared
        if (config.BROADCAST_REGISTRATION) {
            this.send_event(ov_Websocket.EVENT.REGISTER).catch((err) => {
                console.warn(this.#log_prefix() + "broadcast registration failed", err);
            });
        }
        clearInterval(this.#extend_session_interval_id);
        this.#extend_session_interval_id = setInterval(async () => {
            if (this.session === null) {
                console.warn("(" + this.server_name + ") session not found or expired.");
            } else {
                try {
                    console.log("(" + this.server_name + ") extend session...");
                    const current_session = this.#session.session;
                    const current_user = this.#user.id;
                    let result = await this.send_event(ov_Websocket.EVENT.EXTEND_SESSION, { session: current_session, user: current_user });
                    if (this.authenticated && this.#session && result && result.session) {
                        const prev_role = this.#session.role;
                        const extended = ov_Web_Storage.extend_session(config.APP, this.#url, this.#client_id, current_user, result.session);
                        if (extended) {
                            if (prev_role && !extended.role)
                                extended.role = prev_role;
                            this.#session = extended;
                        } else if (this.#session) {
                            this.#session.session = result.session;
                        }
                        console.log("(" + this.server_name + ") extended session");
                    }
                } catch (error) {
                    console.warn("(" + this.server_name + ") extend session failed.", error);
                }
            }

        }, ov_Websocket.#EXTEND_SESSION_INTERVAL);
    }

    // authentication and authorization -------------------------------------------
    send_event(event_name, parameter) {
        return this.#request(this.#create_event(event_name, parameter));
    }

    async login(user_id, password) {
        let parameter = {
            user: user_id,
            password: password
        };

        this.#user = new ov_User(user_id);

        const result = await this.#request(this.#create_event(ov_Websocket.EVENT.LOGIN, parameter));
        // a session, or the second factor said to follow: nothing else
        if (!result || (!result.session && !result.mfa_required))
            throw { error: "login without a session", response: result };
        return result;
    }

    /* The password was right, the second factor is to follow (MFA of the
     * server) */
    get mfa_pending() {
        return this.#mfa !== undefined;
    }

    /* The second factor after login: the first authenticator of the user is
     * registered before (allowed by an admin, else refused by the server) */
    async mfa_complete() {
        if (this.#mfa === undefined)
            return;
        if (this.#mfa === null)
            await this.mfa_register();
        const options = this.#mfa;
        this.#mfa = false;
        await this.mfa_login(options || undefined);
    }

    async mfa_register() {
        const options = (await this.send_event(ov_Websocket.EVENT.MFA_CHALLENGE)).mfa;

        options.challenge = base64url_to_buffer(options.challenge);
        options.user.id = base64url_to_buffer(options.user.id);
        for (const item of options.excludeCredentials || [])
            item.id = base64url_to_buffer(item.id);

        const credential = await navigator.credentials.create({ publicKey: options });

        await this.send_event(ov_Websocket.EVENT.MFA_REGISTER, {
            id: credential.id,
            rawId: buffer_to_base64url(credential.rawId),
            type: credential.type,
            response: {
                clientDataJSON: buffer_to_base64url(credential.response.clientDataJSON),
                attestationObject: buffer_to_base64url(credential.response.attestationObject)
            }
        });
    }

    /* Without options (or used ones) new ones are requested: a challenge is
     * valid once, and for a limited time */
    async mfa_login(options) {
        if (!options)
            options = (await this.send_event(ov_Websocket.EVENT.MFA_REQUEST_LOGIN)).mfa;

        options.challenge = base64url_to_buffer(options.challenge);
        for (const item of options.allowCredentials || [])
            item.id = base64url_to_buffer(item.id);

        const credential = await navigator.credentials.get({ publicKey: options });
        const handle = credential.response.userHandle;

        const result = await this.send_event(ov_Websocket.EVENT.MFA_LOGIN, {
            id: credential.id,
            rawId: buffer_to_base64url(credential.rawId),
            type: credential.type,
            response: {
                clientDataJSON: buffer_to_base64url(credential.response.clientDataJSON),
                authenticatorData: buffer_to_base64url(credential.response.authenticatorData),
                signature: buffer_to_base64url(credential.response.signature),
                userHandle: handle ? buffer_to_base64url(handle) : null
            }
        });
        if (!result || !result.session || !this.authenticated)
            throw { error: "MFA login without a session", response: result };
        return result;
    }

    logout() {
        ov_Web_Storage.clear(config.APP, this.websocket_url);
        this.#session = null;
        this.#mfa = undefined;
        // (no session to extend any more)
        clearInterval(this.#extend_session_interval_id);
        if (this.connected || this.authenticated)
            return this.#request(this.#create_event(ov_Websocket.EVENT.LOGOUT));
        return true;
    }

    //-----------------------------------------------------------------------------
    // logging
    //-----------------------------------------------------------------------------
    #log_prefix() {
        return "(" + this.server_name + " websocket) ";
    }
}

//-----------------------------------------------------------------------------
// Error handling
//-----------------------------------------------------------------------------
export class Format_Error extends Error {
    constructor(message) {
        message = message ? message : "Event format is wrong.";
        super(message);
        this.name = "Format_Error";
    }
}
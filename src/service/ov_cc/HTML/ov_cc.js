/*
 *      ov_cc.js
 *
 *      Web client of ov_cc: login with password and authenticator (WebAuthn),
 *      the list of services, and their configurations (see ov_cc_config.js),
 *      users, roles and loops (see ov_cc_db.js), the clients of each vocs
 *      (see ov_cc_live.js), and the pages of modules (see ov_cc_modules.js),
 *      which use the same login.
 *
 *      Each request is answered by a message with the same uuid, with either
 *      "response" or "error". The login is bound to the connection: it is gone
 *      once the websocket is closed.
 */
"use strict";

const REQUEST_TIMEOUT_MSEC = 15000;

// see ov_error_codes.h
const AUTH_ERROR = 5000;

/*
 *      ------------------------------------------------------------------------
 *
 *      ENCODING (WebAuthn uses buffers, the messages base64url)
 *
 *      ------------------------------------------------------------------------
 */

function base64url_to_buffer(string) {

    const base64 = string.replace(/-/g, "+").replace(/_/g, "/");
    return Uint8Array.from(atob(base64), c => c.charCodeAt(0)).buffer;
}

function buffer_to_base64url(buffer) {

    const binary = Array.from(new Uint8Array(buffer),
        byte => String.fromCharCode(byte)).join("");
    return btoa(binary).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

/*
 *      ------------------------------------------------------------------------
 *
 *      PROTOCOL
 *
 *      ------------------------------------------------------------------------
 */

const ov_cc = {

    socket: null,
    client: crypto.randomUUID(),
    pending: new Map(), // uuid -> {resolve, reject, timer}
    asking: new AbortController(), // of the browser asking for an authenticator

    listeners: new Map(), // event -> Set of callbacks, see listen

    // called when the connection is gone
    closed: function () { },

    connect: function () {

        if (ov_cc.socket)
            return ov_cc.socket.opened;

        // not location.href: the events are enabled at "/" only
        const socket = new WebSocket("wss://" + location.host + "/");
        ov_cc.socket = socket;

        socket.onmessage = event => ov_cc.incoming(event.data);

        socket.opened = new Promise((resolve, reject) => {

            socket.onopen = () => resolve();

            socket.onclose = () => {

                const error = new Error("No connection to the server. Try again.");
                reject(error);

                // closed by disconnect, or replaced
                if (ov_cc.socket !== socket)
                    return;

                ov_cc.drop_pending(error);
                ov_cc.asking.abort(); // (its answer would be for a login which is gone)
                ov_cc.socket = null;
                ov_cc.closed();
            };
        });

        return socket.opened;
    },

    disconnect: function () {

        const socket = ov_cc.socket;
        ov_cc.socket = null;
        ov_cc.asking.abort();
        ov_cc.drop_pending(new Error("Signed out."));

        if (socket)
            socket.close();
    },

    drop_pending: function (error) {

        for (const request of ov_cc.pending.values()) {
            clearTimeout(request.timer);
            request.reject(error);
        }
        ov_cc.pending.clear();
    },

    incoming: function (data) {

        let message = null;

        try {
            message = JSON.parse(data);
        } catch (error) {
            console.error("ov_cc: no JSON received");
            return;
        }

        const request = ov_cc.pending.get(message.uuid);
        if (!request) {
            ov_cc.tell(message);
            return;
        }

        ov_cc.pending.delete(message.uuid);
        clearTimeout(request.timer);

        // what is wrong with the data of db_update
        const errors = message.response && message.response.errors;

        if (message.error) {
            const error = new Error((message.error.description || "Request failed.") +
                (errors ? " " + JSON.stringify(errors) : ""));
            error.code = message.error.code;
            // by field, e.g. { password: "too short" } of db_update_password
            error.errors = is_object(errors) ? errors : null;
            request.reject(error);
        } else
            request.resolve(message.response);
    },

    /* Sent by the server without a request */
    tell: function (message) {

        for (const callback of [...(ov_cc.listeners.get(message.event) || [])]) {
            try {
                callback(message.parameter || {});
            } catch (error) {
                console.error(error);
            }
        }
    },

    /* Call callback(parameter) for each event of the server which is no
     * response. @returns a function to end it */
    listen: function (event, callback) {

        if (!ov_cc.listeners.has(event)) ov_cc.listeners.set(event, new Set());
        ov_cc.listeners.get(event).add(callback);
        return () => ov_cc.listeners.get(event).delete(callback);
    },

    /* @returns a promise of the response */
    request: async function (event, parameter) {

        await ov_cc.connect();

        return new Promise((resolve, reject) => {

            const uuid = crypto.randomUUID();

            const timer = setTimeout(() => {
                ov_cc.pending.delete(uuid);
                reject(new Error("The server did not answer. Try again."));
            }, REQUEST_TIMEOUT_MSEC);

            ov_cc.pending.set(uuid, { resolve, reject, timer });

            ov_cc.socket.send(JSON.stringify({
                event: event,
                uuid: uuid,
                client: ov_cc.client,
                parameter: parameter || {}
            }));
        });
    },

    /* First factor. @returns the options for mfa_login, undefined if the
     * user has no authenticator yet */
    login: async function (user, password) {

        const response = await ov_cc.request("login", { user, password });
        return response.mfa;
    },

    /* Register the first authenticator of the user who passed login */
    mfa_register: async function () {

        const options = (await ov_cc.request("login_request_mfa_challenge")).mfa;

        options.challenge = base64url_to_buffer(options.challenge);
        options.user.id = base64url_to_buffer(options.user.id);
        for (const item of options.excludeCredentials || [])
            item.id = base64url_to_buffer(item.id);

        const credential = await navigator.credentials.create({ publicKey: options });

        await ov_cc.request("login_register_mfa_credential", {
            id: credential.id,
            rawId: buffer_to_base64url(credential.rawId),
            type: credential.type,
            response: {
                clientDataJSON: buffer_to_base64url(credential.response.clientDataJSON),
                attestationObject: buffer_to_base64url(credential.response.attestationObject)
            }
        });
    },

    /* Remove the authenticators of a user, e.g. lost ones: a new one is set up
     * with the next login (allowed by this only, also the first one). For
     * admins of the user only. */
    reset_mfa: async function (user) {

        await ov_cc.request("reset_mfa", { user });
    },

    /* Second factor. Without options new ones are requested: a challenge is
     * valid once, and for a limited time. */
    mfa_login: async function (options) {

        if (!options)
            options = (await ov_cc.request("login_request_mfa_login")).mfa;

        options.challenge = base64url_to_buffer(options.challenge);
        for (const item of options.allowCredentials || [])
            item.id = base64url_to_buffer(item.id);

        ov_cc.asking.abort();
        ov_cc.asking = new AbortController();

        const credential = await navigator.credentials.get({
            publicKey: options,
            signal: ov_cc.asking.signal
        });
        const handle = credential.response.userHandle;

        await ov_cc.request("login_perform_mfa_login", {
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
    },

    /* The daemons registered, for admins only.
     * @returns a promise of an array of {name, type, ...} */
    get_daemons: async function () {

        const daemons = await ov_cc.request("get_daemons");
        return Array.isArray(daemons) ? daemons : [];
    },

    /* @returns a promise of { <type> : { <name> : configuration } } */
    get_configurations: async function () {

        const all = await ov_cc.request("get_configurations");
        return is_object(all) ? all : {};
    },

    /* An empty configuration is the same as none. */
    set_configuration: async function (type, name, configuration) {

        await ov_cc.request("set_configuration", { type, name, configuration });
    }
};

/*
 *      ------------------------------------------------------------------------
 *
 *      PAGE
 *
 *      ------------------------------------------------------------------------
 */

const page = {

    // What is loaded for a page is shown unless another one, or the editor, was
    // opened meanwhile: it replaced what was typed there
    visits: 0,
    visit: function () {

        const number = ++page.visits;
        return () => number === page.visits;
    },

    user: null,
    signed_in: false,

    daemons: [],
    configurations: {},

    element: id => document.getElementById(id),

    show: function (view) {

        for (const section of document.querySelectorAll("main > section"))
            section.hidden = (section.id !== view);

        page.element("account").hidden = page.element("nav").hidden = !page.signed_in;
        page.element("account_user").textContent = page.signed_in ? page.user : "";
    },

    /* The pages to choose from, once signed in: [key, label, action] */
    navigation: function () {

        const pages = [
            ["services", "Services", page.list_services],
            ["db", "Users and loops", () => db.open()],
            ["live", "Clients", live.open],
            ...modules.pages()
        ];

        page.element("nav").replaceChildren(...pages.map(([key, label, action]) => {
            const button = create("button", { type: "button" }, label);
            button.dataset.page = key;
            button.addEventListener("click", () => {
                if (!page.leave()) return;
                // what is left, if the other page cannot be loaded
                page.show("view_services");
                page.current("services");
                page.run(button, action);
            });
            return button;
        }));
        page.current("services");
    },

    /* Mark the page which is shown */
    current: function (key) {

        for (const button of page.element("nav").children)
            if (button.dataset.page === key) button.setAttribute("aria-current", "page");
            else button.removeAttribute("aria-current");
    },

    /* @returns false if the user stays, as there are changes */
    leave: function () {

        if ((editor.changed() || db.changed()) && !confirm("Leave without saving your changes?"))
            return false;

        editor.clear();
        db.clear();
        return true;
    },

    message: function (text) {
        page.element("message").textContent = text || "";
        page.element("notice").textContent = "";
    },

    notice: function (text) {
        page.element("notice").textContent = text;
    },

    connection: function (text) {
        page.element("connection").textContent = text;
    },

    connect: async function () {

        page.connection("Connecting");
        await ov_cc.connect();
        page.connection("Connected");
    },

    /* Run the action of a button, which is disabled meanwhile
     * @param view  not to be changed while the action runs, e.g. what it saves:
     *              it is replaced or left once it is done, nor left for another
     *              page. From the time the action calls its parameter: before,
     *              it may set the focus. */
    run: async function (button, action, view) {

        button.disabled = true;
        page.message();

        try {
            await page.connect();
            await action(() => { if (view) view.inert = page.element("nav").inert = true; });
        } catch (error) {
            // aborted by another action, which tells its own result
            if ("AbortError" !== error.name) page.message("NotAllowedError" === error.name
                ? "The authenticator was not used in time, or the request was cancelled."
                : error.message);
        } finally {
            button.disabled = false;
            if (view) view.inert = page.element("nav").inert = false;
        }
    },

    reset: function (text) {

        page.visit();
        page.user = null;
        page.signed_in = false;
        page.daemons = [];
        page.configurations = {};
        page.element("services").tBodies[0].replaceChildren();
        editor.clear();
        db.clear();
        live.clear();
        modules.clear();
        page.element("nav").replaceChildren();
        page.show("view_password");
        page.message(text);
    },

    sign_in: async function () {

        const password = page.element("password");
        const secret = password.value;
        password.value = "";

        page.user = page.element("user").value;

        const options = await ov_cc.login(page.user, secret);

        if (options)
            await page.confirm(options);
        else
            page.show("view_register");
    },

    register: async function () {

        await ov_cc.mfa_register();
        await page.confirm();
    },

    confirm: async function (options) {

        page.show("view_confirm");
        await ov_cc.mfa_login(options);

        page.signed_in = true;

        await modules.loaded;

        // signed out meanwhile
        if (!page.signed_in) return;

        page.navigation();
        await page.start();

        if (modules.failed.length)
            page.message("These modules could not be loaded: " + modules.failed.join(", "));
    },

    /* The services are for admins of the control only, others have the users
     * and loops of their project */
    start: async function () {

        try {
            await page.list_services();
        } catch (error) {
            if (AUTH_ERROR !== error.code) throw error;
            await db.open();
        }
    },

    sign_out: function () {

        if (!page.leave()) return;

        ov_cc.disconnect();
        page.connection("Not connected");
        page.reset();
        page.element("user").focus();
    },

    service_label: type => Object.hasOwn(services, type) ? services[type].label : type,

    configuration: (type, name) => {
        const all = Object.hasOwn(page.configurations, type) ? page.configurations[type] : {};
        return Object.hasOwn(all, name) ? all[name] : undefined;
    },

    daemons_of: (type, name) =>
        page.daemons.filter(daemon => daemon.type === type && daemon.name === name),

    /* Whatever is connected, or has a configuration: [type, name] */
    all_services: function () {

        const found = new Map();
        const add = (type, name) => found.set(JSON.stringify([type, name]), [type, name]);

        for (const daemon of page.daemons)
            add(String(daemon.type), String(daemon.name));

        for (const [type, all] of Object.entries(page.configurations))
            for (const [name, config] of Object.entries(all))
                if (ov_config.exists(config))
                    add(type, name);

        return [...found.values()].sort((a, b) =>
            a[1].localeCompare(b[1]) || a[0].localeCompare(b[0]));
    },

    service_row: function ([type, name]) {

        // textContent only: the daemons choose what is shown here
        const row = document.createElement("tr");
        const daemons = page.daemons_of(type, name);
        const config = page.configuration(type, name);
        const exists = ov_config.exists(config);

        row.insertCell().textContent = name;
        row.insertCell().textContent = page.service_label(type);

        const connection = row.insertCell();
        connection.textContent = (0 === daemons.length) ? "Not connected"
            : (1 === daemons.length) ? "Connected" : "Connected (" + daemons.length + ")";
        connection.classList.toggle("good", 0 < daemons.length);

        for (const { name, type, ...details } of daemons) {
            if (0 === Object.keys(details).length) continue;
            const text = document.createElement("span");
            text.className = "details";
            text.textContent = Object.entries(details).map(([key, value]) =>
                key + ": " + ("string" === typeof value ? value : JSON.stringify(value))
            ).join(", ");
            connection.append(text);
        }

        const state = document.createElement("span");
        state.textContent = exists ? "Saved"
            : daemons.length ? "None, the service waits for it" : "None";

        // it would never ask for one
        if (page.has_own_config(type) && !exists) {
            row.insertCell().textContent = "In a file at its host";
            row.insertCell();
            return row;
        }

        row.insertCell().append(state);
        row.insertCell().append(page.edit_button(exists ? "Edit" : "Create",
            page.service_label(type) + " " + name, () => editor.open(type, name)));
        return row;
    },

    has_own_config: type => Object.hasOwn(services, type) && Boolean(services[type].own_config),

    edit_button: (text, about, action) => create("button", {
        type: "button", className: "Create" === text ? "" : "quiet",
        aria: text + " configuration of " + about, onclick: action
    }, text),

    /* Load what is connected, and all configurations */
    load: async function () {

        [page.daemons, page.configurations] = await Promise.all([
            ov_cc.get_daemons(), ov_cc.get_configurations()]);
    },

    list_services: async function () {

        const is_shown = page.visit();
        page.show("view_services");
        page.current("services");

        const table = page.element("services");
        const summary = page.element("services_summary");

        try {
            await page.load();
        } catch (error) {
            if (!is_shown()) throw error;
            table.hidden = true;
            summary.textContent = "";
            const failed = new Error("The list could not be loaded: " + error.message +
                ". Only admins of the control can see it.");
            failed.code = error.code;
            throw failed;
        }

        if (!is_shown()) return;

        const all = page.all_services();
        table.tBodies[0].replaceChildren(...all.map(page.service_row));
        table.hidden = (0 === all.length);

        const time = new Date().toLocaleTimeString();

        summary.textContent = (0 === all.length)
            ? "No service is connected, and none has a configuration. Create one, or start a service and refresh the list. Checked at " + time + "."
            : page.daemons.length + (1 === page.daemons.length ? " service" : " services") +
            " connected at " + time + ".";
    },

    /* Ask for service and name of a new configuration */
    create: function () {

        const option = (value, label) => new Option(label, value);
        const types = Object.keys(services).filter(type => !page.has_own_config(type));

        for (const [type] of page.all_services())
            if (!types.includes(type) && !page.has_own_config(type)) types.push(type);

        page.element("create_type").replaceChildren(
            ...types.map(type => option(type, page.service_label(type))));

        const names = [...new Set(page.all_services().map(([, name]) => name))];
        page.element("names").replaceChildren(...names.map(name => option(name)));

        // services of one host have the same name usually
        page.element("create_name").value = (1 === names.length) ? names[0] : "";

        page.message();
        page.show("view_create");
        page.element("create_type").focus();
    },

    /* As the control takes it, told before all of it is filled in.
     * @returns what is wrong, or null */
    wrong_name: name => !name ? "Enter the name of the service."
        : /^[!-~]{1,255}$/.test(name) ? null
            : "The name has letters, digits and signs of ASCII only, no blanks, 255 at most.",

    create_continue: function () {

        const type = page.element("create_type").value;
        const name = page.element("create_name").value.trim();

        const wrong = page.wrong_name(name);
        if (wrong)
            return page.message(wrong);

        // not another one in place of one which is there
        const exists = ov_config.exists(page.configuration(type, name));
        editor.open(type, name);

        if (exists)
            page.notice("This service has a configuration already. You can change it here.");
    },

    init: function () {

        ov_cc.closed = () => {
            page.connection("Not connected");
            page.reset("The connection was closed. Sign in again.");
        };

        page.element("password_form").addEventListener("submit", event => {
            event.preventDefault();
            page.run(event.submitter || event.target.querySelector("button"), page.sign_in);
        });

        const actions = {
            register: page.register,
            confirm: () => page.confirm(),
            refresh: page.list_services,
            open_db: () => db.open(),
            editor_remove: editor.remove
        };

        for (const [id, action] of Object.entries(actions))
            page.element(id).addEventListener("click",
                event => page.run(event.currentTarget, action,
                    editor.remove === action ? page.element("view_editor") : undefined));

        page.element("sign_out").addEventListener("click", page.sign_out);
        page.element("create").addEventListener("click", page.create);
        page.element("create_cancel").addEventListener("click", () => {
            page.message();
            page.show("view_services");
        });
        page.element("create_form").addEventListener("submit", event => {
            event.preventDefault();
            page.create_continue();
        });

        editor.init();
        db.init();
        live.init();
        modules.init();

        // failed: told by closed
        page.connect().catch(() => { });
    }
};

/*
 *      ------------------------------------------------------------------------
 *
 *      EDITOR
 *
 *      The form is made of the groups and fields of the service. Each input
 *      changes the configuration at once, whatever the form does not know is
 *      kept. A service which is not known here is edited as JSON only.
 *
 *      Modules use it as well: for a section of the configuration of a service,
 *      and for the text of a config file, which ov_cc does not have.
 *
 *      ------------------------------------------------------------------------
 */

const editor = {

    type: null,
    name: null,
    form: null,     // {groups, check}: the service, a section or a file
    origin: null,   // {label, show, reload}: page it was opened by
    config: null,
    stale: false,   // changed by somebody else since it was opened
    saved: null,    // JSON of the configuration which was opened
    stored: null,   // the one ov_cc had then
    json: false,    // JSON shown, config is not changed before it is needed

    init: function () {

        page.element("view_form").addEventListener("click", () => editor.switch_view(false));
        page.element("view_json").addEventListener("click", () => editor.switch_view(true));

        page.element("editor_cancel").addEventListener("click", event => {

            const { origin, stale } = editor;
            if (!page.leave()) return;

            // somebody else saved it: with what there is now
            if (stale) return page.run(event.currentTarget, origin.reload);

            page.message();
            origin.show();
        });

        page.element("editor").addEventListener("submit", event => {
            event.preventDefault();
            page.run(event.submitter || event.target.querySelector("[type=submit]"), editor.save,
                page.element("view_editor"));
        });

        window.addEventListener("beforeunload", event => {
            if (editor.changed() || db.changed()) event.preventDefault();
        });
    },

    /* A configuration may contain passwords: nothing is left of it */
    clear: function () {

        editor.type = editor.name = editor.config = editor.saved = editor.stored = null;
        editor.form = editor.origin = null;
        editor.stale = false;
        page.element("editor_fields").replaceChildren();
        page.element("json").value = "";
    },

    services: {
        label: "services",
        show: () => page.show("view_services"),
        reload: () => page.list_services()
    },

    /* @param origin    page to go back to, the services without it
     * @param section   {title, path, groups, check, restart}: edit only this part
     *                  of a configuration which is there already */
    open: function (type, name, origin, section) {

        const stored = page.configuration(type, name);
        const known = Object.hasOwn(services, type);
        const exists = ov_config.exists(stored);

        page.visit();
        editor.type = type;
        editor.name = name;
        editor.stale = false;
        editor.stored = exists ? structuredClone(stored) : null;
        editor.form = section || (known ? services[type] : null);
        editor.origin = origin || editor.services;
        editor.config = exists ? structuredClone(stored)
            : known ? ov_config.create(services[type], name, page.configurations) : {};

        // a new one is worth to be asked for as soon as something is entered
        editor.saved = JSON.stringify(editor.config);

        page.message();
        page.element("editor_name").textContent = name;
        page.element("editor_service").textContent = page.service_label(type) +
            (section ? ", " + section.title : exists ? "" : ", no configuration yet");
        page.element("editor_restart").textContent =
            (page.daemons_of(type, name).length && known)
                ? (section && section.restart) || services[type].restart || ""
                : page.daemons_of(type, name).length ? ""
                    : "The service is not connected. It gets the configuration once it is.";
        page.element("editor_save").textContent = "Save configuration";
        // not the whole configuration by a page which shows a part of it
        page.element("editor_remove").hidden = !exists || Boolean(section);

        editor.start();
    },

    /* A config file ov_cc does not have: nothing is saved, the result is its
     * text.
     * @param file  {title, label, groups, check, use, done}, see ov_cc_modules.js */
    open_file: function (file, origin) {

        page.visit();
        editor.type = null;
        editor.name = location.hostname;
        editor.form = file;
        editor.origin = origin;
        editor.config = ov_config.create(file, editor.name, page.configurations);
        editor.saved = JSON.stringify(editor.config);

        page.message();
        page.element("editor_name").textContent = file.title;
        page.element("editor_service").textContent = file.label;
        page.element("editor_restart").textContent = file.use;
        page.element("editor_save").textContent = "Show text for the file";
        page.element("editor_remove").hidden = true;

        editor.start();
    },

    start: function () {

        page.element("editor_cancel").textContent = "Back to " + editor.origin.label;
        page.element("view_form").disabled = !editor.form;

        editor.show(!editor.form);
        page.show("view_editor");
        scrollTo(0, 0);
    },

    /* Show the configuration as form or as JSON */
    show: function (json) {

        editor.json = json;
        page.element("view_form").setAttribute("aria-pressed", String(!json));
        page.element("view_json").setAttribute("aria-pressed", String(json));
        page.element("editor_fields").hidden = json;
        page.element("editor_text").hidden = !json;

        if (json) {
            page.element("json").value = JSON.stringify(editor.config, null, 2);
            page.element("editor_unknown").hidden = true;
        } else {
            editor.render();
        }
    },

    /* Take over what was typed as JSON. Throws if it is none. */
    read_json: function () {

        let config = null;

        try {
            config = JSON.parse(page.element("json").value);
        } catch (error) {
            throw new Error("This is no valid JSON: " + error.message);
        }

        if (!is_object(config))
            throw new Error("The configuration has to be a JSON object: { ... }");

        editor.config = config;
    },

    switch_view: function (json) {

        if (json === editor.json)
            return;

        page.message();

        try {
            if (editor.json) editor.read_json();
            editor.show(json);
        } catch (error) {
            page.message(error.message);
        }
    },

    changed: function () {

        if (!editor.config)
            return false;

        if (!editor.json)
            return editor.saved !== JSON.stringify(editor.config);

        try {
            return editor.saved !== JSON.stringify(JSON.parse(page.element("json").value));
        } catch (error) {
            return true;
        }
    },

    /*----------------------------------------------------------------------*/

    render: function () {

        const { groups } = editor.form;
        page.element("editor_fields").replaceChildren(...groups
            .filter(group => ov_config.group_is_shown(group, editor.config))
            .map(editor.render_group));

        // the rest of the configuration is no surprise for a section
        const { path } = editor.form;
        const unknown = ov_config.unknown(editor.form, editor.config)
            .filter(item => !path || item.startsWith(path + "/"));
        const text = page.element("editor_unknown");
        text.hidden = (0 === unknown.length);
        text.textContent = "Not part of this form, but kept as it is (see JSON): " +
            unknown.join(", ");
    },

    /* Build the form again after something changed what is shown. The input
     * used keeps the focus. */
    render_again: function (id) {

        editor.render();
        const input = page.element(id);
        if (input) input.focus();
    },

    render_group: function (group, index) {

        const element = (tag, name, text) => {
            const out = document.createElement(tag);
            if (name) out.className = name;
            if (text) out.textContent = text;
            return out;
        };

        const set = element("fieldset");
        const about = element("div", "about");
        const title = element("h2", "", group.title);
        const fields = element("div", "fields");
        const on = ov_config.group_is_on(group, editor.config);

        title.id = "group_" + index;
        set.setAttribute("aria-labelledby", title.id);
        about.append(title);
        if (group.help) about.append(element("p", "", group.help));

        if (group.toggle || group.optional) {

            const id = "switch_" + index;
            const label = element("label", "check field");
            const input = element("input");
            input.type = "checkbox";
            input.id = id;
            input.checked = on;
            input.addEventListener("change", () => {
                ov_config.switch_group(group, editor.config, input.checked,
                    editor.name, page.configurations);
                editor.render_again(id);
            });
            label.append(input, "Use " + group.title.replace(/^[A-Z](?=[a-z])/, c => c.toLowerCase()));
            fields.append(label);
        }

        if (on)
            for (const field of group.fields)
                if (ov_config.field_is_shown(field, editor.config))
                    fields.append(editor.render_field(field, element));

        set.append(about, fields);
        return set;
    },

    render_field: function (field, element) {

        const id = "field_" + field.path.replace(/[^a-zA-Z0-9]+/g, "_");
        const value = ov_config.get(editor.config, field.path);
        const out = element("div", "field");
        const label = element("label");
        label.htmlFor = id;

        let input = null;

        if ("choice" === field.kind) {

            input = element("select");
            input.append(...field.options.map(([, text], i) => new Option(text, i)));
            let index = field.options.findIndex(([option]) => option === value);

            // neither hidden nor replaced: the service may use another default
            if (-1 === index) {
                input.append(new Option(undefined === value ? "Default" : JSON.stringify(value), -1));
                index = -1;
            }
            input.value = String(index);

        } else if ("lines" === field.kind) {

            input = element("textarea");
            input.rows = field.rows || 6;
            input.spellcheck = false;
            input.required = Boolean(field.required);
            input.value = field.to_text(value);

        } else {

            input = element("input");
            input.type = { number: "number", secret: "password", switch: "checkbox" }[field.kind] || "text";

            if ("switch" === field.kind) {
                input.checked = (true === value);
            } else {
                input.value = (undefined === value) ? ""
                    : ("object" === typeof value) ? JSON.stringify(value) : String(value);
                input.required = Boolean(field.required);
                input.spellcheck = false;
                input.autocapitalize = "none";
                input.autocomplete = ("secret" === field.kind) ? "new-password" : "off";
            }
            if ("number" === field.kind) {
                input.step = field.integer ? 1 : "any";
                if (undefined !== field.min) input.min = field.min;
                if (undefined !== field.max) input.max = field.max;
            }
        }

        input.id = id;
        input.addEventListener("change", () => editor.input(field, input));

        if ("switch" === field.kind) {
            label.className = "check";
            label.append(input, field.label);
            out.append(label);
        } else {
            label.textContent = field.label + ((field.required || "choice" === field.kind) ? "" : " (optional)");
            out.append(label, input);
            input.addEventListener("input", () => editor.input(field, input));
        }

        if (field.help) {
            const help = element("p", "help", field.help);
            help.id = id + "_help";
            input.setAttribute("aria-describedby", help.id);
            out.append(help);
        }

        return out;
    },

    /* Take over what was entered */
    input: function (field, input) {

        const before = ov_config.get(editor.config, field.path);
        let value = input.value.trim();

        if (input.validity.valid)
            input.classList.remove("wrong");

        if ("switch" === field.kind)
            value = input.checked;
        else if ("choice" === field.kind)
            value = ("-1" === input.value) ? before : field.options[Number(input.value)][0];
        else if ("secret" === field.kind)
            value = input.value;
        else if ("lines" === field.kind) {
            try {
                value = field.from_text(value);
                input.setCustomValidity("");
            } catch (error) {
                input.setCustomValidity("wrong line: " + error.message);
                return;
            }
        }
        else if ("number" === field.kind && "" !== value)
            value = Number(value);

        // an empty field is left to the default of the service
        if ("" === value || undefined === value)
            ov_config.remove(editor.config, field.path);
        else
            ov_config.set(editor.config, field.path, value);

        const shows_others = editor.form.groups.some(group =>
            group.fields.some(other => other.when && other.when[0] === field.path));

        if (shows_others && value !== before) {

            // those which are shown now get their initial value
            for (const group of editor.form.groups)
                for (const other of group.fields)
                    if (other.when && other.when[0] === field.path && other.when[1] === value &&
                        undefined === ov_config.get(editor.config, other.path)) {
                        const initial = ov_config.initial(other, editor.name, page.configurations);
                        if (undefined !== initial)
                            ov_config.set(editor.config, other.path, initial);
                    }

            editor.render_again(input.id);
        }
    },

    /*----------------------------------------------------------------------*/

    /* (validationMessage is in the language of the browser) */
    why_invalid: function (input) {

        const label = input.labels[0].textContent.trim();
        const state = input.validity;

        if (state.customError)
            return label + ", " + input.validationMessage;
        if (state.valueMissing)
            return label + ": enter a value.";
        if (state.rangeUnderflow || state.rangeOverflow)
            return label + ": enter a number " + (input.min && input.max
                ? "from " + input.min + " to " + input.max + "."
                : input.min ? "of at least " + input.min + "." : "of at most " + input.max + ".");
        return label + (state.stepMismatch ? ": enter a whole number." : ": enter a number.");
    },

    /* Several pages change the configuration of one service, e.g. modules the
     * one of a vocs: not in place of what somebody else saved meanwhile */
    check_unchanged: async function (type, name) {

        const text = config => sorted(ov_config.exists(config) ? config : {});
        const now = (await ov_cc.get_configurations())[type] || {};

        if (text(now[name]) === text(editor.stored)) // (the list may be loaded again)
            return;

        editor.stale = true;
        throw new Error("The configuration of " + name + " was changed by somebody else " +
            "meanwhile. Go back and open it again, and enter your changes once more.");
    },

    save: async function (lock) {

        const { type, name, form, origin } = editor;

        if (editor.json) {

            editor.read_json();

        } else {

            const invalid = page.element("editor").querySelector("input:invalid, textarea:invalid");

            if (invalid) {
                invalid.classList.add("wrong");
                invalid.focus();
                throw new Error(editor.why_invalid(invalid));
            }

            ov_config.complete(form, editor.config, name, page.configurations);
        }

        const wrong = ov_config.check(type, editor.config) ||
            (form && form.check ? form.check(editor.config, name) : null);

        if (wrong)
            throw new Error(wrong);

        // a file: it is up to the user to save it
        if (null === type) {
            editor.show(true);
            editor.saved = JSON.stringify(editor.config);
            page.element("json").select();
            page.notice(form.done);
            return;
        }

        lock();
        await editor.check_unchanged(type, name);
        await ov_cc.set_configuration(type, name, editor.config);

        await editor.done(origin);

        page.notice("Configuration of " + name + " (" + page.service_label(type) + ") saved. " +
            (page.daemons_of(type, name).length
                ? "The service was told to use it. If it cannot, the reason is in its log."
                : "The service gets it once it connects."));
    },

    /* Back to origin. If it cannot be loaded it is shown as it was: nothing is
     * left within the editor to go on with */
    done: async function (origin, done = "Saved") {

        editor.clear();

        try {
            await origin.reload();
        } catch (error) {
            if (page.signed_in) origin.show(); // (else: at the login already)
            throw new Error(done + ", but this page could not be loaded again: " + error.message);
        }
    },

    remove: async function (lock) {

        const { type, name, origin } = editor;

        if (!confirm("Remove the configuration of " + name + " (" + page.service_label(type) +
            ")?\n\nA service which runs goes on with it until it is restarted."))
            return;

        lock();
        await editor.check_unchanged(type, name);
        await ov_cc.set_configuration(type, name, {});

        await editor.done(origin, "Removed");
        page.notice("Configuration of " + name + " (" + page.service_label(type) + ") removed.");
    }
};

page.init();

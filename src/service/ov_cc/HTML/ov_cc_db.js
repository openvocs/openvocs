/*
 *      ov_cc_db.js
 *
 *      Users, roles, loops, projects and domains.
 *
 *      What is edited is one domain with all of its projects, or one project
 *      for those who are admin of nothing else. It is loaded as a whole
 *      (db_get), changed here, and saved as a whole (db_update). ov_cc sends
 *      it to each vocs.
 *
 *          scope (domain or project)
 *              users : { <id> : { id, name } }
 *              roles : { <id> : { id, name, users : { <user> : null } } }
 *              loops : { <id> : { id, name, multicast : { host, port },
 *                                 roles : { <role> : true (talk)
 *                                                  | false (listen) } } }
 *
 *      IDs are unique over all scopes, but the role "admin": each scope has its
 *      own one, whose users may edit the scope. Whatever is not known here is
 *      kept as it is.
 */
"use strict";

const ADMIN = "admin";

/* Shortest new password ov_cc takes by default ("db"/"password"/"min_length"
 * of its config). A hint only: ov_cc checks it, with its own setting. */
const PASSWORD_MIN_LENGTH = 12;

/* Key of a user: the first authenticator may be set up */
const MFA_ENROL = "mfa_enrol";

/* What the "errors" of db_update_password tell, by field */
const PASSWORD_FIELDS = {
    current_password: "Your current password",
    password: "New password"
};

/* Element with properties and children. Names are chosen by users: they are
 * text, never markup. */
function create(tag, properties, ...children) {

    const { aria, ...others } = properties || {};
    const element = Object.assign(document.createElement(tag), others);

    if (aria) element.setAttribute("aria-label", aria);
    element.append(...children);
    return element;
}

/* JSON to compare: the order of the keys does not matter */
function sorted(value) {

    return JSON.stringify(value, (key, item) => is_object(item)
        ? Object.fromEntries(Object.entries(item).sort(([a], [b]) => a < b ? -1 : 1)) : item);
}

const db = {

    entity: null,       // {type, id} of what is edited
    data: null,         // its content
    saved: null,        // the same as it was loaded, see sorted
    passwords: {},      // user -> new password, set after the save
    current_password: "", // of the user signed in, needed to change its own
    view: "users",

    views: {
        projects: "Domain and projects",
        users: "Users",
        roles: "Roles",
        loops: "Loops",
        user_roles: "Users in roles",
        loop_roles: "Loops of roles",
        json: "JSON"
    },

    /*
     *  ------------------------------------------------------------------------
     *
     *  DATA
     *
     *  ------------------------------------------------------------------------
     */

    /* The domain and its projects, or the project: [{id, label, data}] */
    scopes: function () {

        const own = { id: "", label: db.entity.id, data: db.data };

        return [own, ...Object.entries(db.data.projects || {})
            .map(([id, data]) => ({ id, label: id, data }))];
    },

    /* Those to be shown: the ones of the domain are part of each project */
    shown_scopes: function () {

        const shown = page.element("db_shown").value;
        return db.scopes().filter(scope => !shown || !scope.id || scope.id === shown);
    },

    /* Users, roles or loops of some scopes: [{scope, id, item}] */
    items: function (kind, scopes) {

        return (scopes || db.shown_scopes()).flatMap(scope =>
            Object.entries(scope.data[kind] || {}).map(([id, item]) => ({ scope, id, item })))
            .sort((a, b) => db.name(a).localeCompare(db.name(b), undefined, { numeric: true }));
    },

    name: entry => (entry.item && entry.item.name) || entry.id,

    /* Entries which are used, but part of none of the scopes, e.g. users of the
     * domain for the admin of a project: shown by their ID */
    others: function (kind, used) {

        const known = new Set(db.items(kind, db.scopes()).map(entry => entry.id));
        return [...new Set(used)].filter(id => !known.has(id)).sort()
            .map(id => ({ scope: null, id, item: null }));
    },

    changed: function () {

        if (null === db.data)
            return false;

        try {
            db.read_json();
        } catch (error) {
            return true;
        }

        return db.saved !== sorted(db.data) || 0 < Object.keys(db.passwords).length;
    },

    add: function (kind, scope, item) {

        if (!item.id)
            throw new Error("Enter an ID.");

        const admin = "roles" === kind && ADMIN === item.id;
        const same = admin ? [scope] : db.scopes();

        if (same.some(other => Object.hasOwn(other.data[kind] || {}, item.id)))
            throw new Error("The ID " + item.id + " is in use already.");

        scope.data[kind] = scope.data[kind] || {};
        scope.data[kind][item.id] = item;
    },

    /* Remove an entry and whatever refers to it */
    remove: function (kind, entry) {

        delete entry.scope.data[kind][entry.id];

        if ("users" === kind) {
            delete db.passwords[entry.id];
            for (const { item } of db.items("roles", db.scopes()))
                if (item.users) delete item.users[entry.id];
        }

        if ("roles" === kind && ADMIN !== entry.id)
            for (const { item } of db.items("loops", db.scopes()))
                if (item.roles) delete item.roles[entry.id];

        if ("loops" === kind)
            for (const { item } of db.items("roles", db.scopes()))
                if (item.layout) delete item.layout[entry.id];
    },

    /*
     *  ------------------------------------------------------------------------
     *
     *  LOAD AND SAVE
     *
     *  ------------------------------------------------------------------------
     */

    /* Nothing is left of it once signed out */
    clear: function () {

        db.entity = db.data = db.saved = null;
        db.passwords = {};
        db.current_password = "";
        page.element("db_content").replaceChildren();
    },

    /* @param selected  entity to edit, the first one if there is no such */
    open: async function (selected) {

        const is_shown = page.visit();
        const [{ domains }, { projects }] = await Promise.all([
            ov_cc.request("db_get_admin_domains"), ov_cc.request("db_get_admin_projects")]);
        if (!is_shown()) return;

        const options = domains.sort().map(id =>
            new Option("Domain " + id, JSON.stringify({ type: "domain", id })));

        // the ones of the domains are edited with the domain
        for (const [id, project] of Object.entries(projects || {}))
            if (!domains.includes(project && project.domain))
                options.push(new Option("Project " + id, JSON.stringify({ type: "project", id })));

        if (0 === options.length)
            throw new Error("You are not admin of a domain or project.");

        const select = page.element("db_entity");
        select.replaceChildren(...options);

        const wanted = selected && JSON.stringify(selected);
        if (options.some(option => option.value === wanted)) select.value = wanted;

        await db.load();
        if (!is_shown()) return;
        page.show("view_db");
        page.current("db");
    },

    load: async function () {

        const entity = JSON.parse(page.element("db_entity").value);
        const { data } = await ov_cc.request("db_get", entity);

        if (!is_object(data))
            throw new Error("There is no " + entity.type + " " + entity.id + " any more.");

        db.entity = entity;
        db.data = data;
        db.saved = sorted(data);
        db.passwords = {};
        db.current_password = "";

        page.element("db_shown").replaceChildren(
            new Option("domain" === entity.type ? "Domain and all projects" : entity.id, ""),
            ...db.scopes().slice(1).map(({ id }) => new Option("Project " + id, id)));

        db.render();
    },

    discard: async function (lock) {

        lock();
        await db.load();
        page.notice("Changes discarded.");
    },

    /* May the user edit the entity with these data? */
    is_admin: data => Object.hasOwn(((data.roles || {})[ADMIN] || {}).users || {}, page.user),

    /* Why a password was refused, from the "errors" of the response */
    password_error: function (error) {

        const errors = error.errors || {};
        const told = Object.entries(PASSWORD_FIELDS)
            .filter(([key]) => "string" === typeof errors[key])
            .map(([key, label]) => label + ": " + errors[key]);

        return told.length ? told.join(", ") : error.message;
    },

    /* Change a password. Whoever changes the own one tells the current one as
     * well, an admin who sets the one of another user does not. */
    update_password: function (user, password) {

        const parameter = { user, password };
        if (user === page.user) parameter.current_password = db.current_password;
        return ov_cc.request("db_update_password", parameter);
    },

    /* Whether the first authenticator may be set up is changed by ov_cc as well,
     * e.g. by a login: no change of somebody else, and what is there now stays */
    keep_enrolment: function (now) {

        const users = data => Object.fromEntries([data, ...Object.values(data.projects || {})]
            .flatMap(scope => Object.entries(scope.users || {})).filter(([, user]) => is_object(user)));
        const take = (data, id, from) => {
            if (from && Object.hasOwn(from, MFA_ENROL)) data[id][MFA_ENROL] = from[MFA_ENROL];
            else delete data[id][MFA_ENROL];
        };

        const saved = JSON.parse(db.saved);
        const [before, there, mine] = [users(saved), users(now), users(db.data)];

        for (const id of Object.keys(before)) {
            if (!there[id]) continue;
            // (not if it was changed here, within the JSON)
            if (mine[id] && mine[id][MFA_ENROL] === before[id][MFA_ENROL])
                take(mine, id, there[id]);
            take(before, id, there[id]);
        }

        db.saved = sorted(saved);
    },

    /* The loops which are new or changed: what is no group is saved, and the
     * loop is silent */
    check_groups: function () {

        const saved = JSON.parse(db.saved);
        const before = new Map([saved, ...Object.values(saved.projects || {})]
            .flatMap(scope => Object.entries(scope.loops || {})));

        for (const { id, item } of db.items("loops", db.scopes())) {

            const group = item && item.multicast;
            const former = (before.get(id) || {}).multicast;
            if (!group || (former && former.host === group.host && former.port === group.port))
                continue;

            const parts = /^\d{1,3}(\.\d{1,3}){3}$/.test(group.host) ? group.host.split(".").map(Number) : [];
            if (4 !== parts.length || parts[0] < 224 || parts[0] > 239 || parts.some(part => part > 255))
                throw new Error("Loop " + id + ": enter a multicast address from 224.0.0.0 to 239.255.255.255.");
            if (!Number.isInteger(group.port) || group.port < 1 || group.port > 65535)
                throw new Error("Loop " + id + ": enter a port from 1 to 65535.");
        }
    },

    save: async function (lock) {

        db.read_json();

        if (!db.changed())
            return page.notice("Nothing was changed.");

        if (Object.hasOwn(db.passwords, page.user) && !db.current_password)
            throw new Error("Enter your current password to change your own one.");

        db.check_groups();

        if (db.is_admin(JSON.parse(db.saved)) && !db.is_admin(db.data) &&
            !confirm("You are no admin of " + db.entity.id + " any more with these changes. Save them?"))
            return;

        lock();

        // saved as a whole: not in place of what somebody else did meanwhile
        const { entity } = db;
        const { data } = await ov_cc.request("db_get", entity);

        if (!is_object(data))
            throw new Error("There is no " + entity.type + " " + entity.id + " any more.");

        db.keep_enrolment(data);
        if ("json" === db.view) // (it is read again if this is refused)
            page.element("db_json").value = JSON.stringify(db.data, null, 2);

        if (db.saved !== sorted(data))
            throw new Error(entity.id + " was changed by somebody else meanwhile. " +
                "Discard your changes to load it, and enter them again.");

        const updated = await ov_cc.request("db_update", { ...entity, data: db.data });
        let unwritten = Boolean(updated && updated.errors);

        const failed = [];

        for (const [user, password] of Object.entries(db.passwords)) {
            await db.update_password(user, password)
                .then(response => { unwritten = unwritten || Boolean(response && response.errors); })
                .catch(error => failed.push(user + " (" + db.password_error(error) + ")"));
            if (db.entity !== entity) // (cleared with the end of the connection)
                throw new Error("The connection was closed. Sign in again: not all passwords were saved.");
        }

        // done, whatever happens from here on
        db.current_password = "";
        db.passwords = {};
        db.saved = sorted(db.data);

        const told = [
            unwritten ? "Saved and sent to each vocs, but ov_cc could not write it to its disk (see its log). " +
                "It tries again later: a restart before that loses the changes." : "",
            failed.length ? "Saved, but not the passwords of: " + failed.join(", ") : ""
        ].filter(Boolean).join(" ");

        const admin = db.is_admin(db.data);

        try {
            await db.open(entity);
        } catch (error) {
            // (whoever is admin of nothing any more has nothing to edit)
            if (admin || !page.signed_in) throw error;
            db.clear();
            page.show("view_services");
            page.current("services");
        }

        if (told)
            throw new Error(told);

        page.notice("Saved and sent to each vocs.");
    },

    create_domain: async function (id, lock) {

        if (!id)
            throw new Error("Enter the ID of the new domain.");
        if (db.changed())
            throw new Error("Save or discard your changes first.");

        lock();
        await ov_cc.request("db_create",
            { type: "domain", id, scope: { type: "domain", id: db.entity.id } });
        await db.open({ type: "domain", id });
        page.notice("Domain created. You are its admin.");
    },

    reset_mfa: async function (user) {

        if (!confirm("Reset the authenticator of " + user + "?\n\nWhoever signs in next with the " +
            "password of this user sets up a new one (a user without one gets the first one this way):" +
            " make sure that it was " + user +
            " who asked for it. The user is signed out everywhere."))
            return;

        await ov_cc.reset_mfa(user);
        page.notice("The authenticator of " + user + " was reset.");
    },

    ldap_import: async function (lock) {

        if (db.changed())
            throw new Error("Save or discard your changes first.");

        lock();

        await ov_cc.request("db_ldap_import", { domain: db.entity.id });
        await db.load();
        page.notice("Users imported from LDAP and sent to each vocs.");
    },

    /*
     *  ------------------------------------------------------------------------
     *
     *  VIEWS
     *
     *  ------------------------------------------------------------------------
     */

    render: function () {

        page.element("db_views").replaceChildren(...Object.entries(db.views).map(([view, label]) => {
            const button = create("button", { type: "button", onclick: () => db.show(view) }, label);
            button.setAttribute("aria-pressed", String(view === db.view));
            return button;
        }));

        page.element("db_content").replaceChildren(...db["render_" + db.view]());
        db.touched();
    },

    show: function (view) {

        page.message();

        try {
            db.read_json();
            db.view = view;
            db.render();
        } catch (error) {
            page.message(error.message);
        }
    },

    /* To be called after each change */
    touched: function () {

        const json = "json" === db.view; // not read before it is needed
        page.element("db_save").disabled = page.element("db_discard").disabled =
            !json && !db.changed();
    },

    /* Run the action of a button, which changes the data only */
    act: function (action) {

        page.message();

        try {
            action();
            db.render();
        } catch (error) {
            page.message(error.message);
        }
    },

    input: function (aria, value, changed, properties) {

        return create("input", {
            aria, value: value ?? "", autocomplete: "off",
            oninput: event => { changed(event.target.value.trim()); db.touched(); },
            ...properties
        });
    },

    /* A row may have one cell more than there are columns, for its buttons */
    table: function (columns, rows) {

        const buttons = rows.some(cells => cells.length > columns.length);

        return create("div", { className: "scroll" }, create("table", {},
            create("thead", {}, create("tr", {},
                ...columns.map(text => create("th", { scope: "col" }, text)),
                ...(buttons ? [create("td")] : []))),
            create("tbody", {}, ...rows.map(cells => create("tr", {},
                ...cells.map(cell => create("td", {}, cell)))))));
    },

    remove_button: (kind, entry) => create("button", {
        type: "button", className: "quiet", aria: "Remove " + db.name(entry),
        onclick: () => db.act(() => db.remove(kind, entry))
    }, "Remove"),

    name_input: entry => db.input("Name of " + entry.id, entry.item.name,
        value => { entry.item.name = value || null; }),

    /* Form to add something. fields: { key: [label, properties] }
     * @param add   called with the scope and an object of all values */
    add_form: function (title, fields, add) {

        const inputs = Object.fromEntries(Object.entries(fields).map(([key, [, properties]]) =>
            [key, create("input", { autocomplete: "off", autocapitalize: "none", spellcheck: false, ...properties })]));

        const scopes = db.shown_scopes();
        const scope = create("select", {}, ...scopes.map((item, index) =>
            new Option(db.scope_label(item), index)));
        scope.value = String(scopes.length > 1 && page.element("db_shown").value ? 1 : 0);

        return create("form", {
            className: "add",
            onsubmit: event => {
                event.preventDefault();
                db.act(() => add(scopes[scope.value], Object.fromEntries(
                    Object.entries(inputs).map(([key, input]) => [key,
                        "password" === input.type ? input.value : input.value.trim()]))));
            }
        },
            create("h2", {}, title),
            ...Object.entries(fields).map(([key, [label]]) =>
                create("label", {}, label, inputs[key])),
            create("label", { hidden: 1 === scopes.length }, "Part of", scope),
            create("button", { type: "submit" }, "Add"));
    },

    scope_label: scope => !scope ? "not part of " + db.entity.id
        : (scope.id || "project" === db.entity.type ? "Project " : "Domain ") + scope.label,

    /*----------------------------------------------------------------------*/

    render_projects: function () {

        const count = (scope, kind) => String(Object.keys(scope.data[kind] || {}).length);
        const scopes = db.scopes();
        const domain = "domain" === db.entity.type;

        const rows = scopes.map(scope => [
            db.scope_label(scope),
            db.input("Name of " + scope.label, scope.data.name,
                value => { scope.data.name = value || null; }),
            count(scope, "users"), count(scope, "roles"), count(scope, "loops"),
            !scope.id ? "" : create("button", {
                type: "button", className: "quiet", aria: "Remove project " + scope.id,
                onclick: () => db.act(() => {
                    for (const kind of ["users", "roles", "loops"])
                        for (const id of Object.keys(scope.data[kind] || {}))
                            db.remove(kind, { scope, id });
                    delete db.data.projects[scope.id];
                    const shown = page.element("db_shown");
                    for (const option of [...shown.options])
                        if (option.value === scope.id) option.remove();
                    shown.value = "";
                })
            }, "Remove")
        ]);

        const table = db.table(["", "Name", "Users", "Roles", "Loops"], rows);
        if (!domain) return [table];

        const id_input = () =>
            create("input", { autocomplete: "off", autocapitalize: "none", spellcheck: false });

        const id = id_input();
        const project = id_input();

        return [table,
            create("form", {
                className: "add",
                onsubmit: event => {
                    event.preventDefault();
                    db.act(() => {
                        const id = project.value.trim();
                        db.add("projects", scopes[0],
                            { id, name: null, users: {}, roles: {}, loops: {} });
                        page.element("db_shown").append(new Option("Project " + id, id));
                    });
                }
            }, create("h2", {}, "New project"), create("label", {}, "ID", project),
                create("button", { type: "submit" }, "Add")),
            create("form", {
                className: "add",
                onsubmit: event => {
                    event.preventDefault();
                    page.run(event.submitter, lock => db.create_domain(id.value.trim(), lock),
                        page.element("view_db"));
                }
            }, create("h2", {}, "New domain"), create("label", {}, "ID", id),
                create("button", { type: "submit" }, "Create"))];
    },

    /* Told while typing, not checked: ov_cc may be configured otherwise */
    password_hint: function (user, password) {

        if (password && password.length < PASSWORD_MIN_LENGTH)
            page.notice("The new password of " + user + " is shorter than " +
                PASSWORD_MIN_LENGTH + " characters: ov_cc refuses it, unless it is configured otherwise.");
        else if (password && password === user)
            page.notice("The new password of " + user + " is its ID: ov_cc refuses it.");
        else
            page.notice("");
    },

    render_users: function () {

        // not trimmed: a password may start or end with a blank
        const password = entry => {

            const input = db.input("New password of " + entry.id, db.passwords[entry.id],
                () => {
                    if (input.value) db.passwords[entry.id] = input.value;
                    else delete db.passwords[entry.id];
                    db.password_hint(entry.id, input.value);
                }, { type: "password", autocomplete: "new-password", placeholder: "Unchanged" });

            if (entry.id !== page.user)
                return input;

            // the own one: ov_cc wants the current one as well
            const current = db.input("Your current password", db.current_password,
                () => { db.current_password = current.value; },
                { type: "password", autocomplete: "current-password", placeholder: "Current password" });

            return create("div", { className: "passwords" }, input, current);
        };

        const rows = db.items("users").map(entry => [
            entry.id, db.name_input(entry), db.scope_label(entry.scope),
            entry.item.ldap ? "Set in LDAP" : password(entry),
            // the own one is in use right now
            entry.id === page.user ? "" : create("button", {
                type: "button", className: "quiet",
                aria: "Reset authenticator of " + entry.id,
                onclick: event => page.run(event.currentTarget, () => db.reset_mfa(entry.id))
            }, "Reset"),
            db.remove_button("users", entry)]);

        const out = [db.table(["ID", "Name", "Part of", "New password", "Authenticator"], rows),
            db.add_form("New user", {
                id: ["ID"], name: ["Name"],
                password: ["Password", { type: "password", autocomplete: "new-password" }]
            }, (scope, { id, name, password }) => {
                db.add("users", scope, { id, name: name || null });
                if (password) db.passwords[id] = password;
                db.password_hint(id, password);
            })];

        if ("domain" === db.entity.type)
            out.push(create("button", {
                type: "button", id: "db_ldap", className: "quiet",
                onclick: event => page.run(event.currentTarget, db.ldap_import, page.element("view_db"))
            }, "Import users from LDAP"));

        return out;
    },

    render_roles: function () {

        const rows = db.items("roles").map(entry => [
            entry.id, ADMIN === entry.id ? "May edit all of it" : db.name_input(entry),
            db.scope_label(entry.scope), db.remove_button("roles", entry)]);

        return [db.table(["ID", "Name", "Part of"], rows),
            db.add_form("New role", { id: ["ID"], name: ["Name"] }, (scope, { id, name }) =>
                db.add("roles", scope, { id, name: name || null, users: {} }))];
    },

    render_loops: function () {

        const multicast = (entry, key, label, read, properties) => db.input(
            label + " of " + entry.id, (entry.item.multicast || {})[key],
            value => { entry.item.multicast = { ...entry.item.multicast, [key]: read(value) }; },
            properties);

        const port = { type: "number", min: 1, max: 65535 };
        const loops = db.items("loops", db.scopes());
        const rows = db.items("loops").map(entry => [
            entry.id, db.name_input(entry),
            multicast(entry, "host", "Multicast address", value => value),
            multicast(entry, "port", "Port", Number, port),
            db.scope_label(entry.scope), db.remove_button("loops", entry)]);

        // each loop needs a group of its own: the next port of the last one
        const last = loops.map(({ item }) => item.multicast || {})
            .reduce((a, b) => (b.port || 0) > (a.port || 0) ? b : a, {});

        return [db.table(["ID", "Name", "Multicast address", "Port", "Part of"], rows),
            db.add_form("New loop", {
                id: ["ID"], name: ["Name"],
                host: ["Multicast address", { value: last.host || "239.255.0.1" }],
                port: ["Port", { ...port, value: Math.min((last.port || 19999) + 1, 65535) }]
            }, (scope, { id, name, host, port }) => {

                const same = loops.find(({ item }) => item.multicast &&
                    item.multicast.host === host && item.multicast.port === Number(port));
                if (same)
                    throw new Error("Address and port are used by the loop " + db.name(same) + ".");

                db.add("loops", scope, {
                    id, name: name || null, multicast: { host, port: Number(port) }, roles: {}
                });
            })];
    },

    /*
     *  ------------------------------------------------------------------------
     *
     *  MATRICES
     *
     *  ------------------------------------------------------------------------
     */

    /* @param cell  called with row and column, returns the content */
    matrix: function (corner, rows, columns, cell) {

        if (0 === rows.length || 0 === columns.length)
            return create("p", {}, "Nothing to assign yet. Add " +
                corner.toLowerCase().replace(" / ", " and ") + " first.");

        const head = (entry, scope) => {
            return create("th", { scope, title: entry.id }, db.name(entry),
                create("span", { className: "details" },
                    entry.scope ? entry.scope.label : db.scope_label(null)));
        };

        return create("div", { className: "scroll matrix" }, create("table", {},
            create("thead", {}, create("tr", {}, create("td", {}, corner),
                ...columns.map(column => head(column, "col")))),
            create("tbody", {}, ...rows.map(row => create("tr", {}, head(row, "row"),
                ...columns.map(column => create("td", {}, cell(row, column))))))));
    },

    render_user_roles: function () {

        const roles = db.items("roles");
        const users = [...db.items("users"),
            ...db.others("users", roles.flatMap(({ item }) => Object.keys(item.users || {})))];

        return [
            create("p", { className: "help" }, "Select the roles of each user. Users of the role " +
                ADMIN + " may edit the domain or project it is part of."),
            db.matrix("Users / Roles", users, roles, (user, role) => create("input", {
                type: "checkbox", checked: Object.hasOwn(role.item.users || {}, user.id),
                aria: db.name(user) + " has the role " + db.name(role) + ", " + db.scope_label(role.scope),
                onchange: event => {
                    role.item.users = role.item.users || {};
                    if (event.target.checked) role.item.users[user.id] = null;
                    else delete role.item.users[user.id];
                    db.touched();
                }
            }))];
    },

    render_loop_roles: function () {

        const loops = db.items("loops");
        const roles = [...db.items("roles").filter(({ id }) => ADMIN !== id),
            ...db.others("roles", loops.flatMap(({ item }) => Object.keys(item.roles || {})))];

        const cell = (loop, role) => {

            const button = create("button", { type: "button" });
            const states = [undefined, false, true]; // as in the DB

            const show = () => {
                const state = (loop.item.roles || {})[role.id];
                const text = true === state ? "Talk" : undefined === state ? "None" : "Listen";
                button.textContent = text;
                button.className = "state " + text.toLowerCase();
                button.setAttribute("aria-label",
                    db.name(loop) + ", role " + db.name(role) + ": " + text);
            };

            button.addEventListener("click", () => {

                loop.item.roles = loop.item.roles || {};
                const state = loop.item.roles[role.id];
                const next = states[(states.indexOf(state ?? (role.id in loop.item.roles
                    ? false : undefined)) + 1) % states.length];

                if (undefined === next) delete loop.item.roles[role.id];
                else loop.item.roles[role.id] = next;

                show();
                db.touched();
            });

            show();
            return button;
        };

        return [
            create("p", { className: "help" },
                "Click to change what a role may do in a loop: none, listen, or listen and talk."),
            db.matrix("Loops / Roles", loops, roles, cell)];
    },

    /*----------------------------------------------------------------------*/

    /* All of it, with what has no view of its own (e.g. layouts) */
    render_json: () => [create("textarea", {
        id: "db_json", rows: 28, spellcheck: false, aria: "Content as JSON",
        value: JSON.stringify(db.data, null, 2)
    })],

    /* Take over what was typed as JSON. Throws if it is none. */
    read_json: function () {

        const text = page.element("db_json");
        if (!text || "json" !== db.view) return;

        let data = null;

        try {
            data = JSON.parse(text.value);
        } catch (error) {
            throw new Error("This is no valid JSON: " + error.message);
        }

        if (!is_object(data))
            throw new Error("This has to be a JSON object: { ... }");

        db.data = data;
    },

    /*----------------------------------------------------------------------*/

    may_leave: () => !db.changed() || confirm("Leave without saving your changes?"),

    init: function () {

        // (the button is enabled once the action is done)
        for (const [id, action] of [["db_save", db.save], ["db_discard", db.discard]])
            page.element(id).addEventListener("click", event =>
                page.run(event.currentTarget, action, page.element("view_db")).then(() => { if (db.data) db.touched(); }));

        page.element("db_shown").addEventListener("change", () => db.show(db.view));

        page.element("db_entity").addEventListener("change", event => {

            const select = event.currentTarget;
            const reset = () => { if (db.entity) select.value = JSON.stringify(db.entity); };

            if (!db.may_leave()) return reset();

            // (locked: what is entered meanwhile is lost. Not loaded: the one
            // before is edited still)
            page.run(select, async lock => {
                lock();
                try {
                    await db.load();
                } catch (error) {
                    reset();
                    throw error;
                }
            }, page.element("view_db"));
        });

        page.element("db_close").addEventListener("click", () => {

            if (!db.may_leave()) return;
            db.clear();
            page.message();
            page.show("view_services");
            page.current("services");
        });
    }
};

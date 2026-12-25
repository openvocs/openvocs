/*
 *      ov_cc_modules.js
 *
 *      Modules add functions to this page without a change of it: a directory
 *      each, modules/<id>/module.js, loaded if modules/modules.json names the
 *      id. None is part of this repository: the ones of SIP, recorder and others
 *      copy theirs to here, see ../MODULES.md, also for how to write one.
 *
 *      They are part of the page, so they use its connection: there is one login,
 *      and it is gone for all of them once the user signs out.
 *
 *      A module is no sandbox: it may do whatever the user may do here.
 */
"use strict";

/* Version of the interface below. To be changed with each change which is not
 * compatible: a module for another version is not loaded. */
const MODULES_VERSION = 1;

const modules = {

    all: [],        // {id, title, help, services, sections, files, render}
    failed: [],     // IDs of those which could not be loaded
    shown: null,
    loaded: null,   // promise, resolved once all of them were tried

    /* What a module gets */
    api: {

        version: MODULES_VERSION,

        /* @returns a promise of the response of ov_cc */
        request: async function (event, parameter) {

            // a new connection would have no login
            if (!page.signed_in) throw new Error("Sign in first.");
            return ov_cc.request(event, parameter);
        },

        // events of the server which are no response
        listen: (event, callback) => ov_cc.listen(event, callback),

        user: () => page.user,
        create: (tag, properties, ...children) => create(tag, properties, ...children),
        run: (button, action) => page.run(button, action),
        notice: text => page.notice(text),

        // to describe configurations, see ov_cc_config.js
        config: ov_config,
        socket_fields, from_service, certificate,
        dir: DIR,
        password_file: SERVICES_PASSWORD_FILE,
        this_host: THIS_HOST
    },

    /*
     *  ------------------------------------------------------------------------
     *
     *  LOAD
     *
     *  ------------------------------------------------------------------------
     */

    load: async function () {

        let ids = null;

        try {
            const response = await fetch("modules/modules.json", { cache: "no-cache" });
            if (404 === response.status) return;
            if (!response.ok) throw new Error("status " + response.status);
            ids = await response.json();
            if (!Array.isArray(ids)) throw new Error("no list");
        } catch (error) {
            console.error("ov_cc: modules.json: " + error.message);
            modules.failed.push("modules.json");
            return;
        }

        // one which fails is left out, the others work without it
        const results = await Promise.allSettled(ids.map(modules.load_one));

        results.forEach((result, index) => {
            try {
                if ("rejected" === result.status) throw result.reason;
                modules.add(result.value);
            } catch (error) {
                console.error("ov_cc: module " + ids[index] + ": " + error.message);
                modules.failed.push(String(ids[index]));
            }
        });
    },

    load_one: async function (id) {

        // part of a path
        if ("string" !== typeof id || !/^[a-z0-9_-]+$/.test(id))
            throw new Error("the ID may have a-z, 0-9, _ and - only");

        const source = await import("./modules/" + id + "/module.js");

        if (MODULES_VERSION !== source.version)
            throw new Error("made for version " + source.version + ", this is " + MODULES_VERSION);

        const { title, help, services, sections, files, render } = source.default(modules.api);

        if (!title) throw new Error("no title");

        return {
            id, title, help: help || "", services: services || {},
            sections: sections || [], files: files || [], render
        };
    },

    add: function (module) {

        if (modules.all.some(({ id }) => id === module.id))
            throw new Error("is there twice");

        for (const type of Object.keys(module.services))
            if (Object.hasOwn(services, type))
                throw new Error("the service " + type + " is there already");

        Object.assign(services, module.services);
        modules.all.push(module);
    },

    /* For the navigation, see page.navigation */
    pages: () => modules.all.map(module =>
        ["module " + module.id, module.title, () => modules.open(module)]),

    /*
     *  ------------------------------------------------------------------------
     *
     *  PAGE
     *
     *  ------------------------------------------------------------------------
     */

    /* Nothing is left of it once signed out */
    clear: function () {

        modules.shown = null;
        page.element("module_content").replaceChildren();
    },

    open: async function (module) {

        const is_shown = page.visit();
        await page.load();
        if (is_shown()) await modules.show(module);
    },

    /* Show the page with what is loaded already */
    show: async function (module) {

        modules.shown = module;
        page.element("module_title").textContent = module.title;
        page.element("module_help").textContent = module.help;

        page.element("module_content").replaceChildren(
            ...Object.entries(module.services).map(([type, service]) =>
                modules.render_service(module, type, service)),
            ...module.sections.map(section => modules.render_section(module, section)),
            ...module.files.map(file => modules.render_file(module, file)));

        page.show("view_module");
        page.current("module " + module.id);

        if (!module.render) return;

        const own = create("div", { className: "part" });
        page.element("module_content").append(own);

        const content = await module.render();

        // left meanwhile, or shown again: not part of the page any more
        if (own.isConnected) own.append(...content);
    },

    origin: module => ({
        label: module.title,
        show: () => modules.show(module).catch(error => page.message(error.message)),
        reload: () => modules.open(module)
    }),

    part: (title, help, ...content) => create("div", { className: "part" },
        create("h2", {}, title), ...(help ? [create("p", {}, help)] : []), ...content),

    entries: function (columns, rows) {

        const table = db.table(columns, rows);
        table.classList.add("entries");
        return table;
    },

    connection: function (type, name) {

        const count = page.daemons_of(type, name).length;

        return create("span", { className: count ? "good" : "" },
            0 === count ? "Not connected" : 1 === count ? "Connected" : "Connected (" + count + ")");
    },

    /* A service of the module: those which are there, and a form for new ones */
    render_service: function (module, type, service) {

        const origin = modules.origin(module);
        const all = page.all_services().filter(([other]) => other === type);

        const rows = all.map(([, name]) => {

            const exists = ov_config.exists(page.configuration(type, name));

            return service.own_config
                ? [name, modules.connection(type, name), "In a file at its host", ""]
                : [name, modules.connection(type, name), exists ? "Saved" : "None, the service waits for it",
                    page.edit_button(exists ? "Edit" : "Create", service.label + " " + name,
                        () => editor.open(type, name, origin))];
        });

        const content = [all.length
            ? modules.entries(["Name", "Connection", "Configuration"], rows)
            : create("p", {}, service.own_config ? "None is connected."
                : "None is connected, and none has a configuration.")];

        if (!service.own_config) {

            const input = create("input",
                { autocomplete: "off", autocapitalize: "none", spellcheck: false, required: true });

            content.push(create("form", {
                className: "add",
                onsubmit: event => {
                    event.preventDefault();
                    const name = input.value.trim();
                    const wrong = page.wrong_name(name);
                    if (wrong) return page.message(wrong);
                    const exists = ov_config.exists(page.configuration(type, name));
                    editor.open(type, name, origin);
                    if (exists)
                        page.notice("This service has a configuration already. You can change it here.");
                }
            }, create("label", {}, "Name of another one", input),
                create("button", { type: "submit" }, "New configuration")));
        }

        return modules.part(service.title || service.label, service.help, ...content);
    },

    /* A part of the configurations of another service */
    render_section: function (module, section) {

        const origin = modules.origin(module);
        const type = section.service;
        const names = Object.entries(page.configurations[type] || {})
            .filter(([, config]) => ov_config.exists(config))
            .map(([name]) => name).sort((a, b) => a.localeCompare(b));

        const rows = names.map(name => {

            const on = undefined !== ov_config.get(page.configuration(type, name), section.path);

            return [name, modules.connection(type, name), on ? "Used" : "Not used",
                page.edit_button("Edit", page.service_label(type) + " " + name + ", " + section.title,
                    () => editor.open(type, name, origin, section))];
        });

        return modules.part(section.title, section.help, names.length
            ? modules.entries([page.service_label(type), "Connection", module.title], rows)
            : create("p", {}, "There is no configuration of a " + page.service_label(type) +
                " yet. Create one at the page Services first."));
    },

    /* A config file ov_cc does not have */
    render_file: (module, file) => modules.part(file.title, file.help,
        create("button", {
            type: "button", onclick: () => editor.open_file(file, modules.origin(module))
        }, "Create text for the file")),

    init: function () {

        page.element("module_refresh").addEventListener("click", event => {
            const module = modules.shown;
            page.run(event.currentTarget, () => modules.open(module));
        });

        modules.loaded = modules.load();
    }
};

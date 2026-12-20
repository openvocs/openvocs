/*
 *      ov_cc_live.js
 *
 *      The clients of each vocs, as they are now, and messages to them
 *      (admin_state and admin_broadcast, see ov_core_admin.h).
 *
 *      ov_cc asks each vocs and answers once all of them answered, or after a
 *      few seconds. Each vocs is told with a status: "ok", or why there is
 *      nothing of it ("timeout", "not_supported" for an older one, ...).
 *
 *      Admins of domains see and reach the clients of their domains only, the
 *      admins of ov_cc ("admins" of its config) each one. ov_cc takes one
 *      request of an admin at a time, and not more than one each second.
 *
 *      Nothing of it is part of the DB: no user, role or loop is changed here.
 */
"use strict";

/* What a vocs did not answer, by status */
const LIVE_STATUS = {
    ok: "",
    timeout: "did not answer in time",
    not_supported: "is too old for this page",
    not_asked: "was not asked: too many services",
    too_large: "answered too much",
    error: "failed"
};

/* What a voice client does with a broadcast, by the "type" of its message */
const LIVE_MESSAGES = {
    page_update: "Reload the voice client",
    server_switch: "Switch to another server",
    json: "Other message (JSON)"
};

const live = {

    /*
     *  ------------------------------------------------------------------------
     *
     *  STATE
     *
     *  ------------------------------------------------------------------------
     */

    open: async function () {

        await live.load();
        page.show("view_live");
        page.current("live");
    },

    load: async function () {

        const { vocs } = await ov_cc.request("admin_state");
        live.render(Array.isArray(vocs) ? vocs : []);
    },

    /* "name status" of a vocs which tells nothing */
    status: item => (item.name || "?") + " " +
        (Object.hasOwn(LIVE_STATUS, item.status) ? LIVE_STATUS[item.status] : item.status) +
        (item.error ? ": " + item.error : ""),

    render: function (vocs) {

        const ok = vocs.filter(item => "ok" === item.status)
            .sort((a, b) => String(a.name).localeCompare(String(b.name)));
        const others = vocs.filter(item => "ok" !== item.status);

        const clients = ok.reduce((sum, item) =>
            sum + Object.keys(is_object(item.clients) ? item.clients : {}).length, 0);

        page.element("live_summary").textContent = 0 === vocs.length
            ? "No vocs is connected to ov_cc."
            : clients + " clients at " + ok.length + " of " + vocs.length + " vocs.";

        page.element("live_content").replaceChildren(
            ...others.map(item => create("p", { className: "warning" },
                "The vocs " + live.status(item) + ".")),
            ...ok.map(live.render_vocs));
    },

    render_vocs: function (item) {

        const mixer = is_object(item.mixer) ? item.mixer : {};
        const clients = Object.entries(is_object(item.clients) ? item.clients : {})
            .sort(([, a], [, b]) => String(a.user).localeCompare(String(b.user)));

        const text = value => (null === value || undefined === value) ? "" : String(value);
        const yes = value => true === value ? "yes" : "no";

        const loops = loops => create("ul", { className: "loops" },
            ...Object.entries(is_object(loops) ? loops : {}).sort(([a], [b]) => a < b ? -1 : 1)
                .map(([id, state]) => create("li", {}, id + ": " + text(state))));

        const rows = clients.map(([socket, client]) => [
            text(client.user),
            text(client.role),
            text(client.client || socket),
            text(client.remote && client.remote.host),
            text(client.session),
            yes(client.ice) + " / " + yes(client.media_ready),
            loops(client.loops)
        ]);

        return create("section", { className: "vocs" },
            create("h2", {}, text(item.name)),
            create("p", {}, "Mixers: " + text(mixer.used) + " of " + text(mixer.mixer) +
                " in use. Proxies: " + text(item.proxies) + ". Clients: " + clients.length +
                (item.truncated ? ", there are more than these." : ".")),
            0 === rows.length ? create("p", {}, "No client of yours.")
                : db.table(["User", "Role", "Client", "Address", "Session", "ICE / media",
                    "Loops"], rows));
    },

    /*
     *  ------------------------------------------------------------------------
     *
     *  BROADCAST
     *
     *  ------------------------------------------------------------------------
     */

    /* The message as the voice client takes it */
    message: function () {

        const kind = page.element("live_kind").value;

        if ("page_update" === kind) return { type: kind };

        if ("server_switch" === kind) {
            const server = page.element("live_server").value.trim();
            if (!server) throw new Error("Enter the server to switch to.");
            return { type: kind, server };
        }

        let message = null;

        try {
            message = JSON.parse(page.element("live_json").value);
        } catch (error) {
            throw new Error("The message is no JSON: " + error.message);
        }

        if (!is_object(message)) throw new Error("The message is no JSON object.");
        return message;
    },

    /* The clients to send it to, all of the admin without */
    target: function () {

        const type = page.element("live_target").value;
        const id = page.element("live_target_id").value.trim();

        if (!type) return null;
        if (!id) throw new Error("Enter the ID of the " + type + ".");
        return { type, id };
    },

    send: async function () {

        const parameter = { message: live.message() };
        const target = live.target();
        if (target) parameter.target = target;

        const to = target ? "the clients of " + target.type + " " + target.id : "all of your clients";
        if (!confirm("Send to " + to + "?")) return;

        const { vocs } = await ov_cc.request("admin_broadcast", parameter);
        const list = Array.isArray(vocs) ? vocs : [];

        const reached = list.filter(item => "ok" === item.status)
            .reduce((sum, item) => sum + (Number(item.reached) || 0), 0);
        const others = list.filter(item => "ok" !== item.status).map(live.status);

        page.notice("Sent to " + reached + " clients." +
            (others.length ? " The vocs " + others.join(", the vocs ") + "." : ""));
    },

    /* Nothing of the clients is left once the user signs out */
    clear: function () {

        page.element("live_summary").textContent = "";
        page.element("live_content").replaceChildren();
        page.element("live_form").reset();
        live.show_fields();
    },

    /* Inputs for what is chosen only */
    show_fields: function () {

        const kind = page.element("live_kind").value;
        page.element("live_server_field").hidden = "server_switch" !== kind;
        page.element("live_json_field").hidden = "json" !== kind;
        page.element("live_target_field").hidden = !page.element("live_target").value;
    },

    init: function () {

        page.element("live_kind").replaceChildren(...Object.entries(LIVE_MESSAGES)
            .map(([value, label]) => new Option(label, value)));

        for (const id of ["live_kind", "live_target"])
            page.element(id).addEventListener("change", live.show_fields);

        page.element("live_refresh").addEventListener("click",
            event => page.run(event.currentTarget, live.load));

        page.element("live_form").addEventListener("submit", event => {
            event.preventDefault();
            page.run(event.submitter || event.target.querySelector("[type=submit]"), live.send);
        });

        live.show_fields();
    }
};

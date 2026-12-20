# Modules of the ov_cc web page

A module adds a page to the navigation, without a change of the page itself. It
uses the connection of the page: whoever signed in with password and
authenticator uses all modules, there is no other login. It is gone for all of
them at sign-out.

    modules/<id>/module.js      the module, an ES module
    modules/<id>/...            whatever else it needs
    modules/modules.json        IDs of the modules, made by ov_cc_modules.sh

One which fails to load is told after the login, the others work without it.

## Where modules come from

No module is part of this repository. Each one belongs to the repository of what
it configures, and is copied from there into the directory of the page:

| ID               | Repository    | Configures                                                                        |
|------------------|---------------|-----------------------------------------------------------------------------------|
| `sip`            | `sip_gateway` | service `sip_gateway`, plugin `ov_sip_plugin` of the vocs                         |
| `pbx`            | `pbx`         | service `pbx`                                                                     |
| `recorder`       | `recorder`    | plugin `ov_recorder_plugin` of the vocs, the recorders                            |
| `recorder_loops` | `recorder`    | which loops are recorded                                                          |
| `recordings`     | `recorder`    | plugin `ov_recorder_request_plugin` of ov_cc. Finds, plays and exports recordings |
| `siem`           | `pro`         | plugin `ov_siem_plugin` of ov_cc                                                  |
| `overview`       | `pro`         | nothing: it draws what is connected (`ov_overview_plugin`)                        |
| `fail2ban`       | `pro`         | plugin `ov_fail2ban_plugin` of the vocs and of ov_cc                              |

Such a repository has its files in `src/HTML`, with the same paths as here, e.g.
`src/HTML/modules/sip/module.js`.

Installed, the page is at /srv/openvocs/ov_cc. A package contains the files of its
module only, and calls, once installed (postinst) and removed (postrm)

    /usr/lib/openvocs/ov_cc_modules.sh

which writes `modules.json` with all modules which are there.

For development, `make html` in the repository of the module copies it into the
page of its submodule `community`, or of another one:

    make html OV_CC_COMMUNITY=<directory of community>

`src/service/ov_cc/HTML/modules` is ignored by git, and not packaged.

## Write a module

    export const version = 1;

    export default cc => ({

        title: "Hello",
        help: "Shown below the title.",

        // all of these are optional
        services: { ... },
        sections: [ ... ],
        files:    [ ... ],
        render: async () => {
            const domains = (await cc.request("db_get_admin_domains")).domains;
            return [cc.create("p", {}, "Admin of " + domains.join(", "))];
        }
    });

`version` is the one of the interface (`MODULES_VERSION` of ov_cc_modules.js). A
module for another one is not loaded.

### Forms

Groups and fields are described in ov_cc_config.js. `check(config, name)` is
optional everywhere, it returns what is wrong, or null.

`services`: services (daemons) with a configuration of their own at ov_cc, by
type. They are part of the page Services as well.

    hello: { label, title, help, restart, groups, check }

`restart` tells what saving does to a service which runs. `own_config: true` is
for services which do not get their configuration from ov_cc: they are listed
only.

`sections`: a part of the configuration of another service, e.g. of a plugin of
the vocs. What else is configured there is kept.

    { service: "vocs", path: "plugins/load/hello", title, help, groups, check }

The first group should have `optional` with the same path: it switches the plugin
on and off. All further ones have `needs` with it.

`files`: a config file ov_cc cannot write. Nothing is saved, the user gets its
text.

    { title, label, help, use, done, groups, check }

`use` is shown below the form, `done` together with the text.

### Anything else

`render` returns (a promise of) an array of elements, shown below the forms. It is
called each time the page is shown. `cc` has

    request(event, parameter)   promise of the response of ov_cc, rejected with
                                an Error. Plugins of ov_cc add events, see
                                ov_app_plugin.h
    listen(event, callback)     callback(parameter) is called for each event the
                                server (a plugin) sends by itself. Returns a
                                function to end it, to be called once the page
                                is left
    user()                      who is signed in
    create(tag, properties, ...children)
                                an element, strings are text, never markup
    run(button, action)         run an async action: the button is disabled
                                meanwhile, errors are shown
    notice(text)                tell that something was done
    config, socket_fields, from_service, certificate, dir, password_file,
    this_host                   to describe configurations, see ov_cc_config.js

The page "Clients" uses two events of ov_cc a module may use as well (see
ov_core_admin.h):

    request("admin_state")      the clients, mixers and proxies of each vocs:
                                { vocs : [ { name, status, mixer : { mixer,
                                used }, proxies, clients : { <socket> : { user,
                                role, client, session, ice, media_ready, loops,
                                remote } }, truncated } ] }
    request("admin_broadcast", { message : { type : "page_update" },
            target : { type : "domain", id : "..." } })
                                the message to the voice clients, all of the
                                admin without target: { vocs : [ { name,
                                status, reached } ] }

`status` is "ok", or why there is nothing else of that vocs: "timeout",
"not_supported" (an older vocs), "not_asked", "too_large", "error". Admins of
domains get the clients of their domains only. ov_cc takes one of these requests
of a user at a time, and one a second: a module which polls asks every few
seconds at most.

## Security

A module is no sandbox: it may do whatever the user may do, and sees all
configurations. Put only those here you trust. ov_cc checks the rights of the user
with each event, a module cannot extend them.

The Content-Security-Policy of the web server allows scripts of this server only,
and none within the markup.

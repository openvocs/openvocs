/*
 *      ov_cc_config.js
 *
 *      What the services can be configured with, and how a configuration is
 *      made of it. No page here, see ov_cc.js.
 *
 *      A service is a list of groups, a group a list of fields. The path of a
 *      field is the one within the configuration, e.g. "frontend/socket/port".
 *
 *      group:
 *          title, help
 *          fields
 *          toggle      path of true or false, which switches the group on
 *          optional    path which is there only if the group is switched on
 *          needs       path: the group is there only if this is set
 *          on          switched on for a new configuration
 *
 *      field:
 *          path, label, help
 *          kind        text (default), number, secret, switch, choice, lines
 *          to_text,    of lines: the value as text, one entry in each line, and
 *          from_text   back. from_text returns undefined for none, and throws
 *                      an error with the line which is wrong
 *          value       for a new configuration, may be a function of the name
 *                      of the service and of all configurations
 *          required
 *          min, max    of a number
 *          integer     a whole number
 *          options     of a choice: [value, label]
 *          hidden      set, but not shown
 *          when        [path, value]: shown only if another field has it
 *
 *      A field left empty is not part of the configuration: the service uses
 *      its default.
 *
 *      A service may have a function check(config, name) as well: it returns
 *      what is wrong, or null. Modules add services, see ov_cc_modules.js.
 */
"use strict";

/* Value of another configuration, e.g. the proxy connects to the socket of the
 * vocs. The one with the same name, or any other, or the value given. */
function from_service(type, path, value) {

    return (name, configurations) => {

        const all = configurations[type] || {};
        const found = [all[name], ...Object.values(all)]
            .map(item => ov_config.get(item, path))
            .find(item => undefined !== item);

        return undefined === found ? value : found;
    };
}

/* Host and port of a socket, TCP unless another type is given */
function socket_fields(path, label, host, port, type = "TCP") {

    return [
        { path: path + "/host", label: label + " address", value: host, required: true },
        { path: path + "/port", label: label + " port", kind: "number", min: 0, max: 65535, value: port, required: true },
        { path: path + "/type", hidden: true, value: type }
    ];
}

/*
 * The files of a host, the defaults of all services:
 *
 *      /etc/openvocs/services/password_media       the workers (ICE proxies,
 *                                                  mixers, VAD, merge) log in with it
 *      /etc/openvocs/services/password             the gateways and other
 *                                                  services at their plugins
 *      /etc/openvocs/certificate/<host>.crt, .key  <host>: see host_name
 *                                                  (signed by itself: its CA as well)
 *      /var/lib/openvocs/ov_cc_vocs                DB of the vocs
 *      /etc/openvocs/ov_cc_vocs/domains            domains of its web server
 *      /var/lib/openvocs/sessions                  sessions of its clients
 */
const DIR = "/etc/openvocs";
const STATE_DIR = "/var/lib/openvocs";
const LOCAL_DOMAIN = "openvocs.local";
// as ov_config.sh creates them
const PASSWORD_FILE = DIR + "/services/password_media";
const SERVICES_PASSWORD_FILE = DIR + "/services/password";
const DOMAINS_DIR = DIR + "/ov_cc_vocs/domains";
const THIS_HOST = () => location.hostname;

/* Name of the host within its certificate: the name this page was opened with.
 * That is none for localhost or an address, so the one of the service then,
 * e.g. MBP.openvocs.local for the service MBP. */
function host_name(name) {

    const host = location.hostname;

    if ("localhost" !== host && !/^[\d.]+$/.test(host) && !host.includes(":"))
        // (browsers tell it in lower case, the names of files may differ)
        return host === (name + "." + LOCAL_DOMAIN).toLowerCase()
            ? name + "." + LOCAL_DOMAIN : host;

    return name.includes(".") ? name : name + "." + LOCAL_DOMAIN;
}

const certificate = extension => name =>
    DIR + "/certificate/" + host_name(name) + extension;

const services = {

    vocs: {

        label: "vocs server",
        restart: "Saving restarts the service: every client has to connect again.",
        groups: [
            {
                title: "Web server",
                help: "Where the users open openvocs in their browser.",
                fields: [
                    { path: "domain", label: "Domain", value: host_name, required: true, help: "The name or address users type in. It has to be one of the domains in the folder below." },
                    { path: "io/domain/path", label: "Folder with the domains", value: DOMAINS_DIR, required: true, help: "One JSON file per domain: name, certificate, and the folder of the web pages." },
                    // the web server is always HTTPS
                    ...socket_fields("webserver/socket", "Web server", THIS_HOST, 443, "TLS")
                ]
            },
            {
                title: "Database",
                help: "Users, roles and loops.",
                fields: [
                    { path: "db/path", label: "Folder of the database", value: STATE_DIR + "/ov_cc_vocs", required: true },
                    { path: "db/timeout/state snapshot (sec)", label: "Save volumes and loop states every (seconds)", kind: "number", min: 0, value: 60 },
                    { path: "db/timeout/auth snapshot (sec)", label: "Save users, roles and loops every (seconds)", kind: "number", min: 0, value: 300 },
                    { path: "db/password/length", label: "Length of password hashes (bytes)", kind: "number", min: 16, max: 128, value: 32 }
                ]
            },
            {
                title: "ICE proxies",
                help: "They carry the audio of the browsers. Each ICE proxy connects to this address.",
                fields: [
                    ...socket_fields("frontend/socket", "ICE proxy", "127.0.0.1", 11601),
                    { path: "frontend/password/path", label: "Password file", value: PASSWORD_FILE, required: true, help: "ICE proxies sign in with the password in this file." }
                ]
            },
            {
                title: "Mixers",
                help: "One mixer serves one user at a time. Each mixer connects to this address.",
                fields: [
                    ...socket_fields("backend/socket", "Mixer", "127.0.0.1", 11602),
                    { path: "backend/password/path", label: "Password file", value: PASSWORD_FILE, required: true, help: "Mixers sign in with the password in this file." }
                ]
            },
            {
                title: "Voice detection",
                help: "Shows the users in which loops somebody speaks. The voice detection (ov_cc_vad) connects to this address.",
                optional: "vad",
                on: true,
                fields: [
                    ...socket_fields("vad/socket", "Voice detection", "127.0.0.1", 11603),
                    { path: "vad/password/path", label: "Password file", value: PASSWORD_FILE, required: true, help: "The voice detection signs in with the password in this file." }
                ]
            },
            {
                title: "Loop merge",
                help: "Users may merge two loops they may talk in: what is said in one of them is heard in the other one, too. The merge service (ov_cc_merge) connects to this address.",
                optional: "merge",
                on: true,
                fields: [
                    ...socket_fields("merge/socket", "Merge service", "127.0.0.1", 11614),
                    { path: "merge/password/path", label: "Password file", value: PASSWORD_FILE, required: true, help: "The merge service signs in with the password in this file." }
                ]
            },
            {
                title: "Sign-in",
                fields: [
                    { path: "session/path", label: "Folder of the sessions", value: STATE_DIR + "/sessions", help: "Keeps users signed in when the service restarts." },
                    { path: "mfa", label: "Require a second factor", kind: "switch", value: false, help: "Users of the web client need an authenticator (passkey, security key). They set up the first one with a sign-in only if an admin allowed it. The page has to be opened by its host name, not by an IP address." }
                ]
            },
            {
                title: "LDAP",
                help: "Check passwords with a directory server instead of the database. The users are imported by ov_cc only, with the LDAP settings of its own config file.",
                toggle: "ldap/enabled",
                fields: [
                    { path: "ldap/host", label: "Server", required: true, help: "Name or address, with a port if it is not the default one." },
                    { path: "ldap/tls/mode", label: "Encryption", kind: "choice", value: "starttls", options: [["starttls", "STARTTLS"], ["ldaps", "LDAPS"], ["none", "None (passwords are sent in the clear)"]] },
                    { path: "ldap/tls/ca/file", label: "CA file of the server" },
                    { path: "ldap/user_dn_tree", label: "Users are below", required: true, help: "For example ou=people,dc=example,dc=org" }
                ]
            }
        ]
    },

    ice_proxy: {

        label: "ICE proxy",
        restart: "Saving restarts the service: the audio of its users is interrupted.",
        groups: [
            {
                title: "Connection to the vocs server",
                help: "Address and password file are the ones the vocs server has for ICE proxies.",
                fields: [
                    ...socket_fields("proxy/manager", "vocs server",
                        from_service("vocs", "frontend/socket/host", "127.0.0.1"),
                        from_service("vocs", "frontend/socket/port", 11601)),
                    { path: "proxy/login/path", label: "Password file", value: from_service("vocs", "frontend/password/path", PASSWORD_FILE), required: true }
                ]
            },
            {
                title: "Network",
                fields: [
                    { path: "proxy/external/host", label: "Address for browsers", value: THIS_HOST, required: true, help: "Browsers send their audio there. Use an address of the network: with 127.0.0.1, or a name which is 127.0.0.1 at this host (see /etc/hosts), browsers get no audio connection." },
                    { path: "proxy/multiplexing", label: "Ports for browsers", kind: "choice", value: true, options: [[true, "One port for all browsers"], [false, "A range of ports"]] },
                    { path: "proxy/external/port", label: "Port", kind: "number", min: 1, max: 65535, value: 30001, required: true, when: ["proxy/multiplexing", true] },
                    { path: "proxy/dynamic/port/min", label: "First port", kind: "number", min: 1, max: 65535, value: 1025, required: true, when: ["proxy/multiplexing", false] },
                    { path: "proxy/dynamic/port/max", label: "Last port", kind: "number", min: 1, max: 65535, value: 65535, required: true, when: ["proxy/multiplexing", false] },
                    { path: "proxy/external/type", hidden: true, value: "UDP" },
                    { path: "proxy/internal/host", label: "Address for loops and mixers", value: THIS_HOST, required: true, help: "Address of this host in the network of the mixers." },
                    { path: "proxy/internal/port", hidden: true, value: 0 },
                    { path: "proxy/internal/type", hidden: true, value: "UDP" }
                ]
            },
            {
                title: "Certificate",
                help: "Encrypts the audio between browser and proxy.",
                fields: [
                    { path: "proxy/ssl/certificate", label: "Certificate file", value: certificate(".crt"), required: true },
                    { path: "proxy/ssl/key", label: "Key file", value: certificate(".key"), required: true },
                    { path: "proxy/ssl/CA file", label: "CA file", value: certificate(".crt") }
                ]
            },
            {
                title: "STUN server",
                help: "Tells the proxy its public address, if it is behind NAT. Used with a range of ports only.",
                optional: "proxy/dynamic/stun",
                fields: [
                    { path: "proxy/dynamic/stun/server/host", label: "Server", required: true },
                    { path: "proxy/dynamic/stun/server/port", label: "Port", kind: "number", min: 1, max: 65535, value: 3478, required: true },
                    { path: "proxy/dynamic/stun/server/type", hidden: true, value: "UDP" }
                ]
            },
            {
                title: "TURN server",
                help: "Relays the audio where a direct connection is not possible. Used with a range of ports only.",
                optional: "proxy/dynamic/turn",
                fields: [
                    { path: "proxy/dynamic/turn/server/host", label: "Server", required: true },
                    { path: "proxy/dynamic/turn/server/port", label: "Port", kind: "number", min: 1, max: 65535, value: 3478, required: true },
                    { path: "proxy/dynamic/turn/server/type", hidden: true, value: "UDP" },
                    { path: "proxy/dynamic/turn/user", label: "User" },
                    { path: "proxy/dynamic/turn/password", label: "Password", kind: "secret", help: "Stored at ov_cc as it is. All admins of ov_cc can read it." }
                ]
            }
        ]
    },

    mixer: {

        label: "Mixer",
        restart: "All mixers with this name use this configuration. Saving restarts them: the audio of their users is interrupted.",
        groups: [
            {
                title: "Connection to the vocs server",
                help: "Address and password file are the ones the vocs server has for mixers.",
                fields: [
                    ...socket_fields("mixer/manager", "vocs server",
                        from_service("vocs", "backend/socket/host", "127.0.0.1"),
                        from_service("vocs", "backend/socket/port", 11602)),
                    { path: "mixer/login/path", label: "Password file", value: from_service("vocs", "backend/password/path", PASSWORD_FILE), required: true }
                ]
            },
            {
                title: "Automatic level",
                help: "Brings all speakers to the same loudness. The volume a user sets for a loop is applied afterwards.",
                toggle: "mixer/agc/enabled",
                on: true,
                fields: [
                    { path: "mixer/agc/target_level_dbfs", label: "Level of each speaker (dBFS)", kind: "number", min: -60, max: -1, value: -18 },
                    { path: "mixer/agc/min_gain_db", label: "Lower loud speakers by at most (dB)", kind: "number", min: -60, max: 0, value: -12 },
                    { path: "mixer/agc/max_gain_db", label: "Raise quiet speakers by at most (dB)", kind: "number", min: 0, max: 60, value: 24 },
                    { path: "mixer/agc/noise_gate_dbfs", label: "Ignore anything quieter than (dBFS)", kind: "number", min: -120, max: -1, value: -55 },
                    { path: "mixer/agc/attack_ms", label: "Time to lower (ms)", kind: "number", min: 1, max: 60000, value: 10 },
                    { path: "mixer/agc/release_ms", label: "Time to raise (ms)", kind: "number", min: 1, max: 60000, value: 250 }
                ]
            },
            {
                title: "Voice detection",
                help: "Keeps the automatic level from raising the noise while nobody speaks.",
                toggle: "mixer/vad/enabled",
                on: true,
                fields: [
                    { path: "mixer/vad/drop", label: "Do not mix audio without voice", kind: "switch", value: false },
                    { path: "mixer/vad/zero_crossings_rate_hertz", label: "Zero crossings (Hz)", kind: "number", min: 0, value: 10000 },
                    { path: "mixer/vad/powerlevel_density_dbfs", label: "Power level (dBFS)", kind: "number", max: 0, value: -50 }
                ]
            },
            {
                title: "Mixing",
                fields: [
                    { path: "mixer/sample_rate_hz", label: "Sample rate (Hz)", kind: "number", min: 8000, max: 48000, value: 48000 },
                    { path: "mixer/noise", label: "Comfort noise", kind: "number", min: -32768, max: 0, value: -70 },
                    { path: "mixer/max_num_frames", label: "Speakers mixed at once, at most", kind: "number", min: 1, value: 100 },
                    { path: "mixer/frame_buffer", label: "Audio frames kept for each speaker", kind: "number", min: 1, value: 10 },
                    { path: "mixer/streams_per_sender", label: "Speakers from one sender address, at most", kind: "number", min: 0, max: 256, integer: true, help: "0 or empty: all 256. Keep above the speakers an ICE proxy carries, or some of them are silenced." },
                    { path: "mixer/rtp_keepalive", label: "Send audio while nobody speaks", kind: "switch", value: true },
                    { path: "mixer/normalize_mixed_by_root", label: "Lower the mix if several speak at once", kind: "switch", value: false }
                ]
            }
        ]
    },

    vad: {

        label: "Voice detection",
        restart: "Saving restarts the service: which loops are active is unknown for a moment.",
        groups: [
            {
                title: "Connection to the vocs server",
                help: "The service asks there for the loops, and tells which of them are active.",
                fields: [
                    ...socket_fields("vad/socket", "vocs server",
                        from_service("vocs", "vad/socket/host", "127.0.0.1"),
                        from_service("vocs", "vad/socket/port", 11603)),
                    { path: "vad/login/path", label: "Password file", value: from_service("vocs", "vad/password/path", PASSWORD_FILE), required: true }
                ]
            },
            {
                title: "Voice",
                help: "What is taken as voice. The vocs server may replace it by its own values.",
                fields: [
                    { path: "vad/vad/zero_crossings_rate_hertz", label: "Zero crossings (Hz)", kind: "number", min: 0, value: 10000, required: true },
                    { path: "vad/vad/powerlevel_density_dbfs", label: "Power level (dBFS)", kind: "number", max: 0, value: -50, required: true }
                ]
            },
            {
                title: "Active loops",
                fields: [
                    { path: "vad/limits/activate", label: "Audio frames with voice until a loop is active", kind: "number", min: 1, value: 3 },
                    { path: "vad/limits/deactivate", label: "Audio frames without voice until it is inactive", kind: "number", min: 1, value: 25 },
                    { path: "vad/limits/talkers_per_sender", label: "Speakers from one sender address per loop, at most", kind: "number", min: 0, max: 32, integer: true, help: "0 or empty: all 32. Keep above the speakers an ICE proxy carries, or some of them are unheard." }
                ]
            }
        ]
    },

    merge: {

        label: "Loop merge",
        restart: "Saving restarts the service: no audio is exchanged between merged loops for a moment.",
        groups: [
            {
                title: "Connection to the vocs server",
                help: "The service asks there which loops are merged, and forwards the audio between them.",
                fields: [
                    ...socket_fields("merge/socket", "vocs server",
                        from_service("vocs", "merge/socket/host", "127.0.0.1"),
                        from_service("vocs", "merge/socket/port", 11614)),
                    { path: "merge/login/path", label: "Password file", value: from_service("vocs", "merge/password/path", PASSWORD_FILE), required: true }
                ]
            }
        ]
    },

    interconnect: {

        label: "Interconnect",
        restart: "Saving restarts the service: the loops are disconnected from the other instance for a moment.",
        groups: [
            {
                title: "Connection to the other instance",
                help: "One of both instances waits for the connection, the other one connects to it.",
                fields: [
                    { path: "interconnect/name", label: "Name", value: name => name, required: true },
                    { path: "interconnect/peers", label: "Peers", kind: "lines", to_text: value => ov_config.peers_to_text(value), from_text: text => ov_config.peers_from_text(text), help: "One remote instance per line: name | password file | loop1, loop2 (optional: | sessions=1 | media=192.0.2.0/24). Password files must be under /etc/openvocs/services/." },
                    { path: "interconnect/password", label: "Shared password (deprecated)", kind: "secret", help: "Used only if no peers (or no command password file) are configured. Stored at ov_cc as it is, all admins of ov_cc can read it." },
                    { path: "interconnect/socket/client", label: "This instance", kind: "choice", value: false, options: [[false, "Waits for the connection"], [true, "Connects to the other one"]] },
                    { path: "interconnect/socket/signaling/host", label: "Address of the instance which waits", value: THIS_HOST, required: true },
                    { path: "interconnect/socket/signaling/port", label: "Port of the instance which waits", kind: "number", min: 1, max: 65535, value: 11606, required: true },
                    { path: "interconnect/socket/signaling/type", hidden: true, value: "TLS" },
                    { path: "interconnect/tls/domains", label: "Folder with the domains", value: DOMAINS_DIR, required: true, when: ["interconnect/socket/client", false], help: "One JSON file per domain, with its certificate." },
                    { path: "interconnect/tls/client/domain", label: "Name within the certificate of the other instance", required: true, when: ["interconnect/socket/client", true] },
                    { path: "interconnect/tls/client/CA file", label: "CA file of the other instance", required: true, when: ["interconnect/socket/client", true], help: "The CA of its certificate, or a copy of the certificate itself (.crt) if it signed it." }
                ]
            },
            {
                title: "Audio",
                fields: [
                    { path: "interconnect/socket/media/host", label: "Address for the other instance", value: THIS_HOST, required: true },
                    { path: "interconnect/socket/media/port", label: "Port for the other instance", kind: "number", min: 1, max: 65535, value: 11607, required: true },
                    { path: "interconnect/socket/media/type", hidden: true, value: "UDP" },
                    { path: "interconnect/socket/internal/host", label: "Address for loops and mixers", value: "127.0.0.1", required: true, help: "127.0.0.1, as its mixers run on this host. The network of the loops is multicast/interface of the config file of the host." },
                    { path: "interconnect/socket/internal/port", label: "Port for loops and mixers", kind: "number", min: 1, max: 65535, value: 11608, required: true },
                    { path: "interconnect/socket/internal/type", hidden: true, value: "UDP" },
                    { path: "interconnect/tls/dtls/certificate", label: "Certificate file", value: certificate(".crt"), required: true, help: "Encrypts the audio between both instances." },
                    { path: "interconnect/tls/dtls/key", label: "Key file", value: certificate(".key"), required: true },
                    { path: "interconnect/tls/dtls/CA file", label: "CA file of the other instance", help: "Needed by the instance which connects: without it there is no audio." },
                    { path: "interconnect/volume", label: "Volume sent (percent)", kind: "number", min: 0, max: 100, value: 100 }
                ]
            },
            {
                title: "Loops",
                fields: [
                    { path: "interconnect/loops", label: "Loops to connect", kind: "lines", to_text: value => ov_config.loops_to_text(value), from_text: text => ov_config.loops_from_text(text), help: "One loop in each line: its name, which is the same at both instances, and its multicast address and port here. For example: loop1 239.255.0.1:12345" }
                ]
            },
            {
                title: "Mixers",
                help: "The service starts a mixer for each loop. Their audio settings are the ones of the mixer with the name of this service.",
                fields: [
                    ...socket_fields("interconnect/socket/mixer", "Mixer", "127.0.0.1", 11609),
                    { path: "interconnect/mixer_process/password/path", label: "Password file", value: PASSWORD_FILE, required: true, help: "The mixers sign in with the password in this file." }
                ]
            },
            {
                title: "Command socket",
                help: "Password file used by ov_interconnect_command when a command socket is configured.",
                fields: [
                    { path: "interconnect/command/password/path", label: "Command password file", help: "First line of the file, distinct from any peer password. Must be under /etc/openvocs/services/." }
                ]
            }
        ]
    }
};

/*
 *      ------------------------------------------------------------------------
 *
 *      CONFIGURATIONS
 *
 *      ------------------------------------------------------------------------
 */

const is_object = value =>
    null !== value && "object" === typeof value && !Array.isArray(value);

const ov_config = {

    get: function (config, path) {

        let value = config;

        for (const key of path.split("/")) {
            if (!is_object(value) || !Object.hasOwn(value, key))
                return undefined;
            value = value[key];
        }
        return value;
    },

    set: function (config, path, value) {

        const keys = path.split("/");
        const last = keys.pop();
        let object = config;

        for (const key of keys) {
            if (!Object.hasOwn(object, key) || !is_object(object[key]))
                object[key] = {};
            object = object[key];
        }
        object[last] = value;
    },

    /* Objects which are empty afterwards are removed as well */
    remove: function (config, path) {

        if (undefined === ov_config.get(config, path))
            return;

        const keys = path.split("/");
        const last = keys.pop();
        const parent = keys.join("/");
        const object = parent ? ov_config.get(config, parent) : config;

        delete object[last];

        if (parent && 0 === Object.keys(object).length)
            ov_config.remove(config, parent);
    },

    loops_to_text: loops => Object.entries(is_object(loops) ? loops : {})
        .map(([name, loop]) => {
            const host = String(loop.host).includes(":")
                ? `[${loop.host}]` : loop.host;
            return `${name} ${host}:${loop.port}`;
        }).join("\n"),

    /* @returns undefined if there is none, throws if a line is wrong */
    loops_from_text: function (text) {

        const loops = Object.create(null);

        for (const line of text.split("\n").map(item => item.trim()).filter(Boolean)) {
            const [, raw_name, raw_host, raw_port] =
                line.match(/^(.+)\s+(\[[^\]]+\]|[^\s[\]]+):(\d+)$/) || [];
            const name = raw_name ? raw_name.trim() : "";
            const port = Number(raw_port);
            if (!name || !raw_host || port < 1 || port > 65535 || Object.hasOwn(loops, name))
                throw new Error(line);
            let host = raw_host;
            if (host.startsWith("[") && host.endsWith("]")) {
                host = host.slice(1, -1);
                if (!host) throw new Error(line);
            } else if (host.includes("[") || host.includes("]")) {
                throw new Error(line);
            }
            loops[name] = { host, port };
        }
        return ov_config.exists(loops) ? loops : undefined;
    },

    peers_to_text: peers => Object.entries(is_object(peers) ? peers : {})
        .map(([name, peer]) => {
            if (!is_object(peer)) return "";
            const path = ov_config.get(peer, "password/path") || "";
            const loops = Array.isArray(peer.loops) ? peer.loops.join(", ") : "";
            const parts = [name, path, loops];
            if (undefined !== peer.sessions) parts.push("sessions=" + peer.sessions);
            if (peer.media) parts.push("media=" + peer.media);
            return parts.join(" | ");
        }).filter(Boolean).join("\n"),

    /* @returns undefined if there is none, throws if a line is wrong */
    peers_from_text: function (text) {

        const peers = Object.create(null);

        for (const line of text.split("\n").map(item => item.trim()).filter(Boolean)) {
            const parts = line.split("|").map(item => item.trim());
            if (parts.length < 2)
                throw new Error(line);

            const name = parts[0];
            const path = parts[1];
            if (!name || !path || Object.hasOwn(peers, name))
                throw new Error(line);

            const loops = parts.length >= 3 && parts[2]
                ? parts[2].split(",").map(item => item.trim()).filter(Boolean)
                : [];

            const peer = { password: { path }, loops };

            for (const extra of parts.slice(3)) {
                if (!extra) continue;
                const match = extra.match(/^(sessions|media)\s*=\s*(.+)$/);
                if (!match)
                    throw new Error(line);
                const [, key, raw] = match;
                if ("sessions" === key) {
                    const sessions = Number(raw);
                    if (!Number.isInteger(sessions) || sessions < 1 || sessions > 64 ||
                        undefined !== peer.sessions)
                        throw new Error(line);
                    peer.sessions = sessions;
                } else {
                    if (!raw || undefined !== peer.media)
                        throw new Error(line);
                    peer.media = raw;
                }
            }

            peers[name] = peer;
        }
        return ov_config.exists(peers) ? peers : undefined;
    },

    /* Whether there is something configured at all */
    exists: config => is_object(config) && 0 < Object.keys(config).length,

    /* Whether there is a group at all */
    group_is_shown: (group, config) =>
        !group.needs || undefined !== ov_config.get(config, group.needs),

    group_is_on: function (group, config) {

        if (!ov_config.group_is_shown(group, config))
            return false;
        if (group.toggle)
            return true === ov_config.get(config, group.toggle);
        if (group.optional)
            return undefined !== ov_config.get(config, group.optional);
        return true;
    },

    field_is_shown: (field, config) =>
        !field.hidden &&
        (!field.when || field.when[1] === ov_config.get(config, field.when[0])),

    /* The value of a field for a configuration which does not have it yet */
    initial: (field, name, configurations) =>
        "function" === typeof field.value ? field.value(name, configurations) : field.value,

    /* A new configuration with all which is known already */
    create: function (service, name, configurations) {

        const config = {};

        for (const group of service.groups) {

            if (!ov_config.group_is_shown(group, config))
                continue;

            if (group.toggle)
                ov_config.set(config, group.toggle, Boolean(group.on));

            if ((group.optional || group.toggle) && !group.on)
                continue;

            for (const field of group.fields) {
                const value = ov_config.initial(field, name, configurations);
                if (undefined !== value)
                    ov_config.set(config, field.path, value);
            }
        }

        // once again: a field may depend on one which comes later
        for (const group of service.groups)
            for (const field of group.fields)
                if (field.when && !ov_config.field_is_shown(field, config))
                    ov_config.remove(config, field.path);

        return config;
    },

    /* Switch a group on or off */
    switch_group: function (group, config, on, name, configurations) {

        if (group.toggle)
            ov_config.set(config, group.toggle, on);

        if (!on) {
            if (group.optional)
                ov_config.remove(config, group.optional);
            return;
        }

        ov_config.complete({ groups: [group] }, config, name, configurations, true);
    },

    /* Set what the form cannot show (hidden), and with all the initial value
     * of any field which is not there */
    complete: function (service, config, name, configurations, all) {

        for (const group of service.groups) {

            if ((group.optional || group.needs) && !all && !ov_config.group_is_on(group, config))
                continue;

            for (const field of group.fields) {

                if (undefined !== ov_config.get(config, field.path) || (!all && !field.hidden))
                    continue;

                const value = ov_config.initial(field, name, configurations);
                if (undefined !== value)
                    ov_config.set(config, field.path, value);
            }
        }
    },

    /* What is set, but is no field of the form. An object without any field
     * is told as a whole. */
    unknown: function (service, config) {

        const known = [];

        for (const group of service.groups) {
            if (group.toggle) known.push(group.toggle);
            for (const field of group.fields) known.push(field.path);
        }

        const out = [];

        const walk = (object, prefix) => {
            for (const [key, value] of Object.entries(object)) {
                const path = prefix + key;
                if (known.includes(path)) continue;
                if (is_object(value) && known.some(item => item.startsWith(path + "/")))
                    walk(value, path + "/");
                else
                    out.push(path);
            }
        };

        walk(config, "");
        return out;
    },

    /* @returns what is wrong, or null. The fields check themselves. */
    check: function (type, config) {

        if (!ov_config.exists(config))
            return "The configuration is empty.";

        if ("ice_proxy" === type && false === ov_config.get(config, "proxy/multiplexing")) {
            const min = ov_config.get(config, "proxy/dynamic/port/min");
            const max = ov_config.get(config, "proxy/dynamic/port/max");
            if (min > max)
                return "The first port is higher than the last port.";
        }

        // (JSON may have what the form does not take: the mixer does not start with it)
        if ("mixer" === type) {
            const noise = ov_config.get(config, "mixer/noise");
            if ("number" === typeof noise && noise > 0)
                return "The comfort noise (mixer/noise) is a level in dB, 0 at most.";
            const agc = services.mixer.groups.find(group => "mixer/agc/enabled" === group.toggle);
            const wrong = ov_config.group_is_on(agc, config) && agc.fields.find(field => {
                const value = ov_config.get(config, field.path);
                return "number" === typeof value && 0 !== value && // (0 is the default)
                    (value < field.min || value > field.max);
            });
            if (wrong)
                return wrong.label + " (" + wrong.path + "): from " + wrong.min + " to " + wrong.max + ".";
        }

        if ("vocs" === type) {
            const plugins = Object.values(ov_config.get(config, "plugins/load") || {});
            const sockets = ["webserver", "frontend", "backend", "vad", "merge"]
                .map(key => ov_config.get(config, key + "/socket"))
                .concat(plugins.map(plugin => ov_config.get(plugin, "socket/manager")))
                .filter(socket => is_object(socket) && 0 !== socket.port)
                .map(socket => socket.host + ":" + socket.port);
            if (new Set(sockets).size !== sockets.length)
                return "Web server, ICE proxies, mixers, voice detection, loop merge and plugins need a different port each.";
        }

        if ("interconnect" === type &&
            !ov_config.exists(ov_config.get(config, "interconnect/peers")) &&
            !ov_config.get(config, "interconnect/password"))
            return "Configure at least one peer, or the deprecated shared password.";

        return null;
    }
};

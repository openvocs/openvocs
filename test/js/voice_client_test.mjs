/*
 *      ------------------------------------------------------------------------
 *
 *      Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *              http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 *
 *      This file is part of the openvocs project. https://openvocs.org
 *
 *      ------------------------------------------------------------------------
 *
 *      Unit tests for core Voice Client JS modules in src/HTML/.
 *      Runs under Node.js (`node --test test/js/voice_client_test.mjs`) and
 *      JavaScriptCore (`jsc -m test/js/voice_client_test.mjs`), see
 *      scripts/ci.sh js.
 */

const is_node = Boolean(globalThis.process?.versions?.node);

let test;
let assert;
const jsc_tests = [];

if (is_node) {
    test = (await import("node:test")).default;
    assert = (await import("node:assert/strict")).default;
} else {
    const fail = msg => { throw new Error(msg); };
    assert = {
        ok: (v, msg) => { if (!v) fail(msg || `expected truthy, got ${String(v)}`); },
        equal: (a, b, msg) => { if (!Object.is(a, b)) fail(msg || `expected ${JSON.stringify(a)} === ${JSON.stringify(b)}`); },
        notEqual: (a, b, msg) => { if (Object.is(a, b)) fail(msg || `expected ${JSON.stringify(a)} !== ${JSON.stringify(b)}`); },
        match: (s, re, msg) => { if (!re.test(String(s))) fail(msg || `expected ${JSON.stringify(s)} to match ${re}`); }
    };
    test = (name, fn) => jsc_tests.push({ name, fn });
}

/*
 *      ------------------------------------------------------------------------
 *
 *      Minimal browser / timer environment for headless execution
 *
 *      ------------------------------------------------------------------------
 */

class FakeEventTarget {
    constructor() { this._listeners = new Map(); }
    addEventListener(type, fn) {
        if (!this._listeners.has(type)) this._listeners.set(type, new Set());
        this._listeners.get(type).add(fn);
    }
    removeEventListener(type, fn) {
        this._listeners.get(type)?.delete(fn);
    }
    dispatchEvent(ev) {
        for (const fn of [...(this._listeners.get(ev.type) || [])])
            fn(ev);
        return true;
    }
}

if (typeof globalThis.EventTarget === "undefined")
    globalThis.EventTarget = FakeEventTarget;

if (typeof globalThis.Event === "undefined") {
    globalThis.Event = class Event {
        constructor(type, init = {}) {
            this.type = type;
            this.bubbles = Boolean(init.bubbles);
        }
        get target() { return null; } // (not to be assigned, as in Node.js)
    };
}

if (typeof globalThis.CustomEvent === "undefined") {
    globalThis.CustomEvent = class CustomEvent extends globalThis.Event {
        constructor(type, init = {}) {
            super(type, init);
            this.detail = init.detail;
        }
    };
}

if (typeof globalThis.console === "undefined") {
    globalThis.console = { log() {}, warn() {}, error() {}, debug() {} };
}

// the event of an input within the element which listens
function change_of(input) {
    return Object.defineProperty(new CustomEvent("change"), "target", { value: input });
}

class FakeElement {
    constructor(tag = "div") {
        this.tagName = tag.toUpperCase();
        this.children = [];
        this.parentNode = null;
        this.attributes = new Map();
        this.id = "";
        if (new.target === FakeElement)
            this.value = "";
        this.innerText = "";
        this.textContent = "";
        this.checked = false;
        this._classes = new Set();
        this.classList = {
            add: c => this._classes.add(c),
            remove: c => this._classes.delete(c),
            contains: c => this._classes.has(c),
            toggle: (c, f) => (f ? this._classes.add(c) : this._classes.delete(c))
        };
        this.shadowRoot = null;
    }
    attachShadow() {
        this.shadowRoot = new FakeElement("shadow-root");
        this.shadowRoot.isConnected = true;
        this.shadowRoot.host = this;
        return this.shadowRoot;
    }
    setAttribute(k, v) {
        this.attributes.set(k, String(v));
        if (k === "id") this.id = String(v);
    }
    getAttribute(k) { return this.attributes.get(k) ?? null; }
    appendChild(child) {
        child.parentNode = this;
        this.children.push(child);
        return child;
    }
    removeChild(child) {
        const idx = this.children.indexOf(child);
        if (idx >= 0) this.children.splice(idx, 1);
        child.parentNode = null;
        return child;
    }
    replaceChildren(...nodes) {
        this.children = [];
        for (const n of nodes) this.appendChild(n);
    }
    querySelector(sel) {
        if (sel.startsWith("#")) {
            const id = sel.slice(1).split("+")[0];
            const found = this.children.find(c => c.id === id) || null;
            if (sel.includes("+label")) return found ? found._nextLabel || null : null;
            return found;
        }
        return null;
    }
    pause() { this._paused = true; }
    play() { this._paused = false; }
    scrollIntoView() {}
    dispatchEvent() {}
}

globalThis.HTMLElement = FakeElement;
globalThis.customElements = {
    _map: new Map(),
    define(name, cls) { this._map.set(name, cls); }
};
globalThis.CSS = { escape: s => String(s) };

const fakeBody = new FakeElement("body");
globalThis.document = {
    body: fakeBody,
    getElementsByTagName: tag => (tag === "body" ? [fakeBody] : []),
    createElement: tag => new FakeElement(tag),
    createTextNode: text => ({ nodeType: 3, textContent: String(text) })
};
globalThis.sessionStorage = {
    _m: new Map(),
    getItem(k) { return this._m.get(k) ?? null; },
    setItem(k, v) { this._m.set(k, String(v)); },
    removeItem(k) { this._m.delete(k); }
};
globalThis.localStorage = globalThis.sessionStorage;
globalThis.window = {
    location: { host: "localhost", href: "https://localhost/", search: "", reload() {} },
    sessionStorage: globalThis.sessionStorage,
    localStorage: globalThis.localStorage
};

// Configure Voice Client via ES-module config store (no bare config globals)
globalThis.EXTEND_SESSION_TIME = 60000;

let next_timer_id = 1;
const active_timeouts = new Map();
const active_intervals = new Map();
const active_rafs = new Map();

globalThis.setTimeout = (fn, ms) => {
    const id = next_timer_id++;
    active_timeouts.set(id, { fn, ms });
    return id;
};
globalThis.clearTimeout = id => { active_timeouts.delete(id); };
globalThis.setInterval = (fn, ms) => {
    const id = next_timer_id++;
    active_intervals.set(id, { fn, ms });
    return id;
};
globalThis.clearInterval = id => { active_intervals.delete(id); };
globalThis.requestAnimationFrame = fn => {
    const id = next_timer_id++;
    active_rafs.set(id, fn);
    return id;
};
globalThis.cancelAnimationFrame = id => { active_rafs.delete(id); };

// css/css.js fetches its style sheets at import ("/css/..."), relative to the
// page: without a page there is no base URL (Node refuses it, JSC has no
// fetch), and there are no constructed style sheets. An empty style sheet.
class FakeCSSStyleSheet {
    constructor() { this.cssRules = []; }
    async replace() { return this; }
    replaceSync() {}
}
if (typeof globalThis.CSSStyleSheet === "undefined")
    globalThis.CSSStyleSheet = FakeCSSStyleSheet;

const page_fetch = globalThis.fetch;
globalThis.fetch = async (url, ...rest) => {
    if ((typeof url === "string") && url.startsWith("/"))
        return { ok: true, status: 200, text: async () => "" };
    if (typeof page_fetch !== "function")
        throw new TypeError(`no fetch for ${String(url)}`);
    return page_fetch(url, ...rest);
};
if (typeof globalThis.DOMParser === "undefined") {
    globalThis.DOMParser = class DOMParser {
        parseFromString() {
            return {
                querySelector: () => ({
                    content: { cloneNode: () => new FakeElement("template-content") }
                })
            };
        }
    };
}

// Base64 helpers for JSC (Node already has global atob/btoa)
if (typeof globalThis.atob === "undefined") {
    globalThis.atob = () => "";
    globalThis.btoa = () => "";
}

const html_root = () => {
    const env_root = globalThis.process?.env?.OV_HTML_ROOT;
    if (env_root) return env_root.startsWith("file://") ? env_root : "file://" + env_root;
    return is_node
        ? new URL("../../src/HTML/", import.meta.url).href
        : "../../src/HTML/";
};

const base = html_root();
const ov_Config = await import(base + "lib/ov_config.js");
ov_Config.configure({
    APP: "vocs",
    VERSION_NUMBER: "4.6.1",
    BROADCAST_REGISTRATION: false,
    SIGNALING_REQUEST_TIMEOUT: 1000,
    DEBUG_LOG_INCOMING_EVENTS: false,
    DEBUG_LOG_OUTGOING_EVENTS: false,
    ICE_SERVERS: []
});

const VAD = await import(base + "lib/ov_media/ov_voice_activity_detection.js");
const AAD = await import(base + "lib/ov_media/ov_audio_activity_detection.js");
const Worklet = await import(base + "lib/ov_media/ov_audio_worklet_processor.js");
const ov_Audio = (await import(base + "lib/ov_media/ov_audio.js")).default;
const ov_Audio_Visualization = (await import(base + "lib/ov_media/ov_audio_visualization.js")).default;
const ov_WebRTC = (await import(base + "lib/ov_media/ov_webrtc.js")).default;
const ov_Websocket = (await import(base + "lib/ov_websocket.js")).default;
const ov_Connection = await import(base + "lib/ov_connection.js");
const ov_WebRTC_Client = await import(base + "lib/ov_media/ov_webrtc_client.js");
const ov_Audio_Devices = await import(base + "lib/ov_media/ov_audio_devices.js");
const ov_Auth = await import(base + "lib/ov_auth.js");
const ov_DB = await import(base + "lib/ov_db.js");
const ov_Vocs = await import(base + "lib/ov_vocs.js");
const ov_Monitor = await import(base + "lib/ov_monitor.js");
const ov_Log = await import(base + "lib/ov_log.js");
const create_uuid = (await import(base + "lib/ov_utils/ov_uuid.js")).default;
const ov_Web_Storage = await import(base + "lib/ov_utils/ov_web_storage.js");
const ov_Domain = (await import(base + "lib/ov_object_model/ov_domain_model.js")).default;
const ov_Project = (await import(base + "lib/ov_object_model/ov_project_model.js")).default;
const ov_User = (await import(base + "lib/ov_object_model/ov_user_model.js")).default;
const ov_Role_List = (await import(base + "lib/ov_data_structure/ov_role_list.js")).default;
const ov_Project_Map = (await import(base + "lib/ov_data_structure/ov_project_map.js")).default;
const ov_Loop_Merges = (await import(base + "lib/ov_data_structure/ov_loop_merges.js")).default;
const ov_Loop = (await import(base + "components/loops/loop/loop.js")).default;
const ov_Nav = (await import(base + "components/nav/nav.js")).default;
const OV_CSS = await import(base + "css/css.js");

/*
 *      ------------------------------------------------------------------------
 *
 *      Tests
 *
 *      ------------------------------------------------------------------------
 */

test("VAD: empty, silent, speech-like, and high-ZC noise buffers", () => {
    assert.equal(VAD.process_audio_buffer(null), false);
    assert.equal(VAD.process_audio_buffer(new Float32Array(0)), false);
    assert.equal(VAD.process_audio_buffer(new Float32Array(1)), false);
    assert.equal(VAD.process_audio_buffer(new Float32Array(8192)), false);

    // Speech-like 8192-sample sine (~200 zero crossings, well above -60 dB)
    const speech = new Float32Array(8192);
    for (let i = 0; i < speech.length; i++)
        speech[i] = 0.5 * Math.sin((2 * Math.PI * 100 * i) / speech.length);
    assert.equal(VAD.process_audio_buffer(speech), true);

    // High-frequency alternating noise (~8191 zero crossings > 2000)
    const noise = new Float32Array(8192);
    for (let i = 0; i < noise.length; i++)
        noise[i] = (i % 2 === 0) ? 0.5 : -0.5;
    assert.equal(VAD.process_audio_buffer(noise), false);
});

test("ov_Audio: AnalyserNode fallback clears interval on stop, reuses buffer, invokes VAD callback", async () => {
    let vad_calls = [];
    let current_samples = new Float32Array(8192);
    const analyser = {
        fftSize: 0,
        frequencyBinCount: 8192,
        smoothingTimeConstant: 0,
        getFloatTimeDomainData(buf) { buf.set(current_samples); }
    };
    const source = { connect() {}, disconnect() {} };
    const ctx = {
        createMediaStreamSource: () => source,
        createAnalyser: () => analyser
    };

    const audio = new ov_Audio({ getAudioTracks: () => [{ enabled: true }] }, ctx);
    audio.on_voice_activity_detection = v => vad_calls.push(v);

    const before = active_intervals.size;
    await audio.start_activity_analyses();
    assert.equal(audio.analysis_mode, "analyser");
    assert.equal(active_intervals.size, before + 1);
    assert.equal(vad_calls.length, 1);
    assert.equal(vad_calls[0], false);

    // Trigger speech on next tick
    for (let i = 0; i < current_samples.length; i++)
        current_samples[i] = 0.5 * Math.sin((2 * Math.PI * 100 * i) / current_samples.length);
    const [tick] = [...active_intervals.values()].slice(-1);
    tick.fn();
    assert.equal(vad_calls.length, 2);
    assert.equal(vad_calls[1], true);

    // Calling start twice does not leak intervals; stop clears it
    await audio.start_activity_analyses();
    assert.equal(active_intervals.size, before + 1);
    audio.stop_activity_analyses();
    assert.equal(active_intervals.size, before);
    assert.equal(audio.analysis_mode, "idle");
});

test("ov_Audio_Activity_Detection: null, empty, silent, and active buffers", () => {
    assert.equal(AAD.process_audio_buffer(null), false);
    assert.equal(AAD.process_audio_buffer(new Float32Array(0)), false);
    assert.equal(AAD.process_audio_buffer(new Float32Array(128)), false);
    const loud = new Float32Array(128);
    loud.fill(0.1);
    assert.equal(AAD.process_audio_buffer(loud), true);
});

test("AudioWorklet OVAudioActivityAccumulator: multi-quantum power, boundary ZC, silence & noise", () => {
    const acc = new Worklet.OVAudioActivityAccumulator({ windowSize: 512 });

    // 4 x 128 silent quanta -> one completed silent window
    let res = null;
    for (let q = 0; q < 4; q++)
        res = acc.push(new Float32Array(128));
    assert.ok(res !== null);
    assert.equal(res.activity, false);
    assert.equal(res.vad, false);

    // 4 x 128 speech-like sine quanta (low ZC, high energy)
    const sine = new Float32Array(512);
    for (let i = 0; i < 512; i++)
        sine[i] = 0.5 * Math.sin((2 * Math.PI * 8 * i) / 512);
    res = null;
    for (let q = 0; q < 4; q++)
        res = acc.push(sine.subarray(q * 128, (q + 1) * 128));
    assert.ok(res !== null);
    assert.equal(res.activity, true);
    assert.equal(res.vad, true);

    // High-frequency alternating noise across 128-sample boundaries (ZC > scaled threshold)
    const noise = new Float32Array(512);
    for (let i = 0; i < 512; i++)
        noise[i] = (i % 2 === 0) ? 0.5 : -0.5;
    res = null;
    for (let q = 0; q < 4; q++)
        res = acc.push(noise.subarray(q * 128, (q + 1) * 128));
    assert.ok(res !== null);
    assert.equal(res.activity, true);
    assert.equal(res.vad, false);

    // Disconnected channel (null input) advances with virtual silence
    res = null;
    for (let q = 0; q < 4; q++)
        res = acc.push(null, 128);
    assert.ok(res !== null);
    assert.equal(res.activity, false);
    assert.equal(res.vad, false);
});

test("ov_Audio: AudioWorklet primary path, module caching, stop cancellation, and fallback on error", async () => {
    const prev_worklet_ctor = globalThis.AudioWorkletNode;
    const created_nodes = [];
    class FakeWorkletNode {
        constructor(ctx, name, opts) {
            this.ctx = ctx;
            this.name = name;
            this.opts = opts;
            this.connected = [];
            this.disconnected = false;
            this.posted = [];
            this.port = {
                onmessage: null,
                postMessage: msg => this.posted.push(msg)
            };
            created_nodes.push(this);
        }
        connect(dest) { this.connected.push(dest); }
        disconnect() { this.disconnected = true; }
    }
    globalThis.AudioWorkletNode = FakeWorkletNode;

    try {
        let add_module_calls = 0;
        let analyser_created = false;
        const gains = [];
        const source = {
            connected: [],
            disconnected: [],
            connect(n) { this.connected.push(n); },
            disconnect(n) { this.disconnected.push(n); }
        };
        const ctx = {
            destination: { kind: "dest" },
            audioWorklet: {
                addModule: async () => { add_module_calls++; }
            },
            createMediaStreamSource: () => source,
            createGain: () => {
                const g = { gain: { value: 1 }, connected: [], disconnected: false, connect(d) { this.connected.push(d); }, disconnect() { this.disconnected = true; } };
                gains.push(g);
                return g;
            },
            createAnalyser: () => { analyser_created = true; return { frequencyBinCount: 16, getFloatTimeDomainData() {} }; }
        };

        const before_intervals = active_intervals.size;
        const audio = new ov_Audio({ getAudioTracks: () => [{ enabled: true }] }, ctx);
        const act_events = [];
        const vad_events = [];
        audio.on_activity_detection = v => act_events.push(v);
        audio.on_voice_activity_detection = v => vad_events.push(v);

        await audio.start_activity_analyses();
        assert.equal(audio.analysis_mode, "worklet");
        assert.equal(add_module_calls, 1);
        assert.equal(analyser_created, false);
        assert.equal(active_intervals.size, before_intervals);
        assert.equal(created_nodes.length, 1);
        assert.equal(created_nodes[0].name, Worklet.PROCESSOR_NAME);
        assert.equal(gains.length, 1);
        assert.equal(gains[0].gain.value, 0);

        // Worklet port messages drive callbacks
        created_nodes[0].port.onmessage({ data: { type: "activity", activity: true, vad: true } });
        created_nodes[0].port.onmessage({ data: { type: "activity", activity: true, vad: true } }); // duplicate suppressed
        created_nodes[0].port.onmessage({ data: { type: "activity", activity: false, vad: false } });
        assert.equal(act_events.length, 2);
        assert.equal(act_events[0], true);
        assert.equal(act_events[1], false);
        assert.equal(vad_events.length, 2);
        assert.equal(vad_events[0], true);
        assert.equal(vad_events[1], false);

        // Second start reuses cached addModule promise and stops first node
        await audio.start_activity_analyses();
        assert.equal(add_module_calls, 1);
        assert.equal(created_nodes[0].disconnected, true);
        assert.ok(created_nodes[0].posted.some(m => m.type === "stop"));
        assert.equal(gains[0].disconnected, true);

        // Stop while addModule is still in-flight must not attach a leaked worklet node
        audio.stop_activity_analyses();
        assert.equal(audio.analysis_mode, "idle");

        let resolve_slow;
        const slow_ctx = {
            destination: { kind: "dest" },
            audioWorklet: { addModule: () => new Promise(r => { resolve_slow = r; }) },
            createMediaStreamSource: () => ({ connect() {}, disconnect() {} }),
            createGain: () => ({ gain: { value: 1 }, connect() {}, disconnect() {} })
        };
        const slow_audio = new ov_Audio({ getAudioTracks: () => [{ enabled: true }] }, slow_ctx);
        const count_before = created_nodes.length;
        const start_p = slow_audio.start_activity_analyses();
        slow_audio.stop_activity_analyses();
        resolve_slow();
        await start_p;
        assert.equal(created_nodes.length, count_before);
        assert.equal(slow_audio.analysis_mode, "idle");

        // Rejected addModule gracefully falls back to AnalyserNode
        const fail_ctx = {
            audioWorklet: { addModule: async () => { throw new Error("blocked"); } },
            createMediaStreamSource: () => ({ connect() {}, disconnect() {} }),
            createAnalyser: () => ({ fftSize: 0, frequencyBinCount: 64, smoothingTimeConstant: 0, getFloatTimeDomainData() {} })
        };
        const fail_audio = new ov_Audio({ getAudioTracks: () => [{ enabled: true }] }, fail_ctx);
        await fail_audio.start_activity_analyses();
        assert.equal(fail_audio.analysis_mode, "analyser");
        fail_audio.stop_activity_analyses();
    } finally {
        if (prev_worklet_ctor === undefined)
            delete globalThis.AudioWorkletNode;
        else
            globalThis.AudioWorkletNode = prev_worklet_ctor;
    }
});

test("ov_Audio_Visualization: stop() cancels requestAnimationFrame and disconnects analyser", () => {
    const fakeCanvasCtx = {
        canvas: { width: 100, height: 40 },
        clearRect() {},
        beginPath() {},
        moveTo() {},
        lineTo() {},
        stroke() {}
    };
    const fakeCanvas = {
        offsetWidth: 100,
        offsetHeight: 40,
        getContext: () => fakeCanvasCtx
    };
    let disconnected = false;
    const fakeSource = {
        connect() {},
        disconnect() { disconnected = true; }
    };
    const fakeAudioCtx = {
        createAnalyser: () => ({ fftSize: 0, getByteTimeDomainData() {} })
    };

    const raf_before = active_rafs.size;
    const vis = new ov_Audio_Visualization(fakeCanvas);
    vis.start(fakeSource, fakeAudioCtx);
    assert.equal(active_rafs.size, raf_before + 1);
    vis.stop();
    assert.equal(active_rafs.size, raf_before);
    assert.equal(disconnected, true);
});

test("ov_Config: defaults, configure/reset, no config_vocs.js or multi-server keys", () => {
    const snap = { ...ov_Config.config };
    try {
        ov_Config.reset_config();
        assert.equal(ov_Config.config.APP, "vocs");
        assert.equal(ov_Config.config.PTT, true);
        assert.equal(ov_Config.config.SIGNALING_REQUEST_TIMEOUT, 10000);

        // No multi-server, extension, or global config_vocs.js keys
        assert.equal(Object.prototype.hasOwnProperty.call(ov_Config.DEFAULT_CONFIG, "SIGNALING_SERVERS"), false);
        assert.equal(Object.prototype.hasOwnProperty.call(ov_Config.DEFAULT_CONFIG, "SHARED_MULTICAST_ADDRESSES"), false);
        assert.equal(Object.prototype.hasOwnProperty.call(ov_Config.DEFAULT_CONFIG, "SIP"), false);
        assert.equal(Object.prototype.hasOwnProperty.call(ov_Config.DEFAULT_CONFIG, "RECORDER"), false);
        assert.equal("load_from_global" in ov_Config, false);
        assert.equal("check_sip" in ov_DB, false);

        ov_Config.configure({
            PTT: false,
            MULTI_TALK: true,
            SIGNALING_SERVERS: [{ NAME: "other" }],
            SHARED_MULTICAST_ADDRESSES: false,
            UNKNOWN_IGNORED: 123
        });
        assert.equal(ov_Config.config.PTT, false);
        assert.equal(ov_Config.config.MULTI_TALK, true);
        assert.equal(Object.prototype.hasOwnProperty.call(ov_Config.config, "SIGNALING_SERVERS"), false);
        assert.equal(Object.prototype.hasOwnProperty.call(ov_Config.config, "SHARED_MULTICAST_ADDRESSES"), false);
        assert.equal(Object.prototype.hasOwnProperty.call(ov_Config.config, "UNKNOWN_IGNORED"), false);
    } finally {
        ov_Config.reset_config();
        ov_Config.configure(snap);
    }
});

test("Single-server libraries: ov_Connection, ov_Auth, ov_DB, ov_Vocs, ov_Monitor, ov_WebRTC_Client", async () => {
    // No multi-server exports remain on ov_Connection or ov_Monitor
    assert.equal("list" in ov_Connection, false);
    assert.equal("prime_websocket" in ov_Connection, false);
    assert.equal("current_lead_websocket" in ov_Connection, false);
    assert.equal("switch_lead_websocket" in ov_Connection, false);
    assert.equal("broadcast_switch_server" in ov_Monitor, false);

    const sent_events = [];
    class FakeSingleWS extends EventTarget {
        constructor(name, url, session) {
            super();
            this.server_name = name;
            this.websocket_url = url;
            this.server_url = "https://" + url.slice(6, url.lastIndexOf("/") + 1);
            this.session = session;
            this.client_id = "cid-1";
            this.connected = false;
            this.connecting = false;
            this.authenticated = false;
            this.authorized = false;
            this.mfa_pending = false;
            this.user = { id: "alice", role: "ops", domain: "d1" };
        }
        async connect() {
            this.connected = true;
            return true;
        }
        async login(user) {
            this.authenticated = true;
            this.user.id = user;
            return true;
        }
        async logout() {
            this.authenticated = false;
            this.authorized = false;
        }
        disconnect() {
            this.connected = false;
            this.dispatchEvent(new CustomEvent("disconnected"));
        }
        async send_event(event, parameter) {
            sent_events.push({ event, parameter });
            if (event === ov_Websocket.EVENT.AUTHORIZE_ROLE) {
                this.authorized = true;
                this.user.role = parameter.role;
                return {};
            }
            if (event === ov_Websocket.EVENT.ROLE_LOOPS)
                return { loops: { l1: { name: "Loop 1" } } };
            if (event === ov_Vocs.EVENT.SWITCH_LOOP_VOLUME)
                return { loop: parameter.loop, volume: parameter.volume };
            if (event === ov_Vocs.EVENT.TALKING)
                return { loop: parameter.loop, state: parameter.state, client: this.client_id };
            if (event === ov_Vocs.EVENT.SWITCH_LOOP_STATE)
                return { loop: parameter.loop, state: parameter.state, participants: [] };
            return {};
        }
    }

    const ws = ov_Connection.setup_connection(FakeSingleWS);
    assert.equal(ws, ov_Connection.websocket);
    assert.equal(ws.websocket_url, "wss://localhost/api");
    assert.equal(ov_Connection.server_name(), "localhost");
    assert.equal(ov_Connection.server_url(), "https://localhost/");

    let disconnected_ws = null;
    ov_Connection.on_disconnect(w => { disconnected_ws = w; });

    let received_custom = 0;
    ov_Connection.addEventListener("custom_evt", () => { received_custom++; });
    ws.dispatchEvent(new CustomEvent("custom_evt"));
    assert.equal(received_custom, 1);
    ov_Connection.removeEventListeners();
    ws.dispatchEvent(new CustomEvent("custom_evt"));
    assert.equal(received_custom, 1);

    // Auth, DB, Vocs, Monitor all use the single default connection
    const login_res = await ov_Auth.login("alice", "secret");
    assert.equal(login_res.authenticated, true);
    const authz_res = await ov_Auth.authorize_role("flight");
    assert.equal(authz_res.authorized, true);
    assert.equal(ov_Connection.user().role, "flight");

    const loops = await ov_DB.collect_loops();
    assert.equal(loops.l1.name, "Loop 1");

    const vol = await ov_Vocs.switch_loop_volume("l1", 75);
    assert.equal(vol.volume, 75);
    const talk = await ov_Vocs.talk_in_loop("l1", true);
    assert.equal(talk.state, true);
    const sw = await ov_Vocs.switch_loop_state("l1", "monitor", "send", false);
    assert.equal(sw.error, false);
    assert.equal(sw.response.state, "send");

    const bcast = await ov_Monitor.broadcast_update();
    assert.equal(bcast, true);
    assert.ok(sent_events.some(e => e.event === ov_Websocket.EVENT.BROADCAST && e.parameter.type === "page_update"));

    // Single WebRTC client setup and mute
    let muted_value = null;
    class FakePC2 {
        constructor() { this.iceConnectionState = "connected"; }
        addEventListener() {}
        getSenders() { return []; }
        close() {}
    }
    const prev_pc = globalThis.RTCPeerConnection;
    const prev_ac = globalThis.AudioContext;
    const prev_nav = globalThis.navigator;
    globalThis.RTCPeerConnection = FakePC2;
    const fakeTrack = { enabled: true };
    const fakeStream = {
        getAudioTracks: () => [fakeTrack],
        clone() { return fakeStream; }
    };
    globalThis.AudioContext = function () {
        return {
            createMediaStreamSource: () => ({ connect() {}, disconnect() {} }),
            createAnalyser: () => ({ frequencyBinCount: 16, getFloatTimeDomainData() {} })
        };
    };
    globalThis.navigator = { mediaDevices: { getUserMedia: async () => fakeStream } };
    try {
        await ov_WebRTC_Client.create_local_media_stream();
        const rtc = ov_WebRTC_Client.setup_connection();
        assert.equal(rtc, ov_WebRTC_Client.get());
        rtc.mute_outbound_stream = m => { muted_value = m; };
        ov_WebRTC_Client.mute_outbound_stream(true);
        assert.equal(muted_value, true);
        assert.equal(ov_WebRTC_Client.local_stream().mute, true);
    } finally {
        globalThis.RTCPeerConnection = prev_pc;
        globalThis.AudioContext = prev_ac;
        globalThis.navigator = prev_nav;
    }

    ws.disconnect();
    assert.equal(disconnected_ws, ws);
    assert.equal(await ov_Auth.logout(), true);
});

test("ov_WebRTC: stable_connection checks track.muted and track.readyState", async () => {
    let track_listener = null;
    class FakePC {
        constructor() { this.iceConnectionState = "connected"; }
        addEventListener(type, fn) { if (type === "track") track_listener = fn; }
        close() {}
    }
    globalThis.RTCPeerConnection = FakePC;
    ov_Config.configure({ ICE_SERVERS: [] });
    const fakeTrack = { enabled: true };
    const fakeStream = {
        getAudioTracks: () => [fakeTrack],
        clone() { return fakeStream; }
    };
    const fakeCtx = {
        createMediaStreamSource: () => ({ connect() {}, disconnect() {} }),
        createAnalyser: () => ({ frequencyBinCount: 16, getFloatTimeDomainData() {} })
    };
    globalThis.AudioContext = function () { return fakeCtx; };
    globalThis.navigator = {
        mediaDevices: { getUserMedia: async () => fakeStream }
    };
    await ov_WebRTC.create_local_media_stream();

    const fake_ws = {
        server_name: "test",
        addEventListener() {}
    };
    const rtc = new ov_WebRTC(fake_ws, {});
    assert.equal(rtc.is_connected, true);
    assert.equal(rtc.stable_connection, false);

    const track = { muted: true, readyState: "live" };
    const stream = { id: "s1", getTracks: () => [track] };
    track_listener({ streams: [stream], track });

    // Regression check: Array.muted was undefined so !tracks.muted was always true!
    assert.equal(rtc.stable_connection, false);

    track.muted = false;
    assert.equal(rtc.stable_connection, true);

    track.readyState = "ended";
    assert.equal(rtc.stable_connection, false);
    assert.equal(typeof track.onended, "function");
    track.onended();
});

test("ov_Websocket: JSON.parse guard, onerror propagation, disconnect clears timeout, MFA state reset", async () => {
    let last_ws = null;
    class FakeWS {
        static OPEN = 1;
        constructor(url) {
            this.url = url;
            this.readyState = 1;
            this.sent = [];
            last_ws = this;
        }
        send(data) { this.sent.push(data); }
        close() {
            this.readyState = 3;
            if (this.onclose) this.onclose({ code: 1000, reason: "bye", wasClean: true });
        }
    }
    globalThis.WebSocket = FakeWS;

    const ws = new ov_Websocket("srv", "wss://localhost/api");
    assert.equal(ws.server_url, "https://localhost/");
    // disconnect() before connect() must not throw
    ws.disconnect();

    const connect_p = ws.connect();
    await last_ws.onopen();
    assert.equal(await connect_p, true);

    // Malformed JSON and JSON null must not throw
    last_ws.onmessage({ data: "{not valid json" });
    last_ws.onmessage({ data: "null" });
    // an array is no event; "error": null is no error; error with a code
    const prev_error = console.error;
    console.error = () => {};
    try {
        last_ws.onmessage({ data: "[1,2]" });
        last_ws.onmessage({ data: '{"event":"x_test","error":null,"response":{}}' });
        await Promise.resolve();
        assert.equal(ws.server_error, undefined);
        last_ws.onmessage({ data: '{"event":"x_test","error":{"code":42,"description":"d"}}' });
        await Promise.resolve();
        assert.equal(ws.server_error && ws.server_error.code, 42);
        last_ws.onmessage({ data: '{"event":"x_test","error":"plain text"}' });
        await Promise.resolve();
        assert.equal(ws.server_error, "plain text");
    } finally {
        console.error = prev_error;
    }

    // Non-OPEN socket rejects immediately instead of hanging until timeout
    last_ws.readyState = 0;
    let non_open_rejected = false;
    try { await ws.send_event("ping"); } catch (e) { non_open_rejected = (e && e.error === "websocket is not open"); }
    assert.equal(non_open_rejected, true);
    last_ws.readyState = 1;

    // Disconnect while a request is pending must clear its timeout
    const timeouts_before = active_timeouts.size;
    const req_p = ws.send_event("ping");
    assert.equal(active_timeouts.size, timeouts_before + 1);

    let disconnect_detail = null;
    ws.addEventListener("disconnected", ev => { disconnect_detail = ev.detail; });

    // Trigger onerror before onclose: error object must propagate (not shadowed)
    last_ws.onerror(new Error("boom"));
    last_ws.onclose({ code: 1006, reason: "", wasClean: false });

    let rejected = false;
    try { await req_p; } catch (e) { rejected = (e && e.error === "server disconnected"); }
    assert.equal(rejected, true);
    assert.equal(active_timeouts.size, timeouts_before);
    assert.ok(disconnect_detail && disconnect_detail.description === "Websocket Error");

    // Reconnect and verify MFA_LOGIN without session does not authenticate & resets mfa_pending
    const c2 = ws.connect();
    await last_ws.onopen();
    await c2;

    const login_req = ws.login("alice", "secret");
    const sent_login = JSON.parse(last_ws.sent[last_ws.sent.length - 1]);
    last_ws.onmessage({
        data: JSON.stringify({
            event: "login",
            uuid: sent_login.uuid,
            client: sent_login.client,
            response: { mfa_required: true, mfa: { challenge: "abc" } }
        })
    });
    await login_req;
    assert.equal(ws.mfa_pending, true);

    // Closing websocket clears mfa_pending and never preserves password
    last_ws.close();
    assert.equal(ws.mfa_pending, false);
    assert.ok(!ws.user.password);
});

test("ov_Loop: renders \\n as <br> nodes instead of literal '<br> ' text", () => {
    const loop = new ov_Loop();
    const name_el = new FakeElement("span");
    name_el.id = "loop_name";
    loop.attachShadow();
    loop.shadowRoot.appendChild(name_el);

    loop.attributeChangedCallback("name", null, "Line1\\nLine2");
    assert.equal(loop.name, "Line1\nLine2");
    assert.equal(name_el.children.length, 3);
    assert.equal(name_el.children[0].textContent, "Line1");
    assert.equal(name_el.children[1].tagName, "BR");
    assert.equal(name_el.children[2].textContent, "Line2");
});

test("ov_Loop_Merges: revisions, partners, and the loops which can be merged", () => {
    const merges = new ov_Loop_Merges();
    const flight_ground = {
        id: "m1", user: "alice", active: true,
        loops: [{ id: "l1", name: "Flight\\nDirector" }, { id: "l2", name: "Ground" }]
    };

    // nothing known, and nothing which is no list of merges
    assert.equal(merges.enabled, false);
    assert.equal(merges.partner_of("l1"), null);
    assert.equal(merges.update(undefined), false);
    assert.equal(merges.update({ merges: "none" }), false);

    assert.equal(merges.update({ enabled: true, available: true, revision: 3, merges: [flight_ground, null, { id: "x", loops: [] }] }), true);
    assert.equal(merges.list.length, 1);
    assert.equal(merges.partner_of("l1").name, "Ground");
    assert.equal(merges.partner_of("l2").name, "Flight Director");
    assert.equal(merges.partner_of("l2").active, true);
    assert.equal(merges.partner_of("l3"), null);

    // a message which was overtaken by a newer one does not count
    assert.equal(merges.update({ enabled: true, available: true, revision: 2, merges: [] }), false);
    assert.equal(merges.list.length, 1);

    // to talk in, and not merged
    const loops = {
        l1: { name: "Flight", permission: "send" },
        l3: { name: "Z", permission: "send" },
        l4: { name: "Listen", permission: "recv" },
        l5: { permission: "send" }
    };
    assert.equal(merges.mergeable(loops).map(loop => loop.id).join(), "l5,l3");
    assert.equal(merges.mergeable(false).length, 0);

    // without the service nothing is active, whatever is told
    assert.equal(merges.update({ enabled: true, available: false, revision: 4, merges: [flight_ground] }), true);
    assert.equal(merges.partner_of("l1").active, false);

    // another vocs counts from the start
    merges.reset();
    assert.equal(merges.update({ enabled: true, available: true, revision: 0, merges: [] }), true);
    assert.equal(merges.list.length, 0);
});

test("ov_Loop: shows the loop it is merged with, as text", () => {
    const loop = new ov_Loop();
    const element = new FakeElement("div");
    element.id = "loop_merge";
    loop.shadowRoot.appendChild(element);

    assert.equal(loop.merge, null);
    loop.merge = { name: "<b>Ground</b>", active: true };
    assert.equal(element.textContent, "merged with <b>Ground</b>");
    assert.equal(loop.classList.contains("merged"), true);
    assert.equal(loop.classList.contains("merge_inactive"), false);
    loop.merge = { name: "Ground", active: false };
    assert.equal(element.textContent, "no audio: merged with Ground");
    assert.equal(loop.classList.contains("merge_inactive"), true);
    loop.merge = null;
    assert.equal(element.textContent, "");
    assert.equal(loop.classList.contains("merged"), false);
});

test("ov_Vocs: requests of merges, and their errors", async () => {
    const sent = [];
    const ws = {
        server_name: "s",
        async send_event(event, parameter) {
            sent.push([event, JSON.stringify(parameter)].join(" "));
            if (event === "unmerge_loops")
                throw { error: { code: 1011, description: "not found" } };
            if (event === "loop_merges")
                throw { error: "server disconnected" };
            return { id: "m1" };
        }
    };
    const merged = await ov_Vocs.merge_loops("l1", "l2", ws);
    assert.equal(merged.response.id, "m1");
    assert.equal(merged.error, undefined);
    assert.equal((await ov_Vocs.unmerge_loops("m1", ws)).error.code, 1011);
    assert.equal((await ov_Vocs.collect_loop_merges(ws)).error.description, "server disconnected");
    assert.equal(sent[0], 'merge_loops {"loops":["l1","l2"]}');
    assert.equal(sent[1], 'unmerge_loops {"id":"m1"}');
    assert.equal(typeof (await ov_Vocs.merge_loops("a", "b", null)).error.description, "string");
});

test("ov_Vocs: is_module_enabled", async () => {
    const sent = [];
    const ws = {
        server_name: "s",
        async send_event(event, parameter) {
            sent.push([event, JSON.stringify(parameter)].join(" "));
            if (parameter.name === "refused")
                throw { error: { code: 5000, description: "not logged in" } };
            if (parameter.name === "old vocs")
                return {};
            return { name: parameter.name, enabled: parameter.name === "ov_recorder_plugin" };
        }
    };
    assert.equal(await ov_Vocs.is_module_enabled("ov_recorder_plugin", ws), true);
    assert.equal(await ov_Vocs.is_module_enabled("ov_sip_plugin", ws), false);
    assert.equal(await ov_Vocs.is_module_enabled("refused", ws), undefined);
    assert.equal(await ov_Vocs.is_module_enabled("old vocs", ws), undefined);
    assert.equal(await ov_Vocs.is_module_enabled("ov_sip_plugin", null), undefined);
    assert.equal(sent[0], 'is_module_enabled {"name":"ov_recorder_plugin"}');
});

test("ov_Nav: null guards on missing item / label / next input", () => {
    const nav = new ov_Nav();
    // Must not throw when elements do not exist
    nav.indicate_loading("missing", true);
    nav.indicate_loading("missing", false);
    nav.update_item("missing", "New Name", "v2");
    nav.remove_item("missing");
    assert.ok(true);
});

test("ov_Audio_Visualization: restart after stop reconnects source and ignores null element", () => {
    // Null element must not throw
    const bad = new ov_Audio_Visualization(null);
    bad.start({}, {});
    bad.stop();

    const fakeCanvasCtx = {
        canvas: { width: 100, height: 40 },
        clearRect() {}, beginPath() {}, moveTo() {}, lineTo() {}, stroke() {}
    };
    const fakeCanvas = { offsetWidth: 100, offsetHeight: 40, getContext: () => fakeCanvasCtx };
    let connects = 0;
    let disconnects = 0;
    const fakeSource = {
        connect() { connects++; },
        disconnect() { disconnects++; }
    };
    const fakeAudioCtx = {
        createAnalyser: () => ({ fftSize: 0, getByteTimeDomainData() {} })
    };

    const vis = new ov_Audio_Visualization(fakeCanvas);
    vis.start(fakeSource, fakeAudioCtx);
    assert.equal(connects, 1);
    vis.stop();
    assert.equal(disconnects, 1);
    // Restarting after stop must reconnect source!
    vis.start(fakeSource, fakeAudioCtx);
    assert.equal(connects, 2);
    vis.stop();
    assert.equal(disconnects, 2);
});

test("ov_utils, ov_log, and models/data structures: UUIDv4, safe storage, masking, and parse fixes", () => {
    // RFC 4122 UUIDv4 format
    const u1 = create_uuid();
    const u2 = create_uuid();
    assert.match(u1, /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/);
    assert.notEqual(u1, u2);

    // Corrupted JSON in sessionStorage must not crash get_session()
    globalThis.sessionStorage.setItem("vocs_wss://corrupt/api", "{bad json");
    assert.equal(ov_Web_Storage.get_session("vocs", "wss://corrupt/api"), null);
    assert.equal(globalThis.sessionStorage.getItem("vocs_wss://corrupt/api"), null);

    // ov_Log.mask redacts passwords, credentials, compound secret keys, ICE pwd, and SDES inline keys
    const masked = ov_Log.mask('{"password":"p1","new_password":"p2","session_id":"sid9","access_token":"tok7","credential":"c1"} a=ice-pwd:SECRET inline:KEY==');
    assert.equal(masked.includes("p1"), false);
    assert.equal(masked.includes("p2"), false);
    assert.equal(masked.includes("sid9"), false);
    assert.equal(masked.includes("tok7"), false);
    assert.equal(masked.includes("c1"), false);
    assert.equal(masked.includes("SECRET"), false);
    assert.equal(masked.includes("KEY=="), false);

    // ov_Domain.projects must be an ov_Project_Map (not circular ov_Domain_Map)
    const dom = ov_Domain.parse("d1", { name: "Domain 1" });
    assert.equal(dom.projects instanceof ov_Project_Map, true);

    // ov_Project.parse must not mutate caller JSON
    const raw_proj = { domain: "d1" };
    const proj = ov_Project.parse("p1", raw_proj);
    assert.equal(proj.name, "p1");
    assert.equal(Object.prototype.hasOwnProperty.call(raw_proj, "name"), false);

    // ov_User must not expose password property and handles null parse_values
    const usr = ov_User.parse("u1", null);
    assert.equal(usr.name, "u1");
    usr.parse_values(null);
    usr.parse_values({ origin: { domain: "d1", project: "p1" } });
    assert.equal(usr.domain, "d1");
    assert.equal(usr.project, "p1");

    // ov_Role_List.parse handles null and does not double-parse
    assert.equal(ov_Role_List.parse(null).length, 0);
    const roles = ov_Role_List.parse({
        r1: { name: "Ops", layout: { p: 1 } },
        r2: { name: "Empty" },
        admin: { name: "Admins" }
    });
    // without a layout as well, but for the role which grants no loop
    assert.equal(roles.toString(), "r1,r2");
    assert.equal(roles.find("r1").name, "Ops");
});

test("ov_WebRTC, ov_Websocket, and VAD: reconnect/renegotiation, MFA/session guards, and power dB", async () => {
    // 1. ov_WebRTC.disconnect() marks disposed=true, renegotiation does not re-add tracks,
    //    and create_answer() returns null on error (never stale localDescription)
    const fake_ws = new EventTarget();
    fake_ws.server_name = "s1";
    fake_ws.connecting = false;
    fake_ws.connected = true;
    fake_ws.disconnect = () => {};

    const added_tracks = [];
    const fake_track = { kind: "audio", id: "t1", enabled: true, label: "mic", stop() {} };
    const make_fake_stream = () => ({
        getTracks: () => [fake_track],
        getAudioTracks: () => [fake_track],
        clone() { return make_fake_stream(); }
    });
    const prev_pc = globalThis.RTCPeerConnection;
    const prev_nav_media = globalThis.navigator;
    try {
        let should_throw = false;
        Object.defineProperty(globalThis, "navigator", {
            configurable: true,
            value: {
                mediaDevices: {
                    getUserMedia: async () => make_fake_stream()
                }
            }
        });
        await ov_WebRTC_Client.create_local_media_stream();

        globalThis.RTCPeerConnection = class FakePC {
            constructor() {
                this.iceConnectionState = "new";
                this.iceGatheringState = "new";
                this.localDescription = null;
                this._senders = [];
            }
            addEventListener() {}
            getSenders() { return this._senders; }
            addTrack(track) {
                added_tracks.push(track);
                this._senders.push({ track });
            }
            async setRemoteDescription() {
                if (should_throw) throw new Error("renegotiation failed");
            }
            async createAnswer() { return { type: "answer", sdp: "v=0\r\n" }; }
            async setLocalDescription(desc) { this.localDescription = desc; }
            close() { this.iceConnectionState = "closed"; }
        };

        const rtc = ov_WebRTC_Client.setup_connection(fake_ws);
        assert.equal(Boolean(rtc.outbound_stream), true);

        const ans1 = await rtc.create_answer({ type: "offer", sdp: "v=0\r\n" });
        assert.equal(ans1.type, "answer");
        assert.equal(added_tracks.length, 1);

        // Renegotiation must not call addTrack() again for already-added track
        const ans2 = await rtc.create_answer({ type: "offer", sdp: "v=0\r\n" });
        assert.equal(ans2.type, "answer");
        assert.equal(added_tracks.length, 1);

        // Error in create_answer must return null, never stale localDescription
        should_throw = true;
        const ans3 = await rtc.create_answer({ type: "offer", sdp: "v=0\r\n" });
        assert.equal(ans3, null);

        // Disconnect marks instance disposed; setup_connection creates a fresh live instance
        rtc.disconnect();
        assert.equal(rtc.disposed, true);
        assert.equal(rtc.outbound_stream, undefined);
        const rtc2 = ov_WebRTC_Client.setup_connection(fake_ws);
        assert.notEqual(rtc2, rtc);
        assert.equal(rtc2.disposed, false);
        assert.equal(Boolean(rtc2.outbound_stream), true);
        rtc2.on_disconnect(undefined);
        rtc2.disconnect();
    } finally {
        globalThis.RTCPeerConnection = prev_pc;
        Object.defineProperty(globalThis, "navigator", { configurable: true, value: prev_nav_media });
    }

    // 2. ov_Websocket: concurrent connect() awaits in-flight socket, MFA_LOGIN without session throws
    const prev_ws_ctor = globalThis.WebSocket;
    const prev_nav = globalThis.navigator;
    const prev_atob = globalThis.atob;
    const prev_btoa = globalThis.btoa;
    try {
        if (typeof globalThis.atob !== "function") {
            const B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            globalThis.atob = (s) => {
                let out = "", buf = 0, bits = 0;
                for (const ch of s.replace(/=+$/, "")) {
                    buf = (buf << 6) | B64.indexOf(ch);
                    bits += 6;
                    if (bits >= 8) { bits -= 8; out += String.fromCharCode((buf >> bits) & 0xff); }
                }
                return out;
            };
        }
        if (typeof globalThis.btoa !== "function") {
            const B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            globalThis.btoa = (s) => {
                let out = "";
                for (let i = 0; i < s.length; i += 3) {
                    const a = s.charCodeAt(i), b = i + 1 < s.length ? s.charCodeAt(i + 1) : 0, c = i + 2 < s.length ? s.charCodeAt(i + 2) : 0;
                    out += B64[a >> 2] + B64[((a & 3) << 4) | (b >> 4)] + (i + 1 < s.length ? B64[((b & 15) << 2) | (c >> 6)] : "=") + (i + 2 < s.length ? B64[c & 63] : "=");
                }
                return out;
            };
        }
        let open_socket;
        let ctor_calls = 0;
        globalThis.WebSocket = class FakeWS {
            static OPEN = 1;
            constructor() {
                ctor_calls++;
                this.readyState = 1;
                open_socket = this;
            }
            send(raw) {
                const req = JSON.parse(raw);
                if (req.event === ov_Websocket.EVENT.MFA_LOGIN) {
                    Promise.resolve().then(() => this.onmessage({
                        data: JSON.stringify({ uuid: req.uuid, client: req.client, event: req.event, response: {} })
                    }));
                }
            }
            close() { this.readyState = 3; }
        };
        const ws = new ov_Websocket("wss://test.local/api", "test");
        const p1 = ws.connect();
        const p2 = ws.connect();
        assert.equal(ctor_calls, 1);
        open_socket.onopen();
        const [r1, r2] = await Promise.all([p1, p2]);
        assert.equal(r1, true);
        assert.equal(r2, true);

        Object.defineProperty(globalThis, "navigator", {
            configurable: true,
            value: {
                credentials: {
                    get: async () => ({
                        id: "cred1",
                        rawId: new Uint8Array([1, 2]).buffer,
                        type: "public-key",
                        response: {
                            clientDataJSON: new Uint8Array([3]).buffer,
                            authenticatorData: new Uint8Array([4]).buffer,
                            signature: new Uint8Array([5]).buffer,
                            userHandle: null
                        }
                    })
                }
            }
        });

        let mfa_threw = false;
        try {
            await ws.mfa_login({ challenge: "AQID" });
        } catch (err) {
            mfa_threw = Boolean(err && err.error === "MFA login without a session");
        }
        assert.equal(mfa_threw, true);
        ws.logout();
    } finally {
        globalThis.WebSocket = prev_ws_ctor;
        Object.defineProperty(globalThis, "navigator", { configurable: true, value: prev_nav });
        if (prev_atob === undefined) delete globalThis.atob; else globalThis.atob = prev_atob;
        if (prev_btoa === undefined) delete globalThis.btoa; else globalThis.btoa = prev_btoa;
    }

    // 3. VAD power dB formula uses 10*log10(mean_sq): amplitude 0.01 (-40 dBFS) >= -60 dB
    const acc = new Worklet.OVAudioActivityAccumulator({ windowSize: 64, vadThresholdDb: -60, vadMaxZeroCrossings: 2000 });
    const quiet_voice = new Float32Array(64);
    for (let i = 0; i < 64; i++)
        quiet_voice[i] = 0.01 * Math.sin((2 * Math.PI * i) / 32);
    const vad_res = acc.push(quiet_voice);
    assert.equal(vad_res.vad, true);
});

test("css.js: failed style sheet / template loads are logged and still reject", async () => {
    const prev_fetch = globalThis.fetch;
    const prev_error = console.error;
    const logged = [];
    globalThis.fetch = async () => { throw new Error("offline"); };
    console.error = (...args) => logged.push(args.map(String).join(" "));
    try {
        for (const p of [OV_CSS.fetch_style_sheet("/x.css"), OV_CSS.fetch_template("/x.html")]) {
            let rejected = false;
            try { await p; } catch (err) { rejected = String(err).includes("offline"); }
            assert.equal(rejected, true);
        }
        assert.equal(logged.length, 2);
        assert.match(logged[0], /failed to load \/x\.css/);
        assert.match(logged[1], /failed to load \/x\.html/);
    } finally {
        globalThis.fetch = prev_fetch;
        console.error = prev_error;
    }
});

test("ov_config: optional site config /config_vocs.js", async () => {
    const prev_log = console.log, prev_warn = console.warn;
    console.log = () => {};
    console.warn = () => {};
    try {
        // (relative URLs resolve against lib/ov_config.js, in node and jsc)
        // the shipped example: an empty object, nothing changes
        const before = JSON.stringify(ov_Config.config);
        assert.equal(await ov_Config.load_site_config("../config_vocs.js"), true);
        assert.equal(JSON.stringify(ov_Config.config), before);
        // missing file, or a module without a default object: defaults stay
        assert.equal(await ov_Config.load_site_config("../no_such_config.js"), false);
        assert.equal(await ov_Config.load_site_config("./ov_utils/ov_uuid.js"), false);
        assert.equal(JSON.stringify(ov_Config.config), before);
        if (is_node) {
            const src = "export default { MULTI_TALK: true, NOT_A_KEY: 1 };";
            const ok = await ov_Config.load_site_config("data:text/javascript," + encodeURIComponent(src));
            assert.equal(ok, true);
            assert.equal(ov_Config.config.MULTI_TALK, true);
            assert.equal(ov_Config.config.NOT_A_KEY, undefined);
            ov_Config.configure({ MULTI_TALK: false });
        }
    } finally {
        console.log = prev_log;
        console.warn = prev_warn;
    }
});

test("ov_Log.mask_value: masks secret keys by structure, nested, in arrays, cycle-safe", () => {
    const cyc = { name: "n", auth: { access_token: { value: "tok1" }, pin: 1234 } };
    cyc.self = cyc;
    const v = {
        user: "u",
        servers: [{ urls: "turn:x", credential: { secret: "c2" } }],
        session_id: null,
        list: [cyc, cyc],
        when: new Date(0),
        sdp: "a=ice-pwd:PWD3"
    };
    const masked = ov_Log.mask_value(v);
    const text = ov_Log.mask(JSON.stringify(masked));
    for (const secret of ["tok1", "1234", "c2", "PWD3"])
        assert.equal(text.includes(secret), false, secret);
    assert.equal(masked.servers[0].credential, "***");
    assert.equal(masked.servers[0].urls, "turn:x");
    assert.equal(masked.session_id, "***");
    assert.equal(masked.list[0].self, "[Circular]");
    assert.equal(masked.list[1].name, "n"); // a repeated object is no cycle
    assert.equal(masked.when, "1970-01-01T00:00:00.000Z");
    assert.equal(v.servers[0].credential.secret, "c2"); // the input is not changed
    assert.equal(ov_Log.mask_value("plain"), "plain");
    assert.equal(ov_Log.mask_value(null), null);
    // Case-insensitive SDP masking
    const sdp_masked = ov_Log.mask("a=ICE-PWD:SecIce123\r\na=crypto:1 AES_CM_128_HMAC_SHA1_80 INLINE:YWJjZGVmMTIzNDU2");
    assert.equal(sdp_masked.includes("SecIce123"), false);
    assert.equal(sdp_masked.includes("YWJjZGVmMTIzNDU2"), false);
});

test("ov_Websocket & ov_Auth: stale onclose guard, sync throw recovery, clear_session on 5000", async () => {
    const prev_ws_ctor = globalThis.WebSocket;
    try {
        // 1. Sync WebSocket constructor throw must not wedge CONNECTING state
        let fail_first = true;
        const created = [];
        globalThis.WebSocket = class FakeWS {
            static OPEN = 1;
            constructor() {
                if (fail_first) {
                    fail_first = false;
                    throw new Error("sync failure");
                }
                this.readyState = 1;
                this.closed = false;
                created.push(this);
            }
            send(raw) {
                const req = JSON.parse(raw);
                if (req.event === ov_Websocket.EVENT.LOGIN) {
                    Promise.resolve().then(() => this.onmessage({
                        data: JSON.stringify({
                            uuid: req.uuid,
                            client: req.client,
                            event: req.event,
                            response: { session: "sess-xyz", user: "alice" }
                        })
                    }));
                } else if (req.event === ov_Websocket.EVENT.LOGOUT) {
                    Promise.resolve().then(() => this.onmessage({
                        data: JSON.stringify({
                            uuid: req.uuid,
                            client: req.client,
                            event: req.event,
                            response: {}
                        })
                    }));
                }
            }
            close() { this.closed = true; this.readyState = 3; }
        };

        const ws = new ov_Websocket("wss://stale.local/api", "stale");
        let threw = false;
        try { await ws.connect(); } catch { threw = true; }
        assert.equal(threw, true);
        assert.equal(ws.disconnected, true);

        // 2. Stale socket onclose must not tear down a replacement socket
        const p1 = ws.connect();
        const sock1 = created[0];
        sock1.onerror();
        try { await p1; } catch {}

        const p2 = ws.connect();
        const sock2 = created[1];
        sock2.onopen();
        assert.equal(await p2, true);
        assert.equal(ws.connected, true);

        let disconnected_fired = false;
        ws.addEventListener("disconnected", () => { disconnected_fired = true; });
        sock1.onclose({ code: 1006, reason: "", wasClean: false });
        assert.equal(ws.connected, true);
        assert.equal(disconnected_fired, false);

        // 3. Error 5000 clears in-memory session; LOGOUT closes active socket
        await ws.login("alice", "pw");
        assert.equal(Boolean(ws.session), true);
        assert.equal(ov_Auth.has_valid_session(ws), true);

        sock2.onmessage({
            data: JSON.stringify({
                event: "some_event",
                error: { code: 5000, description: "auth error" }
            })
        });
        assert.equal(ws.session, null);
        assert.equal(ov_Auth.has_valid_session(ws), false);

        await ws.logout();
        assert.equal(sock2.closed, true);
    } finally {
        globalThis.WebSocket = prev_ws_ctor;
    }
});

test("Audio devices: list, stored choice, microphone and speaker switch at runtime", async () => {
    const make_track = (device_id) => ({
        kind: "audio", enabled: true, label: "mic " + device_id, readyState: "live",
        stopped: false,
        stop() { this.stopped = true; this.readyState = "ended"; },
        getSettings() { return { deviceId: device_id }; },
        clone() { const t = make_track(device_id); t.enabled = this.enabled; return t; }
    });
    const make_stream = (track) => ({
        getTracks: () => [track],
        getAudioTracks: () => [track],
        clone() { return make_stream(track.clone()); }
    });

    // 1. list(): default entry first, aliases and duplicates dropped
    const prev_nav = globalThis.navigator;
    const constraints = [];
    try {
        Object.defineProperty(globalThis, "navigator", {
            configurable: true,
            value: {
                mediaDevices: {
                    enumerateDevices: async () => [
                        { kind: "audioinput", deviceId: "default", label: "Default - A" },
                        { kind: "audioinput", deviceId: "a", label: "A" },
                        { kind: "audioinput", deviceId: "b", label: "" },
                        { kind: "audioinput", deviceId: "a", label: "A" },
                        { kind: "audiooutput", deviceId: "communications", label: "Comm" },
                        { kind: "audiooutput", deviceId: "s", label: "S" },
                        { kind: "videoinput", deviceId: "v", label: "V" }
                    ],
                    getUserMedia: async (c) => {
                        constraints.push(c);
                        const id = c.audio && c.audio.deviceId;
                        const wanted = id && (id.exact || id);
                        if (wanted === "gone")
                            throw new Error("OverconstrainedError");
                        return make_stream(make_track(wanted || "a"));
                    }
                }
            }
        });

        const devices = await ov_Audio_Devices.list();
        assert.equal(devices.inputs.map(d => d.id).join(","), ",a,b");
        assert.equal(devices.inputs[2].label, "Microphone 2");
        assert.equal(devices.outputs.map(d => d.id).join(","), ",s");

        // 2. stored choice in the local storage, empty is the default
        assert.equal(ov_Audio_Devices.input_device(), "");
        ov_Audio_Devices.set_input_device("b");
        assert.equal(ov_Audio_Devices.input_device(), "b");

        // 3. start with the stored microphone, a missing one falls back
        await ov_WebRTC_Client.create_local_media_stream();
        assert.equal(ov_WebRTC_Client.local_stream().device_id, "b");
        ov_Audio_Devices.set_input_device("gone");
        await ov_WebRTC_Client.create_local_media_stream();
        assert.equal(ov_WebRTC_Client.local_stream().device_id, "a");
        ov_Audio_Devices.set_input_device("");
        assert.equal(ov_Audio_Devices.input_device(), "");

        // 4. runtime switch: same ov_Audio, mute kept, old track stopped,
        //    outbound track replaced in the sender, no renegotiation
        const replaced = [];
        const prev_pc = globalThis.RTCPeerConnection;
        globalThis.RTCPeerConnection = class FakePC {
            constructor() { this.iceConnectionState = "connected"; this._senders = []; }
            addEventListener() {}
            getSenders() { return this._senders; }
            close() {}
        };
        const fake_ws = new EventTarget();
        fake_ws.server_name = "s1";
        fake_ws.disconnect = () => {};
        try {
            const local = ov_WebRTC_Client.local_stream();
            const rtc = ov_WebRTC_Client.setup_connection(fake_ws);
            const old_outbound = rtc.outbound_stream;
            const old_outbound_track = old_outbound.stream.getAudioTracks()[0];
            rtc.peer_connection._senders.push({
                track: old_outbound_track,
                async replaceTrack(t) { replaced.push(t); this.track = t; }
            });
            ov_WebRTC_Client.mute_outbound_stream(true);
            const old_local_track = local.stream.getAudioTracks()[0];

            await ov_WebRTC_Client.set_input_device("b");
            assert.equal(ov_WebRTC_Client.local_stream(), local);
            assert.equal(local.device_id, "b");
            assert.equal(local.mute, true);
            assert.equal(old_local_track.stopped, true);
            assert.equal(replaced.length, 1);
            assert.equal(replaced[0].getSettings().deviceId, "b");
            assert.equal(replaced[0].enabled, false);
            assert.notEqual(rtc.outbound_stream, old_outbound);
            assert.equal(rtc.outbound_stream.mute, true);
            assert.equal(old_outbound_track.stopped, true);
            assert.equal(JSON.stringify(constraints[constraints.length - 1]),
                JSON.stringify({ audio: { deviceId: { exact: "b" } } }));

            // a device that does not open throws, the stream stays
            let failed = false;
            try {
                await ov_WebRTC_Client.set_input_device("gone");
            } catch (e) { failed = true; }
            assert.equal(failed, true);
            assert.equal(local.device_id, "b");

            // two quick changes run one after the other: the first one
            // waits within replaceTrack while the second one is asked for,
            // the sender ends with the track of the second one (live, the
            // one sent), mute kept
            const sender = rtc.peer_connection._senders[0];
            let release_first = null;
            const gate = new Promise(resolve => { release_first = resolve; });
            let calls = 0;
            sender.replaceTrack = async function (t) {
                replaced.push(t);
                if (++calls === 1)
                    await gate;
                this.track = t;
            };
            const first = ov_WebRTC_Client.set_input_device("a");
            const second = ov_WebRTC_Client.set_input_device("b");
            for (let i = 0; i < 50; i++)
                await Promise.resolve();
            release_first();
            await Promise.all([first, second]);
            assert.equal(calls, 2);
            assert.equal(local.device_id, "b");
            assert.equal(sender.track, rtc.outbound_stream.stream.getAudioTracks()[0]);
            assert.equal(sender.track.stopped, false);
            assert.equal(rtc.outbound_stream.mute, true);
            assert.equal(sender.track.enabled, false);

            // a change which fails does not stop the next one
            const failing = ov_WebRTC_Client.set_input_device("gone");
            const after = ov_WebRTC_Client.set_input_device("a");
            let rejected = false;
            try {
                await failing;
            } catch (e) { rejected = true; }
            assert.equal(rejected, true);
            await after;
            assert.equal(local.device_id, "a");
            assert.equal(sender.track, rtc.outbound_stream.stream.getAudioTracks()[0]);
            assert.equal(sender.track.stopped, false);

            // speaker: applied to the inbound audio element if supported
            await ov_WebRTC_Client.set_output_device("s");
            rtc.on_disconnect(undefined);
            rtc.disconnect();
        } finally {
            globalThis.RTCPeerConnection = prev_pc;
        }
    } finally {
        Object.defineProperty(globalThis, "navigator", { configurable: true, value: prev_nav });
    }

    // 5. replace_stream restarts running visualizations and analyses
    const sources = [];
    const ctx = {
        createMediaStreamSource: (stream) => {
            const src = { stream, connected: [], connect(n) { this.connected.push(n); }, disconnect() { this.connected = []; } };
            sources.push(src);
            return src;
        },
        createAnalyser: () => ({ frequencyBinCount: 16, getFloatTimeDomainData() {}, getByteTimeDomainData() {}, disconnect() {} })
    };
    const audio = new ov_Audio(make_stream(make_track("a")), ctx);
    const canvas = { offsetWidth: 10, offsetHeight: 10, getContext: () => ({ canvas: {}, clearRect() {}, beginPath() {}, moveTo() {}, lineTo() {}, stroke() {} }) };
    const vis = audio.create_visualization(canvas);
    const stopped_vis = audio.create_visualization(canvas);
    stopped_vis.stop();
    await audio.start_activity_analyses();
    assert.equal(audio.analysis_mode, "analyser");

    audio.replace_stream(make_stream(make_track("b")));
    assert.equal(sources.length, 2);
    assert.equal(sources[0].connected.length, 0);
    assert.equal(vis.running, true);
    assert.equal(stopped_vis.running, false);
    assert.equal(audio.device_id, "b");
    await Promise.resolve();
    assert.equal(audio.analysis_mode, "analyser");
    // visualization analyser + activity analyser on the new source
    assert.equal(sources[1].connected.length, 2);
    audio.dispose();
    assert.equal(vis.running, false);
});

// two quick changes of the speaker run one after the other: the element
// ends with the device asked for last, also if the first setSinkId finishes
// after the second one was asked for
test("ov_WebRTC: set_output_device changes one at a time, in order", async () => {
    const prev = {
        pc: globalThis.RTCPeerConnection,
        media: globalThis.HTMLMediaElement,
        nav: globalThis.navigator,
        ctx: globalThis.AudioContext
    };
    let track_listener = null;
    globalThis.RTCPeerConnection = class FakePC {
        constructor() { this.iceConnectionState = "connected"; }
        addEventListener(type, fn) { if (type === "track") track_listener = fn; }
        close() {}
    };
    globalThis.HTMLMediaElement = { prototype: { setSinkId() {} } };
    const fakeTrack = { enabled: true };
    const fakeStream = { getAudioTracks: () => [fakeTrack], clone() { return fakeStream; } };
    globalThis.AudioContext = function () {
        return {
            createMediaStreamSource: () => ({ connect() {}, disconnect() {} }),
            createAnalyser: () => ({ frequencyBinCount: 16, getFloatTimeDomainData() {} })
        };
    };
    Object.defineProperty(globalThis, "navigator", {
        configurable: true,
        value: { mediaDevices: { getUserMedia: async () => fakeStream } }
    });
    let rtc = null;
    let release_first = () => { };
    try {
        ov_Config.configure({ ICE_SERVERS: [] });
        await ov_WebRTC.create_local_media_stream();
        rtc = new ov_WebRTC({ server_name: "out", addEventListener() {} }, {});

        const calls = [];
        const gate = new Promise(resolve => { release_first = resolve; });
        const element_of = document.createElement;
        let element = null;
        document.createElement = (tag) => {
            const e = element_of(tag);
            if (tag === "audio") {
                element = e;
                e.sinkId = "";
                e.setSinkId = async function (id) {
                    calls.push(id);
                    if (id === "x")
                        await gate;
                    this.sinkId = id;
                };
            }
            return e;
        };
        try {
            const track = { muted: false, readyState: "live" };
            track_listener({ streams: [{ id: "in_out", getTracks: () => [track] }], track });
        } finally {
            document.createElement = element_of;
        }
        assert.ok(element);
        await ov_WebRTC.set_output_device("");
        calls.length = 0;

        const first = ov_WebRTC.set_output_device("x");
        const second = ov_WebRTC.set_output_device("y");
        for (let i = 0; i < 50; i++)
            await Promise.resolve();
        // the second one waits for the first one
        assert.equal(calls.join(","), "x");
        release_first();
        await Promise.all([first, second]);
        assert.equal(calls.join(","), "x,y");
        assert.equal(element.sinkId, "y");

        // the same device again: no call
        await ov_WebRTC.set_output_device("y");
        assert.equal(calls.length, 2);
    } finally {
        // (a failed check must not leave the queue of changes waiting)
        release_first();
        if (rtc)
            rtc.disconnect();
        await ov_WebRTC.set_output_device("");
        globalThis.RTCPeerConnection = prev.pc;
        globalThis.HTMLMediaElement = prev.media;
        globalThis.AudioContext = prev.ctx;
        Object.defineProperty(globalThis, "navigator", { configurable: true, value: prev.nav });
    }
});

/*
 *      ------------------------------------------------------------------------
 *
 *      Modules of the voice client page (app/vocs/views/loops), 4.6.5 fixes
 *
 *      ------------------------------------------------------------------------
 */

// ov_Connection hands the error of the websocket to the callback as it is
test("ov_Connection: disconnect detail passed through, undefined for a clean close", () => {
    class WS extends EventTarget {
        constructor(name, url, session) {
            super();
            this.server_name = name;
            this.server_url = "https://localhost/";
            this.session = session;
        }
    }
    const ws = ov_Connection.setup_connection(WS);
    const got = [];
    ov_Connection.on_disconnect((w, error) => got.push({ w, error }));

    const error = { code: 5000, description: "auth" };
    ws.dispatchEvent(new CustomEvent("disconnected", { detail: error }));
    ws.dispatchEvent(new CustomEvent("disconnected"));
    ws.dispatchEvent(new CustomEvent("disconnected", { detail: "text" }));

    assert.equal(got.length, 3);
    assert.equal(got[0].w, ws);
    assert.equal(got[0].error, error);
    assert.equal(got[0].error.code, 5000);
    assert.equal(got[1].error, undefined);
    assert.equal(got[2].error, undefined);

    // another connection set up since: not told for the former one
    const ws2 = ov_Connection.setup_connection(WS);
    ws.dispatchEvent(new CustomEvent("disconnected"));
    assert.equal(got.length, 3);
    ov_Connection.on_disconnect(undefined);
    assert.equal(ov_Connection.websocket, ws2);
});

// AUTHORIZE_ROLE keeps the role in the session of the websocket also where
// the page has no sessionStorage (e.g. a sandbox)
test("ov_Websocket: role kept in the session without sessionStorage", async () => {
    let last_ws = null;
    class FakeWS {
        static OPEN = 1;
        constructor(url) {
            this.url = url;
            this.readyState = 1;
            this.sent = [];
            last_ws = this;
        }
        send(data) { this.sent.push(data); }
        close() {
            this.readyState = 3;
            if (this.onclose) this.onclose({ code: 1000, reason: "", wasClean: true });
        }
    }
    const prev_ws = globalThis.WebSocket;
    const prev_window_store = globalThis.window.sessionStorage;
    const prev_store = globalThis.sessionStorage;
    globalThis.WebSocket = FakeWS;

    const answer = (event, response) => {
        const sent = last_ws.sent.map(m => JSON.parse(m)).filter(m => m.event === event).pop();
        assert.ok(sent, "sent " + event);
        last_ws.onmessage({
            data: JSON.stringify({ event, uuid: sent.uuid, client: sent.client, response })
        });
    };
    const settle = async () => {
        for (let i = 0; i < 10; i++) await Promise.resolve();
    };

    try {
        globalThis.window.sessionStorage = undefined;
        delete globalThis.sessionStorage;

        const ws = new ov_Websocket("srv", "wss://nostore/api");
        const c = ws.connect();
        await last_ws.onopen();
        assert.equal(await c, true);

        const login = ws.login("alice", "secret");
        answer("login", { session: "s-1" });
        await login;
        assert.equal(ws.authenticated, true);
        assert.ok(ws.session, "a session in memory");
        assert.equal(ws.session.session, "s-1");

        const authorize = ws.send_event(ov_Websocket.EVENT.AUTHORIZE_ROLE, { role: "ops" });
        answer(ov_Websocket.EVENT.AUTHORIZE_ROLE, { id: "ops" });
        await settle();
        // the roles of the user are asked for once authorized
        answer(ov_Websocket.EVENT.USER_ROLES, { roles: {} });
        await authorize;
        await settle();

        assert.equal(ws.authorized, true);
        assert.equal(ws.user.role, "ops");
        assert.equal(ws.session && ws.session.role, "ops");
        last_ws.close();
    } finally {
        globalThis.WebSocket = prev_ws;
        globalThis.window.sessionStorage = prev_window_store;
        globalThis.sessionStorage = prev_store;
    }
});

/* The modules of the page import "/lib/...", the path at the server. A copy
 * of each module (but those of lib/) in a temporary directory imports the
 * files of base instead, the ones of lib/ as the tests do (the same module
 * instances). Node only. */
const app_modules = new Map();

async function import_app(rel) {
    const fs = await import("node:fs/promises");
    const os = await import("node:os");
    const path = await import("node:path");
    const url = await import("node:url");

    const dir = path.join(os.tmpdir(), "ov_voice_client_test_" + process.pid);
    if (app_modules.size === 0) {
        await fs.mkdir(dir, { recursive: true });
        const { rmSync } = await import("node:fs");
        process.on("exit", () => rmSync(dir, { recursive: true, force: true }));
    }

    const copy_of = r => path.join(dir, r.replace(/[\/]/g, "_").replace(/\.js$/, ".mjs"));

    async function copy(r) {
        if (app_modules.has(r))
            return app_modules.get(r);
        const target = url.pathToFileURL(copy_of(r)).href;
        app_modules.set(r, target);

        let text = await fs.readFile(new URL(r, base), "utf8");
        const specifiers = [...text.matchAll(/(\bfrom\s+|\bimport\s+)(["'])([^"']+)\2/g)];
        const replace = new Map();
        for (const m of specifiers) {
            const spec = m[3];
            let resolved;
            if (spec.startsWith("/"))
                resolved = spec.slice(1);
            else if (spec.startsWith("."))
                resolved = new URL(spec, "http://x/" + r).pathname.slice(1);
            else
                continue;
            // lib/ imports relative paths only: the same instances
            replace.set(spec, resolved.startsWith("lib/")
                ? new URL(resolved, base).href
                : await copy(resolved));
        }
        text = text.replace(/(\bfrom\s+|\bimport\s+)(["'])([^"']+)\2/g,
            (all, kw, q, spec) => replace.has(spec) ? kw + q + replace.get(spec) + q : all);
        await fs.writeFile(copy_of(r), text);
        return target;
    }

    return import(await copy(rel));
}

/* Elements of the page by their id: each one is there, with what the modules
 * use of it; any other method is a stub which is counted */
class PageElement extends FakeEventTarget {
    constructor(id) {
        super();
        this.id = id;
        this.open = false;
        this.checked = false;
        this.disabled = false;
        this.paused = true;
        this.value = undefined;
        this.innerText = "";
        this.textContent = "";
        this.style = {};
        this.calls = [];
        this.children_by_selector = new Map();
        const classes = new Set();
        this.classList = {
            add: (...c) => c.forEach(x => classes.add(x)),
            remove: (...c) => c.forEach(x => classes.delete(x)),
            contains: c => classes.has(c),
            toggle: (c, f) => (f ? classes.add(c) : classes.delete(c))
        };
        return new Proxy(this, {
            get: (target, prop, receiver) => {
                if (prop in target || typeof prop === "symbol")
                    return Reflect.get(target, prop, receiver);
                return (...args) => { target.calls.push({ prop, args }); };
            }
        });
    }
    querySelector(sel) {
        if (!this.children_by_selector.has(sel))
            this.children_by_selector.set(sel, new PageElement(sel));
        return this.children_by_selector.get(sel);
    }
    getContext() {
        // a 2D context: any property may be set, any method is a stub
        return new Proxy({}, {
            get: (target, prop) => (prop in target) ? target[prop] : () => {}
        });
    }
    show(message) { this.calls.push({ prop: "show", args: [message] }); this.open = true; }
    hide() { this.calls.push({ prop: "hide", args: [] }); this.open = false; }
}

function page_dom() {
    const elements = new Map();
    const by_id = id => {
        if (!elements.has(id)) elements.set(id, new PageElement(id));
        return elements.get(id);
    };
    const doc_events = new FakeEventTarget();
    const win_events = new FakeEventTarget();
    const saved = {
        document: globalThis.document,
        win_add: globalThis.window.addEventListener,
        win_remove: globalThis.window.removeEventListener,
        win_dispatch: globalThis.window.dispatchEvent,
        navigator: globalThis.navigator,
        mutation_observer: globalThis.MutationObserver
    };
    // audio_settings.js follows the open attribute of the menu slider
    globalThis.MutationObserver = class {
        observe() {}
        disconnect() {}
    };
    globalThis.document = Object.assign(Object.create(saved.document), {
        getElementById: by_id,
        querySelector: sel => by_id(sel.startsWith("#") ? sel.slice(1) : sel),
        querySelectorAll: () => [],
        addEventListener: (t, f, o) => doc_events.addEventListener(t, f, o),
        removeEventListener: (t, f) => doc_events.removeEventListener(t, f),
        dispatchEvent: ev => doc_events.dispatchEvent(ev),
        documentElement: {},
        adoptedStyleSheets: []
    });
    globalThis.window.addEventListener = (t, f) => win_events.addEventListener(t, f);
    globalThis.window.removeEventListener = (t, f) => win_events.removeEventListener(t, f);
    globalThis.window.dispatchEvent = ev => win_events.dispatchEvent(ev);
    globalThis.navigator = {};
    return {
        by_id,
        window_event: type => win_events.dispatchEvent(new CustomEvent(type)),
        restore() {
            globalThis.document = saved.document;
            globalThis.window.addEventListener = saved.win_add;
            globalThis.window.removeEventListener = saved.win_remove;
            globalThis.window.dispatchEvent = saved.win_dispatch;
            globalThis.navigator = saved.navigator;
            globalThis.MutationObserver = saved.mutation_observer;
        }
    };
}

// runs the timeouts set since ids_before (e.g. the sleep of DELAY_STREAM_UNMUTE)
async function run_new_timeouts(ids_before) {
    for (const [id, t] of [...active_timeouts]) {
        if (ids_before.has(id)) continue;
        active_timeouts.delete(id);
        t.fn();
    }
    for (let i = 0; i < 10; i++) await Promise.resolve();
}

/* A local stream whose mute is recorded, set as the one of ov_WebRTC */
async function recorded_local_stream() {
    const prev_nav = globalThis.navigator;
    const prev_ac = globalThis.AudioContext;
    const track = { enabled: true, stop() {} };
    const stream = { getAudioTracks: () => [track], getTracks: () => [track], clone() { return stream; } };
    globalThis.AudioContext = function () {
        return {
            createMediaStreamSource: () => ({ connect() {}, disconnect() {} }),
            createAnalyser: () => ({ frequencyBinCount: 16, getFloatTimeDomainData() {} })
        };
    };
    globalThis.navigator = { mediaDevices: { getUserMedia: async () => stream } };
    try {
        // (the context of ov_Audio is created once, by whichever test was first)
        const context = ov_Audio.audio_context();
        if (context && !context.ov_test_analyser) {
            const create = context.createAnalyser;
            context.createAnalyser = function () {
                const analyser = (typeof create === "function") ? create.call(this) : {};
                return Object.assign(analyser || {}, {
                    fftSize: analyser && analyser.fftSize || 32,
                    frequencyBinCount: analyser && analyser.frequencyBinCount || 16,
                    getByteTimeDomainData() {},
                    // (the level of analyse())
                    getFloatTimeDomainData(frame) { frame.fill(context.test_level || 0); },
                    connect() {},
                    disconnect() {}
                });
            };
            context.ov_test_analyser = true;
        }
        await ov_WebRTC_Client.create_local_media_stream();
    } finally {
        globalThis.navigator = prev_nav;
        globalThis.AudioContext = prev_ac;
    }
    return ov_WebRTC_Client.local_stream();
}

if (is_node) {

test("ptt_bar: a release in between cancels a delayed unmute, blur and touchcancel release", async () => {
    const PTT_Bar = await import_app("app/vocs/views/loops/js/ui/ptt_bar.js");
    const local = await recorded_local_stream();
    const page = page_dom();
    const prev_delay = ov_Config.config.DELAY_STREAM_UNMUTE;
    ov_Config.config.DELAY_STREAM_UNMUTE = 50;
    try {
        PTT_Bar.init();
        const ptt = page.by_id("push_to_talk_button");
        assert.equal(local.mute, true, "muted after init");

        // press, release, press: the first press resumes after the second one
        let ids = new Set(active_timeouts.keys());
        ptt.dispatchEvent(new CustomEvent("mousedown"));
        const first = new Set([...active_timeouts.keys()].filter(id => !ids.has(id)));
        assert.equal(first.size, 1, "waits DELAY_STREAM_UNMUTE");
        ptt.dispatchEvent(new CustomEvent("mouseup"));
        ptt.dispatchEvent(new CustomEvent("mousedown"));

        // the first one is stale: nothing unmuted, not shown active
        for (const id of first) {
            const t = active_timeouts.get(id);
            active_timeouts.delete(id);
            t.fn();
        }
        for (let i = 0; i < 10; i++) await Promise.resolve();
        assert.equal(local.mute, true, "a stale press does not unmute");
        assert.equal(ptt.classList.contains("active"), false);

        // the second one is the press now
        await run_new_timeouts(ids);
        assert.equal(local.mute, false, "unmuted by the current press");
        assert.equal(ptt.classList.contains("active"), true);

        // the window loses the focus while pressed (PTT): released
        page.window_event("blur");
        assert.equal(local.mute, true, "released on blur");
        assert.equal(ptt.classList.contains("active"), false);

        // a touch which the browser cancels: released
        ids = new Set(active_timeouts.keys());
        ptt.dispatchEvent(new CustomEvent("touchstart"));
        await run_new_timeouts(ids);
        assert.equal(local.mute, false);
        ptt.dispatchEvent(new CustomEvent("touchcancel"));
        assert.equal(local.mute, true, "released on touchcancel");

        // the same at the fullscreen area
        PTT_Bar.enable_FPTT_Button(true);
        const area = page.by_id("fptt_area");
        ids = new Set(active_timeouts.keys());
        area.dispatchEvent(Object.assign(new CustomEvent("touchstart"), { preventDefault() {} }));
        await run_new_timeouts(ids);
        assert.equal(local.mute, false);
        area.dispatchEvent(new CustomEvent("touchcancel"));
        assert.equal(local.mute, true, "fullscreen area released on touchcancel");
    } finally {
        ov_Config.config.DELAY_STREAM_UNMUTE = prev_delay;
        page.restore();
    }
});

test("settings_slider: secure voice (hardware PTT) shows the PTT button, not the mute button", async () => {
    const Settings = await import_app("app/vocs/views/loops/js/ui/settings_slider.js");
    const PTT_Bar = await import_app("app/vocs/views/loops/js/ui/ptt_bar.js");
    const Audio_Settings = await import_app("app/vocs/views/loops/js/ui/audio_settings.js");
    const local = await recorded_local_stream();
    const page = page_dom();
    try {
        PTT_Bar.init();
        await Settings.init();
        Audio_Settings.init(); // (looks at the microphone with each change)
        const hardware = page.by_id("hardware_checkbox");
        const ptt = page.by_id("push_to_talk_button");
        const mute = page.by_id("toggle_to_talk_button");

        hardware.checked = true;
        hardware.dispatchEvent(new CustomEvent("change"));
        assert.equal(ptt.classList.contains("removed"), false, "PTT button shown");
        assert.equal(mute.classList.contains("removed"), true, "mute button removed");
        assert.equal(ptt.disabled, true, "the hardware talks, not the button");
        assert.equal(local.mute, false, "the hardware mutes");
        assert.equal(page.by_id("ptt_mute_options").classList.contains("removed"), true);

        // back: as the checkboxes say (PTT unchecked: PTT button)
        hardware.checked = false;
        page.by_id("ptt_checkbox").checked = true;
        hardware.dispatchEvent(new CustomEvent("change"));
        assert.equal(ptt.classList.contains("removed"), true);
        assert.equal(mute.classList.contains("removed"), false);
        assert.equal(ptt.disabled, false);
        assert.equal(local.mute, true, "muted without the hardware");
        await Audio_Settings.check_microphone();
    } finally {
        page.restore();
    }
});

test("menu_slider: the state of the server is redrawn while the menu is open only", async () => {
    const Menu = await import_app("app/vocs/views/loops/js/ui/menu_slider.js");
    const page = page_dom();
    const before = new Set(active_intervals.keys());
    const added = () => [...active_intervals].filter(([id]) => !before.has(id));
    try {
        Menu.init();
        Menu.open_slider();
        Menu.open_slider(); // (e.g. by the button of the loading screen)
        assert.equal(added().length, 1);
        added()[0][1].fn();
        assert.equal(added().length, 1);
        // closed by its close button or the backdrop
        page.by_id("menu_slider").hide();
        added()[0][1].fn();
        assert.equal(added().length, 0);
        // by the menu button
        Menu.open_slider();
        assert.equal(added().length, 1);
        page.by_id("open_menu_button").dispatchEvent(new CustomEvent("click"));
        assert.equal(added().length, 0);
    } finally {
        for (const [id] of added()) active_intervals.delete(id);
        page.restore();
    }
});

/* The PTT bar with fake devices: fn gets the page, the local stream and helpers.
 * All intervals set by the bar are run by poll(), config is restored */
async function with_ptt_bar(options, fn) {
    const PTT_Bar = await import_app("app/vocs/views/loops/js/ui/ptt_bar.js");
    const local = await recorded_local_stream();
    const page = page_dom();
    const saved = {};
    for (const [key, value] of Object.entries(options.config || {})) {
        saved[key] = ov_Config.config[key];
        ov_Config.config[key] = value;
    }
    const before = new Set(active_intervals.keys());
    const pads = options.pads || [];
    globalThis.navigator.getGamepads = () => pads;
    let hid;
    if (options.hid) {
        hid = new FakeEventTarget();
        hid.getDevices = async () => options.hid;
        globalThis.navigator.hid = hid;
    }
    const event = (type, props) => Object.assign(new CustomEvent(type), props);
    const h = {
        PTT_Bar, local, page, pads, hid, event,
        intervals: () => [...active_intervals].filter(([id]) => !before.has(id)),
        // settles the delayed unmute of whatever do_it presses
        async run(do_it) {
            const ids = new Set(active_timeouts.keys());
            await do_it();
            for (let i = 0; i < 10; i++) await Promise.resolve();
            await run_new_timeouts(ids);
        },
        poll: () => h.run(() => { for (const [, t] of h.intervals()) t.fn(); }),
        pad_event: (type, pad) =>
            h.run(() => globalThis.window.dispatchEvent(event(type, { gamepad: pad }))),
        doc: (type, props) => h.run(() => globalThis.document.dispatchEvent(event(type, props))),
        element: (id, type, props) => h.run(() => page.by_id(id).dispatchEvent(event(type, props))),
        key: (type, props) => h.doc(type, Object.assign({ key: " ", code: "Space" }, props))
    };
    try {
        await h.run(() => PTT_Bar.init());
        await fn(h);
    } finally {
        if (PTT_Bar.remove)
            PTT_Bar.remove();
        for (const [id] of h.intervals()) active_intervals.delete(id);
        Object.assign(ov_Config.config, saved);
        page.restore();
    }
}

const fake_pad = (index = 0) => ({
    index, id: "pad", connected: true, buttons: [{ pressed: false }], axes: []
});

class FakeHID extends FakeEventTarget {
    constructor() {
        super();
        this.productName = "foot switch";
        this.opened = false;
        this.opens = 0;
    }
    async open() {
        this.opens++;
        if (this.opened) throw new Error("InvalidStateError");
        this.opened = true;
    }
    report(value) {
        this.dispatchEvent(Object.assign(new CustomEvent("inputreport"),
            { data: new DataView(new Uint8Array(value === undefined ? [] : [value]).buffer) }));
    }
}

test("ptt_bar: a gamepad which is lost while pressed releases its press", async () => {
    const losses = {
        "event gamepaddisconnected": async (h, pad) => {
            h.pads[0] = null;
            await h.pad_event("gamepaddisconnected", pad);
        },
        "null without an event": async h => { h.pads[0] = null; await h.poll(); },
        "connected false": async (h, pad) => { pad.connected = false; await h.poll(); },
        "no buttons": async (h, pad) => { pad.buttons = []; await h.poll(); },
        "exception in the poll": async h => {
            globalThis.navigator.getGamepads = () => { throw new Error("SecurityError"); };
            await h.poll();
        },
        "page hidden": async h => {
            globalThis.document.hidden = true;
            await h.doc("visibilitychange");
            await h.poll();
        },
        "page left": async h => { await h.run(() => h.page.window_event("pagehide")); },
        "view left": async h => {
            h.PTT_Bar.remove();
            assert.equal(h.intervals().length, 0, "no poll after the view");
        }
    };
    for (const [name, lose] of Object.entries(losses))
        await with_ptt_bar({ pads: [fake_pad()] }, async h => {
            const pad = h.pads[0];
            pad.buttons[0].pressed = true;
            await h.poll();
            assert.equal(h.local.mute, false, name + ": pressed");
            await lose(h, pad);
            assert.equal(h.local.mute, true, name + ": released");
        });
});

test("ptt_bar: a lost gamepad keeps the press of another input", async () => {
    const others = {
        key: [h => h.key("keydown"), h => h.key("keyup")],
        mouse: [h => h.element("push_to_talk_button", "mousedown", { button: 0 }),
            h => h.element("push_to_talk_button", "mouseup", { button: 0 })],
        touch: [h => h.element("push_to_talk_button", "touchstart"),
            h => h.element("push_to_talk_button", "touchend")],
        "second gamepad": [
            h => { h.pads[1].buttons[0].pressed = true; return h.poll(); },
            h => { h.pads[1].buttons[0].pressed = false; return h.poll(); }]
    };
    for (const [name, [press, release]] of Object.entries(others))
        await with_ptt_bar({ pads: [fake_pad(0), fake_pad(1)] }, async h => {
            const pad = h.pads[0];
            pad.buttons[0].pressed = true;
            await h.poll();
            await press(h);
            h.pads[0] = null;
            await h.pad_event("gamepaddisconnected", pad);
            assert.equal(h.local.mute, false, name + " is still held");
            await release(h);
            assert.equal(h.local.mute, true, name + " released");
        });
});

test("ptt_bar: mute-button mode, a lost device does not toggle", async () => {
    const device = new FakeHID();
    await with_ptt_bar({ pads: [fake_pad()], hid: [device], config: { PTT: false } }, async h => {
        const pad = h.pads[0];
        // open, by a press and release of the gamepad
        pad.buttons[0].pressed = true;
        await h.poll();
        assert.equal(h.local.mute, true, "toggles with the release");
        pad.buttons[0].pressed = false;
        await h.poll();
        assert.equal(h.local.mute, false);

        for (const lose of [
            () => { h.pads[0] = null; return h.pad_event("gamepaddisconnected", pad); },
            () => h.poll(),
        ]) {
            h.pads[0] = pad;
            await h.pad_event("gamepadconnected", pad);
            pad.buttons[0].pressed = true;
            await h.poll();
            h.pads[0] = null;
            await lose();
            assert.equal(h.local.mute, false, "gamepad lost: as it was");
            pad.buttons[0].pressed = false;
        }

        await h.run(() => device.report(32));
        await h.run(() => h.hid.dispatchEvent(h.event("disconnect", { device })));
        assert.equal(h.local.mute, false, "HID lost: as it was");
    });
});

test("ptt_bar: a HID device which is lost while pressed releases its press", async () => {
    const losses = {
        "event disconnect": (h, d) => h.run(() => h.hid.dispatchEvent(h.event("disconnect", { device: d }))),
        "closed without an event": (h, d) => { d.opened = false; return h.poll(); },
        "report not readable": (h, d) => h.run(() => d.report(undefined)),
        "page hidden": h => { globalThis.document.hidden = true; return h.doc("visibilitychange"); },
        "view left": h => h.PTT_Bar.remove()
    };
    for (const [name, lose] of Object.entries(losses)) {
        const device = new FakeHID();
        await with_ptt_bar({ hid: [device] }, async h => {
            await h.run(() => device.report(32));
            assert.equal(h.local.mute, false, name + ": pressed");
            await lose(h, device);
            assert.equal(h.local.mute, true, name + ": released");
        });
        // only what it pressed
        const second = new FakeHID();
        if (name !== "page hidden" && name !== "view left")
            await with_ptt_bar({ hid: [second] }, async h => {
                await h.key("keydown");
                await h.run(() => second.report(32));
                await lose(h, second);
                assert.equal(h.local.mute, false, name + ": the key is still held");
                await h.key("keyup");
                assert.equal(h.local.mute, true);
            });
    }
});

test("ptt_bar: one interval for a gamepad, one listener for a HID device", async () => {
    const device = new FakeHID();
    await with_ptt_bar({ pads: [fake_pad()], hid: [device], config: { PTT: false } }, async h => {
        await h.pad_event("gamepadconnected", h.pads[0]);
        assert.equal(h.intervals().length, 1, "one interval");
        h.pads[0].buttons[0].pressed = true;
        await h.poll();
        h.pads[0].buttons[0].pressed = false;
        await h.poll();
        assert.equal(h.local.mute, false, "one press of the gamepad toggles once");

        await h.run(() => h.hid.dispatchEvent(h.event("connect", { device })));
        await h.run(() => globalThis.window.dispatchEvent(new CustomEvent("new_hid", { detail: device })));
        assert.equal(device.opens, 1, "opened once");
        assert.equal(device._listeners.get("inputreport").size, 1);
        await h.run(() => device.report(32));
        await h.run(() => device.report(0));
        assert.equal(h.local.mute, true, "one press of the HID device toggles once");
        await h.run(() => device.report(0));
        assert.equal(h.local.mute, true, "a report without a press before does not toggle");

        // unplugged, plugged in again
        device.opened = false;
        await h.run(() => h.hid.dispatchEvent(h.event("disconnect", { device })));
        await h.run(() => h.hid.dispatchEvent(h.event("connect", { device })));
        assert.equal(device.opens, 2);
        await h.run(() => device.report(32));
        await h.run(() => device.report(0));
        assert.equal(h.local.mute, false, "works again");
    });
    // a view rendered again takes the open device
    await with_ptt_bar({ hid: [device] }, async h => {
        await h.run(() => device.report(32));
        assert.equal(h.local.mute, false);
        await h.run(() => h.PTT_Bar.init());
        assert.equal(h.local.mute, true, "a new view starts muted");
        assert.equal(device._listeners.get("inputreport").size, 1);
        await h.run(() => device.report(32));
        assert.equal(h.local.mute, false);
    });
});

test("ptt_bar: secure voice PTT ignores gamepad and HID, leaving it mutes", async () => {
    const device = new FakeHID();
    await with_ptt_bar({
        pads: [fake_pad()], hid: [device], config: { SECURE_VOICE_PTT: true }
    }, async h => {
        assert.equal(h.local.mute, false, "the hardware mutes, not the page");
        for (const pressed of [true, false]) {
            h.pads[0].buttons[0].pressed = pressed;
            await h.poll();
            assert.equal(h.local.mute, false, "gamepad ignored");
            await h.run(() => device.report(pressed ? 32 : 0));
            assert.equal(h.local.mute, false, "HID ignored");
        }
        await h.key("keydown", { key: "Escape", code: "Escape" });
        await h.run(() => h.page.window_event("blur"));
        assert.equal(h.local.mute, false);

        // pressed before the change: its release does nothing any more
        await h.run(() => device.report(32));
        await h.run(() => {
            h.PTT_Bar.enable_PTT_button(true);
            h.PTT_Bar.enable_soft_PTT_button(true);
        });
        assert.equal(h.local.mute, true, "without the hardware: muted until PTT");
        await h.run(() => device.report(0));
        await h.run(() => device.report(32));
        assert.equal(h.local.mute, false);
        await h.run(() => device.report(0));
        assert.equal(h.local.mute, true);
    });
});

test("ptt_bar: releases of key and mouse which were lost", async () => {
    await with_ptt_bar({ config: { DELAY_STREAM_UNMUTE: 50 } }, async h => {
        // the loading screen covers what was pressed: mouseup of the document
        for (const id of ["push_to_talk_button", "fptt_area"]) {
            await h.element(id, "mousedown", { button: 0 });
            assert.equal(h.local.mute, false);
            await h.doc("mouseup", { button: 0 });
            assert.equal(h.local.mute, true, id + ": mouseup elsewhere");
        }
        // another button of the mouse is not the release
        await h.element("push_to_talk_button", "mousedown", { button: 0 });
        await h.doc("mouseup", { button: 2, buttons: 1 });
        assert.equal(h.local.mute, false);
        // a context menu takes the mouseup
        await h.doc("contextmenu");
        assert.equal(h.local.mute, true, "contextmenu");
        // left before DELAY_STREAM_UNMUTE was over
        await h.run(() => {
            const button = h.page.by_id("push_to_talk_button");
            button.dispatchEvent(h.event("mousedown", { button: 0 }));
            button.dispatchEvent(h.event("mouseout"));
        });
        assert.equal(h.local.mute, true, "mouseout during the delay");

        // the trigger was switched off meanwhile
        await h.key("keydown");
        assert.equal(h.local.mute, false);
        h.PTT_Bar.enable_key_press(false);
        await h.key("keyup");
        assert.equal(h.local.mute, true, "keyup of a key switched off");
        h.PTT_Bar.enable_key_press(true);
        await h.doc("mousedown", { button: 1 });
        assert.equal(h.local.mute, false);
        h.PTT_Bar.enable_mouse_middle_click(false);
        await h.doc("mouseup", { button: 1 });
        assert.equal(h.local.mute, true, "middle button switched off");

        // macOS: no keyup while the command key is down
        await h.key("keydown");
        await h.key("keydown", { key: "Meta", code: "MetaLeft" });
        assert.equal(h.local.mute, true, "command key");

        // released by the blur: a repeat of the key does not press again
        await h.key("keydown");
        await h.run(() => h.page.window_event("blur"));
        await h.key("keydown", { repeat: true });
        assert.equal(h.local.mute, true, "repeat is no press");
    });
    await with_ptt_bar({ config: { MUTE_KEY_DEF: "a" } }, async h => {
        await h.key("keydown", { key: "a", code: "KeyA" });
        assert.equal(h.local.mute, false);
        await h.key("keyup", { key: "A", code: "KeyA" });
        assert.equal(h.local.mute, true, "released with shift");
    });
});

test("ptt_bar: a key held while a form takes the focus is released", async () => {
    const PTT_Bar = await import_app("app/vocs/views/loops/js/ui/ptt_bar.js");
    const local = await recorded_local_stream();
    const page = page_dom();
    const form = new PageElement("form");
    globalThis.document.querySelectorAll = () => [form];
    const key = type => globalThis.document.dispatchEvent(
        Object.assign(new CustomEvent(type), { key: " ", code: "Space" }));
    try {
        PTT_Bar.init();
        const ids = new Set(active_timeouts.keys());
        key("keydown");
        await run_new_timeouts(ids);
        assert.equal(local.mute, false);
        form.dispatchEvent(new CustomEvent("focusin"));
        key("keyup");
        assert.equal(local.mute, true);
    } finally {
        if (PTT_Bar.remove) PTT_Bar.remove();
        page.restore();
    }
});

test("loop_view: a refused change keeps participants, a release while it is answered is told", async () => {
    const Loop_View = await import_app("app/vocs/views/loops/js/ui/loop_view.js");
    const local = await recorded_local_stream();
    const page = page_dom();
    const prev = ov_Connection.websocket;
    const sent = [];
    let answer;
    class WS extends EventTarget {
        constructor(name) { super(); this.server_name = name; this.user = { id: "alice", role: "r" }; }
        disconnect() {}
        async send_event(name, parameter) {
            sent.push([name, parameter.state]);
            if (name === ov_Vocs.EVENT.SWITCH_LOOP_STATE)
                return answer(parameter);
            return { client: "c", loop: parameter.loop, state: parameter.state };
        }
    }
    const loop = {
        loop_id: "loop1", state: "recv", participants: 3,
        add_active_speaker() {}, remove_active_speaker() {}
    };
    const talking = () => sent.filter(e => e[0] === ov_Vocs.EVENT.TALKING).map(e => e[1]);
    try {
        ov_Connection.setup_connection(WS);
        await Loop_View.init();
        local.mute = true;

        for (const error of [
            { error: { code: 1, description: "refused" }, response: {} },
            { error: "no response of the server" }
        ]) {
            answer = () => { throw error; };
            assert.equal(await Loop_View.update_loop_state(loop, "send"), false);
            assert.equal(loop.participants, 3, "participants kept");
            assert.equal(loop.state, "recv", "state kept");
        }

        // refused while talking: the server is told again that we talk
        loop.state = "send";
        local.mute = false;
        sent.length = 0;
        answer = () => { throw { error: "x", response: {} }; };
        await Loop_View.update_loop_state(loop, "recv");
        assert.equal(talking().join(), "false,true");

        // redraw after a reconnect with PTT held, released before the answer
        sent.length = 0;
        answer = p => { local.mute = true; return { loop: p.loop, state: p.state, participants: [{}, {}] }; };
        await Loop_View.update_loop_state(loop, "send");
        assert.equal(loop.participants, 2);
        assert.equal(talking().pop(), false, "the release is told");
    } finally {
        ov_Connection.removeEventListeners();
        if (prev) ov_Connection.setup_connection(WS);
        page.restore();
    }
});

/* The real loading screen, the one of the page */
async function real_loading_screen(page) {
    const { default: ov_Loading } =
        await import_app("components/loading/loading_screen.js");
    const screen = new ov_Loading();
    const parts = new Map();
    const part = id => {
        if (!parts.has(id)) parts.set(id, new PageElement(id));
        return parts.get(id);
    };
    screen.shadowRoot.querySelector = sel => part(sel.slice(1));
    screen.shadowRoot.getElementById = part;
    screen.addEventListener = () => {};
    await screen.connectedCallback();
    const by_id = globalThis.document.querySelector;
    globalThis.document.querySelector = sel =>
        sel === "#loading_screen" ? screen : by_id(sel);
    return {
        screen,
        shown: () => part("loading_screen").classList.contains("loading")
            ? part("message").innerText : undefined
    };
}

/* The view with one loop (state send) and a server which answers: fn gets the
 * loop, what was sent and helpers. */
async function with_loop_view(options, fn) {
    const View = await import_app("app/vocs/views/loops/js/ui/view.js");
    const PTT_Bar = await import_app("app/vocs/views/loops/js/ui/ptt_bar.js");
    const Loop_View = await import_app("app/vocs/views/loops/js/ui/loop_view.js");
    const local = await recorded_local_stream();
    const page = page_dom();
    const saved = {};
    for (const [key, value] of Object.entries(options.config || {})) {
        saved[key] = ov_Config.config[key];
        ov_Config.config[key] = value;
    }
    const sent = [];
    class WS extends EventTarget {
        constructor(name) {
            super();
            this.server_name = name;
            this.client_id = "me";
            this.authorized = true;
            this.user = { id: "alice", name: "alice", role: "r", project: "p", roles: { values: [] } };
        }
        disconnect() {}
        async send_event(name, parameter = {}) {
            if (name === ov_Vocs.EVENT.TALKING) {
                sent.push(parameter.state);
                return { client: "me", user: "alice", role: "r", loop: parameter.loop, state: parameter.state };
            }
            if (name === ov_Vocs.EVENT.SWITCH_LOOP_STATE)
                return { loop: parameter.loop, state: parameter.state,
                    participants: [{ client: "me", user: "alice", role: "r" }] };
            return { loops: {} };
        }
    }
    const loop = new ov_Loop();
    loop.shadowRoot.isConnected = false; // (not drawn)
    loop.setAttribute = (name, value) => loop.attributeChangedCallback(name, undefined, value);
    loop.loop_id = "loop1";
    loop.state = "send";
    const loop_page = { active: true, values: [loop], find: id => id === "loop1" ? loop : undefined, has: () => true };
    const settle = async () => { for (let i = 0; i < 40; i++) await Promise.resolve(); };
    const h = {
        View, PTT_Bar, Loop_View, local, page, sent, loop, settle,
        ws: ov_Connection.setup_connection(WS),
        speakers: () => loop.active_speakers.map(s => s.id).join(),
        active: () => page.by_id("push_to_talk_button").classList.contains("active"),
        async key(type) {
            const ids = new Set(active_timeouts.keys());
            globalThis.document.dispatchEvent(Object.assign(new CustomEvent(type),
                { key: " ", code: "Space", preventDefault() {} }));
            await settle();
            await run_new_timeouts(ids);
            await settle();
        }
    };
    try {
        h.loading = await real_loading_screen(page);
        Object.assign(globalThis.navigator, options.navigator);
        page.by_id("loops").pages = [loop_page];
        page.by_id("loops").draw = async () => {};
        await View.init();
        await Loop_View.draw();
        await fn(h);
    } finally {
        PTT_Bar.enable_soft_PTT_button(true);
        PTT_Bar.remove();
        ov_Connection.removeEventListeners();
        Object.assign(ov_Config.config, saved);
        page.restore();
    }
}

test("view: the notice of a lost connection stays, PTT is not active until it is back", async () => {
    const lost = "Server closed connection. Trying to reconnect...";
    await with_loop_view({}, async h => {
        await h.key("keydown");
        assert.equal(h.active(), true, "connected: active");
        assert.equal(h.sent.pop(), true);

        // lost while talking: not active any more, the notice stays
        h.View.indicate_loading(true, lost);
        assert.equal(h.active(), false, "lost while pressed");
        await h.key("keyup");
        h.sent.length = 0;
        await h.key("keydown");
        assert.equal(h.loading.shown(), lost, "press");
        assert.equal(h.active(), false, "pressed without a connection");
        await h.key("keyup");
        h.page.by_id("loops").dispatchEvent(new CustomEvent("volume_change",
            { detail: { loop: { loop_id: "loop1" }, value: "50" } }));
        await h.settle();
        assert.equal(h.loading.shown(), lost, "volume");
        assert.equal(h.sent.length, 0, "nobody to tell");

        // still held once the connection is back: shown and told
        await h.key("keydown");
        h.View.indicate_loading(false);
        assert.equal(h.loading.shown(), undefined, "connected again");
        assert.equal(h.active(), true, "still held");
        await h.Loop_View.draw();
        assert.equal(h.sent.pop(), true, "still held: told");

        // released meanwhile
        h.View.indicate_loading(true, lost);
        await h.key("keyup");
        h.sent.length = 0;
        h.View.indicate_loading(false);
        await h.Loop_View.draw();
        assert.equal(h.active(), false, "released");
        assert.ok(!h.sent.includes(true), "released: not told");
        assert.equal(h.local.mute, true);
    });
});

// the stream analysed: speech, or digital silence as the hardware mutes
async function analyse(on) {
    ov_Audio.audio_context().test_level = on ? 0.1 : 0;
    for (const [, t] of [...active_intervals])
        if (t.ms === 250) t.fn();
    for (let i = 0; i < 40; i++) await Promise.resolve();
}

test("view: secure voice, speech without a connection does not hide the notice", async () => {
    const lost = "Server closed connection. Trying to reconnect...";
    await with_loop_view({ config: { SECURE_VOICE_PTT: true } }, async h => {
        await analyse(false);
        await analyse(true);
        assert.equal(h.active(), true);

        // another microphone: nothing is heard of it yet
        await h.settle();
        h.sent.length = 0;
        h.local.replace_stream({ ...h.local.stream });
        await h.settle();
        assert.equal(h.sent.join(), "false,true");
        assert.equal(h.active(), true);
        await analyse(false);
        assert.equal(h.active(), false);

        h.View.indicate_loading(true, lost);
        h.sent.length = 0;
        await analyse(true);
        assert.equal(h.loading.shown(), lost);
        assert.equal(h.active(), false);
        assert.equal(h.sent.length, 0);

        // still speaking once the connection is back
        h.View.indicate_loading(false);
        assert.equal(h.active(), true);
        await analyse(false);
    });
});

test("loop_view: a client which is gone does not stay shown as speaking", async () => {
    await with_loop_view({}, async h => {
        const send = (event, message, message_type = "loop_broadcast") => {
            h.ws.dispatchEvent(new CustomEvent(event, {
                detail: { message, sender: { client: message.client, message_type } } }));
            return h.settle();
        };
        const talk = (user, client) =>
            send("client_talking", { loop: "loop1", state: true, user, client, role: "r" });
        const participant = (user, client) => ({ user, client, role: "r" });

        // bob is there with two clients, carol talks as well
        await talk("bob", "b1");
        await talk("bob", "b2");
        await talk("carol", "c1");
        assert.equal(h.speakers(), "bob,bob,carol");

        // somebody joins: nobody is removed
        const all = [participant("alice", "me"), participant("bob", "b1"),
            participant("bob", "b2"), participant("carol", "c1")];
        await send("client_switch_loop_state", { loop: "loop1", state: "recv", user: "dave",
            client: "d1", role: "r", participants: [...all, participant("dave", "d1")] });
        assert.equal(h.speakers(), "bob,bob,carol");

        // the connection of one client of bob is lost: only the state is told
        await send("client_switch_loop_state", { loop: "loop1", state: "none", user: "bob",
            client: "b1", role: "r", participants: all.filter(p => p.client !== "b1") });
        assert.equal(h.speakers(), "bob,carol", "the other client of bob talks still");
        await send("client_switch_loop_state", { loop: "loop1", state: "none", user: "bob",
            client: "b2", role: "r", participants: [all[0], all[3]] });
        assert.equal(h.speakers(), "carol");
        assert.equal(h.loop.participants, 2);

        // without a list of participants nothing is known
        await send("client_switch_loop_state", { loop: "loop1", state: "none", user: "x",
            client: "x", role: "r" });
        assert.equal(h.speakers(), "carol");
    });
});

/* The audio settings with the devices of h.devices: h.change() tells that they
 * changed. Of the loops (h.sink) and the test sound the speaker used. */
async function with_audio_settings(options, fn) {
    const Settings = await import_app("app/vocs/views/loops/js/ui/audio_settings.js");
    const PTT_Bar = await import_app("app/vocs/views/loops/js/ui/ptt_bar.js");
    const local = await recorded_local_stream();
    const page = page_dom();
    const prev = { media: globalThis.HTMLMediaElement, pc: globalThis.RTCPeerConnection };
    const create_element = globalThis.document.createElement;
    const settle = async () => { for (let i = 0; i < 100; i++) await Promise.resolve(); };
    const media_devices = new FakeEventTarget();
    const h = {
        Settings, PTT_Bar, local, page, settle, media_devices,
        devices: options.devices || [],
        async change() {
            media_devices.dispatchEvent(new CustomEvent("devicechange"));
            await settle();
        },
        async open() {
            page.by_id("menu_slider").open = true;
            page.by_id("menu_slider").querySelector("#audio_options").open = true;
            page.by_id("menu_slider").querySelector("#audio_options")
                .dispatchEvent(new CustomEvent("toggle"));
            await settle();
        },
        part: id => page.by_id("menu_slider").querySelector("#" + id)
    };
    // an element keeps the id of a speaker which is gone
    const with_sink = element => Object.assign(element, {
        sinkId: "",
        async setSinkId(id) {
            if (id && !h.devices.some(d => d.deviceId === id && !d.blocked))
                throw new Error("NotFoundError");
            this.sinkId = id;
        }
    });
    let rtc;
    try {
        globalThis.HTMLMediaElement = class { setSinkId() {} };
        media_devices.enumerateDevices = async () => h.devices.filter(d => !d.blocked);
        media_devices.getUserMedia = async () => { throw new Error("NotFoundError"); };
        Object.assign(media_devices, options.media_devices);
        globalThis.navigator = { mediaDevices: media_devices };
        let told_track;
        globalThis.RTCPeerConnection = class {
            addEventListener(type, fn) { if (type === "track") told_track = fn; }
            getSenders() { return []; }
            close() {}
        };
        globalThis.document.createElement = tag =>
            tag === "audio" ? with_sink(create_element(tag)) : create_element(tag);
        ov_Audio_Devices.set_output_device(options.speaker || "");
        await ov_WebRTC_Client.set_output_device(options.speaker || "");
        const ws = Object.assign(new EventTarget(), { server_name: "s", disconnect() {} });
        rtc = ov_WebRTC_Client.setup_connection(ws);
        told_track({ streams: [{ id: "loops", getTracks: () => [] }], track: {} });
        const container = fakeBody.querySelector("#audio_container");
        const element = container.children[container.children.length - 1];
        h.sink = () => element.sinkId;
        with_sink(h.part("speaker_test_audio"));
        h.test_sink = () => h.part("speaker_test_audio").sinkId;
        PTT_Bar.init();
        Settings.init();
        await settle();
        await fn(h);
    } finally {
        PTT_Bar.remove();
        if (rtc) rtc.disconnect();
        ov_Audio_Devices.set_output_device("");
        await ov_WebRTC_Client.set_output_device("");
        globalThis.HTMLMediaElement = prev.media;
        globalThis.RTCPeerConnection = prev.pc;
        page.restore();
    }
}

test("audio_settings: a chosen speaker which is unplugged, and back", async () => {
    const built_in = { kind: "audiooutput", deviceId: "built_in", label: "B" };
    const usb = { kind: "audiooutput", deviceId: "usb", label: "U" };
    await with_audio_settings({ devices: [built_in, usb], speaker: "usb" }, async h => {
        assert.equal(h.sink(), "usb");
        assert.equal(h.test_sink(), "usb");
        h.devices = [built_in];
        await h.change();
        assert.equal(h.sink(), "", "the default one");
        assert.equal(h.test_sink(), "");
        assert.equal(ov_Audio_Devices.output_device(), "usb", "the choice is kept");
        h.devices = [built_in, usb];
        await h.change();
        assert.equal(h.sink(), "usb", "taken again");
        assert.equal(h.test_sink(), "usb");
    });
});

test("audio_settings: a speaker of a former session is allowed again by a click (Firefox)", async () => {
    // listed, and taken by setSinkId, only once it was asked for
    const usb = { kind: "audiooutput", deviceId: "usb", label: "U", blocked: true };
    const asked = [];
    const selectAudioOutput = async (options) => {
        asked.push(options && options.deviceId);
        usb.blocked = false;
        return { deviceId: "usb" };
    };
    await with_audio_settings({ devices: [usb], speaker: "usb", media_devices: { selectAudioOutput } }, async h => {
        assert.equal(h.sink(), "", "not allowed yet");
        await h.open();
        assert.match(h.part("speaker_hint").textContent, /not available.*Choose speaker/);

        h.part("speaker_choose").dispatchEvent(new CustomEvent("click"));
        await h.settle();
        assert.equal(asked.join(), "usb", "the stored id is told");
        assert.equal(h.sink(), "usb");
        assert.equal(h.part("speaker_hint").textContent, "");

        // in use: asked for another one, the browser shows its dialog
        h.part("speaker_choose").dispatchEvent(new CustomEvent("click"));
        await h.settle();
        assert.equal(asked.length, 2);
        assert.equal(asked[1], undefined);
    });
});

test("view: a microphone which ends is replaced by the default one, or told", async () => {
    const make_track = id => ({
        kind: "audio", enabled: true, readyState: "live", label: id,
        stop() { this.readyState = "ended"; }, // (no event: as browsers do)
        getSettings: () => ({ deviceId: id })
    });
    const make_stream = track => ({
        getTracks: () => [track], getAudioTracks: () => [track],
        clone: () => make_stream(Object.assign(make_track(track.label), { enabled: track.enabled }))
    });
    let available = true;
    const opened = [];
    const media_devices = Object.assign(new FakeEventTarget(), {
        enumerateDevices: async () => [],
        getUserMedia: async constraints => {
            opened.push(constraints.audio);
            if (!available) throw new Error("NotFoundError");
            return make_stream(make_track("default" + opened.length));
        }
    });
    const permission = {};
    const navigator = { mediaDevices: media_devices, permissions: { query: async () => permission } };
    await with_loop_view({ navigator }, async h => {
        const track = () => h.local.stream.getAudioTracks()[0];
        const end = async () => {
            track().readyState = "ended";
            track().onended();
            await h.settle();
        };
        const warning = () => h.page.by_id("microphone_warning").textContent;

        // another one is there: taken, and we go on talking
        await h.key("keydown");
        const former = track();
        await end();
        assert.notEqual(track(), former);
        assert.equal(opened.join(), "true", "the default one");
        assert.equal(warning(), "");
        assert.equal(h.active(), true);
        assert.equal(h.sent.pop(), true);
        assert.equal(h.local.mute, false);

        // none: told to the user and to the others in the loop
        available = false;
        await end();
        assert.match(warning(), /does not work/);
        assert.equal(h.active(), false);
        assert.equal(h.sent.pop(), false);
        assert.equal(h.speakers(), "");
        h.sent.length = 0;
        await h.key("keyup");
        await h.key("keydown");
        assert.equal(h.active(), false, "a press does not talk");
        await h.Loop_View.update_loop_state(h.loop, "recv");
        await h.Loop_View.update_loop_state(h.loop, "send");
        assert.ok(!h.sent.includes(true), "nor does a loop which is joined");
        assert.match(warning(), /does not work/, "it stays");

        // plugged in again, the key is held still
        available = true;
        media_devices.dispatchEvent(new CustomEvent("devicechange"));
        await h.settle();
        assert.equal(warning(), "");
        assert.equal(h.active(), true);
        assert.equal(h.sent.pop(), true);
        await h.key("keyup");

        // the permission is withdrawn, and given again
        available = false;
        await end();
        assert.match(warning(), /does not work/);
        available = true;
        permission.onchange();
        await h.settle();
        assert.equal(warning(), "");
        assert.equal(h.active(), false, "not pressed");

        // stopped by us: the one which replaced it is not looked at
        const count = opened.length;
        await ov_WebRTC_Client.set_input_device("");
        await h.settle();
        assert.equal(opened.length, count + 1);
        assert.equal(warning(), "");
    });
});

test("view: secure voice, no other microphone replaces the chosen one", async () => {
    const make_track = id => ({
        kind: "audio", enabled: true, readyState: "live", label: id,
        stop() { this.readyState = "ended"; },
        getSettings: () => ({ deviceId: id })
    });
    const make_stream = track => ({
        getTracks: () => [track], getAudioTracks: () => [track],
        clone: () => make_stream(Object.assign(make_track(track.label), { enabled: track.enabled }))
    });
    const input = id => ({ kind: "audioinput", deviceId: id, label: id });
    let devices = [input("built_in"), input("headset")];
    const opened = [];
    const media_devices = Object.assign(new FakeEventTarget(), {
        enumerateDevices: async () => devices,
        getUserMedia: async constraints => {
            const id = constraints.audio.deviceId ? constraints.audio.deviceId.exact : "built_in";
            opened.push(id);
            if (!devices.some(d => d.deviceId === id)) throw new Error("NotFoundError");
            return make_stream(make_track(id));
        }
    });
    const navigator = { mediaDevices: media_devices };
    ov_Audio_Devices.set_input_device("headset");
    try {
        await with_loop_view({ navigator, config: { SECURE_VOICE_PTT: true } }, async h => {
            const track = () => h.local.stream.getAudioTracks()[0];
            const warning = () => h.page.by_id("microphone_warning").textContent;
            const change = async list => {
                devices = list;
                media_devices.dispatchEvent(new CustomEvent("devicechange"));
                await h.settle();
            };
            const unplug = async () => {
                devices = [input("built_in")];
                track().readyState = "ended";
                track().onended();
                await change(devices);
            };
            const secure = async value => {
                const checkbox = h.page.by_id("hardware_checkbox");
                checkbox.checked = value;
                checkbox.dispatchEvent(new CustomEvent("change"));
                await h.settle();
            };
            await change(devices);
            assert.equal(track().label, "headset");
            await analyse(true);
            assert.equal(h.active(), true);

            // unplugged while talking: told, nothing else is opened
            opened.length = 0;
            await unplug();
            assert.equal(opened.join(), "", "no other microphone");
            assert.match(warning(), /not available/);
            assert.equal(h.active(), false);
            assert.equal(h.sent.pop(), false);

            // back
            await change([input("built_in"), input("headset")]);
            assert.equal(opened.join(), "headset");
            assert.equal(warning(), "");
            assert.equal(h.local.mute, false, "the hardware mutes");

            // the buttons mute the default one: it may be used, until the
            // hardware shall mute again
            await unplug();
            opened.length = 0;
            await secure(false);
            assert.equal(track().label, "built_in");
            assert.equal(warning(), "");
            assert.equal(h.local.mute, true);
            const fallback = track();
            await secure(true);
            assert.equal(fallback.readyState, "ended", "closed");
            assert.equal(opened.join(), "built_in", "not opened again");
            assert.match(warning(), /not available/);

            // chosen by the user
            const list = h.page.by_id("menu_slider").querySelector("#microphone_list");
            list.dispatchEvent(change_of({ name: "microphone", value: "" }));
            await h.settle();
            assert.equal(track().label, "built_in");
            assert.equal(warning(), "");

            // none chosen: the one which was used is taken again, no other one
            await change([input("built_in"), input("other")]);
            opened.length = 0;
            devices = [input("other")];
            track().readyState = "ended";
            track().onended();
            await change(devices);
            assert.equal(opened.join(), "");
            assert.match(warning(), /not available/);
            await change([input("built_in"), input("other")]);
            assert.equal(opened.join(), "built_in");
            assert.equal(warning(), "");

            // the page was loaded without the chosen one: the default one is
            // open, and closed before the view is there; so is what is sent
            ov_Audio_Devices.set_input_device("headset");
            const rtc = ov_WebRTC_Client.setup_connection(
                Object.assign(new EventTarget(), { server_name: "s", disconnect() {} }));
            const sent_track = rtc.outbound_stream.stream.getAudioTracks()[0];
            assert.equal(sent_track.readyState, "live");
            const Settings = await import_app("app/vocs/views/loops/js/ui/audio_settings.js");
            Settings.init();
            assert.equal(track().readyState, "ended");
            assert.equal(sent_track.readyState, "ended");
            assert.match(warning(), /not available/);
            await h.settle();
            assert.equal(opened.join(), "built_in", "not opened again");
            rtc.disconnect();
        });
    } finally {
        ov_Audio_Devices.set_input_device("");
    }
});

test("view: secure voice, a loop joined while the hardware mutes is not told as talking", async () => {
    await with_loop_view({ config: { SECURE_VOICE_PTT: true } }, async h => {
        const join = async () => {
            await h.Loop_View.update_loop_state(h.loop, "recv");
            h.sent.length = 0;
            await h.Loop_View.update_loop_state(h.loop, "send");
        };
        await analyse(false);
        await join();
        assert.equal(h.sent.length, 0, "hardware muted");
        assert.equal(h.speakers(), "");

        await analyse(true);
        await join();
        assert.equal(h.sent.join(), "true", "speech");
        assert.equal(h.speakers(), "alice");

        // back to the buttons while speaking, and to the hardware again
        h.PTT_Bar.enable_soft_PTT_button(true);
        assert.equal(h.active(), false);
        assert.equal(h.local.current_activity, undefined, "not analysed");
        h.sent.length = 0;
        h.PTT_Bar.enable_soft_PTT_button(false);
        await h.settle();
        assert.equal(h.active(), true, "still speaking");
        assert.equal(h.sent.pop(), true);
        await analyse(false);
        assert.equal(h.sent.pop(), false);
    });
});

test("view: a loop is shown as the server has it, not as the DB or the page wants it", async () => {
    await with_loop_view({}, async h => {
        const { TALKING, SWITCH_LOOP_STATE } = ov_Vocs.EVENT;
        const asked = [];
        const answer = h.ws.send_event.bind(h.ws);
        let refused = {};
        h.ws.send_event = async (name, parameter) => {
            if (name === SWITCH_LOOP_STATE) {
                asked.push(parameter.state);
                if (refused) throw { error: { code: 5004, description: "permission" }, response: refused };
            }
            return answer(name, parameter);
        };

        // the stored state is refused after the login: not joined
        h.loop.state = "send";
        await h.Loop_View.draw();
        assert.equal(h.loop.state, "none", "refused");
        assert.equal(h.sent.includes(true), false);

        // the role may listen only by now: no more is asked for
        refused = undefined;
        asked.length = 0;
        h.loop.state = "send";
        h.loop.permission = "recv";
        await h.Loop_View.draw();
        assert.equal(asked.join(), "recv");
        assert.equal(h.loop.state, "recv");

        // failed halfway: the state of the answer, not the one before
        h.loop.permission = "send";
        await h.Loop_View.update_loop_state(h.loop, "send");
        assert.equal(h.loop.state, "send");
        refused = { loop: "loop1", state: "recv", participants: [] };
        await h.Loop_View.update_loop_state(h.loop, "none");
        assert.equal(h.loop.state, "recv");
        // (the request as it was is no state)
        refused = { loop: "loop1", state: "send" };
        await h.Loop_View.update_loop_state(h.loop, "send");
        assert.equal(h.loop.state, "recv");
        refused = undefined;

        // the right is taken away while talking: told by the server itself
        await h.Loop_View.update_loop_state(h.loop, "send");
        await h.key("keydown");
        assert.equal(h.speakers(), "alice");
        asked.length = 0;
        const told = async (state, client, role = "r") => {
            h.ws.dispatchEvent(new CustomEvent(SWITCH_LOOP_STATE, { detail: {
                message: { loop: "loop1", state, participants: [{ client: "me" }, { client: "b" }], role },
                sender: { client, message_type: "user_broadcast" } } }));
            await h.settle();
        };
        await told("none", undefined, "other");
        assert.equal(h.loop.state, "send", "another role");
        await told("recv");
        assert.equal(h.loop.state, "recv");
        assert.equal(h.speakers(), "");
        assert.equal(h.loop.participants, 2);
        await told("none");
        assert.equal(h.loop.state, "none");
        assert.equal(asked.join(), "", "not asked for again");

        // done by another client of the user: followed
        await told("recv", "c2");
        assert.equal(asked.join(), "recv");
        assert.equal(h.loop.state, "recv");
        await h.key("keyup");
    });
});

function loop_event(h, message_type, client, message) {
    h.ws.dispatchEvent(new CustomEvent(ov_Vocs.EVENT.SWITCH_LOOP_STATE, { detail: {
        message: { loop: "loop1", user: "alice", role: "r", ...message },
        sender: { client, message_type } } }));
    return h.settle();
}

test("loop_view: the late end of the former connection of this client changes nothing", async () => {
    await with_loop_view({}, async h => {
        const me = { client: "me", user: "alice", role: "r" };
        await h.Loop_View.update_loop_state(h.loop, "send");
        await h.key("keydown");
        await loop_event(h, "loop_broadcast", "me",
            { state: "none", participants: [me, { client: "b", user: "bob", role: "r" }] });
        assert.equal(h.loop.state, "send", "joined with the present connection");
        assert.equal(h.loop.participants, 2);
        assert.equal(h.speakers(), "alice");

        // left: no participant any more
        await loop_event(h, "loop_broadcast", "me", { state: "none", participants: [] });
        assert.equal(h.loop.state, "none");
    });
});

test("loop_view: joined again with another group, the talk is told again", async () => {
    await with_loop_view({}, async h => {
        const participants = [{ client: "me", user: "alice", role: "r" }];
        await h.Loop_View.update_loop_state(h.loop, "send");
        await h.key("keydown");
        h.sent.length = 0;
        await loop_event(h, "loop_broadcast", "me", { state: "none", participants: [] });
        await loop_event(h, "loop_broadcast", "me", { state: "recv", participants });
        assert.equal(h.sent.length, 0);
        await loop_event(h, "user_broadcast", undefined, { state: "send", participants });
        assert.equal(h.loop.state, "send");
        assert.equal(h.sent.join(), "true");
        assert.equal(h.speakers(), "alice");

        // released: nothing to tell
        await h.key("keyup");
        h.sent.length = 0;
        await loop_event(h, "user_broadcast", undefined, { state: "send", participants });
        assert.equal(h.sent.length, 0);
    });
});

test("loop_view: a right taken away while the start of talking is told", async () => {
    await with_loop_view({}, async h => {
        await h.Loop_View.update_loop_state(h.loop, "recv");
        await h.key("keydown");
        const send_event = h.ws.send_event.bind(h.ws);
        let answer;
        h.ws.send_event = async (name, parameter) => {
            if (name === ov_Vocs.EVENT.TALKING && parameter.state)
                await new Promise(resolve => { answer = resolve; });
            return send_event(name, parameter);
        };
        const done = h.Loop_View.update_loop_state(h.loop, "send");
        await h.settle();
        assert.equal(h.loop.state, "send", "shown as soon as it is answered");
        await loop_event(h, "user_broadcast", undefined,
            { state: "recv", participants: [{ client: "me", user: "alice", role: "r" }] });
        answer();
        await done;
        assert.equal(h.loop.state, "recv");
        assert.equal(h.speakers(), "", "not talking");
    });
});

test("loop_view: a loop joined while no audio reaches the server is not told as talking", async () => {
    await with_loop_view({}, async h => {
        await h.Loop_View.update_loop_state(h.loop, "recv");
        await h.key("keydown");
        h.View.indicate_interruption(true);
        await h.settle();
        h.sent.length = 0;
        await h.Loop_View.update_loop_state(h.loop, "send");
        assert.ok(!h.sent.includes(true), "interrupted");
        h.View.indicate_interruption(false);
        await h.settle();
        assert.equal(h.sent.pop(), true, "it works again");
    });
});

test("ov_Websocket: the messages of the admins are asked for after the login", async () => {
    const former = globalThis.WebSocket;
    let socket;
    ov_Config.config.BROADCAST_REGISTRATION = true;
    globalThis.WebSocket = class {
        static OPEN = 1;
        constructor() { this.readyState = 1; this.sent = []; socket = this; }
        send(data) { this.sent.push(JSON.parse(data)); }
        close() { this.readyState = 3; if (this.onclose) this.onclose({ code: 1000, wasClean: true }); }
    };
    try {
        const ws = new ov_Websocket("srv", "wss://localhost/api");
        const connected = ws.connect();
        await socket.onopen();
        await connected;
        assert.equal(socket.sent.length, 0, "refused before the login");
        const login = ws.login("alice", "secret");
        const { event, uuid, client } = socket.sent[0];
        socket.onmessage({ data: JSON.stringify({ event, uuid, client, type: "unicast",
            response: { session: "s" } }) });
        await login;
        assert.equal(socket.sent.map(e => e.event).join(), "login,register");
        ws.disconnect();
        await Promise.resolve();
    } finally {
        ov_Config.config.BROADCAST_REGISTRATION = false;
        globalThis.WebSocket = former;
    }
});

function loop_of_page() {
    const l2 = new ov_Loop();
    l2.shadowRoot.isConnected = false;
    l2.setAttribute = (name, value) => l2.attributeChangedCallback(name, undefined, value);
    l2.loop_id = "loop1"; l2.state = "none";
    return l2;
}

test("ov_Loop_View: left while a former connection is still there, all elements of the loop", async () => {
    await with_loop_view({}, async h => {
        const l2 = loop_of_page();
        h.Loop_View.pages.push({ active: false, values: [l2], find: id => id === "loop1" ? l2 : undefined, has: () => true });
        const me = { client: "me", user: "alice", role: "r" };
        l2.state = "send"; h.loop.state = "send";
        // server: answer and broadcasts of leaving, the former connection (same client) is still there
        await loop_event(h, "loop_broadcast", "me", { state: "none", participants: [me] });
        await loop_event(h, "user_broadcast", "me", { state: "none", participants: [me] });
        assert.equal(h.loop.state + "," + l2.state, "none,none");
    });
});

test("ov_Loop_View: a talker which came back listening does not talk", async () => {
    await with_loop_view({}, async h => {
        const p = c => ({ client: c, user: c, role: "r" });
        h.ws.dispatchEvent(new CustomEvent(ov_Vocs.EVENT.TALKING, { detail: {
            message: { loop: "loop1", state: true, user: "bob", client: "b", role: "r" },
            sender: { client: "b", message_type: "loop_broadcast" } } }));
        await h.settle();
        assert.equal(h.speakers(), "bob");
        await loop_event(h, "loop_broadcast", "b", { state: "recv", user: "bob", participants: [p("me"), p("b"), p("b")] });
        await loop_event(h, "loop_broadcast", "b", { state: "none", user: "bob", participants: [p("me"), p("b")] });
        assert.equal(h.speakers(), "", "bob does not talk");
    });
});

test("ov_Loop_View: the end of a former connection does not end our talking", async () => {
    await with_loop_view({}, async h => {
        const told = state => h.ws.dispatchEvent(new CustomEvent(ov_Vocs.EVENT.TALKING, { detail: {
            message: { loop: "loop1", state, user: "alice", client: "me", role: "r" },
            sender: { client: "me", message_type: "loop_broadcast" } } }));
        h.loop.state = "send";
        await h.key("keydown");
        told(true); await h.settle();
        assert.equal(h.speakers(), "alice");
        told(false); await h.settle();
        assert.equal(h.speakers(), "alice", "still talking");
        await h.key("keyup");
        told(false); await h.settle();
        assert.equal(h.speakers(), "");
    });
});

test("ov_Loop_View: own talking ends on each page of the loop", async () => {
    await with_loop_view({}, async h => {
        const l2 = loop_of_page();
        h.Loop_View.pages.push({ active: false, values: [l2], find: id => id === "loop1" ? l2 : undefined, has: () => true });
        const orig = h.ws.send_event.bind(h.ws);
        // as the server: TALKING is broadcast to all, sender included, before the answer
        h.ws.send_event = async (n, p) => {
            if (n === ov_Vocs.EVENT.TALKING)
                h.ws.dispatchEvent(new CustomEvent(n, { detail: { message: { loop: p.loop, state: p.state, user: "alice", client: "me", role: "r" }, sender: { client: "me", message_type: "loop_broadcast" } } }));
            const r = await orig(n, p);
            if (n === ov_Vocs.EVENT.SWITCH_LOOP_STATE)
                h.ws.dispatchEvent(new CustomEvent(n, { detail: { message: { ...r, user: "alice", role: "r", client: "me" }, sender: { client: "me", message_type: "user_broadcast" } } }));
            return r;
        };
        h.loop.state = "send"; l2.state = "send";
        await h.key("keydown"); await h.settle();
        await h.Loop_View.update_loop_state(h.loop, "recv"); await h.settle();
        assert.equal(l2.state, "recv");
        assert.equal(l2.active_speakers.length, 0, "the other page");
    });
});

test("ov_Loop_View: loops of a page come back for a user without settings", async () => {
    await with_loop_view({}, async h => {
        const l2 = loop_of_page(); l2.loop_id = "loop2"; l2.state = "none";
        const mk = l => ({ active: false, values: [l], find: id => id === l.loop_id ? l : undefined, has: id => id === l.loop_id });
        const pages = [mk(h.loop), mk(l2)]; pages[0].active = true;
        h.Loop_View.pages.splice(0, 9, ...pages);
        let stored = {};
        const s = h.ws.send_event.bind(h.ws);
        h.ws.send_event = async (n, p) => {
            if (n === "db_get_user_data") return { data: JSON.parse(JSON.stringify(stored)) };
            if (n === "db_set_user_data") { stored = JSON.parse(JSON.stringify(p)); return {}; }
            return s(n, p);
        };
        const el = h.page.by_id("loops"); el.page_index = 0;
        el.show_page = i => { pages.forEach((p, k) => p.active = k === i); el.page_index = i; };
        h.loop.state = "recv";
        await h.Loop_View.show_page(); await h.settle();
        await h.Loop_View.show_page(1); await h.settle();
        assert.equal(h.loop.state, "none", "left");
        await h.Loop_View.show_page(0); await h.settle();
        assert.equal(h.loop.state, "recv", "page 1 is " + h.loop.state + ", stored " + JSON.stringify(stored));
    });
});

/* Three pages with a loop each. hold(event): the requests of this event wait for
 * the function which is returned, or of one change, e.g. "none of loop1" */
async function with_three_pages(fn) {
    await with_loop_view({}, async h => {
        const loops = ["send", "none", "none"].map((state, i) => {
            const loop = i ? loop_of_page() : h.loop;
            loop.loop_id = "loop" + (i + 1);
            loop.permission = "send";
            loop.state = state;
            return loop;
        });
        const pages = loops.map((loop, i) => ({ active: 0 === i, values: [loop],
            find: id => id === loop.loop_id ? loop : undefined, has: id => id === loop.loop_id }));
        h.Loop_View.pages.splice(0, 9, ...pages);

        let stored = { roles: { r: { page: 0, loops: {
            0: { loop1: "send" }, 1: { loop2: "send" }, 2: { loop3: "recv" } } } } };
        const send = h.ws.send_event.bind(h.ws);
        const held = new Map();
        const asked = [];
        h.ws.send_event = async (name, parameter) => {
            const change = name === ov_Vocs.EVENT.SWITCH_LOOP_STATE &&
                parameter.state + " of " + parameter.loop;
            if (change)
                asked.push(parameter.loop + " " + parameter.state);
            for (const key of [name, change])
                if (held.has(key))
                    await new Promise(resolve => held.get(key).push(resolve));
            if (name === "db_get_user_data")
                return { data: JSON.parse(JSON.stringify(stored)) };
            if (name === "db_set_user_data") {
                stored = JSON.parse(JSON.stringify(parameter));
                return {};
            }
            return send(name, parameter);
        };
        const element = h.page.by_id("loops");
        element.page_index = 0;
        element.show_page = i => {
            pages.forEach((page, k) => { page.active = k === i; });
            element.page_index = i;
        };
        await h.Loop_View.show_page();
        await fn({
            show: h.Loop_View.show_page,
            settle: h.settle,
            loops, element, ws: h.ws, local: h.local, sent: h.sent, Loop_View: h.Loop_View,
            shown_page: () => element.page_index,
            click: (i, state) => element.dispatchEvent(new CustomEvent("state_change",
                { detail: { loop: loops[i], new_state: state } })),
            asked: () => asked,
            draw: async () => { element.pages = pages; await h.Loop_View.draw(); },
            loading: h.loading,
            // no answer any more, until back(): lose() tells it
            lose() {
                const answer = h.ws.send_event;
                const waiting = [];
                h.ws.send_event = () => new Promise((resolve, reject) => {
                    if (h.ws.authorized)
                        waiting.push(reject);
                    else
                        reject({ error: "not connected to server" });
                });
                this.back = () => { h.ws.authorized = true; h.ws.send_event = answer; };
                return () => {
                    h.ws.authorized = false;
                    waiting.forEach(reject => reject({ error: "server disconnected" }));
                };
            },
            shown: () => pages.findIndex(page => page.active),
            states: () => loops.map(loop => loop.state).join(),
            stored: () => stored.roles.r,
            hold(name) {
                held.set(name, []);
                return () => { const all = held.get(name); held.delete(name); all.forEach(f => f()); };
            }
        });
    });
}

test("ov_Loop_View: pages changed quickly: no loop of a page which is not shown stays joined", async () => {
    for (const [last, states] of [[2, "none,none,recv"], [0, "send,none,none"]])
        await with_three_pages(async h => {
            const answer = h.hold("db_get_user_data");
            const changes = [h.show(1), h.show(2), h.show(last)];
            await h.settle();
            answer();
            await Promise.all(changes);
            assert.equal(h.shown(), last);
            assert.equal(h.states(), states);
            assert.equal(h.stored().page, last);
        });
});

test("ov_Loop_View: a page left while its loops are joined: left, and its states are kept", async () => {
    await with_three_pages(async h => {
        const answer = h.hold(ov_Vocs.EVENT.SWITCH_LOOP_STATE);
        const first = h.show(1);
        await h.settle();
        assert.equal(h.shown(), 1, "shown, its loop does not answer yet");
        const second = h.show(2);
        await h.settle();
        answer();
        await Promise.all([first, second]);
        assert.equal(h.shown(), 2);
        assert.equal(h.states(), "none,none,recv");
        assert.equal(h.stored().loops[1].loop2, "send");
        await h.show(1);
        assert.equal(h.states(), "none,send,none");
    });
});

test("ov_Loop_View: a loop in talk is left, answered after the one of the new page: it stays left", async () => {
    await with_three_pages(async h => {
        const answer = h.hold("none of loop1");
        const change = h.show(1);
        await h.settle();
        assert.equal(h.states().split(",")[1], "send", "the new page is answered first");
        answer();
        await change;
        await h.settle();
        assert.equal(h.states(), "none,send,none");
        assert.equal(h.asked().filter(x => x.startsWith("loop1")).join(), "loop1 none", "not joined again");
        await h.show(0);
        assert.equal(h.states(), "send,none,none", "in talk again");
    });
});

test("ov_Loop_View: drawn again, only loops of the page shown are joined, stored ones are kept", async () => {
    await with_three_pages(async h => {
        await h.show(1);
        // the connection was lost while the page was changed: the DB has a loop
        // of page 1 as well, the client shows page 1, page 2 is stored
        h.loops[0].state = "send";
        h.loops[1].state = "send";
        h.loops[2].state = "recv";
        h.element.show_page(2);
        h.asked().length = 0;
        await h.draw();
        await h.show();
        assert.equal(h.shown(), 1);
        assert.equal(h.states(), "none,send,none");
        assert.ok(!h.asked().some(x => /loop[13]/.test(x)), h.asked().join());
        assert.equal(h.stored().loops[2].loop3, "recv", "of the page which was shown");
        assert.equal(h.stored().loops[0].loop1, "send");
    });
});

test("ov_Loop_View: the connection is lost while the page changes: done once it is back", async () => {
    for (const next of [undefined, 2, 1])
        await with_three_pages(async h => {
            const lose = h.lose();
            const changes = [h.show(1)];
            if (next !== undefined)
                changes.push(h.show(next)); // asked for without a connection
            await h.settle();
            h.loops[1].state = "recv"; // told: a step on the way to talk
            lose();
            await Promise.all(changes);
            // the DB: loop1 on its way out of talk, nothing else was done
            h.loops[0].state = "recv";
            h.loops[1].state = h.loops[2].state = "none";
            h.back();
            await h.draw();
            await h.show();
            assert.equal(h.shown(), next || 1);
            assert.equal(h.states(), next === 2 ? "none,none,recv" : "none,send,none");
            assert.equal(h.stored().page, next || 1, "stored");
            assert.equal(h.stored().loops[0].loop1, "send", "of the page which was left");
            await h.show(0);
            assert.equal(h.states(), "send,none,none", "in talk again");
            assert.equal(h.stored().loops[1].loop2, "send");
        });
});

test("ov_Loop_View: loaded again: the DB counts, not the loops stored when the page was left", async () => {
    await with_three_pages(async h => {
        // an admin moved a loop which is joined to page 2, or a change of the
        // page was interrupted: the user left loop1 since
        h.loops[0].state = "none";
        h.loops[1].state = "send";
        await h.draw();
        await h.show();
        assert.equal(h.shown(), 0);
        assert.equal(h.states(), "none,none,none", "loop1 is stored in talk, loop2 is not shown");
    });
});

test("ov_Loop_View: a loop which is clicked while its page is left is not joined", async () => {
    await with_three_pages(async h => {
        const answer = h.hold("db_get_user_data");
        const change = h.show(1);
        await h.settle();
        assert.equal(h.shown(), 0, "still shown");
        h.click(0, "send");
        await h.settle();
        answer();
        await change;
        await h.settle();
        assert.equal(h.states(), "none,send,none");
    });
});

test("ov_Loop_View: a loop is clicked, then a page, before the server answers", async () => {
    await with_three_pages(async h => { // left: not in talk on return
        const answer = h.hold("none of loop1");
        h.click(0, "none");
        const change = h.show(1);
        await h.settle();
        answer();
        await change;
        await h.settle();
        assert.equal(h.states(), "none,send,none");
        await h.show(0);
        assert.equal(h.states(), "none,none,none", "it was left by the user");
    });
    await with_three_pages(async h => { // joined: left again, and joined on return
        h.click(0, "none");
        await h.settle();
        const answer = h.hold("recv of loop1");
        h.click(0, "recv");
        const change = h.show(1);
        await h.settle();
        answer();
        await change;
        await h.settle();
        assert.equal(h.states(), "none,send,none", "not joined and hidden");
        await h.show(0);
        assert.equal(h.states(), "recv,none,none");
    });
});

test("ov_Loop_View: a page asked for while the connection closes is shown once it is back", async () => {
    await with_three_pages(async h => {
        const send = h.ws.send_event;
        h.ws.send_event = async () => { throw { error: "websocket is not open" }; }; // (nobody noticed)
        await h.show(1);
        h.ws.send_event = send;
        h.loops[0].state = "send"; // the DB
        h.loops[1].state = "none";
        await h.draw();
        await h.show();
        assert.equal(h.shown(), 1);
        assert.equal(h.states(), "none,send,none");
        assert.equal(h.stored().page, 1);
    });
});

// Two loops on the first page, one on the second one. The requests for one loop
// are answered one after the other, those of others in any order.
async function with_two_on_a_page(fn) {
    await with_three_pages(async h => {
        const [X, Y, Z] = h.loops;
        const page = loops => ({ active: false, values: loops, find: id => loops.find(loop => loop.loop_id === id),
            has: id => loops.some(loop => loop.loop_id === id) });
        const pages = [page([X, Y]), page([Z])];
        pages[0].active = true;
        X.state = Y.state = "recv";
        const send = h.ws.send_event;
        const pending = [];
        let hold = false;
        h.ws.send_event = async (name, parameter) => {
            if (!h.ws.authorized)
                throw { error: "not connected to server" };
            if (hold && name === ov_Vocs.EVENT.SWITCH_LOOP_STATE)
                await new Promise((resolve, reject) => pending.push(
                    { key: parameter.state + " of " + parameter.loop, resolve, reject }));
            return send(name, parameter);
        };
        h.element.page_index = 0;
        h.element.show_page = i => {
            pages.forEach((page, k) => { page.active = k === i; });
            h.element.page_index = i;
        };
        h.element.pages = pages;
        await h.Loop_View.draw();
        await h.Loop_View.show_page();
        hold = true;
        const take = key => {
            const i = pending.findIndex(request => request.key === key);
            assert.ok(i >= 0, "asked for: " + key + " in " + pending.map(request => request.key));
            return pending.splice(i, 1)[0];
        };
        await fn({ ...h, page,
            answer: async key => { take(key).resolve(); await h.settle(); },
            refuse: async key => { take(key).reject({ error: { code: 1 } }); await h.settle(); },
            lost: async key => { take(key).reject({ error: "no response of the server" }); await h.settle(); },
            answer_all: async () => { while (pending.length) { pending.shift().resolve(); await h.settle(); } },
            disconnect: async () => {
                h.ws.authorized = false;
                pending.splice(0).forEach(request => request.reject({ error: "server disconnected" }));
                await h.settle();
                h.ws.authorized = true;
            },
            draw_again: async states => { // what the DB has
                h.loops.forEach((loop, i) => { loop.state = states[i]; });
                hold = false;
                await h.Loop_View.draw();
                await h.Loop_View.show_page();
            } });
    });
}

test("ov_Loop_View: the loop which is clicked last to talk is in talk, whatever is answered first", async () => {
    await with_two_on_a_page(async h => {
        h.click(1, "send"); // a double click
        h.click(1, "send");
        h.click(0, "send");
        await h.settle();
        await h.answer("send of loop2");
        await h.answer("send of loop1");
        await h.answer_all();
        assert.equal(h.states(), "send,recv,none");
    });
    await with_two_on_a_page(async h => {
        h.click(1, "send");
        await h.settle();
        await h.answer("send of loop2");
        h.click(1, "recv");
        h.click(0, "send");
        await h.settle();
        await h.answer("send of loop1");
        await h.refuse("recv of loop2");
        await h.answer_all();
        assert.equal(h.states(), "send,recv,none", "asked once more");
    });
});

test("ov_Loop_View: talk clicked in two loops, the last one is answered first: it stays", async () => {
    await with_two_on_a_page(async h => {
        h.click(1, "send");
        h.click(0, "send");
        await h.settle();
        await h.answer("send of loop1");
        await h.answer("send of loop2");
        await h.answer_all();
        assert.equal(h.states(), "send,recv,none");
    });
});

test("ov_Loop_View: talk refused in another loop: the one in talk is so after a reconnect", async () => {
    await with_two_on_a_page(async h => {
        h.click(0, "send");
        await h.settle();
        await h.answer("send of loop1");
        h.click(1, "send");
        h.click(1, "send"); // (still unfinished)
        await h.settle();
        await h.refuse("send of loop2");
        await h.disconnect();
        await h.draw_again(["send", "recv", "none"]);
        assert.equal(h.states(), "send,recv,none");
    });
});

test("ov_Loop_View: a click without an answer is not forgotten with the answer of another one", async () => {
    await with_two_on_a_page(async h => {
        h.click(0, "none");
        await h.settle();
        await h.lost("none of loop1");
        h.click(1, "send");
        await h.settle();
        await h.answer("send of loop2");
        await h.disconnect();
        await h.draw_again(["recv", "send", "none"]);
        assert.equal(h.states(), "none,send,none");
    });
});

test("ov_Loop_View: talk is told after its answer was given up: one loop is in talk", async () => {
    await with_two_on_a_page(async h => {
        h.click(0, "send");
        await h.settle();
        await h.answer("send of loop1");
        h.click(1, "send");
        await h.settle();
        await h.lost("send of loop2");
        h.ws.dispatchEvent(new CustomEvent(ov_Vocs.EVENT.SWITCH_LOOP_STATE,
            { detail: { message: { loop: "loop2", state: "send", role: "r", user: "alice",
                participants: [{ client: "me", user: "alice", role: "r" }] },
            sender: { message_type: "user_broadcast", client: "me" } } }));
        await h.settle();
        await h.answer_all();
        assert.equal(h.states(), "recv,send,none");
    });
});

test("ov_Loop_View: drawn once more meanwhile: only the last one asks for the loops", async () => {
    await with_three_pages(async h => {
        const answer = h.hold("db_get_user_data");
        let drawn = 0;
        const pages = h.element.pages = h.Loop_View.pages.slice();
        h.element.draw = async () => { drawn++; };
        const count = h.asked().length;
        const all = [h.Loop_View.draw(), h.Loop_View.draw(), h.Loop_View.draw()];
        await h.settle();
        answer();
        await Promise.all(all);
        assert.equal(drawn, 1);
        assert.equal(h.asked().length - count, 1, "asked for: " + h.asked().slice(count));
        assert.equal(h.Loop_View.pages, pages);
    });
});

test("ov_Loop_View: settings which could not be loaded are not stored as empty ones", async () => {
    await with_three_pages(async h => {
        const send = h.ws.send_event;
        h.ws.send_event = async (name, parameter) => {
            if (name === "db_get_user_data")
                throw { error: "no response of the server" };
            return send(name, parameter);
        };
        await h.show(); // the pages after a reconnect
        h.ws.send_event = send;
        await h.show(1);
        assert.equal(JSON.stringify(h.stored().loops[2]), '{"loop3":"recv"}');
        assert.equal(h.states(), "none,send,none");
    });
});

test("ov_Loop_View: the page of the DB is not the one shown: its loops are kept", async () => {
    await with_three_pages(async h => {
        h.stored().page = 1; // changed by another client, this one shows page 1
        await h.draw();
        await h.show(2); // before the page of the DB was shown
        assert.equal(JSON.stringify(h.stored().loops[0]), '{"loop1":"send"}');
        assert.equal(h.stored().page, 2);
    });
});

test("ov_Loop_View: a loop on two pages: asked for and told once", async () => {
    await with_three_pages(async h => {
        const twin = loop_of_page();
        twin.loop_id = "loop1";
        twin.permission = "send";
        twin.state = "send";
        const second = h.Loop_View.pages[1];
        second.values.push(twin);
        second.find = id => second.values.find(loop => loop.loop_id === id);
        second.has = id => !!second.find(id);
        h.sent.length = 0;
        await h.Loop_View.talk(true);
        assert.equal(h.sent.join(), "true");
        const count = h.asked().length;
        await h.draw();
        assert.equal(h.asked().slice(count).join(), "loop1 send");
    });
});

// A change is told: by another client, by this one ("me"), or by the server (no client)
async function tell_state(h, loop, state, client, type = "user_broadcast") {
    h.ws.dispatchEvent(new CustomEvent(ov_Vocs.EVENT.SWITCH_LOOP_STATE,
        { detail: { message: { loop, state, role: "r", user: "alice",
            participants: "none" === state ? [] : [{ client: "me", user: "alice", role: "r" }] },
        sender: { message_type: type, client } } }));
    await h.settle();
}

test("ov_Loop_View: a loop on two pages, joined again by the server and left: on both", async () => {
    await with_three_pages(async h => {
        const twin = loop_of_page();
        twin.loop_id = "loop1";
        twin.permission = "send";
        twin.state = "send";
        const second = h.Loop_View.pages[1];
        second.values.push(twin);
        second.find = id => second.values.find(loop => loop.loop_id === id);
        second.has = id => !!second.find(id);
        await tell_state(h, "loop1", "none");
        await h.show(2);
        await tell_state(h, "loop1", "send");
        assert.equal(h.asked().slice(-1).join(), "loop1 none");
        assert.equal(h.loops[0].state + "," + twin.state, "none,none");
    });
});

test("ov_Loop_View: another client leaves the loop while the start of talking is told: followed", async () => {
    await with_two_on_a_page(async h => {
        h.local.mute = false;
        const send = h.ws.send_event;
        let go;
        h.ws.send_event = async (name, parameter) => {
            if (name === ov_Vocs.EVENT.TALKING && parameter.state && !go)
                await new Promise(resolve => { go = resolve; });
            return send(name, parameter);
        };
        h.click(0, "send");
        await h.settle();
        await tell_state(h, "loop1", "send", "me");
        await h.answer("send of loop1");
        assert.ok(go, "the start of talking waits");
        await tell_state(h, "loop1", "none", "other");
        go();
        await h.settle();
        await h.answer_all();
        assert.equal(h.states(), "none,recv,none");
    });
});

test("ov_Loop_View: connection lost again while drawn: the page changed then keeps its loops", async () => {
    await with_three_pages(async h => {
        const send = h.ws.send_event;
        h.ws.send_event = async (name, parameter) => {
            if (name === "db_get_user_data")
                h.ws.authorized = false;
            if (!h.ws.authorized)
                throw { error: "server disconnected" };
            return send(name, parameter);
        };
        await h.draw();
        await h.show(1);
        h.ws.authorized = true;
        h.ws.send_event = send;
        await h.draw();
        await h.show();
        await h.show(0);
        assert.equal(h.stored().loops[0]?.loop1, "send");
        assert.equal(h.states(), "send,none,none");
    });
});

test("ov_Loop_View: a former connection listens still: the present one stays in talk", async () => {
    await with_three_pages(async h => {
        await tell_state(h, "loop1", "recv", "me", "loop_broadcast");
        assert.equal(h.states(), "send,none,none");
        await tell_state(h, "loop1", "recv", "me"); // (what this one did)
        assert.equal(h.states(), "recv,none,none");
    });
});

test("ov_Loop_View: joined after its answer was given up: left if the page was, else talking is told", async () => {
    for (const page of [1, 0])
        await with_two_on_a_page(async h => {
            h.click(0, "none");
            await h.settle();
            await h.answer("none of loop1");
            h.click(0, "send");
            await h.settle();
            await h.lost("send of loop1");
            if (page) {
                const change = h.show(page);
                await h.settle();
                await h.answer_all();
                await change;
            }
            h.local.mute = false;
            h.sent.length = 0;
            await tell_state(h, "loop1", "send", "me");
            await h.answer_all();
            assert.equal(h.loops[0].state, page ? "none" : "send");
            assert.equal(h.sent.includes(true), !page);
        });
});

test("ov_Loop_View: talk clicked in two loops, the later one ends first: the former one is not in talk", async () => {
    await with_two_on_a_page(async h => {
        h.click(0, "send");
        h.click(1, "send");
        await h.settle();
        await h.answer("send of loop2");
        h.click(1, "recv");
        await h.settle();
        await h.answer("recv of loop2");
        await h.answer("send of loop1");
        await h.answer_all();
        assert.equal(h.states(), "recv,recv,none");
    });
    await with_two_on_a_page(async h => { // refused: the former one stays the last
        h.click(0, "send");
        h.click(1, "send");
        await h.settle();
        await h.refuse("send of loop2");
        await h.answer("send of loop1");
        await h.answer_all();
        assert.equal(h.states(), "send,recv,none");
    });
});

test("ov_Loop_View: settings not told while connected: the page shown before, and its loops", async () => {
    await with_three_pages(async h => {
        await h.show(2);
        const send = h.ws.send_event;
        let failed = 0;
        h.ws.send_event = async (name, parameter) => {
            if (name === "db_get_user_data" && !failed++)
                throw { error: { code: 1000 } };
            return send(name, parameter);
        };
        h.loops.forEach((loop, i) => { loop.state = ["none", "none", "recv"][i]; }); // (the DB)
        await h.draw();
        await h.show();
        assert.equal(h.shown(), 2);
        assert.equal(h.states(), "none,none,recv");
    });
});

test("ov_Loop_View: another client of the user does what this one did seconds ago: followed", async () => {
    const now = Date.now;
    try {
        await with_two_on_a_page(async h => {
            let time = now();
            Date.now = () => time;
            const change = async (i, state) => {
                h.click(i, state);
                await h.settle();
                await tell_state(h, "loop" + (i + 1), state, "me");
                await h.answer_all();
            };
            await change(0, "send");
            await change(0, "recv");
            time += 500;
            await tell_state(h, "loop1", "send", "other"); // (follows late)
            await h.answer_all();
            assert.equal(h.states(), "recv,recv,none");
            await change(1, "send");
            await change(1, "recv");
            time += 6000;
            await tell_state(h, "loop2", "send", "other"); // (of its own)
            await h.answer_all();
            assert.equal(h.states(), "recv,send,none");
        });
    } finally {
        Date.now = now;
    }
});

test("ov_Loop_View: another client of the user stores the loops of a page: shown here as well", async () => {
    await with_three_pages(async h => {
        const data = JSON.parse(JSON.stringify({ roles: { r: h.stored() } }));
        data.roles.r.loops[1] = { loop2: "recv" };
        const tell = client => h.ws.dispatchEvent(new CustomEvent("db_set_user_data",
            { detail: { message: { data }, sender: { message_type: "user_broadcast", client } } }));
        tell("me"); // (told already)
        tell("other");
        await h.show(1);
        assert.equal(h.states(), "none,recv,none");
    });
});

test("ov_Loop_View: followed without an answer, told later: one loop is in talk", async () => {
    await with_two_on_a_page(async h => {
        h.click(0, "send");
        await h.settle();
        await h.answer("send of loop1");
        await tell_state(h, "loop2", "send", "other");
        await h.lost("send of loop2");
        await tell_state(h, "loop2", "send", "me");
        await h.answer_all();
        assert.equal(h.states(), "recv,send,none");
        // told to be left later as well: talk elsewhere asks nothing of it
        await tell_state(h, "loop2", "none", "me");
        const count = h.asked().length;
        h.click(0, "send");
        await h.settle();
        await h.answer_all();
        assert.equal(h.asked().slice(count).join(), "loop1 send");
        assert.equal(h.states(), "send,none,none");
    });
});

test("ov_Loop_View: the loop in talk before is not lowered at first: once more", async () => {
    await with_two_on_a_page(async h => {
        h.click(0, "send");
        await h.settle();
        await h.answer("send of loop1");
        h.click(1, "send");
        await h.settle();
        await h.answer("send of loop2");
        await h.refuse("recv of loop1");
        await h.answer_all();
        assert.equal(h.states(), "recv,send,none");
    });
});

test("ov_Loop_View: loops another client of the user stored for another page are kept", async () => {
    await with_three_pages(async h => {
        h.stored().loops[2] = { loop3: "send", other: "recv" };
        await h.show(1);
        assert.equal(JSON.stringify(h.stored().loops),
            '{"0":{"loop1":"send"},"1":{"loop2":"send"},"2":{"loop3":"send","other":"recv"}}');
        await h.show(2);
        assert.equal(h.states(), "none,none,send", "as stored");
    });
});

test("ov_Loop_View: the loops are not told: connected again, no empty page", async () => {
    await with_three_pages(async h => {
        const send = h.ws.send_event;
        let closed = 0;
        h.ws.disconnect = () => { closed++; h.ws.authorized = false; };
        h.ws.send_event = async (name, parameter) => {
            if (name === ov_Websocket.EVENT.ROLE_LOOPS)
                throw { error: { code: 1000 } };
            return send(name, parameter);
        };
        const pages = h.Loop_View.pages;
        await h.draw();
        assert.equal(closed, 1);
        assert.equal(h.Loop_View.pages, pages);
    });
});

test("Loop pages: drawn once more meanwhile: each loop is there once", async () => {
    const { default: Pages } = await import_app("components/loops/pages/loop_pages.js");
    const former = globalThis.document.createElement;
    globalThis.document.createElement = () => {
        const loop = new ov_Loop();
        loop.shadowRoot.isConnected = false;
        loop.setAttribute = (name, value) => loop.attributeChangedCallback(name, undefined, value);
        loop.addEventListener = () => {};
        loop.style = {};
        return loop;
    };
    try {
        const view = new Pages();
        const shown = [];
        view.setAttribute = (name, value) => view.attributeChangedCallback(name, undefined, value);
        view.removeAttribute = () => {};
        view.style = { setProperty() {} };
        view.shadowRoot.getElementById = () => ({ replaceChildren() { shown.length = 0; },
            appendChild(loop) { shown.push(loop); } });
        await view.connectedCallback();
        view.show_page = () => {};
        const data = { a: { name: "a" }, b: { name: "b" }, c: { name: "c" } };
        await Promise.all([view.draw(data, {}), view.draw(data, {})]);
        assert.equal(shown.map(loop => loop.loop_id).join(), "a,b,c");
        assert.ok(shown.every(loop => view.pages[0].values.includes(loop)), "the ones of the pages");
    } finally {
        globalThis.document.createElement = former;
    }
});

test("ov_Loop_View: talk of the page which is left is answered after that of the new one", async () => {
    await with_two_on_a_page(async h => {
        h.stored().loops[1] = { loop3: "send" }; // left in talk there
        await h.show();
        h.click(0, "send");
        const change = h.show(1);
        await h.settle();
        await h.answer("send of loop3");
        await h.answer("send of loop1");
        await h.answer_all();
        await change;
        assert.equal(h.states(), "none,none,send");
    });
});

test("ov_Loop_View: a loop which the server refuses to leave is left with the next try", async () => {
    await with_two_on_a_page(async h => {
        const change = h.show(1);
        await h.settle();
        await h.refuse("none of loop1");
        await h.answer_all();
        await change;
        assert.equal(h.states().split(",").slice(0, 2).join(), "none,none");
    });
});

test("ov_Loop_View: the connection is lost before a click is answered", async () => {
    await with_two_on_a_page(async h => {
        h.click(0, "none");
        await h.settle();
        await h.disconnect();
        await h.draw_again(["recv", "recv", "none"]);
        assert.equal(h.states(), "none,recv,none", "left, though the DB has it");
        await h.draw_again(["recv", "recv", "none"]);
        assert.equal(h.states(), "recv,recv,none", "known once only: another client may have joined it");
    });
    await with_two_on_a_page(async h => { // to another page and back
        h.click(0, "none");
        await h.settle();
        h.show(1);
        await h.settle();
        h.show(0);
        await h.settle();
        await h.disconnect();
        await h.draw_again(["recv", "recv", "none"]);
        assert.equal(h.shown_page(), 0);
        assert.equal(h.states(), "none,recv,none");
    });
});

test("ov_Loop_View: clicks and other clients while the loops are drawn again", async () => {
    await with_three_pages(async h => {
        const answer = h.hold("db_get_user_data");
        const drawn = h.draw();
        await h.settle();
        h.click(0, "none");
        await h.settle();
        answer();
        await drawn;
        assert.equal(h.states(), "send,none,none", "shown as it is");
        h.click(0, "none");
        await h.settle();
        assert.equal(h.states(), "none,none,none");
    });
});

test("ov_Loop_View: a page asked for while the loops are drawn again is shown", async () => {
    await with_three_pages(async h => {
        const answer = h.hold("db_get_user_data");
        const all = [h.show(1), h.show(2), h.show()];
        await h.settle();
        answer();
        await Promise.all(all);
        assert.equal(h.shown(), 2);
        assert.equal(h.stored().page, 2);
    });
});

test("ov_Loop_View: talk without an answer, the state is told to all: who holds PTT is heard", async () => {
    await with_two_on_a_page(async h => {
        h.local.mute = false;
        h.sent.length = 0;
        h.click(0, "send");
        await h.settle();
        h.ws.dispatchEvent(new CustomEvent(ov_Vocs.EVENT.SWITCH_LOOP_STATE, { detail: {
            message: { loop: "loop1", state: "send", role: "r", user: "alice", client: "me",
                participants: [{ client: "me", user: "alice", role: "r" }] },
            sender: { client: "me", message_type: "user_broadcast" } } }));
        await h.lost("send of loop1");
        assert.equal(h.states(), "send,recv,none");
        assert.equal(h.sent.join(), "true", "the server is told");
    });
});

test("ov_Loop_View: another client of the user joins a loop of a page which is not shown", async () => {
    await with_three_pages(async h => {
        const told = (loop, state) => h.ws.dispatchEvent(new CustomEvent(ov_Vocs.EVENT.SWITCH_LOOP_STATE,
            { detail: { message: { loop: loop, state: state, role: "r", user: "alice", client: "other",
                participants: [{ client: "other", user: "alice", role: "r" }] },
            sender: { client: "other", message_type: "user_broadcast" } } }));
        told("loop2", "send");
        await h.settle();
        assert.equal(h.states(), "send,none,none", "not joined here");
        told("loop1", "recv");
        await h.settle();
        assert.equal(h.states(), "recv,none,none", "the one which is shown is followed");
    });
});

test("ov_Loop_View: two clients of one user do not follow what the other one only followed", async () => {
    await with_two_on_a_page(async h => {
        const told = async (client, state) => {
            h.ws.dispatchEvent(new CustomEvent(ov_Vocs.EVENT.SWITCH_LOOP_STATE,
                { detail: { message: { loop: "loop1", state: state, role: "r", user: "alice", client: client,
                    participants: [{ client: client, user: "alice", role: "r" }] },
                sender: { client: client, message_type: "user_broadcast" } } }));
            await h.settle();
        };
        // clicked here: left, then to talk. The other client is slow
        h.click(0, "none");
        await h.settle();
        await told("me", "none");
        await h.answer("none of loop1");
        h.click(0, "send");
        await h.settle();
        await told("other", "none"); // before our second one is told
        await told("me", "send");
        await h.answer("send of loop1");
        const asked = h.asked().length;
        await told("other", "send");
        assert.equal(h.states(), "send,recv,none");
        assert.equal(h.asked().length, asked, "nothing asked for");

        // the first one of both is told late, with nothing asked for here
        h.click(0, "recv");
        await h.settle();
        await told("me", "recv");
        await h.answer("recv of loop1");
        h.click(0, "send");
        await h.settle();
        await told("me", "send");
        await h.answer("send of loop1");
        const before = h.asked().length;
        await told("other", "recv");
        await told("other", "send");
        assert.equal(h.asked().length, before, "nothing asked for");
        assert.equal(h.states(), "send,recv,none");

        // and what the other one does on its own is followed
        await told("other", "recv");
        await h.answer("recv of loop1");
        assert.equal(h.states(), "recv,recv,none");
    });
});

test("ov_Loop_View: the server joins a loop again, and the user does something else meanwhile", async () => {
    const told = async (h, state) => { // (nobody asked for it: no client)
        h.ws.dispatchEvent(new CustomEvent(ov_Vocs.EVENT.SWITCH_LOOP_STATE,
            { detail: { message: { loop: "loop1", state: state, role: "r", user: "alice",
                participants: "none" === state ? [] : [{ client: "me", user: "alice", role: "r" }] },
            sender: { message_type: "user_broadcast" } } }));
        await h.settle();
    };
    await with_two_on_a_page(async h => { // talks in another one
        h.click(0, "send");
        await h.settle();
        await h.answer("send of loop1");
        await told(h, "none");
        h.click(1, "send");
        await h.settle();
        await h.answer("send of loop2");
        await told(h, "send");
        await h.answer_all();
        assert.equal(h.states(), "recv,send,none");
    });
    await with_two_on_a_page(async h => { // changes the page
        await told(h, "none");
        const change = h.show(1);
        await h.settle();
        await h.answer_all();
        await change;
        await told(h, "recv");
        await h.answer_all();
        assert.equal(h.states(), "none,none,none", "not joined and hidden");
    });
});

test("ov_Loop_View: a page asked for without a connection is shown and stored once it is back", async () => {
    await with_three_pages(async h => {
        await h.show(2);
        h.element.show_page(0); // drawn, and the connection lost before page 3 was shown
        const send = h.ws.send_event;
        h.ws.send_event = async () => { throw { error: "not connected to server" }; };
        h.ws.authorized = false;
        await h.show(0);
        h.ws.send_event = send;
        h.ws.authorized = true;
        await h.draw();
        await h.show();
        assert.equal(h.shown(), 0);
        assert.equal(h.stored().page, 0);
    });
});

test("ov_Loop_View: the right to talk was taken while the page was away: listens", async () => {
    await with_three_pages(async h => {
        const send = h.ws.send_event;
        h.ws.send_event = async (name, parameter) => {
            if (name === ov_Vocs.EVENT.SWITCH_LOOP_STATE && parameter.loop === "loop2" && parameter.state === "send")
                throw { error: { code: 1 } };
            return send(name, parameter);
        };
        await h.show(1);
        assert.equal(h.states(), "none,recv,none");
    });
});

test("ov_Loop_View: a loop the user left is not joined again by a reconnect", async () => {
    await with_three_pages(async h => {
        await h.show(1);
        await h.show(0); // (its loops are stored, in talk)
        h.element.dispatchEvent(new CustomEvent("state_change",
            { detail: { loop: h.loops[0], new_state: "none" } }));
        await h.settle();
        assert.equal(h.states(), "none,none,none");
        await h.draw();
        await h.show();
        assert.equal(h.states(), "none,none,none");
    });
});

test("ov_Loop_View: a volume which is refused is not shown", async () => {
    await with_loop_view({}, async h => {
        h.page.by_id("loops").draw = async () => {};
        const send = h.ws.send_event.bind(h.ws);
        let refuse = false;
        h.ws.send_event = async (name, parameter) => {
            if (name === "db_get_user_data")
                return {};
            if (name !== ov_Vocs.EVENT.SWITCH_LOOP_VOLUME)
                return send(name, parameter);
            if (refuse)
                throw { error: { code: 1 } };
            return { loop: parameter.loop, volume: parameter.volume };
        };
        h.Loop_View.role_loops.loop1 = { volume: 50 };
        const set = async value => {
            h.loop.volume = value; // (as the slider does)
            h.page.by_id("loops").dispatchEvent(new CustomEvent("volume_change",
                { detail: { loop: h.loop, value: value } }));
            await h.settle();
        };
        await set("70");
        assert.equal(h.loop.volume, 70);
        refuse = true;
        await set("20");
        assert.equal(h.loop.volume, 70, "the one of the server");
        assert.equal(h.loading.shown(), undefined);
    });
});

test("ov_Loop_View: the change of a page is shown until its last loop answered", async () => {
    await with_three_pages(async h => {
        const answer = h.hold("none of loop1");
        const change = h.show(1);
        await h.settle();
        assert.ok(h.loading.shown(), "one answered, one did not");
        answer();
        await change;
        assert.equal(h.loading.shown(), undefined);
    });
});

test("ov_Nav: the end of a highlight is shown only if there was one", async () => {
    const ov_Nav = (await import_app("components/nav/nav.js")).default;
    const classes = new Set();
    const element = { offsetWidth: 0, classList: { contains: c => classes.has(c),
        toggle: (c, on) => { on ? classes.add(c) : classes.delete(c); } } };
    const highlight = value => ov_Nav.prototype.highlight.call({ querySelector: () => element }, "page_1", value);
    highlight(false);
    assert.equal([...classes].join(), "");
    highlight(true);
    assert.equal([...classes].join(), "highlight");
    highlight(false);
    assert.equal([...classes].join(), "highlight_end");
});

test("ptt_bar: held with the mouse, the loading screen covers the button: still pressed", async () => {
    await with_loop_view({}, async h => {
        const button = h.page.by_id("push_to_talk_button");
        const mouse = (target, type, related) => target.dispatchEvent(Object.assign(
            new CustomEvent(type), { button: 0, buttons: "mouseup" === type ? 0 : 1,
                relatedTarget: related, preventDefault() {} }));
        const press = async () => {
            const ids = new Set(active_timeouts.keys());
            mouse(button, "mousedown");
            await h.settle();
            await run_new_timeouts(ids);
            await h.settle();
            assert.equal(h.local.mute, false, "pressed");
        };
        await press();
        h.View.indicate_interruption(true);
        mouse(button, "mouseout", h.page.by_id("loading_screen"));
        h.View.indicate_interruption(false);
        await h.settle();
        assert.equal(h.local.mute, false, "still held");
        assert.equal(h.active(), true);
        mouse(globalThis.document, "mouseup");
        await h.settle();
        assert.equal(h.local.mute, true, "released");
        const icon = {};
        button.contains = element => element === button || element === icon;
        await press();
        mouse(button, "mouseout", icon);
        await h.settle();
        assert.equal(h.local.mute, false, "moved to its icon");
        mouse(button, "mouseup");
        await h.settle();
        for (const other of [h.page.by_id("loops"), null]) {
            await press();
            mouse(button, "mouseout", other);
            await h.settle();
            assert.equal(h.local.mute, true, "the mouse left the button");
        }
    });
});

test("index.js: page loaded while the server is down, the session is used once it is back", async () => {
    const el_ = id => { const e = new PageElement(id); e.then = undefined; return e; };
    active_timeouts.clear();
    const page = page_dom();
    const former = { WS: globalThis.WebSocket, fetch: globalThis.fetch, DP: globalThis.DOMParser, ss: globalThis.window.sessionStorage };
    const store = new Map();
    globalThis.window.sessionStorage = { getItem: k => store.get(k) ?? null, setItem: (k, v) => store.set(k, v), removeItem: k => store.delete(k) };
    const fetched = [];
    let broken = 1; // the view is not received at first
    globalThis.fetch = async url => { fetched.push(url); for (let i = 0; i < 100; i++) await Promise.resolve();
        if (url.endsWith("vocs.html") && broken-- > 0) throw new TypeError("Failed to fetch");
        return { ok: true, text: async () => "" }; };
    globalThis.DOMParser = class { parseFromString() { return { querySelector: () => el_("view") }; } };
    globalThis.document.createElement = () => el_("x");
    // (the locks of node answer with a task of their own)
    if (globalThis.navigator) Object.defineProperty(globalThis.navigator, "locks", { value: undefined, configurable: true });
    let up = false, role = null; const log = [];
    const tick = async () => { for (let i = 0; i < 300; i++) await Promise.resolve(); };
    globalThis.WebSocket = class {
        static OPEN = 1;
        constructor() {
            this.readyState = 0; const ok = up;
            (async () => { for (let i = 0; i < 5; i++) await Promise.resolve();
                if (ok) { this.readyState = 1; this.onopen(); }
                else { this.readyState = 3; this.onerror(); for (let i = 0; i < 30; i++) await Promise.resolve(); this.onclose({ code: 1006 }); } })();
        }
        close() { this.readyState = 3; this.onclose && this.onclose({ code: 1000 }); }
        send(d) {
            const e = JSON.parse(d); let response = {}, error;
            if (e.event === "log") return;
            log.push(e.event);
            if (e.event === "login") response = { session: "s2" };
            if (e.event === "db_get_user_roles") response = { roles: { r: { name: "R" } } };
            if (e.event === "authorize") { if (role) error = { code: 5010, description: "not implemented" }; else { role = e.parameter.role; response = { id: role }; } }
            Promise.resolve().then(() => this.onmessage({ data: JSON.stringify({ event: e.event, uuid: e.uuid, client: e.client, type: "unicast", response, error }) }));
        }
    };
    try {
        const container = page.by_id("view_container");
        container.children = [];
        container.replaceChildren = (...c) => { container.children = c; };
        container.appendChild = c => { container.children.push(c); };
        store.set("vocs_wss://" + (globalThis.window.location?.host || "localhost") + "/api", JSON.stringify({ user: "alice", session: "s1", client: "me", role: "r", expiration: Date.now() + 1e6 }));
        for (const m of ["log","info","warn","error","debug","trace"]) console[m] ??= () => {};
        globalThis.TextEncoder ??= class { encode(s) { return new Uint8Array(String(s).length); } encodeInto(s, b) { const n = Math.min(String(s).length, b.length); return { read: n, written: n }; } };
        globalThis.TextDecoder ??= class { decode() { return ""; } };
        globalThis.crypto ??= { getRandomValues: a => a.fill(7) };
        await import_app("app/vocs/index.js");
        await tick(); await tick();
        assert.equal(role, null);
        up = true;
        for (const [id, t] of [...active_timeouts]) if (t.ms === 5000) { active_timeouts.delete(id); t.fn(); }
        await tick();
        assert.equal(role, "r", "role authorized: " + log.join());
        assert.equal(log.filter(event => event === "authorize").length, 1);
        const views = () => fetched.filter(url => url === "/app/vocs/views/loops/vocs.html").length;
        assert.equal(views(), 1);
        assert.equal(container.children.length, 0, "no part of a view");
        role = null;
        for (let n = 0; n < 3 && views() < 2; n++) {
            for (const [id, t] of [...active_timeouts]) if (t.ms === 5000) { active_timeouts.delete(id); t.fn(); }
            await tick(); await tick();
        }
        assert.equal(views(), 2, "once more");
        assert.equal(container.children.length, 2, "the voice client is shown");
    } finally {
        ov_Connection.on_disconnect(undefined);
        globalThis.WebSocket = former.WS; globalThis.fetch = former.fetch; globalThis.DOMParser = former.DP; globalThis.window.sessionStorage = former.ss;
        page.restore();
    }
});

test("Loop pages: loops without a position get a free cell", async () => {
    const { default: Pages } = await import_app("components/loops/pages/loop_pages.js");
    const { default: Loop_List } = await import_app("components/loops/pages/loop_list.js");
    const former = globalThis.document.createElement;
    globalThis.document.createElement = () => {
        const loop = new ov_Loop();
        loop.shadowRoot.isConnected = false;
        loop.setAttribute = (name, value) => loop.attributeChangedCallback(name, undefined, value);
        loop.style = {};
        return loop;
    };
    try {
        const data = { placed: { name: "z", layout_position: [{ page: 1, row: 2, column: 3 }] },
            fresh: { name: "b" }, former: { name: "a", layout_position: 3 },
            none: { name: "c", layout_position: [] } };
        const list = Loop_List.parse(data);
        list[0].sort();
        assert.equal(list[0].values.map(l => l.loop_id).join(), "placed,former,fresh,none");

        for (let i = 0; i < 40; i++) data["n" + i] = { name: "n" + i };
        const pages = Loop_List.parse(data);
        const view = Object.defineProperty(new Pages(), "pages", { value: pages });
        view.setAttribute = (name, value) => view.attributeChangedCallback(name, undefined, value);
        view.style = { setProperty() {} };
        const { rows, columns } = view.set_layout({});
        assert.ok(rows * columns >= 44, "a cell for each");
        const cell = id => pages[0].find(id).style.gridColumn + "/" + pages[0].find(id).style.gridRow;
        assert.equal(cell("placed"), "3/2");
        assert.equal(cell("fresh"), "/");
        assert.equal(cell("former"), "/");
    } finally {
        globalThis.document.createElement = former;
    }
});

test("view: an interrupted media connection is shown at once, not after the grace time", async () => {
    const former = globalThis.RTCPeerConnection;
    let last;
    globalThis.RTCPeerConnection = class {
        constructor() { last = this; this.iceConnectionState = "connected"; }
        addEventListener() {}
        getSenders() { return []; }
        close() {}
    };
    let rtc;
    try {
        await with_loop_view({}, async h => {
            ov_WebRTC_Client.on_interruption(h.View.indicate_interruption);
            let closed = 0;
            rtc = ov_WebRTC_Client.setup_connection(Object.assign(new EventTarget(),
                { connected: true, server_name: "s", disconnect() { closed++; } }));
            const ice = async state => {
                last.iceConnectionState = state;
                last.oniceconnectionstatechange();
                await h.settle();
            };
            await h.key("keydown");
            assert.equal(h.active(), true);
            const ids = new Set(active_timeouts.keys());

            await ice("disconnected");
            assert.equal(h.active(), false);
            assert.match(h.loading.shown(), /nobody hears you/);
            assert.equal(h.sent.pop(), false, "told to the others");
            assert.equal(closed, 0, "it may come back");

            // back, the key is held still
            await ice("connected");
            assert.equal(h.active(), true);
            assert.equal(h.loading.shown(), undefined);
            assert.equal(h.sent.pop(), true);

            // released meanwhile
            await ice("disconnected");
            await h.key("keyup");
            await ice("completed");
            assert.equal(h.active(), false);
            assert.equal(h.sent.pop(), false);

            // the server is gone: its notice stays, whatever ICE tells
            h.View.indicate_loading(true, "lost");
            await ice("disconnected");
            await ice("connected");
            assert.equal(h.loading.shown(), "lost");
            h.View.indicate_loading(false);

            // it does not come back
            await ice("disconnected");
            for (const [id, t] of [...active_timeouts])
                if (!ids.has(id)) { active_timeouts.delete(id); t.fn(); }
            assert.equal(closed, 1);
            assert.match(h.loading.shown(), /nobody hears you/, "until the server is told as lost");
        });
    } finally {
        ov_WebRTC_Client.on_interruption(undefined);
        if (rtc) rtc.disconnect();
        globalThis.RTCPeerConnection = former;
    }
});

test("ov_Websocket: a server which does not answer the close is given up", async () => {
    const former = globalThis.WebSocket;
    const sockets = [];
    globalThis.WebSocket = class {
        static OPEN = 1;
        constructor() { this.readyState = 0; sockets.push(this); }
        send() {}
        close() { this.readyState = 2; } // (CLOSING, up to a minute)
    };
    try {
        const ws = new ov_Websocket("srv", "wss://localhost/api");
        let told = 0;
        ws.addEventListener("disconnected", () => told++);
        const give_up = ids => {
            const added = [...active_timeouts].filter(([id]) => !ids.has(id));
            assert.equal(added.length, 1);
            assert.ok(added[0][1].ms <= 2000, "soon");
            active_timeouts.delete(added[0][0]);
            added[0][1].fn();
        };

        let connected = ws.connect();
        sockets[0].readyState = 1;
        await sockets[0].onopen();
        await connected;
        let ids = new Set(active_timeouts.keys());
        ws.disconnect();
        ws.disconnect(); // (one timer)
        give_up(ids);
        assert.equal(told, 1);
        assert.equal(ws.disconnected, true);

        // the late end of the former one is not the one of the next one
        connected = ws.connect();
        sockets[1].readyState = 1;
        await sockets[1].onopen();
        await connected;
        sockets[0].onclose({ code: 1006 });
        assert.equal(told, 1);
        assert.equal(ws.connected, true);

        // answered: told once, no timer is left
        ids = new Set(active_timeouts.keys());
        ws.disconnect();
        sockets[1].onclose({ code: 1000 });
        assert.equal(told, 2);
        assert.equal([...active_timeouts.keys()].filter(id => !ids.has(id)).length, 0);

        // who is told that it is given up connects again at once
        connected = ws.connect();
        sockets[2].readyState = 1;
        await sockets[2].onopen();
        await connected;
        let next;
        const again = () => { next = ws.connect(); };
        ws.addEventListener("disconnected", again);
        ids = new Set(active_timeouts.keys());
        ws.disconnect();
        give_up(ids);
        ws.removeEventListener("disconnected", again);
        sockets[3].readyState = 1;
        await sockets[3].onopen();
        assert.equal(await next, true);
        ws.disconnect();
        sockets[3].onclose({ code: 1000 });
        told = 2;

        // while it connects: whoever waits is told
        connected = ws.connect();
        ids = new Set(active_timeouts.keys());
        ws.disconnect();
        give_up(ids);
        let failed = false;
        try { await connected; } catch (e) { failed = true; }
        assert.equal(failed, true);
        assert.equal(told, 3);
    } finally {
        globalThis.WebSocket = former;
    }
});

// microphones which can be plugged in and out: { devices, opened, during }
function microphones(...ids) {
    const make_track = (id, group) => ({
        kind: "audio", enabled: true, readyState: "live", label: id, muted: false,
        stop() { this.readyState = "ended"; },
        getSettings() { return this.readyState === "ended" ? {} : { deviceId: id, groupId: group }; }
    });
    const make_stream = track => ({
        getTracks: () => [track], getAudioTracks: () => [track],
        clone: () => make_stream(Object.assign(make_track(track.label), { enabled: track.enabled }))
    });
    const media = Object.assign(new FakeEventTarget(), {
        input: (deviceId, groupId = "of " + deviceId) => ({ kind: "audioinput", deviceId, groupId, label: deviceId }),
        opened: [],
        enumerateDevices: async () => media.devices,
        getUserMedia: async constraints => {
            const wanted = constraints.audio.deviceId;
            const id = wanted ? (wanted.exact || wanted) : "default";
            media.opened.push(id);
            if (media.during) await media.during(id);
            const device = media.devices.find(d => d.deviceId === id);
            if (!device && id !== "default") throw new Error("NotFoundError");
            return make_stream(make_track(id, device && device.groupId));
        }
    });
    media.devices = ids.map(id => media.input(id));
    return media;
}

test("view: a microphone is chosen while the devices change: it stays the chosen one", async () => {
    for (const secure of [false, true]) {
        const media = microphones("A", "B");
        ov_Audio_Devices.set_input_device("A");
        const former = globalThis.RTCPeerConnection;
        let change; // while the track sent is replaced
        globalThis.RTCPeerConnection = class {
            constructor() {
                this.sender = { track: { kind: "audio" }, replaceTrack: async track => {
                    this.sender.track = track;
                    if (change) await change();
                } };
            }
            addEventListener() {}
            getSenders() { return [this.sender]; }
            close() {}
        };
        let rtc;
        try {
            await with_loop_view({ navigator: { mediaDevices: media }, config: { SECURE_VOICE_PTT: secure } }, async h => {
                const track = () => h.local.stream.getAudioTracks()[0];
                const settle = async () => { for (let i = 0; i < 10; i++) await h.settle(); };
                const choose = async id => {
                    h.page.by_id("menu_slider").querySelector("#microphone_list").dispatchEvent(
                        change_of({ name: "microphone", value: id }));
                    await settle();
                };
                media.dispatchEvent(new CustomEvent("devicechange"));
                await settle();
                rtc = ov_WebRTC_Client.setup_connection(
                    Object.assign(new EventTarget(), { server_name: "s", disconnect() {} }));
                assert.equal(track().label, "A");
                media.opened.length = 0;
                change = async () => {
                    change = undefined;
                    media.dispatchEvent(new CustomEvent("devicechange"));
                    await h.settle();
                };
                await choose("B");
                assert.equal(change, undefined);
                assert.equal(track().label, "B", "secure " + secure);
                assert.equal(track().readyState, "live");
                assert.equal(media.opened.join(), "B");
                assert.equal(ov_Audio_Devices.input_device(), "B");
                assert.equal(h.page.by_id("microphone_warning").textContent, "");

                // not there: the former one stays
                await choose("C");
                assert.equal(track().label, "B");
                assert.equal(ov_Audio_Devices.input_device(), "B");
            });
        } finally {
            if (rtc) rtc.disconnect();
            globalThis.RTCPeerConnection = former;
            ov_Audio_Devices.set_input_device("");
        }
    }
});

test("view: a microphone muted by the browser or the system is told, nobody hears it", async () => {
    for (const secure of [false, true])
        await with_loop_view({ navigator: { mediaDevices: microphones("A") }, config: { SECURE_VOICE_PTT: secure } }, async h => {
            await ov_WebRTC_Client.set_input_device("A");
            await h.settle();
            const track = h.local.stream.getAudioTracks()[0];
            const warning = () => h.page.by_id("microphone_warning").textContent;
            const mute = async value => {
                track.muted = value;
                (value ? track.onmute : track.onunmute)();
                await h.settle();
            };
            if (secure) await analyse(true);
            else await h.key("keydown");
            assert.equal(h.active(), true);

            await mute(true);
            assert.equal(h.active(), false);
            assert.equal(h.sent.pop(), false);
            // (the hardware mutes: this is no fault)
            assert.equal(warning().includes("muted by the browser or the system"), !secure);

            await mute(false);
            assert.equal(warning(), "");
            assert.equal(h.active(), true);
            assert.equal(h.sent.pop(), true);
            if (secure) await analyse(false);
            else await h.key("keyup");
        });
});

test("view: secure voice, none chosen: the microphone of the alias \"default\" is taken again", async () => {
    const media = microphones("built_in", "headset");
    const alias = media.input("default", "of headset");
    media.devices.unshift(alias);
    await with_loop_view({ navigator: { mediaDevices: media }, config: { SECURE_VOICE_PTT: true } }, async h => {
        const track = () => h.local.stream.getAudioTracks()[0];
        const warning = () => h.page.by_id("microphone_warning").textContent;
        const change = async devices => {
            media.devices = devices;
            media.dispatchEvent(new CustomEvent("devicechange"));
            await h.settle();
        };
        await ov_WebRTC_Client.set_input_device("");
        const [, built_in, headset] = media.devices;

        track().readyState = "ended";
        media.opened.length = 0;
        media.devices = [media.input("default", "of built_in"), built_in];
        track().onended();
        await change(media.devices);
        assert.equal(media.opened.join(), "", "the default one is another one by now");
        assert.match(warning(), /not available/);

        await change([alias, built_in, headset]);
        assert.equal(media.opened.join(), "headset");
        assert.equal(warning(), "");
    });
});

test("vocs.js: without a microphone the page stops, a clean close of the server is no error", async () => {
    const Vocs = await import_app("app/vocs/views/loops/js/vocs.js");

    class WS extends EventTarget {
        constructor(name, url, session) {
            super();
            this.server_name = name;
            this.server_url = "https://localhost/";
            this.session = session;
            this.connected = true;
            this.authorized = false;
            this.user = { id: "alice", name: "alice", roles: { values: [] } };
        }
        disconnect() {}
        async connect() { return true; }
    }

    const page = page_dom();
    const prev_nav = globalThis.navigator;
    const prev_pc = globalThis.RTCPeerConnection;
    try {
        // no microphone: told, and nothing else is set up
        ov_Connection.setup_connection(WS);
        let former_called = 0;
        ov_Connection.on_disconnect(() => { former_called++; });
        globalThis.navigator = {
            mediaDevices: { getUserMedia: async () => { throw new Error("no microphone"); } }
        };
        const container = new PageElement("view_container");
        await Vocs.render(container);
        const loading = page.by_id("loading_screen");
        const shown = loading.calls.filter(c => c.prop === "show_notice").map(c => c.args[0]);
        assert.match(shown[shown.length - 1], /connect a microphone/);

        // the disconnect handler of the page was not set: the former one
        ov_Connection.websocket.dispatchEvent(new CustomEvent("disconnected"));
        assert.equal(former_called, 1, "no handler of the page without a microphone");
        Vocs.remove();

        // with a microphone: the server closed the connection (no error),
        // or an error, each told as what it is
        globalThis.RTCPeerConnection = class {
            iceConnectionState = "new";
            addEventListener() {}
            addTrack() {}
            getSenders() { return []; }
            setConfiguration() {}
            close() {}
        };
        const ws = ov_Connection.setup_connection(WS);
        const track = { enabled: true, stop() {} };
        const stream = { getAudioTracks: () => [track], getTracks: () => [track], clone() { return stream; } };
        globalThis.navigator = { mediaDevices: { getUserMedia: async () => stream } };
        await Vocs.render(new PageElement("view_container"));
        const settle = async () => { for (let i = 0; i < 20; i++) await Promise.resolve(); };
        const last_shown = () => {
            const all = loading.calls.filter(c => c.prop === "show_notice").map(c => c.args[0]);
            return all[all.length - 1];
        };

        ws.dispatchEvent(new CustomEvent("disconnected"));
        await settle();
        assert.equal(last_shown(), "Server closed connection. Trying to reconnect...");

        ws.dispatchEvent(new CustomEvent("disconnected", {
            detail: { code: 42, description: "Websocket Error" }
        }));
        await settle();
        assert.match(last_shown(), /^Client disconnected!.*ERROR: Websocket Error CODE: 42/s);

        // the server gave no media connection: its reason, not our close
        ws.authorized = true;
        ws.send_event = async (name) => {
            if (name === ov_Vocs.EVENT.MEDIA)
                throw { error: { code: 5001, description: "no mixer available" } };
            return {};
        };
        ws.disconnect = () => { // (told once, as by ov_Websocket)
            const told = !ws.connected;
            ws.connected = false;
            if (!told)
                ws.dispatchEvent(new CustomEvent("disconnected"));
        };
        ws.dispatchEvent(Object.defineProperty(new CustomEvent(ov_Websocket.EVENT.AUTHORIZE_ROLE),
            "target", { value: { websocket: ws } }));
        for (let i = 0; i < 10; i++) await settle();
        assert.equal(last_shown(), "No audio connection: no mixer available. Trying again...");
        ws.connected = true;
        ws.disconnect();
        await settle();
        assert.equal(last_shown(), "Server closed connection. Trying to reconnect...", "told once");

        // the login after it fails: the session is dropped only if it is refused
        const relogin = async error => {
            let cleared = 0, closed = 0;
            const ids = new Set(active_timeouts.keys());
            ws.authorized = ws.authenticated = false;
            ws.session = { user: "alice", session: "s", role: "r", client: "c" };
            ws.clear_session = () => { cleared++; };
            ws.login = async () => { throw { error: error }; };
            ws.connected = false;
            ws.connect = async () => ws.connected = true;
            ws.dispatchEvent(new CustomEvent("disconnected"));
            ws.disconnect = () => { closed++; };
            await settle();
            await run_new_timeouts(ids);
            for (let i = 0; i < 5; i++) await settle();
            return "cleared " + cleared + ", closed " + closed;
        };
        for (const error of ["no response of the server", { code: 5006 }, { code: 5007 }, { code: 1000 }])
            assert.equal(await relogin(error), "cleared 0, closed 1", JSON.stringify(error));
        for (const error of [{ code: 5000 }, { code: 5004 }, { description: "cancelled" }])
            assert.equal(await relogin(error), "cleared 1, closed 0", JSON.stringify(error));
        Vocs.remove();
    } finally {
        globalThis.navigator = prev_nav;
        globalThis.RTCPeerConnection = prev_pc;
        ov_Connection.on_disconnect(undefined);
        page.restore();
    }
});

}

test("ov_Connection: reconnect_delay and one_at_a_time (index.js reconnect)", async () => {
    // no pause after an expired session only: a clean close waits as well
    assert.equal(ov_Connection.reconnect_delay(undefined, 3000), 3000);
    assert.equal(ov_Connection.reconnect_delay(null, 3000), 3000);
    assert.equal(ov_Connection.reconnect_delay({}, 3000), 3000);
    assert.equal(ov_Connection.reconnect_delay({ description: "closed" }, 3000), 3000);
    assert.equal(ov_Connection.reconnect_delay({ code: 4000 }, 3000), 3000);
    assert.equal(ov_Connection.reconnect_delay({ code: 5000 }, 3000), 0);

    // (setTimeout is a fake one here: microtasks only)
    const flush_microtasks = async () => {
        for (let i = 0; i < 20; i++) await Promise.resolve();
    };

    // one call at a time; one while it runs runs after it, none is lost
    let active = 0;
    let max_active = 0;
    const calls = [];
    let release;
    const gate = () => new Promise(resolve => { release = resolve; });

    const authorize = ov_Connection.one_at_a_time(async (ws) => {
        active++;
        max_active = Math.max(max_active, active);
        calls.push(ws);
        await gate();
        active--;
        return ws;
    });

    const first = authorize("a");
    const second = authorize("b");
    const third = authorize("c");
    assert.equal(first, second);
    assert.equal(first, third);
    assert.equal(calls.length, 1);

    release();
    assert.equal(await first, "a");
    await flush_microtasks();

    // the last call while it ran: once, with its arguments
    assert.equal(calls.length, 2);
    assert.equal(calls[1], "c");
    release();
    await flush_microtasks();
    assert.equal(max_active, 1);
    assert.equal(calls.length, 2);

    // a call which throws ends the turn
    const failing = ov_Connection.one_at_a_time(async () => { throw new Error("x"); });
    let thrown = false;
    try { await failing(); } catch (e) { thrown = true; }
    assert.equal(thrown, true);
    thrown = false;
    try { await failing(); } catch (e) { thrown = true; }
    assert.equal(thrown, true);
});

test("ov_Connection: the id of the client is held by one tab only", async () => {
    const former = Object.getOwnPropertyDescriptor(globalThis, "navigator");
    const held = new Set();
    // as the browser: waits until it is free, or the signal is aborted
    const locks = { request: (name, { signal }, callback) => held.has(name)
        ? new Promise((_, reject) => { signal.on_abort = () => reject(new Error("AbortError")); })
        : (held.add(name), Promise.resolve(callback({ name }))) };
    const controller = globalThis.AbortController;
    globalThis.AbortController = class { signal = {}; abort() { this.signal.on_abort?.(); } };
    const set = value => Object.defineProperty(globalThis, "navigator", { value, configurable: true, writable: true });
    active_timeouts.clear();
    try {
        set({ locks });
        assert.equal(await ov_Connection.hold_client_id("a"), true);
        assert.equal(await ov_Connection.hold_client_id("b"), true);
        assert.equal(active_timeouts.size, 0, "timers of the ones held");
        const again = ov_Connection.hold_client_id("a", 1000);
        for (const [id, timer] of [...active_timeouts]) { active_timeouts.delete(id); timer.fn(); }
        assert.equal(await again, false, "duplicate");
        set({});
        assert.equal(await ov_Connection.hold_client_id("a"), true, "a browser without locks");
    } finally {
        globalThis.AbortController = controller;
        if (former) Object.defineProperty(globalThis, "navigator", former);
        else delete globalThis.navigator;
    }
});

test("Audio devices: a speaker chosen in the dialog of the browser (Firefox)", async () => {
    const prev_nav = globalThis.navigator;
    const prev_element = globalThis.HTMLMediaElement;
    const set_nav = value =>
        Object.defineProperty(globalThis, "navigator", { configurable: true, writable: true, value });
    try {
        globalThis.HTMLMediaElement = class { setSinkId() {} };
        set_nav({ mediaDevices: {} });
        assert.equal(ov_Audio_Devices.output_dialog_supported(), false);
        set_nav({});
        assert.equal(ov_Audio_Devices.output_dialog_supported(), false);
        set_nav({ mediaDevices: { selectAudioOutput: async () => ({ deviceId: "s" }) } });
        assert.equal(ov_Audio_Devices.output_dialog_supported(), true);
        assert.equal(await ov_Audio_Devices.ask_output_device(), "s");
        // closed without a choice
        set_nav({ mediaDevices: { selectAudioOutput: async () => { throw new Error("NotAllowedError"); } } });
        assert.equal(await ov_Audio_Devices.ask_output_device(), undefined);
    } finally {
        set_nav(prev_nav);
        globalThis.HTMLMediaElement = prev_element;
    }
});

if (is_node) {
    test("Voice Client pages: usable with a screen reader and zoom, the sound is there", async () => {
        const fs = await import("node:fs");
        const url = rel => new URL(rel, new URL(base));
        const html = fs.readFileSync(url("app/vocs/views/loops/vocs.html"), "utf8")
            .replace(/<!--[\s\S]*?-->/g, "");
        assert.ok(!html.includes("aria-hidden"));
        for (const [, attributes, content] of html.matchAll(/<button([^>]*)>([\s\S]*?)<\/button>/g))
            assert.ok(/aria-label="[^"]+"/.test(attributes) ||
                /[A-Za-z]/.test(content.replace(/<[^>]*>|&#?\w+;/g, "")),
                "button without a name: " + attributes);
        assert.ok(!/user-scalable|maximum-scale/.test(fs.readFileSync(url("app/vocs/index.html"), "utf8")));

        const sound = ov_Config.DEFAULT_CONFIG.DEBUG_MEDIA_STREAM_FILE;
        assert.ok(html.includes('src="' + sound + '"'));
        const size = fs.statSync(url(sound.slice(1))).size;
        assert.ok(size > 1000 && size < 100000);
    });

    test("Voice Client sources: index.js waits on a clean close, no unbound checkbox", async () => {
        const fs = await import("node:fs");
        const root = new URL(base);
        const read = rel => fs.readFileSync(new URL(rel, root), "utf8");

        const index = read("app/vocs/index.js");
        assert.match(index, /reconnect_delay\(error, config\.PERS_ERROR_TIMEOUT\)/);
        assert.match(index, /one_at_a_time\(authorize_once\)/);
        assert.ok(!/error && error\.code !== 5000/.test(index));
        // declared before boot() uses it
        assert.ok(index.indexOf("const authorize =") < index.indexOf("\tboot();"));

        // each checkbox of the view is bound by its script
        const html = read("app/vocs/views/loops/vocs.html");
        const js_dir = new URL("app/vocs/views/loops/js/", root);
        const sources = [];
        const walk = dir => {
            for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
                const url = new URL(entry.name + (entry.isDirectory() ? "/" : ""), dir);
                if (entry.isDirectory()) walk(url);
                else if (entry.name.endsWith(".js")) sources.push(fs.readFileSync(url, "utf8"));
            }
        };
        walk(js_dir);
        const all = sources.join("\n");
        // (outside of HTML comments)
        const visible = html.replace(/<!--[\s\S]*?-->/g, "");
        const ids = [...visible.matchAll(/<input[^>]*type="checkbox"[^>]*id="([^"]+)"/g)]
            .map(m => m[1]);
        assert.ok(ids.length > 0);
        for (const id of ids)
            assert.ok(all.includes('"' + id + '"') || all.includes("#" + id),
                "checkbox " + id + " of vocs.html is bound to nothing");
        assert.ok(!ids.includes("advanced_ptt_checkbox"));
    });
}

if (!is_node) {
    let failed = 0;
    for (const t of jsc_tests) {
        try {
            await t.fn();
            print("PASS: " + t.name);
        } catch (err) {
            failed++;
            print("FAIL: " + t.name + ": " + String(err) + "\n" + (err && err.stack ? err.stack : ""));
        }
    }
    print(`JS tests: ${jsc_tests.length - failed}/${jsc_tests.length} passed`);
    if (failed > 0) throw new Error(`${failed} JS test(s) failed`);
}

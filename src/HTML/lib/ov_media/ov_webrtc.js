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
    @file           ov_webrtc.js

    @ingroup        ov_media

    @brief

    ---------------------------------------------------------------------------
*/
import * as ov_Vocs from "../ov_vocs.js";
import { config } from "../ov_config.js";
import ov_Audio from "./ov_audio.js";
import * as ov_Audio_Devices from "./ov_audio_devices.js";

export default class ov_WebRTC {
    static #local_stream;
    static #instances = new Set();
    static #input_ended_handler;
    static #input_silenced_handler;
    static #input_change = Promise.resolve(); // see set_input_device
    static #output_change = Promise.resolve(); // see set_output_device
    static #output_device_id = ov_Audio_Devices.output_device();
    #inbound_stream;
    #outbound_stream;
    #peer_connection;

    #audio_element;

    #peer_configuration;

    #websocket;
    #bound_listeners = [];

    constructor(websocket, peer_configuration) {
        this.#websocket = websocket;
        const listeners = [
            [ov_Vocs.EVENT.CANDIDATE, this.#handle_ice_candidate.bind(this)],
            [ov_Vocs.EVENT.END_OF_CANDIDATES, this.#handle_end_of_ice_candidates.bind(this)],
            [ov_Vocs.EVENT.MEDIA_READY, this.#handle_media_ready.bind(this)],
            [ov_Vocs.EVENT.MEDIA, this.#handle_media.bind(this)]
        ];
        for (const [event, fn] of listeners) {
            this.#websocket.addEventListener(event, fn);
            this.#bound_listeners.push([event, fn]);
        }

        this.#peer_configuration = peer_configuration;
        if (!this.#peer_configuration)
            this.#peer_configuration = {
                iceServers: config.ICE_SERVERS
            };

        if (!ov_WebRTC.local_stream) {
            console.error("Local stream needed to init ov_WebRTC. Please use ov_WebRTC.create_local_media_stream.");
        } else {
            this.#outbound_stream = ov_Audio.clone(ov_WebRTC.#local_stream);
        }

        this.set_up_peer_connection();
        ov_WebRTC.#instances.add(this);
    }

    static get local_stream() {
        return ov_WebRTC.#local_stream;
    }

    get inbound_stream() {
        return this.#inbound_stream;
    }

    get outbound_stream() {
        return this.#outbound_stream;
    }

    get peer_connection() {
        return this.#peer_connection;
    }

    get stable_connection() {
        if (!this.#inbound_stream)
            return false;
        let tracks = this.#inbound_stream.getTracks();
        if (!tracks || tracks.length === 0)
            return false;
        return tracks.some((t) => !t.muted && t.readyState !== "ended");
    }

    get is_connected() {
        return Boolean(this.#peer_connection &&
            (this.#peer_connection.iceConnectionState === "connected" ||
                this.#peer_connection.iceConnectionState === "completed"));
    }


    pause_playback() {
        if (this.#audio_element)
            this.#audio_element.pause();
    }

    start_playback() {
        if (this.#audio_element) {
            const p = this.#audio_element.play();
            if (p && typeof p.catch === "function")
                p.catch((err) => console.warn(this.#log_prefix + "audio playback failed", err));
        }
    }

    //-----------------------------------------------------------------------------
    // peer connection
    //-----------------------------------------------------------------------------
    set_up_peer_connection(peer_configuration) {
        if (this.#peer_connection) {
            try {
                this.#peer_connection.close();
            } catch (e) { }
        }
        if (!peer_configuration)
            peer_configuration = this.#peer_configuration;
        this.#peer_connection = new RTCPeerConnection(peer_configuration);
        this.#set_up_pc_events();
    }

    #set_up_pc_events() {
        console.log(this.#log_prefix + "connect to peer");

        this.#peer_connection.addEventListener("track", (event) => {
            if (this.#inbound_stream) {
                console.log(this.#log_prefix + "replacing existing inbound stream");
            }

            console.log(this.#log_prefix + "create inbound stream");
            const inbound = (event.streams && event.streams.length > 0)
                ? event.streams[0]
                : (typeof MediaStream !== "undefined" && event.track ? new MediaStream([event.track]) : undefined);
            if (!inbound) {
                console.warn(this.#log_prefix + "track event without stream");
                return;
            }
            this.#inbound_stream = inbound;

            let body = document.getElementsByTagName("body")[0];
            let audio_container = body.querySelector("#audio_container");
            if (!audio_container) {
                audio_container = document.createElement("div");
                audio_container.id = "audio_container";
                body.appendChild(audio_container);
            }

            // (another track within the same connection: heard as the one before)
            const playing = this.#audio_element && this.#audio_element.paused === false;
            if (this.#audio_element && this.#audio_element.parentNode === audio_container)
                audio_container.removeChild(this.#audio_element);

            this.#audio_element = document.createElement("audio");
            this.#audio_element.id = this.#inbound_stream.id;
            this.#audio_element.crossOrigin = "anonymous";
            this.#audio_element.autoplay = false;
            this.#audio_element.volume = 1.0;
            this.#audio_element.srcObject = this.#inbound_stream;

            audio_container.appendChild(this.#audio_element);
            if (playing)
                this.start_playback();
            ov_WebRTC.#queue_output_change(() => this.#apply_output_device());

            let track = event.track;
            const audio_el = this.#audio_element;

            track.onmute = () => {
                console.log(this.#log_prefix + "inbound track muted");
            };

            track.onunmute = () => {
                console.log(this.#log_prefix + "inbound track unmuted");
            };

            track.onended = () => {
                console.log(this.#log_prefix + "inbound track ended");
                if (this.#audio_element === audio_el)
                    this.pause_playback();
            };
        });

        this.#peer_connection.onnegotiationneeded = () => {
            console.log(this.#log_prefix + "negotiation needed");
        };

        this.#peer_connection.onicecandidate = (event) => {
            if (event.candidate) {
                console.log(this.#log_prefix + "new ICE candidate: ", event.candidate);
                this.#send_ice_candidate(event.candidate);
            }
        };

        const peer_connection = this.#peer_connection;
        peer_connection.oniceconnectionstatechange = () => {
            const state = peer_connection.iceConnectionState;
            console.log(this.#log_prefix + "new ICE connection state: " + state);
            if (peer_connection !== this.#peer_connection)
                return;
            if (state === "disconnected") {
                /* Often for a moment only (another WLAN access point, a lost
                 * packet or two): the browser goes back to connected by itself,
                 * or on to failed. Closed if it does not recover in time. */
                console.warn(this.#log_prefix + "peer connection ice connection disconnected, waiting " +
                    ov_WebRTC.#disconnected_grace_ms() + " ms");
                this.#clear_disconnected_timer();
                this.#set_interrupted(true);
                this.#disconnected_timer = setTimeout(() => {
                    this.#disconnected_timer = undefined;
                    if (peer_connection === this.#peer_connection &&
                        peer_connection.iceConnectionState === "disconnected") {
                        console.warn(this.#log_prefix + "peer connection ice connection did not recover");
                        this.disconnect();
                    }
                }, ov_WebRTC.#disconnected_grace_ms());
            } else if (state === "connected" || state === "completed") {
                this.#clear_disconnected_timer();
                console.log(this.#log_prefix + "peer connection ice connection established");
                this.#set_interrupted(false);
            } else if (state === "failed") {
                console.warn(this.#log_prefix + "peer connection ice connection failed");
                this.disconnect();
            }
        };

        this.#peer_connection.onicegatheringstatechange = (event) => {
            console.log(this.#log_prefix + "new ICE gathering state: " +
                event.target.iceGatheringState);
            if (event.target.iceGatheringState === "complete")
                this.#send_end_of_ice_candidates();
        };
    }

    async create_answer(offer) {
        console.log(this.#log_prefix + "received new offer: ", offer);
        console.log(this.#log_prefix + "handle new offer");

        if (!this.outbound_stream) {
            console.error(this.#log_prefix + "no stream is set");
            return;
        }

        //let sdp = new RTCSessionDescription(offer);
        try {
            console.log(this.#log_prefix + "set remote description");
            await this.#peer_connection.setRemoteDescription(offer);
            if (offer.type == "offer") {
                console.log(this.#log_prefix + "handle sdp offer");
                const existing_tracks = typeof this.#peer_connection.getSenders === "function"
                    ? new Set(this.#peer_connection.getSenders().map((s) => s.track).filter(Boolean))
                    : new Set();
                for (let track of this.#outbound_stream.stream.getTracks()) {
                    if (!existing_tracks.has(track)) {
                        this.#peer_connection.addTrack(track, this.#outbound_stream.stream);
                        console.log(this.#log_prefix + " add track", track);
                    }
                }
                console.log(this.#log_prefix + "create answer");
                let answer = await this.#peer_connection.createAnswer();
                console.log(this.#log_prefix + "set local description");
                await this.#peer_connection.setLocalDescription(answer);
            }
            return this.#peer_connection.localDescription;
        } catch (error) {
            console.error(this.#log_prefix + error);
            return null;
        }
    }

    add_ice_candidate(candidate, sdpMid, sdpMLineIndex, ufrag) {
        let candidate_wrapper = {
            candidate: candidate,
            sdpMLineIndex: sdpMLineIndex,
            sdpMid: sdpMid,
            usernameFragment: ufrag
        }
        console.log(this.#log_prefix + "add ICE Candidate to peer connection: ",
            candidate_wrapper);
        const p = this.#peer_connection.addIceCandidate(candidate_wrapper);
        if (p && typeof p.catch === "function")
            p.catch((err) => console.warn(this.#log_prefix + "addIceCandidate failed", err));
    }

    //-----------------------------------------------------------------------------
    // promise to init media connection
    //-----------------------------------------------------------------------------
    #resolve_init_media;
    #reject_init_media;
    #init_media_successful() {
        // resolve promise of init_media_connection
        const resolve = this.#resolve_init_media;
        this.#resolve_init_media = undefined;
        this.#reject_init_media = undefined;
        if (resolve)
            resolve();
    }

    // Credentials of the TURN server with an end, handed out by the vocs. Without
    // them the ICE servers of the configuration (ICE_SERVERS) stay.
    async #update_ice_servers() {
        let ice_servers = await ov_Vocs.get_ice_servers(this.#websocket);
        if (!ice_servers || this.#disposed)
            return;
        // used by set_up_peer_connection as well
        this.#peer_configuration = Object.assign({}, this.#peer_configuration,
            { iceServers: ice_servers });
        try {
            if (this.#peer_connection)
                this.#peer_connection.setConfiguration(this.#peer_configuration);
        } catch (error) {
            console.warn(this.#log_prefix + "failed to set the ICE servers", error);
        }
    }

    // why the server gave no media connection: { code, description }, or undefined
    #refused;
    get refused() {
        return this.#refused;
    }

    async init_media_connection() {
        this.#refused = undefined;
        await this.#update_ice_servers();
        if (this.#disposed)
            return false;
        let timeout;
        try {
            await new Promise((resolve, reject) => {
                this.#resolve_init_media = resolve;
                this.#reject_init_media = reject;
                timeout = setTimeout(() => reject(new Error("media init timeout")),
                    (config.SIGNALING_REQUEST_TIMEOUT || 10000) * 3);

                (async () => {
                    try {
                        let offer = await ov_Vocs.request_media_connection(this.#websocket,
                            (error) => { this.#refused = error; });
                        if (!offer) {
                            reject(new Error("no media offer"));
                            return;
                        }
                        if (!(await this.#handle_media({ detail: { message: offer } }))) {
                            reject(new Error("media answer failed"));
                            return;
                        }
                    } catch (err) {
                        reject(err);
                    }
                })();
            });
            return true;
        } catch (error) {
            return false;
        } finally {
            clearTimeout(timeout);
            this.#resolve_init_media = undefined;
            this.#reject_init_media = undefined;
        }
    }

    //-----------------------------------------------------------------------------
    // outbound media stream
    //-----------------------------------------------------------------------------
    static async create_local_media_stream() {
        console.log("(ov_WebRTC): create outbound media stream");
        const previous = ov_WebRTC.#local_stream;
        let next;
        if (config.DEBUG_USE_MEDIA_STREAM_FROM_FILE) {
            next = ov_Audio.media_stream_from_file(config.DEBUG_MEDIA_STREAM_FILE);
        } else
            next = await ov_Audio.media_stream_from_microphone(ov_Audio_Devices.input_device());

        if (previous && previous !== next && typeof previous.dispose === "function")
            previous.dispose();
        ov_WebRTC.#local_stream = next;
        ov_WebRTC.#watch_input();

        const audio_tracks = ov_WebRTC.#local_stream.stream.getAudioTracks();
        if (audio_tracks.length > 0)
            console.log(`(ov_WebRTC): Using audio device: ${audio_tracks[0].label}`);
    }

    // handler is called once the microphone in use ended by itself: unplugged,
    // or its permission withdrawn (not for a track stopped by us)
    static on_input_ended(handler) {
        ov_WebRTC.#input_ended_handler = handler;
    }

    static on_input_silenced(handler) {
        ov_WebRTC.#input_silenced_handler = handler;
    }

    static #watch_input() {
        for (const track of ov_WebRTC.#local_stream.stream.getAudioTracks()) {
            track.onmute = track.onunmute = () => {
                console.warn("(ov_WebRTC): audio device " + (track.muted ? "muted: " : "unmuted: ") + track.label);
                if (ov_WebRTC.#local_stream.stream.getAudioTracks().includes(track) &&
                    ov_WebRTC.#input_silenced_handler)
                    ov_WebRTC.#input_silenced_handler();
            };
            track.onended = () => {
                console.warn("(ov_WebRTC): audio device ended: " + track.label);
                const local = ov_WebRTC.#local_stream;
                if (local.stream.getAudioTracks().includes(track) && ov_WebRTC.#input_ended_handler)
                    ov_WebRTC.#input_ended_handler();
            };
        }
    }

    // The microphone in use is closed, nothing of it is sent any more: it has
    // ended from now on (the handler is not called)
    static stop_input() {
        const streams = [ov_WebRTC.#local_stream];
        for (const instance of ov_WebRTC.#instances)
            streams.push(instance.#outbound_stream);
        for (const audio of streams)
            if (audio)
                for (const track of audio.stream.getTracks())
                    track.stop();
    }

    // Takes another microphone (empty id: the default one) without a new
    // negotiation: the tracks sent are replaced. Throws if the device fails.
    // One change at a time, in the order of the calls: two quick changes
    // would interleave the replacement of the tracks sent (a sender could
    // keep the track of the first one, which the second one stops).
    static set_input_device(device_id) {
        const run = ov_WebRTC.#input_change.then(
            () => ov_WebRTC.#set_input_device_now(device_id));
        ov_WebRTC.#input_change = run.catch(() => { });
        return run;
    }

    static async #set_input_device_now(device_id) {
        if (config.DEBUG_USE_MEDIA_STREAM_FROM_FILE || !ov_WebRTC.#local_stream)
            return;
        const stream = await ov_Audio.microphone_stream(device_id, true);
        ov_WebRTC.#local_stream.replace_stream(stream);
        ov_WebRTC.#watch_input();
        for (const instance of ov_WebRTC.#instances)
            await instance.#replace_outbound_stream();
        const audio_tracks = stream.getAudioTracks();
        if (audio_tracks.length > 0)
            console.log(`(ov_WebRTC): Using audio device: ${audio_tracks[0].label}`);
    }

    async #replace_outbound_stream() {
        if (this.#disposed || !ov_WebRTC.#local_stream)
            return;
        const previous = this.#outbound_stream;
        const next = ov_Audio.clone(ov_WebRTC.#local_stream);
        if (previous)
            next.mute = previous.mute;
        this.#outbound_stream = next;

        const track = next.stream.getAudioTracks()[0];
        if (track && this.#peer_connection && typeof this.#peer_connection.getSenders === "function") {
            for (const sender of this.#peer_connection.getSenders()) {
                if (sender.track && sender.track.kind === "audio") {
                    try {
                        await sender.replaceTrack(track);
                    } catch (error) {
                        console.error(this.#log_prefix + "failed to replace outbound track", error);
                    }
                }
            }
        }
        if (previous && typeof previous.dispose === "function")
            previous.dispose();
    }

    // Plays the inbound audio on another device (empty id: the default one).
    // One change at a time, in the order of the calls, as set_input_device:
    // two quick changes would call setSinkId on an element concurrently, and
    // the first one to finish last would win.
    static set_output_device(device_id) {
        return ov_WebRTC.#queue_output_change(async () => {
            ov_WebRTC.#output_device_id = device_id || "";
            for (const instance of ov_WebRTC.#instances)
                await instance.#apply_output_device();
        });
    }

    // runs fn after the changes of the output device asked for before
    static #queue_output_change(fn) {
        const run = ov_WebRTC.#output_change.then(fn);
        ov_WebRTC.#output_change = run.catch(() => { });
        return run;
    }

    async #apply_output_device() {
        const element = this.#audio_element;
        if (!element || !ov_Audio_Devices.output_selection_supported())
            return;
        const device_id = ov_WebRTC.#output_device_id;
        if (element.sinkId === device_id)
            return;
        try {
            await element.setSinkId(device_id);
        } catch (error) {
            console.warn(this.#log_prefix + "output device " + device_id + " not available, use default", error);
            try {
                await element.setSinkId("");
            } catch (e) { }
        }
    }

    mute_outbound_stream(mute) {
        console.log(this.#log_prefix + "IS MUTE", mute);
        if (this.#outbound_stream)
            this.#outbound_stream.mute = mute;
    }

    // ----------------------------------------------------------------------------
    // send media events to signaling server
    // ----------------------------------------------------------------------------
    async #send_ice_candidate(candidate) {
        // the ICE proxy uses UDP only, and refuses others
        if (candidate.candidate && candidate.protocol !== "tcp")
            return await ov_Vocs.send_ice_candidate(candidate.candidate,
                candidate.sdpMid, candidate.sdpMLineIndex, candidate.usernameFragment,
                this.#websocket);
        return false;
    }

    async #send_end_of_ice_candidates() {
        return await ov_Vocs.send_end_of_ice_candidates(this.#websocket);
    }

    // ----------------------------------------------------------------------------
    // handel incoming events (server or peer messages)
    // ----------------------------------------------------------------------------
    #handle_ice_candidate(event) {
        const detail = event && event.detail;
        if (!detail || !detail.message)
            return;
        if (!detail.sender || !detail.sender.client) //server message
            this.add_ice_candidate(detail.message.candidate, detail.message.sdpMid,
                detail.message.sdpMLineIndex, detail.message.ufrag);
    }

    #handle_end_of_ice_candidates(event) {
        const detail = event && event.detail;
        if (!detail || !detail.message)
            return;
        if (!detail.sender || !detail.sender.client) //server message
            this.add_ice_candidate("", detail.message.sdpMid, detail.message.sdpMLineIndex,
                detail.message.ufrag);
    }

    #handle_media_ready(event) {
        const detail = event && event.detail;
        if (!detail)
            return;
        if (!detail.sender || !detail.sender.client) { //server message
            console.log(this.#log_prefix + "media connection is established");
            this.#init_media_successful();
        }
    }

    async #handle_media(event) {
        const detail = event && event.detail;
        if (!detail || !detail.message)
            return false;
        if (!detail.sender || !detail.sender.client) { //server or local message
            if (detail.message.type === "offer") {
                if (!this.is_connected)
                    this.set_up_peer_connection();
                let answer = await this.create_answer(detail.message);
                if (!answer || !answer.sdp)
                    return false;
                return await ov_Vocs.send_media_answer(answer.sdp, this.#websocket);
            }
        }
        return true;
    }

    //-----------------------------------------------------------------------------
    // disconnect handling
    //-----------------------------------------------------------------------------
    // time an ICE connection may stay disconnected (ICE_DISCONNECTED_GRACE_MS of the config)
    static #disconnected_grace_ms() {
        return (typeof config.ICE_DISCONNECTED_GRACE_MS === "number" && config.ICE_DISCONNECTED_GRACE_MS >= 0) ?
            config.ICE_DISCONNECTED_GRACE_MS : 10000;
    }

    #disconnected_timer;
    #clear_disconnected_timer() {
        if (this.#disconnected_timer !== undefined)
            clearTimeout(this.#disconnected_timer);
        this.#disconnected_timer = undefined;
    }

    // The ICE connection does not answer: what is sent is lost, maybe for the
    // whole time of ICE_DISCONNECTED_GRACE_MS
    #interrupted = false;
    #interruption_handler;
    on_interruption(handler) {
        this.#interruption_handler = handler;
    }

    #set_interrupted(value) {
        if (this.#disposed || this.#interrupted === value)
            return;
        this.#interrupted = value;
        if (this.#interruption_handler)
            this.#interruption_handler(value);
    }

    #disposed = false;
    get disposed() {
        return this.#disposed;
    }

    disconnect() {
        console.log(this.#log_prefix + "close WebRTC connection");
        this.#disposed = true;
        ov_WebRTC.#instances.delete(this);
        this.#clear_disconnected_timer();
        if (this.#reject_init_media) {
            const rej = this.#reject_init_media;
            this.#resolve_init_media = undefined;
            this.#reject_init_media = undefined;
            rej(new Error("WebRTC disconnected"));
        }
        if (this.#websocket && typeof this.#websocket.removeEventListener === "function") {
            for (const [event, fn] of this.#bound_listeners)
                this.#websocket.removeEventListener(event, fn);
        }
        this.#bound_listeners = [];
        if (this.#audio_element) {
            this.#audio_element.pause();
            this.#audio_element.srcObject = null;
            if (this.#audio_element.parentNode)
                this.#audio_element.parentNode.removeChild(this.#audio_element);
            this.#audio_element = undefined;
        }
        if (this.#outbound_stream && typeof this.#outbound_stream.dispose === "function") {
            this.#outbound_stream.dispose();
            this.#outbound_stream = undefined;
        }
        if (this.#peer_connection) {
            this.#peer_connection.close();
        }
        if (this.#disconnect_handler)
            this.#disconnect_handler();
    }

    #disconnect_handler;
    on_disconnect(disconnect_handler) {
        this.#disconnect_handler = disconnect_handler;
    }

    //-----------------------------------------------------------------------------
    // logging
    //-----------------------------------------------------------------------------
    get #log_prefix() {
        return "(" + this.#websocket.server_name + " WebRTC) ";
    }
}
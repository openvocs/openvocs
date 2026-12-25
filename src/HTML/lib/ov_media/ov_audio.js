/***
    ---------------------------------------------------------------------------

    Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)
    Copyright (c) 2026 Spacecomms GmbH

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
    @file           ov_audio.js

    @ingroup        ov_media

    @brief          Utils for media stream initialization and off-main-thread
                    AudioWorklet-based audio/voice activity detection (with
                    AnalyserNode fallback for legacy/insecure contexts).

    ---------------------------------------------------------------------------
*/
import * as ov_Audio_Activity_Detection from "./ov_audio_activity_detection.js";
import * as ov_Voice_Activity_Detection from "./ov_voice_activity_detection.js";
import ov_Audio_Visualization from "./ov_audio_visualization.js";
import { PROCESSOR_NAME } from "./ov_audio_worklet_processor.js";

function resolve_worklet_url() {
    try {
        if (typeof URL === "function" && import.meta && import.meta.url)
            return new URL("./ov_audio_worklet_processor.js", import.meta.url).href;
    } catch (e) { }
    return "/lib/ov_media/ov_audio_worklet_processor.js";
}

const WORKLET_MODULE_URL = resolve_worklet_url();

export default class ov_Audio {
    static #audio_context;
    static #worklet_modules = new WeakMap();

    #context;
    #stream;
    #settings = {}; // of the device, a track which ended may not tell them
    #source;
    #analyser_node;
    #worklet_node;
    #silent_sink;

    #visualizations = new Set();

    #current_activity;
    #current_vad;

    #audio_activity_callback;
    #voice_activity_callback;
    #analysis_interval_id;
    #analysis_buffer;
    #analysis_run_id = 0;
    #analysis_mode = "idle";

    constructor(stream, audio_context) {
        this.#context = audio_context ? audio_context : ov_Audio.audio_context();
        this.#stream = stream;
        this.#source = this.#context.createMediaStreamSource(stream);
        this.#read_settings();
    }

    get stream() {
        return this.#stream;
    }

    get mute() {
        const tracks = this.#stream ? this.#stream.getAudioTracks() : [];
        return tracks.length === 0 ? true : !tracks[0].enabled;
    }

    set mute(value) {
        const tracks = this.#stream ? this.#stream.getAudioTracks() : [];
        for (const track of tracks)
            track.enabled = !value;
    }

    // the device is gone, or not allowed any more: nothing is heard of it
    get ended() {
        const tracks = this.#stream ? this.#stream.getAudioTracks() : [];
        return tracks.length > 0 && tracks[0].readyState === "ended";
    }

    // The browser or the system mutes the device: it is open and sends silence.
    // Not our own mute.
    get silenced() {
        const tracks = this.#stream ? this.#stream.getAudioTracks() : [];
        return tracks.length > 0 && tracks[0].muted === true;
    }

    #read_settings() {
        const tracks = this.#stream && typeof this.#stream.getAudioTracks === "function" ?
            this.#stream.getAudioTracks() : [];
        if (tracks.length > 0 && typeof tracks[0].getSettings === "function") {
            const settings = tracks[0].getSettings();
            if (settings && settings.deviceId)
                this.#settings = settings;
        }
        return this.#settings;
    }

    // id of the input device the stream is taken from (undefined if unknown)
    get device_id() {
        return this.#read_settings().deviceId;
    }

    // the same for each input and output of one device (undefined if unknown)
    get device_group() {
        return this.#read_settings().groupId;
    }

    // Takes another stream (another microphone), keeps mute state, running
    // visualizations and activity analyses. The previous stream is stopped.
    replace_stream(stream) {
        if (!stream || stream === this.#stream)
            return;
        const mute = this.mute;
        const analysis_running = this.#analysis_mode !== "idle";
        const active = this.#current_activity;
        const running_visualizations = [...this.#visualizations].filter((vis) => vis.running);

        this.stop_activity_analyses();
        for (const vis of running_visualizations)
            vis.stop();
        if (this.#source) {
            try {
                this.#source.disconnect();
            } catch (e) { }
        }
        if (this.#analyser_node) {
            try {
                this.#analyser_node.disconnect();
            } catch (e) { }
            this.#analyser_node = undefined;
        }
        if (this.#stream) {
            for (const track of this.#stream.getTracks())
                track.stop();
        }

        this.#stream = stream;
        this.#source = this.#context.createMediaStreamSource(stream);
        this.#settings = {};
        this.#read_settings();
        this.mute = mute;

        for (const vis of running_visualizations)
            vis.start(this.#source, this.#context);
        // nothing was heard of the new one yet
        if (active && this.#audio_activity_callback)
            this.#audio_activity_callback(false);
        if (analysis_running)
            this.start_activity_analyses();
    }

    dispose() {
        this.stop_activity_analyses();
        for (const vis of this.#visualizations)
            vis.stop();
        this.#visualizations.clear();
        if (this.#source && typeof this.#source.disconnect === "function") {
            try {
                this.#source.disconnect();
            } catch (e) { }
        }
        if (this.#stream && typeof this.#stream.getTracks === "function") {
            for (const track of this.#stream.getTracks()) {
                if (typeof track.stop === "function")
                    track.stop();
            }
        }
    }

    get analysis_mode() {
        return this.#analysis_mode;
    }

    //-------------------------------------------------------------------------
    // callbacks to inform about changes in audio stream
    //-------------------------------------------------------------------------
    set on_activity_detection(callback) {
        if (typeof callback !== "function")
            callback = undefined;
        this.#audio_activity_callback = callback;
    }

    set on_voice_activity_detection(callback) {
        if (typeof callback !== "function")
            callback = undefined;
        this.#voice_activity_callback = callback;
    }

    //-------------------------------------------------------------------------
    // analyses audio stream (AudioWorklet primary, AnalyserNode fallback)
    //-------------------------------------------------------------------------
    async start_activity_analyses() {
        this.stop_activity_analyses();
        const run_id = ++this.#analysis_run_id;

        if (this.#supports_audio_worklet()) {
            try {
                await ov_Audio.#ensure_worklet_loaded(this.#context);
                if (run_id !== this.#analysis_run_id)
                    return;
                this.#start_worklet_analyses();
                return;
            } catch (error) {
                if (run_id !== this.#analysis_run_id)
                    return;
                console.warn("(ov) audio: AudioWorklet unavailable, falling back to AnalyserNode:", error);
            }
        }

        if (run_id === this.#analysis_run_id)
            this.#start_analyser_fallback();
    }

    // whether there is a signal, undefined while it is not analysed
    get current_activity() {
        return this.#current_activity;
    }

    stop_activity_analyses() {
        this.#analysis_run_id++;

        if (this.#worklet_node) {
            try {
                this.#worklet_node.port.onmessage = null;
                this.#worklet_node.port.postMessage({ type: "stop" });
            } catch (e) { }
            try {
                this.#source.disconnect(this.#worklet_node);
            } catch (e) { }
            try {
                this.#worklet_node.disconnect();
            } catch (e) { }
            this.#worklet_node = undefined;
        }

        if (this.#silent_sink) {
            try {
                this.#silent_sink.disconnect();
            } catch (e) { }
            this.#silent_sink = undefined;
        }

        if (this.#analysis_interval_id !== undefined) {
            clearInterval(this.#analysis_interval_id);
            this.#analysis_interval_id = undefined;
        }

        if (this.#analyser_node) {
            try {
                this.#source.disconnect(this.#analyser_node);
            } catch (e) { }
        }

        this.#analysis_mode = "idle";
        // (the next analyses tell their first result, whatever was before)
        this.#current_activity = undefined;
        this.#current_vad = undefined;
    }

    #supports_audio_worklet() {
        return Boolean(
            this.#context &&
            this.#context.audioWorklet &&
            typeof this.#context.audioWorklet.addModule === "function" &&
            typeof globalThis.AudioWorkletNode === "function"
        );
    }

    static #ensure_worklet_loaded(audio_context) {
        let pending = ov_Audio.#worklet_modules.get(audio_context);
        if (!pending) {
            let p;
            try {
                p = Promise.resolve(audio_context.audioWorklet.addModule(WORKLET_MODULE_URL));
            } catch (error) {
                return Promise.reject(error);
            }
            pending = p.catch((error) => {
                ov_Audio.#worklet_modules.delete(audio_context);
                throw error;
            });
            ov_Audio.#worklet_modules.set(audio_context, pending);
        }
        return pending;
    }

    #start_worklet_analyses() {
        const WorkletNodeCtor = globalThis.AudioWorkletNode;
        const node = new WorkletNodeCtor(this.#context, PROCESSOR_NAME, {
            numberOfInputs: 1,
            numberOfOutputs: 1,
            channelCount: 1,
            processorOptions: { windowSize: 8192 }
        });

        node.port.onmessage = (event) => {
            if (!event || !event.data || event.data.type !== "activity")
                return;
            this.#emit_activity(event.data.activity, event.data.vad);
        };

        this.#worklet_node = node;
        this.#source.connect(node);

        // Connect through a zero-gain silent sink so all browsers reliably
        // pull the AudioWorkletNode render quantum without emitting audio.
        if (typeof this.#context.createGain === "function" && this.#context.destination) {
            const sink = this.#context.createGain();
            if (sink.gain)
                sink.gain.value = 0;
            node.connect(sink);
            sink.connect(this.#context.destination);
            this.#silent_sink = sink;
        }

        this.#analysis_mode = "worklet";
    }

    #start_analyser_fallback() {
        if (!this.#analyser_node)
            this.#analyser_node = this.#context.createAnalyser();

        this.#analyser_node.fftSize = 16384;
        this.#analyser_node.smoothingTimeConstant = 0;

        this.#source.connect(this.#analyser_node);
        this.#analysis_mode = "analyser";

        this.#activity_analyse();
        this.#analysis_interval_id = setInterval(() => {
            this.#activity_analyse();
        }, 250);
    }

    #emit_activity(activity, vad) {
        if (this.#audio_activity_callback && activity !== this.#current_activity) {
            this.#current_activity = activity;
            this.#audio_activity_callback(activity);
        } else {
            this.#current_activity = activity;
        }

        if (this.#voice_activity_callback && vad !== this.#current_vad) {
            this.#current_vad = vad;
            this.#voice_activity_callback(vad);
        } else {
            this.#current_vad = vad;
        }
    }

    #activity_analyse() {
        const bin_count = this.#analyser_node.frequencyBinCount;
        if (!this.#analysis_buffer || this.#analysis_buffer.length !== bin_count) {
            this.#analysis_buffer = new Float32Array(bin_count);
        }
        const input_frame = this.#analysis_buffer;
        this.#analyser_node.getFloatTimeDomainData(input_frame);

        if (this.#audio_activity_callback) {
            let activity = ov_Audio_Activity_Detection.process_audio_buffer(input_frame);
            if (activity !== this.#current_activity) {
                this.#current_activity = activity;
                if (this.#audio_activity_callback)
                    this.#audio_activity_callback(activity);
            }
        }

        if (this.#voice_activity_callback) {
            let vad = ov_Voice_Activity_Detection.process_audio_buffer(input_frame);
            if (vad !== this.#current_vad) {
                this.#current_vad = vad;
                if (this.#voice_activity_callback)
                    this.#voice_activity_callback(vad);
            }
        }
    }

    // audio vis --------------------------------------------------------------
    create_visualization(element, color) {
        let vis = new ov_Audio_Visualization(element);
        if (color)
            vis.waveform_color = color;
        vis.start(this.#source, this.#context);
        this.#visualizations.add(vis);
        return vis;
    }

    //-------------------------------------------------------------------------
    // static methods to create ov_Audio
    //-------------------------------------------------------------------------
    static oscillator_media_stream(type, frequency) {
        let audio_context = ov_Audio.audio_context();
        let source = audio_context.createOscillator();
        let dest = audio_context.createMediaStreamDestination();

        source.connect(dest);

        source.type = type;
        source.frequency.value = frequency; // value in Hz
        source.start();

        return new ov_Audio(dest.stream, audio_context);
    }

    static media_stream_from_file(path) {
        let audio_context = ov_Audio.audio_context();
        let dest = audio_context.createMediaStreamDestination();
        fetch(path)
            .then((response) => {
                if (!response.ok)
                    throw new Error("HTTP " + response.status + " loading " + path);
                return response.arrayBuffer();
            })
            .then((audioData) => audio_context.decodeAudioData(audioData))
            .then((buffer) => {
                let source = audio_context.createBufferSource();
                source.buffer = buffer;
                source.loop = true;
                source.connect(dest);
                source.start();
            })
            .catch((error) => console.error("(ov) audio: media_stream_from_file failed:", error));
        return new ov_Audio(dest.stream, audio_context);
    }

    // device_id: input device to use, empty for the default device. With
    // exact false another device is taken if this one is not there.
    static async microphone_stream(device_id, exact = false) {
        if (device_id) {
            try {
                return await navigator.mediaDevices.getUserMedia({
                    audio: { deviceId: exact ? { exact: device_id } : device_id }
                });
            } catch (error) {
                if (exact)
                    throw error;
                console.warn("(ov) audio: input device " + device_id + " not available, use default", error);
            }
        }
        return await navigator.mediaDevices.getUserMedia({ audio: true });
    }

    static async media_stream_from_microphone(device_id, exact = false) {
        console.log("(ov) audio: Ask for local audio stream");
        let stream = await ov_Audio.microphone_stream(device_id, exact);
        console.log("(ov) audio: Got local audio stream");
        return new ov_Audio(stream, ov_Audio.audio_context());
    }

    static clone(ov_audio) {
        return new ov_Audio(ov_audio.stream.clone(), ov_Audio.audio_context());
    }

    //-------------------------------------------------------------------------
    // audio context
    //-------------------------------------------------------------------------
    static audio_context() {
        if (!ov_Audio.#audio_context) {
            const Ctor = (typeof window !== "undefined" && window.AudioContext) || globalThis.AudioContext;
            ov_Audio.#audio_context = new Ctor();
        }
        if (ov_Audio.#audio_context && ov_Audio.#audio_context.state === "suspended" &&
            typeof ov_Audio.#audio_context.resume === "function") {
            ov_Audio.#audio_context.resume().catch(() => { });
        }
        return ov_Audio.#audio_context;
    }
}

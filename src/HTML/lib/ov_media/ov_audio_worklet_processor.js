/***
    ---------------------------------------------------------------------------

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
    @file           ov_audio_worklet_processor.js

    @ingroup        ov_media

    @brief          Web Audio AudioWorkletProcessor performing off-main-thread,
                    zero-allocation audio activity and voice activity detection
                    (VAD) on the dedicated audio rendering thread.

    ---------------------------------------------------------------------------
*/

export const PROCESSOR_NAME = "ov-audio-activity-processor";

const DEFAULT_WINDOW_SIZE = 8192;
const DEFAULT_ACTIVITY_THRESHOLD = 0.0000001;
const DEFAULT_VAD_THRESHOLD_DB = -60;
const DEFAULT_VAD_MAX_ZC_PER_8192 = 2000;

/**
 * Pure, zero-allocation sliding-window accumulator for audio power and
 * zero-crossing VAD. Shared by the AudioWorkletProcessor and unit tests.
 */
export class OVAudioActivityAccumulator {
    #window_size;
    #activity_threshold;
    #vad_threshold_db;
    #vad_max_zc;

    #sum_sq = 0;
    #zc_count = 0;
    #sample_count = 0;
    #has_prev = false;
    #prev_sample = 0;

    constructor(options = {}) {
        const ws = Number(options.windowSize);
        this.#window_size = (Number.isFinite(ws) && ws >= 2)
            ? Math.floor(ws)
            : DEFAULT_WINDOW_SIZE;

        const at = Number(options.activityThreshold);
        this.#activity_threshold = (Number.isFinite(at) && at >= 0)
            ? at
            : DEFAULT_ACTIVITY_THRESHOLD;

        const vdb = Number(options.vadThresholdDb);
        this.#vad_threshold_db = Number.isFinite(vdb)
            ? vdb
            : DEFAULT_VAD_THRESHOLD_DB;

        const vzc = Number(options.vadMaxZeroCrossings);
        this.#vad_max_zc = (Number.isFinite(vzc) && vzc >= 0)
            ? Math.floor(vzc)
            : Math.round((DEFAULT_VAD_MAX_ZC_PER_8192 * this.#window_size) / DEFAULT_WINDOW_SIZE);
    }

    get window_size() {
        return this.#window_size;
    }

    reset() {
        this.#sum_sq = 0;
        this.#zc_count = 0;
        this.#sample_count = 0;
        this.#has_prev = false;
        this.#prev_sample = 0;
    }

    /**
     * Feed a render quantum (e.g. 128 Float32 samples) or virtual silence
     * (when samples is null/empty and silentCount > 0).
     *
     * @param {Float32Array|ArrayLike<number>|null} samples
     * @param {number} [silentCount=128]
     * @returns {{ activity: boolean, vad: boolean, meanSquare: number } | null}
     *          Result when a full window completes, otherwise null.
     */
    push(samples, silentCount = 128) {
        let result = null;

        if (samples && samples.length > 0) {
            const len = samples.length;
            for (let i = 0; i < len; i++) {
                const s = samples[i];
                this.#sum_sq += s * s;
                if (this.#has_prev) {
                    if ((s >= 0 && this.#prev_sample < 0) ||
                        (s < 0 && this.#prev_sample >= 0)) {
                        this.#zc_count++;
                    }
                } else {
                    this.#has_prev = true;
                }
                this.#prev_sample = s;
                this.#sample_count++;

                if (this.#sample_count >= this.#window_size) {
                    result = this.#finalize_window();
                }
            }
            return result;
        }

        // Disconnected or silent input channel: advance with virtual zeros
        let remaining = (silentCount > 0) ? silentCount : 0;
        if (remaining > 0) {
            if (this.#has_prev && this.#prev_sample < 0) {
                this.#zc_count++;
            }
            this.#has_prev = true;
            this.#prev_sample = 0;
            while (remaining > 0) {
                const need = this.#window_size - this.#sample_count;
                const step = remaining < need ? remaining : need;
                this.#sample_count += step;
                remaining -= step;
                if (this.#sample_count >= this.#window_size) {
                    result = this.#finalize_window();
                }
            }
        }
        return result;
    }

    #finalize_window() {
        const mean_sq = this.#sum_sq / this.#sample_count;
        const activity = mean_sq > this.#activity_threshold;

        let vad = false;
        if (mean_sq > 0) {
            const power_db = 10 * Math.log10(mean_sq);
            vad = (this.#zc_count <= this.#vad_max_zc) &&
                  (power_db >= this.#vad_threshold_db);
        }

        this.reset();
        return { activity, vad, meanSquare: mean_sq };
    }
}

if (typeof AudioWorkletProcessor !== "undefined" &&
    typeof registerProcessor === "function") {

    class OVAudioActivityProcessor extends AudioWorkletProcessor {
        #accumulator;
        #last_activity;
        #last_vad;
        #stopped = false;

        constructor(options) {
            super();
            const opts = (options && options.processorOptions) ? options.processorOptions : {};
            this.#accumulator = new OVAudioActivityAccumulator(opts);

            this.port.onmessage = (event) => {
                if (event && event.data && event.data.type === "stop") {
                    this.#stopped = true;
                }
            };
        }

        process(inputs) {
            if (this.#stopped)
                return false;

            const channel = (inputs && inputs[0] && inputs[0][0]) ? inputs[0][0] : null;
            const res = this.#accumulator.push(channel, 128);
            if (res !== null &&
                (res.activity !== this.#last_activity || res.vad !== this.#last_vad)) {
                this.#last_activity = res.activity;
                this.#last_vad = res.vad;
                this.port.postMessage({
                    type: "activity",
                    activity: res.activity,
                    vad: res.vad
                });
            }

            return true;
        }
    }

    registerProcessor(PROCESSOR_NAME, OVAudioActivityProcessor);
}

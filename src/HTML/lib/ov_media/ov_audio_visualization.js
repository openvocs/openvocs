/***
    ------------------------------------------------------------------------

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
    @file           ov_audio_visualization.js

    @ingroup        ov_lib/ov_media

    @brief          visualize an audio stream

    ---------------------------------------------------------------------------
*/

const ANALYSER_FFT_SIZE = 512;

const STYLE_DEFAULT_LINE_WIDTH = 1.5;
const STYLE_DEFAULT_LINE = "#000000";

export default class ov_Audio_Visualization {
    /**
    * @constructor
    * @param {HTMLCanvasElement} element - HTML Canvas Element
    */

    #element;
    #context;
    #waveform_color = STYLE_DEFAULT_LINE;
    #analyser;
    #source;
    #connected = false;
    #raf_id;
    #running = false;

    constructor(element) {
        if (!element || typeof element.getContext !== "function") {
            console.error("(ov) audio vis: no valid canvas DOM element passed in constructor");
            return;
        }

        this.#element = element;
        this.#context = element.getContext("2d");
        this.#context.lineWidth = STYLE_DEFAULT_LINE_WIDTH;
        this.#sync_size();
    }

    #sync_size() {
        if (!this.#element || !this.#context)
            return;
        if (this.#element.offsetWidth > 0 && this.#context.canvas.width !== this.#element.offsetWidth)
            this.#context.canvas.width = this.#element.offsetWidth;
        if (this.#element.offsetHeight > 0 && this.#context.canvas.height !== this.#element.offsetHeight)
            this.#context.canvas.height = this.#element.offsetHeight;
    }

    start(source_node, audio_context) {
        if (!this.#context || !source_node || !audio_context)
            return;

        if (this.#running)
            this.stop();

        if (!this.#analyser) {
            this.#analyser = audio_context.createAnalyser();
            this.#analyser.fftSize = ANALYSER_FFT_SIZE;
        }

        this.#source = source_node;
        if (!this.#connected) {
            this.#source.connect(this.#analyser);
            this.#connected = true;
        }

        let waveform_data = new Uint8Array(ANALYSER_FFT_SIZE);
        this.#running = true;
        this.#draw(waveform_data);
    }

    #draw(waveform_data) {
        if (!this.#running)
            return;

        this.#raf_id = requestAnimationFrame(() => { this.#draw(waveform_data); });

        this.#sync_size();
        this.#context.clearRect(0, 0, this.#context.canvas.width,
            this.#context.canvas.height);

        this.#analyser.getByteTimeDomainData(waveform_data);

        let mid_y = this.#context.canvas.height / 2;
        let draw_step_size_x = this.#context.canvas.width / ANALYSER_FFT_SIZE;
        let current_draw_x = 0;

        this.#context.strokeStyle = this.#waveform_color;

        this.#context.beginPath();
        for (let i = 0; i < ANALYSER_FFT_SIZE; i++) {
            let current_draw_y = (waveform_data[i] / 128.0) * mid_y;

            if (i === 0) {
                this.#context.moveTo(current_draw_x, current_draw_y);
            } else {
                this.#context.lineTo(current_draw_x, current_draw_y);
            }
            current_draw_x += draw_step_size_x;
        }

        this.#context.lineTo(this.#context.canvas.width, mid_y);
        this.#context.stroke();
    }

    stop() {
        this.#running = false;
        if (this.#raf_id !== undefined) {
            cancelAnimationFrame(this.#raf_id);
            this.#raf_id = undefined;
        }
        if (this.#connected && this.#source && this.#analyser) {
            try {
                this.#source.disconnect(this.#analyser);
            } catch (e) { }
            this.#connected = false;
        }
    }

    get running() {
        return this.#running;
    }

    set waveform_color(color) {
        this.#waveform_color = color;
    }
}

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

    ------------------------------------------------------------------------
*//**
    @file           ov_voice_activity_detection.js

    @ingroup        ov_lib/ov_media

    @brief          detect voice activity in audio stream
    	
    ------------------------------------------------------------------------
*/

// DEF POWERLEVEL CALC FOR AUDIO DATA FRAME AS level_calc
function level_calc(audio_frame) {
    if (!audio_frame || audio_frame.length === 0)
        return false;
    const threshold_power_level = -60;  // TODO ENTER CORRECT VALUE AFTER CHECKING THE MIC input
    // CALCULATION OF THE POWER OF THE FRAME IN dB
    let sum_power_level = 0;
    for (let i = 0; i < audio_frame.length; i++) {
        const s = audio_frame[i];
        sum_power_level += (s * s) / audio_frame.length;
    }
    if (sum_power_level <= 0)
        return false;
    const power_level_dB = 10 * Math.log10(sum_power_level);
    return power_level_dB >= threshold_power_level;
}


// DEF. ZEROCROSSING AS ZC
function zc(audio_frame) {
    if (!audio_frame || audio_frame.length < 2)
        return false;
    const threshold_zc = 2000;
    let zc_count = 0;
    for (let idx = 1; idx < audio_frame.length; idx++) {
        if ((audio_frame[idx] >= 0 && audio_frame[idx - 1] < 0) ||
            (audio_frame[idx] < 0 && audio_frame[idx - 1] >= 0)) {
            zc_count++;
        }
    }
    return zc_count <= threshold_zc;
}

// DEF. FUNCTION FOR VAD DECISION
export function process_audio_buffer(microphone_output_buffer) { // invoked by event loop
    if (!microphone_output_buffer || microphone_output_buffer.length < 2)
        return false;

    // VAD FEATURE CALCULATION:
    let vad_zc = zc(microphone_output_buffer);
    let vad_power_level = level_calc(microphone_output_buffer);

    // VAD SPEECH / NOISE
    return vad_zc && vad_power_level;
}
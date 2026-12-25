# Interoperability of `ov_mp3` and `ov_amr_wb`

Both codecs are implementations of openvocs. Their unit tests run the own
encoder against the own decoder, which does not show that anybody else reads
these streams. `test/conformance/run.sh mp3 amr_wb` (part of
`scripts/ci.sh conformance`) runs them against other implementations, in both
directions:

| codec | other encoder | other decoder | how |
|---|---|---|---|
| `ov_mp3` | lame | mpg123 | programs |
| `ov_amr_wb` | vo-amrwbenc | opencore-amrwb | libraries (pkg-config), linked to `ov_codec_interop` |

If the other implementation is not installed the codec is skipped: the run says
so and names what was not compared. With `CONFORM_REQUIRE_CODECS=1` (set by the
job `conformance` of `.gitlab-ci.yml`) skipping fails. The packages are
installed by `scripts/ci_packages.sh all` on Debian and Ubuntu. For openSUSE
there is no `all`, the codecs are not tested there.

The signals are created by `ov_codec_interop signal`, 4 s each: `speech` (the
recordings of `test/audio_samples` at the sample rate of the case), `tones`
(400 Hz, 1 kHz and 0.31 of the sample rate), `sweep` (a sine from 50 Hz to 0.45
of the sample rate), `noise` (white, -20 dB) and `pauses` (speech and silence in
turn, for DTX).

## Results

Measured on arm64 macOS with lame 4.1, mpg123 1.34.1, opencore-amrwb 0.1.6 and
vo-amrwbenc 0.1.3. The CI runs the tests with lame 3.100 of Ubuntu 24.04: its
numbers of the MP3 encoder against lame differ. Each run writes its numbers for each case to
`build/conformance/codec_mp3.txt` and `codec_amr_wb.txt`.

| | cases | passed | known failures | next to the limit, or on either side of it (1) |
|---|---:|---:|---:|---:|
| MP3: lame to `ov_mp3` (decoder) | 114 | 111 | 3 | |
| MP3: `ov_mp3` to mpg123 (encoder) | 120 | 87 | 9 | 24 |
| AMR-WB, both directions for each case | 48 | 39 | 9 | |

### MP3 decoder: lame encodes, `ov_mp3` decodes, compared with mpg123

Limit: RMS of the difference to mpg123 (which writes floating point) of at most
0.41 steps of 16 bit, no difference above 2 steps, the same number of samples,
no frame refused. ISO/IEC 11172-4 calls a decoder fully accurate with an RMS
below 2^-15 / sqrt(12) of full scale (0.289 steps) and no difference above
2^-14 (2 steps); rounding to 16 bit as `ov_mp3` does is 0.289 steps by itself,
both together 0.41.

Measured for all 111 cases which pass: **RMS 0.248 to 0.282 steps, highest
difference 0.5 steps**: the difference is the rounding to 16 bit.

Covered: all 9 sample rates (MPEG 1, 2 and 2.5), mono, stereo, joint stereo
(MS), forced MS, dual channel, constant bit rates from the lowest to the
highest one, VBR (`-V 0` to `-V 9`), ABR, with and without bit reservoir, long
and short blocks (`--allshort`, `--noshort`), with CRC (`-p`), with the Info
frame of lame.

Not covered, as lame does not write it: intensity stereo, mixed blocks. Not
checked: the CRC of a frame (it is skipped, not verified).

Known failures: the 3 cases with the free format, which `ov_mp3` does not
support (`ov_mp3_frame.h`).

### MP3 encoder: `ov_mp3` encodes, mpg123 decodes

For each of the 120 cases (9 sample rates, mono and stereo, 8 to 320 kbit/s):

- mpg123 decodes without complaint and gives the samples of each frame,
- mpg123 and the decoder of `ov_mp3` decode the stream alike (limit as above):
  **RMS 0.242 to 0.284 steps, highest difference 0.5 steps**,
- what mpg123 decodes is late by the 1057 samples `ov_mp3_encoder.h` tells.

These hold for all 120 cases, and fail a case whatever is listed as known.

How close the decoded signal is to the input is a matter of the quality of the
encoder, not of interoperability. It is compared with lame for the same input
and bit rate: the SNR shall be no more than 6 dB below the one of lame (twice
the amplitude of the error). lame lowers the level by 5 % at most bit rates,
its SNR is the one with the gain which fits best. As the result of lame depends
on its version, a case within 2 dB of this limit is reported as `margin` and
neither fails nor passes: a case fails from 8 dB below lame on. A case which
lies further from the limit with one version of lame than the margin, but on
the other side with another, is listed in `known_failures_codec.txt` with a
reason starting with `lame-dependent`: it is reported as `varies` and neither
fails nor counts as fixed (lame 4.1 on macOS and lame 3.100 of Ubuntu 24.04
differ by up to 7 dB for tones). The SNR of `ov_mp3` itself does not depend on lame, and
is in the list: a listed case which passes counts as fixed, and has to be removed from
the list, only if this SNR is better than the one there by 0.5 dB or more.

SNR in dB for speech, `ov_mp3` / lame:

| Hz | mono, kbit/s | | | | stereo, kbit/s | | | |
|---|---|---|---|---|---|---|---|---|
| 32000 | 32: 16.0 / 18.7 | 64: 22.4 / 21.6 | 128: 33.4 / 23.8 | 320: 47.9 / 36.8 | 64: 13.7 / 15.7 | 128: 20.7 / 18.8 | 192: 27.0 / 26.8 | 320: 37.4 / 35.1 |
| 44100 | 32: 14.6 / 18.0 | 64: 22.2 / 20.6 | 128: 31.3 / 23.5 | 320: 44.5 / 38.0 | 64: 12.1 / 15.8 | 128: 19.8 / 17.7 | 192: 24.8 / 24.0 | 320: 31.3 / 31.6 |
| 48000 | 32: 14.5 / 18.4 | 64: 22.2 / 20.6 | 128: 31.0 / 24.0 | 320: 42.4 / 37.4 | 64: 11.9 / 16.4 | 128: 19.4 / 17.9 | 192: 24.4 / 24.1 | 320: 30.5 / 31.3 |
| 16000 | 8: 2.9 / 10.1 | 32: 17.9 / 19.2 | 64: 31.2 / 21.8 | 160: 46.3 / 27.5 | 16: 4.1 / 11.4 | 64: 19.4 / 21.0 | 96: 26.1 / 22.8 | 160: 37.1 / 26.3 |
| 22050 | 8: 1.9 / 8.9 | 32: 14.5 / 18.3 | 64: 25.8 / 21.4 | 160: 46.6 / 26.2 | 16: 3.4 / 9.8 | 64: 15.8 / 18.5 | 96: 21.9 / 20.3 | 160: 29.8 / 23.7 |
| 24000 | 8: 1.0 / 8.5 | 32: 16.5 / 18.3 | 64: 24.4 / 22.0 | 160: 44.3 / 26.9 | 16: 2.9 / 9.3 | 64: 15.0 / 18.0 | 96: 20.4 / 19.1 | 160: 28.2 / 23.0 |
| 8000 | 8: 7.1 / 12.7 | 24: 19.4 / 19.3 | 64: 40.3 / 20.9 | | 16: 9.2 / 14.6 | 32: 16.1 / 19.9 | 64: 26.5 / 23.7 | |
| 11025 | 8: 5.0 / 11.3 | 24: 16.4 / 18.5 | 64: 36.2 / 23.1 | | 16: 5.2 / 13.1 | 32: 13.8 / 17.9 | 64: 21.2 / 21.9 | |
| 12000 | 8: 3.9 / 11.1 | 24: 16.8 / 18.7 | 64: 35.2 / 22.5 | | 16: 5.4 / 12.9 | 32: 13.4 / 17.9 | 64: 21.5 / 22.0 | |

What this shows, besides the streams being read:

- From 48 kbit/s for each channel on the SNR of `ov_mp3` is the one of lame or
  higher (at most 0.8 dB lower: stereo at 320 kbit/s).
- Below it is not: at 8 kbit/s for each channel 5.4 to 8.0 dB below lame, at
  16 kbit/s 3.8 to 4.5 dB, at 32 kbit/s between 4.4 dB below and 2.8 dB above.
  15 of the 23 cases next to the limit are these (the others are 7 tones and a sweep). The
  encoder has no bit reservoir and keeps a wider band than lame at these bit
  rates.
- Known failures of the encoder (12): it cuts off above 3500 Hz + 140 Hz for each
  kbit/s of a channel, a tone or a sweep above that is lost (8 cases); lame codes
  stationary tones with 42 to 57 dB, `ov_mp3` with 36 to 49 dB (4 cases, 2 of which
  fail with some versions of lame only; with lame 4.1 one of the 4 fails).
  The numbers of each case are in `known_failures_codec.txt`.

### AMR-WB

`ov_amr_wb` computes with floating point, opencore-amrwb is the fixed point
code of 3GPP (TS 26.173): they cannot be the same bit by bit, and are not.
vo-amrwbenc is the fixed point encoder. Each case encodes with both encoders
and decodes both streams with both decoders. opencore-amrwb reports no errors,
so "decodes without error" cannot be asked from it: its output is compared
instead.

All 9 modes, each with speech, tones, sweep and noise, and with DTX (`pauses`);
and the mode changing every 5 frames, with and without DTX.

**Decoders**, for the stream of vo-amrwbenc and for the one of `ov_amr_wb`:
limit SNR and segmental SNR of `ov_amr_wb` against opencore-amrwb of 30 dB. The
codec itself is 5 to 10 dB close to its input, 30 dB is 20 dB below that. A
stream which is read in another way does not get there, as the adaptive
codebook carries an error on.

| signal | SNR in dB, the modes 0 to 8 | segmental SNR |
|---|---|---|
| speech | 39.8 to 41.3 | 37.6 to 38.8 |
| tones | 37.3 to 39.2 | 37.4 to 39.5 |
| noise | 42.8 to 54.9 | 43.6 to 54.9 |
| pauses (DTX) | 39.9 to 42.1 | 37.6 to 38.4 |
| changing modes | 39.8 to 40.3 | 37.3 to 38.1 |
| sweep (known failures) | 26.0 to 28.3 | 33.1 to 35.3 |

With DTX there are frames with comfort noise (SID) and without data. The level
of each frame of 20 ms differs between the decoders by 0.09 to 0.14 dB on
average, 0.65 dB at most (limits: 1 dB, 3 dB).

**Encoders**, both decoded by opencore-amrwb: limit SNR and segmental SNR
against the input no more than 1 dB below vo-amrwbenc, which is what the next
lower mode loses at most. The delay is 95 samples for both.

| signal | SNR in dB, `ov_amr_wb` minus vo-amrwbenc | segmental SNR |
|---|---|---|
| speech | -0.21 to +0.03 | -0.13 to 0.00 |
| tones | -0.19 to +0.06 | -0.18 to +0.07 |
| noise | -0.02 to +0.02 | -0.02 to +0.02 |
| sweep (known failures from mode 5 on) | -0.09 to 0.00 | -1.21 to +0.05 |

With DTX, 200 frames: `ov_amr_wb` sends 112 frames of speech, 13 SID and 75
without data, vo-amrwbenc 108, 14 and 78. Decoded, the level of a frame differs
by 0.28 to 0.41 dB on average, 4.3 dB at most, no frame by more than 6 dB
(limits: 1 dB on average, no frame above 6 dB, which would be speech which is
cut off or noise within a pause).

Known failures: the 9 cases with the sweep, a sine of high level whose
frequency rises. The decoders differ by an SNR of 26.0 to 28.3 dB. The filter
of a single sine has poles next to the unit circle, where the 16 bit of the
coefficients of the fixed point decoder matter: `ov_amr_wb` with its own
coefficients rounded to 16 bit differs from itself by 28.7 dB for this signal
(speech: 50.0 dB). This explains the size of the difference, it was not shown
to be its only cause.

Found by these tests and fixed: the decoder of 3GPP limits the gain of the
noise of the high band (6.4 to 7 kHz), `ov_amr_wb` did not. For loud signals
without tilt its high band was 3 dB louder than the one of opencore-amrwb (white
noise: SNR of the decoders 11.8 to 23.1 dB, now 42.8 to 54.9 dB). See
`NOISE_GAIN_MAX` of `ov_amr_wb_output.c` and `ov_amr_wb_output_test.c`.

## Files

| file | purpose |
|---|---|
| `ov_codec_interop.c` | runs the codecs of openvocs and of the AMR-WB libraries on files, creates the signals, compares PCM |
| `codec_interop.py` | the cases and their limits |
| `known_failures_codec.txt` | cases which fail, with what was measured |

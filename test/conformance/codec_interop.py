#!/usr/bin/env python3
#
#       ------------------------------------------------------------------------
#
#       Copyright 2026 German Aerospace Center DLR e.V. (GSOC)
#
#       Licensed under the Apache License, Version 2.0 (the "License");
#       you may not use this file except in compliance with the License.
#       You may obtain a copy of the License at
#
#               http://www.apache.org/licenses/LICENSE-2.0
#
#       Unless required by applicable law or agreed to in writing, software
#       distributed under the License is distributed on an "AS IS" BASIS,
#       WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#       See the License for the specific language governing permissions and
#       limitations under the License.
#
#       This file is part of the openvocs project. http://openvocs.org
#
#       ------------------------------------------------------------------------
#
#       Interoperability of ov_mp3 and ov_amr_wb with other implementations,
#       in both directions:
#
#       codec_interop.py mp3|amr_wb <driver> <audio samples> <work dir>
#                        <known failures> [<table>]
#
#       mp3     ov_mp3 against lame (encoder) and mpg123 (decoder), both are
#               programs
#       amr_wb  ov_amr_wb against vo-amrwbenc (encoder) and opencore-amrwb
#               (decoder), both are linked to the driver ov_codec_interop
#
#       Prints what was measured for each case, and writes it to <table> as
#       well. Exit 1 if a case fails which is not listed as known, or if a
#       listed case passes. A crash, or a report of a sanitizer, fails
#       whatever is listed. The SNR of the MP3 encoder is compared with the
#       one of lame, which depends on the version of lame: a result next to
#       that limit is `margin`, which neither fails nor passes. A listed
#       case whose reason starts with `lame-dependent` passes with one
#       version of lame and fails with another: it is `varies` and neither
#       fails nor counts as fixed, unless it crashes. So is each listed case
#       of the encoder which passes while the SNR of ov_mp3 is still the one
#       of the list: only lame got worse. With a better one it is fixed.
#
#       codec_interop.py --self-test    how results are judged
#
#       If the other implementation is not there the cases are skipped, which
#       is said: exit 0, or 1 if CONFORM_REQUIRE_CODECS is 1 (as it is in the
#       CI, where skipping would hide that nothing was tested).
#
#       The limits, and why they are what they are, are in README_codecs.md.
#
#       ------------------------------------------------------------------------

import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

SANITIZER_MARKERS = ("AddressSanitizer", "LeakSanitizer",
                     "UndefinedBehaviorSanitizer", "runtime error:")

# ------------------------------------------------------------------ limits --

# A decoder against another decoder of the same MP3 stream, in steps of 16
# bit. ISO/IEC 11172-4 calls a decoder fully accurate if the RMS of the
# difference to the reference is below 2^-15 / sqrt(12) of full scale, which
# is 0.289 steps, and no difference is above 2^-14, 2 steps. ov_mp3 rounds to
# 16 bit, which is an error of 0.289 steps RMS by itself: both together are
# sqrt(2) * 0.289 = 0.41.
MP3_DECODER_RMS = 0.41
MP3_DECODER_MAX = 2.0

# What the encoder of ov_mp3 delays, with the 529 samples of a decoder
# (ov_mp3_encoder.h)
MP3_ENCODER_LAG = 1057

# What lame delays (576 samples, without the gapless information of -t) with
# the 529 samples of mpg123, at any rate, bit rate and mode: an impulse
# through lame --resample <rate> -t --cbr and mpg123. Taken for a periodic
# signal, whose delay cannot be measured (find_lag of ov_codec_interop picks
# a period off by chance, and the limit of the case swings by 30 dB).
LAME_LAG = 1105

# The encoder of ov_mp3 against lame with the same input, sample rate, bit
# rate and decoder: SNR of what was decoded against the input. The SNR is not
# what an MP3 encoder optimises, so the encoders may differ: 6 dB is twice
# the amplitude of the error. There is no limit which does not depend on
# lame: what an encoder can keep of a waveform depends on the signal and the
# bit rate.
#
# lame lowers the level by 5 % at most bit rates, which alone would be an
# SNR of 26 dB: its SNR is the one with the gain which fits best (gsnr of
# ov_codec_interop). The SNR of ov_mp3 is taken as it is.
MP3_ENCODER_BELOW_LAME = 6.0

# What lame reaches differs with its version and the machine, and at low bit
# rates ov_mp3 is right at this limit (5 to 8 dB below lame): a result
# within 2 dB of the limit is reported as `margin`. It does not fail, and if
# it is listed as known it does not count as fixed. So a case fails with more
# than 8 dB below lame, and has to be removed from the list with less than
# 4 dB.
MP3_ENCODER_MARGIN = 2.0

# A decoder against another decoder of the same AMR-WB stream. ov_amr_wb
# computes with floating point, opencore-amrwb is the fixed point code of
# 3GPP: they cannot be the same bit by bit. What the codec itself adds is
# 5 to 10 dB below the signal (SNR against the input, see the table), with
# 30 dB the difference of the decoders is 20 dB below that. A stream read in
# another way (index, order of bits) does not get there: the adaptive
# codebook carries each error on.
AMR_DECODER_SNR = 30.0

# The encoder of ov_amr_wb against vo-amrwbenc with the same input, mode
# and decoder: SNR and segmental SNR against the input. 1 dB is what the
# next lower mode loses at most (6.60 against 8.85 kbit/s).
AMR_ENCODER_BELOW_REF = 1.0

# Comfort noise is random: only its level is compared, for each frame of
# 20 ms. 1 dB is about what is heard as a difference of loudness. A single
# frame may differ by 3 dB (decoders), where speech starts and ends.
AMR_LEVEL_MEAN = 1.0
AMR_DECODER_LEVEL_MAX = 3.0

# ------------------------------------------------------------------- tools --


class Failed(Exception):
    pass


class Crashed(Failed):
    """Fails whatever is listed as known"""


class Marginal(Failed):
    pass


def run(cmd, stdout_path=None, timeout=120):
    """Returns stdout (text) and stderr. A crash or a sanitizer report fails
    the case, however it is listed."""
    out = open(stdout_path, "wb") if stdout_path else subprocess.PIPE
    try:
        p = subprocess.run(cmd, stdout=out, stderr=subprocess.PIPE,
                           timeout=timeout)
    except subprocess.TimeoutExpired:
        raise Crashed(f"timeout: {' '.join(cmd)}")
    finally:
        if stdout_path:
            out.close()
    stderr = p.stderr.decode(errors="replace").strip()
    if p.returncode < 0 or p.returncode == 42 or \
            any(m in stderr for m in SANITIZER_MARKERS):
        raise Crashed(f"CRASH/SANITIZER (rc={p.returncode}): {stderr[:300]}")
    stdout = "" if stdout_path else p.stdout.decode(errors="replace")
    return p.returncode, stdout, stderr


def numbers(text):
    """'frames 12 snr 3.5' -> {'frames': 12.0, 'snr': 3.5}"""
    words = text.split()
    return {k: float(v) for k, v in zip(words[0::2], words[1::2])}


class Tools:

    def __init__(self, driver, audio, work):
        self.driver = driver
        self.audio = audio
        self.work = work
        self.signals = {}

    def drv(self, *args):
        rc, out, err = run([self.driver] + [str(a) for a in args])
        if rc != 0:
            raise Failed(f"{args[0]} failed: {out.strip()} {err[:200]}")
        return numbers(out)

    def signal(self, kind, rate, channels):
        """The file with this signal, created once (before the cases run)"""
        key = (kind, rate, channels)
        if key not in self.signals:
            path = os.path.join(self.work, f"{kind}_{rate}_{channels}.raw")
            wavs = [os.path.join(self.audio, w)
                    for w in ("s01.wav", "s02.wav")[:channels]]
            self.drv("signal", kind, rate, channels, *wavs, path)
            self.signals[key] = path
        return self.signals[key]

    def compare(self, ref, test, channels, lag, rate):
        return self.drv("compare", ref, test, channels, lag, rate)

    def mpg123(self, mp3, out, extra=()):
        """Decodes without rounding (.f32). Returns its complaints."""
        rc, _, err = run(["mpg123", "--no-gapless", "-e", "f32", *extra,
                          "-s", mp3], stdout_path=out)
        if rc != 0:
            raise Failed(f"mpg123 failed ({rc}): {err[-200:]}")
        bad = [line for line in err.splitlines()
               if re.search(r"error|warning|illegal|resync|skipp|invalid|"
                            r"cannot|can't|big.?values|part2_3", line, re.I)]
        return bad

    def lame(self, pcm, mp3, rate, channels, options):
        order = "--little-endian" if sys.byteorder == "little" \
            else "--big-endian"
        mode = [] if channels == 2 else ["-m", "m"]
        cmd = ["lame", "--quiet", "-r", "-s", str(rate / 1000.0), "--signed",
               order, "--bitwidth", "16", "--resample", str(rate / 1000.0),
               *mode, *options, pcm, mp3]
        rc, out, err = run(cmd)
        if rc != 0:
            raise Failed(f"lame failed ({rc}): {err[-200:]}")


# --------------------------------------------------------------------- MP3 --

MPEG1 = (32000, 44100, 48000)
MPEG2 = (16000, 22050, 24000)
MPEG25 = (8000, 11025, 12000)


def frame_samples(rate):
    return 1152 if rate >= 32000 else 576


def mp3_encoder_case(t, name, rate, channels, kbps, kind):
    """ov_mp3 encodes, mpg123 decodes"""
    base = os.path.join(t.work, name)
    pcm = t.signal(kind, rate, channels)

    # What mpg123 makes of the stream is no matter of quality: these checks
    # fail whatever is listed as known (Crashed)
    enc = t.drv("mp3-encode", rate, channels, kbps, pcm, base + ".mp3")
    bad = t.mpg123(base + ".mp3", base + ".mpg123.f32")
    if bad:
        raise Crashed(f"mpg123 complains: {bad[0][:200]}")

    expected = int(enc["frames"]) * frame_samples(rate) * channels * 4
    size = os.path.getsize(base + ".mpg123.f32")
    if size != expected:
        raise Crashed(f"mpg123 decoded {size} octets of {expected}")

    # mpg123 and the decoder of ov_mp3 read the stream in the same way
    t.drv("mp3-decode", base + ".mp3", base + ".ov.raw")
    own = t.compare(base + ".mpg123.f32", base + ".ov.raw", channels, 0, rate)

    # what mpg123 decoded against the input
    src = t.compare(pcm, base + ".mpg123.f32", channels, MP3_ENCODER_LAG, rate)
    lag = MP3_ENCODER_LAG
    if kind == "speech":
        # (not periodic: the delay can be measured)
        lag = int(t.compare(pcm, base + ".mpg123.f32", channels, "auto",
                            rate)["lag"])

    # the same with lame as encoder
    t.lame(pcm, base + ".lame.mp3", rate, channels,
           ["-t", "--cbr", "-b", str(kbps)])
    t.mpg123(base + ".lame.mp3", base + ".lame.f32")
    lame = t.compare(pcm, base + ".lame.f32", channels,
                     "auto" if kind == "speech" else LAME_LAG, rate)

    floor = lame["gsnr"] - MP3_ENCODER_BELOW_LAME

    measured = (f"frames {int(enc['frames'])} lag {lag} "
                f"snr {src['snr']:.2f} segsnr {src['segsnr']:.2f} "
                f"gain {src['gain']:.3f} "
                f"(lame {lame['gsnr']:.2f} with its gain {lame['gain']:.3f}, "
                f"limit {floor:.2f}) "
                f"own decoder rms {own['rms']:.3f} max {own['max']:.1f}")

    if own["rms"] > MP3_DECODER_RMS or own["max"] > MP3_DECODER_MAX:
        raise Crashed("mpg123 and ov_mp3 decode it differently: " + measured)
    if lag != MP3_ENCODER_LAG:
        raise Crashed(f"delay is not {MP3_ENCODER_LAG}: " + measured)
    if abs(src["snr"] - floor) < MP3_ENCODER_MARGIN:
        raise Marginal("SNR next to the limit: " + measured)
    if src["snr"] < floor:
        raise Failed("SNR below the limit: " + measured)
    return measured


def mp3_decoder_case(t, name, rate, channels, kind, options, mpg123=()):
    """lame encodes, ov_mp3 decodes: compared with mpg123"""
    base = os.path.join(t.work, name)
    pcm = t.signal(kind, rate, channels)

    t.lame(pcm, base + ".mp3", rate, channels, options)
    bad = t.mpg123(base + ".mp3", base + ".mpg123.f32", mpg123)
    if bad:
        raise Failed(f"mpg123 complains: {bad[0][:200]}")

    rc, out, err = run([t.driver, "mp3-decode", base + ".mp3",
                        base + ".ov.raw"])
    dec = numbers(out)
    if rc != 0:
        raise Failed(f"ov_mp3 refuses frames: {out.strip()} {err[:100]}")
    if dec["rate"] != rate or dec["channels"] != channels:
        raise Failed(f"ov_mp3 reads another format: {out.strip()}")

    if os.path.getsize(base + ".mpg123.f32") != \
            2 * os.path.getsize(base + ".ov.raw"):
        raise Failed("mpg123 decoded another number of samples: "
                     f"{os.path.getsize(base + '.mpg123.f32') // 4} values, "
                     f"ov_mp3 {os.path.getsize(base + '.ov.raw') // 2}")

    diff = t.compare(base + ".mpg123.f32", base + ".ov.raw", channels, 0, rate)
    measured = (f"frames {int(dec['frames'])} rms {diff['rms']:.3f} "
                f"max {diff['max']:.1f} snr {diff['snr']:.2f}")

    if diff["rms"] > MP3_DECODER_RMS or diff["max"] > MP3_DECODER_MAX:
        raise Failed("differs from mpg123: " + measured)
    return measured


def mp3_cases(t):

    cases = []

    def enc(rate, channels, kbps, kind):
        name = f"mp3.enc.{rate}.{channels}ch.{kbps}k.{kind}"
        t.signal(kind, rate, channels)
        cases.append((name, lambda: mp3_encoder_case(
            t, name, rate, channels, kbps, kind)))

    def dec(rate, channels, kind, tag, options, mpg123=()):
        name = f"mp3.dec.{rate}.{channels}ch.{kind}.{tag}"
        t.signal(kind, rate, channels)
        cases.append((name, lambda: mp3_decoder_case(
            t, name, rate, channels, kind, options, mpg123)))

    # The encoder: each sample rate with low, medium and high bit rates.
    # Below 16000 Hz it encodes 64 kbit/s at most.
    for rates, mono, stereo, medium in (
            (MPEG1, (32, 64, 128, 320), (64, 128, 192, 320), (64, 128)),
            (MPEG2, (8, 32, 64, 160), (16, 64, 96, 160), (32, 64)),
            (MPEG25, (8, 24, 64), (16, 32, 64), (24, 32))):
        for rate in rates:
            for kbps in mono:
                enc(rate, 1, kbps, "speech")
            for kbps in stereo:
                enc(rate, 2, kbps, "speech")
            for kind in ("tones", "sweep", "noise"):
                enc(rate, 1, medium[0], kind)
                enc(rate, 2, medium[1], kind)

    # The decoder: what lame writes by default (joint stereo, bit reservoir,
    # long and short blocks) at each sample rate
    for rates, kbps in ((MPEG1, 128), (MPEG2, 64), (MPEG25, 32)):
        for rate in rates:
            cbr = ["-t", "--cbr", "-b", str(kbps)]
            dec(rate, 2, "speech", f"cbr{kbps}", cbr)
            dec(rate, 1, "speech", f"cbr{kbps // 2}",
                ["-t", "--cbr", "-b", str(kbps // 2)])
            for kind in ("tones", "sweep", "noise"):
                dec(rate, 2, kind, f"cbr{kbps}", cbr)
            dec(rate, 2, "speech", "vbr4", ["-t", "-V", "4"])
            dec(rate, 2, "speech", "allshort", cbr + ["--allshort"])

    # and the other ways to write a stream
    for rate, low, high in ((44100, 32, 320), (22050, 8, 160), (8000, 8, 64)):
        mid = {44100: 128, 22050: 64, 8000: 32}[rate]
        cbr = ["-t", "--cbr", "-b", str(mid)]
        dec(rate, 2, "speech", f"cbr{low}", ["-t", "--cbr", "-b", str(low)])
        dec(rate, 2, "speech", f"cbr{high}", ["-t", "--cbr", "-b", str(high)])
        dec(rate, 2, "noise", f"cbr{low}", ["-t", "--cbr", "-b", str(low)])
        dec(rate, 2, "noise", f"cbr{high}", ["-t", "--cbr", "-b", str(high)])
        dec(rate, 2, "speech", "stereo", cbr + ["-m", "s"])
        dec(rate, 2, "speech", "forced_ms", cbr + ["-m", "f"])
        dec(rate, 2, "speech", "dual", cbr + ["-m", "d"])
        dec(rate, 2, "speech", "nores", cbr + ["--nores"])
        dec(rate, 2, "speech", "noshort", cbr + ["--noshort"])
        dec(rate, 2, "speech", "crc", cbr + ["-p"])
        dec(rate, 2, "speech", "vbr0", ["-t", "-V", "0"])
        dec(rate, 2, "speech", "vbr9", ["-t", "-V", "9"])
        dec(rate, 2, "noise", "vbr2", ["-t", "-V", "2"])
        dec(rate, 2, "speech", "abr", ["-t", "--abr", str(mid)])
        dec(rate, 1, "sweep", "vbr2", ["-t", "-V", "2"])
        # with the frame of lame which holds no audio (Info / Xing):
        # decoded as the frame it is, as by a decoder which does not know it
        dec(rate, 2, "speech", "infoframe", ["--cbr", "-b", str(mid)],
            ("--no-infoframe",))
        # no bit rate in the header
        dec(rate, 2, "speech", "freeformat",
            ["-t", "--freeformat", "-b", str(mid)])

    return cases


def mp3_missing():
    return [tool for tool in ("lame", "mpg123") if not shutil.which(tool)]


# ------------------------------------------------------------------ AMR-WB --

AMR_KINDS = ("speech", "tones", "sweep", "noise")


def amr_streams(t, base, mode, dtx, pcm):
    """Both encoders, each stream through both decoders"""
    counts = {}
    for enc in ("ov", "ref"):
        counts[enc] = t.drv("amr-encode", enc, mode, dtx, pcm,
                            f"{base}.{enc}.amr")
        for dec in ("ov", "ref"):
            frames = t.drv("amr-decode", dec, f"{base}.{enc}.amr",
                           f"{base}.{enc}.{dec}.raw")["frames"]
            if frames != counts[enc]["frames"]:
                raise Failed(f"decoder {dec} decoded {int(frames)} frames of "
                             f"the encoder {enc}")
    return counts


def amr_case(t, name, mode, kind):
    """Without DTX: all frames are speech frames of the mode"""
    base = os.path.join(t.work, name)
    pcm = t.signal(kind, 16000, 1)
    amr_streams(t, base, mode, 0, pcm)

    # the decoders against each other, for the stream of either encoder
    dec_own = t.compare(f"{base}.ov.ref.raw", f"{base}.ov.ov.raw", 1, 0, 16000)
    dec_ref = t.compare(f"{base}.ref.ref.raw", f"{base}.ref.ov.raw", 1, 0,
                        16000)

    # the encoders against each other, both decoded by opencore-amrwb. The
    # delay is the one of the reference: not measured again, as for tones it
    # cannot be.
    ref = t.compare(pcm, f"{base}.ref.ref.raw", 1, AMR_LAG, 16000)
    own = t.compare(pcm, f"{base}.ov.ref.raw", 1, AMR_LAG, 16000)

    measured = (f"decoders: snr {dec_ref['snr']:.2f} "
                f"segsnr {dec_ref['segsnr']:.2f} (stream of vo-amrwbenc), "
                f"{dec_own['snr']:.2f} {dec_own['segsnr']:.2f} (of ov_amr_wb)"
                f"; encoders: snr {own['snr']:.2f} segsnr {own['segsnr']:.2f}"
                f" (vo-amrwbenc {ref['snr']:.2f} {ref['segsnr']:.2f})")

    for what, d in (("vo-amrwbenc", dec_ref), ("ov_amr_wb", dec_own)):
        if d["snr"] < AMR_DECODER_SNR or d["segsnr"] < AMR_DECODER_SNR:
            raise Failed(f"decoders differ for the stream of {what}: "
                         + measured)

    if own["snr"] < ref["snr"] - AMR_ENCODER_BELOW_REF or \
            own["segsnr"] < ref["segsnr"] - AMR_ENCODER_BELOW_REF:
        raise Failed("encoder below vo-amrwbenc: " + measured)
    return measured


# Delay of AMR-WB at 16 kHz, measured with vo-amrwbenc and opencore-amrwb
# (amr_lag_case checks it for both encoders)
AMR_LAG = 95


def amr_lag_case(t, name):
    base = os.path.join(t.work, name)
    pcm = t.signal("speech", 16000, 1)
    amr_streams(t, base, 8, 0, pcm)
    ref = int(t.compare(pcm, f"{base}.ref.ref.raw", 1, "auto", 16000)["lag"])
    own = int(t.compare(pcm, f"{base}.ov.ref.raw", 1, "auto", 16000)["lag"])
    dec = int(t.compare(pcm, f"{base}.ref.ov.raw", 1, "auto", 16000)["lag"])
    measured = (f"delay in samples: vo-amrwbenc to opencore-amrwb {ref}, "
                f"ov_amr_wb to opencore-amrwb {own}, "
                f"vo-amrwbenc to ov_amr_wb {dec}")
    if (ref, own, dec) != (AMR_LAG, AMR_LAG, AMR_LAG):
        raise Failed(f"not {AMR_LAG}: " + measured)
    return measured


def amr_dtx_case(t, name, mode):
    """With DTX: speech and pauses of 1 s each"""
    base = os.path.join(t.work, name)
    pcm = t.signal("pauses", 16000, 1)
    counts = amr_streams(t, base, mode, 1, pcm)

    own, ref = counts["ov"], counts["ref"]
    measured = (f"frames speech/SID/no data: {int(own['speech'])}/"
                f"{int(own['sid'])}/{int(own['no_data'])} "
                f"(vo-amrwbenc {int(ref['speech'])}/{int(ref['sid'])}/"
                f"{int(ref['no_data'])})")

    for what, c in (("ov_amr_wb", own), ("vo-amrwbenc", ref)):
        if c["sid"] < 1 or c["no_data"] < 1 or c["speech"] < 1:
            raise Failed(f"{what} wrote no comfort noise: " + measured)

    # the decoders: the speech as without DTX, the level everywhere
    for enc, what in (("ref", "vo-amrwbenc"), ("ov", "ov_amr_wb")):
        snr = t.compare(f"{base}.{enc}.ref.raw", f"{base}.{enc}.ov.raw", 1, 0,
                        16000)
        lev = t.drv("levels", f"{base}.{enc}.ref.raw", f"{base}.{enc}.ov.raw",
                    16000)
        measured += (f"; decoders, stream of {what}: snr {snr['snr']:.2f} "
                     f"segsnr {snr['segsnr']:.2f} level mean "
                     f"{lev['mean']:.2f} max {lev['max']:.2f} dB")
        if snr["snr"] < AMR_DECODER_SNR or snr["segsnr"] < AMR_DECODER_SNR \
                or lev["mean"] > AMR_LEVEL_MEAN \
                or lev["max"] > AMR_DECODER_LEVEL_MAX:
            raise Failed(f"decoders differ for the stream of {what}: "
                         + measured)

    # the encoders, both decoded by opencore-amrwb. Their detectors of
    # speech need not decide alike for each frame, but a frame of speech
    # which is lost, or noise instead of a pause, is more than 6 dB.
    lev = t.drv("levels", f"{base}.ref.ref.raw", f"{base}.ov.ref.raw", 16000)
    measured += (f"; encoders: level mean {lev['mean']:.2f} max "
                 f"{lev['max']:.2f} dB, {int(lev['above'])} frames above 6 dB")
    if lev["mean"] > AMR_LEVEL_MEAN or lev["above"] > 0:
        raise Failed("encoder differs from vo-amrwbenc: " + measured)
    return measured


def amr_switch_case(t, name, dtx):
    """The mode changes every 5 frames"""
    base = os.path.join(t.work, name)
    pcm = t.signal("pauses" if dtx else "speech", 16000, 1)
    amr_streams(t, base, "all", dtx, pcm)

    measured = "decoders:"
    for enc, what in (("ref", "vo-amrwbenc"), ("ov", "ov_amr_wb")):
        d = t.compare(f"{base}.{enc}.ref.raw", f"{base}.{enc}.ov.raw", 1, 0,
                      16000)
        measured += (f" snr {d['snr']:.2f} segsnr {d['segsnr']:.2f} "
                     f"(stream of {what})")
        if d["snr"] < AMR_DECODER_SNR or d["segsnr"] < AMR_DECODER_SNR:
            raise Failed(f"decoders differ for the stream of {what}: "
                         + measured)
    return measured


def amr_cases(t):

    cases = []

    def add(name, function):
        cases.append((name, function))

    t.signal("pauses", 16000, 1)
    for kind in AMR_KINDS:
        t.signal(kind, 16000, 1)

    add("amr_wb.delay", lambda: amr_lag_case(t, "amr_wb.delay"))

    for mode in range(9):
        for kind in AMR_KINDS:
            name = f"amr_wb.mode{mode}.{kind}"
            add(name, lambda name=name, mode=mode, kind=kind: amr_case(
                t, name, mode, kind))
        name = f"amr_wb.mode{mode}.dtx"
        add(name, lambda name=name, mode=mode: amr_dtx_case(t, name, mode))

    add("amr_wb.switch", lambda: amr_switch_case(t, "amr_wb.switch", 0))
    add("amr_wb.switch.dtx", lambda: amr_switch_case(t, "amr_wb.switch.dtx", 1))

    return cases


def amr_missing(driver):
    rc, _, _ = run([driver, "amr-ref"])
    return [] if rc == 0 else ["opencore-amrwb or vo-amrwbenc (pkg-config)"]


# -------------------------------------------------------------------- main --

def read_known(path):
    known = {}
    for line in open(path, encoding="utf-8"):
        line = line.strip()
        if line and not line.startswith("#"):
            name, _, why = line.partition(" ")
            known[name] = why.strip()
    return known


PASSED, FAILED, CRASHED, MARGINAL = "passed", "failed", "crashed", "margin"

# reason of a listed case which passes or fails depending on the version of
# lame (whose SNR is the limit of the encoder)
LAME_DEPENDENT = "lame-dependent"

# The SNR of ov_mp3 for a case does not depend on lame, and is the same on each
# platform but for some 0.01 dB: this much more than in the list is another encoder
MP3_ENCODER_BETTER = 0.5


def better_than_listed(text, why):
    """Has the encoder of ov_mp3 a better SNR than in the reason WHY of the
    list? None if there is none to compare with"""
    measured = re.search(r"\bsnr (-?[0-9.]+)", text)
    listed = re.search(r"\bSNR (-?[0-9.]+) dB", why)
    if not measured or not listed:
        return None
    return float(measured[1]) > float(listed[1]) + MP3_ENCODER_BETTER


def judge(name, result, text, known):
    """(state, is it new, is it fixed) of a case"""
    if result == CRASHED:
        return "FAIL", True, False
    if name not in known:
        return {PASSED: "ok", MARGINAL: "margin"}.get(result, "FAIL"), \
            result not in (PASSED, MARGINAL), False
    why = known[name]
    better = better_than_listed(text, why) if ".enc." in name else None
    if result == PASSED and better is not False and (
            better or not why.startswith(LAME_DEPENDENT)):
        return "FIXED?", False, True
    if result == MARGINAL:
        return "margin", False, False
    if result == PASSED or why.startswith(LAME_DEPENDENT):
        return "varies", False, False
    return "known", False, False


def self_test():
    known = {"mp3.enc.a": "SNR 39.87 dB, lame 45.28 dB",
             "mp3.enc.b": "lame-dependent: SNR 48.67 dB, lame 4.1 49.72 dB",
             "mp3.enc.c": "lame-dependent: no number",
             "mp3.dec.d": "free format is not supported"}
    failed = 0
    for name, result, snr, expected in (
            ("mp3.enc.new", PASSED, 40, "ok"),
            ("mp3.enc.new", MARGINAL, 40, "margin"),
            ("mp3.enc.new", FAILED, 40, "FAIL"),
            ("mp3.enc.a", FAILED, 39.87, "known"),
            ("mp3.enc.a", MARGINAL, 39.87, "margin"),
            # lame 3.100 is worse for it, ov_mp3 is the same
            ("mp3.enc.a", PASSED, 39.87, "varies"),
            ("mp3.enc.a", PASSED, 39.9, "varies"),
            ("mp3.enc.a", PASSED, 42.5, "FIXED?"),
            ("mp3.enc.a", CRASHED, 39.87, "FAIL"),
            ("mp3.enc.b", PASSED, 48.67, "varies"),
            ("mp3.enc.b", FAILED, 48.67, "varies"),
            ("mp3.enc.b", PASSED, 51, "FIXED?"),
            ("mp3.enc.b", CRASHED, 48.67, "FAIL"),
            ("mp3.enc.c", PASSED, 48.67, "varies"),
            ("mp3.dec.d", FAILED, 1, "known"),
            ("mp3.dec.d", PASSED, 50, "FIXED?")):
        text = f"frames 9 lag 1 snr {snr:.2f} segsnr 60.00 (lame 70.00)"
        state, new, fixed = judge(name, result, text, known)
        if (state, new, fixed) != (expected, expected == "FAIL",
                                   expected == "FIXED?"):
            print(f"[CONFORM] FAIL: self test: {name} {result} {snr}: "
                  f"{state}, not {expected}")
            failed = 1
    return failed


def one(case):
    name, function = case
    try:
        return name, PASSED, function()
    except Crashed as failure:
        return name, CRASHED, str(failure)
    except Marginal as failure:
        return name, MARGINAL, str(failure)
    except Failed as failure:
        return name, FAILED, str(failure)
    except (KeyError, ValueError, OSError) as failure:
        return name, FAILED, f"result not understood: {failure!r}"


def main():

    if sys.argv[1:] == ["--self-test"]:
        return self_test()

    if len(sys.argv) not in (6, 7) or sys.argv[1] not in ("mp3", "amr_wb"):
        print(__doc__ or "usage: codec_interop.py mp3|amr_wb <driver> "
              "<audio samples> <work dir> <known failures> [<table>]")
        return 2

    codec, driver, audio, work, known_path = sys.argv[1:6]
    table = sys.argv[6] if len(sys.argv) == 7 else None
    work = os.path.join(work, codec)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)

    known = {name: why for name, why in read_known(known_path).items()
             if name.startswith(codec + ".")}

    t = Tools(driver, audio, work)
    missing = mp3_missing() if codec == "mp3" else amr_missing(driver)

    if missing:
        # (the cases are listed without creating their signals)
        t.signal = lambda *args: None
        cases = mp3_cases(t) if codec == "mp3" else amr_cases(t)
        groups = sorted({".".join(name.split(".")[:2]) for name, _ in cases})
        required = os.environ.get("CONFORM_REQUIRE_CODECS", "0") == "1"
        print(f"[CONFORM] {codec}: SKIPPED, {', '.join(missing)} not found: "
              f"none of the {len(cases)} comparisons with another "
              f"implementation was run ({', '.join(groups)})")
        if required:
            print(f"[CONFORM] {codec}: CONFORM_REQUIRE_CODECS=1, skipping "
                  "fails")
            return 1
        return 0

    try:
        cases = mp3_cases(t) if codec == "mp3" else amr_cases(t)
    except Failed as failure:
        print(f"[CONFORM] {codec}: cannot create the signals: {failure}")
        return 1

    jobs = int(os.environ.get("CI_JOBS", "0") or 0) or os.cpu_count() or 1
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        results = list(pool.map(one, cases))

    new, fixed, lines = [], [], []
    for name, result, text in results:
        state, is_new, is_fixed = judge(name, result, text, known)
        if is_new:
            new.append(name)
        if is_fixed:
            fixed.append(name)
        lines.append(f"{state:6} {name}: {text}")

    for line in lines:
        print(f"[CONFORM] {line}")
    if table:
        with open(table, "w", encoding="utf-8") as out:
            out.write("\n".join(lines) + "\n")

    for name in known:
        if name not in {n for n, _, _ in results}:
            print(f"[CONFORM] {codec}: {name} is listed in "
                  f"{os.path.basename(known_path)}, but is no case")
            new.append(name)

    states = [line.split()[0] for line in lines]
    print(f"[CONFORM] {codec}: {states.count('ok')}/{len(results)} passed, "
          f"{states.count('known')} known failures, "
          f"{states.count('margin')} marginal, "
          + (f"{states.count('varies')} depending on lame, "
             if codec == "mp3" else "") +
          f"{len(new)} new failures, {len(fixed)} listed which pass")
    for name in fixed:
        print(f"[CONFORM] {codec}: {name} passes: remove it from "
              f"{os.path.basename(known_path)} (lame-dependent: enter the new "
              "SNR there)")

    return 1 if (new or fixed) else 0


if __name__ == "__main__":
    sys.exit(main())

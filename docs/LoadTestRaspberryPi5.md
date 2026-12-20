# openvocs on Raspberry Pi 5: load test report

17 December 2026

## Summary

A passively cooled Raspberry Pi 5 (8 GB) carries **60 concurrent voice users for 10 minutes without audible dropouts**, and **80 users for 60 s** when it starts cool. Each user holds one media session and therefore one mixer.

- **Sustained limit, no fan: 60 users.** No lost packets or silent frames. One late delivery of 60.5 ms hit 2 of 60 clients once, before throttling began and with the Pi at 50 % CPU. The Pi reached 85.1 °C and throttled from about minute 3.5.
- **Short-term limit, cool start: 80 users.** Clean for 60 s: 72 % CPU on average, 80.1 °C, full 2.4 GHz clock. The same 80 users on an already hot Pi (84 °C) produced 73 late frames of up to 111 ms.
- **Breaking point: 100 users.** CPU saturates, the mixers miss their 20 ms timer about 14,000 times a minute, and clients hear silence.
- **What limits it:** heat first, CPU second. The mixers cost about 3.2 % of one core per user. Memory (1.1–1.5 GB of 8 GB) and the network are far from their limits.
- **The image ships 20 mixers**, so 20 users at a time. That uses about a quarter of the CPU. Without a cooler the image can safely go to about 50 mixers; with an active cooler, to 60–70. Both need confirming by a sustained test.

## Hardware and software

The Pi ran the openvocs raspi image unchanged except for extra mixer instances. A Mac on a direct Gigabit cable generated the load.

| Item | System under test | Load generator |
| --- | --- | --- |
| Machine | Raspberry Pi 5 Model B Rev 1.1 | Apple Mac18,1 |
| CPU | 4 × Cortex-A76, 1.5–2.4 GHz, `ondemand` governor | Apple M6, 12 cores |
| Memory | 8 GB, 2 GB zram swap | 32 GB |
| Storage | 32 GB microSD (SD32G) | internal SSD |
| Cooling | passive only: no fan or cooling device registered | built in |
| Power | 5 V supply, EXT5V 5.21 V, `usb_max_current_enable=1`, no under-voltage seen | mains |
| Network | eth0 1000 Mbit/s, 10.10.10.10/24 | USB Gigabit LAN adapter (en7), 1000baseT, 10.10.10.1/24 |
| OS | Debian 13 trixie, kernel 6.18.65+rpt-rpi-2712, aarch64 | macOS 27.2.1 |
| Software | openvocs 4.4.2-15; pro, pbx, recorder, sip-gateway, ed137, alsa-gateway 0.0.1–0.1.0 | Python 3.15, aiortc 1.17.2, PyAV 19.1.0, websockets 17.4 |

The Pi and the Mac were connected by one cable with no switch in between. The Mac reached the services at 10.0.0.1 through a route via 10.10.10.10. The Pi idles at about 61–63 °C in a room with no extra airflow.

## Method

Each simulated user ran the same sequence as the openvocs voice client, without a browser. The clients were Python/aiortc WebRTC peers on the Mac.

1. Log in over the WebSocket API (`wss://pi.openvocs.wlan/api`) as one of the test users, authorise as `role1` and fetch the role's loops.
2. Open a media session: take the ICE proxy's SDP offer, send an answer and one ICE candidate, and wait for `media_ready`. This assigns one mixer to the session.
3. Switch loops: the first 4 users talk on loop1–loop4 (one each); every user listens to all 4 loops.
4. Talkers send a continuous 48 kHz sine tone as Opus, 20 ms per frame. Listeners send silence.
5. Measure received audio for the step's duration, then hang up.

The ramp added users in steps of 60 s each: 10, 20, 40, 60, 80, 100 and 120 users. The "cool" steps waited until the Pi was below 60 °C before starting. The sustained run held 60 users for 600 s after cooling to below 64 °C. Every step ran with one more mixer than users, because one browser session held a mixer during the test.

**What counts as a dropout**, per received audio stream:

- **stall:** a gap of more than 60 ms between two received frames (normal: 20 ms; a WebRTC jitter buffer usually hides up to about 60 ms);
- **silent frame:** a decoded frame from a talking loop with RMS below 30, i.e. the mixer delivered silence;
- **lost packet:** RTP packets reported lost by the receiver;
- **failed client:** a user who could not log in or get a mixer.

A step is clean when none of these occur. On the Pi a sampler recorded CPU per core and per service, temperature, ARM clock, memory and throttle flags once a second. The mixers' journal was searched for `Timer expired`, the message a mixer logs when it misses its 20 ms cycle. The Mac's own event-loop lag was recorded too, to tell its hiccups from the Pi's.

## Results

Every step up to 80 users was clean when the Pi started cool, and the 60-user sustained run was clean except for one 60.5 ms late delivery. Dropouts began on a hot Pi at 80 users and became severe at 100.

| Run | Users | Pi at start | Duration | Connected | Stalls > 60 ms | Max gap (ms) | Silent frames | Mixer timer overruns | CPU avg / max (%) | Max temp (°C) | Thermal throttling | Verdict |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Smoke | 10 | 57 °C | 30 s | 10 | 0 | 26 | 0 | 0 | 12 / 17 | 58.7 | none | clean |
| Ramp A | 20 | 64 °C | 60 s | 20 | 0 | 23 | 0 | 0 | 27 / 38 | 64.8 | none | clean |
| Ramp B | 40 | warm | 60 s | 40 | 0 | 24 | 0 | 0 | 48 / 54 | 71.9 | none | clean |
| Ramp B | 60 | warm | 60 s | 60 | 0 | 39 | 0 | 0 | 63 / 71 | 77.4 | none | clean |
| Ramp B | 80 | hot | 60 s | 80 | 73 | 111 | 0 | 0 | 78 / 90 | 84.0 | soft limit (80 °C) | dropouts |
| Ramp B | 100 | hot | 60 s | 100 | 11,732 | 387 | 12,352 | 14,149 | 91 / 100 | 85.6 | throttled | broken |
| Ramp B | 120 | hot | 60 s | 109 of 120 | 3,210 | 436 | 17,839 | 16,737 | 81 / 100 | 85.1 | throttled | broken |
| Cool | 70 | < 60 °C | 60 s | 70 | 0 | 39 | 0 | 0 | 59 / 69 | 77.9 | none | clean |
| Cool | 80 | < 60 °C | 60 s | 80 | 0 | 38 | 0 | 0 | 72 / 80 | 80.1 | none | clean |
| Sustained | 60 | < 64 °C | 600 s | 60 | 2 | 60.5 | 0 | 0 | 55 / 65 | 85.1 | throttled from about 3.5 min | clean in practice |

No RTP packet was lost in any step up to 100 users; at 120 users 2 were lost. Receiver jitter stayed below 3 ms up to 80 users and rose to 31–38 ms at 100–120. Ramp B ran its steps back to back, so each started where the last left the Pi; at 80 users this made the difference between clean (cool start) and 73 stalls (hot start).

**80 users, hot start.** Nearly every client had exactly one stall, all at the same moment, while the Pi had just passed its 80 °C soft limit and its clock dipped to 2201 MHz. No frames were lost or silent, and no mixer overran its timer, so the audio arrived late rather than broken. The Mac's event loop lagged up to 36 ms in this step, so part of the delay may be on the client side.

**60 users, 10 minutes.** The single event at 179 s delayed two clients in different load processes by 60.4 and 60.5 ms at the same instant. At that second the Pi ran at 2.4 GHz, 50 % CPU and 81 °C, so the cause was probably the network or the Mac, not the Pi. The temperature still matters, as the next table shows.

**Per-service CPU** (100 % = one core): the mixers took 245 % at 80 users and 194 % at 60, about 3.2 % of a core per user; a single mixer process peaked at 5.8 %. The ICE proxy took 22–26 %, everything else under 10 % together. Memory in use grew from 0.76 GB at 10 users to 1.47 GB at 120.

**Temperature and clock during the 60-user sustained run** (hottest reading and lowest ARM clock in each minute, from the Pi sampler at 1 reading per second):

| Minute | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Max temp (°C) | 78.5 | 79.6 | 81.2 | 81.8 | 82.9 | 84.0 | 84.0 | 85.1 | 85.1 | 85.1 |
| Min clock (MHz) | 2400 | 2400 | 2400 | 2366 | 2311 | 2201 | 2146 | 2146 | 1500 | 1500 |

The temperature never levelled off: after 10 minutes it was still rising into the 85 °C limit, and in the last two minutes the clock fell to 1.5 GHz several times. A longer run at 60 users without a fan would throttle harder, so 60 is the ceiling, not a safe operating point.

## Findings

- **Heat sets the practical limit.** With passive cooling the Pi idles at 61–63 °C, passes its 80 °C soft limit within 2 minutes at 60 users, and throttles at 85 °C. The same 80 users were clean from a cool start and had stalls from a hot one. Under-voltage never occurred, so the power supply is not a factor.
- **CPU is the next limit, and the mixers use it.** About 3.2 % of one core per user (one mixer per media session), plus roughly 0.3 % per user in the ICE proxy. At 100 users all four cores reach 100 %, the mixers miss their 20 ms cycle (`Timer expired` about 14,000 times a minute), and clients receive silence.
- **The image allows 20 users.** It starts 20 mixers (`ov_cc_mixer.target.d/20-mixers.conf`, `image.sh`, `check.py`, `status_widget.py` in the raspi repository) and creates as many voice users. At 20 users the Pi uses 27 % CPU and stays near 65 °C.
- **One mixer per media session, not per user.** Every open voice-client tab or device holds its own mixer until it closes; `media_per_user` allows up to 10 per user. During the test one forgotten browser tab held a mixer for the whole test, and the 21st session was refused with "no mixer available".
- **Logins are rate-limited.** When 40 clients logged in within about 10 s, 16 got error 5006 ("too many logins at the same time, try again"). A retry after 0.5–2 s always succeeded. The limit is per client address, not global: one IP may have at most 12 password checks in work at once (`LOGIN_FREE_FAILURES` 3 × `PENDING_IP_FACTOR` 4 in `ov_auth_throttle`). All test clients shared the Mac's address, so they hit it. 100 users on 100 devices do not; users behind one NAT address or proxy do, and browsers do not retry by themselves.
- **The ICE proxy is strict about the SDP answer.** It rejects an answer without `a=ice-options:trickle` with a generic "server processing error", and its offer carries no direction attribute, which some WebRTC stacks (aiortc) refuse. Browsers cope with both; other clients, such as a future native or gateway client, will need workarounds.
- **Memory and network are not limits.** Memory in use stayed below 1.5 GB of 8 GB at 120 users. Audio at 100 users is an estimated 10 Mbit/s (not measured) on a 1 Gbit/s link.

## Recommendations

1. **Fit an active cooler** (the official Raspberry Pi 5 Active Cooler or a case with a fan) on every Pi that serves more than 20 users. It removes the thermal limit, which comes before the CPU limit.
2. **Keep 20 mixers as the default** for passively cooled Pis: it leaves room for spikes and for the other services (recorder, SIP gateway, PBX).
3. **Without a cooler, configure at most 50 mixers.** 60 users ran clean for 10 minutes but were still heating up at the end.
4. **With an active cooler, 60–70 mixers** are likely safe, since 80 users were clean from a cool start. Confirm with a 30-minute sustained run on cooled hardware before shipping that number.
5. **Make the mixer count a setting** instead of hard-coding 20 in four places, and create the voice users to match.
6. **Allow more parallel logins from one address**, or queue them instead of answering 5006, for sites where many users share a NAT address; and retry on 5006 in the voice client with a short random delay.
7. **Release a mixer when a client goes away** without closing its session, or warn the user, so a forgotten tab does not block a seat.

## Limitations

- **Cable, not WLAN.** All clients connected over Gigabit Ethernet. Over the Pi's WLAN hotspot the radio is likely to limit the number of users first; this was not tested.
- **Simulated clients.** aiortc peers replaced browsers: same API, same SDP and Opus audio, but no browser jitter buffer or audio output. Audio quality was judged from frame timing, loss and silence, not by listening.
- **One talk pattern.** 4 users talked continuously on 4 loops and everyone listened to all 4. More loops per user or more simultaneous talkers will cost more mixer CPU.
- **Short runs.** Steps lasted 60 s and the sustained run 10 minutes; the temperature had not levelled off by then.
- **One load generator.** The Mac's event loop lagged up to 36 ms in a few steps, so part of the stalls at 80 users (hot) may come from the client side.
- **Recorder, SIP and PBX were idle.** No calls were recorded or bridged; those services would add load.

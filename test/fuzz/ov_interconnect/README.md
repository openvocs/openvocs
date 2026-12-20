# Fuzzers for ov_interconnect

What a remote instance, a mixer, the command tool, or anybody else who reaches
a socket of an interconnect, sends to `ov_interconnect`:

| Target | Input | Checked |
|---|---|---|
| `fuzz_config` | the configuration as JSON | memory and undefined behaviour (AddressSanitizer, UBSan) of `ov_interconnect_config_from_value` |
| `fuzz_msg` | text, cut into the strings of the messages of the signaling | memory and undefined behaviour of the functions which build and read the messages |
| `fuzz_signaling` | `[mode] [JSON]`: an event of the signaling, command or mixer socket | memory and undefined behaviour of the handler of the event; the connection can be closed in whatever state the event left it |
| `fuzz_media` | a sequence of datagrams to the media socket: STUN, DTLS, SRTP and anything else | memory and undefined behaviour; a keepalive stays open unless it is answered from the media address of the session, signed with the key of the session if it has one; the session can be dropped, with its timers, DTLS and SRTP, in whatever state the datagrams left it |

## The input of fuzz_signaling

    [mode] [message as JSON]

| mode | |
|---|---|
| 1 | the instance is a client |
| 2 | the connection is registered (as the one of the password for all) |
| 4, 8, 16 | a number 0 - 7 which selects the event: `register`, `connect_media`, `connect_loops` of the signaling, `register`, `loop` of the command socket, `register`, `acquire`, `join` of the mixer socket |

## The input of fuzz_media

    [mode] ([flags] [length, 2 octets] [datagram]) ...   up to 16 datagrams

The instance has a media socket on the loopback, each input gets a session
of its own. Its remote is a socket of the fuzzer, a second one is somebody
else. Each datagram is sent to the media socket and read by the IO function
of that socket (`ov_interconnect_i_io_external_media`), as the event loop
does it. `mode` says what the session has before the datagrams:

| mode | |
|---|---|
| 1 | a key for its keepalives (as agreed with `keepalive_key` of the signaling) |
| 2 | the fingerprint of the certificate of its remote: DTLS is accepted |
| 4 | SRTP keys and the stream of the SSRC `0x01020304`, as after a DTLS handshake |
| 8 | a keepalive which is sent and not answered |
| 16 | there is no session at all |

A fuzzer does not guess a HMAC or the keys of SRTP, and a session with a key
ignores STUN which is not signed with it. So for a datagram

| flags | |
|---|---|
| 1 | it is completed like the remote does it: a STUN frame gets MESSAGE-INTEGRITY with the key of the session, RTP is given the SSRC of the stream and protected with the SRTP keys the session receives with |
| 2 | STUN: the transaction id becomes the one of the last keepalive of the session: the frame is an answer to it |
| 4 | the datagram is sent from the second socket, which is not the media address of the session |
| 8 | (with 1) MESSAGE-INTEGRITY with a wrong key |

The DTLS context uses the test certificate of the repository
(`resources/certificate/openvocs.test.crt`). The event loop is not run:
timers of a session do not fire within an input.

## Use

As for the fuzzers of ov_base, see `../ov_base/README.md`: `fuzz.h` and
`standalone.c` are shared with them.

    make -C test/fuzz/ov_interconnect             # build
    make -C test/fuzz/ov_interconnect replay      # each seed once
    make -C test/fuzz/ov_interconnect run-media FUZZ_SECONDS=60

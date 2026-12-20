# Fuzzers for ov_ice

What a peer, or anybody else who reaches a port of a session, sends to
`ov_ice`:

| Target | Input | Checked |
|---|---|---|
| `fuzz_candidate` | a candidate as string (`a=candidate` of the SDP, trickled candidates) | what is parsed is a candidate (type, foundation, address); it can be written and parsed again with the same result, written twice it is the same string; the JSON form and a copy describe the same candidate |
| `fuzz_packet` | a sequence of datagrams to the socket of a session which was offered and answered: STUN, TURN, DTLS, SRTP, SRTCP and anything else | memory and undefined behaviour (AddressSanitizer, UBSan); the session can send media and be dropped in whatever state the datagrams left it |
| `fuzz_frame` | a datagram, taken for a STUN frame | as the users of the STUN code do it: validate, slice, then each decoder on each attribute. The attributes are one behind the other within the frame, the array is empty behind them. Each attribute is decoded three times: with the rest of the frame, in a buffer of exactly its size, and cut by one byte. What a decoder returns is part of the buffer it was given, an error code is one of 300 to 699, an attribute which is decoded can be encoded to the same bytes. The checks of FINGERPRINT and MESSAGE-INTEGRITY leave the frame as it was, a FINGERPRINT which is accepted is the last attribute |
| `fuzz_grammar` | the text of USERNAME, REALM, NONCE or SOFTWARE | text which is valid has nothing a quoted string ends at; it can be written as attribute and read again (the grammar itself is `ov_stun_grammar` of ov_base) |
| `fuzz_turn` | what the TURN server of a session sends: answers to Allocate, Refresh and CreatePermission (success, 401/438 challenges, other errors), Data indications, anything else from the address of the server or another one | memory and undefined behaviour; the session can send media and be dropped (with its Refresh of lifetime 0) in whatever state of the allocation the datagrams left it |

A candidate is written with what is on the wire: `udp` for DTLS, `tcp` for
TLS. That is all which may differ after a round trip.

## The input of fuzz_packet

    [flags] [length, 2 octets] [datagram]   ... up to 32 datagrams

A fuzzer does not guess a HMAC, and a session ignores STUN which is not
signed with its password. So for a datagram which is a STUN frame

| flags | |
|---|---|
| 1 | the frame is completed like a peer does it: USERNAME of the stream, MESSAGE-INTEGRITY with the password of the stream (request) or of the peer (response), FINGERPRINT |
| 2 | the transaction id becomes the one of the last request the session sent: the frame is an answer to it |
| 4 | the datagram is sent from a second socket, which is not the candidate of the peer |

## The input of fuzz_turn

    [mode] ([flags] [length, 2 octets] [datagram]) ...   up to 32 datagrams

The ICE core has a TURN server, a socket of the fuzzer on the loopback, with
a known long term credential. Each input gets a session, which sends its
Allocate request to that socket. `mode` says how far the server answers
before the datagrams:

| mode | |
|---|---|
| 1 | the Allocate is challenged (401 with realm and nonce), the session sends it again with the credential |
| 2 | (with 1) the allocation succeeds; a remote candidate is added, its pair asks for a permission |
| 4 | (with 2) a Refresh is pending (what its timer does, without waiting for it) |

| flags | |
|---|---|
| 1 | the frame is completed like the server does it: MESSAGE-INTEGRITY with the long term key of the allocation, FINGERPRINT |
| 2 | the transaction id becomes the one of the request answered: the last CreatePermission for a CreatePermission, the Allocate or Refresh otherwise |
| 4 | the datagram is sent from a second socket, which is not the server |
| 8 | (with 1) MESSAGE-INTEGRITY with a wrong key |

The ICE core is created once, each input gets a session of its own. Timers of
a session (connectivity checks each 50 ms) run on the clock of the machine: a
finding which does not reproduce at once may need some runs
(`fuzz_packet -runs=100 <file>`).

## Use

As for the fuzzers of ov_base, see `../ov_base/README.md`: `fuzz.h` and
`standalone.c` are shared with them.

    cd test/fuzz/ov_ice
    make                                # build
    make run                            # each fuzzer for 60 s
    make run-packet FUZZ_SECONDS=600    # one fuzzer, longer
    make replay                         # seeds and corpus once, as regression test
    make FUZZ_ENGINE=standalone replay  # without libFuzzer, e.g. with gcc

Everything which is built or found is below `build/fuzz/ov_ice/`.
`scripts/ci.sh fuzz` runs the fuzzers of each directory below `test/fuzz`.

## Found so far

- A candidate with an octet 0 in an extension was parsed, and written as
  another one (cut at the 0), which was no candidate any more. No octet of a
  candidate is 0, CR or LF now. Seed `seeds/candidate/zero_in_extension`.

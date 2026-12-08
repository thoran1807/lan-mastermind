# Design

## Layers

```
 main.c      poll() loop, keyboard
 screen.c    draws the current state
 app.c       game state machine: what a line or a keypress means
 net.c       sockets, discovery, accepting, retiring connections
 channel.c   a stream of text lines to one peer, over TCP or reliable UDP
 reliable.c  chunks, acknowledgements, retransmission   (no I/O, no clock)
 wire.c      message and beacon formats                 (no I/O)
 rules.c     scoring                                    (no I/O)
```

`app.c` does not know which transport is in use. The two lowest layers and `reliable.c`
perform no I/O, so they are tested directly, with time passed in as a number.

## One thread

Everything is one `poll()` loop with a 50 ms tick for timers. Every socket is
non-blocking and partial reads and writes are buffered. There is no shared state to
lock, and no step can stall the others: a connection that says nothing costs one slot
out of eight until it times out, and the oldest slot is reused if all are taken.

The keyboard is read in raw mode with a small line editor, so the screen can be redrawn
while a line is half typed. The half-typed line is discarded when the game moves on and
the question changes.

## Discovery

Every two seconds each idle player broadcasts a beacon:

```
"MSTM" | version | flags | instance (4) | port (2) | name length | name
```

- The receiver takes the address from the packet's source, never from its contents.
- `instance` is random per run, so a program ignores its own beacons.
- A player not heard from for five seconds is removed. IDs are never reused, so
  `challenge 3` cannot reach a different person than the one you saw.
- Players in a game stop announcing.

## Game messages

One line of text each, identical on both transports:

| From | Message | Meaning |
|---|---|---|
| challenger | `CHALLENGE <name>` | |
| challenged | `ACCEPT`, `DECLINE no\|busy` | |
| mastermind | `READY` | the code has been chosen |
| codebreaker | `GUESS <5 digits>` | |
| mastermind | `FEEDBACK <5 of x o ->` | |
| mastermind | `REVEAL <5 digits>` | the game is over |
| either | `PING`, `BYE` | keepalive (TCP), leaving |

Anything malformed, or valid but out of turn, ends the game. The secret is not sent
before `REVEAL`, so a modified opponent cannot read it from the wire.

The mastermind's program checks the typed feedback against the code, and the
codebreaker's checks the whole board once the code is revealed. This does not stop a
modified mastermind from switching to a different code that fits all the feedback it
has given. Sending a hash of the code with `READY` would close that gap.

## Reliable UDP

```
"MM" | type | session (4) | sequence (4) | chunk | chunks | length | up to 16 bytes
```

- **Chunks and sequence numbers.** Each message has a sequence number; each of its
  chunks is acknowledged separately. Messages are at most 63 bytes and would fit in one
  datagram; the small chunk size is deliberate, so that reordering and reassembly
  really happen.
- **No stop-and-wait.** All chunks are sent at once, with up to eight messages in
  flight.
- **Retransmission** after 100 ms without an acknowledgement, per chunk.
- **Duplicates are acknowledged again**, since the likely cause is a lost
  acknowledgement.
- **Ordering.** The receiver buffers a window of eight and delivers in order. Sequence
  numbers are compared by signed difference, so they may wrap.
- **Session ID.** Random per challenge. It separates a new game from stray datagrams of
  an old one, and makes forging traffic require seeing it.

Compared with TCP it has no congestion control, no round-trip estimate and a fixed
timeout. Those matter for bulk data or the open internet, not for a turn-based game on
a LAN.

## Noticing a lost opponent

A closed TCP connection is reported at once. A laptop that leaves the network sends
nothing, so both transports also send a keepalive each second and give up after six
seconds of silence. Thinking for a long time is not silence: the program keeps pinging
while you decide.

## Closing without losing the last message

At the end the mastermind sends `FEEDBACK` and `REVEAL` and is done with the opponent.

- **TCP.** Closing a socket with unread input sends a reset, which can destroy data the
  peer has not read. So the connection is moved aside: flush, `shutdown(SHUT_WR)`, then
  read until the peer finishes.
- **UDP.** The channel is kept for a few seconds to retransmit until acknowledged and
  to re-acknowledge the peer's retransmissions.

## Limits

Eight unidentified connections, 32 listed players, a bounded number of datagrams and
accepts per loop turn so a flood cannot starve the keyboard. A determined flooder on
the same network can still crowd out real players; without authentication nothing can
tell them apart.

# lan-mastermind

[![CI](https://github.com/thoran1807/lan-mastermind/actions/workflows/ci.yml/badge.svg)](https://github.com/thoran1807/lan-mastermind/actions/workflows/ci.yml)

Two-player Mastermind for the terminal. Players on the same network find each other
automatically, challenge one another and play, with no server in between. Written in C
on plain POSIX sockets, including its own reliable delivery on top of UDP.

```
MASTERMIND (TCP)  Ravi vs Meera: you break the code

  12345  oo---
  67890  ooo--
  49017  xxxoo
  *****  *****
  *****  *****
  *****  *****
  *****  *****
  *****  *****
  *****  *****
  *****  *****
  *****  *****
  *****  *****
  -----
  *****

9 attempts left
Your guess (5 digits):
```

`x` is a right digit in the right place, `o` a right digit in the wrong place and `-`
a miss. They are coloured green, yellow and red.

## Highlights

- **No server, no addresses to type.** Each player announces itself by UDP broadcast
  and keeps a live list of the others.
- **Two transports, one game.** Play over TCP, or with `--udp` over a protocol of its
  own: messages split into numbered chunks, acknowledged one by one, resent after
  100 ms, delivered once and in order.
- **Single thread, never blocks.** One `poll()` loop serves the keyboard, discovery,
  the opponent and any newcomers, so a silent or hostile connection cannot freeze the
  screen.
- **Disconnects are noticed**, whether the opponent quits or simply vanishes from the
  network, even while you are in the middle of typing.
- **Untrusted input throughout.** Every message is validated, names cannot carry
  terminal escape codes, and false feedback is detected when the code is revealed.

How it works: [docs/DESIGN.md](docs/DESIGN.md).

## Build and play

Linux with a C compiler and `make`.

```sh
make
./mastermind
```

Run it on two machines on the same network (or in two terminals on one machine). Enter
a name, wait for the other player to appear, and type `challenge <ID>`. The challenger
sets the five-digit code; the other has twelve attempts to break it.

| Option | |
|---|---|
| `--name NAME` | skip the name prompt |
| `--udp` | use UDP only, with no TCP; both players need it |
| `--log FILE` | append every network event, with timestamps |
| `--loss PERCENT` | drop that share of outgoing `--udp` datagrams, to watch recovery |
| `--port N` | discovery port (default 9999) |
| `--broadcast ADDR` | announce to a particular subnet instead of 255.255.255.255 |

To see the reliability layer at work:

```sh
./mastermind --udp --loss 30 --log net.log
```

If players do not appear: both must be on the same subnet and in the same mode, a
firewall must allow the program to receive, some public and campus networks block
broadcast, and WSL2's default networking does not pass broadcasts from the local
network.

## Test

```sh
make test
make clean && make test SANITIZE=address,undefined
```

- **Protocol tests** in C: scoring against a reference implementation, hostile bytes
  for every parser, and the reliable layer under simulated loss, duplication,
  reordering and sequence-number wrap-around.
- **Game tests** in Python: real processes on pseudo-terminals playing whole games over
  both transports, with packet loss, vanishing opponents, malformed messages and floods
  of random traffic. They stay on the loopback interface.

## Limitations

There is no encryption or authentication: anyone on the network can see the game and
send a challenge. IPv4 only.

## License

[MIT](LICENSE)

"""Runs real players on pseudo-terminals, finding each other over loopback."""

import os
import pty
import random
import re
import select
import shutil
import signal
import socket
import struct
import tempfile
import time
import unittest
from pathlib import Path

BINARY = str(Path(__file__).resolve().parent.parent / "mastermind")
BROADCAST = "127.255.255.255"  # reaches every socket on this machine only
ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")


def free_port():
    """A discovery port nobody holds, below the range the system hands out."""
    while True:
        port = random.randint(10000, 32000)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            try:
                probe.bind(("", port))
                return port
            except OSError:
                pass


class Player:
    def __init__(self, name, port, flags, env, wrapper=()):
        self.name = name
        args = [BINARY, "--port", str(port), "--broadcast", BROADCAST, *flags]
        if name is not None:
            args += ["--name", name]
        args = [*wrapper, *args]
        program = shutil.which(args[0])
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            os.execve(program, args, env)
        self.output = ""
        self.mark = 0
        self.status = None

    def read(self, seconds):
        deadline = time.monotonic() + seconds
        while True:
            if select.select([self.fd], [], [], 0.02)[0]:
                try:
                    data = os.read(self.fd, 65536)
                except OSError:
                    return
                self.output += data.decode(errors="replace")
            if time.monotonic() >= deadline:
                return

    def screen(self):
        """The most recently drawn screen, without escape sequences."""
        return ANSI.sub("", self.output.rsplit("\x1b[H", 1)[-1]).replace("\r", "")

    def expect(self, pattern, timeout=10):
        """Waits until the current screen matches."""
        deadline = time.monotonic() + timeout
        self.read(0)  # never judge a stale screen
        while True:
            match = re.search(pattern, self.screen())
            if match:
                return match
            if time.monotonic() > deadline:
                raise AssertionError(f"{self.name}: no {pattern!r} in:\n{self.screen()}")
            self.read(0.05)

    def type(self, line):
        os.write(self.fd, (line + "\n").encode())

    def challenge(self, name):
        identifier = self.expect(rf"(?m)^(\d+) +{re.escape(name)} ").group(1)
        self.type(f"challenge {identifier}")

    def kill(self, sig=signal.SIGKILL):
        if self.status is None:
            try:
                os.kill(self.pid, sig)
            except ProcessLookupError:
                pass

    def wait(self, timeout=10):
        deadline = time.monotonic() + timeout
        while self.status is None:
            self.read(0.02)
            pid, status = os.waitpid(self.pid, os.WNOHANG)
            if pid:
                self.status = os.waitstatus_to_exitcode(status)
            elif time.monotonic() > deadline:
                raise AssertionError(f"{self.name} did not exit")
        return self.status

    def close(self):
        if self.status is None:
            self.kill()
            try:
                os.waitpid(self.pid, 0)
            except ChildProcessError:
                pass
        os.close(self.fd)

    def tcp_sockets(self):
        """How many TCP sockets the process holds, listening or connected."""
        inodes = set()
        for table in ("/proc/net/tcp", "/proc/net/tcp6"):
            with open(table) as rows:
                inodes.update(line.split()[9] for line in list(rows)[1:])
        count = 0
        for entry in os.listdir(f"/proc/{self.pid}/fd"):
            try:
                target = os.readlink(f"/proc/{self.pid}/fd/{entry}")
            except OSError:
                continue
            match = re.fullmatch(r"socket:\[(\d+)\]", target)
            count += bool(match and match[1] in inodes)
        return count


class FakePlayer:
    """Speaks the wire formats by hand, to behave as no honest program would."""

    INSTANCE = 0x1234ABCD

    def __init__(self, port, name=b"Mallory", udp_mode=False):
        self.port, self.name, self.udp_mode = port, name, udp_mode
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen()
        self.listener.settimeout(10)
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)

    def beacon(self):
        packet = b"MSTM" + struct.pack(
            "!BBIHB", 1, int(self.udp_mode), self.INSTANCE,
            self.listener.getsockname()[1], len(self.name),
        ) + self.name
        self.udp.sendto(packet, (BROADCAST, self.port))

    def close(self):
        self.listener.close()
        self.udp.close()


class GameTest(unittest.TestCase):
    def setUp(self):
        # A port of our own keeps tests from hearing each other.
        self.port = free_port()
        directory = Path(tempfile.mkdtemp(prefix="mm-test-"))
        self.directory = directory
        self.addCleanup(shutil.rmtree, directory, True)
        self.env = {
            "TERM": "xterm",
            "ASAN_OPTIONS": f"log_path={directory}/asan",
            "UBSAN_OPTIONS": f"log_path={directory}/ubsan:print_stacktrace=1",
        }
        self.addCleanup(self._check_sanitizers)

    def _check_sanitizers(self):
        found = [p.read_text() for p in self.directory.glob("*san.*")]
        if found:
            self.fail("sanitizer report:\n" + "\n".join(found))

    def player(self, name, *flags, wrapper=()):
        player = Player(name, self.port, flags, self.env, wrapper)
        self.addCleanup(player.close)
        return player

    def fake(self, **kwargs):
        fake = FakePlayer(self.port, **kwargs)
        self.addCleanup(fake.close)
        return fake

    def match(self, *flags, names=("Meera", "Ravi")):
        """Two players with a challenge accepted: (mastermind, codebreaker)."""
        setter = self.player(names[0], *flags)
        breaker = self.player(names[1], *flags)
        breaker.expect(names[0])
        setter.challenge(names[1])
        breaker.expect(r"challenges you")
        breaker.type("yes")
        setter.expect("Choose the secret code")
        return setter, breaker

    def turn(self, setter, breaker, guess, feedback=""):
        left = int(breaker.expect(r"(\d+) attempts? left\n(?:.*\n)?Your guess")[1])
        breaker.type(guess)
        setter.expect(rf"guessed {guess}")
        setter.type(feedback)
        breaker.expect(rf"\b{left - 1} attempts? left")

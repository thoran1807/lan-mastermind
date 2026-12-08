import os
import random
import signal
import socket
import struct
import subprocess
import time
import unittest

from harness import BROADCAST, GameTest, free_port


class Discovery(GameTest):
    def test_players_find_each_other_and_expire(self):
        ana = self.player("Ana")
        bo = self.player("Bo")
        ana.expect(r"(?m)^1 +Bo +127\.0\.0\.1 +\d+ +\d s ago")
        bo.expect(r"(?m)^1 +Ana ")
        bo.kill()
        ana.expect("nobody yet", timeout=9)

    def test_players_in_a_game_leave_the_list(self):
        watcher = self.player("Watcher")
        self.match()
        watcher.expect("nobody yet", timeout=12)

    def test_name_prompt(self):
        player = self.player(None)
        player.expect("Enter your name")
        player.type("   ")
        player.expect("Please type a name")
        player.type("John Smith")
        player.expect("John Smith")
        player.expect("Players online")

    def test_only_players_in_the_same_mode_are_listed(self):
        tcp = self.player("Tcp")
        udp = self.player("Udp", "--udp")
        other = self.player("Other", "--udp")
        udp.expect(r"(?m)^\d+ +Other ")
        time.sleep(2.5)
        tcp.read(0.2)
        self.assertIn("nobody yet", tcp.screen())
        self.assertNotIn("Tcp", udp.screen())
        other.expect(r"(?m)^\d+ +Udp ")

    def test_junk_and_hostile_beacons(self):
        ana = self.player("Ana")
        ana.expect("Players online")
        sender = self.fake(name=b"\x1b[2J\x07Eve")
        sender.udp.sendto(b"not a beacon", ("127.255.255.255", self.port))
        sender.udp.sendto(b"MSTM" + b"\xff" * 60, ("127.255.255.255", self.port))
        sender.beacon()
        ana.expect(r"(?m)^1 +\[2JEve ")  # control characters were removed
        self.assertNotIn("\x07", ana.output)

    def test_typing_survives_redraws(self):
        ana = self.player("Ana")
        ana.expect("Players online")
        os.write(ana.fd, b"chall")
        bo = self.player("Bo")
        ana.expect(r"(?m)^1 +Bo ")
        ana.expect(r"> chall$")
        os.write(ana.fd, b"engX\x7fe 1\n")
        ana.expect("Waiting for Bo to answer")
        bo.expect("challenges you")


class Games:
    """The same games over either transport."""

    flags = ()

    def test_codebreaker_wins(self):
        setter, breaker = self.match(*self.flags)
        setter.type("12345")
        self.turn(setter, breaker, "54321")
        breaker.expect(r"54321  xoooo")
        self.assertNotIn("12345", breaker.screen())  # the secret stays hidden
        self.turn(setter, breaker, "12345", "xxxxx")
        breaker.expect(r"You cracked it in 2")
        breaker.expect(r"-----\n  12345")
        setter.expect("Ravi cracked your code")
        for player in (setter, breaker):
            player.type("")
            player.expect("Players online")
        breaker.expect(r"(?m)^\d+ +Meera ")

    def test_codebreaker_runs_out(self):
        setter, breaker = self.match(*self.flags)
        setter.type("00000")
        for attempt in range(12):
            self.turn(setter, breaker, f"1111{attempt % 10}")
        breaker.expect("Out of attempts")
        breaker.expect(r"-----\n  00000")
        setter.expect("Ravi ran out of attempts")

    def test_input_is_validated(self):
        setter, breaker = self.match(*self.flags)
        setter.type("1234")
        setter.expect("exactly 5 digits")
        setter.type("11234")
        breaker.expect("Your guess")
        breaker.type("abcde")
        breaker.expect("exactly 5 digits")
        breaker.type("11111")
        setter.expect("guessed 11111")
        setter.type("xyz")
        setter.expect("5 characters from x, o and -")
        setter.type("xxxxx")
        setter.expect("does not match your code. This guess scores xx---")
        setter.type("---xx")  # any order is accepted
        breaker.expect(r"11111  ---xx")

    def test_decline(self):
        ana = self.player("Ana", *self.flags)
        bo = self.player("Bo", *self.flags)
        ana.challenge("Bo")
        bo.expect("Ana challenges you")
        bo.type("maybe")
        bo.expect("Type yes or no")
        bo.type("no")
        ana.expect("Bo declined")
        bo.expect("Players online")

    def test_withdraw(self):
        ana = self.player("Ana", *self.flags)
        bo = self.player("Bo", *self.flags)
        ana.challenge("Bo")
        bo.expect("Ana challenges you")
        ana.type("cancel")
        bo.expect("Ana withdrew the challenge")
        ana.expect("Challenge withdrawn")

    def test_busy_player_declines(self):
        carol = self.player("Carol", *self.flags)
        ana = self.player("Ana", *self.flags)
        dan = self.player("Dan", *self.flags)
        ana.challenge("Carol")
        carol.expect("Ana challenges you")
        dan.challenge("Carol")
        dan.expect("Carol is busy")
        carol.expect("Ana challenges you")

    def test_names_with_spaces(self):
        setter, breaker = self.match(*self.flags, names=("John Smith", "Mary Jane"))
        setter.type("98765")
        self.turn(setter, breaker, "98765")
        breaker.expect("You cracked it in 1")

    def _lose(self, victim_role, leaver_signal, within):
        setter, breaker = self.match(*self.flags)
        setter.type("12345")
        breaker.expect("Your guess")
        stays, leaves = (setter, breaker) if victim_role == "setter" else (breaker, setter)
        leaves.kill(leaver_signal)
        stays.expect(f"{leaves.name} disconnected. Press enter to go home.", within)
        stays.type("")
        stays.expect("Players online")

    def test_codebreaker_quits(self):
        self._lose("setter", signal.SIGINT, within=3)

    def test_mastermind_quits_while_you_are_typing(self):
        self._lose("breaker", signal.SIGINT, within=3)

    def test_a_line_sent_as_the_opponent_leaves_answers_nothing(self):
        setter, breaker = self.match(*self.flags)
        setter.type("12345")
        breaker.expect("Your guess")
        # Frozen, so that the goodbye and the keys are both waiting for it.
        breaker.kill(signal.SIGSTOP)
        setter.kill(signal.SIGINT)
        setter.wait()
        time.sleep(0.3)  # TCP may hold the goodbye back briefly
        breaker.type("54321")
        breaker.kill(signal.SIGCONT)
        breaker.expect("disconnected. Press enter to go home.", 3)
        breaker.read(0.5)
        self.assertIn("disconnected", breaker.screen())

    def test_peer_vanishes_without_a_word(self):
        # A stopped process sends nothing, like a laptop leaving the network.
        self._lose("breaker", signal.SIGSTOP, within=9)

    def test_long_thinking_is_not_a_disconnect(self):
        setter, breaker = self.match(*self.flags)
        time.sleep(8)  # longer than the silence timeout
        setter.type("12345")
        self.turn(setter, breaker, "12345")
        breaker.expect("You cracked it")


class OverTcp(Games, GameTest):
    def test_a_silent_connection_freezes_nothing(self):
        ana = self.player("Ana")
        bo = self.player("Bo")
        port = int(bo.expect(r"(?m)^\d+ +Ana +[\d.]+ +(\d+)").group(1))
        silent = [socket.create_connection(("127.0.0.1", port)) for _ in range(20)]
        self.addCleanup(lambda: [s.close() for s in silent])
        bo.challenge("Ana")
        ana.expect("Bo challenges you", timeout=4)
        # The listener, the game, and at most the seven other slots.
        self.assertLessEqual(ana.tcp_sockets(), 9)
        ana.read(6)  # unidentified connections expire after five seconds
        self.assertEqual(ana.tcp_sockets(), 2)

    def test_hostile_opponent(self):
        for payload in (b"GUESS \n", b"GUESS 1\n", b"GUESS \xff\xff\xff\xff\xff\n",
                        b"X" * 5000, b"GUESS 12\x005\n", b"REVEAL 00000\n"):
            with self.subTest(payload=payload[:20]):
                self.port = free_port()
                fake = self.fake()
                victim = self.player("Victim")
                victim.expect("Players online")
                fake.beacon()
                victim.challenge("Mallory")
                connection, _ = fake.listener.accept()
                self.addCleanup(connection.close)
                connection.sendall(b"ACCEPT\n")
                victim.expect("Choose the secret code")
                victim.type("12345")
                victim.expect("Waiting for Mallory to guess")
                connection.sendall(payload)
                victim.expect("Mallory (sent an invalid message|disconnected)")
                victim.type("")
                victim.expect("Players online")
                victim.type("quit")
                self.assertEqual(victim.wait(), 0)

    def test_dishonest_feedback_is_noticed(self):
        victim = self.player("Victim")
        victim.expect("Players online")
        port = int(self.player("Probe").expect(r"(?m)^\d+ +Victim +[\d.]+ +(\d+)").group(1))
        connection = socket.create_connection(("127.0.0.1", port))
        self.addCleanup(connection.close)
        connection.sendall(b"CHALLENGE Cheat\n")
        victim.expect("Cheat challenges you")
        victim.type("yes")
        received = b""
        while b"ACCEPT\n" not in received:  # READY is only valid after it
            received += connection.recv(64)
        connection.sendall(b"READY\n")
        victim.expect("Your guess")
        victim.type("11111")
        victim.expect("Waiting for feedback")  # so the reply is in turn
        connection.sendall(b"FEEDBACK xxxxx\nREVEAL 22222\n")
        victim.expect("feedback that does not match")


class OverUdp(Games, GameTest):
    flags = ("--udp",)

    def test_no_tcp_at_all(self):
        setter, breaker = self.match(*self.flags)
        setter.type("12345")
        breaker.expect("Your guess")
        self.assertEqual((setter.tcp_sockets(), breaker.tcp_sockets()), (0, 0))

    def test_tcp_mode_does_use_tcp(self):
        # Guards the check above against silently finding nothing.
        setter, breaker = self.match()
        self.assertGreater(setter.tcp_sockets(), 0)
        self.assertGreater(breaker.tcp_sockets(), 0)


class OverLossyUdp(GameTest):
    def test_full_game_with_packet_loss(self):
        log = self.directory / "log.txt"
        setter, breaker = self.match("--udp", "--loss", "35", "--log", str(log))
        setter.type("40404")
        for guess in ("11111", "22222", "33333", "40000"):
            self.turn(setter, breaker, guess)
        self.turn(setter, breaker, "40404")
        breaker.expect("You cracked it in 5")
        setter.expect("cracked your code")
        self.assertIn("dropped by --loss", log.read_text())


class Logging(GameTest):
    def test_events_are_appended(self):
        log = self.directory / "log.txt"
        log.write_text("earlier\n")
        setter, breaker = self.match("--log", str(log))
        setter.type("12345")
        self.turn(setter, breaker, "12345")
        breaker.expect("You cracked it")
        text = log.read_text()
        self.assertTrue(text.startswith("earlier\n"))
        for event in ('send "CHALLENGE Meera"', 'received "ACCEPT"', 'send "GUESS 12345"',
                      'received "REVEAL 12345"', "beacon sent", "discovered"):
            self.assertRegex(text, rf"\[\d{{4}}-\d\d-\d\d [\d:.]+\] {event}")


class HostileNetwork(GameTest):
    def test_escapes_do_not_reach_the_log(self):
        log = self.directory / "log.txt"
        victim = self.player("Victim", "--log", str(log))
        victim.expect("Players online")
        port = int(self.player("Probe").expect(r"(?m)^\d+ +Victim +[\d.]+ +(\d+)").group(1))
        with socket.create_connection(("127.0.0.1", port)) as connection:
            connection.sendall(b"\x1b]0;owned\x07\n")
            deadline = time.monotonic() + 5
            while "owned" not in log.read_text() and time.monotonic() < deadline:
                victim.read(0.05)
        self.assertIn('received "?]0;owned?"', log.read_text())
        self.assertNotIn("\x1b", log.read_text())

    def test_unannounced_player_is_told_why(self):
        # An empty network namespace has no route, so every beacon fails.
        isolate = ["unshare", "-rn"]
        if subprocess.run([*isolate, "true"], capture_output=True).returncode:
            self.skipTest("this system does not allow unprivileged namespaces")
        player = self.player("Ana", wrapper=isolate)
        player.expect("Others cannot see you: Network is unreachable")

    def test_random_traffic(self):
        for flags in ((), ("--udp",)):
            with self.subTest(flags=flags):
                self.port = free_port()
                self._flood(flags)

    def _flood(self, flags):
        chooser = random.Random(7)
        victim = self.player("Victim", *flags)
        victim.expect("Players online")
        probe = self.player("Probe", *flags)
        port = int(probe.expect(r"(?m)^\d+ +Victim +[\d.]+ +(\d+)").group(1))
        prefixes = [b"", b"MSTM\x01", b"MM\x01", b"MM\x02", b"CHALLENGE ", b"GUESS "]
        udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.addCleanup(udp.close)
        udp.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        for round_number in range(3000):
            junk = chooser.choice(prefixes) + chooser.randbytes(chooser.randrange(80))
            udp.sendto(junk, (BROADCAST, self.port))
            if flags:
                # Well-formed headers around random fields.
                body = chooser.randbytes(chooser.randrange(17))
                datagram = b"MM" + struct.pack(
                    "!BIIBBB", chooser.randrange(5), chooser.randrange(3),
                    chooser.choice((0, 1, 7, 8, 0xFFFFFFFF)), chooser.randrange(6),
                    chooser.randrange(6), len(body)) + body
                udp.sendto(datagram, ("127.0.0.1", port))
            elif round_number % 20 == 0:
                try:
                    with socket.create_connection(("127.0.0.1", port), timeout=2) as tcp:
                        tcp.sendall(junk + b"\n")
                except OSError:
                    pass  # the victim hung up first
            if round_number % 100 == 0:
                victim.read(0.01)
                probe.read(0.01)
        # Still alive, and still able to play a game.
        probe.expect(r"(?m)^\d+ +Victim ")
        probe.challenge("Victim")
        victim.expect("Probe challenges you")
        victim.type("yes")
        probe.expect("Choose the secret code")


class Options(GameTest):
    def test_bad_options(self):
        for flags in (["--port", "0"], ["--loss", "200"], ["--broadcast", "x"], ["--bogus"]):
            with self.subTest(flags=flags):
                player = self.player("Ana", *flags)
                player.read(0.5)
                self.assertEqual(player.wait(), 2)

    def test_quit_restores_the_terminal(self):
        player = self.player("Ana")
        player.expect("Players online")
        player.type("quit")
        self.assertEqual(player.wait(), 0)


if __name__ == "__main__":
    unittest.main()

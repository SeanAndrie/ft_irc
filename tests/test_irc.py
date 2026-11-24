#!/usr/bin/env python3
"""Socket-level tests for the ft_irc server.

Usage: python3 tests/test_irc.py ./ircserv
"""

import contextlib
import socket
import struct
import subprocess
import sys
import time

HOST = "127.0.0.1"
PASSWORD = "testpass"
SERVER = sys.argv[1] if len(sys.argv) > 1 else "./ircserv"


def free_port():
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.bind((HOST, 0))
    port = s.getsockname()[1]
    s.close()
    return port


class Client:
    def __init__(self, port):
        self.sock = socket.create_connection((HOST, port), timeout=2.0)
        self.buf = b""

    def send(self, data):
        if isinstance(data, str):
            data = data.encode()
        self.sock.sendall(data)

    def _fill(self, deadline):
        remaining = deadline - time.time()
        if remaining <= 0:
            raise AssertionError("timeout, buffer=%r" % self.buf)
        self.sock.settimeout(remaining)
        try:
            chunk = self.sock.recv(4096)
        except socket.timeout:
            raise AssertionError("timeout, buffer=%r" % self.buf)
        if not chunk:
            raise AssertionError("connection closed, buffer=%r" % self.buf)
        self.buf += chunk

    def expect(self, needle, timeout=2.0):
        if isinstance(needle, str):
            needle = needle.encode()
        deadline = time.time() + timeout
        while needle not in self.buf:
            self._fill(deadline)
        return self.buf

    def expect_after(self, needle, previous_length, timeout=2.0):
        if isinstance(needle, str):
            needle = needle.encode()
        deadline = time.time() + timeout
        while needle not in self.buf[previous_length:]:
            self._fill(deadline)
        return self.buf

    def expect_eof(self, timeout=2.0):
        deadline = time.time() + timeout
        while True:
            remaining = deadline - time.time()
            if remaining <= 0:
                raise AssertionError("connection stayed open, buffer=%r" % self.buf)
            self.sock.settimeout(remaining)
            try:
                chunk = self.sock.recv(4096)
            except socket.timeout:
                raise AssertionError("connection stayed open, buffer=%r" % self.buf)
            if not chunk:
                return
            self.buf += chunk

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


def register(port, nick, user=None):
    user = user or nick
    c = Client(port)
    c.send("PASS %s\r\nNICK %s\r\nUSER %s 0 * :%s Real\r\n"
           % (PASSWORD, nick, user, nick))
    c.expect("001")
    c.expect("004")
    return c


@contextlib.contextmanager
def running_server():
    port = free_port()
    proc = subprocess.Popen(
        [SERVER, str(port), PASSWORD],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    try:
        deadline = time.time() + 3.0
        while True:
            if proc.poll() is not None:
                raise RuntimeError("server exited during startup")
            try:
                probe = socket.create_connection((HOST, port), timeout=0.2)
                probe.close()
                break
            except OSError:
                if time.time() > deadline:
                    raise RuntimeError("server did not start listening")
                time.sleep(0.02)
        yield port, proc
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=2)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


def test_registration(port):
    c = register(port, "alice")
    c.expect(":Welcome to the ft_irc Network, alice!")
    c.close()


def test_wrong_password(port):
    c = Client(port)
    c.send("PASS wrong\r\n")
    c.expect(" 464 ")
    c.expect("Password incorrect")
    c.expect_eof()
    c.close()


def test_nick_errors(port):
    c = Client(port)
    c.send("NICK\r\n")
    c.expect(" 431 ")

    c.send("NICK bad*nick\r\n")
    c.expect(" 432 ")

    c.send("NICK 1alice\r\n")
    c.expect(" 432 ")

    c.send("NICK abcdefghij\r\n")  # 10 chars, max is 9
    c.expect(" 432 ")

    c.close()


def test_duplicate_nick(port):
    first = register(port, "alice")
    second = Client(port)
    second.send("PASS %s\r\nNICK alice\r\n" % PASSWORD)
    second.expect(" 433 ")
    first.close()
    second.close()


def test_nick_casemapping(port):
    first = register(port, "Foo")
    second = Client(port)
    second.send("PASS %s\r\nNICK fOO\r\n" % PASSWORD)
    second.expect(" 433 ")
    first.close()
    second.close()


def test_special_nick(port):
    c = Client(port)
    c.send("PASS %s\r\nNICK [alice\r\nUSER alice 0 * :Alice\r\n" % PASSWORD)
    c.expect(" 001 ")
    c.close()


def test_rst_after_reply(port):
    # Close with RST while the server still has a reply queued. The server
    # must survive the failed send (SIGPIPE ignored, poll-driven write).
    r = socket.create_connection((HOST, port), timeout=2.0)
    r.sendall(b"PASS wrong\r\n")
    r.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    r.close()

    time.sleep(0.2)
    check = register(port, "kate")
    check.close()


def test_user_errors(port):
    c = Client(port)
    c.send("PASS %s\r\nNICK alice\r\nUSER alice 0 *\r\n" % PASSWORD)
    c.expect(" 461 ")
    c.close()

    c = register(port, "bob")
    c.send("USER bob 0 * :Bob\r\n")
    c.expect(" 462 ")
    c.close()


def test_ping(port):
    c = Client(port)
    c.send("PING :token-123\r\n")
    c.expect(" PONG ")
    c.expect("token-123")
    c.close()


def test_lf_only(port):
    c = Client(port)
    c.send("PASS %s\nNICK carol\nUSER carol 0 * :Carol\n" % PASSWORD)
    c.expect(" 001 ")
    c.close()


def test_split_packets(port):
    c = Client(port)
    c.send("PA")
    time.sleep(0.03)
    c.send("SS %s\r" % PASSWORD)
    time.sleep(0.03)
    c.send("\nNICK dave\r\nUSER dave 0 * :Dave\r\n")
    c.expect(" 001 ")
    c.close()


def test_overlong_line(port):
    c = register(port, "erin")
    c.send("X" * 600 + "\r\n")
    c.expect(" 417 ")
    c.close()


def test_pre_registration_command(port):
    c = Client(port)
    c.send("MOTD\r\n")
    c.expect(" 451 ")
    c.close()


def test_unknown_command(port):
    c = register(port, "frank")
    c.send("NOPE\r\n")
    c.expect(" 421 ")
    c.close()


def test_quit(port):
    c = register(port, "grace")
    c.send("QUIT :bye now\r\n")
    c.expect("ERROR")
    c.expect("bye now")
    c.expect_eof()
    c.close()


def test_eof_with_pending_command(port):
    c = Client(port)
    c.send("PASS %s\r\nNICK henry\r\n" % PASSWORD)
    c.close()

    # The server must survive and keep serving new clients.
    time.sleep(0.1)
    check = register(port, "irene")
    check.close()


def test_motd_lusers_version(port):
    c = register(port, "judy")
    c.send("MOTD\r\n")
    c.expect(" 375 ")
    c.expect(" 372 ")
    c.expect(" 376 ")

    c.send("LUSERS\r\n")
    c.expect(" 251 ")
    c.expect(" 255 ")

    c.send("VERSION\r\n")
    c.expect(" 351 ")

    c.send("WHO\r\n")
    c.expect(" 315 ")

    c.send("WHOIS judy\r\n")
    c.expect(" 311 ")
    c.expect(" 318 ")
    c.close()


def test_channel_join_messages_and_part(port):
    alice = register(port, "alice")
    bob = register(port, "bob")

    alice.send("JOIN #room\r\n")
    alice.expect(" 353 alice = #room :@alice")
    alice.expect(" 366 alice #room ")

    bob.send("JOIN #ROOM\r\n")
    bob.expect(":bob!bob@127.0.0.1 JOIN :#room")
    alice.expect(":bob!bob@127.0.0.1 JOIN :#room")

    alice.send("PRIVMSG #room :hello channel\r\n")
    bob.expect(":alice!alice@127.0.0.1 PRIVMSG #room :hello channel")
    bob.send("NOTICE #room :quiet hello\r\n")
    alice.expect(":bob!bob@127.0.0.1 NOTICE #room :quiet hello")

    bob.send("PRIVMSG alice :private hello\r\n")
    alice.expect(":bob!bob@127.0.0.1 PRIVMSG alice :private hello")

    bob.send("PART #room :goodbye\r\n")
    bob.expect(":bob!bob@127.0.0.1 PART #room :goodbye")
    alice.expect(":bob!bob@127.0.0.1 PART #room :goodbye")
    bob.send("PRIVMSG #room :not a member\r\n")
    bob.expect(" 404 ")

    alice.close()
    bob.close()


def test_channel_modes_invite_topic_and_kick(port):
    alice = register(port, "alice")
    bob = register(port, "bob")
    carol = register(port, "carol")

    alice.send("JOIN #secure\r\n")
    alice.expect(" 353 ")
    alice.send("MODE #secure +itkl secret 2\r\n")
    alice.expect(" MODE #secure +itkl secret 2")
    alice.send("TOPIC #secure :operators only\r\n")
    alice.expect(" TOPIC #secure :operators only")

    bob.send("JOIN #secure secret\r\n")
    bob.expect(" 473 ")
    alice.send("INVITE bob #secure\r\n")
    alice.expect(" 341 alice bob #secure")
    bob.expect(":alice!alice@127.0.0.1 INVITE bob :#secure")

    bob.send("JOIN #secure wrong\r\n")
    bob.expect(" 475 ")
    bob.send("JOIN #secure secret\r\n")
    bob.expect(":bob!bob@127.0.0.1 JOIN :#secure")
    alice.expect(":bob!bob@127.0.0.1 JOIN :#secure")

    previous_length = len(bob.buf)
    bob.send("INVITE carol #secure\r\n")
    bob.expect_after(" 482 ", previous_length)
    previous_length = len(bob.buf)
    bob.send("TOPIC #secure :unauthorized\r\n")
    bob.expect_after(" 482 ", previous_length)
    previous_length = len(bob.buf)
    bob.send("KICK #secure alice :unauthorized\r\n")
    bob.expect_after(" 482 ", previous_length)

    alice.send("MODE #secure +o bob\r\n")
    alice.expect(" MODE #secure +o bob")
    bob.expect(" MODE #secure +o bob")
    bob.send("TOPIC #secure :bob is operator\r\n")
    bob.expect(" TOPIC #secure :bob is operator")
    alice.expect(" TOPIC #secure :bob is operator")

    alice.send("MODE #secure -o bob\r\n")
    alice.expect(" MODE #secure -o bob")
    bob.expect(" MODE #secure -o bob")
    previous_length = len(bob.buf)
    bob.send("KICK #secure alice :not an operator\r\n")
    bob.expect_after(" 482 ", previous_length)
    alice.send("MODE #secure +o bob\r\n")
    alice.expect(" MODE #secure +o bob")
    bob.expect(" MODE #secure +o bob")

    alice.send("INVITE carol #secure\r\n")
    alice.expect(" 341 alice carol #secure")
    carol.expect(" INVITE carol :#secure")
    carol.send("JOIN #secure secret\r\n")
    carol.expect(" 471 ")
    carol.send("MODE #secure\r\n")
    carol.expect(" 324 carol #secure +itkl * 2")

    alice.send("MODE #secure -itkl\r\n")
    alice.expect(" MODE #secure -itkl")
    carol.send("JOIN #secure\r\n")
    carol.expect(":carol!carol@127.0.0.1 JOIN :#secure")

    bob.send("KICK #secure alice :removed\r\n")
    bob.expect(":bob!bob@127.0.0.1 KICK #secure alice :removed")
    alice.expect(":bob!bob@127.0.0.1 KICK #secure alice :removed")
    carol.close()
    bob.close()
    alice.close()


def test_channel_topic_mode_query_and_join_zero(port):
    alice = register(port, "alice")
    bob = register(port, "bob")
    alice.send("JOIN #one,#two\r\n")
    alice.expect(" 366 alice #one ")
    alice.expect(" 366 alice #two ")
    bob.send("JOIN #one\r\n")
    bob.expect(" 366 bob #one ")

    alice.send("MODE #one\r\n")
    alice.expect(" 324 alice #one +")
    alice.send("TOPIC #one :first topic\r\n")
    alice.expect(" TOPIC #one :first topic")
    bob.send("TOPIC #one\r\n")
    bob.expect(" 332 bob #one :first topic")

    alice.send("JOIN 0\r\n")
    bob.expect(":alice!alice@127.0.0.1 PART #one :Leaving all channels")
    alice.send("JOIN #one\r\n")
    alice.expect(" 366 alice #one ")

    alice.close()
    bob.close()


def test_channel_nick_quit_and_operator_cleanup(port):
    alice = register(port, "alice")
    bob = register(port, "bob")

    alice.send("JOIN #events\r\n")
    alice.expect(" 366 alice #events ")
    bob.send("JOIN #events\r\n")
    bob.expect(" 366 bob #events ")
    alice.send("MODE #events +t\r\n")
    alice.expect(" MODE #events +t")

    alice.send("NICK alice2\r\n")
    alice.expect(":alice!alice@127.0.0.1 NICK :alice2")
    bob.expect(":alice!alice@127.0.0.1 NICK :alice2")
    alice.send("QUIT :goodbye\r\n")
    alice.expect_eof()
    bob.expect(":alice2!alice@127.0.0.1 QUIT :goodbye")

    bob.send("TOPIC #events :operator transferred\r\n")
    bob.expect(":bob!bob@127.0.0.1 TOPIC #events :operator transferred")
    alice.close()
    bob.close()


TESTS = [
    test_registration,
    test_wrong_password,
    test_nick_errors,
    test_duplicate_nick,
    test_nick_casemapping,
    test_special_nick,
    test_rst_after_reply,
    test_user_errors,
    test_ping,
    test_lf_only,
    test_split_packets,
    test_overlong_line,
    test_pre_registration_command,
    test_unknown_command,
    test_quit,
    test_eof_with_pending_command,
    test_motd_lusers_version,
    test_channel_join_messages_and_part,
    test_channel_modes_invite_topic_and_kick,
    test_channel_nick_quit_and_operator_cleanup,
    test_channel_topic_mode_query_and_join_zero,
]


def main():
    failures = 0
    for test in TESTS:
        try:
            with running_server() as (port, proc):
                test(port)
                if proc.poll() is not None:
                    raise AssertionError("server exited with %s" % proc.returncode)
            print("PASS  %s" % test.__name__)
        except Exception as exc:
            failures += 1
            print("FAIL  %s: %s" % (test.__name__, exc))
    print("\n%d passed, %d failed" % (len(TESTS) - failures, failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

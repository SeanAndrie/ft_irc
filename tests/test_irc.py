#!/usr/bin/env python3
"""Socket-level tests for the ft_irc registration milestone.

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

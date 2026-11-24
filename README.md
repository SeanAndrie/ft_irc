*This project has been created as part of the 42 curriculum by sgadinga, mtangalv, and nanasser.*

# ft_irc

## Description

`ft_irc` is an IRC server written from scratch in C++98. It accepts TCP
connections from standard IRC clients, handles the RFC 2812 message framing,
and implements the registration handshake (`PASS`, `NICK`, `USER`), `QUIT`,
`PING`/`PONG`, and the basic informational commands a client needs to connect
(`CAP`, `MOTD`, `LUSERS`, `VERSION`, `WHO`, `WHOIS`). It also supports channel
membership and messaging (`JOIN`, `PART`, `PRIVMSG`, `NOTICE`) and channel
operator features (`KICK`, `INVITE`, `TOPIC`, `MODE`).

The server is single-threaded and event-driven: one `poll()` call drives the
listening socket, every client read and every client write. All sockets are
non-blocking, no forking is used, and `errno` is never consulted after a
`recv()` or `send()`.

Channel modes implemented are invite-only (`i`), topic restriction (`t`),
channel key (`k`), operator status (`o`), and user limit (`l`). Channel names
are case-insensitive, and clients receive the channel member list when joining.

## Instructions

Build the server with the provided Makefile:

```sh
make
```

Run it with a listening port and a connection password:

```sh
./ircserv <port> <password>
```

Example:

```sh
./ircserv 6667 mypassword
```

Then connect with an IRC client, for example:

```sh
nc -C 127.0.0.1 6667
PASS mypassword
NICK alice
USER alice 0 * :Alice
```

Other Makefile rules: `make clean`, `make fclean`, `make re`, and
`make test` (runs the Python socket test suite in `tests/`, including channel
membership, messaging, permissions, and mode checks).

## Resources

- RFC 2812 - Internet Relay Chat: Client Protocol
  <https://datatracker.ietf.org/doc/html/rfc2812>
- RFC 1459 - Internet Relay Chat Protocol
  <https://datatracker.ietf.org/doc/html/rfc1459>
- Modern IRC documentation (IRCv3 reference for client compatibility)
  <https://modern.ircdocs.horse/>
- `poll(2)`, `recv(2)`, `send(2)` and `socket(7)` Linux manual pages.

### AI usage

AI assistance was used to review the event loop against the project
requirements, to identify protocol and socket-handling bugs (including the
`errno`-after-`recv`/`send` rule, `SIGPIPE` handling, and the RFC 2812
nickname grammar), and to draft the socket-level test suite. All generated
code was reviewed, compiled with `-Wall -Wextra -Werror -std=c++98`, and
validated with the tests in `tests/`.

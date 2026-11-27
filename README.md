*This project has been created as part of the 42 curriculum by sgadinga, mtangalv, and nanasser.*

# ft_irc

## Description

`ft_irc` is an IRC server written from scratch in C++98. It accepts TCP
connections from standard IRC clients, handles the RFC 2812 message framing,
and implements the registration handshake (`PASS`, `NICK`, `USER`), `QUIT`,
`PING`/`PONG`, and the informational commands a client needs to connect
(`CAP`, `MOTD`, `LUSERS`, `VERSION`, `WHO`, `WHOIS`, `NAMES`, `LIST`). It also
supports channel membership and messaging (`JOIN`, `PART`, `PRIVMSG`, `NOTICE`)
and channel operator features (`KICK`, `INVITE`, `TOPIC`, `MODE`).

The server is single-threaded and event-driven: one `poll()` call drives the
listening socket, every client read and every client write. All sockets are
non-blocking, no forking is used, and `errno` is never consulted after a
`recv()` or `send()`. Outbound lines are capped at 510 bytes plus CRLF.

User modes implemented are invisible (`i`, including the `USER` numeric
bitmask bit 8 and runtime `MODE <nick> +/-i`). Channel modes implemented are
invite-only (`i`), topic restriction (`t`), channel key (`k`), operator status
(`o`), and user limit (`l`). Channel names are case-insensitive; clients receive
`332`/`333` topic replies and `353`/`366` name replies when joining. Removing
the last operator with `MODE -o` promotes another member; a sole operator
cannot deop themselves into an unmanaged channel.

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
`make test` (runs the Python socket test suite in `tests/`, including the irssi
handshake, registration numerics, user/channel modes, visibility, and channel
behavior).

## irssi compatibility

The server name is `ftirc.local`. Registration sends RFC-shaped `001`-`005`
replies, including `005` ISUPPORT tokens for `CHANTYPES`, `PREFIX`,
`CHANMODES`, `CASEMAPPING`, and `NETWORK`. CAP requests are answered with
single-line `LS`/`LIST` replies and empty-capability negotiation, so irssi
completes registration instead of waiting for a multiline CAP response.

To smoke-test with irssi:

```sh
make re
./ircserv 6667 mypassword
```

In a second terminal:

```sh
irssi -c 127.0.0.1 -p 6667 -n alice
```

Inside irssi, connect with `/connect 127.0.0.1 6667 mypassword` if needed, then
check `/rawlog open`, `/names`, `/who`, `/whois alice`, `/mode alice +i`,
`/motd`, `/lusers`, `/version`, `/topic`, `/quote list` (to see the server's
`321`-`323` LIST reply), `/invite`, `/op`, `/kick`, and `/msg`.

Deliberate deviations and leniencies are documented here for reproducibility:
bare-LF input is accepted, overlong input lines get `417`, PASS may arrive in
any order before registration, and `341` uses `<nick> <channel>` ordering to
match irssi's `event_sent_invite` handler. Ban-list queries (`MODE #chan b`)
return an empty `368` list because bans are not implemented; this avoids a
spurious `472` when irssi joins a channel. SASL, WHOX, AWAY, and multiline CAP
are intentionally not implemented.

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

# Message component

## 1. Role in the project

`Message` is the protocol parser for one already-framed IRC line. It converts a raw line such as:

```irc
:alice!user@host PRIVMSG #room :hello there
```

into a small value object containing a prefix, an uppercased command, and a vector of parameters.

It also provides two validation helpers used throughout the server:

- `isValidNick()` — RFC 2812 nickname grammar
- `toIrcLower()` — RFC 1459 casemapping

The module performs no I/O and does not generate replies. `Server` removes the CRLF/LF framing and passes a single line to `parseMessage()`.

Related files:

- `includes/Message.hpp`
- `src/Message.cpp`
- Caller: [`Server.md`](Server.md#5-parsing-and-dispatch)
- High-level overview: [`IMPLEMENTATION.md`](IMPLEMENTATION.md)

---

## 2. Structure and free functions

### 2.1 `Message` struct

```cpp
struct Message {
    std::string prefix;
    std::string command;
    std::vector<std::string> params;

    Message();
};
```

| Field | Meaning |
|---|---|
| `prefix` | Optional `:`-prefixed source; parsed but never trusted |
| `command` | Uppercased command name, e.g. `JOIN` |
| `params` | Up to 15 parameters; the last may be a trailing parameter |

The default constructor initializes all three members to empty values.

### 2.2 Free functions

| Function | Purpose |
|---|---|
| `bool parseMessage(const std::string& line, Message& out)` | Parses a complete line into `out`; returns `false` only when no command can be found |
| `bool isValidNick(const std::string& nick)` | Validates nickname syntax |
| `std::string toIrcLower(const std::string& str)` | Applies RFC 1459 casemapping |

File-local helpers in `Message.cpp`:

| Helper | Purpose |
|---|---|
| `isLetter(c)` | ASCII `A-Z` / `a-z` |
| `isDigit(c)` | ASCII `0-9` |
| `isSpecial(c)` | RFC 2812 specials: `[`–`` ` `` and `{`–`}` |
| `toUpper(str)` | Uppercases command text with ASCII-only rules |

---

## 3. RFC 2812 adherence

### 3.1 Message grammar

The parser implements RFC 2812 §2.3.1:

```text
message  = [ ":" prefix SPACE ] command [ params ] CRLF
command  = 1*ALPHA / 3DIGIT
params   = *14( SPACE middle ) [ SPACE ":" trailing ]
```

Notes:

- The caller removes the terminating `\r\n` or `\n` before parsing.
- Leading spaces are skipped as a leniency.
- The command is uppercased so dispatch is case-insensitive.
- A maximum of 15 parameters is stored.
- A parameter beginning with `:` consumes the rest of the line as a single trailing parameter.

### 3.2 Nickname grammar

RFC 2812 defines:

```text
nickname = ( letter / special ) *8( letter / digit / special / "-" )
```

`isValidNick()` enforces:

1. Non-empty.
2. Maximum 9 characters.
3. First character is a letter or RFC special.
4. Remaining characters are letters, digits, RFC specials, or `-`.
5. Wildcards `*` and `?` are rejected because they are not in the grammar.

RFC specials are `%x5B-60 / %x7B-7D`, i.e. `[`, `\`, `]`, `^`, `_`, `` ` ``, `{`, `|`, `}`.

### 3.3 Casemapping

`005` advertises `CASEMAPPING=rfc1459`, and `toIrcLower()` implements it:

| Upper | Lower |
|---|---|
| `A`–`Z` | `a`–`z` |
| `[` | `{` |
| `]` | `}` |
| `\` | `|` |
| `~` | `^` |

`Server` uses this for nickname and channel lookup keys, and for `WHO` wildcard matching.

---

## 4. Parsing in detail

### 4.1 Step-by-step

Given:

```irc
:alice!u@h PRIVMSG #room #ops :hello world
```

1. Skip leading SPACE characters.
2. If the first byte is `:`, read until the next SPACE and store it in `prefix`.
3. Skip SPACE characters after the prefix.
4. Read the command until the next SPACE.
5. Uppercase the command and store it.
6. Loop over the remainder:
   - Skip SPACE characters.
   - Stop at end of line.
   - Stop once 15 parameters have been stored.
   - If the next byte is `:`, store everything after it as the trailing parameter and stop.
   - Otherwise read until the next SPACE as a middle parameter.

Result:

```text
prefix  = "alice!u@h"
command = "PRIVMSG"
params  = ["#room", "#ops", "hello world"]
```

### 4.2 Middle vs trailing parameters

| Input | Parsed `params` |
|---|---|
| `JOIN #a,#b` | `["#a,#b"]` |
| `JOIN #room key` | `["#room", "key"]` |
| `TOPIC #room :new topic here` | `["#room", "new topic here"]` |
| `PRIVMSG alice :` | `["alice", ""]` |
| `USER u 8 * :Alice Smith` | `["u", "8", "*", "Alice Smith"]` |

A colon inside a trailing parameter is literal:

```irc
PRIVMSG #room :see http://example.com:8080
```

becomes `["#room", "see http://example.com:8080"]`.

A colon that does not begin a parameter is just a middle-parameter character:

```irc
MODE #room +k a:b
```

becomes `["#room", "+k", "a:b"]`.

### 4.3 Failure behavior

`parseMessage()` returns `false` only when it cannot find a command token. In practice, `Server::processMessages()` has already ignored empty lines, so failures are rare.

The parser itself does not reject long lines. `Server` enforces `MAX_LINE = 510` before calling it and replies with numeric `417` for overlong input.

### 4.4 Prefix handling

The prefix is parsed for grammar fidelity but is never used for authorization or identity. Every outgoing line uses `Client::getPrefix()`, which the server constructs from its own state. A client therefore cannot spoof another user's prefix by including one on input.

---

## 5. Networking concepts

`Message` has no sockets, no buffers of its own, and no syscalls. Its place in the receive path is:

```text
recv() -> Client::inBuffer_ -> Server::processMessages() -> parseMessage()
```

It receives a `std::string` line with no line terminator. CRLF handling, bare-LF tolerance, buffer limits, and partial reads are all handled by `Server` and `Client`.

---

## 6. Where the parser is used

| Server area | Use of `Message` |
|---|---|
| Dispatch | `command` selects a handler from `Server::handlers_` |
| Registration | `params[0]` supplies password/nick; `params[3]` supplies real name |
| Channels | `params[0]` supplies channel names/keys; later params supply modes and targets |
| Messaging | `params[0]` supplies recipients; `params[1]` supplies message text |
| Numeric errors | `command` is echoed in numeric `421` |

`isValidNick()` is called by `cmdNick()`. `toIrcLower()` is used for nick/channel maps, `MODE` target comparison, invite lookup, WHO masks, and USER bitmask parsing support.

---

## 7. Limitations

- IRCv3 message tags (`@tag=value`) are not parsed.
- Client prefixes are parsed but ignored.
- No CTCP or DCC decoding is performed.
- No SASL payload handling is performed.
- Command validation is limited to parsing; semantic validation belongs to `Server`.
- Overlong-line rejection is performed by `Server`, not by `Message`.

These limitations are deliberate: the server targets RFC 2812 plus the minimal IRCv3 CAP exchange needed by irssi 1.4.5.

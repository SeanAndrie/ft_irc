# Client component

## 1. Role in the project

`Client` is the per-connection state object. One instance exists for every accepted socket. It stores identity, registration progress, visibility state, and the two byte buffers used by non-blocking I/O.

It does **not**:

- Call `recv()` or `send()`
- Parse IRC messages
- Own channels or operators
- Generate numeric replies

Those responsibilities belong to `Server`. The class is deliberately a state container with small accessors.

Related files:

- `includes/Client.hpp`
- `src/Client.cpp`
- Server integration: [`Server.md`](Server.md)
- High-level overview: [`IMPLEMENTATION.md`](IMPLEMENTATION.md)

---

## 2. Class breakdown

### 2.1 Private data members

| Member | Type | Purpose |
|---|---|---|
| `fd_` | `int` | Accepted socket descriptor; `-1` in the default-constructed object |
| `addr_` | `std::string` | Peer address text produced by `inet_ntop()` in `Server` |
| `userName_` | `std::string` | `<user>` field from `USER` |
| `nickName_` | `std::string` | Current nickname from `NICK` |
| `realName_` | `std::string` | Trailing real name from `USER` |
| `inBuffer_` | `std::string` | Raw bytes received but not yet fully parsed |
| `outBuffer_` | `std::string` | Bytes queued for `send()` |
| `regFlags_` | `unsigned int` | Bitmask of completed registration steps |
| `isOperator_` | `bool` | Legacy/global operator flag; channel ops are tracked in `Channel` |
| `closing_` | `bool` | True when the connection should be closed after draining output |
| `welcomed_` | `bool` | Latch ensuring `001`–`005` are sent once |
| `invisible_` | `bool` | User mode `+i` state |

The copy constructor and copy assignment operator are private and not implemented. Client objects are owned by `Server::clients_` and must not be copied.

### 2.2 Registration bitmask

```cpp
enum RegState {
    NONE = 0,
    NICK = 1 << 0,
    USER = 1 << 1,
    PASS = 1 << 2
};
```

`isRegistered()` is true only when all three bits are set:

```cpp
(regFlags_ & (PASS | NICK | USER)) == (PASS | NICK | USER)
```

This bitmask permits PASS to arrive in any order relative to NICK and USER. `Server::maybeWelcome()` is called after each successful step and sends the welcome burst only once `isRegistered()` is true and `welcomed_` is false.

### 2.3 Constructors and destructor

| Function | Purpose |
|---|---|
| `Client(void)` | Empty client with `fd_ = -1`, empty identity, `NONE` flags |
| `Client(int fd, const std::string& addr)` | Real accepted connection with peer address |
| `~Client(void)` | No-owned-resource cleanup; `Server` closes the fd |

### 2.4 Identity getters

| Function | Return |
|---|---|
| `getFildes()` | Socket descriptor |
| `getAddr()` | Peer address string |
| `getUserName()` | Username, possibly empty before `USER` |
| `getNickName()` | Nickname, possibly empty before `NICK` |
| `getRealName()` | Real name, possibly empty before `USER` |
| `getPrefix()` | `<nick>!<user>@<host>` with fallbacks `*` and `~` |

`getPrefix()` is used for every client-facing command broadcast:

```cpp
std::string nick = nickName_.empty() ? "*" : nickName_;
std::string user = userName_.empty() ? "~" : userName_;
return nick + "!" + user + "@" + addr_;
```

### 2.5 State getters

| Function | Meaning |
|---|---|
| `isOperator()` | Global operator flag; not the source of truth for channel ops |
| `isRegistered()` | All of PASS, NICK, and USER completed |
| `isClosing()` | Connection is draining or waiting for removal |
| `isWelcomed()` | Welcome numerics already sent |
| `isInvisible()` | User mode `+i` is active |
| `hasNick()` | `NICK` bit set |
| `hasUser()` | `USER` bit set |
| `hasPass()` | `PASS` bit set |

### 2.6 Setters

| Function | Effect |
|---|---|
| `setFildes(fd)` | Replaces the descriptor |
| `setOperator(state)` | Sets the global operator flag |
| `setClosing(state)` | Marks/unmarks the client for closure |
| `setWelcomed(state)` | Sets the welcome latch |
| `setInvisible(state)` | Enables/disables `+i` |
| `setRealName(value)` | Stores the real name |
| `setUserName(value)` | Stores the username |
| `setNickName(value)` | Stores the nickname |
| `setUserFlag()` | Sets the `USER` bit |
| `setNickFlag()` | Sets the `NICK` bit |
| `setPassFlag()` | Sets the `PASS` bit |

### 2.7 Buffer management

| Function | Purpose |
|---|---|
| `getInBuffer()` / const overload | Access raw received bytes |
| `getOutBuffer()` / const overload | Access queued outgoing bytes |
| `appendInBuffer(data)` | Append bytes from one `recv()` |
| `appendOutBuffer(data)` | Append formatted reply/broadcast data |
| `clearInBuffer()` | Drop all unparsed input |
| `clearOutBuffer()` | Drop all queued output |
| `eraseInBuffer(pos, len)` | Remove consumed input |
| `eraseOutBuffer(pos, len)` | Remove bytes actually sent |

Mutable references are intentional: `Server` needs to consume input and trim sent output efficiently.

---

## 3. RFC 2812 adherence

| RFC concept | Implementation |
|---|---|
| Prefix format | `getPrefix()` returns `nick!user@host` per RFC 2812 §2.3.1 |
| Registration triple | `PASS`, `NICK`, `USER` tracked independently; welcome after all three |
| Nick validation | Performed by `isValidNick()` in `Message.cpp` before `setNickName()` |
| User mode `i` | Stored in `invisible_`, reported by numeric `221` |
| Wildcard/fallback identity | `*` when nick unknown, `~` when username unknown |

The server never trusts a client-supplied prefix. `Message::prefix` is parsed but discarded; every outgoing prefix is generated by `Client::getPrefix()`.

---

## 4. Networking concepts

`Client` does not perform syscalls, but it is shaped by the server's non-blocking model.

- `fd_` is the identity used by `Server::clients_` and `Server::pfds_`.
- `addr_` is a printable IPv4 address created once with `inet_ntop()` during `accept()`.
- `inBuffer_` absorbs partial lines. `Server::processMessages()` extracts complete `\n`-terminated lines and erases them with `eraseInBuffer()`.
- `outBuffer_` absorbs partial writes. `Server::handleClientWrite()` erases only the byte count returned by `send()`.
- `closing_` supports graceful shutdown: reading stops, but queued output is drained before `close()`.
- Input overflow (`MAX_IN_BUFFER`) clears `inBuffer_` and schedules closure.
- Output overflow (`MAX_OUT_BUFFER`) clears `outBuffer_` and schedules closure.

See [`Server.md`](Server.md#3-networking-concepts) for the syscall-level description.

---

## 5. Parsing responsibility

There is no parser in `Client`. Its role in the parsing pipeline is:

```text
recv() bytes
    -> Client::appendInBuffer()
    -> Server::processMessages() finds '\n'
    -> line stripped of trailing '\r'
    -> Message::parseMessage()
    -> Server::handleCommand()
    -> Client::eraseInBuffer() already done by processMessages()
```

This separation keeps framing (`\n`, `\r\n`, overlong lines) in `Server`, grammar in `Message`, and state in `Client`.

---

## 6. Commands that mutate client state

| Command | Fields/flags changed |
|---|---|
| `PASS` | `regFlags_ |= PASS` via `setPassFlag()` |
| `NICK` | `nickName_`; `regFlags_ |= NICK`; optional broadcast using the old prefix |
| `USER` | `userName_`, `realName_`, `invisible_`, `regFlags_ |= USER` |
| `MODE <nick> +i/-i` | `invisible_` |
| `QUIT` | `closing_`, then removal by `Server` |
| `PING` / `CAP` / `PRIVMSG` | No persistent state change |
| `INVITE` | Invitation is stored in `Channel`, not in `Client` |
| `JOIN` / `PART` / `KICK` | Membership is stored in `Channel`, not in `Client` |

---

## 7. Invariants

- `isRegistered()` is true exactly when all three registration bits are set.
- `welcomed_` transitions from false to true once and never back.
- `closing_` prevents further reads and command dispatch.
- `getPrefix()` is safe before registration because it substitutes `*` and `~`.
- `invisible_` affects `LUSERS`, `WHO`, and operator-set user mode replies.
- Channel operator status is not stored here; `isOperator_` is not consulted for channel privilege checks.
- Copying a client would duplicate an owned descriptor and is therefore disabled.

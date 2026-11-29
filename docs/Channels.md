# Channels component

## 1. Role in the project

The `Channel` class represents one IRC channel. It owns all state that is meaningful only inside that channel:

- Membership
- Operator status
- Invitations
- Topic text, setter, and timestamp
- Key
- User limit
- `i` and `t` mode flags

It performs no I/O, parsing, or reply generation. Those are handled by [`Server.md`](Server.md). Each `Client` may belong to many channels, but a `Channel` stores only descriptors and pointers to its members.

Related files:

- `includes/Channel.hpp`
- `src/Channel.cpp`
- Client state: [`Client.md`](Client.md)
- High-level overview: [`IMPLEMENTATION.md`](IMPLEMENTATION.md)

---

## 2. Class breakdown

### 2.1 Private data members

| Member | Type | Purpose |
|---|---|---|
| `name_` | `std::string` | Display name as first received, e.g. `#Room` |
| `topic_` | `std::string` | Current topic; empty means "no topic" |
| `topicSetter_` | `std::string` | Client prefix that last set the topic; defaults to `*` |
| `topicTime_` | `unsigned long` | Unix time of the last topic change; defaults to `0` |
| `key_` | `std::string` | Channel key/password; empty means no key |
| `members_` | `std::map<int, Client*>` | Members keyed by file descriptor |
| `operators_` | `std::set<int>` | Member descriptors with operator status |
| `invitations_` | `std::set<int>` | Descriptors invited to an invite-only channel |
| `inviteOnly_` | `bool` | Mode `+i` |
| `topicRestricted_` | `bool` | Mode `+t` |
| `hasLimit_` | `bool` | Whether a user limit is active |
| `userLimit_` | `std::size_t` | Numeric limit; meaningful only when `hasLimit_` is true |

The copy constructor and copy assignment operator are private and not implemented because channels are owned by `Server::channels_` and contain state that must not be duplicated.

### 2.2 Constructor and destructor

```cpp
explicit Channel(const std::string& name);
~Channel(void);
```

Initial state:

- Empty topic, setter `*`, time `0`
- Empty key and empty member/operator/invitation collections
- `inviteOnly_ = false`, `topicRestricted_ = false`
- `hasLimit_ = false`, `userLimit_ = 0`

### 2.3 Queries

| Function | Meaning |
|---|---|
| `getName()` | Channel display name |
| `getTopic()` | Topic text |
| `getTopicSetter()` | Prefix stored by `TOPIC` |
| `getTopicTime()` | Unix timestamp stored by `TOPIC` |
| `getKey()` | Current key or empty string |
| `getUserLimit()` | Configured limit |
| `isInviteOnly()` | `+i` state |
| `isTopicRestricted()` | `+t` state |
| `hasLimit()` | Whether `+l` is active |
| `isEmpty()` | No members |
| `isFull()` | `hasLimit_ && members_.size() >= userLimit_` |
| `hasMember(fd)` | Descriptor is in `members_` |
| `isOperator(fd)` | Descriptor is in `operators_` |
| `hasOperators()` | At least one operator remains |
| `isInvited(fd)` | Descriptor is in `invitations_` |
| `getMembers()` | Const reference to the member map |

`isFull()` uses `>=` rather than `==`, so a lowered limit below the current member count still blocks new joins.

### 2.4 Membership management

| Function | Behavior |
|---|---|
| `addMember(client, makeOperator)` | Inserts `fd → &client`; optionally inserts into `operators_`; returns `false` on duplicate |
| `removeMember(fd)` | Erases from `members_`, `operators_`, and `invitations_`; returns `false` if absent |
| `setOperator(fd, enabled)` | Adds/removes operator status, but only for an existing member |
| `promoteFirstMember()` | If no operators remain and members exist, promotes `members_.begin()->first` |

`Server` calls `promoteFirstMember()` after `PART`, `QUIT`, `KICK`, and channel `MODE -o` cleanup.

### 2.5 Topic and mode setters

| Function | Behavior |
|---|---|
| `setTopic(topic, setter, setTime)` | Stores all three topic fields together |
| `setKey(key)` | Replaces the key; empty string clears `+k` |
| `setInviteOnly(enabled)` | Sets/clears `+i` |
| `setTopicRestricted(enabled)` | Sets/clears `+t` |
| `setUserLimit(limit)` | Stores a positive limit and sets `hasLimit_ = true` |
| `clearUserLimit()` | Sets `userLimit_ = 0` and `hasLimit_ = false` |

`Server` validates all mode parameters before calling these setters. `Channel` itself does not validate key length or numeric limits.

### 2.6 Invitations

| Function | Behavior |
|---|---|
| `addInvitation(fd)` | Inserts a descriptor into `invitations_` |
| `removeInvitation(fd)` | Erases a descriptor from `invitations_` |

Invitations are consumed on successful `JOIN` by `Server::cmdJoin()`. `removeMember()` also clears them on departure.

---

## 3. RFC 2812 adherence

| RFC concept | Implementation |
|---|---|
| Channel name prefix | `#` or `&`, validated in `Server::isValidChannelName()` |
| Case-insensitive lookup | `Server` stores channels under `toIrcLower(name)` |
| Channel membership | `members_` map keyed by fd |
| Operator prefix | `@` in `353` and `319`, driven by `isOperator()` |
| Topic query | Empty `topic_` produces numeric `331`; otherwise `332` and `333` |
| `+i` | `inviteOnly_`; `473` on unauthorized join |
| `+t` | `topicRestricted_`; `482` on unauthorized topic change |
| `+k` | `key_`; `475` on wrong/missing key, `*` shown to non-members in `324` |
| `+l` | `hasLimit_` and `userLimit_`; `471` when full |
| `+o` | `operators_`; `441`, `482`, and operator-preservation rules enforced by `Server` |
| Invitations | `INVITE` adds an fd; `JOIN` consumes it |
| LIST / NAMES | `Server` reads `getMembers()`, `getTopic()`, and `isOperator()` |

`CASEMAPPING=rfc1459` is advertised in `005`, and `Server` applies `toIrcLower()` to channel lookup keys.

### Supported channel modes

| Mode | Meaning | Parameter | Setter |
|---|---|---|---|
| `i` | Invite-only | none | `setInviteOnly()` |
| `t` | Topic restricted to operators | none | `setTopicRestricted()` |
| `k` | Channel key | required when adding | `setKey()` |
| `l` | User limit | required when adding | `setUserLimit()` / `clearUserLimit()` |
| `o` | Operator status | nickname | `setOperator()` |

Ban lists are not stored. `MODE #chan b` is answered with an empty-list `368` by `Server` for irssi compatibility.

---

## 4. Networking concepts

`Channel` performs no syscalls. Its networking relevance is indirect:

- Members are keyed by the same file descriptors used in `Server::clients_` and `Server::pfds_`.
- `Server::broadcast()` iterates `getMembers()` and queues one line to each `Client`.
- When a client disconnects, `Server::removeFromAllChannels()` calls `removeMember()` and then `delete`s an empty channel.
- Invitations are keyed by fd, so they disappear automatically when the client object is removed.

Because descriptors are reused by the operating system, the server must remove a departing fd from every channel before deleting the `Client`. `Channel` relies on the server to do that.

---

## 5. Parsing responsibility

There is no parser here. `Server` parses and validates:

- Comma-separated channel lists in `JOIN`, `PART`, and `NAMES`
- JOIN keys
- `MODE` mode strings and their parameters
- Nick arguments for `+o`
- Numeric user limits and key length

`Channel` receives already-validated values through its setters. This keeps the class a pure state holder and avoids duplicating RFC checks.

---

## 6. Commands that use channel state

| Command | How `Channel` is used |
|---|---|
| `JOIN` | `findChannel()`, `addMember()`, key/invite/limit checks, `removeInvitation()` |
| `PART` | `hasMember()`, `removeMember()`, broadcast through `getMembers()` |
| `TOPIC` | `setTopic()` or topic getters for `331`/`332`/`333` |
| `NAMES` | `getMembers()` and `isOperator()` for `353` |
| `LIST` | `getMembers()` count and `getTopic()` for `322` |
| `MODE #chan` | Mode-flag getters and setters; `hasOperators()` for promotion |
| `KICK` | Operator check, `removeMember()` |
| `INVITE` | `addInvitation()`, `isInvited()`, `isOperator()` |
| `PRIVMSG` / `NOTICE` | `hasMember()` for channel send permission |
| `QUIT` | `removeMember()` cleanup through `Server` |

---

## 7. Lifecycle rules

1. A channel is created by the first successful `JOIN`.
2. The creator is added with `makeOperator = true`.
3. A successful `JOIN` consumes any pending invitation for that fd.
4. A failed `JOIN` on a newly created channel deletes it again.
5. `PART`, `KICK`, and `QUIT` remove membership.
6. If removal empties the channel, `Server` deletes the `Channel` object.
7. Otherwise, if no operators remain, `promoteFirstMember()` promotes one remaining member.
8. A sole operator cannot be deopped by `MODE -o`; the change is silently ignored.

These rules guarantee that a populated channel always has an operator, except for the deliberate case where the last remaining operator is also the only member and self-deop is ignored.

---

## 8. Invariants

- Every fd in `operators_` or `invitations_` is conceptually tied to a member or pending member; `removeMember()` clears all three sets.
- `userLimit_` is meaningful only when `hasLimit_` is true.
- `topicTime_` is `0` only before any successful `TOPIC` command.
- `topicSetter_` is a full client prefix, not just a nickname.
- Display names may preserve case, while lookup keys are RFC-lowercased by `Server`.
- A populated channel left without operators triggers promotion.
- Empty channels must be deleted by `Server`; `Channel` cannot delete itself.

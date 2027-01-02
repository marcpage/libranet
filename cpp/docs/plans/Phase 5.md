# Libranet C++ Implementation Plan — Phase 5

Version 0.2 • January 2027

---

## 1. Purpose

This document plans user accounts. A person makes an identity on a C++ node, or
signs in there with one made on any node, and uses the applications that need
someone signed in: mail, the user directory, and the collections of `/movie`,
`/tv`, `/music`, and `/photos`.

It is shown on a network of Python nodes and a C++ node. A person made on a
Python node signs in on the C++ node with the same username and password, sees
their own collections there, and sends mail that arrives at the Python node.
The user directory on each node lists people made on the other.

What it takes:

- Drops: making one from a page, and searching one by its target, here and
  across the peers, `/data/drop`
  ([HTTP API §9](../../../docs/specs/HttpApi.md#9-drops)).
- Signing in and out, `/data/session`
  ([§11.4](../../../docs/specs/HttpApi.md#114-signing-in)).
- Signing as a person, `POST /data/signed`
  ([§11.5](../../../docs/specs/HttpApi.md#115-signing-as-a-person)).
  Checking signed content, `GET /data/signed`, came in
  [Phase 3](Phase%203.md).
- Encrypted blocks, `/data/encrypted`
  ([§11.6](../../../docs/specs/HttpApi.md#116-encrypting-a-block) and
  [Bundle Specification §8](../../../docs/specs/BundleSpecification.md#8-encryption-for-a-person)).
- Shunning content, `DELETE` of `/data/{algorithm}/{hash}`
  ([§5.5](../../../docs/specs/HttpApi.md#55-shunned-content)).
- Making an identity and its fallback, `/data/users`, `/data/fallback`, and
  `/config/api/users`
  ([§11.3](../../../docs/specs/HttpApi.md#113-a-persons-identity)).
- Storing a bundle whose JSON a page wrote, the one form of `/data/bundles`
  that the user directory needs
  ([§12.3](../../../docs/specs/HttpApi.md#123-making-and-changing-bundles)).
  The others come in [Phase 6](Phase%206.md).

Trust in what people say and sign comes in [Phase 7](Phase%207.md), and paying
and staking as a person in [Phase 8](Phase%208.md).

The Python node built the same in its
[Phase 4](../../../python/docs/plans/Phase%204.md), Steps 30, 78–82, and 89–93.
Its issues are in the GitHub **C++ Phase 5 - User accounts** milestone.

## 2. Architecture at a Glance

Phase 5 adds no part with a thread of its own. It adds two libraries under
`cpp/src/`:

| Library | Holds |
| --- | --- |
| `drop` | The search for a nonce, and placing a drop at its target |
| `people` | Usernames, key pairs and the blocks that keep them, who is signed in, and encrypting for a person |

Both are apart from `api` because `/config`'s port makes identities too, and
`config` does not use `api`. `node::Node` makes one `drop::Placer` and one
`people::KeyDeriver`, which both ports share, so that the node searches for one
drop, and derives one key, at a time, whichever port is asked
([§21](../../../docs/specs/HttpApi.md#21-request-limits)).

### 2.1 Costly Work

A nonce is searched for on a thread for each core. Python needs a process for
each, as its threads take turns. Each try copies a hasher that has already
taken the content (`crypto::IHasher::clone()`), so only the nonce is hashed.
Tried on an M2 with eight threads, that made about 16 million tries a second,
where one Python process makes 1.4 million. 24 bits take 17 million tries on
average. So `crypto` needs no change.

A search goes on past its seconds until it has the bits asked for, and others
wait behind it. A node that is stopping ends the search under way, and lets go
each request waiting its turn, with `503`. It does not wait for them.

### 2.2 Who May Ask

| Requests | From |
| --- | --- |
| `GET /data/drop`, `GET /data/signed` | Any client |
| `POST /data/drop` | Any client, from a page of the node |
| `/data/session`, `/data/users`, `/data/fallback`, `/data/encrypted`, `/data/bundles`, `POST /data/signed`, `DELETE` of content | A client on this machine, from a page of a trusted application |
| `/config/api/users` | As the rest of `/config` |

A private key is held only in memory, for its session, so a restart signs
everyone out. No password, private key, or session token is in a log, a
message's text, or an error.

### 2.3 Shunned Content

When the node shunned something is a column of the recorder's database, as on
the Python node, beside what else is known of that content. Only the recorder
uses that database, so the rest of the node asks a copy of the list in memory.
`node::Node` reads the list into it before it serves anything, and each
shunning goes in it at once. The recorder then commits that shunning by itself,
rather than with what it has gathered since its last commit, so that a crash
does not undo it
([High-Level Design §4.11](../../../docs/specs/HighLevelDesign.md#411-shunned-content)).

Most of the node never has to ask about it. What answers pages and peers reads
content through a source that leaves out what is shunned, so searches, pushes,
and hand-offs find none of it. What is left is the few places that would look
for it among the peers, take it from one, or hold it in memory. Nodes' public
keys are read beneath that source, as a signature is checked against a key even
when it is shunned. So are backups and builds, as on the Python node.

### 2.4 Case Folding

A username is case-folded
([§11.3](../../../docs/specs/HttpApi.md#113-a-persons-identity)), and two nodes
that fold it differently look for it at different drops. macOS's own folding
was compared with Python's for every character. It differs for the Cherokee
letters and nine Cyrillic ones. utf8proc 2.12 folds every character Python
knows as Python does. So utf8proc, under the MIT license, folds on macOS as
well as on Linux. Normalization stays as it is.

### 2.5 Settings and Messages

The settings gain `network.drop_max_seconds` (60),
`network.drop_max_minimum_bits` (32), `network.session_idle_seconds` (86400),
`network.max_bundles_request_bytes` (4 MiB), and `identity.person_key_bits`
(2048, 3072, and 4096). Each has the Python node's name and default.

The messages gain `data.shunned`, as the Python node names it.

## 3. How to Read the Steps Below

Each step ends in something that can be shown working, which its *Shown by*
says. The work items under it are built in order, though those that do not
depend on each other can be built side by side.

Each work item is one GitHub issue in the **C++ Phase 5 - User accounts**
milestone, and one change, of one of these kinds, which its first words name:

- **Class implementation:** a new class, and its tests.
- **Class modification:** a class that is there now does more, with what the
  rest of the code needs to follow it.
- **Refactoring:** code that does what it did, in another way.

A parser of text from outside the node gets a fuzzer too. Each item names what
it depends on, by work item, and the Python code or step it follows. ⚡ marks an
item that can be started now, as nothing it depends on is left to build. What
the Python node made is kept as known-answer bytes: identity blocks, signed
bundles, and blocks encrypted for a person.

---

## Step 1 — Making a Drop and Finding It

*Shown by:*

```sh
curl -e http://127.0.0.1:8080/ -H 'Content-Type: application/json' \
    -d '{"target": "phase 5", "text": "hello", "seconds": 5,
         "minimum_bits": 24}' \
    http://127.0.0.1:8080/data/drop
```

is `201` after 5 seconds, naming the drop and at least 24 matching bits. A
Python node connected to this one lists it first at `/data/drop/phase%205`. A
second request made meanwhile is answered 5 seconds after the first. A node
told to stop during a search of 60 seconds stops at once.

### 1.1 `app::PageChecks` ⚡

**Refactoring.** Why a request is not served, as `api::StoreHandler` finds it
in helpers of its own: its client is not on this machine, it is from another
site's page, or its body is not said to be JSON. They become a class, which
each endpoint of §2.2 uses, and which also says whether a request is from any
page of the node, or from a trusted application's. Any client may make a drop,
so that check leaves `Host` alone
([§9.6](../../../docs/specs/HttpApi.md#96-making-a-drop-from-a-page)).

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Step
89; `webserver/local_only.py`, `webserver/own_pages.py`.

### 1.2 `web::Server` takes larger bodies where it is told to ⚡

**Class modification.** A handler is registered with the largest body it takes,
or else takes the server's limit as now. A drop's request may be 4 MiB, four
times an object, since its text may compress to fit in one.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Step
89; `MAX_DROP_BODY_BYTES` in `webserver/drop_handler.py`.

### 1.3 `types::Turns` ⚡

**Class implementation.** Lets one caller at a time go, in the order they
asked. Once stopped, it lets go each caller that waits, and refuses each that
comes after.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Step
79; `webserver/costly_work.py`.

### 1.4 `drop::Target` ⚡

**Class implementation.** Where a drop goes: the SHA-256 of a target string's
UTF-8 bytes, as a prefix to search for, how many leading bits a hash shares
with it, and which of two hashes is nearer, by their exclusive or.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Step
89; `DropTarget` in `cas/drops.py`.

### 1.5 `drop::NonceSearch`

**Class implementation.** The nonce that puts content nearest a target
([§9.2](../../../docs/specs/HttpApi.md#92-nonce-usage)): none at all first,
then each count from 0 in decimal, shared out among a thread for each core. It
searches for all the time it is given, and on until it has the bits it must. It
can be stopped from another thread.

**Issue:** not yet created. **Depends on:** 1.4 ⚡. **Python:** Phase 4 Step 89;
`cas/nonce_search.py`, `NonceSearchers` in `cas/drops.py`.

### 1.6 `protocol::DropRequest` ⚡

**Class implementation.** `{"target", "text" or "base64", "seconds",
"minimum_bits", "encrypt"}`, read from JSON. `encrypt` is `{"for": id}` or
`{"username", "password"}`, with a password of at least 8 characters. Its text,
for a log, holds neither the content nor the password. It comes with a fuzzer.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Steps
78 and 89; `protocol/drop_requests.py`.

### 1.7 `drop::Placer`

**Class implementation.** Makes content a drop, and stores it, compressed if it
is larger than an object, as content this node uploaded itself. It gives the
drop's id and how many bits match. It refuses more seconds or bits than the
settings allow, and content that fits in no object, before it searches. Each
search waits its turn (1.3).

**Issue:** not yet created. **Depends on:** 1.3 ⚡, 1.5. **Python:** Phase 4
Step 89; `DropHandler.placed` in `webserver/drop_handler.py`.

### 1.8 `storage::SearchAnswers` looks again ⚡

**Class modification.** Asked to, it reads the store even when it has an
answer, and keeps what that answer named besides, which peers told it of. So a
drop just stored is found at once
([§9.7](../../../docs/specs/HttpApi.md#97-searching-a-drop-by-its-target)).

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Step
89; `SearchHandler.fresh_results` in `webserver/search_handler.py`.

### 1.9 `api::DropHandler`

**Class implementation.** `POST /data/drop` places a drop, and
`GET /data/drop/{target}` answers as a search does, with the target's hash, and
has the peers searched too. A target that is not UTF-8 is `400`. Until 3.4, a
request with `encrypt` is `400`, saying that it is not offered yet.
`node::Node` makes the placer, reads its two settings, and stops it first.

**Issue:** not yet created. **Depends on:** 1.1 ⚡, 1.2 ⚡, 1.6 ⚡, 1.7, 1.8 ⚡.
**Python:** Phase 4 Steps 89 and 93; `webserver/drop_handler.py`,
`webserver/search_handler.py`.

## Step 2 — Signing In

*Shown by:* a person made on a Python node, as `alice`, signs in on the root
page of the C++ node, as `ALICE`, and the page names them. They are still
signed in on another tab, and no longer once they sign out, or the node
restarts. With a wrong password, the page is told to try again later, `503`. In
a browser on another machine, signing in is `403`.

### 2.1 `unicode::CaseFold` ⚡

**Class implementation.** Text as Unicode's default case folding gives it, with
utf8proc on both platforms (§2.4). Its tests compare it with what Python gives
for each character that folds.

**Issue:** not yet created. **Depends on:** nothing. **Python:**
`str.casefold`.

### 2.2 `people::Username`

**Class implementation.** A username without the white space around it, folded
(2.1) and normalized, and the target of its drop, `user:{username}`. White
space is the 29 characters Python's `str.strip` takes off. One that is empty,
over 64 characters, or with a control character is refused.

**Issue:** not yet created. **Depends on:** 1.4 ⚡, 2.1 ⚡. **Python:** Phase 4
Step 79; `Username` in `identity/people.py`.

### 2.3 `bundle::Protection` derives a key once ⚡

**Class modification.** It derives a key each time it opens something, which
for `ARGON2ID` takes 64 MiB and about a fifth of a second. A key is also
derived apart, wiped from memory as it goes, and opens any number of blocks. It
protects content too, with the IV that is all zeros, as an identity block has,
or one chosen at random, as a page's blocks have
([Bundle Specification §6.3](../../../docs/specs/BundleSpecification.md#63-determinism-and-deduplication)).

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Step
90; `PasswordKey` in `bundle/protection.py`.

### 2.4 `people::KeyDeriver`

**Class implementation.** The key a username and password derive (2.3), one at
a time, in turn (1.3).

**Issue:** not yet created. **Depends on:** 1.3 ⚡, 2.2, 2.3 ⚡. **Python:**
Phase 4 Steps 79 and 90; `CostlyWork` in `webserver/costly_work.py`.

### 2.5 `people::PersonKey`

**Class implementation.** A person's key pair, read from the identity block
that keeps it ([§11.3](../../../docs/specs/HttpApi.md#113-a-persons-identity)):
their id, when it was made, its fallback, and the identity it is a fallback
for. A key under 2048 bits, one that is not RSA, and a block naming neither a
fallback nor what it is one for are refused. What a block opens to gets a
fuzzer.

**Issue:** not yet created. **Depends on:** 2.3 ⚡. **Python:** Phase 4 Steps 79
and 81; `PersonKey` in `identity/people.py`.

### 2.6 `people::Finder`

**Class implementation.** The identity a username and password open
([§11.4](../../../docs/specs/HttpApi.md#114-signing-in)). It searches the drop
afresh (1.8), tries each block found, and asks for each not held. When none
opens, it waits `network.retry_after_seconds`, no longer if the node is
stopping, and tries once more. Of two blocks of one key, it takes the one that
names a fallback. It stores the public key again if the node let it go.

**Issue:** not yet created. **Depends on:** 1.8 ⚡, 2.4, 2.5. **Python:** Phase
4 Steps 79 and 81; `Identities` in `webserver/identity_handlers.py`.

### 2.7 `people::Sessions`

**Class implementation.** Who is signed in, by a random token of 32 bytes,
until they sign out, or go `network.session_idle_seconds` without a request. It
writes the cookie that names a session, and the one that removes it, and tries
each cookie of that name a request carries. It also says why a request may not
sign: no one is signed in, `401`, or a fallback that has not taken over is,
`403`.

**Issue:** not yet created. **Depends on:** 2.5. **Python:** Phase 4 Steps 79
and 81; `webserver/sessions.py`.

### 2.8 `protocol::Credentials` ⚡

**Class implementation.** `{"username", "password"}`, read from JSON. Its text,
for a log, does not hold the password. It comes with a fuzzer.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Step
79; `protocol/identity_requests.py`.

### 2.9 `api::SessionHandler`

**Class implementation.** `/data/session`: `POST` signs in, `GET` says who is
signed in, with nulls for no one, and `DELETE` signs out. Each carries
`Cache-Control: no-store`. When no block opens, it is `503`, whether the
password is wrong or the block has not come, since the node cannot tell.

**Issue:** not yet created. **Depends on:** 1.1 ⚡, 2.6, 2.7, 2.8 ⚡. **Python:**
Phase 4 Step 79; `webserver/identity_handlers.py`.

## Step 3 — Signing and Encrypting

*Shown by:* `alice`, signed in on the C++ node, sends mail to `bob`, signed in
on a Python node, and reads the answer. What `bob` sends to someone else,
`/data/encrypted` does not open for `alice`, `403`, though the C++ node holds
it. A collection `alice` made in the Python node's `/movie` is listed in the
C++ node's, and a change made there is seen on the Python node.

### 3.1 `bundle::SignedBundle` signs ⚡

**Class modification.** It only reads and checks. It also signs text with a
person's key
([Bundle Specification §5](../../../docs/specs/BundleSpecification.md#5-signed-bundle)),
and writes the bundle as the Python node does.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Step
80; `bundle/signing.py`.

### 3.2 `bundle::PersonProtection` ⚡

**Class implementation.** A block encrypted for one person
([Bundle Specification §8](../../../docs/specs/BundleSpecification.md#8-encryption-for-a-person)):
compressed, then encrypted with a random key, which is encrypted with their
public key. It opens one with their private key, and tells one that is not for
them from one that is no such block. It comes with a fuzzer.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Step
78; `bundle/person_encryption.py`.

### 3.3 `people::DropEncryption`

**Class implementation.** Encrypts a drop's content as its request asks (1.6):
for a person, with the public key their id names, or by a username and password
(2.4), with a random IV. A key not held is asked for, and is `503`. One that is
no RSA key of at least 2048 bits is `400`.

**Issue:** not yet created. **Depends on:** 1.6 ⚡, 2.4, 3.2 ⚡. **Python:**
Phase 4 Step 78; `DropEncryption` in `webserver/drop_handler.py`.

### 3.4 `api::DropHandler` encrypts

**Class modification.** It encrypts content before it makes a drop of it
([§11.6](../../../docs/specs/HttpApi.md#116-encrypting-a-block)). Any client
may have that done for a person, and only one on this machine, from a trusted
application's page, by a username and password.

**Issue:** not yet created. **Depends on:** 1.9, 3.3. **Python:** Phase 4 Step
78; `webserver/drop_handler.py`.

### 3.5 `api::SignedHandler` signs

**Class modification.** It also takes `POST /data/signed`: the text of a JSON
object, signed as it is given by whoever is signed in, encrypted if asked, and
placed as a drop. The answer names the signer too. Their public key is stored
again if the node let it go.

**Issue:** not yet created. **Depends on:** 1.1 ⚡, 1.2 ⚡, 1.7, 2.7, 3.1 ⚡, 3.3.
**Python:** Phase 4 Step 80; `webserver/signed_handlers.py`.

### 3.6 `api::SignedContent` ⚡

**Refactoring.** `api::SignedHandler` waits for a block and its signer's key,
checks the signature, and answers, in helpers of its own. They become a class,
since an encrypted block may hold a signed bundle, which is checked and
answered alike.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Step
78; `SignedDrops.checked` in `webserver/signed_handlers.py`.

### 3.7 `api::EncryptedHandler`

**Class implementation.** `/data/encrypted/{algorithm}/{hash}`: `GET` opens a
block with the key of whoever is signed in, and `POST` with a username and
password. What was encrypted is `text`, or `base64` if it is not UTF-8. A
signed bundle is checked (3.6), and answered as `signer` and `contents`. A
block the key does not open is `403`, `wrong-key`. One is opened to at most 4
MiB.

**Issue:** not yet created. **Depends on:** 1.1 ⚡, 2.4, 2.7, 2.8 ⚡, 3.2 ⚡,
3.6 ⚡. **Python:** Phase 4 Step 78; `webserver/encrypted_handlers.py`.

## Step 4 — Shunning Content

*Shown by:* with the drop of Step 1,

```sh
curl -X DELETE -e http://127.0.0.1:8080/ \
    http://127.0.0.1:8080/data/sha256/5f1c…
```

is `204`. The drop is then `404` on the C++ node, its file is gone from `cas/`,
and `/data/drop/phase%205` no longer names it there, though the Python node
still serves it. Put to the C++ node again by a peer, it is `202`, and not
stored. All of this is so after a restart. A collection changed ten times in
`/movie` leaves one version of it on the node.

### 4.1 `stats::ContentUses` records what is shunned ⚡

**Class modification.** Its table gains `shunned_at`, when the node shunned the
content, and nothing for what it has not. It records that, once, for content it
knows or not, and lists every identifier shunned. No row is ever deleted, so a
shunning outlives the content it names.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Step
30; `record_shunned` and `shunned_ids` in `stats/database.py`.

### 4.2 `storage::ShunnedContent` ⚡

**Class implementation.** The list of what is shunned, in memory, made from the
identifiers it starts with. Any thread may ask about one, or shun one, which is
posted as `data.shunned` unless it was shunned already. `node::Node` makes it,
empty until 4.7.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Step
30; `cas/shunned.py`.

### 4.3 `storage::UnshunnedSource`

**Class implementation.** An `IDataSource` over another, which holds none of
what is shunned. `node::Node` puts it over the store that pages and peers are
answered from. Eviction, the recorder, backups and builds, and nodes' public
keys go on using the store beneath (§2.3).

**Issue:** not yet created. **Depends on:** 4.2 ⚡. **Python:** Phase 4 Step 30;
`webserver/data_handler.py`.

### 4.4 `storage::SearchAnswers` leaves it out

**Class modification.** It keeps answers, and takes what peers name, so either
may name what is shunned. Neither is then in what it gives a client, or a peer
whose seek list is being filled.

**Issue:** not yet created. **Depends on:** 4.2 ⚡. **Python:** Phase 4 Step 30;
`webserver/search_handler.py`.

### 4.5 `storage::store_received()` discards it

**Class modification.** Shunned content that is received is not stored, and
nothing is posted of it. `api::DataHandler` answers a `PUT` of it `202`, so the
peer learns nothing of the shunning.

**Issue:** not yet created. **Depends on:** 4.2 ⚡. **Python:** Phase 4 Step 30;
`webserver/data_write_handler.py`, `validator/module.py`.

### 4.6 `peer::Fetch` does not look for it

**Class modification.** It asks no peer for shunned content, and says that a
search for it is held off, for which `api::DataHandler` answers `404` already.

**Issue:** not yet created. **Depends on:** 4.2 ⚡. **Python:** Phase 4 Step 30;
`fetcher/module.py`.

### 4.7 `stats::Recorder` keeps the list

**Class modification.** On `data.shunned`, it records the identifier (4.1),
commits at once, and takes it off the seek list. Shunned content that is asked
for later does not go on it. `node::Node` reads the list from the database
before it makes any part that serves content, closes the database, and makes
the recorder later, as it does now.

**Issue:** not yet created. **Depends on:** 4.1 ⚡, 4.2 ⚡. **Python:** Phase 4
Step 30; `stats/module.py`.

### 4.8 `web::BundlePaths` answers `404` for it

**Class modification.** A request that needs shunned content waits for it, and
is then `503`. It is `404` at once: for a bundle or one of its extensions, even
one `bundle::Reader` has in memory, an application's bundle, a signed bundle,
and a signer's key. A file with a part shunned is `500`, as on the Python node.

**Issue:** not yet created. **Depends on:** 4.2 ⚡. **Python:** Phase 4 Step 30;
`unbundler/module.py`, `webserver/app_handler.py`.

### 4.9 `eviction::Evictor` deletes it

**Class modification.** On `data.shunned`, it deletes the content at once, and
offers it to no peer. The keys of the nodes connected, and this node's own, are
kept all the same, as eviction keeps them now.

**Issue:** not yet created. **Depends on:** 4.2 ⚡. **Python:** Phase 4 Step 30;
`eviction/module.py`.

### 4.10 `api::DataHandler` shuns content

**Class modification.** `DELETE /data/{algorithm}/{hash}` shuns what it names,
and is `204` whether or not it was held, or shunned before. It is built last,
so that what is shunned stays so everywhere.

**Issue:** not yet created. **Depends on:** 1.1 ⚡, 4.3, 4.4, 4.5, 4.6, 4.7,
4.8, 4.9. **Python:** Phase 4 Step 30; `webserver/shun_handler.py`.

## Step 5 — Making an Identity

*Shown by:* `carol`, made on the C++ node's `/config` page, signs in there and
on a Python node. The fallback password signs in as `carol`'s fallback, which
signs nothing. From the user directory's page on the C++ node, the fallback
takes over, and from then on is `carol`'s identity, and can send mail. Made
again with the same username and password, `carol` is refused, `409`.

### 5.1 `people::PersonKey` makes one

**Class modification.** It also makes a key pair of a size asked for, writes
its identity block, protected by a key (2.3), and signs the first version of
what the person says of themselves, which names their fallback (3.1).

**Issue:** not yet created. **Depends on:** 2.5, 3.1 ⚡. **Python:** Phase 4
Steps 79, 80, and 81; `identity/people.py`, `identity/versions.py`.

### 5.2 `protocol::IdentityRequest` ⚡

**Class implementation.** `{"username", "password", "fallback_password",
"key_bits", "seconds", "minimum_bits"}`, read from JSON, with no `key_bits` for
a fallback that takes over. Each password is at least 8 characters, and the two
differ once normalized. Its text, for a log, holds neither. It comes with a
fuzzer.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 4 Steps
79 and 81; `protocol/identity_requests.py`.

### 5.3 `people::IdentityMaker`

**Class implementation.** Makes an identity and its fallback, and places three
drops: the fallback's block, the first version naming it, and the identity's
own block last, so that no one signs in to an identity half made. Each has a
third of the seconds. Both public keys are stored. A size not in
`identity.person_key_bits` is refused, as is a password, of the two, that
already opens an identity at the drop.

**Issue:** not yet created. **Depends on:** 1.7, 2.6, 5.1, 5.2 ⚡. **Python:**
Phase 4 Steps 79 and 81; `Identities` in `webserver/identity_handlers.py`.

### 5.4 `api::UsersHandler`

**Class implementation.** `POST /data/users` makes an identity, and signs the
person in. It is `201`, naming the public key in `Location`.

**Issue:** not yet created. **Depends on:** 1.1 ⚡, 2.7, 5.3. **Python:** Phase
4 Step 79; `webserver/identity_handlers.py`.

### 5.5 `people::IdentityMaker` has a fallback take over

**Class modification.** It opens the fallback, makes it a fallback of its own
with a key as large, and places the same three drops, the last the fallback's
block again, now naming both. What opens must be a fallback that has not taken
over.

**Issue:** not yet created. **Depends on:** 5.3. **Python:** Phase 4 Step 81;
`Identities.take_over` in `webserver/identity_handlers.py`.

### 5.6 `api::FallbackHandler`

**Class implementation.** `POST /data/fallback` has a fallback take over, and
signs the person in as it. It is `200`. An identity that is no fallback, or has
one already, is `409`.

**Issue:** not yet created. **Depends on:** 1.1 ⚡, 2.7, 5.5. **Python:** Phase
4 Step 81; `webserver/identity_handlers.py`.

### 5.7 `config::UsersHandler`

**Class implementation.** `POST /config/api/users` makes an identity as
`/data/users` does, but signs no one in, and has no `Location`. It comes off
`config::NotOffered`, and is listed by `GET /config/api`.
`GET /config/api/node` also gives `person_key_bits`, `drop_max_seconds`, and
`drop_max_minimum_bits`, which the page's form goes by.

**Issue:** not yet created. **Depends on:** 5.3. **Python:** Phase 4 Step 91;
`webserver/config_handlers.py`.

## Step 6 — The User Directory

*Shown by:* `carol`, added to the directory on the C++ node from the link
`/config` gives, is listed by the Python node's directory, and `alice`, added
on the Python node, by the C++ node's. Two directories of 13,000 made-up people
each, placed with `/data/drop`, no longer fit in one drop. Once someone is
added on the C++ node, the directory lists all 26,000 on both, and the C++ node
has shunned the two it replaced.

### 6.1 `api::BundlesHandler`

**Class implementation.** `POST /data/bundles` of `{"bundle": {…}}` stores a
bundle whose JSON a page wrote, whole, as one object, and is `201`, naming it
and where it is read. It is written as the node writes any bundle, so its id is
the one the Python node gives. One that is not well formed, or does not fit in
an object, is `400`. Any other request it is sent is `400`, saying that it is
not offered yet, until [Phase 6](Phase%206.md). Its body may be
`network.max_bundles_request_bytes`.

**Issue:** not yet created. **Depends on:** 1.1 ⚡, 1.2 ⚡. **Python:** Phase 4
Step 92; `webserver/bundle_edits.py`.

---

## 4. Left for Later

- **Trust and Karma.** Until [Phase 7](Phase%207.md) and
  [Phase 8](Phase%208.md), the root, mail, and directory pages say that no
  trust or Karma is shown, and do the rest. Signing in builds no trust scores.
- **Making and changing bundles** in every other way, importing files, and
  keeping content offline come in [Phase 6](Phase%206.md).
- **Known drops** come in [Phase 7](Phase%207.md).
- **Signing in on the Chaos port**, by the same session, comes in
  [Phase 10](Phase%2010.md).
- **Documenting** the two libraries, the database's new column, and the settings
  is a separate change to `cpp/docs`.

## 5. Open Items

- **Usernames in letters new to Unicode.** utf8proc 2.12 folds as Unicode 18
  does, and Python as the version it came with, 14 for Python 3.11. Someone
  whose username has a capital letter added in between signs in only on nodes
  that fold it alike. Python nodes of two versions differ the same way.
- **Backing up what is shunned.** A backup of a file with a part the node has
  shunned stores that part again. It can be restored on this node, but this
  node gives it to no other, so a restore elsewhere lacks it unless a third
  node has it. The Python node does the same.
- **Application names beyond ASCII.** [Phase 4](Phase%204.md) left `STRASSE`
  and `straße` as two names, for want of case folding. 2.1 could make them one,
  as on the Python node. No item here does.

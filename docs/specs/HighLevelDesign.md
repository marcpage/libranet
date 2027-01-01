# Libranet High-Level Design

Decentralized Peer-to-Peer Content Network over HTTP/HTTPS

Version 0.4 • October 2026

---

## 1. Introduction

Libranet is a decentralized peer-to-peer network that uses standard HTTP and
HTTPS connections for all data transfer. Nodes discover one another, exchange
address lists and data interest, store and retrieve content by cryptographic
content hash, and support human-facing applications through directory bundles
served as mini-websites.

The design deliberately reuses ordinary web infrastructure so that any HTTP
client or browser can interact with the network. Programmatic access uses
authenticated headers; human access uses a conventional browser interface.

The protocol is organized into four layers:

1. **Identity** - establishes cryptographic node identities and authentication.
2. **Transport** - defines HTTP/HTTPS communication between nodes.
3. **Distributed Storage** - defines content addressing, data placement,
   discovery, routing, storage, and replication.
4. **Applications** - defines directory bundles, application registration, and
   the human-facing web interface.

```mermaid
flowchart TB
    apps["4. Applications<br/>directory bundles, registration, browser access"]
    storage["3. Distributed Storage<br/>content addressing, drops, search, routing, eviction"]
    transport["2. Transport<br/>HTTP/HTTPS, first-contact exchange"]
    identity["1. Identity<br/>node keys, signed requests and responses"]
    apps -->|"built on"| storage
    storage -->|"built on"| transport
    transport -->|"built on"| identity
```

---

## 2. Identity Layer

### 2.1 Node Identity

Every node is identified by an asymmetric public key.

The public key is hashed using a recommended algorithm of SHA-256. The resulting
hash is the **node identifier**.

The mapping `(hash → public key)` is stored in the node’s local data store under
that hash. This keeps the identifier short while still allowing retrieval of the
full public key when required.

Node identifiers are therefore short, collision-resistant, and do not expose the
public key until the mapping is deliberately fetched.

### 2.2 Cryptographic Authentication

All programmatic requests and responses carry the node identifier in HTTP
headers together with a signed hash of the headers, authenticating that the peer
is the claimed node.

All programmatic requests and responses include:

- The node identifier of the sender.
- A cryptographic signature over a canonical hash of the relevant headers and
  optionally the body, proving possession of the corresponding private key.

### 2.3 Security Considerations

Node identifiers are hashes of public keys, providing short and
collision-resistant identities.

Header signatures authenticate the logical identity of the peer independently of
the transport layer.

Content addressing by hash provides automatic integrity verification.

TLS (HTTPS) supplies transport confidentiality and authenticity.

---

## 3. Transport Layer

### 3.1 HTTP/HTTPS

Libranet uses standard HTTP and HTTPS connections for all data transfer.

The protocol deliberately reuses ordinary web infrastructure so that any HTTP
client or browser can interact with the network.

Programmatic access uses authenticated HTTP headers.

Human access uses a conventional browser interface.

### 3.2 Connection & Handshake Protocol

When a local node connects to a remote node over HTTP/HTTPS, the following
ordered exchange occurs:

1. Push the sender’s public key so the remote can verify subsequent signatures.
2. Push the local list of known node addresses, including identifier, address
   (IP or DNS), and port.
3. Request the list of data hashes the remote node is currently seeking.
4. Request the remote’s list of known node addresses.
5. If the local node holds any of the sought hashes, push the corresponding data
   to the remote.
6. Begin requesting data that the local node itself is seeking.
7. Periodically fetch the remote node request list and push data the node has.

> A detailed treatment of this exchange — including bootstrap
> authentication timing, unauthenticated-request rules, the guest/host
> etiquette framing, and Karma-based connection management — is given in
> the [Handshake Protocol](HandshakeProtocol.md) document.

### 3.3 Minimal HTTP API Surface

| Method & Path                      | Purpose                                                                                           |
| ---------------------------------- | ------------------------------------------------------------------------------------------------- |
| `GET/POST /data/nodes`             | Read or publish known address list                                                                |
| `GET/POST /data/seek`              | Read or publish hashes being sought                                                               |
| `GET /data/{algo}/{full-hash}`     | Retrieve content (≤ 1 MiB as transmitted, §4.3); see §4.1.1 for the compressed-retrieval fallback |
| `PUT /data/{algo}/{full-hash}`     | Store content under its content hash                                                              |
| `GET /data/search/{prefix}`        | Search by partial hash; returns ranked matches                                                    |
| `GET /{app-name}/…`                | Serve files from a registered directory-bundle app                                                |

The `/data/...` paths constitute the programmatic interface.

The special convenience path `/data/seek` may be used to read or write the set
of hashes a node is currently seeking.

Beneath `/data` a node also serves endpoints meant only for the applications it
serves, and never for another node: whether the client is local, shunning
content, making a drop, what the node knows of its peers, making an identity
and signing in, signing as a person, opening an encrypted block, the trust
scores and trust list of whoever is signed in, reading into a bundle, the
folders and imports a local client may use, making bundles, an application's
store, and the list of applications (HTTP API §2.1, §2.4, §2.5).

#### 3.3.1 Reserved Top-Level Paths

The following top-level path segments are reserved and may never be used as an
application name (see §5.2):

- `data` - the programmatic content-addressed interface described in this
  section.
- `web` - reserved for future use.
- `chaos` - the Chaos endpoint, where anyone may upload a bundle to any path
  beneath `/chaos`, and each person is served what those they trust chose
  (HTTP API §13.6).
- `config` - the local-only node configuration and administration interface (see
  HTTP API §2.3).

---

## 4. Distributed Storage Layer

### 4.1 Data Identity

All data is addressed solely by the cryptographic hash of its content.

The canonical path is:

```text
/data/{hash_algorithm}/{full_hash}
```

Example:

```text
/data/sha256/e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
```

#### 4.1.1 Compressed Retrieval Fallback

When a client requests `GET /data/{algo}/{full-hash}`, the hash of the bytes
returned in the response body is not guaranteed to match `{full-hash}` directly.

If the returned bytes do **not** hash to `{full-hash}`, the client must treat
the response body as **zlib-compressed**. Decompressing the body with zlib must
then yield content whose hash matches `{full-hash}`.

In other words, a node serving an object may respond with either:

- The raw content, whose hash is `{full-hash}`, or
- A zlib-compressed representation of that content, which decompresses to
  content whose hash is `{full-hash}`.

Clients should first check whether the raw response hashes to the requested
value, and if not, fall back to zlib decompression before re-checking the hash.
If neither the raw bytes nor the decompressed bytes match `{full-hash}`, the
response is invalid and should be discarded.

```mermaid
flowchart TD
    get["GET /data/{algo}/{full-hash}"] --> raw{"Do the body's bytes<br/>hash to {full-hash}?"}
    raw -->|yes| ok["Valid: the body is the content"]
    raw -->|no| inflate["zlib-decompress the body"]
    inflate --> again{"Do the decompressed bytes<br/>hash to {full-hash}?"}
    inflate -->|"not zlib"| bad
    again -->|yes| okz["Valid: the decompressed bytes are the content"]
    again -->|no| bad["Invalid: discard the response"]
```

This allows serving nodes to reduce bandwidth for compressible content without
requiring a separate content-addressing scheme for compressed variants.

### 4.2 Partial-Hash Search

Partial-hash search is supported:

```text
/data/search/{prefix}
```

The prefix names no hash algorithm, so the results may include hashes of any
algorithm (HTTP API §6). Search returns a ranked list of full hashes, and
optional metadata, ordered by the number of matching binary digits (longest
common prefix).

### 4.3 Maximum Object Size & Bundles

Each uniquely addressable data URL has a hard maximum size of **1 MiB**. This
limit applies only to the data as transmitted and as stored. Where content is
zlib-compressed for transmission or storage (§4.1.1), it is the compressed bytes
that are subject to this limit; content transmitted or stored uncompressed is
subject to it directly.

There is no protocol limit on the size of content once decompressed. Content
larger than 1 MiB uncompressed is a valid single object, provided it is
transmitted and stored compressed to within the limit.

Content that does not fit within the limit even when compressed is represented
by a **Bundle** - a special object that contains metadata plus the list of data
URLs that together form the complete payload. A bundle's reassembled content has
no size limit either.

A **Directory Bundle** is a specialized bundle that describes a hierarchical
collection of files using relative path, metadata, and content hash.

Directory bundles enable mini-websites and Libranet applications.

### 4.4 Prefix-Based Data Placement ("Drops")

A sender who wishes to leave a message, or any data, at a known logical location
proceeds as follows:

1. Compute the target hash of the drop name.

   For example:

   ```text
   SHA-256("John") =
   a8cfcd74832004951b4408cdb0a5dbcd8c7e52d43f7fe244bf720582e05241da
   ```

2. Take the real payload and append a null byte followed by random non-null
   bytes.

3. Repeatedly adjust the random suffix until the content hash matches a desired
   number of leading binary digits of the target hash.

4. Publish the resulting blob under its full content hash via the normal
   `/data/...` path.

```mermaid
flowchart TB
    name["Drop name<br/>e.g. John"] --> target["Target hash<br/>SHA-256 of the name"]
    payload["Payload"] --> blob["Payload + 0x00 + random suffix"]
    blob --> hash["Content hash of the blob"]
    hash --> match{"Enough leading bits<br/>match the target hash?"}
    target -.-> match
    match -->|no| adjust["Change the random suffix"]
    adjust --> blob
    match -->|yes| publish["PUT /data/{algo}/{hash}"]
    publish --> found["Recipients find it by searching<br/>a prefix of the target hash"]
```

A recipient interested in the drop `"John"` issues a search against a suitable
prefix of the target hash.

The search returns candidate hashes ordered by the length of the matching binary
prefix.

This mechanism places data at a predictable logical location without requiring
the exact full hash in advance.

The drops that the node and the shipped applications place are cataloged in
[Known Drops](KnownDrops.md).

### 4.5 Storage Priority and Eviction

Each node prioritizes retention of data whose content hash shares the longest
binary prefix with the node’s own identifier, and of data that is in use. Four
things set an object’s retention priority:

- **Node match:** the more leading bits of its hash match the node’s
  identifier, the higher the priority.
- **Recency:** the more recently it was requested, or acquired if it never has
  been, the higher.
- **Frequency:** the more often it has been requested, the higher.
- **Size:** the larger it is, the higher. A small object is quicker to fetch
  again and to move to another node.

A file being served counts as a request for each of its parts, from when the
response first asks for the part, those it reads ahead included (HTTP API
§13.2). Otherwise the parts of a film could be let go of as it plays.

How the four are weighed against each other is up to the node. Weighing them
together means content in frequent use can be kept even when it matches few
bits, and content matching many bits can still go when nothing uses it.

When storage pressure requires eviction:

- The node selects the lowest-priority objects for removal.
- It never selects its own public key, nor the public key of a peer it has a
  connection open with, in either direction: each signature that peer sends
  is checked against its key (§2.2). A peer’s key may go once no connection
  to it remains, since the next handshake brings it back (§3.2).
- It never selects an object it stored only a short time before, whatever
  brought it. A node most often fetches content because a request is waiting
  to read it. Let go at once, to the peer that just sent it, the content would
  be gone before the request read it, and be fetched again, without end.
  Storage may go over a limit by what the node stores in that time, until the
  earliest of it may go.
- Before deletion it pushes each object to a single peer: its best outgoing
  connection (§4.6), the one to the peer whose identifier shares the longest
  binary prefix with the object’s hash. A peer that does not accept it is
  passed over for the next best.
- Only after a peer has accepted the object may it be deleted locally.
- It MUST NOT accept an object it is itself handing off, nor answer that it
  holds it already, from before it offers the object until it has deleted it
  or decided to keep it (HTTP API §7.1). Otherwise two nodes, each handing the
  same object to the other, would each be told that the other holds it, and
  both would delete it.
- An object pushed to it that it holds already SHOULD count as just stored,
  since the peer that pushed it may now delete its own copy.

```mermaid
flowchart TD
    pressure["Storage pressure"] --> pick["Pick the lowest-priority object"]
    pick --> exempt{"Exempt from<br/>eviction?"}
    exempt -->|yes| next["Pass over it: the node's own<br/>public key, a connected peer's key,<br/>or one stored only a short time before"]
    next --> pick
    exempt -->|no| best["Offer it to the best outgoing connection:<br/>the peer whose id shares the longest<br/>binary prefix with its hash"]
    best --> accepted{"Peer accepts it?"}
    accepted -->|yes| delete["Delete the local copy"]
    accepted -->|no| more{"Another peer left?"}
    more -->|yes| nextpeer["Offer it to the next best peer"]
    nextpeer --> accepted
    more -->|no| keep["Keep it"]
```

A node SHOULD look at its storage from time to time, and when it fails to write
to it, rather than only as it stores an object, since other programs fill the
same disk. The C++ node looks every 30 seconds by default
(`storage.check_interval_seconds`).

Content that is part of the node's own software, as the applications it ships
are (§5.2), is not in its storage. The node serves it to peers and finds it in
searches as it does any other content, but it is never evicted, and does not
count toward the storage limits.

Content the node has shunned (§4.11) is not evicted, since the node does not
keep it: it is deleted at once, and pushed to no peer.

One copy, rather than several, moves the object toward the node that best
matches it without multiplying it, which matters most where several nodes share
one disk. The peer that accepts it pushes it on toward a better match still
(§4.10).

A node does not take itself over its storage limits with content it creates
itself, such as a backup (BackupSpecification §3) or a newly built application
(§5.2). It stores no more of that content while its storage is at a limit, and
carries on as eviction makes room, so it creates content no faster than it can
hand content off. So that this slows creation as little as it can, eviction
starts a little short of each limit, by as much as the node hands off at once,
while creation waits only at the limit itself. Creation that eviction makes no
room for, as when no peer will accept what it hands off, gives up rather than
wait for ever: by default, the reference node gives up after an hour
(`backup.storage_stall_seconds`). Content received from other nodes is not held
back this way.

Node match, and handing off toward the best match, naturally segment the data
space into **directions** defined by the binary prefixes of node identifiers,
improving locality of search and retrieval.

### 4.6 Outgoing Connection Policy

Every node maintains at least **sixteen** outgoing connections to other nodes.

The sixteen peers are chosen so that their identifiers are unique in the first
four bits of the identifier space, meaning they cover distinct 4-bit buckets.

This guarantees a well-distributed view of the network and supports the
directional search strategy described below.

A node chooses its peers only among the nodes it allows: never one its own
trust scores call untrusted, and, if its operator says so, only those they
call trusted (Trust Network §4.5).

Among those, it prefers the nodes it has reached before to the rest, and
within each, climbs from its own Karma, as the chain it follows states the
balances: the nodes holding as much as it does or more, the least of them
first, then those holding less, the nearest first (Handshake Protocol §5.1).
It fills each bucket with the best node it knows there, so it connects to a
node near its own Karma wherever it has a choice, where it is likeliest to
be kept, and to no fewer for it: holding no Karma leaves no node out. A node
that turned it away is passed over for a while, so it tries others.

As a server, a node keeps the clients of more Karma connected, and past each
client's first requests, closes one holding less than both the median of
those connected and the node itself once it has pushed nothing the node seeks
for a while, if it has more clients than it means to keep (Handshake Protocol
§5.2).

### 4.7 Request Routing Algorithm

When a node receives a request for data that it does not hold locally, or a
search, it queries its peers in order of binary-prefix match length, the best
match first.

For an exact data request, it queries the peers it has an outgoing connection
to (§4.6), in two passes or more:

1. Sort the connected peers by the length of the common binary prefix with the
   requested hash, with the best match first. A peer that connects during the
   search takes its place in the order.
2. Query each peer in turn. If one returns the data, finish. A node MAY query
   the next peer before the last has answered, so that a slow or silent one
   does not hold up the search, and then takes whichever answer comes first.
3. Once every connected peer has been queried, start the next pass: query each
   again in the same order, as it may have fetched the data in the meantime. A
   peer that answered with a temporary "not available" status is not queried
   again until the `Retry-After` it gave has passed (HTTP API §5.2), and one
   that answered that it will not look for the data (HTTP API §5.3) need not be
   queried again at all.
4. After the last pass, stop.

```mermaid
flowchart TD
    miss["Request for an object not held"] --> reply["Reply with a temporary<br/>not-available status"]
    miss --> sort["Sort outgoing peers by common prefix<br/>with the hash, best first"]
    sort --> query["Query the next peer in order"]
    query --> got{"Returned the data?"}
    got -->|yes| done["Finish"]
    got -->|no| more{"Peers left in this pass?"}
    more -->|yes| query
    more -->|no| last{"Was this the last pass?"}
    last -->|no| pass["Start the next pass, holding off each peer<br/>until the Retry-After it gave has passed"]
    pass --> query
    last -->|yes| pause["Stop, and start no new search<br/>for the object for a while"]
```

The C++ node queries the next peer as well once a peer has gone 2 seconds
without answering, by default (`peers.next_peer_delay_seconds`). It waits
longer, up to 10 seconds, for one whose answer is arriving fast enough for an
object of the largest size to arrive within its request timeout, so that it
does not fetch the same object twice over a slow connection.

A large network may need more than two passes, since a peer's own search takes
longer to reach the data there, but each pass adds a query of every peer.

A node whose search for an object found nothing starts no new search for it for
a while, and still answers requests for it with the temporary status; the
object can still arrive through the node's seek list (§4.8). Every node asked
for an object it lacks searches for it too, so without this pause, peers still
searching would query a node whose search had just ended and start it again,
and be started again by it in turn, and a search for an object no node holds
would never end. The pause outlasts the longest search the node's peers make,
so that their last passes are over before it ends. Each pass after the first
may wait for a `Retry-After`, so the pause is longer than any `Retry-After` the
node's peers send, times the passes after the first that they make.

A search request is answered at once, with the hashes the node knows (§4.2),
and never waits on the node's peers. Each one also starts a search of them in
the background, so that a later search lists more:

1. Sort the peers the node has an outgoing connection to by the length of the
   common binary prefix with the requested prefix, with the best match first,
   leaving out the peer that asked, if a peer did.
2. Ask each in turn for the same prefix.
3. Once every peer has been asked, wait the node's own `Retry-After`, and start
   the next pass: ask each again, as each may have asked its own peers in the
   meantime. Make as many passes as for an exact data request.
4. Know the hashes the peers answer from then on, as hashes the node may return
   without holding them (HTTP API §6).

A search a peer asks for starts one too, so a search goes on from peer to peer,
but only as many times as the node that started it allows: each node tells its
peers how many times more it may be passed on, so a search ends, however long it
takes and however busy the network is, unless a node still wants what it finds
and starts it again. The reference node allows two by default. A search of a
prefix, whoever asks it, starts none while the node's search of that prefix is
under way, nor for a while after it ends, though it is still answered at once,
which saves asking peers again for what they were just asked. The node lists
the prefix in its seek list too (§4.8), so that the peers connected to it name
what they hold that matches, and it can seek by hash what it lacks.

If a node cannot yet serve a requested object, it replies with a temporary "not
available" status and immediately begins the routing algorithm above so that a
subsequent retry is likely to succeed.

### 4.8 Data Interest

Nodes advertise data they are currently seeking.

The list of sought hashes can be read or published through:

```text
GET/POST /data/seek
```

During the connection handshake, a node requests the remote node’s list of data
hashes that it is currently seeking.

If the local node holds any of those hashes, it pushes the corresponding data to
the remote node. For a hash prefix the remote node is searching for, it sends
the hashes of the content it holds that matches the prefix closely, not the
content, and the remote node seeks by hash what it lacks and wants (HTTP API
§10.7.2).

A node periodically fetches the remote node request list and pushes data the
remote node has requested.

The JSON schema for this list is defined in HTTP API §10.7.1.

### 4.9 Node Discovery

Nodes exchange lists of known node addresses.

A node address consists of:

- Node identifier
- Address, either IP or DNS
- Port

The known address list can be read or published through:

```text
GET/POST /data/nodes
```

The JSON schema for this list is defined in HTTP API §10.6.

A node publishes its list to each node it connects to, and, while connected,
each address its list newly names (Handshake Protocol §3.3). Since the list
names only addresses that worked (HTTP API §10.6), a node it learns of
spreads to the nodes connected to each node that reaches it.

So a node joins a network by reaching any one node of it, at an address it
is given. The reference node reads the addresses of a seed list from its
configuration while it knows no peers, and its operator may give it one on
`/config` (HTTP API §2.3) at any time. An address given there is dialed at
once, even when the node has all the peers it wants (§4.6), and a node
reached there is a peer like any other dialed: it is listed, and is a
candidate to dial again, after a restart too. An address where no node was
reached is not remembered.

#### 4.9.1 Optional Local Discovery (mDNS/DNS-SD)

In addition to the `/data/nodes` exchange above, a node MAY support mDNS/DNS-SD
([RFC 6762](https://datatracker.ietf.org/doc/html/rfc6762)/[RFC 6763](https://www.rfc-editor.org/info/rfc6763/))
to discover other Libranet nodes on the same local network segment without prior
configuration.

- Local discovery via mDNS/DNS-SD is OPTIONAL. It is a bootstrapping convenience
  layered on top of the node-list mechanism in §4.9, not a replacement for it.
- mDNS/DNS-SD is scoped to link-local multicast and does not provide discovery
  across the wider internet. Wide-area discovery still relies on `/data/nodes`
  exchange and node-list propagation (§4.9).
- A node advertising itself via mDNS/DNS-SD SHOULD publish, at minimum, its node
  identifier and reachable address/port as service metadata, so a discovering
  peer can proceed directly to the handshake described in the Handshake
  Protocol.
- Support for this discovery mechanism has no bearing on Karma or protocol
  conformance; it is a bootstrapping convenience only.

The service a node advertises:

- The service type is `_libranet._tcp.local.`.
- The instance name is the node's choice and carries no meaning. A node
  identifier does not fit in a 63-byte instance label, so the TXT record
  carries it. On a name conflict, the node picks another name (RFC 6762 §9).
- The SRV record names the node's host by its `.local` host name, and gives the
  port the node listens on for peers. On the local network that port may differ
  from the port the node advertises in `/data/nodes`, which is the one a gateway
  forwards (HTTP API §10.1).
- The TXT record holds `txtvers=1`, the version of this schema, and
  `id=<node identifier>`, for example `id=sha256/…`. A discovering node ignores
  keys it does not recognize, and ignores a service with no usable `id`.
- The service is plain HTTP. How an HTTPS node advertises itself is decided
  when HTTPS is specified.

What a discovering node does with it:

- The host's `.local` name and each of its addresses are untested addresses for
  the advertised node identifier, the same as entries in a received node list.
  The handshake confirms the identity.
- The `.local` name is kept because it outlasts a change of address on the
  local network. A node that cannot resolve it finds out by dialing it, and
  then tries it after the addresses that work, as with any address that fails.
- Each appears in the node's own `/data/nodes` only after the node has
  connected to it, like any other address (HTTP API §10.6). A `.local` name
  that works is published, so other nodes on the same network learn it too.
- Discovered peers have no special place in the outgoing connection policy
  (§4.6). They are candidates like any other.

### 4.10 Pushing New Data

A node moves the data it receives or creates, other than data intended to be
private, in the direction of the node whose identifier best matches the data's
hash. It pushes each new object over its best outgoing connection (§4.6): the
one to the peer whose identifier shares the longest binary prefix with the
object's hash.

- A node MAY push data it creates, and SHOULD push it unless the data is
  intended to be private. Newly created data that is intended to be shared,
  such as a backup (BackupSpecification §6) or a newly added application
  (§5.2), SHOULD be pushed to the single best outgoing connection.
- Data the node receives from another node SHOULD be pushed on to the best
  outgoing connection, whether it was pushed to the node (including eviction
  hand-offs and handshake pushes) or the node fetched it.
- The node pushes even when its own identifier is the better match, since the
  peer may be connected to a node better still.
- A node need not push data back to the node it came from, and does not push
  on data it already held. Either ends the chain.

```mermaid
flowchart TB
    obj(["New object<br/>hash 1011 0110…"])
    a["Node A<br/>id 0100…<br/>0 bits match"]
    b["Node B<br/>id 1001…<br/>2 bits match"]
    c["Node C<br/>id 1011 1…<br/>4 bits match"]
    d["Node D<br/>id 1011 01…<br/>6 bits match"]
    stop["Chain ends: the next peer already<br/>holds it, or it would go back"]
    obj -.->|"created or received"| a
    a -->|"push to best<br/>outgoing connection"| b
    b -->|push| c
    c -->|push| d
    d -->|push| stop
```

Pushing toward the best match carries data to the nodes that prioritize
retaining it (§4.5) and that request routing asks first (§4.7).

### 4.11 Shunned Content

A node MAY keep a private list of content it will not hold, its **shunned**
content. Content leaves the network this way when nothing needs it any
more, as when a newer object replaces an older one entirely: each node that
learns it is replaced shuns the older one, and stops carrying it.

- The list is the node's own. It never publishes or advertises it, and
  answers for shunned content as it would for content it does not hold.
- Shunned content the node holds is deleted at once, without being pushed
  to a peer first (§4.5).
- A request for shunned content is answered as one for content the node
  will not try to retrieve (HTTP API §5.3), and the node never asks a peer
  for it.
- Shunned content pushed to the node, whether new (§4.10) or handed off by
  a peer that means to delete its own copy (§4.5), is accepted and
  discarded, so the peer pushing it learns nothing of the shunning.
- Shunned content is left out of search results (§4.2) and out of the data
  the node seeks (§4.8).
- A shunning outlives the content it names. A node that forgot a shunning once
  the content was gone would take the content back from the next peer to
  push it.

No node can delete content from the nodes that hold it. Content leaves the
network as the nodes holding it each decide, separately, to stop. A
hand-off is the exception (§6): a peer handing off an object deletes its
own copy once a node accepts it, and a node that has shunned it accepts it
and discards it, so the copy handed off is gone.

---

## 5. Application Layer

### 5.1 Directory Bundles

A Directory Bundle describes a hierarchical collection of files using:

- Relative path
- Metadata
- Content hash

Directory bundles enable mini-websites and Libranet applications.

Because the files referenced by a Directory Bundle are content-addressed,
applications can be represented entirely by immutable content.

### 5.2 Application Registration

A Directory Bundle can be registered as a Libranet application.

Each node maintains a mapping from application name to the identifier, or
content hash, of the corresponding directory bundle.

That mapping is node-local mutable state, administered through `/config`
while the node runs, rather than settings fixed in its configuration file.

The special application name `/` is the default home application.

Other applications are reached via:

```text
/{app-name}
```

The names `data`, `web`, `chaos`, and `config` are reserved (see §3.3.1) and may
never be used as an application name.

### 5.3 Application Delivery

Applications are served from their registered Directory Bundles.

The browser accesses an application through:

```text
/{app-name}/…
```

The node resolves the application name to its registered directory-bundle
content hash and serves the files described by that bundle.

The node's operator chooses which applications to trust. One that is not
trusted is served in a browser sandbox, with an origin of its own, so that it
can show what the network holds but cannot use the endpoints that reach the
node's own machine (HTTP API §13.5).

```mermaid
flowchart TD
    req["GET /{app-name}/…"] --> lookup["Resolve the name to its registered<br/>directory bundle's content hash"]
    lookup --> trusted{"Trusted by the operator?"}
    trusted -->|yes| own["Serve the bundle's files on the node's origin:<br/>may use the endpoints that reach the node's machine"]
    trusted -->|no| sandbox["Serve the bundle's files in a browser sandbox:<br/>can show what the network holds, but cannot<br/>reach the node's machine"]
```

The default application is accessed through:

```text
/
```

### 5.4 Application Distribution

Because applications are themselves content-addressed Directory Bundles, an "app
store" can simply publish catalogs of directory-bundle identifiers.

Users install an application by recording the mapping from the application name
to the corresponding directory-bundle identifier on their local node.

No central application server is required.

### 5.5 Human Interface

The web browser is the primary human interface.

Libranet applications are served using conventional web paths, allowing
human-facing applications to operate as mini-websites.

The `/data/...` paths provide the programmatic interface used by Libranet nodes
and other software.

---

## 6. Security Considerations

The four protocol layers provide complementary security properties:

### Identity

- Node identifiers are hashes of public keys.
- Public-key signatures authenticate logical node identity.
- Node identity is independent of the underlying network connection.

### Transport

- HTTPS provides transport confidentiality.
- HTTPS can provide transport-level authenticity where applicable.
- HTTP remains available where transport confidentiality is not required.

### Distributed Storage

- Content addressing provides automatic integrity verification.
- A content hash uniquely identifies the expected content.
- The compressed-retrieval fallback (§4.1.1) preserves this integrity guarantee:
  a client always verifies the requested hash against either the raw or the
  decompressed bytes before trusting the content.
- Prefix matching for drops deliberately trades computational work for the
  ability to place data at a predictable location.
- Eviction hands each object off to a single peer, the best-matching one that
  accepts it (§4.5), which preserves the directional locality property. The
  evicting node's deletion then relies on that one peer keeping what it
  accepted: a peer that accepts an object and then loses or discards it can
  take the last copy with it. A peer that has shunned the object (§4.11)
  discards it this way, by design.

### Applications

- Applications are identified by content hashes.
- Directory bundles are immutable once identified by their content hash.
- Application catalogs can publish directory-bundle identifiers without
  requiring a central application server.

---

## 7. Summary

Libranet is a pure HTTP/HTTPS peer-to-peer network in which identity, discovery,
interest advertisement, content addressing, storage prioritization, and
application delivery are all expressed through simple hash-based paths and
ordinary web requests.

The protocol is organized into four layers:

1. **Identity** - cryptographic node identities and request authentication.
2. **Transport** - HTTP/HTTPS communication and the node handshake.
3. **Distributed Storage** - content hashing, prefix-based placement, search,
   routing, storage priority, and replication through pushing new data and
   hand-off (including the compressed-retrieval fallback described in
   §4.1.1).
4. **Applications** - directory bundles, application registration, application
   distribution, and browser-based access.

The combination of content hashing, binary-prefix locality, and progressive
directional routing yields a self-organizing substrate that can host both
programmatic data exchange and full human-facing applications without requiring
any central authority.

---

## 8. Reserved Path Registry

For quick reference, the following top-level path segments are reserved at the
root of the node's HTTP namespace and must not be used as application names:

| Path      | Status            | Description                                                                |
| --------- | ----------------- | -------------------------------------------------------------------------- |
| `/data`   | In use            | Programmatic content-addressed interface (§3-4)                            |
| `/web`    | Reserved (future) | Not yet defined                                                            |
| `/chaos`  | In use            | Bundles anyone uploads, chosen by whom the viewer trusts (HTTP API §13.6) |
| `/config` | In use            | Local-only node configuration and administration interface (HTTP API §2.3) |

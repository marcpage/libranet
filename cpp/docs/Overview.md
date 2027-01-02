# Libranet C++ Overview

Version 0.1 • November 2026

---

## 1. Purpose

This document is a map of the C++ node's code: the libraries it is made of,
where each class lives, how the libraries depend on each other, and how the
classes relate. It is written for someone new to the code, who wants to know
where to look before reading it, and for someone about to change a class, who
wants to see what is around it.

It says what the code is, not what it must do, nor how it is built. Those are
elsewhere:

- What every node must do is in the specifications, in
  [`docs/specs/`](../../docs/specs/): [High-Level Design](../../docs/specs/HighLevelDesign.md),
  [HTTP API](../../docs/specs/HttpApi.md), and
  [Handshake Protocol](../../docs/specs/HandshakeProtocol.md) above all.
- How to build, test, fuzz, and check the code is in the
  [README](../README.md).
- The messages the node's parts post to each other are in
  [Messages](Messages.md).
- How the code is written is in [Coding Style](Coding%20Style.md) and
  [Coding Style in Libranet](Coding%20Style%20in%20Libranet.md).
- How the node came to be as it is, and what comes next, is in the
  [plans](plans/), from [Phase 1](plans/Phase%201.md) on.

The authority remains the code: each class's header says what it is for, in
its name and interface, and in the comment above it where those leave
something out. Paths below are relative to `cpp/src/`, and are as of
2027-01-01.

## 2. The Node at a Glance

`main.cpp` reads the command line: the YAML settings file `--config` names
(`node::SettingsFile`), or else `libranet/libranet.yaml` in the user's
configuration directory (`io::Directories::user_config()`), where the Python
node looks for its own, if it is there; and the nodes to dial first, each
named by a `--seed`. It runs a `node::Node` until the process is sent SIGINT
or SIGTERM (`node::StopSignals`). The node reads every setting it uses
(`node::SettingsReader`), by the Python node's name and with its default, but
for the few of its own that the [README](../README.md#building) lists. It
refuses one it cannot use, naming it, before it makes anything, and logs a
warning for each it does not use. Then it:

1. builds the applications it ships into bundles, in memory (`app::Shipped`),
   and lays out its data directory: `cas/`, where content is stored, and
   `incoming/`, whose directories are read as content too, together as one
   `storage::CombinedSource` of `storage::DataDir`s. That is all eviction
   counts, or may delete. The store the rest of the node reads is a second
   `storage::CombinedSource`, of that one, then of each content archive
   `storage.archives` names, as a `storage::ArchiveSource`, and then the
   applications. An archive is a zip of content, which is only read, and one
   that cannot be opened is logged and left out;
2. reads its Ed25519 key from `node-key.pem`, or makes one the first time, as
   an `identity::NodeIdentity`, whose public key it puts in the store, so that
   other nodes can fetch it by the node's id;
3. makes its parts, each after those it uses, handing each what it needs of
   the store, the identity, the names it serves applications at
   (`app::Registry`), and the settings, and binding the functions that
   stand in for what one part asks of another (§4.3). The recorder is made
   after the parts that take the lists it posts as it starts, and keeps
   `libranet.sqlite3` in the data directory. The backup part is made last, as
   what it stores and reports is for the others. Each part starts the threads
   it needs as it is made, and stops and joins them as it goes, last made
   first. Before any goes, the node closes its connections to peers, and has
   no build or backup wait for room in storage, so that none holds up the
   rest;
4. tells `api::Service` the port `config::Service` took, so that the main
   port can say where `/config` is.

A node has six parts, each a class, or a few, that run threads of their
own:

| Part | Class | Job |
| --- | --- | --- |
| Web | `api::Service` | Runs a `web::Server`, with a handler for each endpoint beneath `/data`, and one for the applications (`app::Handler`), each but the application store's behind an `api::SignatureGuard`; keeps the latest lists the stats derive, to serve, and what peers name for searches; sends a `GET` of a page of `/config` to `/config`'s port |
| Stats | `stats::Recorder` | Records, in SQLite, the addresses of nodes and how content is used, which it compares with the store as it starts; derives the node list, the candidates to dial, and the seek list; ranks content for eviction |
| Connections | `peer::Connections`, `peer::Seeker`, `peer::Pusher` | Owns the outgoing connections, and keeps up the mix of peers, dialing the seeds while it knows no other, and an address `/config` asks for at once; makes first contact, and reads peers' seek lists again; with the classes beside it in `peer/`, fetches and searches for what the node lacks (`Seeker`), fulfills peers' seek lists, pushes new content (`Pusher`), and hands content off |
| Eviction | `eviction::Evictor` | Keeps storage within its limits, handing content off to peers before deleting it, and says whether storage is full |
| Config | `config::Service` | Runs a second `web::Server`, at `127.0.0.1` on `/config`'s port, with the `config` application, whose page `/config` is, and the endpoints beneath `/config/api`, each behind a `config::Guard`, which serves only clients on this machine that give the `/config` credential, and no other site's pages; has the connections dial the address a request names, and hears what came of it (`config::DialOutcomes`); passes on each request for a build, an export, a backup, or a restore, and keeps the last reports of them, to serve (`config::BackupReports`) |
| Backup | `backup::Tasks`, `backup::Schedule` | Builds folders into bundles, exports bundles as content archives, and restores them into folders, one at a time, as `/config` asks (`Tasks`); keeps folders backed up, looking at each as often as its job says (`Schedule`) |

The node also makes a `peer::Fetch`, before the web server, which asks it
whether a search for content is held off, and which the seeker runs; and a
`peer::HandOff`, through which the evictor hands content off. What the evictor
is handing off is in a `storage::Departures`, which the web server asks, so that
it does not tell a peer that it holds what it is about to delete. The node makes
`config::Service` after `api::Service`, whose port its own is placed above, and
after `peer::Connections`, which dials for it, so that it stops before them.

The backup part shares an `identity::BackupSecret`, which protects every
backup. It stores through a `storage::AnnouncingStore`, which posts each object
as `data.stored`, as for content from a peer, and first has it wait at the
node's `storage::StorageGate` while storage is full. Builds and backups are
stored with the content that eviction counts. Exports and restores read all
that the node serves, the archives and the applications too.

```mermaid
flowchart LR
    main["main.cpp"] --> Node["node::Node"]
    Node --> Store[("storage::CombinedSource<br/>cas/, incoming/, the content archives,<br/>and the applications")]
    Node --> Identity["identity::NodeIdentity<br/>node-key.pem"]
    Node --> Web["Web<br/>api::Service"]
    Node --> Stats["Stats<br/>stats::Recorder"]
    Node --> Conn["Connections<br/>peer::Connections"]
    Node --> Evict["Eviction<br/>eviction::Evictor"]
    Node --> Config["Config<br/>config::Service"]
    Node --> Backup["Backup<br/>backup::Tasks<br/>backup::Schedule"]
    Clients(["Clients and peers"]) -- "HTTP" --> Web
    Conn -- "HTTP" --> Peers(["Peers"])
    Stats --- DB[("SQLite database<br/>libranet.sqlite3")]
    Local(["Clients on this machine"]) -- "HTTP, at 127.0.0.1" --> Config
    Config --- Credential[("The /config credential<br/>config-credential")]
    Backup --- Jobs[("The backup jobs<br/>backup_jobs.json, backup_jobs/,<br/>backup_secret")]
    Backup -- "reads and writes" --> Folders(["Folders and content archives<br/>on this machine"])
```

The parts do not call each other. Each posts what happened as a message on a
`msg::Channel`, under a name, and takes the messages it needs on a
`msg::AsyncChannel` of its own, from a thread of its own. These are the
messages that pass between them; [Messages](Messages.md) says who posts
each, who takes it, and why.

```mermaid
flowchart LR
    Web["Web<br/>api::Service"]
    Stats["Stats<br/>stats::Recorder"]
    Conn["Connections<br/>peer::Connections<br/>peer::Seeker<br/>peer::Pusher"]
    Evict["Eviction<br/>eviction::Evictor"]
    Config["Config<br/>config::Service"]
    Backup["Backup<br/>backup::Tasks<br/>backup::Schedule"]
    Web -- "data.requested<br/>data.not_found<br/>data.search_requested<br/>data.stored<br/>nodes.received" --> Stats
    Config -- "data.requested<br/>data.not_found" --> Stats
    Stats -- "nodes.updated<br/>seek.updated" --> Web
    Conn -- "data.stored<br/>nodes.received<br/>connection.opened<br/>connection.failed" --> Stats
    Stats -- "nodes.updated<br/>candidates.updated<br/>seek.updated" --> Conn
    Evict -- "data.deleted<br/>eviction.candidates_requested" --> Stats
    Stats -- "eviction.candidates" --> Evict
    Web -- "data.not_found<br/>data.search_requested<br/>data.stored" --> Conn
    Conn -- "data.search_answered<br/>data.stored" --> Web
    Web -- "data.stored<br/>data.already_held<br/>data.not_stored" --> Evict
    Conn -- "data.stored<br/>data.already_held<br/>data.not_stored" --> Evict
    Web -- "data.stored" --> Config
    Config -- "address.dial_requested<br/>data.not_found" --> Conn
    Conn -- "address.dialed<br/>data.stored" --> Config
    Config -- "backup.build_requested<br/>backup.export_requested<br/>backup.restore_requested<br/>backup.job_configured<br/>backup.job_removed<br/>backup.run_requested" --> Backup
    Backup -- "backup.tasks_state<br/>backup.jobs_state<br/>data.stored" --> Config
    Backup -- "data.requested<br/>data.not_found<br/>data.stored" --> Stats
    Backup -- "data.not_found<br/>data.stored" --> Conn
    Backup -- "data.stored" --> Web
    Backup -- "data.stored<br/>data.not_stored" --> Evict
    Web -- "data.stored" --> Backup
    Conn -- "data.stored" --> Backup
    Evict -- "storage.full" --> Backup
```

The web server and `/config` each take `data.stored` in a
`storage::Arrivals`, which wakes the requests waiting for a part of an
application or a bundle, or for signed content. `backup::Tasks` takes it to
carry on a restore that waits for what the store lacks. The backup part's
`storage.full` goes to the `storage::StorageGate` its stores wait at.

Left out above: `data.stored` from Connections to its own `peer::Pusher`, from
the web server to its own `storage::Arrivals`, and from the backup part to its
own `backup::Tasks`;
`data.search_answered` from the web server's `api::SearchHandler` to its
`api::Service`; `peers.connected`, which no part takes yet; and the timers'
ticks, which each part posts to itself.

`/config` is served on a port of its own, apart from the main port
([HTTP API §2.3](../../docs/specs/HttpApi.md#23-local-configuration-interface)).
`config::Service` listens at `127.0.0.1` alone: on `network.config_port`
when the settings name one, `0` having the system pick it, and otherwise on
the first port free of the main port plus 100, plus 200, and so on. The node
refuses a `network.config_port` that is the main port, and, when none is
named, a main port that leaves no port 100 above it. As it starts, it logs
where `/config` is, as `/config is at http://127.0.0.1:8180/config/`. On the
main port, a `GET` of a page of `/config` is a `302` to the same path on
`/config`'s port, and anything else beneath `/config` is `404`, naming where
it is. `/config` is served as the hosts `network.config_hosts` names, as
shell-style patterns, by default `localhost`, `127.0.0.1`, and `::1`, and as
the name the machine gives itself.

The first request that `config::Guard` lets as far as the credential
captures it, from its `Authorization: Basic` header (§6.3).
`config::Credential` keeps the whole `user:password` as one Argon2id hash,
19 MiB and 2 passes, in `config-credential` in the data directory, which
only its owner may read. The file is read again for each request, so a lost
or forgotten credential is recovered by removing the file: the next
credential given is captured in its place
([§2.3.2](../../docs/specs/HttpApi.md#232-credential-storage)). The data
directory is `storage.data_dir`, by default `libranet/` in
`~/Library/Application Support` on macOS, and in `$XDG_DATA_HOME`, or
`~/.local/share` when that is not set, on Linux. There too are:

- `store/`, what each application keeps on the node, in a file for each
  (`app::Store`);
- `applications.json`, the applications registered and which of them are
  trusted, once `/config` has changed either (`app::Registry`);
- `backup_jobs.json`, the folders kept backed up, and the latest bundle of
  each, which nothing else records (`backup::JobsFile`);
- `backup_secret`, the password of every backup, without which none can be read,
  and which only its owner may read (`identity::BackupSecret`);
- `backup_jobs/`, the latest bundle of each folder kept backed up, expanded, so
  that the next backup need not read it back (`backup::ExpandedBackups`).

One record is elsewhere: the bundle a folder was last built as, or restored
from, is in `{name}.bundle` beside the folder (`backup::BuildRecord`).

## 3. Where to Find Things

### 3.1 The Layout

```text
cpp/
├── CMakeLists.txt     The build: options, warnings, and each library
├── conanfile.py       The libraries the node is built on
├── docs/              This document, Messages, the coding style, and the plans
└── src/
    ├── main.cpp       The libranet program
    └── <library>/     A library: its headers, its .cpp files, and its CMakeLists.txt
        ├── tests/     Its GoogleTest tests, built into <library>_tests
        └── fuzz/      A libFuzzer program for each of its parsers
```

What makes a thing easy to find:

- **A library is a directory under `src/`**, a CMake target named
  `libranet_<directory>` with the alias `libranet::<directory>`, and a
  namespace named for the directory. So `peer::Connections` is in
  `src/peer/Connections.hpp`, and is built into `libranet::peer`.
- **A file is named for the class it holds.** Headers are included from
  `src/`, as `#include "storage/Identifier.hpp"`. Small types that only one
  class uses are nested in it, as its `Settings`, its `Limits`, and the
  messages it posts or takes.
- **A header shows a class, and its `.cpp` file does the work.** The `.cpp`
  file's anonymous namespace holds the steps of the class's methods, so that
  its header holds little more than the class. Only templates, interfaces with
  no factory, messages, and constants are in a header alone; [Coding Style in
  Libranet](Coding%20Style%20in%20Libranet.md) lists them.
- **One source file is made by the build.** `app/CMakeLists.txt` writes the
  files of each application in [`applications/`](../../applications/) into
  `ShippedFiles.cpp`, in the build directory, from `app/ShippedFiles.cpp.in`,
  so that `app::Shipped` is built with them. Git keeps no copy of them in
  `cpp/`.
- **An interface is named `I…`**, as `storage::IDataSource` and
  `net::ISocket`, and makes its implementations with static factories, as
  `crypto::ISignKey::Ed25519()` and `net::ISocket::connect()`. An
  implementation is named for what it is, then what it is built on:
  `net::SocketPosix`, `crypto::Sha256OpenSsl`, `crypto::Sha256Macos`.
- **The tests of a class `X` are in `tests/TestX.cpp`**, in its library, with
  what several of them share in `tests/Fixtures.hpp`. The fuzzer of a parser
  of class `X` is `fuzz/FuzzX.cpp`.
- **A message is a type with a `static constexpr auto name`**: in `storage/`
  for those about content, as `storage::DataStored`; in `protocol/` for those
  between `/config` and the backup part, as `protocol::BuildRequest` and
  `protocol::TasksState`; and for the rest in the header of the class that
  posts or takes it, `stats::Recorder`, `eviction::Evictor`, or
  `peer::Connections`.

### 3.2 The Libraries

From those every other library uses, to the node itself:

| Library | Holds | Main classes |
| --- | --- | --- |
| [`types/`](../src/types/) | Values every library uses | `Json`, `Integer` (of any size), `BlockingQueue<Type>`, `ExpiringSet<Key>`, `Converter` (text, bytes, and hex; trimming text, and checking it is UTF-8), `Check` (of what a constructor is given); `Constants.hpp`: sizes, as `Megabyte`, the bits of bytes and hex digits, how much is read at a time, and the limits on what is decompressed; and `SharedSettings.hpp`: the setting names, and defaults, that several files use |
| [`net/`](../src/net/) | Addresses and sockets, on POSIX systems | `Address`, `IpAddress`, `ISocket`, `SocketPosix` |
| [`crypto/`](../src/crypto/) | Hashing, signing, encrypting, and password hashing, with OpenSSL, and on macOS with Apple's frameworks where they serve | `IHasher`, `ISignKey`, `IEncryptKey`, `IMultiKey`, `IPasswordHasher`, and their implementations; `Base64`, `Pem`, `DerReader`, `RsaDer` |
| [`unicode/`](../src/unicode/) | Unicode normalization, with utf8proc, and on macOS with Core Foundation | `Nfc` |
| [`logger/`](../src/logger/) | The log: lines at levels, from any thread, to stderr, stdout, a file, or the system log | `Logger` and its macros, `lInfo`, `lWarn`, and so on; `ILogOutput`, `ILogFormatter` |
| [`db/`](../src/db/) | A connection to an SQLite database | `Database`, `Database::Transaction`, `Batch`, `Statement`, `SqliteError` |
| [`msg/`](../src/msg/) | Messages, the channels that carry them, timers, and jobs in the background | `IMessage`, `Message<Type>`, `Channel`, `AsyncChannel`, `Handler`, `AsyncChannelOf<Type>`, `Timer`, `Jobs` |
| [`io/`](../src/io/) | Reading files, and input with limits; writing files whole; walking folders, and what a path names; files' extended attributes; and where the user's data and settings are kept | `IReader`, `BufferedReader`, `MeteredReader`, `SocketReader`, `FileReader`, `SafeWriteFile`, `Directories`, `DirectoryWalk`, `PathInfo`, `IgnoredPaths`, `ExtendedAttributes`, `Descriptor` |
| [`http/`](../src/http/) | Reading and writing HTTP, and the credentials of Basic authentication | `Request`, `Response`, `Headers`, `ResponseCode`, `Url`, `Query`, `Problem`, `StructuredField`, `BasicCredentials`, `ByteRange`, `MediaTypes`, `Tokens`; and the HTTP API's paths, the methods, and the names and values of headers, in `ApiPaths.hpp`, `Methods.hpp`, `HeaderNames.hpp`, and `HeaderValues.hpp` |
| [`storage/`](../src/storage/) | Content: its ids, the store, content archives, searches by prefix, and waiting for what is not here yet, or for room to store more; and the messages about content | `Identifier`, `HashPrefix`, `IDataSource`, `DataDir`, `MemorySource`, `CombinedSource`, `ArchiveSource`, `ArchiveWriter`, `AnnouncingStore`, `StorageGate`, `SearchAnswers`, `Arrivals`, `Departures`, `Zlib`, and `store_received()`; `DataStored`, `DataAlreadyHeld`, `DataNotStored`, `DataRequested`, `DataNotFound`, `DataDeleted`, `SearchAnswered`, `StorageFull` |
| [`bundle/`](../src/bundle/) | Bundles: files and directories cut into content, and read back from it, each new version stored as a layer over the last | `Bundle`, `EntryPath`, `Layers`, `Reader`, `FileReader`, `PartPath`, `Protection`, `SignedBundle`, `PathWalk`, `NeededObjects`; `Builder`, `DirectoryBuilder`, `PartWriter`, `AttributeTransfer`, `StoredVersion`, `StoredDirectory`, `ExpandedBundle` |
| [`identity/`](../src/identity/) | The node's identity, the secret of its backups, and the signatures on what nodes send each other (RFC 9421) | `NodeIdentity`, `BackupSecret`, `KnownKeys`, `MessageSigner`, `MessageVerifier`, `SignatureBase`, `ContentDigest` |
| [`protocol/`](../src/protocol/) | The bodies nodes send each other; and what `/config` is asked to do, and the reports on it | `NodeList`, `SeekList`, `SearchResults`, and `Body` and `HostName`, which they share; `DialRequest`, `BuildRequest`, `ExportRequest`, `BackupRequest`, `RestoreRequest`, `JobRemoved`, and `RunRequested`; `LocalPath`, `OnConflict`, and `RequestPassword`, which those share; `TasksState` and `JobsState` |
| [`web/`](../src/web/) | An HTTP/1.1 server, a thread for each connection; the checks that keep other sites' pages out of what only this machine is served; and serving the files bundles hold | `Server`, `ServerThread`, `PacedSocket`, `ConnectionInfo`, `SiteChecks`, `RefererPage`, `Refusals`, `BundlePaths` |
| [`app/`](../src/app/) | The applications the node ships, the paths it serves them at, and what each keeps on the node | `Shipped`, `Registry`, `Handler`, `OwnPages`, `Store` |
| [`api/`](../src/api/) | What the main port serves: the endpoints beneath `/data`, the applications, and where `/config` is | `Service`, `SignatureGuard`, `DataHandler`, `BundleReadHandler`, `NodesHandler`, `SeekHandler`, `SearchHandler`, `SignedHandler`, `ApplicationsHandler`, `ClientHandler`, `StoreHandler`; `PostedList` and `ServedBody`, which they share |
| [`eviction/`](../src/eviction/) | Keeping storage within its limits | `Evictor`, `Scorer` |
| [`stats/`](../src/stats/) | What the node remembers of the network, in SQLite | `Recorder`, `NodeAddresses`, `ContentUses`, `Sought` |
| [`peer/`](../src/peer/) | The node's outgoing connections, and all it does over them | `Connections`, `DialPlan`, `Buckets`, `FirstContact`, `NodeListPublisher`, `SeekFulfiller`, `PeerSession`, `PeerConnection`, `Seeker`, `Fetch`, `PeerSearch`, `Pusher`, `HandOff`; `AnsweredList`, `Batches`, `DataPath`, and `Parallel`, which they share |
| [`backup/`](../src/backup/) | Building folders, keeping them backed up, exporting bundles, and restoring them | `Tasks`, with `Build`, `Export`, and `Restore`, and `BuildRecord` and `DirectoryWriter`, which those use; `Schedule`, with `Backup`, `JobsFile`, and `ExpandedBackups`; `Worker`, which both run their work on |
| [`config/`](../src/config/) | `/config`, on a port of its own: whom it serves, and what it answers | `Service`, `Guard`, `Credential`, `NodeHandler`, `ApplicationsHandler`, `BackupHandler`, `BackupJobHandler`, `BackupReports`, `ConnectHandler`, `DialOutcomes`, `NotOffered` |
| [`node/`](../src/node/) | The node, which makes the rest, and its settings | `Node`, `SettingsFile`, `SettingsReader`, `SeedReader`, `StopSignals` |

### 3.3 Where to Look

| To change | Look in |
| --- | --- |
| How the node starts, the settings it reads, and what it makes | `node/Node.cpp`; `node/SettingsReader` for how a setting is read and checked, and `node/SeedReader` for the seeds; `types/SharedSettings.hpp` for the names and defaults several files use; and `main.cpp` for the command line and where the settings file is looked for |
| What an endpoint beneath `/data` answers | The handler in `api/` named for it, as `DataHandler` (§5.1); where each is registered, in `api/Service.cpp` |
| How a bundle is read, or a file within one | `bundle/Bundle` for its format, `bundle/Reader` for finding it in the store, and `bundle/FileReader` for its parts; `web/BundlePaths` for answering a request with one |
| Encrypted parts, and protected or signed bundles | `bundle/PartPath`, `bundle/Protection`, and `bundle/SignedBundle` |
| How a folder is turned into a bundle | `bundle/DirectoryBuilder` for its entries, with `io/DirectoryWalk` for what is in the folder, `bundle/PartWriter` for storing its files, and `bundle/AttributeTransfer` for extended attributes; `bundle/StoredVersion` and `bundle/StoredDirectory` for the bundle itself |
| What builds and backups leave out | `io/IgnoredPaths` for the node's own directories, `bundle/DirectoryBuilder` for what a bundle cannot hold, and `bundle/AttributeTransfer` for the extended attributes `backup.excluded_xattrs` names |
| Builds, exports, and restores asked for on `/config` | `backup/Tasks` for their order; `backup/Build`, with `backup/BuildRecord`; `backup/Export`, with `bundle/NeededObjects`; and `backup/Restore`, with `backup/DirectoryWriter` and `bundle/PathWalk` |
| Which folders are kept backed up, and when | `backup/Schedule`, with `backup/JobsFile` |
| What a backup stores, and when it makes a new bundle | `backup/Backup`, with `backup/ExpandedBackups`; `identity/BackupSecret` for its password |
| Which application answers a path, and which are trusted | `app/Registry`, and `app/Handler`, which serves one that is not trusted in a sandbox; `config/ApplicationsHandler` for changing either |
| The applications themselves | [`applications/`](../../applications/), which `app/CMakeLists.txt` builds into `app/Shipped` |
| What an application keeps on the node | `app/Store`, and `api/StoreHandler` |
| Which pages may ask what of the node | `app/OwnPages`, with `web/RefererPage`; and `web/SiteChecks` |
| What `/config` serves, and on which port | `config/Service.cpp`; on the main port, `api/Service.cpp` |
| Whom `/config` serves | `config/Guard`, with `web/SiteChecks` for other sites' pages, `config/Credential` for the credential, and `http/BasicCredentials` for reading it |
| What an endpoint beneath `/config/api` answers | `config/NodeHandler`; `config/ConnectHandler`, with `config/DialOutcomes`; `config/ApplicationsHandler`; `config/BackupHandler` and `config/BackupJobHandler`, with `config/BackupReports`; and `config/NotOffered`, for what the node does not offer yet |
| The `/config` page | [`applications/config/index.html`](../../applications/config/index.html), an application the node ships, which `config/Service` serves with `app/Handler` |
| Dialing an address `/config` asks for | `peer/Connections`, and `protocol/DialRequest` for how the address is read |
| How requests are read, and connections kept open, limited, and timed | `web/Server.cpp`, with `web/PacedSocket`, and `http/Request` |
| Which requests must be signed, and how many may come before a signer's key is held | `api/SignatureGuard`, whose `accept_or_answer()` each handler that needs a signature calls |
| How a message is signed, or a signature checked | `identity/MessageSigner`, `identity/MessageVerifier`, `identity/SignatureBase`, and `identity/ContentDigest`; for answers from peers, `peer/PeerSession` |
| How content is checked against its id | `storage::Identifier::content_of()` |
| How content is kept on disk | `storage/DataDir`, and `storage/CombinedSource` for several directories as one store |
| How content archives are read and written | `storage/ArchiveSource` and `storage/ArchiveWriter` |
| What builds and backups do while storage is full | `storage/StorageGate`, which `storage/AnnouncingStore` waits at |
| How a search by prefix is answered | `storage/SearchAnswers`, and `api/SearchHandler` |
| The bodies nodes exchange | `protocol/NodeList`, `protocol/SeekList`, `protocol/SearchResults` |
| A message: what it holds, who posts it, who takes it | [Messages](Messages.md), then the header that declares it |
| The tables in the database | The `schema` of `stats/NodeAddresses`, `stats/ContentUses`, and `stats/Sought`; `db/Batch` for how often they are written to disk, and `db/Database` for what is done with a damaged file |
| The HTTP API's paths, methods, and headers | `http/ApiPaths.hpp`, `http/Methods.hpp`, `http/HeaderNames.hpp`, and `http/HeaderValues.hpp` |
| The media type a file is served as | `http/MediaTypes` |
| The limits on what is decompressed | `types/Constants.hpp` |
| Which nodes are dialed, and when | `peer/DialPlan` and `peer/Buckets`; `peer/Connections` dials them, and the seeds while it knows no other |
| What happens at first contact with a peer | `peer/FirstContact`, with `peer/SeekFulfiller`, which `peer/Connections` also has read each peer's seek list again |
| Fetching, searching, pushing, and handing off content | `peer/Seeker`, which runs `peer/Fetch` and `peer/PeerSearch`; `peer/Pusher`; and `peer/HandOff` |
| What is evicted first, and when | `eviction/Scorer` for the order, `eviction/Evictor` for when; `storage/Departures` for what is being handed off |
| The code built on OpenSSL, Apple's frameworks, SQLite, zlib, miniz, utf8proc, or yaml-cpp | `crypto/*OpenSsl*` and `crypto/OpenSsl.hpp`; `crypto/*Macos*`, `crypto/CFObject.hpp`, and `crypto/CFBytes`; `unicode/`; `db/`; `storage/Zlib.cpp`; `storage/ArchiveSource.cpp` and `storage/ArchiveWriter.cpp`; `node/SettingsFile.cpp` |
| The fuzzer of a parser | The library's `fuzz/`; the [README](../README.md#fuzzing) lists them |

## 4. Library Dependencies

### 4.1 The Graph

Each arrow points from a library to one it uses. Arrows that follow from
others are left out: `api` uses `storage` too, through `app` and `identity`.
§4.2 lists every library each uses directly. The libraries of the parts of
§2, and `node`, are drawn with a heavy border.

```mermaid
flowchart TD
    libranet(["libranet<br/>main.cpp"])
    libranet --> node
    node --> api
    node --> backup
    node --> config
    backup --> bundle
    backup --> identity
    backup --> protocol
    config --> app
    config --> peer
    api --> app
    api --> identity
    api --> stats
    app --> web
    web --> bundle
    peer --> identity
    peer --> stats
    stats --> db
    stats --> eviction
    stats --> protocol
    eviction --> storage
    bundle --> http
    bundle --> storage
    bundle --> unicode
    identity --> http
    identity --> storage
    protocol --> http
    protocol --> storage
    http --> crypto
    http --> io
    storage --> crypto
    storage --> io
    storage --> msg
    unicode --> crypto
    msg --> types
    io --> net
    net --> types
    crypto --> types
    db --> types
    types --> logger

    classDef part stroke-width:3px
    class node,api,stats,eviction,peer,config,backup part
```

There are no cycles: no library uses one that uses it. The libraries fall
in three layers, each using only those in its own layer or below:

- **Foundations**: `types`, `net`, `crypto`, `unicode`, `logger`, `db`,
  `msg`, and `io`. They use no other library of the node's, but for `logger`,
  which all but `io` and `unicode` use; `types`, which all but `logger` and
  `unicode` use; `net`, which `io` uses; and `crypto`, which `unicode` uses on
  macOS. Each is of use to any program.
- **Building blocks**: `http`, `storage`, `bundle`, `identity`, `protocol`,
  `web`, and `app`. They are what nodes say to each other, and how: HTTP,
  content and its ids, bundles, signatures, the bodies of the protocol, and
  the applications. Each knows the network's rules, but runs nothing of its
  own, but for `web::Server`'s threads and the channels of a
  `storage::Arrivals` and a `storage::StorageGate`.
- **Parts**: `api`, `stats`, `eviction`, `peer`, `config`, and `backup`, those
  of §2, each with threads of its own; and `node`, which makes them.

### 4.2 Every Library Each Uses

What each library's code includes, tests and fuzzers aside, and what it is
built on from outside. Each `CMakeLists.txt` links these libraries
`PUBLIC`, but for three: `unicode` links `crypto` `PRIVATE`, as `node` does
`bundle`, and `db` does `logger`, and not `types`, from which it takes only
constants. The program links `node` alone, which brings `io` with it. A library
links what it is built on `PRIVATE` where only its `.cpp` files include it, as
`db` does SQLite, `storage` zlib and miniz, `unicode` utf8proc, and `node`
yaml-cpp.

| Library | Uses | Built on |
| --- | --- | --- |
| `types` | `logger` | Threads |
| `net` | `logger`, `types` | POSIX sockets |
| `crypto` | `logger`, `types` | OpenSSL 3.2 or newer; on macOS, CoreFoundation and Security |
| `unicode` | `crypto`, on macOS | utf8proc; on macOS, CoreFoundation |
| `logger` | — | Threads; syslog |
| `db` | `logger`, `types` | SQLite |
| `msg` | `logger`, `types` | Threads |
| `io` | `net`, `types` | POSIX files and directories, and extended attributes |
| `http` | `crypto`, `io`, `logger`, `types` | — |
| `storage` | `crypto`, `io`, `logger`, `msg`, `types` | Threads; zlib; miniz |
| `bundle` | `crypto`, `http`, `io`, `logger`, `msg`, `storage`, `types`, `unicode` | Threads; OpenSSL, to wipe secrets; POSIX `fnmatch()` |
| `web` | `bundle`, `http`, `io`, `logger`, `msg`, `net`, `storage`, `types` | Threads; POSIX `gethostname()` and `fnmatch()` |
| `identity` | `crypto`, `http`, `io`, `logger`, `storage`, `types` | Threads; OpenSSL, to make and wipe the backup secret |
| `protocol` | `crypto`, `http`, `logger`, `net`, `storage`, `types` | — |
| `app` | `bundle`, `crypto`, `http`, `io`, `logger`, `storage`, `types`, `web` | Threads; the files of `applications/`, built in |
| `eviction` | `logger`, `msg`, `storage`, `types` | Threads |
| `stats` | `db`, `eviction`, `logger`, `msg`, `protocol`, `storage`, `types` | — |
| `api` | `app`, `bundle`, `http`, `identity`, `logger`, `msg`, `net`, `protocol`, `stats`, `storage`, `types`, `web` | Threads |
| `peer` | `http`, `identity`, `io`, `logger`, `msg`, `net`, `protocol`, `stats`, `storage`, `types` | Threads |
| `config` | `app`, `bundle`, `crypto`, `http`, `identity`, `io`, `logger`, `msg`, `net`, `peer`, `protocol`, `storage`, `types`, `web` | Threads |
| `backup` | `bundle`, `identity`, `io`, `logger`, `msg`, `protocol`, `storage`, `types` | Threads; POSIX files |
| `node` | `api`, `app`, `backup`, `bundle`, `config`, `eviction`, `http`, `identity`, `io`, `logger`, `net`, `peer`, `protocol`, `stats`, `storage`, `types`, `web` | yaml-cpp; POSIX signals |
| `libranet` | `io`, `node` | POSIX `setrlimit()` |

The tests are built on GoogleTest, and the fuzzers on libFuzzer. Conan
provides OpenSSL, SQLite, zlib, miniz, yaml-cpp, and GoogleTest, and utf8proc
but on macOS ([`conanfile.py`](../conanfile.py)).

### 4.3 Why Some Arrows Are There

Most arrows are what they seem. These are less plain:

- **`net`, `crypto`, `db`, and `io` use `types`** for little: the constants of
  `types/Constants.hpp`, as the bits in a byte and how much is read at a
  time; `types::Converter`, for hex and bytes, in `net` and `crypto`; and
  `types::Check`, in `io`.
- **`http` uses `crypto`** for `crypto::Base64`, in which
  `http::StructuredField` reads and writes byte sequences; and **`io`** for
  `http::Request::read()` and `http::Response::read()`, which read through an
  `io::MeteredReader`.
- **`types`, `net`, `crypto`, `db`, and `http` use `logger`** to log an
  exception they catch, as a parser does that gives an empty answer in place of
  what was thrown; and **`msg`** to log what a callback or a job throws, as no
  caller is there to catch it.
- **`io` uses `net`** for `io::SocketReader`, which reads from a
  `net::ISocket`.
- **`storage` uses `crypto`** for `crypto::IHasher`, with which
  `storage::Identifier` checks that content hashes to its id; and **`msg`**
  for `storage::store_received()` and `storage::AnnouncingStore`, which post
  `data.stored`, `storage::Arrivals`, which takes it, and
  `storage::StorageGate`, which takes `storage.full`.
- **`bundle` uses `http`** for `http::MediaTypes`, with which it checks the
  content type a bundle names; **`msg`** to post that a part of a file is
  wanted, so that it is fetched; and **`unicode`** to normalize a username and
  password before a key is made from them.
- **`protocol` uses `crypto`** for `crypto::IHasher`, with which
  `protocol::LocalPath` makes the id a build, an export, a restore, or a backup
  job is known by, from the paths it names.
- **`web` uses `storage`** for `storage::Identifier`: a
  `web::ConnectionInfo` carries the id of the node whose signature verified
  on it; and **`bundle`** for `web::BundlePaths`, which both `app::Handler` and
  `api::BundleReadHandler` answer with.
- **`api` and `peer` use `stats`** for the messages `stats::Recorder` posts
  and takes, which are declared in `stats/Recorder.hpp`:
  `api::Service` takes `nodes.updated` and `seek.updated`, and
  `api::SearchHandler` posts `data.search_requested`, which `peer::Seeker`
  takes. `peer::DialPlan` also takes `stats::NodeAddresses::Candidate`s.
- **`stats` uses `eviction`** to answer `eviction::Evictor`'s
  `CandidatesRequested`, ranking what is held with `eviction::Scorer`.
- **`config` uses `peer`** for the messages `peer::Connections` takes and
  posts, which are declared in `peer/Connections.hpp`:
  `config::ConnectHandler` posts `address.dial_requested`, and
  `config::DialOutcomes` takes `address.dialed`. It also takes
  `peer::PeerConnection::Limits`, to know how long a dial may take.
- **`config` uses `web`** for a `web::Server` of its own, on `/config`'s port,
  and for `web::SiteChecks`; **`app`** for `app::Handler`, which serves its
  page; and **`crypto`** for `crypto::IPasswordHasher`, with which
  `config::Credential` hashes the credential.
- **`backup` uses `protocol`** for the requests it takes and the reports it
  posts; and **`identity`** for `identity::BackupSecret`, which protects the
  backups it makes and opens those it restores.
- **`node` uses `bundle`** for `bundle::AttributeTransfer`, which it gives
  builds and backups the extended attributes to leave out with.
- **`node` uses every part's library**, as it makes each part, and binds
  the functions below.

And some arrows are missing on purpose. A class that must ask something of
a library above it, or beside it, is given a function in its place, which
`node::Node` binds:

- `eviction::Evictor::Peers` hands an object off, and names the nodes
  connected: the node binds them to `peer::HandOff::hand_off()` and
  `peer::Connections::connected_ids()`; so `eviction` does not use `peer`.
- `api::DataHandler::IsHeldOff`, given in `api::Service::Settings`, says
  whether a search for content is held off: the node binds it to
  `peer::Fetch::is_held_off()`; so `api` does not use `peer`.
- `api::DataHandler::IsDeparting`, given in the same way, says whether content
  is being handed off: the node binds it to `storage::Departures::includes()`.
- `peer::Fetch`, `peer::HandOff`, `peer::Pusher`, and `peer::Seeker` each take
  a function, `Peers`, giving the sessions connected now: the node binds each
  to `peer::Connections::open_sessions()`, so that none of them needs the
  connections.
- `storage::SearchAnswers::FindHeld` gives what the store holds that begins
  with a prefix: `api::Service` binds it to the store's `starting_with()`.

Nor does `api` use `config`: once `config::Service` has taken its port, the
node tells `api::Service` which it is, with `set_config_port()`. And neither
`config` nor `backup` uses the other: each posts messages the other takes, which
are declared in `protocol`.

## 5. Class Diagrams

The diagrams below are UML class diagrams, one for each area of the code.
Each shows the classes of its libraries, and those of other libraries only
where they connect, each in a box for its namespace. They show the public
methods that say most of what a class is for, not all of them, and leave out
most nested types and every message but a few.

| Arrow | Means |
| --- | --- |
| `A <\|-- B` | B is derived from A |
| `A <\|.. B` | B implements the interface A |
| `A *-- B` | A owns B: a member, by value or `std::unique_ptr` |
| `A o-- B` | A shares B: a `std::shared_ptr` |
| `A --> B` | A refers to B, by a reference or a pointer, and B must outlive it |
| `A ..> B` | A uses B: makes it, calls it, or takes it as a parameter |

### 5.1 The Node and the Web Server

`node`, `api`, and `web`. `node::Node` owns each part, and what they share.
`api::Service` owns a `web::ServerThread`, which runs a `web::Server` on a
thread of its own, and registers each handler with it behind its
`api::SignatureGuard`, which checks the signature on each request that carries
one before the handler sees it, and signs each answer as the node. A handler
that must know which node is asking, as one that stores content or takes a
list, refuses a request with no signature, with
`SignatureGuard::accept_or_answer()`. Two are outside the guard, their answers
signed all the same: what is beneath `/config`, which the service answers
itself, and the applications' store, which only the node's own pages use, as a
browser signs nothing. The server calls the handler on the
thread serving the connection, with the `web::ConnectionInfo` it made for it,
which knows the address the connection came from and the address of this
machine it reached. It limits how many connections it serves at once, in all
and from each address, and reads and writes each through a `web::PacedSocket`,
which ends one whose client is too slow.

```mermaid
classDiagram
    direction TB
    namespace node {
        class Node {
            +run(SettingsFile, seeds)$
            +local_address() Address
        }
        class SettingsFile {
            +parse(text)$ SettingsFile
            +load(path)$ SettingsFile
            +value(name) string
            +list(name) List
        }
    }
    namespace api {
        class Service {
            +local_address() Address
            +own_endpoints() strings
            +set_config_port(port)
        }
        class SignatureGuard {
            +in_front_of(Handler) Handler
            +accept_or_answer(Request, Response)$ bool
        }
        class DataHandler
        class BundleReadHandler
        class NodesHandler
        class SeekHandler
        class SearchHandler
        class SignedHandler
        class ApplicationsHandler
        class ClientHandler
        class StoreHandler
    }
    namespace app {
        class Handler
        class Shipped
        class Registry
    }
    namespace web {
        class ServerThread {
            +register_handler(path, RequestHandler)
            +set_header_on_every_answer(name, value)
            +start(backlog)
            +stop()
        }
        class Server
        class PacedSocket
        class ConnectionInfo {
            +remote_address() Address
            +local_address() Address
            +has_local_client() bool
            +node() optional~Identifier~
            +set_node(Identifier)
            +send_body(reader, length)
            +close_after_answer()
        }
    }
    namespace storage {
        class IDataSource {
            <<interface>>
        }
        class CombinedSource
        class SearchAnswers
        class Arrivals
        class Departures
        class StorageGate
    }
    namespace identity {
        class NodeIdentity
        class BackupSecret
        class MessageSigner
        class MessageVerifier
    }
    namespace msg {
        class AsyncChannel
    }
    namespace net {
        class ISocket {
            <<interface>>
        }
    }
    namespace peer {
        class Fetch {
            +is_held_off(Identifier) bool
        }
        class Connections
        class Seeker
        class Pusher
        class HandOff
    }
    namespace eviction {
        class Evictor
    }
    namespace stats {
        class Recorder
    }
    namespace config {
        class ConfigService["Service"]
    }
    namespace backup {
        class Tasks
        class Schedule
    }

    Node ..> SettingsFile : reads
    Node *-- Shipped
    Node o-- CombinedSource : makes, shares
    Node *-- NodeIdentity
    Node *-- Fetch
    Node *-- Registry
    Node *-- Service
    Node *-- Connections
    Node *-- ConfigService : after Service and Connections
    Node ..> Service : tells the port /config took
    Node *-- Seeker
    Node *-- Pusher
    Node *-- HandOff
    Node *-- Evictor
    Node o-- Departures : shares with Evictor
    Node *-- StorageGate : made before Evictor
    Node *-- Recorder : after the parts it posts lists to
    Node o-- BackupSecret : shares with Tasks and Schedule
    Node *-- Tasks
    Node *-- Schedule : made last
    IDataSource <|.. CombinedSource
    Service *-- SignatureGuard
    Service *-- DataHandler
    Service *-- NodesHandler
    Service *-- SeekHandler
    Service *-- SearchHandler
    Service *-- SignedHandler
    Service *-- ApplicationsHandler
    Service *-- ClientHandler
    Service *-- StoreHandler
    Service *-- BundleReadHandler
    Service *-- Handler : serves the applications with
    Service *-- Arrivals : requests wait in
    Service *-- ServerThread
    Service *-- AsyncChannel : keeps the lists, and what peers name
    Service o-- SearchAnswers : adds what peers name to
    SignatureGuard *-- MessageVerifier
    SignatureGuard *-- MessageSigner
    MessageSigner --> NodeIdentity : signs as
    DataHandler o-- IDataSource
    DataHandler ..> Fetch : asks, as the node binds it
    DataHandler ..> Departures : asks, as the node binds it
    SignedHandler --> Arrivals : waits in
    DataHandler ..> BundleReadHandler : hands paths into a bundle to
    SearchHandler o-- SearchAnswers
    Handler --> Registry
    ApplicationsHandler --> Registry
    ServerThread *-- Server
    Server *-- ISocket : listens on
    Server ..> ConnectionInfo : one per connection
    Server ..> PacedSocket : one per connection
```

What each path on the main port is answered with, the longest that fits
first:

| Path | Answered by |
| --- | --- |
| `/data/{algorithm}/{hash}` | `api::DataHandler`: content, to a `GET`, and storing it, to a `PUT` |
| `/data/{algorithm}/{hash}/{path}` | `api::BundleReadHandler`: a file in a bundle, or a directory's entries |
| `/data/nodes` | `api::NodesHandler`: the node list, and taking a peer's |
| `/data/seek` | `api::SeekHandler`: the seek list, and taking a peer's |
| `/data/search/{prefix}` | `api::SearchHandler`: the ids that begin with a prefix, and taking a peer's answer |
| `/data/signed/{algorithm}/{hash}` | `api::SignedHandler`: signed content, once its signature is checked |
| `/data/applications` | `api::ApplicationsHandler`: the applications the node serves, to its own pages |
| `/data/client` | `api::ClientHandler`: whether the client is on this machine, to the node's own pages |
| `/data/store/{application}`, and `/{key}` beneath it | `api::StoreHandler`: the values an application keeps, to its own pages |
| `/config`, and each path beneath it | `api::Service`: where `/config` is (§2) |
| Any other path | `app::Handler`: a file of an application (§5.13) |

### 5.2 `/config`

`config`. `config::Service` owns a `web::ServerThread` of its own, at
`127.0.0.1` on `/config`'s port, and registers each handler with it behind a
`config::Guard`, signing every answer as the node, the guard's refusals among
them. The guard looks at the connection's addresses, then at the headers
`web::SiteChecks` reads and at the `Referer`, and last at the credential, which
`http::BasicCredentials` reads, and `config::Credential` captures or checks
(§6.3). Every answer carries `Guard::content_security_policy` as its
`Content-Security-Policy`, and no header granting a cross-origin request; the
server adds the policy to the answers it makes itself, as to a request it
cannot read (`web::Server::set_header_on_every_answer()`). The page is an
application like any other, `config`, which `app::Handler` serves on this port
alone. `config::ConnectHandler` has `peer::Connections` dial the address a
request names, by message, and waits in `config::DialOutcomes`, which hears
what came of each dial on a channel of its own (§6.4).

`config::ApplicationsHandler` registers applications with `app::Registry`, and
trusts and removes them. A `config::BackupHandler` for each kind of backup work
posts what a request asks for, which the backup part takes, and answers with
its id before the work is begun. What came of it is in the next answer to a
`GET`, from the last reports the backup part posted, which
`config::BackupReports` keeps (§5.14).

```mermaid
classDiagram
    direction TB
    namespace config {
        class Service {
            +local_address() Address
        }
        class Guard {
            +in_front_of(Handler) Handler
        }
        class Credential {
            +file() path
            +authenticate(credentials) bool
        }
        class NodeHandler
        class ApplicationsHandler
        class BackupHandler {
            +for_builds(reports, retry_after_ms)$ BackupHandler
            +for_exports(reports, retry_after_ms)$ BackupHandler
            +for_restores(reports, retry_after_ms)$ BackupHandler
            +for_jobs(reports, retry_after_ms)$ BackupHandler
        }
        class BackupJobHandler
        class BackupReports {
            +tasks() optional~TasksState~
            +jobs() optional~JobsState~
        }
        class NotOffered
        class ConnectHandler
        class DialOutcomes {
            +await(Ask) optional~AddressDialed~
            +stop()
        }
    }
    namespace app {
        class Handler
        class Registry
    }
    namespace storage {
        class Arrivals
    }
    namespace web {
        class ServerThread
        class RefererPage {
            +of(Request)$ RefererPage
            +path() string
        }
        class SiteChecks {
            +host_refusal(Request, ConnectionInfo) optional~Refusal~
            +page_refusal(Request) optional~Refusal~
        }
    }
    namespace http {
        class BasicCredentials {
            +try_parse(text)$ optional~BasicCredentials~
            +user_pass() string
        }
    }
    namespace crypto {
        class IPasswordHasher {
            <<interface>>
        }
    }
    namespace io {
        class FileReader
        class SafeWriteFile
    }
    namespace identity {
        class MessageSigner
    }
    namespace protocol {
        class DialRequest {
            +parse(text)$ DialRequest
            +endpoint() string
        }
    }
    namespace msg {
        class AsyncChannel
    }
    namespace peer {
        class Connections
        class DialRequested {
            <<message>>
        }
        class AddressDialed {
            <<message>>
        }
    }

    Service *-- ServerThread : at 127.0.0.1
    Service *-- DialOutcomes
    Service *-- Handler : serves the page with
    Service *-- Arrivals : requests for the page wait in
    Service ..> Guard : in front of each handler
    Service ..> MessageSigner : signs every answer with
    Service ..> NodeHandler
    Service ..> NotOffered : one for each feature
    Service ..> ConnectHandler
    Service ..> ApplicationsHandler
    Service ..> BackupHandler : one for each kind of work
    Service ..> BackupJobHandler
    Service *-- BackupReports
    ApplicationsHandler --> Registry : changes
    BackupHandler ..> BackupReports : lists what is in
    BackupJobHandler --> BackupReports
    BackupReports *-- AsyncChannel
    Guard *-- Credential
    Guard *-- SiteChecks
    Guard ..> RefererPage : reads the Referer with
    Guard ..> BasicCredentials : reads the credential with
    Credential ..> IPasswordHasher : Argon2id
    Credential ..> FileReader : reads with
    Credential ..> SafeWriteFile : captures with
    ConnectHandler --> DialOutcomes : waits in
    ConnectHandler ..> DialRequest : reads the body as
    ConnectHandler ..> DialRequested : posts
    Connections ..> DialRequested : takes
    Connections ..> AddressDialed : posts
    DialOutcomes ..> AddressDialed : takes
    DialOutcomes *-- AsyncChannel
```

What each path on `/config`'s port is answered with, once the guard lets it
through:

| Path | Answered by |
| --- | --- |
| `/config`, and each path beneath it outside `/config/api` | `app::Handler`: a file of the `config` application, to a `GET` or a `HEAD`, and `405` to any other method |
| `/config/api` | The endpoints `/config` serves, with the method and purpose of each, to a `GET` |
| `/config/api/node` | `config::NodeHandler`: the node's id, where its main port listens, and the first endpoint its node list names it at |
| `/config/api/connections` | `config::ConnectHandler`: a `POST` naming an address to connect to |
| `/config/api/applications`, and `/{name}` beneath it | `config::ApplicationsHandler`: the applications, to a `GET`; registering one, to a `POST`; and, beneath it, trusting one or not, to a `PATCH`, and removing one, to a `DELETE` |
| `/config/api/builds`, `exports`, and `restores` | `config::BackupHandler`: those asked for since the node started, and how each goes, to a `GET`; and asking for one, to a `POST` |
| `/config/api/backups` | `config::BackupHandler`: the folders kept backed up, and how each goes, to a `GET`; and keeping one backed up, or changing how often, to a `POST` |
| `/config/api/backups/{job_id}`, and `/run` beneath it | `config::BackupJobHandler`: no longer backing the folder up, to a `DELETE`; and, beneath it, backing it up at once, to a `POST` |
| `/config/api/metadata`, `connecting`, and `users`, and `trust` and `karma`, with each path beneath those two | `config::NotOffered`: `404`, saying what the node does not offer yet, which a later phase brings |
| Any other path | `404` |

### 5.3 Content

`storage` and `protocol`. Every part reads and writes content through
`storage::IDataSource`, which the node makes as a `storage::CombinedSource` over
a `storage::DataDir` for each directory, a `storage::ArchiveSource` for each
content archive, and a `storage::MemorySource` for the applications it ships.
Content that comes from outside goes in by `storage::store_received()`, which
checks it and posts `data.stored`, and a request for what is not here yet may
wait for it in a `storage::Arrivals`. What the node makes itself, as it builds
and backs up, goes in by a `storage::AnnouncingStore`, which waits at a
`storage::StorageGate` while storage is full, and then posts `data.stored` too.
Content is named by a `storage::Identifier`, an algorithm and a hash, and
searched for by a `storage::HashPrefix`. These `protocol` classes read and write
the bodies nodes send each other, each within 1 MiB; those `/config` is asked
with are in §5.14.

```mermaid
classDiagram
    direction TB
    namespace storage {
        class IDataSource {
            <<interface>>
            +has(Identifier) bool
            +get(Identifier) optional~Data~
            +put(Identifier, Data)
            +remove(Identifier) bool
            +size() uintmax_t
            +held() Helds
            +starting_with(HashPrefix) Identifiers
        }
        class CombinedSource {
            +create()$ Ptr
            +add(directory)
            +add(IDataSource)
            +add_subdirectories(directory)
        }
        class DataDir
        class MemorySource
        class ArchiveSource {
            +create(file)$ Ptr
        }
        class ArchiveWriter {
            +put(Identifier, Data) bool
            +commit()
        }
        class AnnouncingStore {
            +stop()
        }
        class StorageGate {
            +wait_for_room()
            +stop()
        }
        class Departures {
            +includes(Identifier) bool
        }
        class Arrivals {
            +await(Identifier, deadline, is_here) bool
            +stop()
        }
        class Identifier {
            +parse(text)$ Identifier
            +of(content)$ Identifier
            +try_from_json(value)$ optional~Identifier~
            +to_string() string
            +content_of(body, limit) optional~Data~
        }
        class HashPrefix {
            +parse(text)$ HashPrefix
            +matching_bits(Identifier) size_t
        }
        class SearchAnswers {
            +answer(HashPrefix) Identifiers
            +add(HashPrefix, Identifiers)
        }
        class Zlib {
            +compress(data, level)$ Data
            +decompress(data, limit)$ optional~Data~
        }
        class DataStored {
            <<message>>
        }
        class DataRequested {
            <<message>>
        }
        class DataNotFound {
            <<message>>
        }
        class DataDeleted {
            <<message>>
        }
        class SearchAnswered {
            <<message>>
        }
        class StorageFull {
            <<message>>
        }
    }
    namespace protocol {
        class Body {
            +read(text, limit, kind)$ Json
            +write(kind, count, json_of_first, limit)$ Body
        }
        class NodeList {
            +from_body(body, limit)$ NodeList
            +add(endpoint, node_id)
            +resolved(source_address) NodeList
            +body(limit) Body
        }
        class SeekList {
            +from_body(body, limit)$ SeekList
            +data() Identifiers
            +search() HashPrefixes
            +body(limit) Body
        }
        class SearchResults {
            +from_body(body, limit)$ SearchResults
            +results() Identifiers
            +answer(Response)
        }
    }
    namespace io {
        class SafeWriteFile
    }
    namespace crypto {
        class IHasher {
            <<interface>>
        }
    }

    IDataSource <|.. CombinedSource
    IDataSource <|.. DataDir
    IDataSource <|.. MemorySource
    IDataSource <|.. ArchiveSource
    IDataSource <|.. AnnouncingStore
    AnnouncingStore o-- IDataSource : stores in
    AnnouncingStore --> StorageGate : waits at
    AnnouncingStore ..> DataStored : posts
    StorageGate ..> StorageFull : takes
    ArchiveWriter *-- SafeWriteFile : writes with
    CombinedSource o-- "*" IDataSource : reads all, writes the first
    Arrivals ..> DataStored : takes
    DataDir ..> SafeWriteFile : writes with
    IDataSource ..> Identifier
    IDataSource ..> HashPrefix
    HashPrefix ..> Identifier : matches
    Identifier ..> IHasher : checks content with
    Identifier ..> Zlib : decompresses with
    SearchAnswers ..> HashPrefix
    NodeList ..> Identifier : node ids
    SeekList *-- "*" Identifier : data
    SeekList *-- "*" HashPrefix : search
    SearchResults *-- "*" Identifier : results
    NodeList ..> Body : read and written as
    SeekList ..> Body
    SearchResults ..> Body
    Body ..> Zlib
```

### 5.4 Identity and Signatures

`identity`. A node's id is the `storage::Identifier` of its public key, so
`identity::KnownKeys` reads another node's key from the store, by its id.
`identity::MessageSigner` signs what the node sends, and
`identity::MessageVerifier` checks what it receives: `api::SignatureGuard`
uses both for the web server, and `peer::PeerSession` both for each peer.
`identity::BackupSecret` is the random password every backup is protected with,
read from its file, or made, when it is first asked for.

```mermaid
classDiagram
    direction TB
    namespace identity {
        class NodeIdentity {
            +id() Identifier
            +public_pem() string
            +sign(data) Data
        }
        class BackupSecret {
            +file() path
            +bytes() string_view
        }
        class KnownKeys {
            +key(node_id) optional~Key~
        }
        class MessageSigner {
            +sign(Request)
            +sign(Response)
            +sign_answer(Request, Response)
        }
        class MessageVerifier {
            +verify(Request) optional~Signer~
            +verify(Response) optional~Signer~
        }
        class SignatureBase {
            +of(Request, Parameters)$ SignatureBase
            +of(Response, Parameters)$ SignatureBase
            +to_string() string
        }
        class ContentDigest {
            +of(body)$ ContentDigest
            +parse(text)$ ContentDigest
            +matches(body) bool
        }
    }
    namespace crypto {
        class ISignKey {
            <<interface>>
        }
        class IHasher {
            <<interface>>
        }
    }
    namespace storage {
        class IDataSource {
            <<interface>>
        }
        class Identifier
    }
    namespace http {
        class StructuredField
    }

    NodeIdentity *-- ISignKey : its Ed25519 key
    NodeIdentity *-- Identifier : its id
    NodeIdentity ..> IDataSource : puts its public key in
    MessageSigner --> NodeIdentity : signs as
    MessageSigner ..> SignatureBase
    MessageSigner ..> ContentDigest
    MessageVerifier o-- KnownKeys
    MessageVerifier ..> SignatureBase
    MessageVerifier ..> ContentDigest
    KnownKeys o-- IDataSource : reads keys from
    KnownKeys o-- "*" ISignKey : keeps, by node id
    ContentDigest *-- StructuredField
    ContentDigest ..> IHasher
    SignatureBase ..> StructuredField
```

### 5.5 Cryptography

`crypto`. Each interface makes its implementations with a factory, defined in
its `.cpp` file, which picks the one built for the platform. On macOS, SHA-256,
AES, and RSA are built on Apple's frameworks; elsewhere, on OpenSSL. Ed25519,
which node ids are made from, and Argon2id, which the `/config` credential is
hashed with and a bundle's password makes a key with, are built on OpenSSL
everywhere.

```mermaid
classDiagram
    direction TB
    namespace crypto {
        class IHasher {
            <<interface>>
            +Sha256()$ Ptr
            +update(data)
            +digest() Data
        }
        class Sha256OpenSsl
        class Sha256Macos
        class ISignKey {
            <<interface>>
            +Ed25519()$ Ptr
            +from_pem(pem)$ Ptr
            +sign(data) Data
            +verify(data, signature) bool
            +public_pem() string
        }
        class Ed25519OpenSsl
        class RsaSignKeyOpenSsl
        class RsaSignKeyMacos
        class IEncryptKey {
            <<interface>>
            +Aes(key, mode, padding)$ Ptr
            +encrypt(plaintext, vector) Data
            +decrypt(ciphertext, vector) string
        }
        class AesOpenSsl
        class AesMacos
        class RsaEncryptKeyOpenSsl
        class RsaEncryptKeyMacos
        class IMultiKey {
            <<interface>>
            +Rsa(key_bits)$ Ptr
            +from_pem(pem)$ Ptr
            +RsaPssSha256() ISignKey
            +RsaOaepSha256() IEncryptKey
        }
        class RsaOpenSsl
        class RsaMacos
        class IPasswordHasher {
            <<interface>>
            +Argon2id(costs)$ Ptr
            +hash_password(password) string
            +verify_password(password, hash) bool
            +derive_key(password, salt) Data
        }
        class Argon2idOpenSsl
    }

    IHasher <|.. Sha256OpenSsl
    IHasher <|.. Sha256Macos
    ISignKey <|.. Ed25519OpenSsl
    ISignKey <|.. RsaSignKeyOpenSsl
    ISignKey <|.. RsaSignKeyMacos
    IEncryptKey <|.. AesOpenSsl
    IEncryptKey <|.. AesMacos
    IEncryptKey <|.. RsaEncryptKeyOpenSsl
    IEncryptKey <|.. RsaEncryptKeyMacos
    IMultiKey <|.. RsaOpenSsl
    IMultiKey <|.. RsaMacos
    IPasswordHasher <|.. Argon2idOpenSsl
    RsaOpenSsl ..> RsaSignKeyOpenSsl : makes
    RsaOpenSsl ..> RsaEncryptKeyOpenSsl : makes
    RsaMacos ..> RsaSignKeyMacos : makes
    RsaMacos ..> RsaEncryptKeyMacos : makes
```

Beside these are the helpers the implementations share. `bundle` uses
`Base64`, `Pem`, and `OpenSsl.hpp` too, and `http` `Base64`:

| Helper | For |
| --- | --- |
| `Base64` | Base64 text, to and from bytes |
| `Pem` | PEM's armor: a label, and Base64 lines |
| `DerReader` | One element of DER at a time |
| `RsaDer` | RSA keys in DER, between PKCS #1 and the forms that hold it |
| `RsaPemOpenSsl`, `RsaPemMacos` | RSA keys to and from PEM, on each platform |
| `OpenSsl.hpp` | `OpenSslBytes`, `OpenSslFree`, `OpenSslDer`, and `OpenSslError`: OpenSSL's bytes, objects, DER, and errors |
| `CFObject`, `CFBytes` | Core Foundation's objects, released when they go, and its data |

### 5.6 Peers

`peer`. `peer::Connections` dials the nodes `peer::DialPlan` names, to fill
the `peer::Buckets` of node ids left empty, and makes first contact with each
over a new `peer::PeerConnection` (`peer::FirstContact`), which gives a
`peer::PeerSession` once the node has proved its id. A session signs each
request, and checks each answer, over a connection that sends requests
without waiting for each answer. `Connections` takes its messages on an
`msg::AsyncChannel`, with a `msg::Timer` for its checks, at each of which it
has the `peer::SeekFulfiller` it shares with `FirstContact` read again the
seek lists that are due; `FirstContact` and `SeekFulfiller` share the store.
An address `/config` asks for (`address.dial_requested`) it dials at once,
on a thread of its own, outside the peer mix and whatever the address's
rest, and posts what came of it (`address.dialed`, §6.4).

```mermaid
classDiagram
    direction TB
    namespace peer {
        class Connections {
            +open_sessions() sessions
            +connected_ids() Identifiers
        }
        class DialPlan {
            +to_dial(candidates, connected) Candidates
            +rest_failed(node_id)
            +rest_turned_away(node_id)
        }
        class Buckets {
            +primary_bucket(node_id) size_t
            +gaps(server_ids) Gaps
        }
        class FirstContact {
            +make(connection, own_list, own_seek_list) Contact
        }
        class NodeListPublisher {
            +publish(added, sessions) size_t
        }
        class SeekFulfiller {
            +fulfill(PeerSession, SeekList)
            +refresh(sessions) size_t
        }
        class PeerSession {
            +exchange(requests) Responses
            +node_id() Identifier
            +try_ask(Request) optional~Response~
            +open_by_best_match(sessions, HashPrefix)$ sessions
            +close()
        }
        class PeerConnection {
            +send(Request) future~Response~
            +is_open() bool
            +was_turned_away() bool
            +close()
        }
    }
    namespace identity {
        class MessageSigner
        class MessageVerifier
    }
    namespace net {
        class ISocket {
            <<interface>>
        }
    }

    Connections *-- DialPlan
    Connections *-- FirstContact
    Connections *-- NodeListPublisher
    Connections o-- SeekFulfiller : refreshes with
    Connections o-- "*" PeerSession : peers connected
    Connections ..> PeerConnection : makes, to dial
    DialPlan *-- Buckets
    FirstContact *-- MessageSigner
    FirstContact *-- MessageVerifier
    FirstContact o-- SeekFulfiller
    FirstContact ..> PeerSession : makes
    NodeListPublisher ..> PeerSession : posts node lists to
    SeekFulfiller ..> PeerSession : puts to
    PeerSession *-- PeerConnection
    PeerSession *-- MessageSigner
    PeerSession *-- MessageVerifier
    PeerConnection *-- ISocket
```

The rest of `peer` does its work over the sessions connected: `Fetch`,
`HandOff`, `Pusher`, and `Seeker` are each given a function that gives them
(`Peers`), and `PeerSearch` is given them for each pass. `Fetch`,
`PeerSearch`, and `HandOff` run on the threads that call them. `Seeker`
takes `data.not_found` and `data.search_requested` on a `msg::AsyncChannel`
of its own, with a `msg::Timer` for the passes that come due, and runs each
fetch, and each making of passes, on a thread of its own. A fetch that must
wait, for its next pass or for peers slow to answer, gives its thread back, and
`Seeker` carries it on once `Fetch::take_due()` names it. `Pusher` takes
`data.stored` on a `msg::AsyncChannel` of its own.

```mermaid
classDiagram
    direction TB
    namespace peer {
        class Seeker
        class Fetch {
            +fetch(Identifier) Outcome
            +take_due() Identifiers
            +is_held_off(Identifier) bool
            +stop()
        }
        class PeerSearch {
            +start(HashPrefix, asker) bool
            +make_passes(sessions) optional~time_point~
        }
        class HandOff {
            +hand_off(Identifier) optional~Identifier~
        }
        class Pusher {
            +push(stored) size_t
        }
        class PeerSession
    }
    namespace storage {
        class IDataSource {
            <<interface>>
        }
    }

    Seeker --> Fetch : fetches with
    Seeker *-- PeerSearch
    Fetch ..> PeerSession : asks
    PeerSearch ..> PeerSession : asks
    HandOff ..> PeerSession : puts to
    Pusher ..> PeerSession : puts to
    Fetch o-- IDataSource
    HandOff o-- IDataSource
    Pusher o-- IDataSource
```

### 5.7 Stats and the Database

`stats` and `db`. `stats::Recorder` is the only class that opens the
database. It keeps a table for each of `stats::NodeAddresses`,
`stats::ContentUses`, and `stats::Sought`, each of which prepares the
`db::Statement`s it needs on the `db::Database` the recorder owns, and is
used from the recorder's thread alone. The recorder also keeps the
`protocol::NodeList` and `protocol::SeekList` it last derived, and takes its
messages on a `msg::AsyncChannel`, with a `msg::Timer` for its derivations.
What it records waits in a `db::Batch`, committed at each derivation, so a
crash loses what came since. As it starts, and after records are lost, it
compares the records with what the store holds. A database that is damaged as it
is opened is set aside, with `.damaged` added to its name, and a new one
started.

```mermaid
classDiagram
    direction TB
    namespace stats {
        class Recorder
        class NodeAddresses {
            +schema$
            +record_learned(NodeList, Source)
            +record_success(node_id, endpoint)
            +record_failure(node_id, endpoint)
            +node_list(own_id, ...) NodeList
            +candidates(own_id) Candidates
        }
        class ContentUses {
            +schema$
            +record_stored(Identifier, size)
            +record_requested(Identifier)
            +record_deleted(Identifier)
            +held() Helds
        }
        class Sought {
            +schema$
            +record_sought(Identifier) bool
            +record_sought(HashPrefix) bool
            +record_found(Identifier) bool
            +forget_expired()
            +seek_list() SeekList
        }
    }
    namespace db {
        class Database {
            +open_or_replace(file, schema)$ Database
            +execute(sql)
        }
        class Batch {
            +record(change)
            +commit()
        }
        class Transaction {
            +commit()
        }
        class Statement {
            +bind(value) Statement
            +step() bool
            +text(column) string
            +integer(column) int64_t
            +time(column) Time
        }
        class SqliteError
    }
    namespace storage {
        class IDataSource {
            <<interface>>
        }
    }

    Recorder *-- Database
    Recorder *-- Batch
    Batch *-- Transaction
    Recorder o-- IDataSource : compares its records with
    Recorder *-- NodeAddresses
    Recorder *-- ContentUses
    Recorder *-- Sought
    NodeAddresses --> Database
    ContentUses --> Database
    Sought --> Database
    NodeAddresses ..> Statement
    ContentUses ..> Statement
    Sought ..> Statement
    Statement --> Database : prepared on
    Transaction --> Database : open on
    Database ..> SqliteError : throws
```

### 5.8 Eviction

`eviction`. `eviction::Evictor` asks `stats::Recorder`, by message, what to
let go of first, and the recorder ranks what is held with
`eviction::Scorer`. The evictor hands each object off through the functions
it is given (`Evictor::Peers`), which `node::Node` binds to `peer::HandOff`
and `peer::Connections`, and deletes it from the store once a peer took it. From
before the offer until then, a `storage::Departures` names the object, so that
two nodes handing it to each other do not both delete it. The evictor also
checks storage on a `msg::Timer`, and posts `storage.full` as it starts, and
whenever that changes.

```mermaid
classDiagram
    direction TB
    namespace eviction {
        class Evictor {
            +free_space_in(directory)$ FreeSpace
        }
        class Peers {
            +hand_off(Identifier) optional~Identifier~
            +connected() Identifiers
        }
        class Scorer {
            +score(Identifier, size, requests, last_used) double
        }
        class CandidatesRequested {
            <<message>>
        }
        class Candidates {
            <<message>>
        }
    }
    namespace stats {
        class Recorder
    }
    namespace peer {
        class HandOff {
            +hand_off(Identifier) optional~Identifier~
        }
    }
    namespace storage {
        class IDataSource {
            <<interface>>
        }
        class Departures {
            +includes(Identifier) bool
        }
        class StorageFull {
            <<message>>
        }
    }

    Evictor *-- Peers
    Evictor o-- IDataSource : deletes from
    Evictor o-- Departures : names what it hands off in
    Evictor ..> StorageFull : posts
    Evictor ..> CandidatesRequested : posts
    Recorder ..> CandidatesRequested : takes
    Recorder ..> Candidates : posts
    Evictor ..> Candidates : takes
    Recorder ..> Scorer : ranks with
    Peers ..> HandOff : bound to
```

### 5.9 Messages and Threads

`msg`. A `msg::Channel` listens on names; `Channel::post()` wraps a value
in a `msg::Message` and puts it in the queue of every channel listening on
its name, from a registry of them all. A `msg::AsyncChannel` takes what
reaches it on a thread of its own, and calls its callback with each, in
order; or it is made with a `msg::Handler` for each type of message, and calls
the one for each. What a callback throws is logged. A `msg::Timer` posts a
`Timer::Tick` under a name every interval. `msg::Jobs` runs each job it is
given on a thread of its own, and waits for them all as it stops.

```mermaid
classDiagram
    direction TB
    namespace msg {
        class IMessage {
            <<interface>>
            +to_string() string
        }
        class Message~Type~ {
            +value() Type
        }
        class Channel {
            +post(value)$
            +post(name, value)$
            +post_message(name, message)$
            +next_message(timeout) optional~Ptr~
            +next~Type~(timeout) optional~Type~
        }
        class AsyncChannel {
            +stop()
        }
        class AsyncChannelOf~Type~
        class Handler {
            +of~Type~(function)$ Handler
            +handle(message)
        }
        class Jobs {
            +start(job)
            +stop()
        }
        class Timer
        class Tick {
            <<message>>
        }
    }
    namespace types {
        class BlockingQueue~Type~ {
            +push(item)
            +pop() Type
        }
    }

    IMessage <|-- Message
    Channel <|-- AsyncChannel
    AsyncChannel <|-- AsyncChannelOf
    AsyncChannel *-- "*" Handler
    Channel *-- BlockingQueue : its queue of messages
    Channel ..> IMessage : carries
    Timer ..> Channel : posts with
    Timer ..> Tick : posts
```

### 5.10 Input, Output, and Sockets

`io` and `net`. A `net::ISocket` is made by `bind()`, `connect()`, or
`accept()`. Readers are stacked: `web::Server` and `peer::PeerConnection` each
read through a `MeteredReader` over a `BufferedReader` over a `SocketReader`,
so that no input from outside takes more than its limit. Each file the node
reads itself, the database aside, it reads through an `io::FileReader`: the
settings and the seeds, the node's key, the `/config` credential, the
applications' stores and registry, the store's content, and the records of
backups (§2). All of these but the settings and the seeds it writes whole,
through an `io::SafeWriteFile`, which renames what it wrote into place, or links
it into place where no file must be there already, as when the `/config`
credential is captured. Content archives miniz reads and writes itself.

A folder to build is walked by an `io::DirectoryWalk`, which gives an
`io::PathInfo` for each path beneath it, follows no symlink, and passes over
the `io::IgnoredPaths`, as the node's own data directory is. `PathInfo` says
what a path names, whatever the platform, and `ExtendedAttributes` reads and
sets the attributes of files and folders.

```mermaid
classDiagram
    direction TB
    namespace net {
        class ISocket {
            <<interface>>
            +bind(Address)$ Ptr
            +connect(Address, timeout)$ Ptr
            +listen(backlog)
            +accept() Ptr
            +send(data) size_t
            +receive(buffer) bool
            +shutdown()
            +close()
        }
        class SocketPosix
        class Address {
            +parse(endpoint)$ Address
            +host() string
            +port() Port
            +resolve() strings
        }
        class IpAddress {
            +try_parse(text)$ optional~IpAddress~
            +is_loopback() bool
        }
    }
    namespace io {
        class IReader {
            <<interface>>
            +read_some(data, size) optional~size_t~
            +read_line(eol_action) optional~string~
            +read_exact(size) Data
            +read_until(delimiter) string
        }
        class BufferedReader
        class MeteredReader {
            +reset(max_bytes)
        }
        class SocketReader
        class FileReader {
            +read_all() string
        }
        class LimitExceeded
        class SafeWriteFile {
            +writable_path() path
            +write(contents)
            +commit()
            +write_if_absent(contents) bool
            +commit_if_absent() bool
        }
        class Directories {
            +user_app_data()$ optional~path~
            +user_config()$ optional~path~
        }
        class DirectoryWalk {
            +next() optional~Item~
            +open(PathInfo)$ Ptr
        }
        class PathInfo {
            +same_as(PathInfo) bool
            +details() optional~Details~
        }
        class IgnoredPaths {
            +includes(PathInfo) bool
            +check_not_ignored(folder)
        }
        class ExtendedAttributes {
            +names(path)$ strings
            +value(path, name)$ optional~Data~
            +set(descriptor, name, value)$
        }
        class Descriptor {
            +value() int
            +close(path_text)
        }
    }

    ISocket <|.. SocketPosix
    ISocket ..> Address
    IReader <|.. BufferedReader
    IReader <|.. MeteredReader
    IReader <|.. SocketReader
    IReader <|.. FileReader
    BufferedReader *-- IReader : reads ahead from
    MeteredReader *-- IReader : counts what it reads from
    MeteredReader ..> LimitExceeded : throws
    SocketReader --> ISocket : reads from
    DirectoryWalk *-- IgnoredPaths : passes over
    DirectoryWalk ..> PathInfo : gives
    DirectoryWalk ..> IReader : opens files as
    IgnoredPaths *-- "*" PathInfo
```

### 5.11 HTTP

`http`. `Request::read()` and `Response::read()` each read one through an
`io::MeteredReader`, within limits, and `to_string()` writes it. An error is
answered with a `Problem` (RFC 9457). `StructuredField` reads and writes the
dictionaries signatures and digests are sent in (RFC 9651). `BasicCredentials`
reads the username and password of an `Authorization: Basic` header (RFC 7617),
and wipes the password as it goes. `ByteRange` reads a `Range` header, and
`MediaTypes` picks the type a file is served as.

```mermaid
classDiagram
    direction TB
    namespace http {
        class Request {
            +read(reader, limits)$ optional~Request~
            +make(method, target, body, content_type)$ Request
            +method() string
            +uri() string
            +headers() Headers
            +body() string
        }
        class Response {
            +read(reader, limits)$ optional~Response~
            +code() ResponseCode
            +headers() Headers
            +body() string
            +answer(status, content_type, body)
        }
        class Headers
        class ResponseCode
        class Url {
            +try_parse(text)$ optional~Url~
        }
        class Query {
            +parse(text)$ Query
        }
        class Problem {
            +answer(Response)
            +to_json() Json
        }
        class StructuredField {
            +parse(text)$ StructuredField
            +to_string() string
        }
        class BasicCredentials {
            +try_parse(text)$ optional~BasicCredentials~
            +username() string
            +password() string
            +user_pass() string
        }
        class ByteRange {
            +try_parse(text, file_size)$ optional~ByteRange~
            +content_range() string
        }
        class MediaTypes {
            +for_file(path, bundle_content_type)$ string
        }
    }
    namespace io {
        class MeteredReader
    }
    namespace crypto {
        class Base64
    }

    Request *-- Headers
    Response *-- Headers
    Response *-- ResponseCode
    Request ..> MeteredReader : read through
    Response ..> MeteredReader : read through
    Url *-- Query
    Problem ..> Response : answers
    Problem ..> ResponseCode
    StructuredField ..> Base64
    BasicCredentials ..> Base64
```

### 5.12 Bundles

`bundle`. A bundle is JSON that names the content a file is cut into, or the
files of a directory ([Bundle
Specification](../../docs/specs/BundleSpecification.md)). A `bundle::Reader`
finds one in the store by its name, opens it when it is protected by a password
and it is given the credentials, lays its extensions over each other
(`bundle::Layers`), and keeps those it read last. A `bundle::FileReader` reads
a file, or a span of one, from its parts, one at a time, checking each before
any of it is read out. It posts that each part the store lacks is wanted, so
that it is fetched, and waits for it in a `storage::Arrivals`.

```mermaid
classDiagram
    direction TB
    namespace bundle {
        class Bundle {
            +parse(data)$ Bundle
            +contents() Contents
        }
        class EntryPath {
            +parse(text)$ EntryPath
        }
        class Layers {
            +resolve(Directory, load)$ Layers
            +entries() Entries
            +missing() CasPaths
        }
        class Reader {
            +read(name, credentials) Result
        }
        class FileReader {
            +size() optional~uint64_t~
            +await_first_part(deadline) bool
        }
        class PartPath {
            +parse(text)$ PartPath
            +identifier() Identifier
            +open(ciphertext, limit) Data
        }
        class Protection {
            +parse(data)$ Protection
            +open(credentials, limit) string
        }
        class SignedBundle {
            +parse(data)$ SignedBundle
            +signer() Identifier
            +contents(IDataSource) optional~string~
        }
        class Cipher {
            +with_key(key)$ Ptr
        }
    }
    namespace io {
        class IReader {
            <<interface>>
        }
    }
    namespace storage {
        class IDataSource {
            <<interface>>
        }
        class Arrivals
        class DataRequested {
            <<message>>
        }
        class DataNotFound {
            <<message>>
        }
    }
    namespace crypto {
        class IEncryptKey {
            <<interface>>
        }
        class IPasswordHasher {
            <<interface>>
        }
        class ISignKey {
            <<interface>>
        }
    }
    namespace unicode {
        class Nfc {
            +normalize(text)$ string
        }
    }

    Reader o-- IDataSource : reads from
    Reader ..> Bundle
    Reader ..> Layers
    Reader ..> PartPath : opens what is stored encrypted with
    Reader ..> Protection
    Layers ..> Bundle : overlays
    Bundle *-- "*" EntryPath
    IReader <|.. FileReader
    FileReader o-- IDataSource
    FileReader --> Arrivals : waits in
    FileReader ..> PartPath
    FileReader ..> DataRequested : posts
    FileReader ..> DataNotFound : posts
    PartPath ..> Cipher
    Protection ..> Cipher
    Cipher ..> IEncryptKey : makes
    Protection ..> IPasswordHasher : makes a key with
    Protection ..> Nfc
    SignedBundle ..> ISignKey : checks with
    SignedBundle ..> IDataSource : finds the signer's key in
```

`bundle::Builder` makes a directory bundle from files in memory, as
`app::Shipped` does, and `bundle::DirectoryBuilder` makes a directory bundle's
entries from a folder on disk. Given the entries of the version before, it
reads only the files that have changed. Both store the parts of files through a
`bundle::PartWriter`, which may encrypt each, and `bundle::AttributeTransfer`
records a file's extended attributes, and sets them again in a restore. A
directory too large for one object is split into chunks that it extends
(`bundle::StoredDirectory`). `bundle::StoredVersion` stores a new version as a
layer over the last, holding only what changed, or whole when there are too many
layers. It works from a `bundle::ExpandedBundle`, the last version with its
extensions overlaid.

```mermaid
classDiagram
    direction TB
    namespace bundle {
        class Builder {
            +add(path, content)
            +store_bundle() Identifier
        }
        class DirectoryBuilder {
            +build(folder, ignored, previous) Result
        }
        class PartWriter {
            +store(content) Identifier
            +store_file(reader) File
        }
        class AttributeTransfer {
            +record(path, PartWriter) ExtendedAttributes
            +set(descriptor, xattrs, IDataSource) Result
        }
        class StoredVersion {
            +store(version, superseded, PartWriter, max_layers, password)$ StoredVersion
            +identifier() Identifier
            +expanded(entries) ExpandedBundle
        }
        class StoredDirectory {
            +store(directory, PartWriter, password)$ StoredDirectory
            +identifier() Identifier
        }
        class ExpandedBundle {
            +read(Reader, name, credentials)$ optional~ExpandedBundle~
            +entries() Entries
            +changes(version) Entries
        }
        class NeededObjects {
            +of(name, IDataSource, limit, credentials)$ NeededObjects
            +identifiers() Identifiers
            +missing() Identifiers
        }
        class PathWalk {
            +follow(entries, path, unlisted)$ Result
        }
        class Protection {
            +protect(content, password)$ string
        }
        class PartPath {
            +encrypt(content)$ Encrypted
        }
        class Reader
    }
    namespace io {
        class DirectoryWalk
        class ExtendedAttributes
    }
    namespace storage {
        class IDataSource {
            <<interface>>
        }
    }

    Builder *-- PartWriter
    Builder ..> StoredDirectory
    DirectoryBuilder *-- PartWriter
    DirectoryBuilder *-- AttributeTransfer
    DirectoryBuilder ..> DirectoryWalk : walks the folder with
    AttributeTransfer ..> ExtendedAttributes : reads and sets with
    AttributeTransfer ..> PartWriter : stores large values with
    PartWriter o-- IDataSource : stores in
    PartWriter ..> PartPath : encrypts parts with
    StoredVersion ..> ExpandedBundle : over, and gives the next
    StoredVersion ..> StoredDirectory : stores
    StoredDirectory ..> PartWriter : stores with
    StoredDirectory ..> Protection : protects with
    ExpandedBundle ..> Reader : read back with
    NeededObjects ..> Reader : reads with
```

`bundle::NeededObjects` names every object a bundle needs, which is what an
export writes. `bundle::PathWalk` says where a path through a bundle's symlinks
leads, for a restore to leave out a symlink that may lead out of the folder.

### 5.13 Applications

`app`, with the part of `web` that serves files. An application is a directory
bundle served at a path of its own. `app::Shipped` builds the ones the node
ships, as it starts, into bundles in a `storage::MemorySource`, and
`app::Registry` says which has a path, and which are trusted: those the node
ships, until `/config` changes them, which the registry keeps in
`applications.json`. `app::Handler` finds the application a request's path is
in, and has `web::BundlePaths` answer with the file, or the range of it asked
for. The pages of an application that is not trusted are served in a sandbox, by
a `Content-Security-Policy`, so that they can read nothing the node answers. An
application's pages may ask more of the node than a page from elsewhere:
`app::OwnPages` says which application a request came from, by its `Referer`
([HTTP API
§2.5](../../docs/specs/HttpApi.md#25-requests-from-the-nodes-own-pages)).

```mermaid
classDiagram
    direction TB
    namespace app {
        class Shipped {
            +bundles() BundlesByName
            +source() IDataSource
        }
        class Registry {
            +applications() Applications
            +place_of(path) optional~Place~
            +config_place_of(path) optional~Place~
            +add(name, Identifier)
            +set_trusted(name, trusted) bool
            +remove(name) bool
        }
        class Handler
        class OwnPages {
            +page_of(Request) Page
            +refusal(Request) optional~string~
            +application_refusal(Request, application) optional~string~
            +trusted_refusal(Request) optional~string~
        }
        class Store {
            +values(application) Values
            +put(Place, value, if_match) bool
            +remove(Place, if_match) bool
        }
    }
    namespace web {
        class BundlePaths {
            +place_of(entries, path)$ optional~Place~
            +contents(name, deadline, Response) ContentsPtr
            +answer_file(File, path, Request, deadline, Response, ConnectionInfo)
        }
        class RefererPage
        class ConnectionInfo
    }
    namespace bundle {
        class Builder
        class Reader
        class FileReader
    }
    namespace storage {
        class MemorySource
        class Arrivals
    }
    namespace api {
        class BundleReadHandler
        class ApplicationsHandler
        class ClientHandler
        class StoreHandler
    }

    Shipped ..> Builder : builds with
    Shipped o-- MemorySource : keeps them in
    Registry ..> Shipped : names its bundles
    Handler --> Registry
    Handler *-- BundlePaths
    BundleReadHandler *-- BundlePaths
    BundlePaths *-- Reader
    BundlePaths --> Arrivals
    BundlePaths ..> FileReader : makes
    BundlePaths ..> ConnectionInfo : has it send the file
    OwnPages --> Registry
    OwnPages ..> RefererPage
    ApplicationsHandler *-- OwnPages
    ClientHandler *-- OwnPages
    StoreHandler *-- OwnPages
    StoreHandler --> Store
```

### 5.14 Backups

`backup`, and the `protocol` classes its work is asked for with. `/config` posts
each request, which is itself the message, and the backup part takes it on a
`msg::AsyncChannel`. `backup::Tasks` takes the builds, exports, and restores,
and `backup::Schedule` the backup jobs. Each does its work on a thread of its
own, a `backup::Worker`, one piece at a time, and posts a report on all of it
whenever any changes: `backup.tasks_state` and `backup.jobs_state`.

- **A build** makes the next version of the bundle that the
  `backup::BuildRecord` beside the folder names, or a first one.
- **An export** writes a bundle, with every object it needs, into a content
  archive, which another node can read.
- **A restore** writes a bundle's entries beneath a folder, through a
  `backup::DirectoryWriter`, which follows no symlink beneath it. It works in
  passes: each restores all it can, and the next comes when more of what the
  store lacks has arrived.
- **A backup** is one look at a job's folder (§6.5). Everything it stores is
  encrypted, and its bundles are protected with the `identity::BackupSecret`.

```mermaid
classDiagram
    direction TB
    namespace backup {
        class Tasks
        class Schedule
        class Worker {
            +wake()
            +stop()
        }
        class Build {
            +run(IDataSource, Settings)
            +report() Json
        }
        class Export {
            +run(IDataSource, Settings)
            +report() Json
        }
        class Restore {
            +run(IDataSource, BackupSecret, Settings, now) Identifiers
            +note_arrival(Identifier, now) bool
            +due_at() optional~time_point~
            +report() Json
        }
        class BuildRecord {
            +file_beside(directory)$ optional~path~
            +load(file)$ optional~BuildRecord~
            +save(file)
        }
        class DirectoryWriter {
            +place_file(EntryPath, File) MissingParts
            +place_symlink(EntryPath, Symlink)
            +place_directory(EntryPath, Properties) MissingParts
        }
        class Backup {
            +run(IDataSource, secret, Settings, looked_at, publish) Result
        }
        class JobsFile {
            +load() Jobs
            +save(Jobs)
        }
        class ExpandedBackups {
            +load(job_id, latest) optional~ExpandedBundle~
            +save(job_id, ExpandedBundle)
            +remove(job_id)
        }
    }
    namespace protocol {
        class BuildRequest {
            <<message>>
            +parse(text)$ BuildRequest
            +build_id() string
        }
        class ExportRequest {
            <<message>>
            +parse(text)$ ExportRequest
            +export_id() string
        }
        class RestoreRequest {
            <<message>>
            +parse(text)$ RestoreRequest
            +restore_id() string
        }
        class BackupRequest {
            <<message>>
            +parse(text)$ BackupRequest
            +job_id() string
        }
        class JobRemoved {
            <<message>>
        }
        class RunRequested {
            <<message>>
        }
        class TasksState {
            <<message>>
        }
        class JobsState {
            <<message>>
        }
        class LocalPath {
            +parse(text)$ LocalPath
            +request_id(parts)$ string
        }
    }
    namespace storage {
        class AnnouncingStore
        class ArchiveWriter
    }
    namespace identity {
        class BackupSecret
    }
    namespace bundle {
        class DirectoryBuilder
        class StoredVersion
        class NeededObjects
    }

    Tasks *-- Worker
    Tasks o-- "*" Build
    Tasks o-- "*" Export
    Tasks o-- "*" Restore
    Tasks o-- AnnouncingStore : one to build into, one to read
    Tasks o-- BackupSecret
    Tasks ..> BuildRequest : takes
    Tasks ..> ExportRequest : takes
    Tasks ..> RestoreRequest : takes
    Tasks ..> TasksState : posts
    Schedule *-- Worker
    Schedule *-- JobsFile
    Schedule *-- ExpandedBackups
    Schedule o-- AnnouncingStore : backs up into
    Schedule o-- BackupSecret
    Schedule ..> Backup : one for each look
    Schedule ..> BackupRequest : takes
    Schedule ..> JobRemoved : takes
    Schedule ..> RunRequested : takes
    Schedule ..> JobsState : posts
    Build ..> DirectoryBuilder
    Build ..> StoredVersion
    Build ..> BuildRecord : reads and replaces
    Export ..> NeededObjects
    Export ..> ArchiveWriter
    Restore ..> DirectoryWriter
    Restore ..> BuildRecord : leaves, for the next build
    Backup ..> DirectoryBuilder
    Backup ..> StoredVersion
    ExpandedBackups o-- BackupSecret : protects with
    JobsFile *-- "*" BackupRequest
    BuildRequest *-- LocalPath
    ExportRequest *-- LocalPath
    RestoreRequest *-- LocalPath
    BackupRequest *-- LocalPath
```

### 5.15 The Log

`logger`. Each line is a `logger::Logger`, made by a macro, as
`lWarn << "Cannot reach " << address;`, which writes itself to every output
when it goes, at the end of the statement, formatted by the formatter. What
it writes to, how, and at what level, are set for the whole program, by
`Logger`'s static methods.

```mermaid
classDiagram
    direction TB
    namespace logger {
        class Logger {
            +add_output(ILogOutput)$
            +set_formatter(ILogFormatter)$
            +set_level(level, pattern)$
            +operator<<(value) Logger
        }
        class ILogOutput {
            <<interface>>
            +log(line)
        }
        class StreamOutput
        class StdErrOutput
        class StdOutOutput
        class FileOutput
        class SysLogOutput
        class ILogFormatter {
            <<interface>>
            +format(message, thread, Logger) string
        }
        class DefaultFormatter
    }

    Logger ..> "*" ILogOutput : writes to
    Logger ..> ILogFormatter : formats with
    ILogOutput <|.. StreamOutput
    ILogOutput <|.. SysLogOutput
    StreamOutput <|-- StdErrOutput
    StreamOutput <|-- StdOutOutput
    StreamOutput <|-- FileOutput
    ILogFormatter <|.. DefaultFormatter
```

`types` has no diagram: its classes, `Json`, `Integer`, `BlockingQueue`,
`ExpiringSet`, `Converter`, and `Check`, each stand alone.

## 6. Following the Code

### 6.1 A GET of Content

What happens when a client asks for `GET /data/sha256/{hash}`, in the node as
it runs now:

```mermaid
sequenceDiagram
    participant Client
    participant Server as web::Server
    participant Guard as api::SignatureGuard
    participant Verifier as identity::MessageVerifier
    participant Handler as api::DataHandler
    participant Store as storage::CombinedSource
    participant Signer as identity::MessageSigner
    participant Channel as msg::Channel

    Client->>Server: GET /data/sha256/{hash}
    Note over Server: a thread for the connection reads the request<br/>through MeteredReader, BufferedReader, SocketReader
    Server->>Guard: the handler registered for /data
    Guard->>Verifier: verify(request)
    Verifier-->>Guard: the signer, if it is signed
    Note over Guard: a signed request's signer is set on its ConnectionInfo
    Guard->>Handler: the request, the response, the ConnectionInfo
    Handler->>Store: get(identifier)
    Store-->>Handler: the body, if held
    Handler->>Channel: post data.requested
    Handler-->>Guard: 200 and the body, or 503 and data.not_found, or 404 while a search is held off
    Guard->>Signer: sign_answer(request, response)
    Guard-->>Server: the response
    Server-->>Client: the response, with X-Request-Path
```

A `503` tells the client when to ask again. Meanwhile `stats::Recorder`
adds the content to the seek list, and `peer::Seeker` fetches it from the
peers (`peer::Fetch`), each on taking `data.not_found`, so that the next
`GET` may find it held. Whether a search is held off, the handler asks of
`peer::Fetch::is_held_off()`, as the node binds it.

A `PUT` goes the same way to `DataHandler`, which refuses one with no
signature, and answers `503` for content the node is itself handing off. It
checks the body against its id, puts it in the store, and posts `data.stored`,
or `data.already_held` for what was there (`storage::store_received()`).

A `GET` of a path within a bundle, or of an application's file, goes to
`web::BundlePaths`, by way of `api::BundleReadHandler` or `app::Handler`. It
posts `data.requested` for the bundle, and `data.not_found` for what the store
lacks of it, and waits for that for up to `network.app_wait_seconds` before it
answers `503`. It then gives the connection a `bundle::FileReader`, from which
the server sends the file as its parts are read.

### 6.2 Dialing a Peer

What `peer::Connections` does as the candidates change, or a check is due.
Each dial runs on a thread of its own.

```mermaid
sequenceDiagram
    participant Conn as peer::Connections
    participant Plan as peer::DialPlan
    participant PC as peer::PeerConnection
    participant FC as peer::FirstContact
    participant Peer as Peer node
    participant Channel as msg::Channel

    Channel->>Conn: candidates.updated, or peers.check_due
    Conn->>Plan: to_dial(candidates, connected)
    Plan-->>Conn: the candidates to dial now
    loop each endpoint of a candidate, until one reaches it
        Conn->>PC: make, which connects with ISocket::connect()
        Conn->>FC: make(connection, node list, seek list)
        FC->>Peer: PUT this node's key, GET the peer's key
        FC->>Peer: POST /data/nodes, GET /data/seek, GET /data/nodes
        FC->>Channel: post nodes.received, and data.stored for the peer's key
        FC->>Peer: put what the peer seeks (SeekFulfiller)
        FC->>Peer: ask for what this node seeks
        FC->>Channel: post data.stored for each the peer sent
        FC-->>Conn: Contact: the PeerSession, and the peer's seek list
        alt a node other than this one proved its id
            Conn->>Channel: post connection.opened, and peers.connected if it is taken in
        else a signature failed, as when a clock is wrong
            Note over Conn: logged, and not posted as a failure
        else it did not reach the node expected
            Conn->>Channel: post connection.failed
        end
    end
    opt no endpoint reached it
        Conn->>Plan: rest_failed(node_id)
    end
```

While the candidates name no node, as when the database is new,
`Connections` dials the seeds in their place, each endpoint on a thread of
its own, expecting the node id the seed names, if it names one, and rests
each endpoint for `peers.retry_delay_seconds` whatever came of it.

[Handshake Protocol §3](../../docs/specs/HandshakeProtocol.md) gives the
steps of first contact; `peer/FirstContact.cpp` takes each.

### 6.3 A Request to `/config`

What `config::Guard` asks of each request on `/config`'s port, in order,
before its handler sees it
([HTTP API §2.3.3](../../docs/specs/HttpApi.md#233-requests-from-other-sites)).
It looks at nothing but the connection's addresses and the request's
headers until the credential is checked, so a request refused or challenged
has its body read by nothing.

```mermaid
flowchart TD
    request["A request on /config's port"] --> local{"From a loopback address,<br/>or the address of this machine<br/>its connection reached?"}
    local -- no --> elsewhere["403"]
    local -- yes --> host{"Host, if sent, names one of<br/>network.config_hosts, this machine's name,<br/>or the address reached?"}
    host -- no --> refused["403, logged as a warning<br/>naming the header"]
    host -- yes --> opened{"A GET outside /config/api,<br/>opened in a window of its own<br/>from a page of the same site?"}
    opened -- yes --> credential
    opened -- no --> site{"Sec-Fetch-Site, if sent, is same-origin or none;<br/>if not sent, Origin, if sent,<br/>names the host and port Host names?"}
    site -- no --> refused
    site -- yes --> api{"Beneath /config/api?"}
    api -- no --> credential
    api -- yes --> referer{"Referer names a page of /config,<br/>outside /config/api, at the host<br/>and port Host names?"}
    referer -- no --> refused
    referer -- yes --> credential{"Authorization: Basic that<br/>config::Credential captures,<br/>when none is kept, or matches?"}
    credential -- no --> challenge["401, credential-required,<br/>with WWW-Authenticate: Basic"]
    credential -- yes --> handler["The handler (§5.2)"]
```

Whatever the guard or the handler answers carries
`Guard::content_security_policy` and no header granting a cross-origin request,
and `config::Service` signs it as the node. A request carrying none of `Host`,
`Sec-Fetch-Site`, and `Origin` is from no browser, and passes those checks.

### 6.4 Connecting to a Node From `/config`

What happens when the page asks the node to connect to another, with
`POST /config/api/connections`, once the guard has let it through:

```mermaid
sequenceDiagram
    participant Page as The /config page
    participant Handler as config::ConnectHandler
    participant Outcomes as config::DialOutcomes
    participant Channel as msg::Channel
    participant Conn as peer::Connections
    participant Peer as The node at the address

    Page->>Handler: POST /config/api/connections {"address": "http://…"}
    Note over Handler: 415 unless its Content-Type is application/json,<br/>400 unless protocol::DialRequest reads it
    Handler->>Outcomes: await(ask)
    Outcomes->>Channel: post address.dial_requested, naming a new dial_id
    Channel->>Conn: address.dial_requested
    alt a node is connected at the endpoint
        Conn->>Channel: post address.dialed: already_connected
    else
        Note over Conn: on a thread of its own, outside the peer mix
        Conn->>Peer: first contact (§6.2), expecting no node in particular
        Conn->>Channel: post address.dialed: connected, already_connected, this_node, or unreached
    end
    Channel->>Outcomes: address.dialed
    Outcomes-->>Handler: what came of the dial, or nothing in time
    Handler-->>Page: 200 naming the node, 409, 502, or 504
```

A node reached joins the peers, as any node dialed does, and its address is
recorded as reaching it (`connection.opened`), so that it may be dialed as a
candidate after a restart. An address where no node was reached is not
remembered. A request waits as long as one dial may take,
`peers.connect_timeout_seconds` and two `peers.request_timeout_seconds`, and
`network.dial_report_seconds` more. As the node stops, `config::Service` lets
each request waiting go first, and each is answered `504`.

### 6.5 Backing Up a Folder

What happens to a folder that `/config` is asked to keep backed up, from its
job's turn in `backup::Schedule` to the bundle in the store. The job came as a
`POST` of `/config/api/backups`, which `config::BackupHandler` posted as
`backup.job_configured`, and `Schedule` saved it in `backup_jobs.json`.

```mermaid
sequenceDiagram
    participant Worker as backup::Worker
    participant Schedule as backup::Schedule
    participant Kept as backup::ExpandedBackups
    participant Backup as backup::Backup
    participant Builder as bundle::DirectoryBuilder
    participant Version as bundle::StoredVersion
    participant Store as storage::AnnouncingStore
    participant Jobs as backup::JobsFile
    participant Channel as msg::Channel

    Worker->>Schedule: what is next?
    Note over Schedule: a job asked to run, and then the longest due
    Schedule->>Channel: post backup.jobs_state: running
    Schedule->>Kept: load(job_id, latest)
    Kept-->>Schedule: the latest bundle, expanded, if it was kept
    Schedule->>Backup: run(store, secret, settings, looked_at, publish)
    Backup->>Builder: build(folder, ignored, the entries last seen)
    loop each file that is new or has changed
        Builder->>Store: put each part it lacks, encrypted, by a PartWriter
        Note over Store: waits at the StorageGate while storage is full
        Store->>Channel: post data.stored
    end
    Builder-->>Backup: the entries, and what was left out
    alt something worth a new bundle changed
        Backup->>Version: store(version, superseded, writer, max_layers, secret)
        Version->>Store: put the bundle, a layer or whole, protected with the secret
        Store->>Channel: post data.stored
        Backup-->>Schedule: the new bundle, and it expanded
        Schedule->>Kept: save(job_id, expanded)
        Schedule->>Jobs: save(jobs), naming the new bundle
    else nothing did
        Backup-->>Schedule: the bundle the job has
    end
    Schedule->>Channel: post backup.jobs_state: waiting, or failed and why
```

A change to metadata alone, as a file's time, is not worth a new bundle. It is
held back in the `bundle::ExpandedBundle` until content next changes, or until
the backup is asked for, with a `POST` of `/config/api/backups/{job_id}/run`,
which publishes any change. Where the latest bundle was not kept expanded, it is
read back from the store, and where it cannot be, every file is read.

The next look comes after the job's own `interval_seconds`, or, when it gives
none, `backup.interval_seconds`. Each object stored reaches the rest of the node
as `data.stored`, as content from a peer does, so `peer::Pusher` offers it to
the peers. `config::BackupReports` keeps each `backup.jobs_state`, which a `GET`
of `/config/api/backups` answers with.

## 7. Patterns Used Throughout

- **What the parts share is made once, by the node, and handed in.** The
  store is a `storage::IDataSource::Ptr`, a `std::shared_ptr`; the identity
  is passed by reference, and must outlive what it is given to. The only
  state held in statics is the log's, its outputs, formatter, and levels,
  and the registry of channels.
- **A class that starts threads owns them**, and stops and joins them as it
  goes: a `msg::AsyncChannel`, a `msg::Timer`, a `web::ServerThread`, a
  `peer::PeerConnection`'s sender and reader, a `backup::Worker`, and the
  `msg::Jobs` that `peer::Connections`, `peer::Seeker`, and `eviction::Evictor`
  run. Such a class is neither copied nor moved, and declares its threads last,
  so that they stop first, before what they use goes.
- **Time is a function.** A class that needs the time takes a
  `ClockFunction`, `&Clock::now` by default, so that a test can set it.
- **A function stands in for a library above.** As §4.3 says, a class that
  must ask something of a library it does not use is given a function to
  call in its place.
- **Settings are a struct of the class's own**, as
  `eviction::Evictor::Settings`, with the defaults the Python node has, as
  `default_…` constants. `node::Node` reads each from the settings file, by
  the Python node's name where it has one, and checks it as the Python node
  does, before it makes anything. A constructor checks what it is given with
  `types::Check`, which throws `std::invalid_argument`.
- **A message is a plain struct**, with its `name` and an
  `explicit operator std::string() const` for the log, or, for what `/config`
  asks of the backup part, the request itself, as `protocol::BuildRequest`. It
  is posted with `msg::Channel::post()` and read by a `msg::Handler`, or with
  `msg::value_of<Type>()`.
- **A parser is a static method**: `parse()` for text, `from_body()` for
  what a node sends, which may be compressed, or `read()` from a reader. It
  refuses what it cannot read with `std::invalid_argument`; `try_parse()`
  gives an empty `std::optional` instead. Each parser of what comes from
  outside has a fuzzer. What a type parses, it writes with `to_string()`.

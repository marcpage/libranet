# Libranet C++ Implementation Plan — Phase 4

Version 0.2 • December 2026

---

## 1. Purpose

This document plans the rest of `/config` that does not need people or
Karma: registering and trusting applications, building a folder into a
bundle, exporting one, and backing up and restoring folders. With it, an
operator puts their own applications, sites, and files into the network from
a C++ node.

It is shown in two ways. A folder backed up from the C++ node's `/config` is
restored on a Python node, from the bundle's address and the backup secret.
And a folder built into a bundle, then registered under a name, opens at
that name on the C++ node.

What it takes:

- Registering, trusting, and removing applications,
  `/config/api/applications`
  ([HTTP API §13.5](../../../docs/specs/HttpApi.md#135-trusted-applications)).
- Builds: making a bundle from a folder, and its next version once the
  folder has changed.
- Exports: writing a bundle, with all it needs, to a content archive, a zip
  that another node reads when its `storage.archives` names it.
- Backups and restores
  ([Backup Specification](../../../docs/specs/BackupSpecification.md)).
- Writing bundles, with what those need: extended attributes, extensions for
  updates, password protection, and per-entry encryption
  ([Bundle Specification §2.4](../../../docs/specs/BundleSpecification.md#24-extended-attributes),
  [§4](../../../docs/specs/BundleSpecification.md#4-directory-extensions),
  [§6](../../../docs/specs/BundleSpecification.md#6-password-protection), and
  [§7](../../../docs/specs/BundleSpecification.md#7-per-entry-cas-encryption)).

An application whose bundle is password-protected is still not served. It is
`500`, as on the Python node, which does not ask for a password either.

The sections of `/config` for people, trust, and Karma come with those, in
[Phase 5](Phase%205.md) and [Phase 7](Phase%207.md) through
[Phase 9](Phase%209.md).

The Python node built the same in
[Phase 1](../../../python/docs/plans/Phase%201.md) Steps 17–20, 34–35, and 38, in
[Phase 2](../../../python/docs/plans/Phase%202.md) Steps 31, 47–49, 51–52, 59–60, and 63, and in
[Phase 3](../../../python/docs/plans/Phase%203.md) Step 74. Its issues are in the GitHub **C++
Phase 4 - Applications, builds, and backups** milestone.

## 2. Architecture at a Glance

Phase 4 adds a library, `backup`, under `cpp/src/`, with two parts that each
run threads of their own:

| Part | Class | Job |
| --- | --- | --- |
| Backups | `backup::Schedule` | Looks at each backup job's folder when it is due, or asked for, and backs it up |
| Tasks | `backup::Tasks` | Does what the operator asks for: restores first, then builds and exports in the order they were asked for |

The Python node does all of this in one process, one piece of work at a time,
so a restore waits for a backup under way. Here a backup holds up nothing but
the next backup. Each part takes its requests on a channel, and does the work
on another thread, so that a request is listed as `waiting` as soon as it is
made. What each writes is its own: only `backup::Schedule` writes the jobs,
and only `backup::Tasks` writes a build's record. A folder restored into while
it is being backed up may be backed up half restored, until the next look at
it.

`node::Node` makes both after `stats::Recorder`, so that no `data.stored` they
post is missed, and so stops them first. Each stops between two parts of a
file rather than finish what it is doing, which for a first backup could take
hours. The next look at a job carries on from what was stored. The Python node
finishes the backup under way first.

### 2.1 The Same Bundles as the Python Node

A folder built by either node, on the same machine, has the same content id,
and either node builds the next version of what the other built. So the C++
node follows the Python node in every choice that changes a bundle's bytes:

- where files are cut into parts: every `storage.max_object_bytes`, or 16
  bytes short of it for a part that is encrypted;
- which times and permissions are recorded, and how: a modification time cut
  to the microsecond, and a creation time rounded to it, on macOS only, as
  the Python node records none on Linux;
- which extended attributes are recorded, and that a value over 1 KiB is
  stored as parts;
- which entry ends a chunk, when a directory's bundle is too large for one
  object;
- when a new version is a layer over the last, and what the layer lists.

The tests hold it to that with folders the Python node built and backed up,
kept as known-answer bytes, as [Phase 3](Phase%203.md) keeps bundles.

Encrypted content is the exception
([Bundle Specification §6.3](../../../docs/specs/BundleSpecification.md#63-determinism-and-deduplication)).
It is compressed before it is encrypted, so its address is the same only
where the two nodes' zlib compress alike. Where they do not, each node still
opens what the other wrote, but stores its own copy.

The files that name bundles have the Python node's names, places, and fields:
`{name}.bundle` beside a folder built, and in the data directory
`applications.json`, `backup_jobs.json`, `backup_jobs/`, and `backup_secret`.

### 2.2 Storing What the Node Makes

A backup or a build stores straight into `cas/`, since the node hashed the
content itself, and posts `data.stored` for each object, naming this node, so
that eviction, stats, and pushing treat it as any other content. It stores
only what is not held.

Before each object, it waits while storage is full
([High-Level Design §4.5](../../../docs/specs/HighLevelDesign.md#45-storage-priority-and-eviction)),
as `eviction::Evictor` says in a new message, `storage.full`. Storage that
stays full for `backup.storage_stall_seconds` fails the backup or build.

### 2.3 Content Archives

An archive is a zip of objects, each named `{algorithm}/{hash}`. It is read
and written with miniz, a new Conan dependency, under the MIT license, which
brings no other. zlib stays, for compressing content. An archive's objects are
read after `cas/` and `incoming/`, and before what the node ships. Eviction
never sees them.

miniz writes a zip strictly from start to end, so [Phase 10](Phase%2010.md)
can send `/data/zip` with it as the zip is made. Its writer records no Unix
mode, though, which that zip needs for symlinks and executable files.

### 2.4 Settings and Messages

The settings gain `storage.archives` (none), `backup.interval_seconds`
(3600), `backup.max_update_layers` (32), `backup.restore_stall_seconds`
(86400), `backup.restore_resume_seconds` (10), `backup.storage_stall_seconds`
(3600), and `backup.excluded_xattrs`. Each has the Python node's name and
default.

The messages gain `storage.full`, and, as the Python node names them,
`backup.job_configured`, `backup.job_removed`, `backup.run_requested`,
`backup.restore_requested`, `backup.build_requested`, and
`backup.export_requested`. The Python node's one report, `backup.state`, is
two here, since each part reports what it alone knows: `backup.jobs_state` and
`backup.tasks_state`. A password is in no message's text, no log, and no
report.

## 3. How to Read the Steps Below

Each step ends in something that can be shown working, which its *Shown
by* says. The work items under it are built in order, though those that do
not depend on each other can be built side by side.

Each work item is one GitHub issue in the **C++ Phase 4 - Applications,
builds, and backups** milestone, and one change, of one of these kinds, which
its first words name:

- **Class implementation:** a new class, and its tests.
- **Class modification:** a class that is there now does more, with what the
  rest of the code needs to follow it.
- **Using classes:** code that makes or calls classes that are there now, or
  adds calls to them, such as `node::Node` making a part.
- **Refactoring:** code that does what it did, in another way.

A parser of text from outside the node gets a fuzzer too. Each item names
what it depends on, by work item, and the Python code or step it follows.

An item that serves an endpoint takes it off `config::NotOffered`, and adds
it to what `GET /config/api` lists.

---

## Step 1 — Registering and Trusting Applications

*Shown by:* given the id of an application's bundle on the network, the C++
node's `/config` page registers it as `wiki`, and it opens at `/wiki/`, and
at `/WIKI/`. `curl -I http://127.0.0.1:8080/wiki/` shows
`Content-Security-Policy: sandbox …` until its Trusted box on that page is
checked, and not after. Registered from another bundle, it is untrusted
again. Restarted, the node still serves it. Removed, `/wiki/` is the root
application's `404`.

### 1.1 `app::Registry` is kept in a file ✅

**Class modification.** It holds only the names the node starts with. It is
also kept in `applications.json` in the data directory
(`{"applications": {"wiki": "sha256/…"}, "trusted": ["/"]}`), and an
application is registered, trusted or not, and removed while the node runs
([HTTP API §13.5](../../../docs/specs/HttpApi.md#135-trusted-applications)). Until the file is
first written, the names are those the node ships. A name registered again
from another bundle is untrusted, and from the same bundle is as it was.
`config` can be pointed at another bundle, but neither trusted nor untrusted.
The file is replaced whole (`io::SafeWriteFile`), and read again once it has
changed on disk. One that cannot be read is an error, and is never saved
over. What reads the registry gets a copy, since it now changes while requests
are served, and answers `500` when it cannot be read, naming the file only on
`/config`'s port. The paths beneath a reserved name are answered without it.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 1
Step 35, Phase 3 Step 74; `webserver/app_registry.py`.

### 1.2 `app::Handler` serves an untrusted application in a sandbox ✅

**Class modification.** Every answer at an untrusted application's path,
whatever its status, carries the `Content-Security-Policy` that
[§13.5](../../../docs/specs/HttpApi.md#135-trusted-applications) gives, and
`X-Content-Type-Options: nosniff`. `config` is never sandboxed.

**Issue:** not yet created. **Depends on:** 1.1 ✅. **Python:** Phase 3 Step 74;
`webserver/app_handler.py`.

### 1.3 `config::ApplicationsHandler` ✅

**Class implementation.** `GET /config/api/applications` is what the registry
holds. `POST` of `{"name", "bundle"}` registers an application, and answers
with it as registered. `PATCH` of `/config/api/applications/{name}` with
`{"trusted": true}` or `false`, and `DELETE` of it, are `204`, or `404` for a
name not registered. The name is percent-decoded, so that the root application
is `%2F`. A name or bundle that cannot be used is `400`, saying why.
`config::Service` serves it, and takes a registry it may change.

**Issue:** not yet created. **Depends on:** 1.1 ✅. **Python:** Phase 1 Step 35,
Phase 3 Step 74; `webserver/config_handlers.py`.

## Step 2 — Building a Folder

*Shown by:* with a folder holding a page, an image, an empty folder, and a
symlink,

```sh
curl -u admin:secret -e http://127.0.0.1:8180/config/ \
    -H 'Content-Type: application/json' \
    -d '{"directory": "/home/alice/site"}' \
    http://127.0.0.1:8180/config/api/builds
```

is `202`, naming the build. The `/config` page then lists it as `done`, with
its bundle and how many paths it left out, and its Register button serves it
at a name. A Python node on the same machine, building the same folder, names
the same bundle. A Python node elsewhere, connected to the C++ node, reads
the page out of it.

### 2.1 `bundle::Bundle` keeps all that a bundle records ✅

**Class modification.** It keeps only what serving a file needs. It also keeps
a file's and a directory's `created`, `modified`, `writable`, `executable`,
and `xattrs`
([Bundle Specification §2.1](../../../docs/specs/BundleSpecification.md#21-fields),
[§2.4](../../../docs/specs/BundleSpecification.md#24-extended-attributes)), a file's
`versions`, and writes any bundle as JSON, not a file alone. A field holding
only its default is left out
([§3.2](../../../docs/specs/BundleSpecification.md#32-writing-a-bundle-alike)). Two entries can
be compared. Metadata that serving a file does not use is still not a reason
to refuse to serve it.

**Issue:** not yet created. **Depends on:** nothing. **Python:**
`bundle/shapes.py`, `bundle/parsing.py`, `bundle/serialization.py`.

### 2.2 `bundle::PartWriter` ✅

**Class implementation.** Cuts what an `io::IReader` gives into parts, and
stores each that is not held, zlib-compressed at level 9 unless that is no
smaller. It gives the file's parts, their sizes, its size, and its SHA-256.
`bundle::Builder` stores its parts through it.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 1
Step 17; `PartWriter` in `bundle/parts.py`, `store_object` in
`bundle/storing.py`.

### 2.3 `io::ExtendedAttributes` ✅

**Class implementation.** The extended attributes of a file or folder: their
names, the value of one, and setting one, on macOS and on Linux, whose calls
differ. A symlink is not followed. A filesystem that keeps none has none.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 2
Step 52; the `xattr` package.

### 2.4 `bundle::AttributeRecorder` ✅

**Class implementation.** Extended attributes as a bundle records them
([§2.4](../../../docs/specs/BundleSpecification.md#24-extended-attributes)): every one but
those whose names match a pattern of `backup.excluded_xattrs`, matched as a
shell does and case sensitively. A value of up to 1 KiB is base64 in the
bundle, and a larger one is stored as parts (2.2). It also sets those a bundle
records on an open file or folder, and names each the platform refused. A file
with an attribute whose name is not UTF-8 has none recorded, which is logged.

**Issue:** not yet created. **Depends on:** 2.1 ✅, 2.2 ✅, 2.3 ✅. **Python:**
Phase 2 Step 52; `bundle/xattrs.py`.

### 2.5 `io::IgnoredPaths` ✅

**Class implementation.** Paths treated as though they were not there, known
by device and inode, so that no symlink or other spelling reaches them. The
node's own directories are such paths: a backup that took them in would take in
what it stored the time before. A folder that is one, or lies within one, is
refused.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 1
Step 19; `IgnoredPaths` in `bundle/building.py`.

### 2.6 `io::DirectoryWalk` ✅

**Class implementation.** Every path beneath a folder, with its kind, its
size, its times, its owner's permissions, and a symlink's target. It follows
no symlink, uses no recursion, and passes over what 2.5 ignores. A path that
cannot be opened or listed is given with why, and the walk goes on. Failing to
list the folder itself ends it. A file is opened without following a symlink,
and without waiting on a FIFO, in case one has replaced it since it was
listed.

**Issue:** not yet created. **Depends on:** 2.5 ✅. **Python:** Phase 1 Step 17;
`build_directory` in `bundle/building.py`.

### 2.7 `bundle::DirectoryBuilder` ✅

**Class implementation.** A folder as a directory bundle's entries
([§3](../../../docs/specs/BundleSpecification.md#3-raw-directory-bundle)): each file and
symlink by its path, and a metadata-only entry for a folder with neither
beneath it, or with extended attributes. It names each path left out, and why:
one the walk could not read, a socket, FIFO, or device, a name that is not
UTF-8, and a symlink with an absolute target. Given the entries of the bundle
being superseded, it keeps a file whose size, modification time, and
permissions are as recorded without reading it, and one whose bytes are as
recorded without storing it. Either way, the creation time recorded is kept.

**Issue:** not yet created. **Depends on:** 2.4 ✅, 2.6 ✅. **Python:** Phase 1
Step 17, Phase 2 Step 47; `bundle/building.py`.

### 2.8 `bundle::StoredDirectory` ✅

**Class implementation.** A directory bundle stored, whole if it fits in one
object, and otherwise with its entries split into chunks, each a directory
bundle of its own, listed as extensions ahead of any it had. A chunk ends
after an entry whose path hashes low enough for its size, or rather than pass
the limit, so that a changed folder changes few chunks. A directory needing
more than the 1024 extensions a reader follows is refused.
`bundle::Builder` stores its bundle through it.

**Issue:** not yet created. **Depends on:** 2.1 ✅. **Python:** Phase 1 Step 17;
`bundle/storing.py`, `bundle/splitting.py`.

### 2.9 `eviction::Evictor` says whether storage is full ✅

**Class modification.** It posts `storage.full`, whether one more object as
large as one may be would pass a limit, as it starts and whenever that
changes, checking free space at each `storage.check_interval_seconds` as it
does now.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 2
Step 63; `eviction/module.py`.

### 2.10 `storage::Room` ✅

**Class implementation.** Hears `storage.full` on a channel of its own, and
has each caller wait while storage is full, or until it is first said whether
it is. It gives up after `backup.storage_stall_seconds`, and lets each caller
go at once as the node stops. `node::Node` makes it before
`eviction::Evictor`, so that the first is not missed.

**Issue:** not yet created. **Depends on:** 2.9 ✅. **Python:** Phase 2 Step 63;
`_make_room` in `backup/module.py`.

### 2.11 `storage::AnnouncingStore` ✅

**Class implementation.** An `IDataSource` over another, for what the node
makes itself. It waits for room (2.10) before each object it is put, and posts
`data.stored` after, naming this node. Once told to stop, it refuses the next
object asked about or put, so that a build or a backup ends there.

**Issue:** not yet created. **Depends on:** 2.10 ✅. **Python:** Phase 1 Step 19,
Phase 2 Step 63; `AnnouncingStore` in `backup/runs.py`.

### 2.12 `protocol::LocalPath` ✅

**Class implementation.** A path on this machine as a request to `/config`
names it: absolute, free of `..`, with no null character, and normalized, so
that one folder has one spelling. It comes with the id a request is known by,
the first 16 hex digits of a SHA-256 of what makes the request unique, as the
Python node derives it.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 1
Step 18; `identifier` and `check_path` in `protocol/backup_requests.py`.

### 2.13 `protocol::BuildRequest` ✅

**Class implementation.** `{"directory", "password"}`, read from JSON, with
its `build_id`. The password may be left out, and is refused if empty. The
root is refused, since nothing is beside it to record the build in. Posted as
`backup.build_requested`, its text says only whether there is a password. It
comes with a fuzzer.

**Issue:** not yet created. **Depends on:** 2.12 ✅. **Python:** Phase 1 Step 38;
`BuildRequest` in `protocol/backup_requests.py`.

### 2.14 `backup::Build` ✅

**Class implementation.** One build: the folder built (2.7), stored (2.8), and
reported as `GET /config/api/builds` serves it: `build_id`, `directory`,
`protected`, `status` (`waiting`, `running`, `done`, or `failed`), `error`,
`requested_at`, `finished_at`, `bundle`, `previous`, and `skipped`. Each path
left out is logged. Until 3.8, a build with a password fails, saying that it
is not offered yet.

**Issue:** not yet created. **Depends on:** 2.7 ✅, 2.8 ✅, 2.11 ✅, 2.13 ✅.
**Python:** Phase 1 Step 38; `backup/builds.py`, `backup/tasks.py`.

### 2.15 `backup::Worker` ✅

**Class implementation.** A thread that does the next piece of work its owner
gives it, waits until the time its owner says the next is due, or until it is
woken, and stops. Work that throws is logged, and the thread goes on.

**Issue:** not yet created. **Depends on:** nothing. **Python:** `ModuleBase`
in `messaging/module.py`.

### 2.16 `backup::Tasks` ✅

**Class implementation.** Takes `backup.build_requested` on a channel, and
does each build (2.14) in the order asked for, on a worker (2.15). Asking for
one again starts it over. It posts `backup.tasks_state`, every task it knows
of, as it starts and whenever one changes. Tasks are kept in memory only.

**Issue:** not yet created. **Depends on:** 2.14 ✅, 2.15 ✅. **Python:** Phase 1
Step 38; `backup/module.py`.

### 2.17 `config::BackupReports` ✅

**Class implementation.** Hears `backup.tasks_state` and `backup.jobs_state`
on a channel of its own, and keeps the last of each for the endpoints. Before
the first, there is none. A report may be an error in place of what it lists
(5.6).

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 1
Step 18; `webserver/backup_state.py`.

### 2.18 `config::BackupHandler` ✅

**Class implementation.** One kind of work at its path. `GET` is every one
reported (2.17), or `503` with `Retry-After` before the first report. `POST`
reads a request, posts it, and is `202` at once with its id. A request that
cannot be used is `400`, saying why. While the report is an error, either is
`500`, giving it. It looks at nothing on disk: whether a folder is there is for
the task to report. `config::Service` serves it for builds.

**Issue:** not yet created. **Depends on:** 2.13 ✅, 2.17 ✅. **Python:** Phase 1
Step 18; `webserver/config_handlers.py`.

### 2.19 `node::Node` builds folders ✅

**Using classes.** It makes `storage::Room` before `eviction::Evictor`, and
`backup::Tasks` after `stats::Recorder`, storing in `cas/` and ignoring the
node's own directories. As it stops, it stops `storage::Room` ahead of
`backup::Tasks`. Otherwise a build waiting for room would hold up the stop
until `backup.storage_stall_seconds` had passed. It reads
`backup.excluded_xattrs` and `backup.storage_stall_seconds`.

**Issue:** not yet created. **Depends on:** 2.16 ✅, 2.18 ✅. **Python:** Phase 1
Step 38.

## Step 3 — Building It Again, and With a Password

*Shown by:* the folder of Step 2 is built, and `site.bundle` appears beside
it. Built again unchanged, it keeps its bundle, and stores nothing. With one
file changed, one added, and one deleted, it is a new bundle of three entries,
which names the one before in its `versions`, and `/wiki/`, registered from
it, serves all three changes. A Python node on the same machine then builds
the folder's next version from the C++ node's `site.bundle`, and the C++ node
the one after that. Built with a password, nothing stored holds any file's
bytes, and a Python node exports it with that password.

### 3.1 `types::Json` writes indented text ✅

**Class modification.** It writes compact text. It also writes text indented
by two spaces a level and ending in a newline, for the files an operator may
read. `applications.json` (1.1) is written so.

**Issue:** not yet created. **Depends on:** 1.1 ✅. **Python:** `pretty_json` in
`json_format.py`.

### 3.2 `bundle::Reader` gives a bundle as it is stored ✅

**Class modification.** It gives a directory only with its extensions
overlaid. It also gives one as it is stored, with the `versions` and
`extensions` it lists, opened with a password when it is protected.

**Issue:** not yet created. **Depends on:** nothing. **Python:**
`bundle/loading.py`.

### 3.3 `bundle::Superseded` ✅

**Class implementation.** The bundle a new version is built from, kept
expanded: its id, every entry it holds, how many layers lie between it and the
last bundle stored whole, how many extensions a reader follows from it, and
the layers beneath it. It says which entries of a new version differ from its
own, with a `null` for each path gone
([§4.2](../../../docs/specs/BundleSpecification.md#42-overlay-semantics)), and whether they
differ in more than metadata. It is read from the JSON a record keeps and
written as it, or worked out from a stored bundle (3.2) that no record names.

**Issue:** not yet created. **Depends on:** 2.1 ✅, 3.2 ✅. **Python:** Phase 2
Steps 31 and 48; `Superseded` and `Layering` in `bundle/layering.py`.

### 3.4 `bundle::StoredVersion` ✅

**Class implementation.** A new version stored as a layer: only the entries
that differ, extending the bundle superseded and every layer beneath it,
newest first. It is stored whole instead when `backup.max_update_layers` lie
above the last whole one, when a reader would follow more than 1024
extensions, or when where the last one sits is not known.

**Issue:** not yet created. **Depends on:** 2.8 ✅, 3.3 ✅. **Python:** Phase 2
Step 31; `StoredVersion` in `bundle/layering.py`.

### 3.5 `bundle::Protection` protects ✅

**Class modification.** It only opens a protected bundle. It also protects
one with a password, as `PW-SHA256-AES256-CBC` with the all-zero IV
([§6.1](../../../docs/specs/BundleSpecification.md#61-encoding-write-path)), compressed at zlib's
level 9, as the Python node does. `bundle::StoredDirectory` and
`bundle::StoredVersion` store a bundle, and each of its chunks, protected.

**Issue:** not yet created. **Depends on:** 3.4 ✅. **Python:** Phase 1 Step 17;
`bundle/protection.py`.

### 3.6 `bundle::PartWriter` encrypts ✅

**Class modification.** It stores parts as they are. It may instead encrypt
each under its own SHA-256
([§7](../../../docs/specs/BundleSpecification.md#7-per-entry-cas-encryption)), compressed first
when that is smaller, and names it with its key, as a `bundle::PartPath`. It
also says whether an earlier bundle's parts are stored as it stores them, so
that `bundle::DirectoryBuilder` reads a file again when they are not.

**Issue:** not yet created. **Depends on:** 2.7 ✅. **Python:** Phase 2 Steps 59
and 60; `PartWriter` in `bundle/parts.py`.

### 3.7 `backup::BuildRecord` ✅

**Class implementation.** `{name}.bundle`, beside the folder built: the bundle
it was built as, kept expanded (3.3), and whether it is protected. It is
replaced whole. A file of that name that is not a record is an error, and is
never replaced. A record an earlier Python node wrote, without the entries, is
read too. It comes with a fuzzer, since a folder copied from elsewhere may
bring one.

**Issue:** not yet created. **Depends on:** 3.1 ✅, 3.3 ✅. **Python:** Phase 1
Step 38, Phase 2 Step 48; `BuildRecord` in `backup/builds.py`.

### 3.8 `backup::Build` makes the next version ✅

**Class modification.** It builds from the record (3.7) when there is one, and
writes it. Nothing changed keeps the bundle. A new version is a layer (3.4)
over the last only if both are plain, or the password given opens the last.
With a password, the bundle is protected (3.5), and its parts are encrypted
(3.6). `node::Node` reads `backup.max_update_layers`.

**Issue:** not yet created. **Depends on:** 2.19 ✅, 3.4 ✅, 3.5 ✅, 3.6 ✅, 3.7 ✅.
**Python:** Phase 1 Step 38, Phase 2 Steps 31, 48, and 60; `backup/builds.py`.

## Step 4 — Exporting a Bundle

*Shown by:* the site built in Step 3 is exported from the `/config` page to
`/home/alice/site.zip`. A Python node and a C++ node that have never met the
first, each started with that file among its `storage.archives`, serve the
site once it is registered there, with no peers. Exporting to the same path
again is refused, unless the export may overwrite it. The C++ node also reads
an archive the Python node exported. With a damaged archive named too, it logs
an error, and serves from the others.

### 4.1 `storage::ArchiveSource` ✅

**Class implementation.** An `IDataSource` over a content archive, read with
miniz. Its members are indexed as it opens, so that a lookup scans nothing. A
member that is not named as an object is, or is encrypted, or is compressed in
a way other than a zip's usual, makes it an archive that cannot be opened. One
under a hash algorithm the node does not know is left out, and logged once.
Nothing can be put in it or removed. Many threads may read it. It comes with a
fuzzer.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 1
Step 34; `ArchiveSource` in `cas/archive.py`.

### 4.2 `storage::ArchiveWriter` ✅

**Class implementation.** Writes objects to a new content archive, each once,
as they are held and with no further compression, and all with one fixed time,
so that the same objects make the same archive. It is moved into place once
whole (`io::SafeWriteFile`).

**Issue:** not yet created. **Depends on:** 4.1 ✅. **Python:** Phase 1 Step 34;
`ArchiveSink` in `cas/archive.py`.

### 4.3 `node::Node` reads content archives ✅

**Using classes.** It opens each archive `storage.archives` names, in order,
and reads them after `cas/` and `incoming/`, and before what it ships. One
that cannot be opened is logged as an error, naming the file and why, and the
node starts without it. The Python node does not start.

**Issue:** not yet created. **Depends on:** 4.1 ✅. **Python:** Phase 1 Step 34;
`cas/layered.py`.

### 4.4 `bundle::NeededObjects` ✅

**Class implementation.** Every object a bundle needs to be served or restored
where nothing else is held: the bundle, each extension, and each part of every
file and extended attribute left once they are overlaid. It names what the
store lacks instead, when it lacks any.

**Issue:** not yet created. **Depends on:** 2.1 ✅, 3.2 ✅. **Python:**
`bundle/needed.py`.

### 4.5 `protocol::ExportRequest` ✅

**Class implementation.** `{"bundle", "archive", "on_conflict", "password"}`,
read from JSON, with its `export_id`. `on_conflict` is `refuse`, the default,
or `overwrite`. Its text, posted as `backup.export_requested`, does not show
the password. It comes with a fuzzer.

**Issue:** not yet created. **Depends on:** 2.12 ✅. **Python:** Phase 1 Step 38;
`ExportRequest` in `protocol/backup_requests.py`.

### 4.6 `backup::Export` ✅

**Class implementation.** One export: what the bundle needs (4.4), each object
checked against its id and written (4.2), and reported as
`GET /config/api/exports` serves it, with how many objects it wrote. A
protected bundle is read with the password, and written still protected.
Content the node lacks fails the export, and posts `data.not_found`, so that
asking again once it has arrived can succeed. An archive is never written
within the node's own directories.

**Issue:** not yet created. **Depends on:** 2.5 ✅, 4.2 ✅, 4.4 ✅, 4.5 ✅.
**Python:** Phase 1 Step 38; `backup/exports.py`.

### 4.7 `backup::Tasks` exports ✅

**Class modification.** It also takes `backup.export_requested`, and does
builds and exports in the order they were asked for. `config::Service` serves
`/config/api/exports` with `config::BackupHandler`.

Once stopped, `storage::AnnouncingStore` refuses to read an object too, so that
an export ends at its next one. An export only reads from the store, and would
otherwise hold up the node's stop until its archive was whole.

**Issue:** not yet created. **Depends on:** 2.19 ✅, 4.6 ✅. **Python:** Phase 1
Step 38; `backup/module.py`.

## Step 5 — Backing Up a Folder

*Shown by:* a folder added as a job on the `/config` page is backed up at
once, and the page gives its bundle. Nothing stored holds any file's name or
bytes. A Python node, connected to the C++ node and given a copy of its
`backup_secret`, restores it from the bundle's id, with every file, time,
permission, and Finder tag. A file changed is in a new bundle at the next
look. A file's times changed alone are not, until Back up now is pressed. A
build asked for while a large folder is backed up is done before the backup
is. Started with a damaged `backup_jobs.json`, the node still serves, builds,
and restores. Its page says, in place of the jobs, that the file cannot be
read, and the file is left as it was.

### 5.1 `identity::BackupSecret` ✅

**Class implementation.** The secret every backup is protected with
([Backup Specification §4.2](../../../docs/specs/BackupSpecification.md#42-backup-secret-generation)):
32 random bytes in `backup_secret` in the data directory, which only its owner
may read, made when first needed. A file of any other length is an error, and
is never replaced. Both parts may ask for it.

**Issue:** not yet created. **Depends on:** nothing. **Python:** Phase 1
Step 19; `load_or_create_backup_secret` in `identity/keys.py`.

### 5.2 `protocol::BackupRequest` ✅

**Class implementation.** `{"directory", "interval_seconds"}`, read from JSON,
with its `job_id`, which the folder alone decides, so that adding a folder
again changes its job rather than making another. The interval may be left
out, for `backup.interval_seconds`. It comes with a fuzzer.

**Issue:** not yet created. **Depends on:** 2.12 ✅. **Python:** Phase 1 Step 18;
`BackupJobRequest` in `protocol/backup_requests.py`.

### 5.3 `backup::JobsFile` ✅

**Class implementation.** `backup_jobs.json`: each job's folder and interval,
and its latest backup, with its bundle, when it was made, a digest of its
entries, how many paths it left out, and where it sits among layers. It is
replaced whole. One that cannot be read is an error, and is never saved over,
since it is the only record of which bundle holds each folder.

**Issue:** not yet created. **Depends on:** 3.1 ✅, 3.3 ✅, 5.2 ✅. **Python:**
Phase 1 Step 19; `BackupJob` in `backup/jobs.py`.

### 5.4 `backup::ExpandedBackups` ✅

**Class implementation.** Each job's latest bundle, kept expanded (3.3) in
`backup_jobs/`, a file named by the job's id, protected with the backup
secret, as it holds the names the bundle hides. One that cannot be opened, or
that keeps another bundle, is logged and not used.

**Issue:** not yet created. **Depends on:** 3.3 ✅, 3.5 ✅, 5.1 ✅. **Python:**
Phase 2 Step 48; `ExpandedBackups` in `backup/jobs.py`.

### 5.5 `backup::Backup` ✅

**Class implementation.** One look at a job's folder, walked once: built from
the job's last bundle (5.4), its parts encrypted, and stored as a layer,
protected with the backup secret
([§4.4](../../../docs/specs/BackupSpecification.md#44-encryption-procedure)). Nothing changed
keeps the bundle. A change to metadata alone is held back, and kept beside the
bundle, until content next changes or a backup is asked for
([§3.3](../../../docs/specs/BackupSpecification.md#33-update-detection-and-re-backup)).
A file recorded without its parts' sizes is kept without being read, as the
Python node's backups keep it. `bundle::DirectoryBuilder`, which reads such a
file again for a build, gets an option for that.

**Issue:** not yet created. **Depends on:** 2.11 ✅, 3.4 ✅, 3.6 ✅, 5.4 ✅.
**Python:** Phase 2 Steps 48, 49, and 59; `backup/runs.py`.

### 5.6 `backup::Schedule` ✅

**Class implementation.** Takes `backup.job_configured`, `backup.job_removed`,
and `backup.run_requested`, and looks at each job's folder (5.5) on a worker
(2.15): as it is configured, as the node starts, at each interval after, and
when asked, a job asked for going first. Backups run one at a time. A job is
saved (5.3) once its bundle is kept expanded. One removed is forgotten, but
what it stored is kept. It posts `backup.jobs_state` as it starts and whenever
a job changes: `job_id`, `directory`, `interval_seconds`, `status`, `error`,
`checked_at`, `bundle`, `backed_up_at`, and `skipped`.

Each look's outcome is logged, as the Python node logs it: the new bundle, or
that the folder is unchanged, with how many entries have a change to metadata
held back. A warning names each path left out, and why, and another says why a
look failed.

A jobs file that cannot be read stops backups alone, and the rest of the node
runs. That is logged as an error, no folder is looked at, every request is
refused, and `backup.jobs_state` says why in place of the jobs, until the node
is restarted with the file put right, or removed.

**Issue:** not yet created. **Depends on:** 2.15 ✅, 5.3 ✅, 5.5 ✅. **Python:**
Phase 1 Step 19; `backup/module.py`.

### 5.7 `config::BackupJobHandler` ✅

**Class implementation.** `DELETE /config/api/backups/{job_id}`, and `POST` of
`/config/api/backups/{job_id}/run`, each posted for 5.6 and answered `202`, or
`500`, naming the file, while the jobs cannot be read. `config::Service` serves
it, and `GET` and `POST` of `/config/api/backups` with `config::BackupHandler`.

**Issue:** not yet created. **Depends on:** 2.18 ✅, 5.2 ✅. **Python:** Phase 1
Step 18; `BackupJobEventHandler` in `webserver/config_handlers.py`.

### 5.8 `node::Node` backs folders up ✅

**Using classes.** It makes `backup::Schedule` last of all, sharing
`storage::Room` and `identity::BackupSecret` with `backup::Tasks`, and reads
`backup.interval_seconds`. It also gives it `backup.max_update_layers` and
`backup.excluded_xattrs`, which it reads for builds (2.19, 3.8), so that a
backup is the same bundle as the Python node's.

**Issue:** not yet created. **Depends on:** 2.19 ✅, 5.6 ✅, 5.7 ✅. **Python:**
Phase 1 Step 19.

## Step 6 — Restoring a Backup

*Shown by:* the backup of Step 5 is restored from the C++ node's `/config`
page into an empty folder, alike to the first. A backup the Python node made
is restored too, given its `backup_secret`. A folder that is not empty is
refused, unless the restore may overwrite what is there. With one file's part
on no node, everything else is restored, and the page shows 1 object missing.
Once a node with that part connects, the restore finishes. A restore asked for
while a large folder is backed up does not wait for the backup.

### 6.1 `bundle::PathWalk` ✅

**Refactoring.** `web::BundlePaths` follows a path through a bundle's symlinks
in helpers of its own, and says only whether it leads anywhere. They become a
class in `bundle`, which also says why a path leads nowhere, so that a restore
can tell a symlink that climbs out of the folder from one that is dangling.

**Issue:** not yet created. **Depends on:** nothing. **Python:**
`bundle/symlinks.py`.

### 6.2 `backup::DirectoryWriter` ✅

**Class implementation.** Writes files, symlinks, and folders beneath one
folder, and nowhere else, whatever the bundle holds: each path is walked a
folder at a time from the top, following no symlink. A file is written under a
temporary name, readable only by its owner, checked against its size and hash,
and renamed into place. A file or symlink in the way is replaced only if the
restore may overwrite, and a folder never is. What 2.5 ignores is never
written in. Each gets its recorded modification time, permissions, and
extended attributes (2.4).

**Issue:** not yet created. **Depends on:** 2.4 ✅, 2.5 ✅. **Python:** Phase 1
Step 20; `backup/writing.py`.

### 6.3 `protocol::RestoreRequest` ✅

**Class implementation.** `{"bundle", "directory", "on_conflict"}`, read from
JSON, with its `restore_id`. `on_conflict` is `refuse`, the default, or
`overwrite`. It is posted as `backup.restore_requested`. It comes with a
fuzzer.

**Issue:** not yet created. **Depends on:** 2.12 ✅. **Python:** Phase 1 Step 18;
`RestoreRequest` in `protocol/backup_requests.py`.

### 6.4 `backup::Restore` ✅

**Class implementation.** One restore
([Backup Specification §5](../../../docs/specs/BackupSpecification.md#5-restore)), carried on
in passes. Each pass restores every entry whose content is held, and names
what the rest lack. The bundle is read as it is, or with the backup secret. An
entry beneath a file, a symlink that leads out of the folder (6.1), and a file
that fails its checks are left out, and logged, and the restore goes on.
Running out of space fails it. Once `backup.restore_stall_seconds` pass with
nothing it lacks arriving, it gives up, naming each entry not restored. A
plain bundle restored is recorded beside the folder (3.7), so that a build
makes its next version, and a backup never is.

A folder that is not empty fails the restore before anything is written,
unless the restore may overwrite what is there. That is checked only until it
first writes there, so that what one pass restored does not have the next
refused.

**Issue:** not yet created. **Depends on:** 3.7 ✅, 5.1 ✅, 6.1 ✅, 6.2 ✅, 6.3 ✅.
**Python:** Phase 1 Step 20, Phase 2 Steps 48, 51, 52, and 59;
`backup/restores.py`.

### 6.5 `backup::Tasks` restores ⚡

**Class modification.** It also takes `backup.restore_requested`, and does a
restore's pass that is due ahead of any build or export. What a restore lacks,
it posts as `data.not_found`, again every half
`stats.seek_entry_ttl_seconds`. It hears `data.stored`, and carries a restore
on `backup.restore_resume_seconds` after some of what it lacks arrives, or at
once when all of it has. Asking again for a restore that waits, or gave up,
carries it on, and for any other starts it over. `config::Service` serves
`/config/api/restores` with `config::BackupHandler`, and `node::Node` reads
the two settings and shares `identity::BackupSecret` with it.

`backup::Restore` gets a way to be stopped, which ends a pass between two parts
of a file. The file under way is not put in place, no more entries are written,
and none of them is logged as left out.

**Issue:** not yet created. **Depends on:** 4.7 ✅, 5.8 ✅, 6.4 ✅. **Python:**
Phase 1 Step 20, Phase 2 Step 51; `backup/module.py`.

---

## 4. Left for Later

- **Password-protected applications**, asking for a username and password
  ([HTTP API §13.1](../../../docs/specs/HttpApi.md#131-password-protected-apps)), are in no
  phase. The Python node does not serve them either.
- **Importing files, changing bundles, and keeping content offline**, which
  the Python node does in the same module, come in [Phase 6](Phase%206.md),
  as more tasks of `backup::Tasks`. Keeping content offline writes archives
  with 4.2.
- **A folder in a bundle as a zip**, `/data/zip`, comes in
  [Phase 10](Phase%2010.md).
- **Filesystem notifications.** A job's folder is looked at every hour, or as
  often as the job says, as the Python node looks.
- **Documenting** `backup`, its messages, and its files is a separate change
  to `cpp/docs`.

## 5. Open Items

- **An application's name beyond ASCII.** The Python node keeps `STRASSE` and
  `straße` as one name. The C++ node ignores case in ASCII letters only, as it
  has since [Phase 3](Phase%203.md), and keeps them as two. No name the node
  ships is affected.
- **Applications the node ships, after an upgrade.** Once `applications.json`
  is written, it names every application's bundle, the shipped ones among
  them, so a newer node goes on serving the older pages until each is
  registered again. The Python node does the same.
- **The order of keys in a record.** `types::Json` writes an object's keys
  sorted, and the Python node writes a record's in another order. Every reader
  takes either, and no record is content, so no id depends on it.
- **Backups and their secret.** A backup is only as safe as `backup_secret`,
  which nothing copies off the machine. The page does not say so on either
  node.

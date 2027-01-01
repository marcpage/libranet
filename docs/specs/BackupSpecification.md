# Libranet Backup Specification

- Status: Draft
- Version: 0.2.0
- Editors: Marc (author), Claude (drafting assistance)

## 1. Overview

This document specifies the directory backup and restore feature: a
node-local capability that turns a local filesystem directory into a
[Directory Bundle](BundleSpecification.md#3-raw-directory-bundle) stored
in the node's CAS, keeps that bundle up to date as the directory
changes, and can restore a previously backed-up bundle to a (possibly
different) local directory.

This is the first concrete application built on top of the core
protocol, bundle format, and `/config` local-administration interface
defined in the companion documents. It is configured and triggered
entirely through `/config` (HTTP API §2.3) and produces ordinary
Directory Bundles with no format extensions of their own.

## 2. Relationship to Other Documents

- Backups are represented as standard Directory Bundles; this document
  does not modify or extend the [Bundle Format
  Specification](BundleSpecification.md).
- All configuration and triggering of backup/restore operations occurs through
  `/config`, per [HTTP API §2.3](HttpApi.md#23-local-configuration-interface).
  This document assumes `/config`'s loopback-source restriction and Basic
  Authentication requirements and does not repeat them.
- Backed-up content is stored and distributed exactly like any other CAS
  content (High-Level Design §4), including compressed-retrieval
  fallback, storage priority, and replication/hand-off. This document
  only specifies what makes backup content different: it is encrypted by
  default (see §4).

## 3. Backup Model

### 3.1 Directory Selection

- A backup job is configured by specifying a local filesystem directory
  path to the node through `/config`.
- A node MAY support more than one concurrently configured backup job,
  each for a different local directory.
- The node's own directories, where it keeps its CAS, its keys, and its
  records, MUST NOT be backed up. They are left out of a directory that holds
  them, by whatever path or symbolic link they are reached, and a job for one
  of them, or for a directory within one, fails. Otherwise each backup would
  take in what the one before it stored, and the backup secret with it.

### 3.2 Bundle Construction

- The node MUST construct a Directory Bundle (BundleSpecification.md §3)
  representing the configured directory's current contents at the time
  of backup.
- File contents MUST be split into CAS objects and referenced from the
  bundle as described in BundleSpecification.md §2, and each part MUST be
  encrypted as §4.4 describes. So MUST each part of an extended
  attribute's value stored as parts (BundleSpecification.md §2.4).
- What is recorded of each file, and what is left out because a bundle cannot
  record it, is as BundleSpecification.md §3.3 describes. A path left out does
  not fail the backup, but the node MUST say, through `/config`, how many
  were.
- A bundle too large for one object is split
  (BundleSpecification.md §4.5), and each chunk is protected as the bundle
  is.
- The resulting bundle MUST be password-protected as described in §4
  before being written to CAS.

### 3.3 Update Detection and Re-Backup

- The node SHOULD monitor the configured directory for changes (file
  additions, removals, modifications) using whatever mechanism is
  appropriate for the host platform (e.g. filesystem-change
  notifications, or periodic polling as a fallback).
- When a change is detected, the node MUST construct a new Directory
  Bundle reflecting the updated directory contents and MUST record the
  prior bundle as a `versions` entry (BundleSpecification.md §3.1) on the
  new bundle, consistent with the update/merge semantics already defined
  for `versions`.
- The node MAY store the new bundle as an update layer over the prior one
  (BundleSpecification.md §4): a bundle holding only the entries that
  changed, with `null` for each path removed, and naming the prior bundle
  among its `extensions` for the rest. A backup then stores in proportion
  to what changed, rather than to the whole directory. The reference node
  layers each new bundle over the prior one until 32 layers lie above the
  last bundle stored whole, by default, and then stores the next whole
  again. BundleSpecification.md §4.4 gives how a layer is written, and when
  one cannot be.
- A change to metadata only (no file's contents, no path, and no symlink
  target changed) does not require a new bundle; the node MAY defer it to
  the next bundle it constructs for a content change. Until then the
  current bundle, and a restore of it (§5), carries metadata as of the
  last content change. Metadata here is everything a bundle records under
  `metadata` (BundleSpecification.md §2.1), extended attributes included.
  When the operator asks for a backup, rather than its time having come, the
  node SHOULD construct a new bundle for a change to metadata alone too.
- Because file contents are content-addressed, and their encryption is
  deterministic (§4.4), only files that actually changed produce new CAS
  objects; unchanged files' existing CAS entries are simply referenced
  again by the new bundle, avoiding redundant storage or transfer. A file
  whose parts an earlier bundle references unencrypted is read and stored
  again, encrypted, even if it has not changed.
- The node MUST retain a mapping from the configured directory to the
  content hash of its current (latest) backup bundle, so that later
  backups can locate the prior version and so that restore (§5) can
  locate the bundle to restore. If the node cannot read the mapping, as when
  its file is damaged, it MUST NOT write over it, since nothing else says
  which bundle holds each directory. The reference node then backs nothing up,
  says why through `/config`, and goes on with the rest of its work.
- The node MAY keep the entries of its latest bundle beside that mapping, so
  as not to read the bundle back at each look. They hold the paths and keys
  the bundle hides, so the node SHOULD keep them encrypted too. The reference
  node protects them with the backup secret, as it does the bundle.
- A node whose storage is at a limit waits for room before it stores more of a
  backup (High-Level Design §4.5). The reference node fails the backup after
  an hour without room, by default. The next look starts again, and stores
  only what is not held by then.

```mermaid
flowchart TD
    job["Backup job: a local directory,<br/>configured through /config"] --> watch["Watch the directory<br/>(the reference node polls hourly)"]
    watch --> changed{"Content, a path,<br/>or a link changed?"}
    changed -->|"no, or metadata only and<br/>the operator did not ask"| watch
    changed -->|yes| parts["Split changed files into parts,<br/>encrypting each part (§4.4)"]
    parts --> build["Build a new directory bundle,<br/>naming the prior one in versions"]
    build --> layer{"Layer it over<br/>the prior one?"}
    layer -->|yes| over["Hold only the changed entries,<br/>null for each removed path,<br/>and extend the prior bundle"]
    layer -->|no| whole["Hold every entry<br/>(the reference node, once 32 layers<br/>lie above the last whole bundle)"]
    over --> protect["Password-protect the bundle<br/>with the backup secret (§4.4)"]
    whole --> protect
    protect --> store["Store it in CAS and push it<br/>like any shared content"]
    store --> map["Record: directory → current bundle hash"]
    map --> watch
```

### 3.4 Configuring Jobs

This document requires no one form of request, since `/config` is the node's
own (HTTP API §2.3). The reference node and the C++ node take the same, which
follow the conventions of
[HTTP API §2.3.7](HttpApi.md#237-building-and-exporting-bundles):

```http
POST /config/api/backups
```

```json
{"directory": "/home/alice/notes", "interval_seconds": 3600}
```

`interval_seconds` is how long after one look at the directory the next is due.
Left out, or `null`, it is the node's own default. A `directory` is an absolute
path on the node's machine, without a `..` segment. It is answered
`202 Accepted` with `{"job_id": "…"}`. The directory alone decides the id, so
configuring one again changes its job, keeping its backups, rather than making
another. A job is looked at as soon as it is configured, and as the node
starts.

`GET` of the same path is every job:

```json
{"jobs": [{"job_id": "94b5fd7931f38cf4", "directory": "/home/alice/notes",
           "interval_seconds": 3600.0, "status": "waiting", "error": null,
           "checked_at": 1791892800.25, "bundle": "sha256/…",
           "backed_up_at": 1791889200.5, "skipped": 0}]}
```

`status` is `waiting`, `running`, or `failed`, with `error` saying why the last
look failed, and a job that failed is looked at again at its next time.
`checked_at` is when the last look began, `bundle` the latest backup,
`backed_up_at` when it was made, and `skipped` how many paths the last look
left out.

```http
POST   /config/api/backups/{job_id}/run
DELETE /config/api/backups/{job_id}
```

The first looks at the job's directory ahead of any other that is due. The
second stops backing the directory up, and forgets which bundle is its latest.
What was stored stays, and is evicted as any content is. Each is
`202 Accepted`, whether or not there is such a job.

## 4. Backup Secret and Encryption

### 4.1 Purpose

Backed-up directories may contain sensitive local data. Because CAS
content is not access-controlled — any peer that learns a content hash
can retrieve the corresponding bytes (High-Level Design §4.7, Protocol
Specification §5.2) — backups MUST be encrypted before being placed in
CAS, in two layers:

- every part of every file is encrypted with per-entry CAS encryption
  ([BundleSpecification.md
  §7](BundleSpecification.md#7-per-entry-cas-encryption)), under a key
  derived from the part itself, which only the bundle records; and
- the bundle, which records every path, every file's metadata, and every
  part's address and key, is encrypted with the whole-bundle password
  protection mechanism of [BundleSpecification.md
  §6](BundleSpecification.md#6-password-protection), under the backup
  secret.

```mermaid
flowchart TB
    secret(["Backup secret<br/>CSPRNG output, never shown"])
    subgraph protected["Password-protected bundle (BundleSpecification §6)"]
        bundle["Directory bundle:<br/>every path, every file's metadata,<br/>every part's address and key"]
    end
    secret -->|"password for"| protected
    bundle -->|"address and key"| p1["Part 1<br/>AES256-CBC under<br/>SHA-256 of its plaintext"]
    bundle -->|"address and key"| p2["Part 2<br/>…"]
    bundle -->|"address and key"| pn["Part n<br/>…"]
```

### 4.2 Backup Secret Generation

- The node MUST generate a single backup secret using a cryptographically
  secure pseudo-random number generator (CSPRNG).
- This secret is generated once (e.g. on first use of the backup
  feature) and reused as the password (BundleSpecification.md §6) for
  every backup bundle produced by every configured backup job on that
  node.
- Because the same secret is reused across jobs, identical backup bundles
  — whether from the same directory over time or from different
  configured directories — encrypt to identical bytes and continue to
  deduplicate in CAS, by the determinism of BundleSpecification.md §6.3.
  A file's parts are encrypted under keys derived from their own content
  (BundleSpecification.md §7.2), not from the secret, so identical files
  deduplicate too, whichever node backs them up.
- The backup secret MUST NOT require input from the user and MUST NOT be
  displayed, transmitted, or otherwise exposed during ordinary backup
  operation. This is what allows unattended, automatic backups to
  proceed without a human present.

### 4.3 Backup Secret Storage

- Storage of the backup secret is implementation-defined, in the same
  manner as the `/config` credential (HTTP API §2.3.2). It is a purely
  local artifact with no bearing on other nodes, the wire protocol, or
  CAS content, so this specification does not mandate a storage location
  or format.
- If the backup secret is lost (e.g. local keystore cleared), previously
  created backup bundles on this or any other node become permanently
  undecryptable to the node that lost the secret. There is no recovery
  mechanism defined by this specification; a node's operator MAY choose
  to export or otherwise safeguard the secret through implementation-
  specific means, at their own discretion.
- Whatever holds the secret MUST be readable only by the node, as far as the
  platform allows, and a node MUST NOT replace a secret it finds but cannot
  use, since every backup made with it would be lost.
- A node given another node's secret, before it makes one of its own, can
  restore that node's backups. The reference node's secret is 32 random
  bytes, used as the password exactly as they are, in a file named
  `backup_secret`, and the C++ node reads and writes the same.

### 4.4 Encryption Procedure

- Each backup bundle MUST be encrypted following
  BundleSpecification.md §6.1, using the backup secret (§4.2) as the
  password.
- The default all-zero IV (BundleSpecification.md §6.3) SHOULD be used,
  consistent with preserving deduplication across backups.
- Each part of a file, and of an extended attribute's value stored as
  parts, MUST be encrypted following BundleSpecification.md §7, with
  `AES256-CBC` under the convergent key of §7.2. The default all-zero IV
  SHOULD be used, for the same reason, and the part SHOULD be compressed
  first when that makes it smaller (§7.3).

## 5. Restore

- A restore operation is configured through `/config` by specifying:
  - the content hash of a backup bundle (typically the current backup
    of some previously configured directory, per the mapping maintained
    in §3.3, though any known backup bundle hash MAY be specified), and
  - a target local directory path, which MAY differ from the original
    source directory.
- The node MUST decrypt the specified bundle using the backup secret
  (§4.2), following BundleSpecification.md §6.5, and each encrypted part
  with the key its path carries (BundleSpecification.md §7.3). A part
  whose path is unencrypted, as an earlier backup may have written, is
  read as it is. A node MAY restore a directory bundle that is not protected
  too, such as an application's, to be edited.
- The node MUST reconstruct the directory hierarchy and file contents
  described by the decrypted Directory Bundle at the specified target
  path, resolving any `extensions` (BundleSpecification.md §4) as part
  of reconstruction.
- A restore reproduces metadata as the bundle records it, which may be as
  of the directory's last content change rather than its most recent
  backup run (§3.3).
- Content the bundle names that the node does not hold, as when it has
  handed the content off, is asked for, as any missing content is (HTTP API
  §5.2). Content deleted everywhere never arrives, so a node MAY give up a
  restore once it has waited a while with none of what it lacks arriving.
  The reference node restores everything else it can while it waits, gives
  up after a day with nothing arriving, by default, naming each entry it
  did not restore, and carries a restore that gave up on where it left off
  when asked for it again.
- If the target directory is non-empty, the exact conflict-resolution
  behavior (overwrite, merge, fail) is implementation-defined and SHOULD
  be surfaced as a choice through `/config`. The reference node, asked to
  overwrite, replaces files and symbolic links in the way of an entry, but
  never a directory in the way of a file or a link, and leaves everything else
  there as it was.
- An entry that cannot be restored, such as a file whose contents do not match
  their hash, or one with something in its way that may not be replaced, is
  left out, and the rest is still restored. The node SHOULD say how many
  were left out, and name each and why where its operator can find it. Running
  out of space, which would stop every entry, fails the restore.

```mermaid
flowchart TD
    req["Restore through /config:<br/>a bundle hash and a target directory"] --> empty{"Target directory empty?"}
    empty -->|no| conflict["Implementation-defined:<br/>the reference node refuses by default,<br/>or overwrites if asked"]
    empty -->|yes| dec
    conflict -->|refuse| refused["Restore nothing"]
    conflict -->|overwrite| dec["Decrypt the bundle with the backup secret"]
    dec --> resolve["Resolve its extensions into one listing"]
    resolve --> entry["For each entry"]
    entry --> held{"Its parts held?"}
    held -->|yes| write["Decrypt each part with the key<br/>its path carries, and write it"]
    held -->|no| ask["Ask for what is lacked (HTTP API §5.2)"]
    ask --> arrives{"Arrives?"}
    arrives -->|yes| write
    arrives -->|"nothing arrives for a while<br/>(reference node: a day)"| skip["Give up, naming each<br/>entry not restored"]
```

### 5.1 Writing Only Within the Target

A bundle can come from anyone, and a path in one cannot climb out of the
directory by its spelling (BundleSpecification.md §3.1), but a symbolic link
can lead out of it. Whatever a bundle holds, a node MUST NOT write anything
outside the target directory:

- The target itself may be reached through a symbolic link, but the node MUST
  NOT follow one beneath it, whether the restore made the link or it was
  there already.
- A symbolic link of the bundle that may lead outside the target is left out.
  It is followed as POSIX follows one, through the bundle's other links
  (BundleSpecification.md §3.1), and a step the bundle holds nothing at is
  taken for a directory, since the target may have one there. A link that
  cannot be followed to its end, as in a loop, is left out too.
- An entry beneath the path of a file or a symbolic link of the same bundle is
  left out.
- Nothing is written in the node's own directories (§3.1).

### 5.2 Putting Entries in Place

- A file is put in place only once it is whole and matches its whole-file hash
  (BundleSpecification.md §2.3), so that a restore that stops partway leaves
  no part of a file under its name. Until then it is kept under a temporary
  name, readable only by its owner.
- A bundle records only what a file's owner may do (BundleSpecification.md
  §3.3), so a node decides who else may read what it restores. The reference
  node lets no one but the owner read a file it restores.
- Each entry is given the modification time, the permissions, and the extended
  attributes recorded, but not its creation time. An attribute that cannot be
  set is left unset (BundleSpecification.md §2.4). A directory is given its own
  only after everything beneath it is in place, since writing there changes
  its time, and its permissions may forbid it.

### 5.3 Asking for a Restore

The reference node and the C++ node take a restore at:

```http
POST /config/api/restores
```

```json
{"bundle": "sha256/…", "directory": "/home/alice/restored",
 "on_conflict": "refuse"}
```

`on_conflict` is `refuse`, which it is when left out, or `overwrite`. It is
answered `202 Accepted` with `{"restore_id": "…"}`, which the bundle and the
directory decide. Asked for again, a restore that is waiting for content, or
that gave up, carries on where it left off, and any other starts over. `GET` of
the same path is every restore since the node started:

```json
{"restores": [{"restore_id": "…", "bundle": "sha256/…",
               "directory": "/home/alice/restored", "on_conflict": "refuse",
               "status": "waiting", "error": null,
               "requested_at": 1791892800.25, "finished_at": null,
               "restored": 1204, "skipped": 0, "missing": 3}]}
```

`status` is `waiting`, `running`, `done`, or `failed`, and a restore that gave
up is `failed`. `restored` and `skipped` count entries restored and left out so
far, and `missing` the objects it is waiting for. The rest is as
[HTTP API §2.3.7](HttpApi.md#237-building-and-exporting-bundles) gives it.

## 6. Security Considerations

- Because `/config` is served only to loopback-source requests and is
  Basic Authentication protected
  (HTTP API §2.3), only a process with local access to the node and
  knowledge of the captured `/config` credential can configure or
  trigger a backup or restore job. This is the control point that
  prevents a remote peer, or an unprivileged local script without the
  credential, from directing the node to back up an arbitrary directory.
- Because backups are encrypted (§4) before being written to CAS, their
  contents remain confidential even though the resulting CAS objects are,
  like all CAS content, freely replicable and fetchable by any peer that
  learns their hash. The bundle hides every path, every file's metadata,
  and which parts make up the backup, and a part cannot be read without
  the key that only the bundle records. Confidentiality rests entirely on
  the secrecy of the backup secret (§4.2/§4.3), not on any access
  restriction at the CAS layer.
- Convergent encryption (BundleSpecification.md §7.2) has one limit:
  anyone who already holds a file can derive its parts' keys and
  addresses, and so confirm that the network holds them. They learn
  nothing they did not already have, but they may learn that some node
  backed the file up.
- Parts written unencrypted, by a node that did not yet encrypt them,
  stay readable wherever they are held. A later backup re-encrypts the
  files they belong to (§3.3), but cannot recall copies already made.
- A bundle restored may have been made by someone else, so a restore writes
  nothing outside its target whatever the bundle holds (§5.1).
- Backup content is not intended to be private: §4's encryption keeps it
  confidential wherever it is held. A node SHOULD push the content a backup
  creates like any other shared content (High-Level Design §4.10, HTTP API
  §7.4), and it hands off like any other CAS object (High-Level Design
  §4.5). A node MAY still choose, as local policy, not to push or hand off
  content it recognizes as its own backup data.

## 7. Open Items / Not Yet Specified

The following were identified during design discussion but not yet
resolved:

- Exact change-detection mechanism per platform (filesystem notification
  APIs vs. polling), and default polling interval if polling is used. The
  reference node polls, walking the directory once an hour by default, or
  at the interval a job gives, and reads again only the files whose metadata
  changed.
- Conflict-resolution behavior for restore into a non-empty directory. The
  reference node offers two choices: to refuse a directory that is not empty,
  which it does by default, or to overwrite what is there.
- Whether a node should prune old `versions` entries after some
  retention period, or retain the full backup history indefinitely.
- Whether backup bundles should be marked or discoverable as such (e.g.
  for the local-policy replication opt-out mentioned in §6), and if so,
  how, without introducing an explicit type tag inconsistent with
  BundleSpecification.md §1's shape-based discrimination.
- Whether the `/config` requests of §3.4 and §5.3 should be required of every
  node. This document specifies behavior, not wire format, and gives those the
  reference node and the C++ node share.

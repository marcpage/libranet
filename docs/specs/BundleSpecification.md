# Bundle Format Specification

- Status: Draft
- Version: 0.2.0

## 1. Overview

A **bundle** is a JSON container used to describe a file or directory,
optionally signed and/or password-protected, and designed to work natively with
content-addressed storage (CAS). A block of any kind may also be encrypted for
one person (§8).

Bundles are **self-describing by structure**. There is no explicit `flavor` or
`type` tag anywhere in the format — a reader determines what it is looking at
purely from the shape of the data:

| Shape | Meaning |
| --- | --- |
| Top-level bytes are not valid JSON | Password-protected (encrypted) bundle (§6), or a block encrypted for a person (§8) |
| Object with a `signature` key | Signed bundle |
| Object with a `contents` array | File bundle |
| Object with a `contents` object | Directory bundle |
| Object with a `contents` string | Symlink entry |
| Object with no `contents` key | Metadata-only directory marker |

All paths, filenames, and symlink targets are **case-sensitive** and **UTF-8
encoded**. NFC (composed) normalization is **recommended but not enforced** for
these strings. Regardless, bundles should be internally consistent, and readers
perform plain byte comparison without normalizing.

A reader ignores a field it does not know, so that one added to the format
later does not keep it from reading the rest. A known field holding a value
of another type than this document gives it makes the bundle malformed. A
reader MAY pass over such a field where it has no use for it, so a writer
cannot count on every reader refusing the bundle.

```mermaid
flowchart TD
    bytes["Bytes read from CAS,<br/>without any CAS placement data (§6.4)"] --> json{"Valid JSON?"}
    json -->|no| enc["Password-protected bundle (§6),<br/>or a block encrypted for a person (§8)"]
    json -->|yes| sig{"Has a signature member?"}
    sig -->|yes| signed["Signed bundle (§5)"]
    sig -->|no| contents{"Its contents member"}
    contents -->|array| file["File bundle (§2)"]
    contents -->|object| dir["Directory bundle (§3)"]
    contents -->|string| link["Symlink entry"]
    contents -->|absent| marker["Metadata-only directory marker"]
```

---

## 2. Raw File Bundle

```json
{
  "metadata": {
    "created": "2026-08-01T12:00:00Z",
    "modified": "2026-09-01T08:30:00Z",
    "size": 4096,
    "writable": true,
    "executable": false,
    "algorithm": "sha256",
    "hash": "9f86d0..."
  },
  "contents": [
    "sha256/9f86d0...",
    "sha1/1b4f0e..."
  ],
  "sizes": [3072, 1024],
  "versions": [
    ["sha256/aaa...", "sha256/bbb..."]
  ]
}
```

### 2.1 Fields

- **`metadata`** — optional. Any known metadata about the file:
  - `created`, `modified` — when the file was created and last changed, each
    an [RFC 3339](https://www.rfc-editor.org/rfc/rfc3339.html#section-5.6)
    moment. An encoder writes it in UTC, ending in `Z`, and with six digits of
    a second's fraction, or none when the fraction is zero. One that a reader
    cannot read does not make the bundle malformed: a restore leaves that time
    unset.
  - `size` — size in bytes
  - `writable`, `executable` — booleans. **Default to `false` if omitted.**
  - `algorithm`, `hash` — the hash algorithm and hash value of the
    **fully reassembled file** (see §2.3). Each is given only with the
    other, and a bundle giving one alone is malformed.
  - `xattrs` — the file's extended attributes (see §2.4).
  - `content_type` — the media type the file is served with
    ([RFC 9110 §8.3.1](https://www.rfc-editor.org/rfc/rfc9110.html#section-8.3.1)),
    such as `audio/flac`, for a file bundle and for a file entry of a
    directory bundle (§3.1) alike: a type and a subtype, each a token, and
    any parameters, with no control character and nothing that is not
    ASCII. A value that is not one makes the bundle malformed, since a node
    sends it in a header. A file without one is served with a type found
    from its name (HTTP API §13).
- **`contents`** — required. An ordered list of CAS paths, one per part of the
  file, in the order the parts appear in the reconstructed file. Example:
  `["sha256/...", "sha256/...", ...]`.
- **`sizes`** — optional. An ordered list of non-negative integers, one for
  each part in `contents` and in the same order, each the number of bytes
  that part contributes to the reassembled file: its length after any
  decryption (§7) and decompression (§7.3, HTTP API §8), whatever is stored.
  It lets a reader find the parts holding a given byte without reading the
  parts before them (§2.3). An encoder SHOULD record it.
  - A `sizes` whose length differs from that of `contents`, or whose sum
    differs from `metadata.size`, makes the bundle malformed.
  - A part that reassembles to some other length than its size fails
    verification, as a part that does not match its address does.
- **`versions`** — optional. A list of previous versions of this file, each
  itself a list of CAS paths (i.e., the `contents` of a prior file bundle).
  - A single entry means this version is an **update** to that version.
  - Multiple entries mean this version **combines/merges** those versions
    into one.
  - This distinction is contextual/human-interpreted — it is not derived or
    enforced by any algorithm.

### 2.2 Multi-algorithm parts (CAS design intent)

The parts listed in `contents` are **not required to share a single hashing
algorithm**. A file's parts may be addressed under old algorithms (e.g.
`sha1`) alongside parts addressed under newer algorithms (e.g. `sha256`,
`blake3`, or future/post-quantum algorithms):

```json
"contents": [
  "sha1/abc123...",
  "sha256/def456...",
  "blake3/789abc..."
]
```

This is intentional: it allows the ecosystem to adopt new hashing algorithms
over time **without ever needing to re-hash, migrate, or duplicate existing
CAS data**. Old data remains valid and dedup-eligible indefinitely; new data
can immediately use better algorithms. Algorithm adoption is purely additive.

A reader that does not know an algorithm cannot check a part addressed under
it, and so cannot read that file. It can still read the rest of the
directory the file is in: a reader looks at what a CAS path names only when
it follows the path, and does not refuse a bundle for naming an algorithm it
does not know.

### 2.3 Whole-file hash

`metadata.algorithm` / `metadata.hash` are **independent of any per-part CAS
addressing algorithm**. They are computed over the **fully reassembled file**
(all parts concatenated in `contents` order), not per-part. This exists
specifically to guard against the rare case of a hash collision or corruption
affecting an individual part while the parts still resolve to *something*
addressable — the whole-file hash catches what a part-level check alone
could not.

A reader that reads the whole file checks it against this hash. A reader
that reads only part of a file, as in answering a range request
([HTTP API §19](HttpApi.md#19-range-requests)), cannot, and relies instead on
each part it reads matching its address and its size (§2.1). Either way, a
part is checked before any of its bytes are used. A file whose whole-file
hash is under an algorithm the reader does not know cannot be checked, and
the reference node serves none of it, not even a range.

```mermaid
flowchart TB
    fb["File bundle"] -->|"contents[0]"| p0["sha256/9f86d0…<br/>sizes[0]: 3072 bytes"]
    fb -->|"contents[1]"| p1["sha1/1b4f0e…<br/>sizes[1]: 1024 bytes"]
    p0 -->|"checked against its<br/>address and size"| file["Reassembled file<br/>metadata.size: 4096 bytes"]
    p1 -->|"checked against its<br/>address and size"| file
    file -->|"a whole read is checked against<br/>metadata.algorithm and metadata.hash"| ok["File"]
```

### 2.4 Extended attributes

`metadata.xattrs` records a file's extended attributes: the named values some
filesystems attach to a file beside its contents, such as macOS Finder tags or
Linux `user.*` attributes.

```json
"metadata": {
  "xattrs": {
    "user.origin": "aHR0cHM6Ly9leGFtcGxlLm9yZy8=",
    "com.apple.ResourceFork": ["sha256/4e07b1...", "sha256/8c2d9a..."]
  }
}
```

- Each key is an attribute's name, exactly as the platform reports it. A name
  that is not valid UTF-8 cannot be a key, so that attribute cannot be
  recorded.
- Each value is the attribute's bytes, in one of two shapes, told apart by
  shape as everything else in a bundle is (§1):
  - a **string** — the bytes, base64-encoded (RFC 4648 §4, with padding);
  - an **array** — the bytes stored in CAS as parts, listed in order exactly
    as a file's `contents` are (§2.1, §2.2).

  A small value is simplest inline. A large one, such as a resource fork, is
  better stored as parts, so that it deduplicates like file content and does
  not grow the bundle; one too large to fit in a bundle inline has to be.
  A value stored as parts has no whole-value hash: unlike a file (§2.3), it
  is checked only part by part, as each part is against its CAS address.
- `xattrs` is optional. A bundle without it records no extended attributes,
  which does not mean the file had none.
- Parts named in `xattrs` are part of what the bundle needs, like a file's
  parts: whatever gathers or fetches everything a bundle names includes them.
- Attribute names are platform-specific: Linux requires a namespace prefix
  (`user.`, `trusted.`, `security.`, `system.`), and macOS does not. A reader
  restoring an entry sets each attribute it can, and MAY skip one it cannot or
  chooses not to, such as a name the platform rejects or one only a privileged
  user may set, without failing the entry. A writer MAY leave out attributes
  that describe the local copy rather than the content, such as a download
  quarantine flag. The reference node neither records nor sets one whose name
  matches a pattern its configuration names
  (`backup.excluded_xattrs`).

---

## 3. Raw Directory Bundle

```json
{
  "metadata": {
    "created": "2026-01-01T00:00:00Z"
  },
  "contents": {
    "README.md": {
      "metadata": { "size": 128, "algorithm": "sha256", "hash": "..." },
      "contents": ["sha256/..."]
    },
    "docs/Specification.md": {
      "metadata": { "algorithm": "sha256", "hash": "..." },
      "contents": ["sha256/..."]
    },
    "docs/old-spec-link": {
      "contents": "Specification.md"
    },
    "docs": {
      "metadata": { "created": "2026-01-01T00:00:00Z" }
    }
  },
  "versions": ["sha256/..."],
  "extensions": ["sha256/..."]
}
```

### 3.1 Fields

- **`metadata`** — optional. Any metadata about the directory itself. A
  directory's metadata, here or in a metadata-only entry, may carry `xattrs`
  for the directory's own extended attributes, as a file's does (§2.4). A
  symlink entry carries no metadata, so a symlink's own extended attributes
  are not recorded.
- **`contents`** — required (may be `{}`). An object mapping **relative
  paths** (from the directory root) to entries. Full hierarchical paths
  (e.g. `docs/Specification.md`) may be used directly — there is **no
  requirement to explicitly enumerate intermediate directories**. A complete
  directory hierarchy can be represented without a single explicit directory
  entry.
  Paths use `/` as the separator, and **no segment may be empty, `.`, or
  `..`**. A path therefore cannot start or end with `/`, repeat a `/`, or
  reach outside the directory root. Such spellings would also give one entry
  more than one name, since readers compare paths byte for byte (§1). Nor
  may a path hold a null character, which no file system can hold in a name.
  A bundle holding such a path is malformed.
  - A **file entry** is a directory-`contents` value shaped like §2 (a
    `contents` array plus optional `metadata`).
  - A **symlink entry** is `{ "contents": "<relative POSIX-style target>" }`
    — the target is relative to the **symlink's own location**, following
    POSIX symlink convention. The target may use `.` and `..` to reach
    other entries; the restriction on paths above applies only to
    `contents` keys. A target that is empty, starts with `/`, or holds a
    null character makes the bundle malformed. As in POSIX, `..` climbs from
    wherever the path has got to, which after a link need not be where its
    spelling suggests, and a path that goes on past a file names nothing,
    even if the bundle holds entries beneath that file's path.
  - A **metadata-only entry** (no `contents` key at all) is used only when
    an author wants to attach metadata to a directory, and/or to assert that
    an otherwise-unreferenced directory exists (e.g., an empty directory).
    It carries no implication about that directory's children — children are
    established independently via their own full-path keys.
  - An entry is never a directory bundle of its own, with an object as its
    `contents`, nor a signed bundle (§5). A reader refuses a bundle holding
    either.
- **`versions`** — optional, same semantics as file bundles (§2.1), but each
  entry is a path to a previous **directory bundle**.
- **`extensions`** — optional. A priority-ordered list of paths to other
  directory bundles whose `contents` should be merged in (see §4).

### 3.2 Writing a bundle alike

A bundle's identifier is the hash of its JSON text, and JSON lets one value
be written in many ways. A reader takes any of them. But two nodes that build
a bundle of the same files share it only if they write the same bytes, so an
encoder SHOULD write a bundle, of a file or of a directory, as the reference
node does:

- with no space between its tokens;
- with the keys of every object sorted by Unicode code point, which is the
  order of their UTF-8 bytes. It is not the order of their UTF-16 code
  units, by which JavaScript sorts, once a key holds a character beyond
  U+FFFF;
- in ASCII. `"` and `\` are escaped with a `\`, and so are the five control
  characters JSON has a letter for (`\b`, `\t`, `\n`, `\f`, `\r`). Any other
  character outside U+0020 to U+007E, U+007F among them, is `\u` and four
  lower-case hex digits, or two such escapes, a surrogate pair, for one
  beyond U+FFFF. Nothing else is escaped, `/` included;
- without a field that holds only its default, such as a `false`
  `executable`, or an empty `metadata`, `versions`, or `extensions`.

The files must be cut into parts alike too. The reference node cuts a file at
every 1 MiB, the object limit (HighLevelDesign §4.3), so that each part fits
even uncompressed, or at a block short of it for a part it encrypts (§7.3).
It records each part's size, and the file's size and SHA-256. An empty file
has no parts, and its `contents` and `sizes` are empty arrays.

What differs from one copy of a file to the next, such as its times, its
permissions, and its extended attributes, gives the bundle another
identifier. A bundle meant to be built alike in many places leaves them out,
as those of the applications a node ships do (HTTP API §13.1).

### 3.3 Building from a local directory

A backup ([Backup Specification §3.2](BackupSpecification.md#32-bundle-construction))
and a build ([HTTP API §2.3.7](HttpApi.md#237-building-and-exporting-bundles))
make a bundle of a directory on the node's machine. Two nodes on one machine
give the same directory the same bundle only if they record it alike, so an
encoder SHOULD record it as the reference node does:

- **Entries.** Each file and symbolic link has an entry, by its full path. A
  directory has a metadata-only entry only if nothing beneath it is recorded,
  or if it has extended attributes to record. The directory built has none of
  its own, and its own metadata is not recorded.
- **Symbolic links** are recorded as links, and never followed.
- **Times** are to the microsecond: `modified` is cut to it, and `created` is
  rounded to it. `created` is recorded only where the platform reports it,
  which the reference node takes macOS to do and Linux not to.
- **Permissions.** `writable` and `executable` are whether the file's owner
  may write it, and run it or, for a directory, search it.
- **Extended attributes.** A value of up to 1,024 bytes is held inline, and a
  larger one is stored as parts (§2.4), cut and encrypted as a file's are. A
  file or directory with an attribute whose name is not UTF-8 has none
  recorded.

What a bundle cannot record is left out, and the rest is still recorded: a path
that cannot be read, anything but a file, a directory, or a symbolic link, such
as a socket, a name or a link's target that is not UTF-8, and a link whose
target is absolute. What lies beneath a directory left out is left out with it.
An encoder SHOULD tell whoever asked for the bundle how much was left out, and
name each path and why where they can find it, as in its log.

A new version of a bundle (§4.4) SHOULD be built from the entries of the one
it supersedes. A file whose size, modification time, and permissions are as
recorded may keep its parts without being read. Its extended attributes are
read again, since they change without its modification time doing so. A file
or a directory with an entry in the bundle superseded keeps the `created`
recorded there, or has none if none was: a restore does not bring a creation
time back, so the one on disk no longer says when the file was made.

---

## 4. Directory Extensions

Directory bundles can be split across multiple bundles via `extensions` to
keep any single bundle from growing unbounded (e.g., a new version that only
adds files can extend the previous version rather than re-listing everything).

### 4.1 Resolution algorithm

Extensions may themselves have extensions, resolved recursively. Given a
bundle with `extensions: [A, B, C]`:

```Python
resolve(bundle):
    result = {}

    for ext_path in reverse(bundle.extensions):     # C, then B, then A
        ext_bundle = load(ext_path)
        resolved_ext = resolve(ext_bundle)          # recurse: resolve ITS extensions first

        for (key, entry) in resolved_ext.contents:
            result[key] = entry                     # whole-entry replace

    for (key, entry) in bundle.contents:
        result[key] = entry                         # top-level wins last

    return result
```

Net priority order: **top-level bundle > first extension > the first
extension's own extensions > second extension > ... > last extension > the
last extension's own extensions**. Each extension's own extensions rank
below it and above the next extension, in the same order, recursively.

An extension MUST be a directory bundle, and a reader refuses a directory
that extends anything else. One reached a second time, along another path,
has nothing to add, since everything it leads to already ranks higher where
it was first reached. A reader may therefore read each extension once.

### 4.2 Overlay semantics

Overlaying is **whole-entry replacement**, keyed on an exact, case-sensitive,
byte-for-byte match of the UTF-8 relative path string. If a higher-priority
layer defines an entry for a path, that entry **entirely replaces** any
lower-priority entry for the same path — there is no field-level merging
within an entry, and no special handling is needed when the entry types
differ (e.g., a file entry in one layer vs. a directory-metadata entry in
another at the same path) since the higher-priority entry simply wins outright.

A `null` value for a directory entry means the entry should be deleted (not
rendered) when resolving `contents`. This allows a bundle to reuse an
existing extension while removing individual entries it no longer wants,
without needing to duplicate the rest of that extension's contents.
The `null` entries can be completely ignored or removed after the full
directory bundle contents is resolved.

### 4.3 Example

```text
top-level.contents:      { "README.md": v3 }
top-level.extensions:    [A]

A.contents:               { "README.md": v2, "docs/spec.md": ... }
A.extensions:              [B]

B.contents:               { "README.md": v1, "LICENSE": ... }
```

Resolution: resolve `B` → `{README.md: v1, LICENSE}`. Overlay `A` →
`{README.md: v2, LICENSE, docs/spec.md}`. Overlay top-level →
`{README.md: v3, LICENSE, docs/spec.md}`.

```mermaid
flowchart TB
    B["B<br/>README.md: v1<br/>LICENSE"]
    A["A, extending B<br/>README.md: v2<br/>docs/spec.md"]
    T["Top level, extending A<br/>README.md: v3"]
    R["Resolved<br/>README.md: v3<br/>LICENSE<br/>docs/spec.md"]
    B -->|"overlaid by"| A
    A -->|"overlaid by"| T
    T -->|"gives"| R
```

### 4.4 Storing a new version as a layer

A new version of a directory bundle MAY be stored as an **update layer** over
the one it supersedes: a bundle holding only the entries that differ, with
`null` for each path gone (§4.2), and extending the one superseded for the rest.

- A layer SHOULD list as its `extensions` the bundle superseded, and then each
  layer and bundle beneath that one, newest first. It resolves as it would
  naming the first alone (§4.1), but a node that lacks them learns of them all
  from the one layer, and can ask for them together.
- A layer over a password-protected bundle MUST be protected with the same
  password (§6), since a reader opens a bundle and all it extends with one.
  For the same reason, a version protected otherwise than the one it
  supersedes, or protected where that was not, is stored whole.
- A layer MUST NOT be written in the clear over a bundle named with the key it
  is stored encrypted under (§7), since it would show that key to everyone.
- A layer adds to the extensions a reader follows, so a writer stores a
  version whole from time to time, and where a layer would take a reader past
  what it follows (§9). The reference node stores one whole once 32 layers
  lie above the last stored whole, by default.

### 4.5 Splitting a large directory

A directory bundle that does not fit in one object, even compressed
(HighLevelDesign §4.3), is split: its entries are divided into **chunks**, each
a directory bundle holding some of them and nothing else, and the bundle itself
holds no entries, and lists the chunks as its `extensions`, ahead of any it
already had. Its `metadata` and `versions` stay its own. Chunks share no path,
so their order among themselves changes nothing. A chunk of a protected bundle
is protected with the same password.

Nodes give a large directory the same bundle only if they split it alike, so
an encoder SHOULD split as the reference node does. Where a chunk ends depends
on the entries' own paths and sizes, so that a directory that changes a little
keeps most of its chunks:

```Python
max_chunk = object_limit - (object_limit // 1024 + 64)   # 1,047,488 for 1 MiB
target    = max_chunk // 2

chunks, chunk, chunk_bytes = [], {}, 0

for (path, entry) in sorted(contents):           # by the paths' UTF-8 bytes
    # as §3.2 writes them, before any compression, with the ":" and ","
    entry_bytes = len(json(path)) + len(json(entry)) + 2

    if chunk and chunk_bytes + entry_bytes > max_chunk:
        chunks.append(chunk)
        chunk, chunk_bytes = {}, 0

    chunk[path] = entry
    chunk_bytes += entry_bytes

    # the first 8 bytes of the path's SHA-256, as a big-endian integer
    if first_64_bits(SHA256(UTF8(path))) * target < entry_bytes * 2**64:
        chunks.append(chunk)
        chunk, chunk_bytes = {}, 0

if chunk:
    chunks.append(chunk)
```

The chunks are listed in that order. An update layer (§4.4) too large for one
object is split in the same way, each `null` entry counting as the 4 bytes it
is written in.

---

## 5. Signed Bundle

```json
{
  "signer": "sha256/8f3a...",
  "algorithm": "sha256",
  "hash": "c2b1...",
  "signature": "MEUCIQ...",
  "contents": "{\"metadata\":{...},\"contents\":[...]}"
}
```

- **`signer`** — a relative CAS path pointing to the public key of the signer,
  PEM-encoded SubjectPublicKeyInfo, whose content identifier is the signer's
  id. It is a person's public key (HTTP API §11.3), an RSA key of at least
  2048 bits, or a node's (HTTP API §11.2), an Ed25519 key.
- **`algorithm`** — hashing algorithm used to hash the bundle contents:
  `sha256`.
- **`hash`** — the hash of `contents`, of its UTF-8 bytes, in lower-case hex.
- **`signature`** — the signature, base64-encoded (RFC 4648 §4, with
  padding), in the scheme the signer's key is for:
  - **A person's RSA key** signs the hash with RSASSA-PSS
    ([RFC 8017 §8.1](https://www.rfc-editor.org/rfc/rfc8017.html#section-8.1)),
    with SHA-256, the mask generation function MGF1 with SHA-256, and a salt
    of 32 bytes, the hash's length, so that it signs `contents` through its
    hash.
  - **A node's Ed25519 key** signs the UTF-8 bytes of `contents` themselves,
    with Ed25519 as
    [RFC 8032 §5.1](https://www.rfc-editor.org/rfc/rfc8032.html#section-5.1)
    defines it (PureEdDSA), which hashes what it signs with SHA-512, so that
    the signature holds even should SHA-256 collide. It is 64 bytes.
- **`contents`** — the raw bundle (file or directory bundle), serialized as
  **JSON text with standard string escaping** (not base64 — base64 would
  take up more space than escaped JSON text).

A bundle is identified as a signed bundle by the presence of the `signature`
key.

A reader trusts nothing in `contents` until it has checked both: that `hash`
is the hash of `contents`, and that `signature` verifies under the public key
`signer` names. The kind of that key says which scheme the signature is in,
and nothing in the bundle says so beside it. A signed bundle that fails
either check, or whose `signer` names anything but such a key, or an Ed25519
key that is one of the points of small order, which anyone can sign for (HTTP
API §11.2), is refused whole. Neither check says who the signer is to the
reader. Anyone can sign content with a key of their own and place it
anywhere, so a reader also checks that `signer` is whoever it expects.

A page has a node sign for a person, and check a signature for it, since a
page never reads a person's private key, and a page reached over the network
has no cryptography of the browser's to check one with (HTTP API §11.5). A
node signs with its own key only what it places itself, never for a page,
and a check reads a node's signature as it does a person's. The JSON a node
signs need not be a bundle: a person's metadata is signed the same way,
though it is not a bundle, as an identity block is protected as a bundle is
(§6). A reader tells what `contents` is by where it found it.

---

## 6. Password Protection

Password protection applies to an **entire raw bundle** (file or directory)
at once — the whole serialized bundle becomes the encrypted payload. A
password-protected bundle is recognized because its raw bytes are **not
valid JSON** (in fact generally not valid UTF-8 text at all).

A person's identity block (HTTP API §11.3) is protected the same way,
though the JSON it protects is not a bundle, and so is a block a page has a
node encrypt by a username and password (HTTP API §11.6), whatever it holds.

Protection hides what a bundle records, but not the content its parts name:
each part is an object in CAS, which anyone who learns its address can fetch.
An encoder protecting a bundle MUST therefore encrypt every part of every file
it holds, and of every extended attribute's value stored as parts (§2.4), with
per-entry encryption (§7). A decoder MUST still read a part that is not
encrypted, as an encoder may have written one before this was required.

Each extension of a protected bundle is an object of its own, and is protected
too, since it records paths and keys as the bundle does. A reader is given one
password, and opens the bundle and every extension it reaches with it, so an
encoder MUST protect them all with the same one.

### 6.1 Encoding (write path)

```Python
plaintext   = JSON-serialized raw bundle (file or directory bundle)
compressed  = zlib_compress(plaintext, level = a fixed level, see §6.3)
padded      = pkcs7_pad(compressed, cipher block size)   # 16 bytes for AES
key         = derive(hash_algorithm, password, username)   # see §6.2
iv          = explicit IV, or all-zero bytes if not specified
ciphertext  = cipher_encrypt(padded, key, iv)   # e.g. AES-256-CBC

payload = ciphertext
        + 0x00
        + "PW-{hash algorithm}-{cipher}-{mode}[-IV:{hex-encoded IV}]"
        [+ 0x00 + CAS address-targeting bytes]     # optional, see §6.4
```

Example descriptor strings:

- `PW-SHA256-AES256-CBC` (default all-zero IV)
- `PW-SHA256-AES256-CBC-IV:a1b2c3...` (explicit IV)
- `PW-ARGON2ID-AES256-CBC` (a costly derivation from a username and
  password, §6.2.1)

An IV is one cipher block, 16 bytes for AES, and so 32 hex digits. They are
written in lower case, and read in either. The rest of a descriptor is read
only as it is spelled here.

```mermaid
flowchart TB
    plain["Raw bundle JSON"] --> z["zlib compress<br/>at a fixed level"]
    z --> pad["PKCS#7 pad"]
    pad --> aes["Encrypt: AES-256-CBC,<br/>key derived from the password (§6.2),<br/>all-zero IV unless one is named"]
    aes --> payload
    subgraph payload["Stored payload"]
        direction LR
        ct["ciphertext"] --- n1["0x00"] --- desc["PW-SHA256-AES256-CBC<br/>[-IV:…]"]
        desc -.- n2["0x00"] -.- nonce["targeting nonce<br/>(optional, §6.4)"]
    end
```

Block ciphers such as AES encrypt whole blocks, so the compressed bundle is
padded with **PKCS#7**
([RFC 5652 §6.3](https://www.rfc-editor.org/rfc/rfc5652#section-6.3)) before it
is encrypted. Padding adds from 1 byte up to a whole block, and every byte it
adds holds the number of bytes added. A bundle that already fills its last block
therefore gains a whole block, so the padding can always be removed
unambiguously. Encoders must pad this way, since identical ciphertext (§6.3)
depends on every encoder padding alike. Decoders remove the padding after
decrypting.

### 6.2 Key derivation

The descriptor's hash algorithm names how the key is derived. Two are
registered:

| Token | Key |
| --- | --- |
| `SHA256` | A **single-pass hash**: one SHA-256 of the password's bytes |
| `ARGON2ID` | A **costly derivation**: Argon2id of a username and password, at a fixed cost (§6.2.1) |

**No random salt is used.** This is required rather than merely convenient.
The byte-for-byte identical ciphertext §6.3 depends on comes from every node
deriving the same key from the same password, which a salt chosen afresh for
each bundle would defeat. Salting each bundle and deduplication cannot both
be had, and this format chooses deduplication. A single-pass hash takes no
salt at all; `ARGON2ID` takes one that every node derives alike from the
username.

What a single-pass hash costs must be understood before choosing a
password for one. The ciphertext is a stored artifact, and on a
content-addressed network it is a published one: anyone who learns a
protected bundle's address can fetch it and test candidate passwords
offline without limit, deriving a key from each guess, decrypting, and
seeing whether the result decompresses to valid JSON. Because the
derivation takes no salt and nothing else particular to the bundle, a table
of derived keys computed once applies to every password-protected bundle in
existence. That the password is supplied fresh at decrypt time, and no hash
of it is stored anywhere, does not hinder this attack: the ciphertext
already supplies everything it needs.

A single-pass hash is therefore appropriate only where the password itself
puts guessing out of reach — a high-entropy secret generated by a machine,
such as the backup secret of
[Backup Specification §4.2](BackupSpecification.md#42-backup-secret-generation),
which is CSPRNG output and is never displayed or typed.

Where the password is instead chosen by a person, as in the Basic
Authentication prompt of
[HTTP API §13.1](HttpApi.md#131-password-protected-apps), an encoder SHOULD
name the costly derivation, `ARGON2ID`, in the descriptor instead, and a
decoder MUST honor the one named. Cost and determinism are compatible: a
costly function under a fixed salt derives the same key from the same
password on every node, preserving §6.3, while making each guess expensive
enough to put offline search out of reach.

#### 6.2.1 ARGON2ID

```Python
salt = SHA256(UTF8("libranet-user:" + NFC(username)))
key  = Argon2id(password   = UTF8(NFC(password)),
                salt       = salt,
                passes     = 3,        # t
                memory     = 65536,    # m, in KiB: 64 MiB
                lanes      = 4,        # p
                length     = 32,       # an AES-256 key
                secret     = none,
                associated = none)     # Argon2 version 0x13
```

Argon2id is the hybrid Argon2 of
[RFC 9106](https://www.rfc-editor.org/rfc/rfc9106). Its cost is the RFC's
second recommended setting (RFC 9106 §4), which it gives for where memory is
limited, as it may be on any node.

The cost is fixed by the token, not written in it, so every block naming
`ARGON2ID` costs the same to open. A reader that tries many blocks with one
username and password, as one does with the blocks found at a drop (§6.4),
derives the key once. A costlier setting would be a new token, and decoders
would go on reading this one.

The salt is taken from the username, so every node derives the same key from
the same username and password (§6.3), and a table of guesses made for one
username serves for no other. The username is not written in the
descriptor: whoever decodes supplies it with the password. Its prefix keeps
the salt apart from any other hash of a username.

The username and password are each normalized to Unicode Normalization Form
C before they are encoded, so that a password typed on a keyboard that
composes its characters differently derives the same key.

### 6.3 Determinism and deduplication

The default IV (all-zero, when not explicitly specified) combined with
deterministic key derivation and padding (§6.1) means **encrypting
identical content with an identical password always produces byte-for-byte
identical ciphertext**, provided every encoder compresses alike. An encoder
therefore compresses at a fixed level, as per-entry encryption does (§7.3).
This is intentional: it allows two independently encrypted copies of the
same (content, password) pair to resolve to the same CAS address, enabling
natural deduplication consistent with the rest of the format's CAS-native
design. An explicit IV may be specified (`-IV:{hex}`) when non-deterministic
output is desired instead. A block a page has a node encrypt names a random one
(HTTP API §11.6): it is made a drop, whose nonce makes it unique whatever its
IV, so the default IV would let it dedup with nothing, and would show where two
blocks under one password begin alike.

### 6.4 CAS address targeting ("drops")

The second, optional null-byte-delimited segment has **no bearing on
decryption**. It is Libranet CAS placement data: a nonce appended so that the
resulting blob's content-address lands "close to" a target address for
distribution purposes. It is generated and consumed entirely by the CAS
layer and is discarded before any decryption logic runs.

A reader that was not told whether a block is a drop can tell by what follows
its last null byte: a descriptor starts with `PW-`, or with `PK-` for a block
encrypted for a person (§8.1), and anything else is a nonce. The nonce of an
encrypted block therefore SHOULD NOT start with either, or it would be taken
for a descriptor. The reference node's nonces are decimal digits.

### 6.5 Decoding (read path)

```Python
input = raw bytes at this address

if expected_to_be_targeted:
    idx = last_index_of(input, 0x00)
    if idx found:
        input = input[:idx]        # strip CAS placement data

if is_valid_json(input):
    return parse_json(input)       # plain, unprotected bundle

idx = last_index_of(input, 0x00)
if idx not found:
    fail("not the expected blob")

ciphertext = input[:idx]
descriptor = input[idx+1:]         # e.g. "PW-SHA256-AES256-CBC-IV:a1b2..."
parse descriptor -> hash_algorithm, cipher, mode, iv (all-zero if not specified)

key = derive(hash_algorithm, password, username)   # §6.2
padded = cipher_decrypt(ciphertext, key, iv, cipher, mode)

if not is_valid_pkcs7(padded):
    fail("not the expected blob")  # most often, the wrong password

decrypted = pkcs7_unpad(padded)

if is_valid_json(decrypted):
    return parse_json(decrypted)   # encoder skipped compression

decompressed = zlib_decompress(decrypted)

if is_valid_json(decompressed):
    return parse_json(decompressed)

fail("not the expected blob")
```

Notes:

- JSON text can never contain a raw `0x00` byte (only the escape sequence
  `\u0000`), so the null-byte search is never ambiguous with legitimate
  unencrypted JSON content.
- Encoders always compress before encrypting; decoders additionally tolerate
  an encoder that skipped compression, by checking for valid JSON both
  before and after attempting decompression.

---

## 7. Per-Entry CAS Encryption

In addition to whole-bundle password protection (§6), individual CAS
references — anywhere a CAS path is used, including file `contents` parts,
extended-attribute parts (§2.4), `versions` entries, `extensions` paths, and
`signer` — may point at encrypted
data using an extended path scheme:

```text
{hash algorithm}/{encrypted data hash}/{encryption algorithm}/{encryption key}
```

This allows individual pieces of content to be encrypted while leaving the
surrounding bundle structure (directory listings, filenames, metadata) fully
readable — unlike §6, which encrypts the bundle structure but not the contents.
The two combine: a password-protected bundle names its parts encrypted (§6),
and so hides both, as a backup does
([Backup Specification §4](BackupSpecification.md#4-backup-secret-and-encryption)).

### 7.1 Fields

- **`{hash algorithm}`** / **`{encrypted data hash}`** — the algorithm and
  hash of the data **after encryption** (i.e., of the ciphertext actually
  stored at this address, not of the plaintext). This is critical for
  verification: nodes may pass encrypted data around without knowing its
  content, and must still be able to verify that the bytes they received
  match the requested address.
- **`{encryption algorithm}`** — the cipher/mode used, following the same
  convention as the password-protection descriptor in §6 (e.g.
  `AES256-CBC`), optionally including an IV suffix (`-IV:{hex}`). If no IV
  is specified, it defaults to all-zero, consistent with §6.3. A mode that
  encrypts whole blocks, such as CBC, pads the plaintext with **PKCS#7**
  first, exactly as §6.1 describes.
- **`{encryption key}`** — the decryption key, hex-encoded: 64 digits for
  `AES256-CBC`. It is written in lower case, and read in either, as an IV is
  (§6.1). The name of the algorithm is read only as it is spelled here.

The key is all that keeps the content unread, and it is in the path. A node
SHOULD leave it out of everything it logs, and out of any error that names
the path.

### 7.2 Convergent key derivation

The encryption key is derived from the **plaintext content** in a manner
specific to the encryption algorithm in use, so that encrypting identical
content always produces an identical key (and, combined with the default
all-zero IV and PKCS#7 padding, identical ciphertext and therefore an
identical CAS address — preserving deduplication, consistent with §6.3).

For `AES256-CBC`, the key is the SHA-256 of the plaintext:
`key = SHA256(plaintext)`. An encoder MUST derive it so, since a decoder
relies on it to check what it decrypts (§7.3).

Not every encryption algorithm may fit neatly into a convergent-key
paradigm. Key derivation is therefore defined **per algorithm**, not by a
single universal rule — when support for a new encryption algorithm is
added, its convergent-key derivation mechanism (if any) is determined at
that time.

Anyone who already holds a piece of content can derive its key, and so its
ciphertext and CAS address, and can therefore confirm that the network holds
it. What convergent encryption keeps from everyone else is the content
itself: it cannot be read without its key, which only the path carries.

### 7.3 Compression

Ciphertext does not compress, so a plaintext is compressed, if at all, before
it is encrypted. An encoder MAY encrypt a zlib stream of the plaintext in
place of the plaintext itself, and SHOULD when the stream is the smaller. It
compresses at a fixed level, since identical ciphertext (§7.2) depends on
compressing alike. The key is the SHA-256 of the plaintext either way.

A decoder tells which it decrypted by the key, as HTTP API §8 tells
compressed content by its hash. Bytes whose SHA-256 is the key are the
plaintext. Otherwise they MUST be one zlib stream that decompresses to bytes
whose SHA-256 is the key, or the entry is invalid. The key thereby checks the
plaintext as well as decrypting it.

The object limit (HighLevelDesign §4.3) applies to the ciphertext as stored.
PKCS#7 padding makes it up to one block longer than what was encrypted, so a
writer cutting a file into parts leaves room for that block.

### 7.4 Example

```json
"contents": [
  "sha256/9f86d0...",
  "sha256/1b4f0e.../AES256-CBC/a1b2c3d4e5f6..."
]
```

Here the second part is stored encrypted; its address hash is of the
ciphertext, and the trailing segments carry everything a holder of the full
path needs to decrypt it.

```mermaid
flowchart TB
    plain["Plaintext part"] --> key["key = SHA-256 of the plaintext"]
    plain --> zlib["Compress with zlib,<br/>if that is smaller (§7.3)"]
    zlib --> enc["AES-256-CBC, PKCS#7 padding,<br/>all-zero IV"]
    key --> enc
    enc --> ct["Ciphertext, stored in CAS"]
    ct --> h["Hash of the ciphertext"]
    h --> path["sha256/{ciphertext hash}/AES256-CBC/{key}"]
    key --> path
```

---

## 8. Encryption for a Person

A block can be encrypted for one person, so that only whoever holds their
private key reads it. A person's key is RSA (HTTP API §11.3), which encrypts
only something as small as a key, not a block as large as an object. So the
block is encrypted with an AES-256 key of its own, chosen at random, and that
key is encrypted with the person's public key.

```mermaid
flowchart TB
    block["The block's bytes"] --> prep["zlib compress,<br/>PKCS#7 pad"]
    prep --> aes["AES-256-CBC,<br/>all-zero IV"]
    rnd["Random 32-byte key,<br/>used once"] --> aes
    rnd --> oaep["RSAES-OAEP with SHA-256,<br/>under the person's public key"]
    aes --> payload["ciphertext + 0x00 +<br/>PK-RSAOAEP256-AES256-CBC-KEY:{wrapped key}"]
    oaep -->|"wrapped key, hex"| payload
    priv["The person's private key"] -.->|"unwraps the key to read it"| payload
```

What is encrypted need not be a bundle: it may be a bundle's JSON, a signed
bundle (§5), or any other bytes. A block signed by one person and encrypted
for another is a signed bundle encrypted, so that only whoever decrypts it
learns who signed it. A reader tells what it decrypted by its shape (§1), and
checks a signed bundle as §5 says.

### 8.1 Encoding (write path)

```Python
plaintext   = the block's bytes
compressed  = zlib_compress(plaintext, level = a fixed level, see §6.3)
padded      = pkcs7_pad(compressed, cipher block size)   # 16 bytes for AES
key         = 32 random bytes                          # this block's alone
ciphertext  = cipher_encrypt(padded, key, iv = all-zero bytes)   # AES-256-CBC
wrapped     = RSAES_OAEP_encrypt(public_key, key)       # see §8.2

payload = ciphertext
        + 0x00
        + "PK-{key transport}-{cipher}-{mode}-KEY:{hex-encoded wrapped}"
        [+ 0x00 + CAS address-targeting bytes]     # optional, see §6.4
```

The one descriptor registered is `PK-RSAOAEP256-AES256-CBC-KEY:{hex}`. It
follows the ciphertext as a password-protected bundle's does (§6.1), and its
first field, `PK` for a public key rather than `PW` for a password, tells the
two apart. The second names how the key is carried (§8.2), the third and
fourth the cipher and mode, which pad with PKCS#7 as §6.1 does, and the last
carries the key, encrypted, in lower-case hex.

- **The key is used once.** So the all-zero IV is safe, and no IV is named.
- **Nothing dedups.** The same block encrypted twice, for one person or for
  two, is two blocks under two keys. A key derived from the plaintext, as
  §7.2 derives one, would let anyone who guessed a block confirm that a
  person had been sent it.
- **The block does not name the person.** Only the drop it is placed at may
  (HTTP API §9.3). A reader tries its own private key, and RSAES-OAEP refuses
  any other (§8.2).
- **An encoder always compresses** before it encrypts, at the fixed level
  of §6.3. The object limit (HighLevelDesign §4.3) applies to the payload
  as stored.

### 8.2 Carrying the key

| Token | How the key is carried |
| --- | --- |
| `RSAOAEP256` | RSAES-OAEP ([RFC 8017 §7.1](https://www.rfc-editor.org/rfc/rfc8017.html#section-7.1)) under the person's public key, with SHA-256, the mask generation function MGF1 with SHA-256, and an empty label |

The token fixes every parameter, as `ARGON2ID` fixes its cost (§6.2.1), so
the descriptor carries nothing more. The name is the one JSON Web Algorithms
give the same scheme (RFC 7518 §4.3), without its hyphens. The key encrypted
is as long as the person's RSA modulus: 256 bytes for a key of 2048 bits, and
512 for one of 4096. RSAES-OAEP checks what it decrypts, so a private key
other than the person's fails, rather than giving a wrong key.

### 8.3 Decoding (read path)

```Python
input = raw bytes at this address, without CAS placement data (§6.5)

idx = last_index_of(input, 0x00)
if idx not found:
    fail("not encrypted for a person")

ciphertext = input[:idx]
descriptor = input[idx+1:]         # "PK-RSAOAEP256-AES256-CBC-KEY:…"
parse descriptor -> key transport, cipher, mode, wrapped

key = RSAES_OAEP_decrypt(private_key, wrapped)   # §8.2
if decryption fails:
    fail("not for this person")

padded = cipher_decrypt(ciphertext, key, iv = all-zero bytes)

if not is_valid_pkcs7(padded):
    fail("not the expected blob")

plaintext = zlib_decompress(pkcs7_unpad(padded))
```

A signature says nothing of whom a block was encrypted for, so whoever
decrypts a signed bundle can encrypt it again for someone else, who would
take it to have been sent to them. A writer whose reader must know that a
block was meant for them names the reader in what it signs.

---

## 9. Open Items / Not Yet Specified

The following were identified during design discussion but not yet resolved:

- Full canonical list/registry of supported `algorithm` tokens (e.g.
  `sha256`, `sha1`, `blake3`) and `cipher`/`mode` tokens (e.g. `AES256-CBC`).
  The reference node knows `sha256` alone as a hash algorithm, and
  `AES256-CBC` alone as a cipher (§7.1), and `PW-SHA256-AES256-CBC` and
  `PW-ARGON2ID-AES256-CBC` alone as password descriptors (§6.1), each with
  or without an `-IV:` suffix, and `PK-RSAOAEP256-AES256-CBC` alone for a
  person (§8.1).
- Encrypting one block for several people, with its key carried for each
  (§8), rather than a block for each. A block names no one it is for, so
  carrying its key for several would show how many there are.
- The zlib level an encoder compresses at before it encrypts (§6.3, §7.3),
  which identical ciphertext depends on. The reference node uses level 9.
- How many extensions a reader must follow from one bundle (§4.1). Content
  addressing rules out a cycle, but not a bundle that reaches a great many. A
  reader that limits them refuses a bundle past its limit, so a writer that
  splits a directory across extensions has to keep within what readers follow.
  The reference node follows up to 1,024 distinct extensions, and splits a
  directory into no more.
- How large a bundle a reader must read. The protocol sets no limit on a
  bundle's size once decompressed (HighLevelDesign §4.3), but a reader holds
  a bundle's JSON whole to parse it. The reference node reads one of up to
  16 MiB once decompressed or decrypted, by default, and refuses a larger
  one.
- How many symbolic links a reader follows to resolve one path (§3.1),
  which ends a loop of them. The reference node follows up to 40, and takes
  a path needing more to name nothing, as it does one that climbs above the
  bundle's root.
- Fields an application's directory bundle could carry for serving it (HTTP
  API §13): a default file in place of `index.html`, whether a directory's
  index is generated, and a page for a path not found.
- Whether readers should validate/reject non-NFC path or symlink-target
  strings, or purely rely on producer conformance (current guidance:
  recommended, not enforced, no validation required).
- Formal JSON Schema for machine validation of bundle structure.

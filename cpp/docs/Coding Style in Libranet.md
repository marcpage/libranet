# C++ Coding Style in Libranet

Version 0.1 • November 2026

---

## 1. Purpose

The [C++ Coding Style](Coding%20Style.md) holds rules for writing C++ that
name nothing in this repository, so that they can be carried to another
project. This document holds what they leave to the project: how the tools
are run here, the code the rules lean on, and the places where the code
departs from the rules. It changes with the code, where the Coding Style
does not. A section number here with no document named is the Coding
Style's.

How to build the node, run its tests, and run each tool is in the
[README](../README.md). The Python node keeps its own pair of documents, in
[`python/docs/`](../../python/docs/).

## 2. The Tools

The commands are in the README's sections on
[Building](../README.md#building), [Testing](../README.md#testing),
[Coverage](../README.md#coverage), [Sanitizers](../README.md#sanitizers),
[Fuzzing](../README.md#fuzzing), and [Checking](../README.md#checking).

CI runs four C++ jobs, besides CodeQL, on every pull request that changes
`cpp/` or a workflow, and on each push to `main` that does. Each that builds
compiles through ccache, with each build's cache kept from one run to the
next:

- **`cpp`**, on Ubuntu with GCC and on macOS with Apple's Clang, builds for
  Debug, with coverage, and for Release, runs the tests in the Debug build,
  and reports coverage against the floor in [`gcovr.cfg`](../gcovr.cfg). On
  macOS it also runs each test program under `leaks`.
- **`cpp-sanitizers`**, on Ubuntu and on macOS, builds with AddressSanitizer
  and UndefinedBehaviorSanitizer, and with ThreadSanitizer, and runs the
  tests in both builds, each test program a few times, each time a share of
  its tests. ThreadSanitizer passes over what
  [`tsan-suppressions.txt`](../tsan-suppressions.txt) lists, and on macOS
  AddressSanitizer is run with `detect_container_overflow=0`.
- **`cpp-fuzzers`**, on Ubuntu, builds the fuzzers with Clang,
  AddressSanitizer, and UndefinedBehaviorSanitizer, runs them all at once
  for two minutes, and uploads the input of any fault one finds.
- **`cpp-lint`**, on Ubuntu and on macOS, configures, with Clang and the
  fuzzers on Ubuntu, and with Apple's Clang and no fuzzers on macOS, and
  runs `clang-tidy` and `cppcheck` on what CMake writes. On a pull request,
  `clang-tidy` checks only the `.cpp` files that changed, or whose headers
  did, since an earlier run, as
  [`scripts/filter_compilation_db.py`](../../scripts/filter_compilation_db.py)
  finds them. On Ubuntu it runs `clang-format` as well. It runs LLVM 23.1
  and Cppcheck 2.22.0, whose findings change from one version to the next.

A job named `C++` passes when all four passed, or were not needed, and is
the check a pull request must pass.

Each lint run sees only what its platform builds: the code under
`#if __APPLE__`, which is the Apple classes in `crypto/` (the `*Macos` files,
`CFObject.hpp`, and the `CFBytes` files), `unicode/NfcMacos.cpp`, and the macOS
branches of `net/SocketPosix.cpp`, and of `Directories.cpp`, `PathInfo.cpp`,
and `ExtendedAttributes.cpp` in `io/`, only on macOS, and
`unicode/NfcUtf8proc.cpp` and the Linux branches only on Ubuntu. `cppcheck` is
given `-D__linux__` on Ubuntu and `-D__APPLE__` on macOS. It reads less of the
code both platforms build on macOS, without the fuzzers and with Apple's
implementations chosen in place of OpenSSL's, so there the suppressions in
`types/Json.hpp` and `crypto/RsaOpenSsl.hpp` match nothing. The macOS run
passes `--suppress=unmatchedSuppression`, and only the Ubuntu run fails on a
suppression that matches nothing.

[`.clang-tidy`](../.clang-tidy) turns off, as unable to apply, the checks
for FPGA kernels (`altera-*`) and LLVM's C library (`llvmlibc-*`); two that
contradict others; `llvm-header-guard`, which names a guard from the
file's absolute path; `portability-avoid-pragma-once`; Fuchsia's bans on
default arguments and overloaded operators; three that ask for Abseil's,
Boost's, or LLVM's own functions; and `modernize-return-braced-init-list`,
whose fix makes `Json` an array. Its list of checks not yet met, each with a
count and an example, is the one place those are kept, and §4 does not
repeat it. Three `CheckOptions` lean on this code:
`misc-include-cleaner.IgnoreHeaders` leaves the POSIX headers as written, the
unchecked-access check excludes `::types::Json` (§3), and a private method's
name must start with an underscore (§4).

[`cppcheck-suppressions.txt`](../cppcheck-suppressions.txt) holds only the
two entries that cannot apply. Every other suppression is written on the
line it is for (§2.1).

## 3. What the Rules Lean On

- **Libraries (§3.1).** `types`, `net`, `crypto`, `unicode`, `logger`, `db`,
  `msg`, `io`, `http`, `storage`, `bundle`, `identity`, `protocol`, `web`,
  `app`, `api`, `eviction`, `stats`, `peer`, `backup`, `config`, and `node`,
  each in the namespace of its name, with the target `libranet_<name>` and the
  alias `libranet::<name>`, a test program `<name>_tests`, and fuzzers named
  `<parser>_fuzzer`, made by `libranet_add_fuzzer()` in the top
  `CMakeLists.txt`. Every one is `STATIC`. The program, `libranet`, is
  `main.cpp`, linked to `libranet::node`. One source file is made by the build:
  `app/CMakeLists.txt` writes the files of each application in `applications/`
  into `ShippedFiles.cpp`, in the build directory, from
  `app/ShippedFiles.cpp.in`, 4 KiB to a string, so that no string is longer than
  a compiler takes.
- **Headers alone (§3.1).** Templates: `types::BlockingQueue`,
  `types::ExpiringSet`, `types::Check`, `msg::Message`, `msg::AsyncChannelOf`,
  `msg::Handler`, `peer::Batches`, `peer::Parallel`, and `crypto::CFObject`.
  Interfaces with no factory: `storage::IDataSource`, `msg::IMessage`,
  `logger::ILogOutput`, and `logger::ILogFormatter`. Messages:
  `storage::DataStored` and the others about content, among them
  `storage::StorageFull`; and `protocol::JobRemoved`, `protocol::RunRequested`,
  `protocol::TasksState`, and `protocol::JobsState`. Constants: `Constants.hpp`
  and `SharedSettings.hpp` in `types/`; `ApiPaths.hpp`, `HeaderNames.hpp`,
  `HeaderValues.hpp`, `Methods.hpp`, and `Version.hpp` in `http/`;
  `io/OpenFlags.hpp`; and `protocol/BackupMembers.hpp`. And one small class,
  `http::Tokens`. `db::Statement` has a `.cpp` file, and only its
  template member is defined in its header, as is `api::PostedList`'s.
- **Implementations (§6.2).** In `crypto/`, `*Macos` is built on Apple's
  CommonCrypto and Security frameworks, and `*OpenSsl` on OpenSSL. The
  factories `IHasher::Sha256()`, `IEncryptKey::Aes()`, and `IMultiKey::Rsa()`
  and `from_pem()` make the Apple class under `#if __APPLE__` and the OpenSSL
  one elsewhere. `ISignKey::from_pem()` reads an RSA key in the same way, and
  an Ed25519 key with OpenSSL, and refuses any other. `ISignKey::Ed25519()` and
  `IPasswordHasher::Argon2id()` make OpenSSL's on both. `unicode::Nfc` has no
  interface: its one header has a `.cpp` file for each platform,
  `NfcMacos.cpp`, on Core Foundation, and `NfcUtf8proc.cpp`, on utf8proc,
  elsewhere. In `net/`, `ISocket::bind()` and `connect()` make a `SocketPosix`,
  and `ISocket.cpp` stops the build with `#error` on any platform but Linux and
  macOS.
- **Resources (§6.6).** `OpenSslObject<Type, free>`, and `OpenSslKey` for
  `EVP_PKEY`, in `crypto/OpenSsl.hpp`, hold OpenSSL's objects.
  `CFObject<CFType>`, in `crypto/CFObject.hpp`, holds Core Foundation's, and its
  constructor takes `Policy::Retain` or `Policy::TakeOwnership`. `AddrInfoPtr`,
  in `net/LookupPosix.hpp`, holds what `getaddrinfo()` returns, and `Cryptor`,
  in `crypto/AesMacos.cpp`, a CommonCrypto cryptor. `AesOpenSsl` wipes its key
  with `OPENSSL_cleanse()`; `Wiper`, in `bundle/Protection.cpp`, a password and
  the key made from it; and `identity::BackupSecret` its secret.
  `AsyncChannel`'s destructor stops and joins its worker, and ends the program
  if stopping throws. `msg::Jobs` waits for the jobs it runs in the background,
  and `web::ServerThread` stops its server and joins its thread, ending the
  program if it cannot. `db::Database` holds SQLite's connection, and a
  `Database::Transaction` rolls back what it was not told to commit, where a
  `db::Batch` commits what it holds as it goes. `db::Statement` finalizes the
  SQLite statement it prepared. `io::SafeWriteFile` removes what was written to
  it unless it was committed, and with `Access::Owner` makes it at once, so that
  only its owner may ever read it; `storage::DataDir`, `storage::ArchiveWriter`,
  `app::Store`, `app::Registry`, `identity::NodeIdentity`,
  `backup::BuildRecord`, `backup::JobsFile`, and `backup::ExpandedBackups` write
  with it, and `identity::BackupSecret` and `config::Credential` with
  `write_if_absent()`. `io::FileReader` closes the file it opened as it goes,
  and every file the node reads itself is read with it, but for SQLite's, the
  content archives miniz reads, and the files of a folder to build, which
  `io::DirectoryWalk::open()` opens so that it follows no symlink.
  `io::Descriptor` closes each folder and file a walk or a restore opens by its
  descriptor. `ArchiveSource::Zip` and `ArchiveWriter::Zip`, in `storage/`, hold
  miniz's archives. `http::BasicCredentials` wipes its password as it goes.
  `config::DialOutcomes` and `storage::Arrivals` let each request waiting on
  them go as they go, and wait for each to leave, as `storage::StorageGate` does
  what waits for room. A `storage::Departures::Departure` counts its content as
  being handed off for as long as it lasts. `backup::Worker` joins its thread
  once the work it is doing is done. `peer::PeerConnection`'s destructor closes
  its connection, failing the requests still waiting, and joins its two threads,
  ending the program if closing throws. `node::StopSignals` holds back SIGINT
  and SIGTERM from the threads the node starts, and lets them through again when
  it goes.
- **Casts (§10.4).** `OpenSslBytes::of()` is where bytes held as `std::byte` or
  `char` become the `unsigned char*` OpenSSL takes, and `OpenSslDer` is where
  OpenSSL's `d2i_*` and `i2d_*` functions are called. `crypto::CFBytes` is
  where they become Core Foundation's `UInt8` and back.
  `query_socket_address()`, in `net/SocketPosix.cpp`, casts a
  `sockaddr_storage` for the socket calls. `Statement::text()`, in
  `db/Statement.cpp`, reads the `unsigned char` text SQLite gives as `char`.
  `io::FileReader::read_some()` is where a file's `char`s become `std::byte`s,
  and `io::SafeWriteFile::write()` where they become `char`s again.
  `storage/Zlib.cpp` and `unicode/NfcUtf8proc.cpp` cast to the types zlib and
  utf8proc take.
- **Errors (§9.1).** `OpenSslError`, a `std::runtime_error`, adds the last
  error OpenSSL queued for the thread, and clears the queue. In
  `net/SocketPosix.cpp`, `assert_socket()` throws a `std::system_error`
  with `errno` and the call's name, and `assert_condition<E>()` throws `E`.
  `db::SqliteError`, a `std::runtime_error`, adds what SQLite said of the
  call that failed.
- **Reporting (§9.3).** The libraries log through `logger`, whose outputs and
  levels are the program's to set. `AsyncChannel` logs what its callback
  throws, and a message its handlers do not take, `AsyncChannelOf` a message
  of a type it was not made for, and `Jobs` what a job throws.
- **Implicit conversions (§6.4).** `Json` converts from each kind of value
  it holds, so that its initializer lists read as JSON does, and takes
  `long` and `long long` by name, since `std::int64_t` is `long` on Linux
  and `long long` on macOS. `Integer` converts from `std::int64_t`, and
  `ResponseCode` from `ResponseCode::Status`.
- **Unchecked access (§10.1).** `Json`'s `operator[]` grows an array or adds
  a member, or on a `const` `Json` throws, so `.clang-tidy` leaves it out of
  the check. `Integer`'s word arithmetic indexes without a check, for speed,
  in two `NOLINTBEGIN` blocks.
- **Untrusted input (§10.1, §12).** The README's
  [Fuzzing](../README.md#fuzzing) table names each parser and how it turns
  input down. `Json`'s parser nests no deeper than 128,
  `Headers::read_body()` reads a body 64 KiB at a time,
  `Zlib::decompress()` stops just past the limit it is given, making room
  64 KiB at a time, and a `StructuredField` holds no more members, inner
  list items, or parameters than RFC 9651 asks a parser to take.
  `bundle::Layers` follows no more than 1,024 extensions, and
  `bundle::AttributeTransfer` takes no extended attribute over 64 MiB.
  `storage::ArchiveSource` refuses an archive holding anything not named as
  content is. `config::Credential` reads no more than 1 KiB of its file, and
  `config::Guard` reads nothing of a request past its headers until the
  credential is checked.
- **Comments (§8).** What a class's comment leaves out is in the
  [Overview](Overview.md), for what each part does and how the parts fit
  together, and in [Messages](Messages.md), for what each posts and takes.
  The top `CMakeLists.txt` has comments on its options and flags, and
  `crypto/CMakeLists.txt` one on how its tests are named; no other library's
  has any. [`CLAUDE.md`](../../CLAUDE.md) is stricter with Claude Code, which
  adds none.
- **Tests (§11).** `crypto/tests/Fixtures.hpp` holds hex helpers, and an RSA
  key with what Python's `cryptography` package signed and encrypted with
  it, as the Python node does, so that the C++ node is checked against the
  Python node. The `crypto/` tests of an interface are instantiated as
  `Factory`, and on macOS as `OpenSsl` too. `crypto_tests` is discovered
  with `NO_PRETTY_VALUES`, so that the addresses of the functions the tests
  take are not in the tests' names. `app_tests` is built with
  `LIBRANET_APPLICATIONS`, the path of `applications/`, so that its tests
  check the files built in against those there.

## 4. Where the Code Departs

These are in the code as of 2027-01-01. Paths are relative to `src/`. The
checks `.clang-tidy` lists as not yet met are not repeated here.

| Where | Departure |
| --- | --- |
| Durations in the tests, as `patience` in `config/tests/TestDialOutcomes.cpp` and `timeout` in `net/tests/TestISocket.cpp`; `web/PacedSocket.hpp` `_start()`, which takes a `time` | A duration whose name leaves out its unit (§4) |
| `types/Integer.cpp` `divide_modulo_magnitudes()` and `execute_long_division_loop()`; `crypto/AesMacos.cpp` `process_cbc()`, `process_ctr()`, and `process_ctr_part()`; `io/DirectoryWalk.cpp` `DirectoryWalk::_look_at()` | A result written to a parameter (§6.5) |
| Every library that logs through `logger`, whose outputs, formatter, and levels are the whole program's | Library code with a global logger, where a class would be given a function to report with (§9.3) |
| `config/Service.cpp` `Service`'s constructor, with 57 lines of code; `http/ResponseCode.cpp` `default_reason_phrase(Status)`, with 56; `api/Service.cpp` `Service`'s constructor, with 53 | A function over 50 lines of code (§6.8) |
| `node/Node.cpp` `service_settings()` (48); `bundle/NeededObjects.cpp` `NeededObjects::of()` (48); `backup/Build.cpp` `build_folder()` (46); `backup/Backup.cpp` `Backup::run()` (44); `bundle/DirectoryBuilder.cpp` `EntryCollector::_add_file()` (40); `backup/Restore.cpp` `Restore::_restore_available()` (36); `crypto/RsaPemMacos.cpp` `create_sec_key_from_data()` (35); `types/Json.cpp` `Parser::_parse_number()` (35); `http/Url.cpp` `_read_authority()` (33); `backup/DirectoryWriter.cpp` `parse_time()` (32); `backup/Restore.cpp` `Restore::_wait_for()` (32); `crypto/AesOpenSsl.cpp` `_process()` (32); `peer/Fetch.cpp` `Fetch::_search()` (32); `api/SignedHandler.cpp` `operator()` (31); `http/Request.cpp` `Request::read()` (31); `peer/Connections.cpp` `Connections::_add_peer()` (31); `stats/Recorder.cpp` `Recorder::_handle()` (31); tests: `IntegerTest.BitwiseNegativeOperands` (45), `BlockingQueueTest.MultipleProducersConsumers` (39), `NodeTest.ReadsItsArchivesInOrderBetweenWhatItKeepsAndWhatItShips` (33), `GuardTest.RefusesTheApiToWhatIsNoPageOfConfig` (32), `JsonTest.ConstructorsAndTypes` (32), `SettingsReaderTest.RecordsWhatItIsAskedFor` (32), `TasksTest.LogsWhatIsAskedFor` (32), and `BlockingQueueTest.ProducerConsumer` (31) | A function over 30 lines of code, the most it should generally have (§6.8) |

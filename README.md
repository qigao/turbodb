# TurboDB

**Typed and bounded database/storage infrastructure for the Salts ecosystem.**

TurboDB's primary application API is C++17. Start with the [ORM guide](orm/readme.md#choosing-an-api)
for typed queries, model mapping, transactions and sessions. The [C API](orm/readme.md#c-api)
supports C applications and language bindings. The runtime and native drivers
share a C ABI. TurboDB also provides database tools and Redis integrations.

**Tags:** C++17 · C11 · database · storage · ORM · Redis · SQLite · PostgreSQL · durability · async-io

The root [Slate project](slate.json) selects the platform, toolchain and preset.
SQLParser, drivers, ORM, Windows Studio and dbtools own their targets and tests in module manifests.

## Built on Salts

TurboDB does not treat Salts as a generic utility dependency. Selected runtime-facing components reuse Salts so database work participates in the same type, ownership, execution, and error model as the rest of the ecosystem.

Depending on the component, TurboDB can reuse:

- **CMeta** for stable typed metadata and semantic identity at API boundaries.
- **CFlow** for bounded execution, waitables, and explicit asynchronous progress.
- **NativeIO / Platform / Core** for lower-level runtime and operating-system primitives.
- **CSTL / CSerde / binding layers** where typed storage or serialization contracts require them.

Not every TurboDB executable links every Salts subsystem. Standalone DDL tools intentionally keep a much narrower dependency closure.

## Ecosystem role

Salts provides the systems foundation. [SaltsUtils](https://github.com/qigao/salts-utils) contains DataBind as one of its components; [salts-net](https://github.com/qigao/salts-net) provides networking components.

TurboDB supplies durable storage providers and application data infrastructure for [TurboFlow](https://github.com/qigao/turbo-flow) and other higher-level systems.

TurboDB is the **storage/data infrastructure layer**. It owns database-specific behavior. Salts owns the shared systems semantics underneath it.

## Main areas

| Area | Responsibility |
| --- | --- |
| [C++ ORM](orm/readme.md) | Model mapping, typed queries, projections and tracked edits |
| Redis | Redis-native primitives and durable/ordered adapter support |
| sqlparser | MySQL/SQLite syntax parsing and AST |
| SQLite | Native driver support and standalone schema application |
| PostgreSQL | Native driver support and standalone schema application |
| dbtools | Explicit standalone database tools |
| [C runtime and driver ABI](orm/readme.md#c-api) | Interoperability, resource lifetimes and driver dispatch |

Each module declares its build targets, dependencies and tests in its Slate manifest.

## Redis ordered apply and Stream outbox

The `redis_lua_apply.h` API exposes a Redis-native, bounded primitive for replicated-state adapters.

A single Lua `EVAL` atomically:

1. performs one hash-field write;
2. advances `applied_index` / term / command-id metadata;
3. appends the same command to a Redis Stream outbox.

This is additive to the `tedis` API and is independent of the SQL-oriented ORM.

### Key ownership and cluster requirements

Metadata, state, outbox keys, command-id, field, and value are borrowed until `redis_lua_apply_open` returns.

The three Redis keys must use the same non-empty Cluster hash tag, for example:

```text
raft:{orders}:meta
raft:{orders}:state
raft:{orders}:outbox
```

Missing or mismatched tags fail before dispatch.

### Progress model

Drive the operation with `redis_lua_apply_next` until it stops returning `REDIS_LUA_APPLY_WAIT`. Wait on the supplied CFlow waitable between calls, then destroy the operation with `redis_lua_apply_destroy`.

Terminal receipts:

- `APPLIED` — first durable application;
- `REPLAYED` — same current index, term, and command-id;
- `GAP` — index is not the next valid transition;
- `CONFLICT` — the current index is occupied by another term or command-id;
- `COMMIT_UNKNOWN` — the command may have been sent, but no response can be trusted.

For `COMMIT_UNKNOWN`, read the authoritative applied index before choosing a retry.

Indexes are compared and incremented as canonical decimal strings rather than Lua floating-point values, preserving the complete unsigned 64-bit Raft-index range.

Stream delivery remains at-least-once. Consumers must project idempotently and acknowledge only after projection succeeds.

## Standalone DDL SQL tools

`dbtools --driver sqlite|pg|drivers/mysql` executes database bootstrap/schema SQL through
dynamically loaded database drivers. Salts Plugin validates the module ABI and
the CMeta-reflected `TurboDb.SchemaApply` contract before opening a connection.

The tool supports:

- command: `schema apply`;
- no migration diff/history engine;
- explicit driver-plugin loading via `--plugin` or the selected driver's environment variable;
- no implicit outer transaction;
- no stdin execution;
- no automatic retry or backend fallback.

### Build

Install Slate 0.1.26, Ninja, Python 3.12+ and pkgconf. Restore the pinned
SDKs and generators listed below. Copy `.env.example` to `.env` and set the
paths for your compiler and target. Slate reads this file directly. Process
environment variables take precedence.
The Linux and macOS Clang presets use `llvm-ar` for response-file support.
On macOS the compiler and linker come from Xcode.

```sh
slate doctor --preset tests
slate build --preset tests
slate test --preset tests --list
slate test --preset tests --label local
slate install --preset release --prefix build/slate-stage
```

Use `tests-mingw` to pin Windows LLVM-MinGW. For MSVC, use `tests-msvc` and
`release-msvc` with `VSDEVCMD_BAT` and the ABI-matched `TURBODB_MSVC_*` roots.
Studio builds Scintilla and Lexilla with the selected Slate toolchain. The
build verifies their source archives and the OpenWTL 0.1.2 archive before
extracting them.
Build outputs default to `out/<preset>/<platform>/<toolchain>/`.
The archived `tidessql/` subtree preserves the source and tests outside the
product build and SDK.

#### Protocol benchmarks

Redis reserves its command's `tstr` capacity once and formats framing directly
into it, publishing the length only after the complete frame is written. RESP
scanning borrows counted `vstr` ranges; reply strings still own their copies.
MySQL parameter lowering uses `simd.h` for complete 16-byte code blocks and
`vstr` scans for quoted/comment spans. Short spans finish before vector setup;
all loads are bounded, and overlapping in-place output remains supported.

After restoring the SDK environment and entering the MSVC developer environment:

```powershell
slate test --preset benchmarks-msvc --label benchmark
```

The benchmark sources
are [Redis protocol benchmarks](drivers/redis/tests/protocol_benchmark.c) and
[MySQL parameter benchmarks](drivers/mysql/tests/parameters/parameter_benchmark.c).

Local MSVC Release measurements on AMD Ryzen 9 7940HX, using default CPU
scheduling: median of three alternating before/after runs, each with 200 samples
of 1,024 operations. These measure protocol CPU work, including reply ownership
and command allocation where applicable; they do not measure database/network
throughput.

| Workload | Before (µs/op) | After (µs/op) | Speedup |
| --- | ---: | ---: | ---: |
| Redis 4 KiB simple reply, parse/own/free | 4.489 | 2.524 | 1.78× |
| Redis command, 16 × 8-byte arguments, build/free | 1.797 | 1.347 | 1.33× |
| Redis command, 16 × 4 KiB arguments, build/free | 2.574 | 2.198 | 1.17× |
| MySQL typical SELECT parameter lowering | 0.262 | 0.146 | 1.80× |
| MySQL dense parameter INSERT lowering | 0.205 | 0.175 | 1.17× |
| MySQL 4 KiB ordinary code span lowering | 14.149 | 7.054 | 2.01× |
| MySQL 4 KiB quoted span lowering | 7.102 | 0.276 | 25.69× |

The 8/64-byte RESP reply workloads were within 4% of baseline; the short mixed
quote/comment SQL workload was within 2%. SIMD results have not been measured
on ARM64. Correctness tests cover delimiter positions, binary bytes, split CRLF,
guard-page input bounds, output capacity and in-place lowering.

#### Upstream dependency versions

Select exact published versions through the parent environment or `.env`.
The configured versions are [vcpkg-cache 0.1.9](https://github.com/qigao/vcpkg-cache/releases/tag/v0.1.9),
[SaltsBase 0.1.17](https://github.com/qigao/salts-base/releases/tag/v0.1.17),
[CMeta 0.1.18](https://github.com/qigao/cmeta/releases/tag/v0.1.18),
[SaltsUtils 0.1.19](https://github.com/qigao/salts-utils/releases/tag/v0.1.19), and
[CNet 0.1.31](https://github.com/qigao/salts-cnet/releases/tag/v0.1.31).
`.env.example` lists the version variables and SDK roots. PR and push CI
use the pinned versions in `ci.yml`; manual dispatch can explicitly select a
matched release set. The infrastructure checkout must
match the selected release. Upgrades use separate versioned SDK directories.
Starting with CNet 0.1.30, `cache_source` identifies the vcpkg-cache commit
used by CNet's producer. CI verifies that commit and checks it against each
embedded SDK manifest. TurboDB still selects its preinstalled dependency
archive through `VCPKG_CACHE_VERSION`.

Select `SALTS_BASE_ROOT`, `CMETA_ROOT`, `SALTS_UTILS_ROOT`, `SALTS_CNET_ROOT`,
`VCPKG_INSTALLED_DIR`, `TURBODB_RE2C_ROOT`, and `LEMON_ROOT` in the loaded parent
environment or local `.env`. The build checks each selected SDK's version metadata.
Before selecting a new SDK root, verify the public release manifest, producer CI,
platform/compiler, archive size and SHA-256. Preserve the original SDK archive.
The shared vcpkg-cache `resolve-release` and `locked` operations restore the
selected preinstalled archive. Prepare TurboDB's complete vcpkg manifest before
configuration on every platform. The shared warm-up archive omits libpq
on macOS and Android.
Slate consumes the prepared vcpkg triplet directly. The generator packages are Re2c 4.6.7 and Lemon 1.0.0 from that same cache release.
Lemon's executable and `share/lemon/lempar.c` must come from the same host package.

MySQL authentication uses the public digest and secret-clear APIs introduced
in SaltsCNet 0.1.14. Keep CNet and its Crypto runtime from the same release.
Use a separate build directory after replacing the compiler or SDK set.

The `local` label selects native tests that can run without a database service.
The Linux x64 CI profile also runs the ORM MySQL integration test against a
loopback MySQL server with verified TLS. To run the other service-backed tests,
set their connection variables and run `slate test --preset tests --label e2e`.

TurboDB 0.1.8 retains the nontransactional dynamic async ORM result materialization introduced in 0.1.7
(`orm_query_start_async_result`, `orm_async_result_progress`,
`orm_async_result_close`). It shares the bounded synchronous result accumulator
and existing native cursor/WAIT contract, without reconstructing a CMeta row
shape or retrying a failed query. A completed snapshot is transferred only after
checked native disposal; close is a control-plane operation that may block.
See [async query ownership](orm/stream-async.md).

The shared [SDK matrix](.github/ci/sdk-matrix.json) defines eleven production
profiles covering Linux GCC and Clang x64/ARM64, macOS Clang ARM64,
Windows LLVM-MinGW and MSVC x64/ARM64, and Android x64/ARM64.
The nine desktop profiles run the Slate local suite after the full build. Android
profiles cross-build, install, and verify every installed shared library's ELF
LOAD alignment is at least 16 KiB. Android device execution and live database
E2E beyond the Linux x64 MySQL gate remain separate validation requirements.

TurboDB 0.1.5 also qualified ASan+UBSan and TSan SDK
variants. Existing local build/test
presets are retained for explicitly matched SDK sets, not as an implicit
fallback to earlier releases or an uninstrumented sanitizer dependency.
See #231 for restoring the additional qualification profiles when coherent
upstream inputs are available.

[`ci.yml`](.github/workflows/ci.yml) is the single workflow for PRs, master
pushes and manual dispatch, including build and workflow changes. Windows
Studio and its editor ABI checks belong to the same matrix. Successful jobs
upload SDK TARs with provenance, Studio binaries and formal test reports as CI
artifacts. Each release publishes one SDK TAR per matrix profile.
Maintainers create tags and GitHub Releases manually. CI does not upload
packages to a package feed.

Clang sanitizer builds resolve runtime hooks from the final test/application
executable, so instrumented ORM DSOs omit `-z defs`. Production Linux builds
retain strict DSO closure and the private CSTL symbol audit. The MySQL module
continues to hide its static dependency symbols in both modes. See
[Clang's sanitizer linking guidance](https://clang.llvm.org/docs/AddressSanitizer.html#usage).

Preparation verifies selected releases against their public manifests, producer
CI, source trees, archive sizes and digests, then distributes the same SDK and
compiler inputs to every runner. For each profile, the SaltsBase archive digest
recorded by CMeta and SaltsUtils must match the selected SDK. SaltsUtils must
also record the selected CMeta digest. This catches reissued archives even
when their version numbers stay the same. Shared vcpkg-cache tooling bootstraps its
pinned vcpkg tool on each runner and installs this repository's complete
manifest before product configuration; its normal port-source downloads are
separate from restoring SDK archives. The installed SDK contains relocatable Slate metadata, the selected link
inputs and runtime libraries. SDK TARs also record the restored dependency
versions and digests in their provenance manifest.

Keep local SDK versions synchronized with `.env.example` and the pinned
workflow inputs. Updating settings does not replace SDK inputs already selected
by a running workflow; start a new complete workflow run rather than reusing
prepared artifacts from a different dependency composition.

Rebuild TurboDB, consumers, and driver plugins together for the split SDK ABI.
`Salts::Core` comes from SaltsBase; `CMeta::CMeta`, `CMeta::CFlow`, `CMeta::CSTL`,
and `CMeta::Plugin` come from CMeta; DataBind comes from SaltsUtils; CNet and
Crypto come from the CNet SDK. Native headers use `core/`, `memory/`, `file/`,
and `threads/` paths.

### SQLite

```powershell
dbtools --driver sqlite schema apply `
  --plugin C:/sdk/plugins/turbodb_driver_sqlite.dll `
  --database .\app.db `
  --file .\bootstrap.sqlite.sql
```

### PostgreSQL

Connection information can be provided through a caller-selected environment variable so credentials do not need to appear in ordinary command-line arguments:

```powershell
$env:APP_PG_CONNINFO = 'host=127.0.0.1 dbname=app user=app'

dbtools --driver pg schema apply `
  --plugin C:/sdk/plugins/turbodb_driver_postgresql.dll `
  --file .\bootstrap.postgresql.sql `
  --conninfo-env APP_PG_CONNINFO
```

Without `--conninfo-env`, libpq's standard environment, service, and `.pgpass` behavior applies.

Use `--driver drivers/mysql` for MySQL. Plugin paths must be absolute; omit `--plugin`
only when `TURBODB_SQLITE_PLUGIN`, `TURBODB_POSTGRESQL_PLUGIN`, or
`TURBODB_MYSQL_PLUGIN` supplies the selected module path. See
[dbtools usage and deployment](dbtools/readme.md) for MySQL connection settings.

The default SQL script limit is 16 MiB and can be changed explicitly with `--max-script-bytes`. SQLite also supports `--busy-timeout-ms`, defaulting to 5000 ms.

Input files must be non-empty, fully readable, and contain no embedded NUL.

Transaction boundaries belong to the SQL file itself:

```sql
BEGIN;
-- schema statements
COMMIT;
```

SQLite executes the file through one `sqlite3_exec()`. PostgreSQL uses one libpq simple-query sequence and releases all `PGresult` values.

### Exit codes

| Code | Meaning |
| ---: | --- |
| 0 | success / help |
| 2 | argument error |
| 3 | file error |
| 4 | connection error |
| 5 | SQL error |
| 6 | configured limit exceeded |
| 7 | unsupported operation |
| 8 | out of memory |
| 70 | internal error |

The standalone DDL tools intentionally do **not** link the broader ORM/CFlow/binding stack when it is not required. This preserves a small and auditable runtime closure.

See [driver-data-tools.md](docs/architecture/driver-data-tools.md) for the detailed design boundary.

## Build and package model

Slate installs binaries in `bin/`, link libraries in `lib/`, driver modules
in `plugins/` and public headers in `include/`. On Windows, Studio also
receives the three driver DLLs beside its executable for default connections.
Existing consumers can load the drivers from `lib/turbodb/drivers/`.
Windows consumers that deploy DLLs manually should place the selected SDK
runtime dependencies beside their executable. The ORM requires DataBind and
the PostgreSQL driver also requires CNet and libpq.
Consumers can import `share/slate/<target>/pkg.json` through a Slate
`provider.path` and link `turbo_orm`, `orm_cpp`, `tedis`, `sqlparser` or
`turbodb_mysql`. The exports record cross-SDK dependencies by package name
and exact version with `install.packageDeps`. Declare the corresponding
Salts and CMeta packages under their published names. Slate uses those
packages to stage their runtime libraries. The dev component also includes
pkg-config metadata.

The project uses one build graph for local development and all eleven release profiles.
Module-local Slate tasks own generated sources, test fixtures and install inputs.
To roll back the build migration, restore the preceding build manifests and CI
workflow together and use their matching SDKs in a separate build directory.

## Design principles

- **Database semantics stay in TurboDB.** Salts provides systems primitives, not database policy.
- **No hidden fallback.** A failed database/provider path does not silently change storage engines.
- **Bounded async state.** Runtime-facing operations make waiting, cancellation, ownership, and terminal state explicit.
- **Provider-neutral upper layers.** Higher-level systems should depend on stable TurboDB contracts rather than raw driver/runtime state.
- **Narrow dependency closure.** Tools that do not need CFlow, ORM, binding, or parser layers should not link them.
- **Exact data representation matters.** Integer ranges, durable indexes, database value domains, and replay identity are preserved intentionally.

## Relationship to higher layers

TurboDB can provide durable storage to systems such as [TurboFlow](https://github.com/qigao/turbo-flow), but those systems own workflow/inbox/execution policy. TurboDB owns storage behavior and durable database-facing contracts.

This boundary is intentional:

```text
TurboFlow / applications
        ↓
stable TurboDB provider/API boundary
        ↓
TurboDB storage semantics
        ↓
native database driver
```

Raw driver state should not leak upward as application runtime identity.

---

**Salts provides the typed systems foundation. TurboDB provides the storage semantics.**

The 0.1.8 candidate qualifies the existing real MySQL TLS dynamic-result test
using the released CMeta 0.1.12 monotonic delayed Owner Scheduler and matched
SaltsUtils 0.1.11. No virtual clock in this production-owner test. Reuse the
existing SDK restore and test targets; the new dependency set must pass the
full native CI before release.

TurboDB 0.1.9 candidate (#239) corrects the TEDIS sequential Publisher
handoff for direct native waitable consumers. The next operation is staged
until the existing CFlow ACK fence; runtime capacity follows the Actor's
prepare/release ownership, not early VALUE encoding. No public API changes
or automatic retries. CMeta 0.1.12, SaltsUtils 0.1.11, Base 0.1.11, CNet
0.1.22 and cache 0.1.9 remain unchanged. The existing pool test uses actual
WAIT wake edges and one runtime credit. Downstream qigao/turbowasm#469
must requalify against the published SDK to confirm CI #967 is resolved.

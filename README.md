# TurboDB

**Typed and bounded database/storage infrastructure for the Salts ecosystem.**

TurboDB provides C database components, C++ header-only wrappers, native-driver database tooling, Redis integrations, and typed ORM capabilities. It uses the released SaltsBase, CMeta, SaltsUtils, and CNet SDKs as its systems foundation while keeping storage semantics, drivers, durability behavior, and database-specific contracts owned by TurboDB.

**Tags:** C11 · C++17 · database · storage · ORM · Redis · SQLite · PostgreSQL · durability · async-io

The root `project(TurboDB)` owns the CMake build. SQLParser, drivers, ORM,
Studio and dbtools are modules assembled with `add_subdirectory()`. Configure,
build, test and install through the repository's root presets; modules do not
provide standalone CMake projects or separate package-version entry points.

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
| ORM | Optional database-facing object/record mapping |
| Redis | Redis-native primitives and durable/ordered adapter support |
| sqlparser | MySQL/SQLite syntax parsing and AST |
| SQLite | Native driver support and standalone schema application |
| PostgreSQL | Native driver support and standalone schema application |
| dbtools | Explicit standalone database tools |
| C++ wrappers | Header-only convenience APIs over C components where applicable |

Build options keep these areas independently selectable.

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

Modules are assembled unconditionally; Windows also builds TurboDB Studio.
TidesDB has been removed. The remaining `tidessql/` sources are archived and
are outside the build, installation, and exported package. Module switches
(`TURBODB_BUILD_*`) have been removed. Tests use `BUILD_TESTS`, benchmarks use
`BUILD_BENCHMARK`, and examples use `BUILD_EXAMPLE`.

`CMakeUserPresets.json` owns configure/build/test/install entry points and
parent-environment SDK roots. Hidden definitions in `CMakePresets.json` and
`presets/` supply compiler and platform profiles. Use CMake 3.27+, Ninja,
Python 3.12+, PowerShell 7, Git, and an authenticated GitHub CLI.
Windows MSVC also needs Visual Studio C++ tools. Windows architecture tests
require Visual Studio's `dumpbin`, including llvm-mingw builds; run CTest through
`cmake/WithVs.cmd` with `VSDEVCMD_BAT` set. Studio uses the OpenWTL 0.1.2
release source archive for ATL and WTL. CMake downloads it into the build tree
and verifies the SHA-256 pinned in `app/CMakeLists.txt` before configuration.

#### Protocol benchmarks

Redis reserves its command's `tstr` capacity once and formats framing directly
into it, publishing the length only after the complete frame is written. RESP
scanning borrows counted `vstr` ranges; reply strings still own their copies.
MySQL parameter lowering uses `simd.h` for complete 16-byte code blocks and
`vstr` scans for quoted/comment spans. Short spans finish before vector setup;
all loads are bounded, and overlapping in-place output remains supported.

After restoring the SDK environment and entering the MSVC developer environment:

```powershell
cmake --preset msvc-benchmark-user
cmake --build --preset msvc-benchmark-user
ctest --preset msvc-benchmark-user -L benchmark -V
```

`BUILD_BENCHMARK` owns these targets independently of `BUILD_TESTS`. Their sources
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
The current set is [vcpkg-cache 0.1.9](https://github.com/qigao/vcpkg-cache/releases/tag/v0.1.9),
[SaltsBase 0.1.11](https://github.com/qigao/salts-base/releases/tag/v0.1.11),
[CMeta 0.1.12](https://github.com/qigao/cmeta/releases/tag/v0.1.12),
[SaltsUtils 0.1.11](https://github.com/qigao/salts-utils/releases/tag/v0.1.11), and
[CNet 0.1.22](https://github.com/qigao/salts-cnet/releases/tag/v0.1.22).
`.env.example` lists the version variables and SDK roots. PR and push CI
use the pinned versions in `ci.yml`; manual dispatch can explicitly select a
matched release set. The infrastructure checkout must
match the selected release. Upgrades use separate versioned SDK directories.

Select `SALTS_BASE_ROOT`, `CMETA_ROOT`, `SALTS_UTILS_ROOT`, `SALTS_CNET_ROOT`,
`VCPKG_INSTALLED_DIR`, `TURBODB_RE2C_ROOT`, and `LEMON_ROOT` in the loaded parent
environment or local `.env`. CMake requires the exact selected SDK versions at
those roots; it does not select versions, restore SDKs or search for a replacement.
Before selecting a new SDK root, verify the public release manifest, producer CI,
platform/compiler, archive size and SHA-256. Preserve the original SDK archive.
The shared vcpkg-cache `resolve-release` and `locked` operations restore the
selected preinstalled archive. Prepare TurboDB's complete vcpkg manifest before
configuration on every platform; the shared warm-up archive omits
libpq on macOS/Android and Studio's Scintilla/Lexilla on Windows.
CMake consumes the prepared triplet through
`CMAKE_PREFIX_PATH`, as in TurboScript and http-services. Configuration does not
run vcpkg or generate compiler toolchains; missing dependencies fail discovery.
The generator packages are Re2c 4.6.7 and Lemon 1.0.0 from that same cache release.
Lemon's executable and `share/lemon/lempar.c` must come from the same host package.

SaltsCNet 0.1.12 renamed its CMake package from `SaltsCore` to `SaltsCNet`;
its public targets remain `Salts::CNet` and `Salts::Crypto`. Select it through
`SALTS_CNET_VERSION` and `SALTS_CNET_ROOT`. SaltsUtils 0.1.5 was built against
Base 0.1.8 with CMeta 0.1.6 source; CMeta 0.1.7 provides the matching Base 0.1.8
binary composition without changing its public ABI. Rebuild TurboDB and its
plugins with this set. Rollback requires selecting the previous complete SDK
set and its matching package configuration, then configuring with `--fresh`.

CNet 0.1.13 ships `Salts::Crypto` as a shared library. Distribute its matching
runtime with CNet (`salts_crypto.dll` on Windows). Its exported CMake interface
does not expose GmSSL or libecc targets or native backend symbols.

MySQL uses the public SHA-1 digest and secret-clear APIs from
`<crypto/symmetric.h>`, available in the selected CNet 0.1.15 SDK. Its existing
native-password and caching-SHA2 wire algorithms remain unchanged. Keep the
version and root selected explicitly in `.env` or the parent environment;
no direct GmSSL dependency or older-SDK fallback is used.
The API compatibility minimum is CNet 0.1.14; selecting an older SDK fails
during configuration. This minimum does not select or override the environment's
exact SDK version. After changing `.env`, reload both `SALTS_CNET_VERSION` and
`SALTS_CNET_ROOT` into the parent environment before configuring with `--fresh`.

Copy `.env.example` to `.env`, set the SDK paths for your machine and selected
preset, and load the build settings into the parent environment. For Windows
MSVC, run these commands in that same PowerShell session:

```powershell
./cmake/WithVs.cmd cmake --fresh --preset msvc-release-user
./cmake/WithVs.cmd cmake --build --preset msvc-release-user
./cmake/WithVs.cmd ctest --preset msvc-release-user -LE e2e
./cmake/WithVs.cmd cmake --build --preset install-msvc-release-user
```

CMake never loads `.env` implicitly. GitHub authentication comes from the active
`gh` login or parent token environment. Use `--fresh` when changing SDKs or
toolchains. Runtime startup uses the preset `PATH`/`LD_LIBRARY_PATH`.
Windows absolute-path plugins restrict dependency discovery to their directory,
the application directory, System32 and explicitly registered directories.
Deploy the matching CNet/Crypto runtime DLLs to a trusted directory before
loading MySQL plugins; a plain PATH entry alone does not admit plugin dependencies.

Linux Clang uses `llvm-native-release-user`; Linux GCC uses `gcc-release-user`.
Windows llvm-mingw uses `llvm-mingw-x64-release-user` with its
matching compiler environment. As in TurboScript, its local `.env` only supplies
`LLVM_MINGW_ROOT`; presets select the compiler executables and target.
After loading the SDK roots and compiler root into the parent environment,
`cmake --preset llvm-mingw-x64-release-user --fresh` works directly, without
rerunning restoration. CMake does not load `QigaoVcpkgToolchain.cmake` or require
`LLVM_MINGW_*TOOLCHAIN_FILE` variables. Compiler files needed while preparing
vcpkg ports remain internal to dependency preparation.
Android uses `android-arm64-release-user` and a matching target SDK plus native
host generator packages; its tests need a device runner.
CNet 0.1.13 includes the native Linux ARM64 SDK. Its producer CI runs the
complete native CTest suite on `ubuntu-24.04-arm` before publication.

CI builds the complete configured graph. The Linux x64 production job also runs
the existing `orm_mysql_driver_live` CTest against a disposable verified-TLS MySQL
service. Other external database tests retain the `e2e` label; run them with
`ctest --preset <profile> -L e2e` after providing their database environment.
`-LE e2e` selects local tests.

TurboDB 0.1.8 retains the nontransactional dynamic async ORM result materialization introduced in 0.1.7
(`orm_query_start_async_result`, `orm_async_result_progress`,
`orm_async_result_close`). It shares the bounded synchronous result accumulator
and existing native cursor/WAIT contract, without reconstructing a CMeta row
shape or retrying a failed query. A completed snapshot is transferred only after
checked native disposal; close is a control-plane operation that may block.
See [async query ownership](orm/stream-async.md).

The shared [SDK matrix](.github/ci/sdk-matrix.json) defines seven production
qualifications matching the CNet 0.1.22 published SDK set: Linux Clang x64/ARM64,
macOS Clang ARM64, Windows LLVM-MinGW x64/ARM64, and Android x64/ARM64.
The five desktop profiles run formal CTest after the full build; Android
profiles cross-build, install, and verify every installed shared library's ELF
LOAD alignment is at least 16 KiB. Android device execution and live database
E2E beyond the Linux x64 MySQL gate remain separate validation requirements.

The previous 0.1.5 release also qualified GCC, MSVC, ASan+UBSan and TSan SDK
variants. Those six variants are not qualified or published by this release:
CNet 0.1.22 does not publish matching archives. Existing local build/test
presets are retained for explicitly matched SDK sets, not as an implicit
fallback to earlier releases or an uninstrumented sanitizer dependency.
See #231 for restoring the additional qualification profiles when coherent
upstream inputs are available.

[`ci.yml`](.github/workflows/ci.yml) is the single workflow for PRs, master
pushes and manual dispatch, including build and workflow changes. Windows
Studio and its editor ABI checks belong to the same matrix. Successful jobs
upload SDK TARs with provenance, Studio binaries and formal test reports as CI
artifacts. Compiler names are explicit in archive profiles; the current release publishes
only the seven matching configurations. Release publication
is manual; CI does not create tags, GitHub Releases or package feed uploads.

Clang sanitizer builds resolve runtime hooks from the final test/application
executable, so instrumented ORM DSOs omit `-z defs`. Production Linux builds
retain strict DSO closure and the private CSTL symbol audit. The MySQL module
continues to hide its static dependency symbols in both modes. See
[Clang's sanitizer linking guidance](https://clang.llvm.org/docs/AddressSanitizer.html#usage).

Preparation verifies selected releases against their public manifests, producer
CI, source trees, archive sizes and digests, then distributes the same SDK and
compiler inputs to every runner. Shared vcpkg-cache tooling bootstraps its
pinned vcpkg tool on each runner and installs this repository's complete
manifest before product configuration; its normal port-source downloads are
separate from restoring SDK archives. Product CMake still consumes the selected
prefix without a vcpkg toolchain. SDK TARs contain TurboDB's own installation;
consumers select the four upstream SDK roots and prepared vcpkg prefix recorded
in their provenance, rather than relying on a bundled runtime closure.

Keep local SDK versions synchronized with `.env.example` and the pinned
workflow inputs. Updating settings does not replace SDK inputs already selected
by a running workflow; start a new complete workflow run rather than reusing
prepared artifacts from a different dependency composition.

Rebuild TurboDB, consumers, and driver plugins together for the split SDK ABI.
`Salts::Core` comes from SaltsBase; `CMeta::CMeta`, `CMeta::CFlow`, `CMeta::CSTL`,
and `CMeta::Plugin` come from CMeta; DataBind comes from SaltsUtils; CNet and
Crypto come from the CNet SDK. Native headers use `core/`, `memory/`, `file/`,
and `threads/` paths. The migration adds no compatibility aliases and does not
change database file formats.

### SQLite

```powershell
dbtools --driver sqlite schema apply `
  --plugin C:/sdk/lib/turbodb/drivers/turbodb_driver_sqlite.dll `
  --database .\app.db `
  --file .\bootstrap.sqlite.sql
```

### PostgreSQL

Connection information can be provided through a caller-selected environment variable so credentials do not need to appear in ordinary command-line arguments:

```powershell
$env:APP_PG_CONNINFO = 'host=127.0.0.1 dbname=app user=app'

dbtools --driver pg schema apply `
  --plugin C:/sdk/lib/turbodb/drivers/turbodb_driver_postgresql.dll `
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

TurboDB consumes exact released SDK versions selected through the environment.
Its exported package discovers `SaltsBase`, `CMeta`, `SaltsUtils`, and `SaltsCNet`
from explicit roots while retaining the public `TurboDB::*` and `Orm::*` targets.
The packaged manifest records producer versions and the Base runtime SONAME.

CMeta owns reflection, Plugin, CFlow, and CSTL. SaltsBase owns native systems
primitives; SaltsUtils owns Schema, IDL, and DataBind; CNet owns networking and
crypto. TurboDB owns database-domain semantics on those contracts.

### Build with Slate

Use Slate 0.1.14 or later, Ninja, CMake for the existing build helpers, and
`pkgconf` on `PATH`. Restore the pinned SDKs and host tools above, then set the
roots in your `.env` using [.env.example](.env.example). Slate reads these
values directly. `TURBODB_RE2C_ROOT` selects the project's re2c package. CMake
CI also accepts `RE2C_ROOT`.

```sh
slate doctor --preset release
slate build --preset release
slate test --preset tests --list
slate test --preset tests --label local
slate test --preset benchmarks --label benchmark
slate install --preset release --prefix build/slate-stage
```

The [Slate project](slate.json) exposes the SQL parser, drivers, ORM, dbtools,
Studio on Windows, and their tests and examples in the VS Code Slate tree.
Select `tests` or `tests-msvc` to include test builds. The `e2e` label selects
the existing live database suites, which require their database environment.

Use `release-msvc`, `debug-msvc`, or `tests-msvc` with the matching
`TURBODB_MSVC_*` roots. These presets use `x64-windows` independently of
LLVM-MinGW. The MSVC debug presets emit symbols and disable optimization
while using the release CRT to match the published SDKs. Both Windows
toolchains require the target-ABI Scintilla and Lexilla ports for Studio.

Slate installs artifacts and headers in its native layout. The release
SDK's CMake package exports continue to be produced by the CMake install
presets.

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

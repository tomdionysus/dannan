# Contributing to Dannan

Everyone taking part follows the [Code of Conduct](CODE_OF_CONDUCT.md).

## Read first

`TODO/ACTIVE.md` is the plan, `TODO/DECISIONS.md` the decisions that govern it and
`TODO/COMPLETED.md` the record; `TODO/README.md` says which dated notes still govern work. Dannan is
the core layer of a stack of projects with one set of conventions: it forms the
soft cluster and keeps it formed, and [`docs/rules.md`](docs/rules.md) states the rules every
landing is gated on; the
README's "The stack" lists them, with [Dagda](https://github.com/tomdionysus/dagda)
the store and [Lugh](https://github.com/tomdionysus/lugh) the directory. Dagda's
`TODO/2026-11-03-stack.md` says what each owns. Every project uses Dannan as its
core layer, and no code is duplicated between them (the maintainer,
2026-11-03). [Macha](https://github.com/tomdionysus/macha) was the first
customer and runs on Dannan and Dagda. Dannan is written from the design, never
transcribed from Macha, and has its own wire, versioned from 1.

The four laws and five disciplines (`docs/principles-and-laws.md`, the stack's laws in
Dannan's own words for its core layer, with the stack's numbering) govern every change here,
cited by number. A change that touches
scheduling, admission, priority, retry or recovery says which law it serves and
which discipline it follows.

## Branches

- `main` is the last stable state. Nothing is committed to it directly; stable
  states reach it by merging `develop`.
- `develop` is where work happens.
- Work that needs isolation branches off `develop` as `feature/<short-name>` and
  merges back into `develop`.

## Tags and releases

- Tags are exactly `x.y.z` semver: annotated, no `v` prefix, no suffix, cut from
  `main`.
- The tag, the CMake `project(... VERSION ...)` and `--version` are the same
  number, and the library's package in `debian/control` is `libdannan` and its
  major.minor (`docs/packaging.md`).
- A patch release keeps the ABI: CI's `abi` step compares the library with the
  minor's last release and fails on an incompatible change. A change that breaks
  it waits for the next minor release (the maintainer, 2026-11-13).
- The version commit also adds the release to `CHANGELOG.md`, newest first: what
  changed for the library's users, never the gates or how it was made.

## Commits

- Subjects are short imperative prose. No emoji, no ticket prefixes.
- Keep unrelated changes in separate commits: a move, a rename, a fix and a feature
  are four commits. A commit that moves files does not change their content.
- A commit message ends with its last line of prose. No tool attribution trailers.

## Building and testing

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DDANNAN_BUILD_TESTING=ON \
  -DDANNAN_WARNINGS_AS_ERRORS=ON
cmake --build build -j8
./build/dannan_tests
```

`char` is signed on x86-64 Linux and on every Mac, and unsigned on arm64 Linux. A name or a payload is
`uint8_t`, and is compared as bytes: never a `char` of a `std::string` with a `uint8_t`. A gate run on arm64
runs the whole suite once more, configured with `-DCMAKE_CXX_FLAGS=-fsigned-char`.

Every fuzz target also runs in `dannan_tests` (`Fuzz.*`: seeds, mutations and
noise, the same inputs every run). `-DDANNAN_BUILD_FUZZING=ON` builds each
target file as its own binary, `build/dannan_fuzz_<target>`: a libFuzzer
fuzzer under a clang that has libFuzzer, otherwise a replay driver over files
(`build/dannan_fuzz_records corpus/`).

Where the dependencies are not on the default path, the README says what to pass.
Run the test binaries rather than `ctest`. Hosted CI (`.github/workflows/ci.yml`) runs each step of
`tools/ci.sh` on Debian 13, as the nodes have it, on x86-64 and arm64: the
header and format check, release builds with g++ and clang, ASan with UBSan,
TSan, the installed package's consumer, coverage to Codecov, and the Debian
packages, linted. CodeQL analyses each push to `main`, and weekly. Any step runs the same in a
`debian:trixie` container: `tools/ci.sh <step>`. A container started at a raised
niceness needs `--cap-add SYS_NICE --userns=host`, or the deb step's suite fails on
`Command.ItRunsAtItsNiceValue`: lowering a niceness takes that capability, and the
kernel looks for it in the host's user namespace, which a Docker that remaps the
container's root does not give. Locally, sanitizers run before
a release, or to hunt a bug that cannot be pinned any other way. The compose bed proves level 0 through real NATs, once over a
cluster key and once over certificates alone with a revocation: configure with
`-DDANNAN_BUILD_COMPOSE_TESTS=ON`, then run `./build/dannan_compose_tests`
with Docker running (`DANNAN_COMPOSE_KEEP=1` leaves the bed up,
`DANNAN_COMPOSE_NO_BUILD=1` reuses the image). It is run by hand, never in
the per-commit gate.

Write tests from the design, the laws and the function inventory, not from the
current behaviour.

## Dependencies

Boost 1.92.0, headers only, from the stack's package `dannan-boost1.92-dev`
(Asio, Beast and Boost.JSON), OpenSSL and yaml-cpp (the settings reader, `dannan/config`;
the maintainer, 2026-11-04: lifted from Lugh's, so every node binary in the stack reads
its configuration one way), plus GoogleTest for the test build. Prefer writing
something by hand over adding a library, and say so if a dependency really is
the right call.

## Layout

One layout for all three projects (the maintainer, 2026-11-03: "identical styles,
conventions, and layouts"). For a project `<p>` (`dannan`, `dagda`, `lugh`):

```
CMakeLists.txt               the project, options <P>_BUILD_TESTING,
                             <P>_BUILD_FUZZING, <P>_WARNINGS_AS_ERRORS;
                             no presets
<p>/CMakeLists.txt           the library target <p>
<p>/include/<p>/             the public headers a consumer includes as
                             "<p>/x.h"
<p>/<subsystem>/x.h, x.cpp   everything else, header and source side by side,
                             included as "<p>/<subsystem>/x.h"
<p>/contract/                interfaces with declared waits and thread safety
<p>/test/                    GoogleTest: <subsystem>_<thing>_test.cpp, flat,
                             one binary <p>_tests; fixtures in
                             <p>/test/fixtures/ (header-only); anything
                             loaded at test time (plugins) in its own
                             directory beside them
<p>/fuzz/                    libFuzzer targets, <format>_fuzz.cpp, one per
                             parser of untrusted bytes, built only with
                             <P>_BUILD_FUZZING and clang
tools/                       executables, <p>_<tool>.cpp building <p>-<tool>
test/compose/                multi-node beds (Docker), run by hand
docs/                        how it works
TODO/ACTIVE.md, DECISIONS.md, COMPLETED.md  the plan, its decisions and the record
CLAUDE.md, CONTRIBUTING.md   the rules (CLAUDE.md is gitignored globally)
```

A file pair holds one component: a class and what serves only it. Names are
`snake_case` files, `PascalCase` types, `_member`s, namespaces
`<p>::<subsystem>`.

## Shared code

What more than one project needs lives once, in the lowest project that
needs it, and the others link it: Dannan's crypto primitives
(`identity/crypto.h`), durable files (`identity/durable_file.h`), the byte
codec (`net/codec.h`), the thread-safety contract and time sources
(`contract/`), logging (`status/log.h`, a logger from `Context::logger`) and
the Status surface. A project that finds itself writing something another has
asks that project's session to add it there instead.

## Errors

An operation that could not happen throws (`std::invalid_argument` for a
caller's mistake, `std::runtime_error` or a named subclass such as
`net::DecodeError` for bytes or a system that refused). An operation that
happened returns its result, and one that happened on more than one node
returns its evidence (who answered, what failed and why), never a bare
boolean. A read that finds nothing succeeds with an empty value.

## Style

- Formatting is `.clang-format` (Google base, 160 columns): run `clang-format -i`
  on the files you changed. Two-space indent, `#pragma once`, braces on the same
  line, headers `.h`.
- `snake_case` for functions, methods, variables and files; `PascalCase` for
  types; private and protected members prefixed with `_`. Namespaces are
  `<project>::<subsystem>`.
- Every source file starts with the Dannan header block (`CLAUDE.md` has it).
- No emoji anywhere.
- Dependency injection over globals; the only process global is the io context.
- Each component logs through its own scoped logger.
- Thread-safety annotations on every guarded member; contracts declare their waits
  and thread safety beside each operation.
- Comments are sparse and explain intent, not mechanics.

## Plan

`TODO/ACTIVE.md` is the plan, `TODO/DECISIONS.md` the decisions (a new one goes at its top,
with its date, who ruled and the reason) and `TODO/COMPLETED.md` the record. Move items
across as they land.

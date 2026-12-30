# Building Dannan

## From source

Dannan needs a C++20 compiler, CMake 3.24 or later, Boost 1.92.0 exactly (headers
only: Asio, Beast and Boost.JSON's source), OpenSSL 3.5 or later, yaml-cpp and zlib; GoogleTest
for the tests. The stack's Boost is the package `dannan-boost1.92-dev`
([dannan-boost](https://github.com/tomdionysus/dannan-boost)), which installs it under
`/opt/dannan/boost-1.92.0`, beside Debian's own Boost; the build and Dannan's installed
CMake configuration look there after `Boost_ROOT` and `CMAKE_PREFIX_PATH`.
`tools/ci.sh boost` installs it from its tag.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DDANNAN_BUILD_TESTING=ON
cmake --build build -j8
./build/dannan_tests
```

| Option | Default | What it does |
|---|---|---|
| `DANNAN_BUILD_TESTING` | OFF | Builds `dannan_tests` (GoogleTest). |
| `DANNAN_BUILD_TOOLS` | ON | Builds the tools: `dannan-node`, `dannan-ca`, `dannan-custody`, `dannan-bench`, `dannan-import-macha`, `dannan-version`. Off for a project that fetches Dannan for the library alone. |
| `DANNAN_BUILD_FUZZING` | OFF | Builds each fuzz target as its own binary: under a compiler with libFuzzer, with every Dannan target instrumented. See below. |
| `DANNAN_WARNINGS_AS_ERRORS` | OFF | Treats warnings as errors. |
| `DANNAN_SANITIZE` | empty | `address` (ASan with UBSan) or `thread` (TSan): instruments every target Dannan builds. See below. |

## Sanitizers: `DANNAN_SANITIZE`

A sanitizer build of anything in the stack builds every stack library it links from
source, instrumented the same way. A gate that links an uninstrumented Dannan checks
only the layer above it: it misses races and memory errors inside Dannan and across
the boundary, and TSan can report falsely at that boundary. Never link the Debian
package, or a plain build, into a sanitizer build.

`DANNAN_SANITIZE` is the one switch:

- `address`: `-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined`
- `thread`: `-fsanitize=thread -fno-omit-frame-pointer`

It applies to every target Dannan builds (the library, `dannan::testing`,
`dannan::sim_checkers`, the tools and the tests) and to nothing of the consumer's own.
`dannan::dannan` carries the flags to whatever links it in the build tree, so the
consumer's executable links the sanitizer's runtime. An installed package never
carries them.

A project that fetches Dannan sets it before the fetch, from its own option:

```cmake
set(DANNAN_SANITIZE address)   # or thread; a plain variable wins over the cache entry (CMP0126)
FetchContent_Declare(dannan GIT_REPOSITORY https://github.com/tomdionysus/dannan.git GIT_TAG 0.15.0)
FetchContent_MakeAvailable(dannan)
```

or on its command line, `-DDANNAN_SANITIZE=thread`. A project's own targets take its
own flags as before. Dagda honours the same option for its targets and passes it to
the Dannan it fetches.

To check that a build is instrumented, look for the runtime's symbols among the
library's undefined ones:

```
nm -D --undefined-only build/dannan/libdannan.so.0.15.0 | grep -c __asan_    # or __tsan_
```

`tools/ci.sh asan` and `tools/ci.sh tsan` build through `DANNAN_SANITIZE` and make
this check before they run the suite.

Hosted CI runs `tools/ci.sh asan` as two jobs for each arch: `DANNAN_SHARD=1/2` and
`DANNAN_SHARD=2/2`. Each runs its part of the suite by GoogleTest's own sharding, under the
same 60-minute limit, and ends with a line of the form `asan shard 1/2: <ran> of the suite's <all>
tests`. The two parts' counts add up to the whole suite's. Without `DANNAN_SHARD` the step runs
the whole suite.

## A value used after it was moved: `tools/ci.sh tidy`

Runs clang-tidy's `bugprone-use-after-move` over every source, and no other check. The order of a
call's arguments is the compiler's, and g++ differs between x86-64 and arm64, so a value moved in
one argument and read in another can pass every test on one of them. A hit fails the step. It is
mended by putting the move and the use on plainly separate paths, never by a suppression. Needs
clang and clang-tidy.

## Fuzzing: `DANNAN_BUILD_FUZZING`

Under a compiler with libFuzzer (clang), the option builds every Dannan target, the
library included, with
`-fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined`,
and each `dannan_fuzz_<target>` links libFuzzer's main with `-fsanitize=fuzzer`. The
fuzzer steers by the parsers' own branches, not only the few lines of each target, and
a bad read inside a parser stops the run with ASan's report. Until 0.16.0 only the fuzz
binaries were instrumented. Name clang as the C compiler too: under GCC as C the C targets
(the vendored SHA-1) build uninstrumented, and CMake says so. `DANNAN_SANITIZE=thread` cannot join it and is refused;
`address` is already part of it.

Under a compiler without libFuzzer (GCC), each target builds as a replay driver over
files, and the build is instrumented only as `DANNAN_SANITIZE` says.

```
cmake -S . -B build/fuzz -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DDANNAN_BUILD_FUZZING=ON
cmake --build build/fuzz --target dannan_fuzz_records
build/fuzz/dannan_fuzz_records -runs=100000 corpus/
```

Every TSan run, Dannan's or a dependant's, passes the stack's one list of suppressions
(`dannan/test/tsan-suppressions.txt`: Asio's internals, which any TSan build on Asio can
hit). `libdannan-dev` installs it, and CMake names its path as `DANNAN_TSAN_SUPPRESSIONS`,
whether Dannan was found installed or fetched:

```
TSAN_OPTIONS="suppressions=${DANNAN_TSAN_SUPPRESSIONS}" ./my_tests
```

A project adds a suppression here, not a list of its own.

# Dannan - The Distributed Substrate

[![Release](https://img.shields.io/github/v/tag/tomdionysus/dannan?sort=semver&label=release)](https://github.com/tomdionysus/dannan/tags)
[![CI](https://github.com/tomdionysus/dannan/actions/workflows/ci.yml/badge.svg)](https://github.com/tomdionysus/dannan/actions/workflows/ci.yml)
[![codecov](https://codecov.io/gh/tomdionysus/dannan/graph/badge.svg)](https://codecov.io/gh/tomdionysus/dannan)
[![CodeQL](https://github.com/tomdionysus/dannan/actions/workflows/codeql.yml/badge.svg)](https://github.com/tomdionysus/dannan/actions/workflows/codeql.yml)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)

Dannan is the core layer of the Tir stack, which is soft-cluster distributed
computing. It is a C++20 library whose job is to form a cluster out of any mix
of machines (home hardware and rented cloud, behind any NAT) and to keep it
formed: founding, joining, the agreed roster, liveness, reachability, the
return of a member that was away, placement, scheduling and identity. Nodes
come and go, for a while or for good, as normal operation; no node and no role
is special. It keeps only what a node needs to be one; the systems hosted on
it own their data. [`docs/rules.md`](docs/rules.md) states the rules it is
gated on.

[`docs/overview.md`](docs/overview.md) says why Dannan exists and what it does.
[`LLMS.yaml`](LLMS.yaml) is a map of the project for people, AI agents and other software.

## Install

On Debian 13 (x86-64 or arm64), from the tomcully.com apt repository:

```
sudo curl -fsSLo /etc/apt/sources.list.d/tomcully.sources https://tomcully.com/apt/tomcully.sources
sudo apt update
sudo apt install libdannan-dev    # the library, its headers and CMake package
sudo apt install dannan-tools     # dannan-admin, dannan-ca, dannan-custody, dannan-import-macha, dannan-operator, dannan-version
```

Elsewhere, build it (below) and install it:

```
cmake --install build --prefix /opt/dannan
```

A dependant's CI can build and install a release's packages in one step:
`tools/ci.sh install-debs <tag>`. [`docs/packaging.md`](docs/packaging.md)
covers the Debian packages.

## Use

### Link

In a project that hosts on Dannan, name the oldest patch it needs. A patch
release keeps the ABI, so any later patch of the same minor is accepted and
loads:

```cmake
find_package(dannan 0.15.0 CONFIG REQUIRED)
target_link_libraries(my_system PRIVATE dannan::dannan)
```

A project's tests can link `dannan::testing`: the fuzz harness (register targets,
run them through `dannan::fuzz::smoke` on every gate, or build a fuzz binary from two
lines) and the simulation's checkers.

### Host a system on a node

A hosted system is given a `dannan::Context`, which is the only way it
touches the network. A `dannan::Node` is one: configure it, register your
message types before it starts, start it, and call peers.

```cpp
#include <boost/asio/io_context.hpp>
#include <cstdio>
#include <memory>
#include <thread>

#include "dannan/config/config.h"
#include "dannan/crypto/algorithm.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/crypto/openssl/standard.h"
#include "dannan/identity/cluster_key.h"
#include "dannan/node.h"
#include "dannan/storage/file_system.h"

using namespace std::chrono_literals;

constexpr dannan::net::MessageType greet = dannan::net::message_type("my-system/greet");  // the name gives the number

int main() {
  boost::asio::io_context io;
  auto work = boost::asio::make_work_guard(io);
  std::thread runner([&] { io.run(); });

  // The root makes the ports: the clocks, the disk, the log, the environment and the crypto; nothing
  // below names them. StandardSuite is the stack's choice of algorithms, lent to the node as a Suite.
  const dannan::crypto::openssl::StandardSuite crypto;
  const dannan::contract::SteadyTimeSource steady;
  const dannan::contract::SystemWallClock wall;
  const dannan::contract::BootTimeSource boot;
  dannan::storage::PosixFileSystem files;
  const dannan::config::ProcessEnvironment environment;
  dannan::status::ConsoleSink log(wall);
  const dannan::Ports ports{steady, wall, environment, files, log, crypto.suite(), boot};
  const dannan::crypto::openssl::EvpHash sha384(dannan::crypto::algorithm::sha384);
  const auto hkdf = std::make_shared<const dannan::crypto::openssl::EvpHkdf>(dannan::crypto::algorithm::sha384);

  dannan::NodeConfig config;
  config.state_path = "/var/lib/my-system/node";  // roster, node id, state lock
  config.key = dannan::identity::load_cluster_key(files, "/etc/my-system/cluster.key", sha384, hkdf,
                                                  dannan::identity::cluster_key_v2);
  config.advertise_host = "192.0.2.10";
  config.bootstrap = {{"192.0.2.11", 7437}};  // seeds, not masters

  dannan::Node node(io, ports, config);
  auto& context = node.context();

  // Answer greet on the CONTROL lane with the request's own payload.
  context.routes().add({"my-system/greet", dannan::net::Lanes::control, dannan::net::Frames::any, false},
                       [](const dannan::membership::NodeRecord&, dannan::sched::FrameType, const dannan::net::Message& request) {
                         return dannan::net::Handled::processed({dannan::net::message::ok, request.payload, {}});
                       });
  node.start();

  // Call every active peer; each answer is posted to the executor given.
  for (const auto& peer : context.nodes().active()) {
    if (peer.id == context.identity().id()) continue;
    context.routes().call(peer, greet, {'h', 'i'}, dannan::sched::FrameType::control, 2s, context.time().executor(),
                          [](dannan::net::CallOutcome outcome) {
                            if (!outcome.reply) std::fprintf(stderr, "no reply: %s\n", outcome.failure.c_str());
                          });
  }

  // ... run until asked to stop ...
  node.stop();
  work.reset();
  runner.join();
}
```

The rest of the Context is in `dannan/context.h`, written as a
specification: every operation states what it waits on and its thread
safety, every completion is posted to the executor the caller passed, and
no call waits without a deadline. Its nouns are `nodes()` (the roster,
adverts, placement), `routes()`, `channels()`, `identity()`, `budget()`,
`faults()`, `time()`, `telemetry()`, `status()`, `events()`,
`readiness()` and `threads()`.

### Run a node

`dannan-node` is a node with nothing above it but an echo. It is useful for
trying a cluster out and is what the test beds run. It reports what it sees
as one JSON object per line.

```
printf '%s' 'a long shared secret' > cluster.key
dannan-node --cluster-key cluster.key --cluster-state ./a --cluster-listen-port 7437 \
  --cluster-listen-advertise 192.0.2.10
dannan-node --cluster-key cluster.key --cluster-state ./b --cluster-listen-port 7437 \
  --cluster-listen-advertise 192.0.2.11 --cluster-bootstrap 192.0.2.10:7437 --echo-ms 2000
```

Every option can also come from a YAML file, with the flags winning over
it: `--config node.yaml`, or `$DANNAN_CONFIG`. A `secrets.yaml` beside
the file, in the same shape, wins over the file, and each option has a
`DANNAN_*` variable that wins over both. `--cluster-listen-port 7437` is
`cluster: {listen: {port: 7437}}` in the file and `DANNAN_CLUSTER_LISTEN_PORT`
in the environment. This is `dannan::config` (`dannan/config/config.h`), the
one settings reader every node binary in the stack shares, and the `cluster.*`
settings are every node binary's (`dannan/config/node_settings.h`), each under
its own project's prefix; [`docs/config.md`](docs/config.md) has its layers and
the naming rule every binary follows, and [`docs/running.md`](docs/running.md)
what bounds a node's memory. [`docs/upgrading.md`](docs/upgrading.md) has what a
cluster's upgrade takes.

### Run a cluster on certificates

`dannan-ca` is the cluster's certificate authority. It runs on an
operator's machine, never on a node, and its key is sealed under a
passphrase or a systemd credential.

```
export CA_PASS=... NODE_PASS=...
dannan-ca init --dir ./ca --name my-cluster --passphrase-env CA_PASS

dannan-node --cluster-state ./a --init-custody --cluster-custody-passphrase-env NODE_PASS
dannan-node --cluster-state ./a --show-identity --cluster-custody-passphrase-env NODE_PASS
#   {"id":"<node id>","public_key":"<hex>"}
dannan-ca issue --dir ./ca --passphrase-env CA_PASS \
  --node <node id> --public-key <hex> > ./a/node.pem

dannan-node --cluster-state ./a --cluster-custody-passphrase-env NODE_PASS \
  --cluster-identity-ca ./ca/ca.pem --cluster-identity-certificate ./a/node.pem \
  --cluster-identity-no-cluster-key ...
```

On a production node, `dannan-custody` makes custody under a systemd
credential, with the node stopped, and prints the new root once for
sealing; `show` proves the sealed credential opens it before the node is
started on it:

```
dannan-custody init --state /var/lib/node --credential dannan-root \
  | systemd-creds encrypt --name=dannan-root - /etc/credstore.encrypted/dannan-root
dannan-custody show --state /var/lib/node --credential dannan-root \
  --credentials-dir <where the credential is decrypted>
#   {"id":"<node id>","public_key":"<hex>"}
```

`dannan-custody ceiling` says how far ahead of the machine's clock a node's
stamps may already be. It only reads, needs no node stopped, and takes a state
directory of 0.9.0 or later: run it on every node before an upgrade to 0.15.0
(docs/guide/clocks.md).

To remove a node, revoke it and hand the revocation to any node; it
reaches the rest within one gossip round:

```
dannan-ca revoke --dir ./ca --passphrase-env CA_PASS --node <node id> \
  --reason "decommissioned" --out revocation.bin
dannan-node ... --cluster-identity-revocations revocation.bin
```

A service's TLS port can carry a certificate from the same CA, so that
the cluster's own clients need no outside CA. It names no node, so it
cannot join a cluster; revoke it by its serial alone:

```
dannan-ca issue-listener --dir ./ca --passphrase-env CA_PASS \
  --dns admin.example.net --ip 192.0.2.9 --out ./admin-tls
#   ./admin-tls/cert.pem, ./admin-tls/key.pem (0600); stderr says the serial
dannan-ca revoke --dir ./ca --passphrase-env CA_PASS --serial <serial> \
  --reason "key rotated" --out listener-revocation.bin
```

## Build from source

Dannan needs a C++20 compiler, CMake 3.24 or later, Boost 1.92.0 exactly (headers
only), OpenSSL 3.5 or later, yaml-cpp and zlib; GoogleTest for the tests. The stack's Boost is
the package `dannan-boost1.92-dev`
([dannan-boost](https://github.com/tomdionysus/dannan-boost)), installed under
`/opt/dannan/boost-1.92.0`, where the build finds it.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DDANNAN_BUILD_TESTING=ON
cmake --build build -j8
./build/dannan_tests
```

Pass `-DBoost_ROOT` for a Boost 1.92.0 elsewhere, and `-DCMAKE_PREFIX_PATH` where
OpenSSL is not on the default path (on macOS with MacPorts, for example
`-DBoost_ROOT=/opt/local/libexec/boost/1.92 -DCMAKE_PREFIX_PATH=/opt/local`). [`docs/building.md`](docs/building.md)
has every option, including `DANNAN_SANITIZE` for an instrumented build.

## The stack

Dannan is the bottom of a stack of projects, each its own library and
repository, written to the same conventions, with no code duplicated between
them: a piece needed by more than one lives in exactly one.

- [Dannan](https://github.com/tomdionysus/dannan): the network (reachability,
  routes, channels, membership, identity, agreement, placement, work classes,
  status).
- [Dagda](https://github.com/tomdionysus/dagda): the store (data domains,
  sealing, objects, heads, leases), a hosted system on Dannan.
- [Lugh](https://github.com/tomdionysus/lugh): the directory and sign-on.
- [Lir](https://github.com/tomdionysus/lir): a distributed, multimaster MQTT
  broker.
- [Louhi](https://github.com/tomdionysus/louhi): distributed compute.
- [Mimir](https://github.com/tomdionysus/mimir): a distributed key-value store
  speaking the Redis protocol.
- [Kvasir](https://github.com/tomdionysus/kvasir): a distributed SQL database
  speaking the MySQL protocol.
- [Macha](https://github.com/tomdionysus/macha): a media filesystem.
- [AthenaSIP](https://github.com/tomdionysus/athenasip): a SIP server.

Hosted systems never address one another. They exchange frames through
Dannan and, where they share state, share it through Dagda.

## Status

Version 0.15.0. The library, wire version 3, reachability, identity and
agreement are complete and tested. Within a minor the ABI is kept; interfaces
may change between minors while the hosted systems are built on them.

`CONTRIBUTING.md` has the conventions, the layout and how to run the test
suites, the fuzz targets and the Docker test bed. Everyone taking part follows
the [Code of Conduct](CODE_OF_CONDUCT.md).

## Licence

Copyright (C) 2026 Tom Cully. Licensed under the GNU GPLv3; see `LICENSE`.

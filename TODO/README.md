# TODO: what each file is

[`ACTIVE.md`](ACTIVE.md) is the plan, [`DECISIONS.md`](DECISIONS.md) the decisions that govern work, and
[`COMPLETED.md`](COMPLETED.md) the record. The dated notes are designs, reviews and inventories, each written at one moment.
This index says which of them still govern work. It was made on 2026-12-29 from each note's head and headings, the plan,
the record and the files present on develop (62d6ff8d); no note was checked against the code line by line.

A note's own head often still says "draft", "for review" or "nothing here is built", from the day it was written. Where
the head and this index differ, this index is the later reading. A note is not edited to follow the code: the code, its
comments and `docs/` are the description of what is built.

## Governs work not yet built

| Note | What it is |
|---|---|
| [`2026-12-26-cluster-design.md`](2026-12-26-cluster-design.md) | The cluster design, the master since 2026-12-26: build steps 0 to 9. Steps 1 to 3 and the first part of step 4 have landed; the rest of 4 and steps 5 to 9 are to build. |
| [`2026-12-25-cluster-model.md`](2026-12-25-cluster-model.md) | The record of the maintainer's rulings behind the cluster design, in thirty-one rounds. Read for why; the design is the master. |
| [`2026-11-02-dannan-plan.md`](2026-11-02-dannan-plan.md) | Dannan's first design. Its roadmap is mostly built; membership and founding are now the cluster design's. |
| [`2026-12-11-named-orders.md`](2026-12-11-named-orders.md) | The 134 named orders, accepted as the shape of the test work. Orders 78 and 114 and ten forced races have landed; the rest are to write. |
| [`2026-11-20-stack-plan.md`](2026-11-20-stack-plan.md) | The stack's items. Most shipped in 0.10.0 to 0.15.0; the plan names the items still open. |

## Built: the design of code as it is

Kept as the reasoning behind what was built. Each is in the code or released.

| Note | What it designed |
|---|---|
| [`2026-11-03-dannan-wire-v1.md`](2026-11-03-dannan-wire-v1.md) | The wire, from version 1. Later versions are in the code and `docs/`. |
| [`2026-11-04-identity.md`](2026-11-04-identity.md) | Node identity. Its key types were replaced by the crypto ports. |
| [`2026-11-04-macha-parity.md`](2026-11-04-macha-parity.md) | Nine parity items for Macha. |
| [`2026-11-05-first-cutover.md`](2026-11-05-first-cutover.md) | The first cutover's specification and rulings, built through 0.9.2. |
| [`2026-11-13-stack-needs.md`](2026-11-13-stack-needs.md) | The stack's asks P1 to P8: P1 to P6 and P8 landed in 0.6.0 to 0.8.0, P7 declined. |
| [`2026-11-14-p3-public-listener.md`](2026-11-14-p3-public-listener.md) | The public listener. |
| [`2026-11-14-p4-worker-pool.md`](2026-11-14-p4-worker-pool.md) | The worker pool and the class gate. |
| [`2026-11-15-agreement-design.md`](2026-11-15-agreement-design.md) | Agreement, shipped in 0.9.0. |
| [`2026-11-15-file-system-interface.md`](2026-11-15-file-system-interface.md) | The file system port. |
| [`2026-11-15-hlc-design.md`](2026-11-15-hlc-design.md) | The hybrid logical clock. |
| [`2026-11-15-p3-stream-connector.md`](2026-11-15-p3-stream-connector.md) | The stream connector. |
| [`2026-11-15-simulation-harness.md`](2026-11-15-simulation-harness.md) | The simulation harness. |
| [`2026-11-17-sim-transport-seam.md`](2026-11-17-sim-transport-seam.md) | The transport seam for simulation. |
| [`2026-11-23-node-program.md`](2026-11-23-node-program.md) | The node-program helper, 0.12.0. |
| [`2026-11-23-readiness-health.md`](2026-11-23-readiness-health.md) | Readiness and health, 0.12.0. |
| [`2026-11-29-atomic-commit.md`](2026-11-29-atomic-commit.md) | Atomic commit over several names. |
| [`2026-11-29-dns-client.md`](2026-11-29-dns-client.md) | The DNS client, 0.13.0. |
| [`2026-11-29-http-core.md`](2026-11-29-http-core.md) | The HTTP server and client, 0.13.0. |
| [`2026-11-29-register-layer.md`](2026-11-29-register-layer.md) | The register layer, 0.13.0, with what 0.15.0 changed. |
| [`2026-12-01-config-native.md`](2026-12-01-config-native.md) | Native config values. |
| [`2026-12-01-slow-peers.md`](2026-12-01-slow-peers.md) | The bound on a slow peer. |
| [`2026-12-06-crypto-ports.md`](2026-12-06-crypto-ports.md) | Crypto behind ports: all five steps released in 0.15.0. |
| [`2026-12-08-partition-presence.md`](2026-12-08-partition-presence.md) | The partition vote, released in 0.15.0. Membership is now the cluster design's (its 4.2), and the split majority is to be fixed (the maintainer, 2026-12-29). |
| [`2026-12-10-admission.md`](2026-12-10-admission.md) | Admission, 0.15.0. |
| [`2026-12-13-0.16.0-design.md`](2026-12-13-0.16.0-design.md) | The 0.16.0 design before the stop of 2026-12-25: its sections have landed on develop, unreleased. Its piece-register text was dropped. |
| [`2026-12-13-admin-kit-note.md`](2026-12-13-admin-kit-note.md) | The admin kit. |
| [`2026-12-13-d3-body-source.md`](2026-12-13-d3-body-source.md) | The HTTP body source (D3). |
| [`2026-12-15-d1-ranges.md`](2026-12-15-d1-ranges.md) | HTTP ranges (D1). |
| [`2026-12-15-d2-conditionals.md`](2026-12-15-d2-conditionals.md) | HTTP conditionals (D2). |
| [`2026-12-15-d5-compression.md`](2026-12-15-d5-compression.md) | HTTP compression (D5). |
| [`2026-12-15-d7-signed-urls.md`](2026-12-15-d7-signed-urls.md) | Signed URLs (D7). |
| [`2026-12-23-admin-password-sign-on.md`](2026-12-23-admin-password-sign-on.md) | The admin password sign-on. |

## Superseded: not to be built from

| Note | Replaced by |
|---|---|
| [`2026-11-02-macha-core-extraction-plan.md`](2026-11-02-macha-core-extraction-plan.md) | `2026-11-03-macha-extraction.md`, and the ruling of 2026-11-03 that Dannan is its own project. |
| [`2026-11-03-macha-extraction.md`](2026-11-03-macha-extraction.md) | The same ruling, which inverted it (its own head note says so). A port step still reads the seam it names, after that head note. |
| [`2026-12-13-piece-registers.md`](2026-12-13-piece-registers.md) | Dropped by the maintainer's ruling of 2026-12-15. No such code exists. |
| [`2026-12-24-placement.md`](2026-12-24-placement.md) | `2026-12-26-cluster-design.md`, after the stop of 2026-12-25. Its parts 0 and 1 were built before it. |

## Records: an audit, review, mapping or inventory of one moment

| Note | What it records |
|---|---|
| [`2026-11-03-macha-function-inventory.md`](2026-11-03-macha-function-inventory.md) | Macha's functions at its baseline. A step reads the rows it covers. |
| [`2026-11-03-macha-on-context-audit.md`](2026-11-03-macha-on-context-audit.md) | Macha's on-context calls; its rows are closed. |
| [`2026-11-05-macha-test-mapping.md`](2026-11-05-macha-test-mapping.md) | Macha's 152 test cases mapped onto Dannan's tests. |
| [`2026-11-06-dannan-capabilities.md`](2026-11-06-dannan-capabilities.md) | What Dannan could do at tag 0.5.2. |
| [`2026-11-14-p5-figures.md`](2026-11-14-p5-figures.md) | The measurements taken for P5. |
| [`2026-11-17-agreement-review.md`](2026-11-17-agreement-review.md) | The agreement design read against the CASPaxos paper; its resolutions are built. |
| [`2026-11-29-nanny-audit.md`](2026-11-29-nanny-audit.md) | The audit of nanny restrictions; its fixes are done. |
| [`2026-12-29-plan-archive.md`](2026-12-29-plan-archive.md) | The plan as it stood before it was cut down on 2026-12-29, word for word. Read to trace an item, never for direction. |

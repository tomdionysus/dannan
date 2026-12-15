# Capacity (i): values of any size, as piece registers (design note, 2026-12-13)

**Dropped (the maintainer, 2026-12-15) and not to be built:** Dannan orchestrates; it does not carry large data, and it
does not store it. Large values go in Dagda, and a transaction commits references to them. See Decisions in ACTIVE.md.
Kept as the record of the design.

## Why

An accept carries its values whole on the control lane (agree/wire.h max_value 256 MiB; net/routes.cpp:64). So a
value's size is bounded by every queue on the way, by the session's max_message_bytes (128 MiB), and by holding the
control lane for the length of one message. Mimir's 64 MiB failure was the old 16 MiB control queue; raising the queue
moved the wall, it did not remove it. A transaction's record holds every new value (agreement.cpp:2877, refused over
max_value), so the record bounds a transaction the same way.

## Shape

- **Layer.** In Agreement, at the proposer, so Registers, transact and Mimir's direct Agreement calls all get it.
  Acceptors and AcceptorStore do not change: a piece is an ordinary register under the reserved prefix
  (transaction.h:112), which hosted names already may not use.
- **Piece size.** `cluster.agree.piece`, default 4 MiB. A value at or under it is written as today, byte for byte.
- **A large value.** Split into pieces of the piece size. Each piece is a register named
  `0xFF 0x00 "dannan.piece/" + SHA-256(owner name, write id, index)`, in the slot that name hashes to (slot_of), so a
  large value spreads over the cluster's slots, not onto one set. The register itself holds a manifest: a mark no
  other value begins with (as the intent's), the total length, the piece size, the write id and each piece's
  SHA-256 over its bytes.
- **Write order.** The pieces first, each a plain change (absent to its bytes), in parallel up to a byte window.
  Then the manifest change, which is the commit point: before it nothing is visible, after it the whole value is.
  The manifest is proposed only once every piece has committed. A piece the proposer cannot commit fails the
  write with that piece's reason, and the manifest is never proposed.
- **Read.** A read that finds a manifest reads its pieces (each through the existing fetch path, max_piece 1 MiB at
  a time on the data lane) and checks each digest. A missing or wrong piece fails the read with its reason. It never
  returns a short or mixed value.
- **Overwrite and forget.** After the new manifest (or the forget) commits, the writer forgets the old manifest's
  pieces. That is best effort, and the sweep catches what it misses.
- **The sweep.** A piece names its owner and write id in its value header, so judging it costs one read of the
  owner's manifest. A piece older than the grace, whose owner's manifest does not name it, is forgotten. Each slot's
  serving set sweeps its own pieces, paged, on the injected clock. The grace is a setting, default 1 h.
- **The grace race.** A writer checks, on the stepped clock, that its first piece is younger than the grace just
  before proposing the manifest. If it is not, it rewrites the pieces under a new write id rather than commit a
  manifest whose pieces may already be swept. A transaction does the same before its decide.
- **Transactions.** A large value in transact() is written as pieces before the transaction begins. The intents
  and the record carry manifests, not values, so record_size stays bounded whatever the values weigh. Locks are
  batched by bytes as well as names. The parts limit rises from max_txn_parts 256 to the slot count. An aborted
  transaction's pieces are left to the sweep.
- **Repair and moves.** Pieces are ordinary registers, so transfer, catch_up and anti-entropy carry them with
  their slots. Nothing special is needed, and a test proves it.

## What does not change

Registers' and transact()'s signatures, AcceptorStore, the wire's existing messages, any value at or under the piece
size, and the slot count and replica limit.

## Tests (red first, each at a crash point, stepped clock)

1. A 64 MiB and a 600 MiB value commit, read back whole, are overwritten and are forgotten; the old pieces go.
2. A piece without a manifest (the writer stopped after the pieces) is invisible, then swept after the grace,
   and not before.
3. A manifest is never proposed for a missing piece: an injected piece refusal fails the write with its reason.
4. A crash between a transaction's commit point and its resolve: a reader sees the whole new value.
5. The sweep racing a slow writer, forced with the stepped clock: the writer rewrites, the value commits whole.
6. A repair and a move carry pieces; a read on the new set returns the value.
7. A two-node 600 MB EXEC over many slots commits all or nothing.
8. A corrupted piece (wrong digest) fails the read, never returns bytes.

## Open points (for the coordinating session)

1. **Owned pieces, not shared content.** The accepted text says content-addressed. Pieces named by their content
   alone would be shared between values, so the sweep would need reference counts, or a scan of every manifest,
   to know a piece is unused. Owned pieces (named by owner, write id and index, each still carrying its content
   digest for the read check) make the sweep one read per piece and keep overwrite cleanup local. The cost is no
   deduplication between values. Recommended: owned.
2. **Grace default 1 h**, a setting. It must exceed the longest write the deadline allows. A write whose deadline is
   longer than the grace is refused at once with that reason (a real invariant, not a limit).

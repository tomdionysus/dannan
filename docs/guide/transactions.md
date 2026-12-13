# Registers and transactions

## One name

dannan::agree::Registers is one space's names over the node's Agreement. Each name is a **register**:
`change` runs a function over its value and commits the new one, `read` is a strict read, which only a
majority answers, and `forget` deletes it. A hosted system never handles a replica set: the facade finds
the one that serves the name's slot and follows it when it moves.

## Several names: all or none

`Registers::transact(names, fn, deadline, ...)` (0.15.0) changes names in any slots together. `fn` is given
every current value and answers every new one, or declines. Either all are written or none is, whoever
crashes when, and a transaction sees no other's half.

There is no coordinator to lose. Each name is first locked by an **intent**,
which keeps the value it had; beside the first is the transaction's **record**. One change of that record,
from pending to committed, is the decision, and the caller is answered then; the intents are resolved to
their new values after it, and `resolved` is told.

- A reader never waits: a name whose transaction is undecided reads as the value its intent kept.
- A change, a `forget` or a transaction waits for a locked name until its own deadline.
- An owner that dies leaves nothing to clean up by hand: whoever next meets one of its intents finishes it
  if it was committed, and aborts it once it is past its lifetime.
  What nobody meets again is the sweep's, below.
- Two that want each other's names never wait for each other: the older aborts the younger, whose caller is
  told so and may try again. It begins again as a younger transaction, since its age is its stamp at begin, and
  so may lose again: leave a pause between tries that grows.
- A slot that moves in the middle is followed.
- A transaction may abort because the network lost the answers to its first lock, with no other in its way, or
  because another change or transaction on the names of its first lock promised in the middle of it, so that
  some replicas took that lock and others refused it. Nothing is written, `unknown` is false, and the caller
  begins it again. Its record is laid once: a second one
  would not have the floor a snapshot's reader may have left in the first.
- dannan::agree::Outcome::unknown: the decision was tried and its record could not be read after. Put a mark of your own
  in what you write, and decline on seeing it, if you must try again.

A facade needs a clock to transact: dannan::agree::TxnClock, made of the node's hybrid clock and a lifetime in
its stamps. The new values together are bounded by one value's size, and a transaction by
dannan::agree::max_txn_parts slots.

## Values that are not registers

A system that keeps its own rows takes the steps itself. `Agreement::txn_begin` writes the record and gives
a dannan::agree::Agreement::Transaction. The system lays its intents where it stores its rows, each naming
the transaction and its record's slot, and then calls `commit` or `abort` with every slot it laid one in. Its
**resolver** is called for each slot, with the outcome and the commit stamp, and may be called again for a
slot it has resolved. A row met with an intent in it is finished by `Agreement::txn_finish`, with the same
resolver, on any node.

A snapshot read at a stamp that meets an intent asks `Agreement::txn_state` with that stamp: a transaction
still pending is then made to commit above it, so the snapshot never sees one of its writes without the rest.

What a hosted system is told of its names, by a commit notice, a repair or `Agreement::recover`, may be an intent
too: check `is_intent` before taking a value. It is never told of a transaction's record.

## The sweep: what nobody meets

Two things can be left that no reader or writer comes across:

- **A record whose owner died** before it laid an intent, or after its intents were resolved and before it
  cleared the record. A committed one carries every value it wrote, up to one value's bound.
- **The name of a cleared record.** A deleted name leaves a small state on every replica until it is forgotten.
  A node forgets the names it knows to be cleared in batches (`AgreementTuning::txn_cleared_batch` to a slot,
  `txn_cleared_max` over a space's slots). A batch needs every replica: one made while a replica was away is not
  tried again, and what a node has not yet batched when it stops is left.

`Agreement::txn_sweep()` finishes and forgets both, in the slots its node serves. Nothing calls it for you: **a host
whose space has transactions calls it on every member, after a start and then now and again**, an hour apart, say,
with the node's hybrid stamp, so that a record past its expiry can be aborted, and with its resolver if it lays
intents of its own. It costs a listing of the node's own names and nothing on the network where there is nothing to
finish. Its answer counts what it finished, forgot and left, and says why. A host that never calls it loses nothing
and answers nothing wrongly: its replicas' stores grow by a record for each owner that dies at such a moment, and
by some hundred bytes for each transaction cleared while a replica was away.

## Where to read on

- dannan::agree::Registers: change, read, forget, transact.
- dannan::agree::Agreement: transact, txn_begin, txn_finish, txn_state, txn_sweep.
- [Founding and agreement](founding.md): the slots and sets beneath.
- TODO/2026-11-29-atomic-commit.md: the design, and what proves it.

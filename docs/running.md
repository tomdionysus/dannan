# Running a node binary

What bounds the memory of any node binary in the stack (dannan-node, macha, dagda's tools,
lir-node, mimir-node, kvasir-node and the rest).

## Memory budgets

Dannan's `sched::RetainedMemoryLedger` bounds what Dannan itself holds:
- queued requests;
- replies waiting for the wire (128 MiB and 256 messages per session);
- reassembly (256 MiB per session).

Each is charged and refused past the budget. A hosted system's handlers hold their own memory
outside it: at most one reply per running worker for a handler that answers by returning, and
whatever a deferring handler keeps while it waits. A hosted system that keeps large buffers alive
across calls charges them to the same budget through `Context::budget()`:
- `reserve(work, owner, bytes)` takes room now, or nothing if there is none;
- `acquire(..., deadline)` waits for room;
- a buffer is charged for as long as its lease lives.

The budget then bounds how many large buffers are alive at once.

## Queues are shares of the budget

One ledger per node, `cluster.memory_bytes` (768 MiB by default), is what the node may hold. The
scheduler's queues (`net::ServerLimits`) are shares of it, not memory of their own: every queued
request leases its bytes from the ledger, so the queues' bounds may add up to more than the
budget, and a full ledger refuses work (503, try later) before any queue is full.

Each queue's byte bound is set to hold the largest message its class may carry, so a legitimate
message always fits. The defaults:
- control and DATA, 256 MiB each, and the ordered queue, 256 MiB with a quarter kept for control
  work: each at least `SessionLimits::max_message_bytes` (128 MiB);
- fast control (health and membership), 32 MiB: at least a whole roster, `RosterLimits::max_bytes`
  (16 MiB).

A queue too full for a request just now refuses it to try later (503). A request larger than its
queue could ever hold is refused for good (413, `too_large`), with a WARN naming the setting and
its bound, and counted in `WorkStats::too_large`: the sender's agreement ends the change at once
with that reason. Between nodes set alike this cannot happen, because the node refuses at startup
a queue set below the message it must hold, naming the setting.

The sending side has a bound of its own: a session queues at most `SessionLimits::outbound.max_bytes` (128 MiB) less the
reserve for small messages (8 MiB), so a message over 120 MiB is never sent at the defaults. `net::largest_outbound()`
gives the figure. A call with a larger request fails at once with `CallOutcome::too_large`. The agreement looks before it
sends: a change whose accept is too large for a majority of its replicas, or a move whose joining nodes could not be sent
what the slot holds, ends with nothing sent and nothing committed, naming the size and the bound. A program's
`AgreementTuning::max_send_bytes` may set it lower.

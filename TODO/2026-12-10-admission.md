# Admission: a slot's set follows the cluster's members

For 0.15.0. Asked for by Mimir (Mi-1), Louhi (S3) and Kvasir; item 3 of
[`2026-11-20-stack-plan.md`](2026-11-20-stack-plan.md). The maintainer's ruling (2026-12-08): it is Dannan's, "a thin
policy over `Agreement::transfer()`": catch up the new acceptors, then transfer, with evidence and a deadline;
proposers keep the recorded set until then.

## The problem

A slot is served by the set its acceptors record. Founding records the genesis set, and only `transfer()` moves it. So a
node that joins serves nothing until somebody moves slots onto it, and a genesis member cannot be retired while slots
are on it. Each hosted system would otherwise write the same driver.

The tempting short cut is wrong: to let every proposer name the set that placement answers now. Two nodes with two
rosters then name two sets whose majorities need not meet, and one name gets two values. Placement therefore only
proposes. The acceptors' record is the authority, and the move between two sets is agreed on majorities of both.

## What exists

- `transfer()`: the joint round, safe for any two sets and any number of starters.
- `Registers` follows a refusal to the newer set, and `hint()` says where to look.
- In a move, a value that a joining node already holds, at the newest ballot and summary, is not sent to it.
- A state counts only for the set it was accepted under (0.15.0), so whatever a joining node holds beforehand can be
  compared, and can never bring a name back.

Missing: something that decides to move, and the catching up.

## The component

`agree::Admission`, one per space, beside `Registers`, wired by whoever wires the space. It is given:

- the `Agreement`, the space's name, the time source and an executor;
- `wanted`: the set a slot should have, a function of the caller's. Placement over `Context::members()`, the agreed
  roster, is the intended one: absence never takes a node out of it, so a restart moves nothing;
- `live`: whether a node can be reached now, only to choose who drives;
- the options below.

It is told of a roster change by `changed()`, and looks at every slot then and once per `look_every`.

For each slot that this node's own acceptor records as served by a set with this node in it:

1. `wanted` is asked. The same set: nothing to do. An empty one: nothing, and Status says so.
2. The first node of the recorded set, in id order, that is live drives. Each live node after it takes its turn one `deadline`
   later if the slot has not moved: the first may want another set (a node cannot retire itself) or run no `Admission`. Two nodes that disagree
   on who is live both drive, which `transfer()` makes safe; the loser learns the newer set.
3. The wanted set must have stood for `settle`, so several joins together make one move.
4. The joining nodes are caught up (below).
5. `transfer()` from the recorded set to the wanted one, at the next version.
6. Committed: done. Refused for a newer set: look again from that one. Anything else: kept as the slot's evidence, and
   tried again after a pause that doubles up to `look_every`.

A node whose record is out of date is refused and told the newer set, so it can start nothing harmful. A set that has
lost its majority for good cannot be moved; that stays an operator act, and Status shows the slot and why.

Options, all the caller's, permissive defaults: `settle` 5 s, `look_every` 30 s, `deadline` 60 s for one slot's catching
up and move together, `at_once` 4 slots, and `catch_up`, a function that replaces step 4 for a store with its own means
(Kvasir's ranges).

`status()` answers, per slot being moved or not movable: the two sets, since when, who drives, names and bytes sent
beforehand, attempts, and the last reason. And totals: moves made, refused, failed.

`start()` and `stop()` belong to whoever built it. After `stop()` returns no new move starts; one in flight ends by its
deadline, and its answer is dropped.

## Catching up: pushed by the driver

The driver sends what its own acceptor holds for the slot, as a new message, `agree.seed`.

- **Not read from a majority.** A seeded state is only ever compared. The move's own prepare finds the newest ballot
  among the nodes that vouch, and a seed at any other ballot is ignored and the value sent. So a driver that is behind,
  or holds an accept that never committed, costs a resend and nothing else.
- **Pushed, not pulled.** A fetch refuses a node outside the set, and that is what keeps a space founded onto some nodes
  theirs. A push by a member leaves that rule alone.
- **Two steps, one message.** A page of names with their ballots and summaries, no values; the answer says which the
  node lacks; those go again with values, in batches bounded by bytes. So a seeding that was cut short resumes cheaply.

The joining node keeps a seeded state with `set_version` the recorded set's, its promise raised to the ballot, and its
slot record untouched. It refuses the seed where:

- the sender is not in the set the seed names, or this node is;
- its own record is another set at the same version or a newer one (an older record, its own from before it left, does
  not refuse it);
- what it holds for the name counts for the seed's set at the same or a higher ballot (it does not need it).

A name forgotten between the seeding and the move is not among the names the old set vouches for, so the move does not
carry it. It stays on the joining node under the old version, and counts for nothing.

**Only from a settled record.** The driver's own record of the set must not be pending. A move not known to be committed may
have failed, and then the older set still serves, with states that count on the very node being seeded. The receiver
cannot tell, so this is the sender's to keep, and is said in the message's contract. With a settled record the named set
was committed, every older set is dead, and nothing the receiver holds under one can count again.

The message and the rule, beside purge and settle:

- `Seed {set, slot, names, states}`, each state a `NameState`; a value held and not carried makes it a header. Answered by
  `SeedAnswer {refused, lacks}`, `lacks` the indices of the headers whose value is needed. `agree_seed` is type 30,
  `agree_seed_reply` 117, on the control lane as an accept is.
- The decoder refuses names out of byte order, so a name is never there twice, and a refusal that also lacks.
- A name never accepted is ignored. One held here that counts, at a higher ballot, or at the same one with the same
  summary, is left as it is. A tombstone is kept from its header. The store's floor is not looked at: it is the whole
  space's, and would turn away live values older than some other name's forgetting.
- A refusal for a newer record says which set serves the slot, as for a change.

Failing to seed a node does not stop the move: the values go with the move, as today. It is said in the evidence.

The sending is `Agreement::seed()`, one slot to one node, answered by `Seeded {complete, why, serving, names, sent, bytes}`:

- The names and headers are loaded once, without values, then go a page at a time: at most 4096 names and about 1 MiB of them.
- Of each page, the values lacked are loaded one at a time, since no header says how large a value is, and gathered into batches
  of about 1 MiB, or one larger value alone. So the driver never holds more than a batch and one value.
- The record is looked at with every load, and anything but the set named, settled, ends the call with nothing more sent. A newer
  set is told as the one that serves only once it is settled, as in every other refusal.
- It does not retry. A call made again sends only what is still lacked, and `Admission` is what tries again.

## How `Admission` is built

Files `dannan/agree/admission.h` and `.cpp`, tests `dannan/test/sim_admission_test.cpp`. Settled 2026-12-10, before the code:

- **This node's own record of a slot** is a new read-only call, `Agreement::recorded(space, slot, executor, done(optional<SlotState>))`,
  which loads the slot's record alone. `AcceptorStore::records()` will not do, as its default holds none.
- **Constructor:** the Agreement, the space, `wanted(slot)`, `live(node)`, the time source, the executor, the options. Its
  one timer is a `contract::TimeWait` on the time source, so in the simulation it is an event in the world.
- **Its steps run on a strand of the executor.** What `status()` reads is under a mutex of its own. A look goes over the slots one
  at a time; `changed()`, a move's end, and the first of `look_every`, a `settle` or a pause running out bring the next.
- **`stop()` and callbacks.** The Agreement, `wanted`, `live` and `catch_up` are called only under a shared lock that `stop()`
  takes whole, as `Agreement` does with `lifetime`. So none is called once `stop()` has returned, and none of them may call
  `stop()`. The destructor stops it. `start()` is for once.
- **The newest set learned** from a refusal is kept by slot and used where this node's own record is older. A straggler then neither
  repeats a finished move at every look, nor loses sight of a set it is still in.
- **A record still pending** is a move whose driver may be dead. Once it has stood for `settle`, the first live node of the set it
  moves from makes the same move again, between the same two sets and without seeding. Where none of that set is live, the first
  live node of the set it moves to does. A node counts itself as live whatever `live` answers.
- **The deadline is shared:** the catching up may take the first half of it and the move has the rest, so a joining node that
  cannot be reached costs half a deadline and never the move. Joining nodes are seeded side by side.
- **One slot's record is read at a time**, and after a move only that slot's and the next one waiting for room, so moving
  every slot of a large table does not read the table once per move.
- **A callback that throws** is that slot's reason, and it is looked at again after the pause. It is not counted as a failed move.
  A `catch_up` that throws is a node that could not be caught up, and the move goes on.
- **A set learned at the version of a move still pending here** settles it: another move out of the same set committed first, or
  this one did and this node has not heard.
- **The pause after a failure** is 1 s, doubling up to `look_every`.
- **Status, by slot:** the set it is on, the set wanted, since when, who drives, whether it is moving, names and bytes sent
  beforehand, the nodes that could not be seeded and why, attempts, the last reason. Totals: moved, refused, failed.

## What this does not do

- It does not lift `transfer()`'s bound of 4096 names a slot. A slot past it is refused, and Status says so.
- It does not delete what a node holds after it has left a set. That is dead weight, not a danger, since none of it counts.
- It does not forward a change from a node outside the set.

## Tests, first

In the simulated cluster:

1. Three nodes on genesis, a fourth joins and is wanted for a slot: the slot moves, its values are kept, and writes
   made all the while are neither lost nor doubled.
2. **Disjoint majorities.** Five nodes split so that two sides want two sets with no node in common, and each side
   writes the same name throughout. One history, checked name by name.
3. Both drivers start at once: one move; the other learns it.
4. The driver crashes after each step of the world in turn: the slot ends on the wanted set.
5. A restart of a member moves nothing.
6. A set changed twice within `settle` moves once.
7. The large values go before the move: with the joint round's accept recorded, it carries none of them.
8. A name changed between seeding and move: its new value is the one kept. Forgotten in between: it stays forgotten.
9. A seed refused by a member, by a newer record, and at a lower ballot.
10. A joining node that cannot be reached: the move waits only its deadline, and the evidence names the node.
11. A set without its majority: nothing moves, and Status says why.
12. `stop()` with a move in flight.

Each is seen to fail first. Test 2 is also run with the driver broken on purpose, naming placement's answer as the set
that serves, so that the check itself is shown to fail.

## Order of work

1. `agree.seed`: the acceptor's rule (pure, in `caspaxos`), its wire form, with fuzz and round-trip tests, then serving it.
2. The driver's sending of it.
3. `Admission` with tests 1 to 12.
4. The guide's page, beside founding; Status; the CHANGELOG.

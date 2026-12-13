# Admission: slots follow the members

## The problem

A slot is served by the set its acceptors record: the genesis set, until dannan::agree::Agreement::transfer
moves it ([Founding and agreement](founding.md)). So a node that joins serves nothing until somebody moves
slots onto it, and a founding member cannot be retired while slots are still on it.

dannan::agree::Admission (0.15.0) is what moves them. Every node that serves the space runs one. It is given
the set each slot **should** have, compares it with the set that **does** serve it, and moves the slot when
the two differ.

## Wanted is only a proposal

It is tempting to let each node use the set that placement answers now. Two nodes with two views of the
roster would then use two sets whose majorities need not meet, and one name would have two values.

So the acceptors' record is the authority. Until a move commits, on majorities of the old set and the new,
the recorded set serves. Two nodes that want different sets, or that both drive a move, cost a retry and
never split a name.

## What to want

`wanted(slot)` is the caller's function, and should be one of the **agreed roster**
(`Context::nodes().members()`), not of who is live. Absence never takes a node out of the agreed roster, so a
restart moves nothing; joining puts a node in, and `retire()` takes it out.

\code{.cpp}
std::vector<identity::NodeId> placed(const Nodes& nodes, const std::string& space, agree::Slot slot) {
  const std::set<identity::NodeId> members = nodes.members();
  std::vector<membership::NodeRecord> known;
  for (membership::NodeRecord& node : nodes.roster()) {
    if (members.contains(node.id)) known.push_back(std::move(node));
  }
  // Just after a start the agreed roster is known before every member's record is. Wait for them all.
  if (known.size() < members.size()) return {};
  const std::string key = space + "/" + std::to_string(slot);
  const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(key.data()), key.size());
  std::vector<identity::NodeId> ids;
  // Health is ignored: a node that drains for a restart keeps its slots.
  for (const membership::NodeRecord& node : placement::rendezvous(bytes, known, 3, true)) ids.push_back(node.id);
  return ids;
}
\endcode

An empty answer leaves the slot where it is. A cluster that must keep some nodes out of agreement (those on
slow links, say) leaves them out here.

`live(node)` says whether a node can be reached now (`Context::nodes().directly_reachable()`). It only
chooses who drives, so a wrong answer costs a delay. Answer false for a node that is no longer in the agreed
roster: while it runs it still wants itself kept, so it is a poor choice of driver.

## A move

1. The first live node of the recorded set drives. If the slot has still not moved, each node after it
   takes its turn one `deadline` (60 s) later.
2. The wanted set must stand for `settle` (5 s), so several joins together make one move.
3. The joining nodes are **caught up**: the driver sends them what it holds for the slot, asked first with
   headers, so only what a node lacks is sent. Readers and writers wait for none of it. A store with a way
   of its own to copy a range gives `catch_up` instead.
4. The slot is transferred. The move carries no value that a joining node already holds at its newest version.
5. If it does not commit it is tried again, after 1 s, then twice as long each time, up to `look_every` (30 s).

A joining node that cannot be caught up does not stop the move: the values go with it. A driver that dies
in the middle is replaced by another, which finishes the same move. `changed()` says that the
roster may have changed; without it, the next look finds out.

## What it does not do

- A set that has lost its majority for good cannot be moved. The slot stays in `status()` with the reason,
  and what follows is an operator's act (dannan::agree::Agreement::recover, where a member lost its state).
- A slot of more than 4096 names is refused, as by `transfer()`.
- A node keeps what it held of a slot it has left. None of it counts; it only takes room.

## Retiring a node

Retire it first, while it still runs, so it can vote in the moves that take its slots off it. `retire()` is
local to the node it is called on, so call it on every node that stays: while two of them disagree, a slot can
be moved and moved back. When `status()` on the remaining nodes lists nothing, its slots have gone; stop it
for good then. If it is restarted before that, it joins again and is a member again.

## What to watch

`status()` lists every slot that is moving or that should and has not: the two sets, since when, who
drives, what was sent beforehand, the joining nodes that could not be caught up, the attempts, and why the
last one failed. Nothing listed means that every slot this node serves is where it is wanted, once it has
looked at them all. It says what the node's last look found, so it is up to
dannan::agree::AdmissionOptions::look_every old: after a move, wait that long before reading it as finished.

## Where to read on

- dannan::agree::Admission, dannan::agree::AdmissionOptions and dannan::agree::AdmissionStatus.
- dannan::agree::Agreement: transfer, seed, recorded.
- [Membership](membership.md): the agreed roster, and retiring.
- TODO/2026-12-10-admission.md: the design.

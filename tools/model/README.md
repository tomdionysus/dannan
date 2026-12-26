# The several-keys model

`several_keys_model` explores the rule for one change over several keys of one set, before any of it is
built into the product. It is a check of the design, not a part of the library, and is off by default:

```
cmake -S . -B build -DDANNAN_BUILD_MODEL=ON
cmake --build build --target several_keys_model
```

It visits every interleaving, breadth first, so a counter-example is one of the shortest there is, and it
prints it as numbered steps with each member's state after each.

## What is modelled

Three members (a deciding half is two), two keys, and up to four rounds. A round is one proposer with one
ballot and one fixed intent, such as `wAB` (write both keys), `rA+wB` (read A, write B) or `xA` (remove A).
Promises, reads, accepts and learnings happen in any order; an accept or a learning may arrive late and more
than once. A run covers every assignment of the stage's intents to the rounds.

- Stage `a`: ordinary changes, and an opening over whichever members answer, in every state.
- Stage `b`: removals: the record, its telling to the other members, its drop, and the ballot floor.
- `--explicit-close`: closing and losing a member are steps of their own.
- `--restarts`: a member forgets which members it saw hold a record.

## What is checked

| Name in the output | What it means |
|---|---|
| `decided_value_lost` | a value decided at a key does not come through the one decided there before it; a removed value that comes back shows here |
| `offer_torn` | a decided value came through an offer that was never decided at all its keys |
| `named_state_not_decided`, `named_state_not_held` | an offer reads a key whose state was never decided, or a member took it without holding that state |
| `marked_and_not_decided` | a member holds as decided what was not |
| `member_torn` | one member holds an offer at some of its keys only |
| `no_one_order` | the decided changes fit no single order |
| `opening_loses_decided`, `opening_tears_offer` | an opening over the members that answered loses a decided value, or takes part of an offer |
| `ballot_goes_down` | a held ballot went down where nothing was put back |
| `telling_never_ends` | tellings and drops alone can go round for ever |

## The mutations

A rule that passes proves little unless the checks can fail. `--list` names the rule's changed versions, and
`--all-mutations` runs each: every one must be found broken, and one that is not found is a failure of the
model. `read_key_none_is_removed` became the rule itself and is listed, not run.

## What is not modelled

- More than three members, more than two keys, more than four rounds.
- The count floor: no check reads a count across a drop.
- A member restored from an older copy, a store carried into a new incarnation, and a drop between the
  decision that ends a seat and the opening that replaces it. The design names these as cases; they are owed.
- Time, leases and the fence.

An exploration that ends without a finding holds for these bounds only. One that is given up at
`--max-states` shows nothing and exits with 3.

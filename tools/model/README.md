# The several-keys model

`several_keys_model` explores the rule for one change over several keys of one set, before any of it is
built into the product. It is a check of the design, not a part of the library, and is off by default:

```
cmake -S . -B build -DDANNAN_BUILD_MODEL=ON
cmake --build build --target several_keys_model
```

`tools/ci.sh model` builds it, for other limits of rounds and members too, and is a step of the hosted CI: the cases
worked out by hand, the rule over every assignment of removals to two rounds (the largest, `xA+wB,xB`, is 25333289
states and 0.8 GB) and over three assignments of three rounds, one with a restored member, and every mutation.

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
- `--restored`: a member may come back from an older copy of its store, with a new incarnation, and is given its
  seat again only as the rule for such a member allows.
- `--opening-in-steps`: with `--restored`: the decision that ends the seat, the opener's reading of each other member
  and the opening are steps of their own, so that rounds, tellings and drops may fall between them.
- `--carried`: with `--opening-in-steps`: the store of the seat that ended is whole and kept. The opening counts it only
  where one of the two other members is gone; where both answered, it is left out.
- `--late-start`: with `--restored`: the restored member's new seat starts in a step after the opening, however far the
  others have gone since; until then it answers nothing. Not to be given with `--explicit-close`.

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

`no_one_order` is an exact search: it is told only where no order of the decided changes agrees with every value
each of them built on or read, in every state. A read of nothing may stand before a key's first value or after a
removal, and a value held at a key it only reads stands for what it found there.

## What the model has changed in the rule

Each of these was found by a run that broke: the fifth in how the model first carried a told removal, the others in
the rule's wording. The rule below is the mended one (`xA,wA,rA+wB`, the assignment that broke
last, holds to its end over 21517302 states), and what stood before it is kept as a mutation.

| The rule now | The mutation |
|---|---|
| An accept at exactly the floor is taken only while that accept has not been taken before | `accept_at_floor_again` |
| Being seen to hold a removal carries that member's highest promise there, its floor included, and a drop raises the floor to the highest of them | `seen_without_promise` |
| A learning at exactly the open floor is taken as its accept would be, whole or not at all, and counts as brought only where it landed | `learning_refused_at_floor` |
| A member told that an offer is decided takes a later copy of it as decided | `known_offer_taken_unmarked` |
| A told removal brings its offer's other keys only as the giver holds them now | `tell_ignores_floor` |
| What a member takes at a key where it held nothing leaves it promised there at no less than its floor | `taken_below_floor_unbound` |
| A removal's record held below the member's floor came late and is nothing: the floor binds there as at a key where nothing is held | `late_record_lifts_floor` |
| A member is counted as holding a removal, or as past it, only against the ballot of the teller's own copy, not the ballot the removal was first decided at | `drop_counts_by_first_decision` |
| What a member has seen of the others is of one ballot: it is forgotten when its own copy rises | `seen_kept_as_ballot_rises` |
| It is passed on only between copies held under the same ballot | `seen_passed_across_ballots` |

## The mutations

A rule that passes proves little unless the checks can fail. `--list` names the rule's changed versions, and
`--all-mutations` runs each: every one must be found broken, and one that is not found is a failure of the
model, the one named under "Not found broken" included. `read_key_none_is_removed` became the rule itself and is listed, not run.

One mutation changes the record, not the rule: `took_value_never_at_key` has a round record, at a key it changes,
a value that never stood there. It is there to show that the order search finds such a fault on its own, with no
quicker test in front of it; over `wA,wB` it breaks `no_one_order` in 54 states.

### Cases worked out by hand

Some faults lie past what a sweep reaches: they need five rounds, or five members, or more states than there is time
for. For these the schedule is written out step by step and replayed: `--cases` runs those that the build has the
members and rounds for. Each is replayed twice. With the change every step must be allowed and the last must break a
check; by the unchanged rule the step marked refused must not be allowed, with nothing broken before it, or, where the case
marks none, every step is allowed and nothing breaks.

A case of order keeps a schedule the checks once called broken. By the unchanged rule every step must be allowed with
nothing broken, and an order of the decided changes worked out by hand is walked on a store that starts empty: each
must find at each key what stands there. The one kept, `xA+wB,rA+wB,xA`, is the run that broke `no_one_order` at
three rounds: v3 takes v2 at A, a key v2 only read, and v1, v2, v3 is one order.

| Mutation | Needs | Program |
|---|---|---|
| `drop_counts_offer_not_whole` | 3 members, 4 rounds | `several_keys_model --cases` |
| `rule_a_without_names` | 3 members, 5 rounds | `several_keys_model_rounds5 --cases` |
| `drop_counts_lower_ballot_copy` | 5 members, 4 rounds; with three members it does no harm | `several_keys_model_members5 --cases` |
| `opening_misses_records` | 5 members, 2 rounds; with three members a deciding half holds no such three | `several_keys_model_members5 --cases` |
| `taken_below_floor_unbound` | 3 members, 3 rounds | `several_keys_model --cases` |
| `late_record_lifts_floor` | 3 members, 3 rounds | `several_keys_model --cases` |
| `drop_counts_by_first_decision` | 3 members, 3 rounds | `several_keys_model --cases` |

`--all-mutations` sweeps these seven as well, and counts each only by its sweep: a case shows a fault but does not
stand in for a sweep. Those whose fault lies past the build's rounds or members are therefore not found by it, and the
run fails openly until a build that reaches them sweeps them.

### Mutations run over one assignment

A sweep of every assignment runs out of time before it reaches five others, so each names the one it is run over:

| Mutation | Assignment |
|---|---|
| `learning_refused_at_floor` | `xA,rA+wB` |
| `tell_ignores_floor` | `xA+wB,xB` |
| `accept_at_floor_again` | `wA,xA+wB`, together with `known_offer_taken_unmarked` |
| `seen_kept_as_ballot_rises` | `xA,wA,rA+wB` |
| `seen_passed_across_ballots` | `xA,wA,rA+wB` |

`accept_at_floor_again` has not been found broken alone. A second clause guards the same fault, so the two are changed
together and must break, and the second changed alone over that assignment must hold.

### Not found broken

`seen_outlives_incarnation` is broken by neither a sweep nor a case. No schedule was found that brings a removed value
back while a new seat starts from what its opening stood at: where the key was removed, that start is the removal
itself. With `--late-start` it held to the end over `wA,xA,wA` (5361342 states) and `wA,xA,xA` (7707362). The clause
whose mutation `restored_seat_from_copy` is found broken guards the same fault; that is reasoned by hand, not shown by
a run. `--all-mutations` runs this one over the first of those assignments and counts it as not found, a failure,
until a run shows its clause redundant. The clause stays in the rule.

## What is not modelled

- More than three members, more than two keys, more than four rounds, but for the cases above.
- The count floor: no check reads a count across a drop.
- A store carried into a new incarnation beyond two rounds. `--carried` held to the end over `wA,xA` (126585 states).
- Time, leases and the fence.

An exploration that ends without a finding holds for these bounds only. One that is given up at
`--max-states` shows nothing and exits with 3.

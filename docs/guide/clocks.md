# The clocks

A node has four clocks, each for one job.

## Steady time: deciding

dannan::contract::TimeSource is the time a component decides by: whether a deadline has passed, when
a lease is due, when a cached answer expires. It never goes backwards. It is **injected**: a
component is handed one at construction, and a test hands in a stepped source
(`test::SteppedTime`) and moves it, so a test of a thirty-second deadline takes no time and gives the
same answer every run.

A stepped source says when it moves (TimeSource::watch). A wait on it
(dannan::contract::TimeWait) then arms no timer while the clock stands still, so thousands of waits
on a frozen test clock cost nothing. A simulation's clock knows more: when its time will reach a
point. TimeWait asks it to say so then (TimeSource::wake_at), so a wait in a simulated world ends at
its own simulated moment, though no real time passes.

## Boot time: the lease on the list

A machine that is suspended stops its steady clock on some systems, and wakes thinking that no time has passed. The
lease a member keeps on the cluster's list must have run out by then, so it is told by a second TimeSource,
`Ports::boot_time`, which counts the time suspended (dannan::contract::BootTimeSource). Nothing waits on
it: it is only read. A test gives the source it gives as `time`.

## Wall time: recording

dannan::contract::WallClock is the time a component records: when a node was last heard of, a
row's timestamp. It can be set back, so it never decides a deadline. It is injected too
(`test::SteppedWall`), in milliseconds and, from 0.12.0, microseconds.

## The hybrid logical clock: ordering

dannan::contract::HlcClock (Context::hlc()) issues **stamps** for events: a pair of wall milliseconds
and a counter, packed into one number. A stamp is always after every stamp the node has made or
received, stays close to wall time, and is never repeated, not even across a restart. So a
last-writer-wins register, or a commit order, can trust it.

Three rules keep it honest:

- **Admit before applying.** A node that receives a stamp from a peer calls `admit` before it
  applies what the stamp carries. A stamp more than five seconds ahead of this node's wall time is
  refused, so one node with a runaway clock cannot drag every stamp in the cluster into the future.
- **A node out of bounds issues nothing.** Each heartbeat a node measures every peer's clock offset.
  If its own clock is more than two seconds off more than half of the agreed roster, it stops
  issuing stamps (`now()` throws), and its health reads not ready, until it is back. One or two nodes
  can never form that majority against themselves.
- **A node whose stamps are too far ahead issues nothing.** Stamps never go back, so a node whose wall
  clock was a minute fast, and is then put right, would go on from its fast stamps, and every peer would
  refuse them. So when its next stamp would be more than five seconds past its own wall time, `now()`
  throws at once, saying by how much, until real time catches up (0.15.0). Whatever needs a new stamp,
  a transaction for one, fails on that node for that long. Reads go on, its peers' stamps are still
  judged and taken, the other nodes notice nothing, and its health reads degraded, saying why.

Why a persisted ceiling: a stamp is never issued past a ceiling written to disk, so a node that
restarts begins after every stamp it issued before, even if the wall was set back meanwhile. So a
restart does not shorten the third rule's wait: deleting the ceiling would, and would let stamps repeat. The
ceiling is written only while stamps are issued: an idle node writes nothing.

With key custody the ceiling is a sealed counter beside the node's key; without, the plain file
`clock/hlc-ceiling`. A node given custody after running without it starts from the larger of the two, and
its first stamp seals it, so the plain file left behind lets no stamp repeat (0.16.0). Keep the file: it is
read at every start.

## When a node refuses to stamp

From 0.15.0 `now()` refuses for a second reason, the third rule above. Every release from 0.9.0 to 0.14
has the fault it mends: such a node went on from its fast stamps, its peers refused them, and its
health read ready.

**What a program sees.** `Context::hlc().now()` throws dannan::contract::ClockOutOfBounds (a
`std::runtime_error`) at once, and never waits. `issuing()` is false meanwhile. Nothing else of the
clock throws for it: `admit()` and `receive()` work as before. The node starts, joins, votes and
serves reads. Catch it where you stamp, fail that one operation as unavailable, and do not stop
the process or retry in a tight loop: a restart does not cure it.

A program that dates things by the wall clock and issues no stamp asks `Nodes::clock_in_bounds()`
instead: it says only whether this node's clock is right by its peers, and stays true under the third rule.

**What brings it on.** A wall clock set back, not a slow one:

- by more than five seconds behind the last stamp, while the node runs;
- by more than about three seconds, when the node also restarts, as it begins past its ceiling, up to
  two seconds after its last stamp;
- by less, if a peer's clock was ahead: taking in that peer's stamps had already moved this node's on,
  by up to the same five seconds.

The five seconds are `cluster.hlc_max_ahead_ms`. The two are two fifths of it, and never more than two
seconds however long it is made. A clock that is
fast now is the second rule's business: past two seconds (`cluster.clock_offset_ms`) off more than half
of the roster, the node is not ready and `now()` throws the same error, with another message. Putting
that clock right can then bring on the third rule, if the node stamped while it was fast.

The second rule ends by itself once the clock is right, within about eight heartbeats, if enough peers
answer. A silent peer still counts with the last offset measured, while that is younger than
`cluster.clock_sample_ms` (a minute). That offset may be from when this node's clock was wrong, so a clock put
right while its peers are down is back within bounds a minute after they fell silent at the latest. A peer
whose answers are all older counts as one not yet probed, and so does a peer neither agreed nor active, whose
offsets the node no longer keeps. `Nodes::clock_sample(peer)` gives an offset with its age, and
`/api/v1/dannan/clock` gives `age_ms` beside each `offset_ms`, for a host that will not act on old evidence.

**What the operator does.** The log has one WARN when it begins, and the check `dannan.clock` reads
degraded until it ends.

1. See that the machine's clock is right now and is kept so by time synchronisation.
2. Wait. It ends by itself after about as long as the clock was set back, less five seconds. The
   error's message says how far ahead the stamps are.
3. Do not set the clock forward again, and do not delete the ceiling: the first spreads the fault, and
   the second lets stamps repeat or go back.

## When no two clocks agree

Three nodes whose clocks are each more than two seconds from both others are all out of bounds, so none of
them stamps. That is meant: no majority says which clock is right, and a reader that relies on the bound
would be wrong on every one of them.

**What is seen.** Every node's `dannan.clock` reads not ready, every log has the WARN that this node's clock
is off more than half of the agreed roster, and `now()` throws on all of them. Whatever needs a new stamp
fails on the whole cluster. The nodes stay members and go on serving what needs none.

**What the operator does.**

1. Mend the machines' time synchronisation, on all of them. Nothing in Dannan has to be set. Two clocks of
   the three that agree are enough for those two nodes to stamp again.
2. Wait about eight heartbeats. Each log then says that the clock is back within bounds.
3. If a node still refuses and some of its peers are down, restart it, as above.
4. A clock that was set back by this may bring on the third rule: wait, as above.

## How far ahead a node already is

`dannan-custody ceiling --state <dir>` prints the ceiling and how far it is ahead of the machine's clock.
It exits 0 when the node could stamp if it started now, 3 when it is too far ahead, and 1 when it cannot
tell, saying why. It changes nothing, runs beside the node, and reads a directory of any release from
0.9.0, so it tells before an upgrade which nodes would refuse. A node with key custody needs its
credential or passphrase given, as `show` does. man dannan-custody shows how to run it from unpacked
packages beside an older release.

**How a node gets far ahead.** A wall clock once far fast. In 0.9.0 to 0.11, the ceiling followed the
wall clock each second, stamps or none, so on those an idle node has it too. And in 0.9.0 to 0.14.2, a
crash loop: each start that stamped past a ceiling ahead of the wall moved it two seconds on, without
end. From 0.15.0 restarts alone go no further than the limit and two seconds.

**One node is far ahead.** Its peers refuse its stamps, so it has moved none of them past the five
seconds. If it is too far to wait for, retire it and join a new node in its place: **a new id, an empty
state directory, and no data by file copy**. What the node held comes back from its peers, as for any
node that joins. A copied ceiling, or a copied store whose stamps are days ahead, brings the fault along.

**Every node is far ahead** (one wrong time source for them all). There are two ways, and no tool:

- Wait, if it is minutes: nothing that stamps works until real time catches up.
- Raise `cluster.hlc_max_ahead_ms` on every node past the largest `ahead_ms`, restart them together, and
  put it back once real time is past the ceilings. Until then the third rule guards nothing as far as
  the new limit reaches, so this is poor for days.

**What the ceiling costs.** While stamps are issued it is written once a second, however many there are
and whatever `cluster.hlc_max_ahead_ms` is. A stamp waits for a write only when it passes the ceiling:
the first after a start, or when that second's write is late by the two seconds. With a limit above five
seconds that margin was longer before 0.15.0. `HlcStats::raises_off_loop` counts them.

## Where to read on

- dannan::contract::TimeSource, dannan::contract::WallClock, dannan::contract::TimeWait.
- dannan::contract::HlcClock and dannan::contract::HlcStamp.
- dannan::Nodes::clock_offset and dannan::Nodes::clock_in_bounds.

## Testing on simulated nodes

A test runs whole nodes in one seeded world, on its time and network: the same seed replays the same run. examples/simulated_test.cpp:

\include simulated_test.cpp

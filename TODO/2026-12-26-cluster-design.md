# The cluster design, consolidated (draft 4)

Status: agreed by the hosts and Dagda, and being built from 2026-12-26 (the maintainer: "Build
stable parts, model 4.7"). The rule for one change over several keys (4.7) is checked by a small
exhaustive model and is not built until that model passes; its text here still has the
floor's wording that the model broke, to be mended then. Entries 1 to 135.

What this is. `2026-12-25-cluster-model.md` is the record: the six rules, thirty-one
rounds of rulings in the order they were made, the hosts' checks, two drafts of
Dannan's half of the state table and Dagda's half. This file is the design drawn from
it: the rulings by topic, then the mechanisms that carry them, the contract, the table,
the invariants and the reasons they hold. Where the two differ, a ruling in the record
wins and this file is wrong.

What changed from draft 3. Rounds twenty-four to twenty-seven: clusters never merge; a
node founds only by an explicit act; a force retire is the same act as founding over,
so there are no forks and no lines; a hold on a retire names the spaces it protects; a
space's id carries no cluster identity; a waiting node that holds stores serves merged
data from them and a new one serves nothing; a memory-only kind may found by a start
flag; objects from before a founding-again are kept for a set time; a returning node
that has decided nothing joins by itself. One voting group for the whole cluster was
offered and refused: each set stays its own voting group (R25). Three reviews of draft
3 (safety, conformance, feasibility), the fourteen hosts and Dagda found faults; each
is answered here, and section 11 lists every choice this design makes that is not a
ruling.

What changed in draft 4c. Round twenty-eight is written in (a hold moves a set only
where nothing is lost; Dagda judges lateness per space; 30 days; no exception for a
set of one member). The second safety review of draft 4b is folded: a name born after
a directory loss is never the identity of a lost birth (the loss mark, 4.7); a late
node named as going on adopts by the former member's test, on running time (4.9); the
lease wait belongs to the set and travels in its state (4.6); an opening is one act
for the set and a second opener never replaces the first (4.7); the tie-break mark has
a durable bit in Dannan's own state (4.9). From the hosts and Dagda: a change over
several keys of one set is finished for all its keys or none (4.7, I11); one
`space_settings` record may carry many spaces or a domain, and objects are placed by
the domain's settings (4.1); the upgrade order, the hand-over's keeps, and the
contract's additions (section 5). The new mechanism text of 4.7 (several keys, the
opening as one act) has not yet been attacked by a reviewer.

What changed in draft 4d. All fourteen hosts and Dagda answered draft 4c; none
objects, and their conditions are taken. Three hosts found safety cases in the two new
parts of 4.7, and both parts are rewritten. The opening as one act (Mimir): the
"opened" mark is the acceptance, in the new formation, of the level at every register,
and a member holds it only when exactly equal to the level, so a leftover at a member
that did not answer the close cannot come back; the close question names one level;
merged data is never replaced by an opening (Manannan). A change over several keys
(Kvasir, Epona, Mimir): there is no marking round; a member keeps what an offer
replaces until the offer is whole or let go; a value built on an offer is accepted
only in a write that leaves the offer whole at that member at all its keys, which
holds for each member by itself and so across the loss of seats; a dropped offer is a
round that puts back what it replaced. From Ath and Dagda, a domain is made and ended
while the cluster runs, by an entry in the owning system's catalogue and not by a list
record, and on a cut-off node locally; object classes inside a domain are Dagda's
proposal, ruled in round twenty-nine (4.1, section 11 items 40 and 41). `stores_lost` with a holder in reach takes merged writes at once
(Ilmarinen). `directory_recovering` stops names only; sets already open go on (Ath,
Kvasir, AthenaSIP). A change given as a function is proposed by the asking node
itself (Kvasir). The third safety review (N1 to N22,
`build/review-safety-draft4c-2026-12-26.md`) confirmed the three cases against 4c and
attacked the rewrite; all of it is taken. In the several-keys rule a dropped offer is
judged by ballot and never by count (N17), an offer accepted over another keeps that
one's beneath (N18), a standing copy keeps its id and whole mark and a member behind
the cap answers only a close (N19). At an opening only a decided mark opens and
levelling touches only older formations' state (N22). A shortened lease term (N9), the
lease wait's note (N10), "a reported loss" (N7), which birth keeps a name (N8), the
late named node (N11), two cut-off former members (N12) and the flag of a set of one
(N14) each have their sentence. With these the review finds no blocking hole in the
parts it read, and asks that the several-keys rules be modelled before they are built
(section 9).

What changed in draft 4e. Round twenty-nine is written in: `change_pending` and
`directory_recovering` are accepted as readings of rule 2, and object classes sit
inside one domain. All fourteen hosts and Dagda answered draft 4d. One objected, to
one sentence (Kvasir): a dropped offer put back only what the members holding it had
kept, which loses a decided value where the member that accepted the offer was itself
behind; the round now chooses among what was kept beneath and what the members read
hold that is not the offer (4.7). From Mimir, a decided removal's record is kept
until every member of the formation holds it (as later drafts say it: holds it
or stands past it at that key), and a count never repeats at a key
(4.7). From Manannan, an offer's result in a merged space is merged data only once
whole. From Ath, a domain's end hands over what the cluster had not seen before
anything is dropped, and a domain the catalogue does not know is never made again by
itself (4.1). From Macha, a class names the capability it needs and an object of
unknown class is kept (4.1). The confirmations Aonbharr and Kvasir asked for, a
proposer reading its own change (Epona, Mimir), a system's fixed domains (Mimir), a
wanted catalogue count (Kvasir), `stranger` (Louhi) and Dagda's four readings each
have their sentence. Round thirty is written in too: a domain a returning node brings
may be decided by its host's explicit act, under its old identity (4.1; Ath, Dagda).

What changed in draft 4f. All fourteen hosts and Dagda answered draft 4e and none
objected. Six sentences changed, and nothing else: a ballot floor beside the count
floor, so that an accept delayed past the drop of a removal's record is refused (4.7;
Mimir); both floors as part of the level (4.7; Dagda); the end summary for a space
the ender does not hold (4.1; Dagda); a write in a brought domain not yet decided is
kept and reported, not refused (4.1; Ath, Ilmarinen); whose record marks a store as
carried (4.8; Macha); three joins named in section 10 (Dagda). Round thirty-one says
how the work starts (section 9).

What changed in draft 4g. Changed sentences only. The safety review of draft 4e (P1
to P13, `build/review-safety-draft4e-2026-12-26.md`) is folded, in Dagda's words
where Dagda gave them: P1 to P5, P9 and P11 to P13 (4.7), P6, P7 and P10 (4.1); P8
is ruled: refused by name (4.1). Eight
mends decided on 2026-12-26: A, a removal's record is outside the summary (4.7); B,
one close a set (4.7); C, what is remembered of a member's starts (4.8); D, the
transaction record stays (sections 5 and 8); E, a subscription to a key and to a
space (section 5); F, "outcome not known" (section 5); G, a node's id is one type
(4.1); H, a condition on a key read and not changed (4.7, section 9). A second pass
the same day: Dagda's second word on starts and the gap it leaves (4.8, section 11
item 5); how a name finds its set (4.7); two refusal names for Dagda's half (section
5); `domain_not_decided` among the refusals other than `no_majority` (section 7,
item 37); and four sentences of 4.7 that the model's design found unsaid, each to be
tested by the model with a deliberate break: the drop of a removal's record (first worded
with both floors, which Dagda's check withdrew: fourth pass), a key read and not changed as a key of the offer, a value naming an offer as
proof that it was decided, and a learning raising the member's promise.

Third pass (2026-12-26, after the hosts' corrections to the contract's headers and one
ruling). P8 is ruled: a fixed domain declared where its identity's record has not
reached is refused by name (4.1, section 11). From the hosts: the stamp forms (the
engine picks a stamped change's stamp; a floor raise on a change and on a strict read;
no read at an earlier stamp), an answer the function hands back, what "not known"
promises after a strict read, and one rule for where a failure goes (4.7, section 5;
Kvasir); a host-laid transaction over any slots and spaces (section 5; Kvasir); a
node's own numbers (3.12, section 5; Ath); the operator's route to a running node
(section 5; Ath, AthenaSIP); the cause in the found answer and the state "not behind"
(section 5; Ilmarinen); a rename's old name (3.7; Ilmarinen); leftovers and the life
of a space in a set's standing (4.4, section 5; Louhi); a delay as a marked hold (4.5,
section 5; Manannan); `member_gone` (section 5; Lir). From Dagda: when a merged
removal's marker is dropped (3.10), and four points of its own header (section 10).
Who waits on the model of 4.7's rule: Epona needs several keys of one set first (a
sale, a sign-up, founding a market) and then the change over several sets (a trade
over two markets, a market split over two spaces), on Dagda's decided spaces, where a
space is one set; Kvasir lays its own transactions and does
not call the engine's change over several sets.

Fourth pass (2026-12-26, after Dagda's check of the first 51 changed sentences, of
which 38 stood). Three objections are mended in 4.7: the drop of a removal's record
reads no floor (a member counts once seen to hold the removal, or standing past it at
that key); the telling of a record compares the records held and does not ride on a
difference of summaries; a key read and not changed is accepted only at a member that
holds, as decided, the state read; and the count of holders a node reaches is told
with a set's states (section 5). Seven small corrections are taken, five as Dagda worded them (the
accept at exactly the floor, a peer's memory, the model over two keys, `no_entry`,
`domain_not_decided`, the round of item 37's ruling, the place of P8's mark).

Fifth pass (2026-12-26, after Dagda's read of the fourth pass: five entries stood,
four objections, eight small corrections). In 4.7: "holds the removal" and "stands
past it" are defined by ballot, never by count, and a member drops only a record it
knows decided; a record is offered together with the members its holder has seen hold
it, without which one restart sends it round for ever; the answer to a close carries
the removal records, and the opener counts a record as "nothing" at its ballot; a key
read and not changed is named by its decided state, the naming is its proposer's word
that the state is decided, and "nothing held" is one kind, held by a member with
nothing at the key or with a removal's record there (Dagda withdrew two of its own
sentences: "a restart only delays the drop" and "where it is dropped everywhere").
The last is reasoned by hand only and is the rule the model is to break first. The
small corrections: the two sentences of the accept at the floor, `holders_reached`
named and a set of one caught up, section 7 for section 6, what round thirty ruled,
item 42's words, the model's list of cases, and the reasons' order left to the header.

Marks used. "(Rn)" names the round of a ruling; "(R1-6)" is the first day's rulings,
which were not numbered. "Mechanism" means this session's design, which the maintainer
has not ruled on. Dagda's half of the table stays in the record file, under "Dagda's
half"; section 10 states the joins.

## 1. The rules (the maintainer, 2026-12-25)

1. A single node must never be unworkable just because it is alone.
2. A disconnected node must never refuse writes unless the operation explicitly calls
   for or must involve a majority and that majority is not available.
3. A disconnected node must accept writes in other circumstances that are acceptable to
   be merged later.
4. Writes must not involve round trips unnecessarily.
5. No operation may fail because of a partition unless the operation explicitly calls
   for or must involve a majority.
6. Nothing may require all members.

"What I'm trying to avoid is a cluster of 10 machines that won't write because one is
down - that should never happen."

On the fifth, in the record's words: an operation that needs a particular node (an
object whose only copies are across a split) returns an ordinary, expected error at
once. It never hangs and is never a panic. Replication is designed to make this rare.
Decided data is kept to a minimum (R1-6). This design reads "must involve a majority"
as covering an operation whose own meaning is one winner or one agreed order (section
11, item 24).

## 2. The model on one page

- A cluster is one founding. An operator, or a host's installer, founds it once on one
  node by an explicit act (R26); that makes the founding's identity. Every other node
  joins it. A node that was never founded and has not joined waits, whatever its
  configuration says.
- A cluster has one agreed list of members. The list is a chain of records, each one
  change, each decided by the members of the list as it stood before that change.
  Everything that counts members counts from the list: deciding halves, placement,
  `members()`, the clock's bound. Who is reachable is advice and decides nothing.
- There are two kinds of operation. A merged write is accepted by the node that receives
  it and merges later; it is refused only by the node's own guard or in the named states
  of section 7 (I7). A decided operation needs a deciding half of the members that hold
  that data (its set), and is the only kind that can refuse for want of other nodes.
- A set is where a piece of decided data lives: an ordered group of members worked out
  from the list by a pure function. Each set is its own voting group (R25). A set
  changes membership only by opening a new formation, and a new formation opens only
  when it holds everything the formations before it could have decided, or reports what
  it could not learn (case (b) of 4.7), back to the set's recorded first formation.
- A member that cannot reach a deciding half of the list stops voting in its sets after
  a stated time (the fence). That is what lets the rest of the cluster retire it and
  re-form its sets without two groups deciding the same thing.
- Two clusters never merge (R24). A node may join only if it was never founded, or was
  once of this cluster. When a cluster has lost its majority, or its state was put back
  from copies, an operator founds again over the stores that remain (R14, R26): a new
  founding that descends from the old. A node of the old founding that returns and
  cannot decide by itself joins the new one as a former member; two foundings that can
  both decide refuse each other by name and wait for the operator.
- Dannan keeps the list, founding, placement, the clock and the engine. A host's data,
  merged or decided, lives in Dagda or in the host's own store, never in Dannan (R16).
  Dannan orchestrates; it does not carry or keep large data.

## 3. The rulings, by topic

### 3.1 Founding

- A node founds only when an operator, or a host's installer, runs a one-time "found
  here" act. A started node that is not founded waits, whatever its configuration. One
  configuration fits every node, and a founder that loses its disk waits and does not
  serve a new empty cluster (R26). There is no "may found" setting, and a node with
  peers configured never founds by itself (R24). Not an exception to rule 1: a node
  never founded is not yet a cluster; a founded node of one works alone.
- The founder is not special and may be retired like any other (R1-6).
- A waiting node that holds stores from before (unfounded: upgraded, and waiting for
  the operator to found over) serves merged reads and writes from those stores; decided
  operations are refused at once, by name. A new node with no store has nothing to
  serve and waits: it takes no write of any kind until it is founded or has joined
  (R27, tightening R1-6 and R7, which let a new node take merged writes where its host
  could check access). A member cut off keeps serving (R1-6).
- A kind that keeps nothing on disk may found by a flag on its start command, refused
  whenever peers are configured. Every kind with a store keeps the one-time act (R27).
- The configured genesis set and the founding act that needs every node go (R1-6).
- A node holding identity and data from before, with no founded record, is unfounded,
  never wiped (R1-6).
- An existing cluster is founded over its existing stores: all nodes stop once, the new
  version starts on the old state directories, and one operator act founds with the old
  members as the first list, keeping every store. Proved on a copy first. No rolling
  upgrade from the old wire, no copy-and-restore (R14), except memory-only data, which
  is never "stores lost" and is exported and restored at the founding (R19). Only
  clusters with nothing to keep are rebuilt.
- Two clusters with the same key do not merge. A node may join only if it is new (never
  founded and never a member) or was once of this cluster. A node founded in another cluster is refused with a reason that names
  both; making it new is the operator's own act (R24). Moving data between clusters is
  each host's export and import; seven hosts have none today and accept that.

### 3.2 The member list

- One agreed member list with a version. Join, retire and stand-down as a member are
  agreed changes to it, one at a time. A node reads the version it holds; a write never
  fetches or waits on the list. Reachability is local and advisory (R1-6).
- A member silent past `dead_after` is retired automatically when a majority of the list
  agrees; on by default, and a host or operator can turn it off. A retired node that
  returns rejoins as a joiner and its merged data merges (R1-6).
- A host is told before a member is retired automatically and may hold the retire with a
  named reason, with no time limit. A hold names the spaces it protects and keeps the
  silent member's seat only in those sets (how is 4.5, ruled in round twenty-eight: the member is retired from the list, a set
  there is never re-formed without the member's own answer, and a set whose other
  members are a majority moves off it by their consent, since nothing is then lost); everywhere else the member counts as
  retired:
  other sets re-form and decide, cleanup goes on, and what the member brings back there
  is late data. A hold is reported to the whole cluster and ends at the host's answer or
  an operator's act, never by itself (R14, R26, R28).
- A node keeps its id while it keeps its state directory; only a wipe makes a stranger
  (proposed, relied on by two hosts, not disputed; section 11).

### 3.3 What a majority is

- More than half; in a list or set of even size, the half holding its first member, by
  the list's or the set's own recorded order (R1-6, R7). This answers only "may this
  half decide". It never counts towards durability: spread is always the real number of
  nodes holding a write (R7).
- A decision made by the tie-break half is final when decided, and its answer carries
  the real number of nodes holding it. A host whose level needs more disks waits for
  that spread and may answer "not confirmed" (R9).
- A decided change is counted among the members that hold that data: its set, worked
  out from the list, among members that run that system. Changes to the list are counted
  over the whole list. A change touching several sets needs a majority of each and is
  refused whole, naming the set that lacked one (R15). Each set is its own voting group;
  one group for the whole cluster was refused (R25).
- The tie-break decides membership and deciding only. A host's own thresholds are the
  host's and are never lowered by it (R14).

### 3.4 Kinds of operation, and conditions

- Merged and decided. A merged write always succeeds locally; the caller may ask it to
  wait, to a deadline, for a spread, and it reports what it reached; falling short is a
  report. Only a decided operation may refuse. A read answers from what the node holds
  and says it may be behind, unless the caller asks for a strict read, which is decided
  (R1-6). A call on a node that is down fails promptly; nothing waits without a deadline.
- A condition a caller asks for is decided and needs a majority; a cut-off node refuses
  that write at once (R8, R9). `If-Match` with a real version tag always means decided
  (R11). Where a host answers its client now and the decision follows, the host's own answer
  says so ("answered now, decided later" is Kvasir's wording; Dannan and Dagda add
  nothing for it, R8).
- A node's own guard, judged only on what that node holds, is part of a merged write: it
  may refuse on what the node holds, never for want of other nodes. Two sides can each
  pass it (R9). `If-Match: *` names no version and is such a guard (R10, R11), except on a file
  in a file store, where a PUT or DELETE carrying If-Match or If-None-Match, `*`
  included, is decided (R22, R23; Aonbharr). A merged
  object in a host's own web API takes the guard header `If-Held`, promising "this node
  held what you saw" (R11).
- A condition on a write to a merged thing is therefore one of three kinds, and each
  host lists which of its calls is which (R19, R22, R23):
  1. forced by an outside protocol on every call (a git push's old value; REGISTER's
     Call-ID and CSeq, as read in section 11): the node's own guard; a branch moved on
     both sides is kept both ways and reported (R19);
  2. a protocol's own choice of name or row on a thing its creator made merged: the
     file create flags on a mount not made deciding (R9, R23), a WHERE on a table
     declared mergeable (R8, R23): the node's own guard. On a deciding mount only the
     exclusive-create and no-replace flags are decided; the extended-attribute flags
     are the node's own guard on every mount;
  3. an optional condition an outside protocol defines, by which the caller asks that
     nobody else changed the thing: decided, with the promise "held as far as a majority
     had seen" (R22). So ruled for the DNS UPDATE prerequisite (R22), the HTTP
     conditional headers on a file store, If-Unmodified-Since (Aonbharr), SIP-If-Match on PUBLISH, IMAP UNCHANGEDSINCE,
     JMAP ifInState and the LDAP Assertion control (R23). What plain changes to the same thing then are is ruled
     per case, not generally: DNS records and file uploads stay merged (R22, R23); a
     Mimir key so conditioned turns decided (R21); SIP accepts only first publications
     while cut off (R23).
- One commit over both kinds is decided as a whole (R10). A decided key takes no merged
  writes (R1-6), except the adds a host names that cannot disturb what was decided: a
  plain add to a list or set that became decided only through pops (R21).
- Leases are one-winner things and live on an agreed register (R1-6).
- Each host picks its default level, offers a one-node level so nothing is forced to
  refuse, and may answer its own client "not confirmed" when the level in force requires
  a spread that was not reached; the write is still kept (R1-6).
- Named exception (R1-6): a mounted file system may wait a bounded time and then answer
  an I/O error, the deadline a mount option that may be nought; blocking locks block as
  POSIX says.

### 3.5 Sets that lose their holders

- A set that lost more than half its holders is re-formed automatically once the lost
  holders are retired by the cluster's majority; the survivors' data stands, and it is
  reported that decisions only the lost holders held may be gone. A lost holder that
  returns brings late data for the host, never merged blind (R15).
- To make that safe, a member cut off from the majority of the cluster stops voting in
  its sets before it can be retired: a fence by elapsed time, shorter than `dead_after`
  (R15). A held member keeps its seat in the sets of the spaces the hold names (R26).
- "Gone for good" is answered when every holder has answered none or been retired; until
  then the answer is "copies not in reach", naming the silent member, at once (R15).
- An object nothing refers to is removed only when every member has answered that it
  refers to none, or has been retired. A wait ended by retirement, not a refused
  operation (R16).

### 3.6 A cluster that lost its majority: founding again

- A force is an explicit operator act for a cluster that has lost its majority, and it
  is the same act as founding over: the nodes that remain become a new founding made
  from their stores, and its first record carries the old member list. There are no
  forks (R26, reversing R1-6 and R24 on this point).
- A node of the old cluster that returns and cannot decide by itself joins the new
  founding by itself, as a former member: its merged data is late data for the hosts and
  its decided values are handed to them. If both sides are alive and can decide, nothing
  is automatic: each refuses the other by name, the operator is told, and the operator
  rejoins nodes. Which side stands is the operator's choice (R26).
- A returning node that could decide by itself (the first of a pair) but has decided
  nothing since the version the new founding was made out of, because it was down and
  not cut off and working, joins by itself as well (R27). A decision made while cut
  off is a decision in a set of any size, a set of one member included: such a node is
  refused by name and the operator moves it (R28, "No exception").
- The new founding keeps its deletion marks, finished writers' marks and records of ends
  against every old member until that member rejoins or an operator declares it gone
  for good (R26, Dagda's condition).
- Objects that existed at the founding are kept for a settable time after it (30 days unless set otherwise, R28), then
  collected as usual. A member that returns later may bring references to objects that
  are gone; they go to its host as late data (R27).
- A promise made before the founding (a lease, a run-once fence, a sale) is not claimed
  across it: an answer names its founding, and numbers given to outside holders rise
  across a founding but two foundings made from one are not ordered against each other.
  A host is handed each decided value as the new founding found it and what a former
  member later brings. A host may add its own line to the act's warning (the ruled
  reading is "a run-once promise holds within one line", R19; that numbers rise across
  a founding and that sibling foundings are not ordered is Dagda's R26-5, section 11
  item 25).

### 3.7 Names and identities

- Every named thing has an identity beneath its name. Cluster, domain and name identify
  storage spaces only. A thing a host creates by an explicit act gets a random identity
  when it is made, even on a cut-off node; a retry carries the same identity; each host
  states which of its kinds work this way, and a kind whose name really is the thing may
  still merge as one (R20).
- A unique name inside one cluster: accept now, confirm the name when decided, first
  decided first; the loser is kept whole under a marked name, never dropped, never
  merged into the other; an administrator may rename or remove it, and may join it except for people's
  accounts, which need proof from both people (R13) (R10, R12,
  R16). A client, mount, grant or token that last saw the loser's identity is refused at
  the old name with a reason that gives the marked name (R12). A rename is two
  steps of one act: the thing keeps its old name until the new one is decided its own,
  so that a rename that loses goes back to the name it had; until then the new name is
  shown marked `name_unconfirmed` and the claim to the old one stands (Lugh); except where another thing
  asks for the old name, which is then let go at once, and a rename that loses after
  that is kept under a marked name like any loser. Without the exception two things
  that swap names with no majority in reach wait on each other for ever (Ilmarinen;
  mechanism, inside "first decided first").
  Any node may finish it, not only the one that made the change (Aonbharr). A claim's
  value is the thing's identity and the version of the whole merged record that holds the
  field that asked for the name, as the store gives it: opaque, with one comparison that
  answers covers, does not cover, or cannot say (Dagda). A host may use stamps of its own
  for the field in its place (Lugh). A node gives up a claim, by a compare on that one key
  against the value it read, when its own copy covers the claim's version, no value that
  copy holds asks for that name, and the name it asks for now is decided the thing's own,
  or it asks for none (Aonbharr), or the thing is removed, or another thing asks for the
  old name. "Cannot say" never frees a claim: it is the operator's act below. Where two
  cut-off sides both gave one thing the same name, the merged record covers the claim and
  still asks for the name: the claim stays, the name shows `name_unconfirmed` until any
  node has rewritten the claim, and it goes on serving (Aonbharr). A change of name made
  with the names' set in reach may be one decided change over both names, which leaves no
  old claim (Epona), or two of one name each, the new name first (Lugh). A thing that takes a
  name back rewrites the claim with the later version, and the name is unconfirmed until
  that is decided, so a node with an older copy can free only a name nobody was shown as
  confirmed. An absent thing is no evidence: only its removal's marker is, so a host gives
  up a removed thing's claims while the marker lives. A host's own entry that says "removed",
  written in the removal's commit and kept until the claim is freed, serves as the marker
  where the thing's id is random and never used again and the copy holds no live thing
  under it (Ilmarinen). A claim whose version no copy
  left has (the write was lost with its node) is freed by an operator's act the host
  registers (section 5).
- A web host name claimed by two cut-off members goes to the first decided claim; the
  loser's site is kept whole under a marked name and the operator is told (R20). An
  exact name wins at once over an older wildcard (R21).
- A name fixed by an outside protocol (a DNS zone, a SIP realm) made on two cut-off
  members merges item by item, both sides' secrets stay valid, and only an item both
  changed differently is kept both ways (R13).
- One thing of the same identity changed on two cut-off members merges by the host's
  rules (R12).

### 3.8 People, credentials, administrators

- Administrators and the sign-in method are cluster data from founding; a node's
  settings seed them once. Afterwards a node's own setting is a logged break-glass,
  reported cluster-wide. A node with nothing configured grants nothing (R13). Which kind
  of data they are, and where they live, is a choice of section 11.
- Removing an administrator is final (the maintainer, 2026-12-26). Each administrator is one
  record under a random id; its removal beats any edit of that id, however late the edit;
  adding the person again makes a new id. Other edits are later-write-wins. A removal
  reaches a cut-off side when the sides meet. The space is declared so that a removal
  wins and its marker is never dropped, a policy of the whole space (Dagda), so the space
  holds administrators and nothing else that is removed, expires, or has its key used again.
  This binds a host that removes through the store's own marker. One that ends a record by
  writing a value, or by an entry of its own that is kept for good, under a key never used
  again, meets the ruling without it and may keep its administrators where it likes
  (Ilmarinen, Lugh, Aonbharr); a hash of a random secret is a random id.
- The seed is written once, by the node that ran the founding act and by no other, at its
  `member` event with the cause founded, and never read
  into the space again (Mimir): else a removed administrator still named in a node's file
  comes back at the next start. Each seeded record's id is derived from the founding's id
  and the entry's sign-in name, never from its place in the seed: a file edited between a
  run that stopped half way and the next would give one id to two people (Macha, Mimir,
  Kvasir, Lir). A thing with no name of its own, a token, may take the hash of its secret
  (Aonbharr). This binds a seed taken from settings; a first administrator made by an
  operator's act is an ordinary act with a random id (Lugh). A run writes only the ids that have neither a record nor a removal's
  marker, so it never puts back an old password or a right since taken away. When all are
  written it writes a mark, "seeded", in the same space: never removed, never expiring, its
  key never used again. The founding is told once, so that node, starting with its own
  stores whole and no such mark in them, goes on with the seed it began (Mimir, Kvasir).
  Its own copy is enough to judge by, since nobody else seeds (Ilmarinen). A node that was
  restored, or whose stores were lost, never seeds of itself: its copy may be older than
  its seeding, and the seed's new stamps would beat later edits (Lir). Then, and where that
  node is gone for good before it finished, an operator starts the seed by name on a node
  that has caught up, under the same rules.
  A founding over old stores seeds nothing where the old state held administrators in any
  form, a space of this store or a record of the host's own, which only the host can say:
  the new founding's id would bring removed administrators back under new ids (Mimir,
  Macha). They are carried over instead, once, by the node that ran the act, under the same
  marks and the same rules: a second node doing it later could put an old password back
  under a new stamp (Manannan). Where it held none, as in a cluster upgraded from an older version, the node that
  ran the act seeds (Lir). It judges once, before it writes anything, from the copies of
  every node the founding names, each read or known to hold none, never from its own empty
  copy; a copy it cannot read means no seed yet, told to the operator. It writes the answer
  first, "seeding", "carrying over" or "nothing to seed", beside where the other mark goes, so a run cut
  short does not take its own first records for the old state's. The break-glass setting
  above is that node's own: it is never written into the space.
  Removing an administrator stops that too (the maintainer, 2026-12-26: "Removal stops it"): a
  node's own setting that names a removed administrator grants nothing there once the removal has
  reached that node. A node that is cut off goes on honouring its setting until then.
  A removed record has a random id and a setting has only a sign-in name or a secret, so the
  removal writes, in the same change, a small record of its own that says the setting of that
  name, or of that token's hash, is stopped (Mimir, Lir). Its key is derived from the kind and the name
  or hash alone, with no founding's id in it, so it is found by a node with any setting and still found after a
  founding again. It is an ordinary written record: it needs no removal marker on a key
  never written. It is never removed, does not expire, and is written whether or not any
  setting has the name. A node asks for it before its setting grants anything, and a seed passes over
  a name that has one; administrators carried over bring theirs with them. So a removed name never works from a
  setting again, with a new password either: break-glass after that takes another name or another
  token. Adding the person again in the cluster's data is untouched, for it reads no setting.
- Proof beats order: a confirmed address or provider identity keeps a name over an
  unconfirmed one; joining two accounts needs proof from both people (R13).
- The marked copy of a user (the loser of a name inside one cluster) is kept whole with
  its rights and what it owns, cannot sign in until an administrator acts, and its sessions
  and tokens end (R12).
- What rounds nine to thirteen ruled about people, credentials and administrators across
  a merge of clusters has no subject since R24.

### 3.9 A lost disk, a restore, a late return

- A node that lost everything is a stranger: it joins as new, and its old id is retired.
  An id kept with its stores lost is a new incarnation, recorded in the list, and does
  not vote until it has caught up (R1-6).
- "Founded with nothing yet" and "stores lost" are two states. A lone node that once
  held data and finds none says so and refuses the lost data's reads and writes, by
  name, until it meets a holder or an operator tells it to start again without it (R14).
- What a returning or restored node brings that lies at or below a space's dropped
  frontier (3.10), and that the cluster does not hold, is never merged blind: it is
  handed to each host's merge marked "late" (R10). The test is by position and never by
  how long the node was away (Manannan, Dagda). Late data ends when the host answers each item;
  unanswered past a stated time it goes to an operator. Never dropped by age alone (R13); a host's
  own answer may be to leave the item out: a retained message older than its window that
  the cluster does not hold is left out and logged (Lir; the maintainer, 2026-12-26).

### 3.10 Deletes

- A delete the cluster saw always wins, over what the cluster had seen. A write made
  afterwards on a separated node merges by the ordinary rule. Expiry is not a write. A
  restored backup takes a new writer id (R1-6, R7). The design is Dagda's. A merged
  removal's marker is dropped at the earlier of two: when every member of the set has
  merged past it or been retired, and when the space's window has passed. The second is
  safe only by 3.9: what a member still away brings from below the frontier is handed
  over as late, never merged (Lir). The space's
  dropped frontier moves at either drop, merges as the greater, and is the one
  position a host reads to learn that a removal can no longer be lost (Dagda,
  2026-12-26, for Mimir's keys that end a minute after they are made; merged spaces
  only, and apart from 4.7's decided removal record).
- A commit that names stored data of which no copy is in reach is accepted; if the data
  was collected meanwhile the thing comes back "named, and gone", a named answer (R11).

### 3.11 The clock

- A wrong clock never refuses a write. A node that can see peers and finds its clock
  beyond a bound stamps with the cluster's time and tells the operator. A write arriving
  at a merge stamped further ahead than the bound may not win by its stamp: it goes to
  the host marked "clock out of bounds" (R11).

### 3.12 Numbers

- Numbers unique across the cluster: accept now, number when decided, in one agreed
  order. Where an outside protocol needs a number in the reply, the host gives one from
  a block that belongs to that node alone. Each host says which of its numbers are
  decided; a number's printed form is fixed (R14). A block of a
  node's own numbers is taken by a decided change of one counter, named by the system
  and a name, so blocks are dense from 1 (nought is never given) and a number once
  given is never given again: not across a restart, a new incarnation of the node or
  the system, a retirement and joining again, or members coming and going. A number
  can come again only where decided state itself was lost, and then the host is told:
  a formation opened with a reported loss, a founding again, and the stated gap of a
  lone decider restored from a copy (4.8). A node that reaches no deciding half is
  refused a new block, `no_majority`, with nothing pending (the pending mark is the
  agreed order's alone); the blocks it has stay its own, so a host that must number
  while cut off takes blocks ahead (Ath; mechanism). Where decided state was lost and two
  things then carry one number, the one made first keeps it and the other is given a new
  one, logged (Lugh's accounts; the maintainer, 2026-12-26).

### 3.13 Spaces

- Every space says its kind when opened, merged (naming its merge rule) or decided; one
  that names neither is refused at open. Such a space in an existing store becomes
  decided when the cluster is founded over it (R17); section 11 asks that the host may
  name the kind then.
- One space opened with different settings on two cut-off members: the earlier opening's
  settings stand; the other side's writes go to the host marked "options differ" (R17).
- A finished writer's mark is dropped once every member of the set has merged past its
  last write or been retired (R17).
- Ending a whole space is decided. The agreed record of the end carries a count for that
  name; a space made again is a new one, and a write for the old one arriving later is
  late data. Deleting items inside a space stays merged (R18). A space's identity is the
  cluster's identity, its domain, its name and that count; the cluster's identity is not
  written into the id: a store is bound to its founding once and a session states it
  once, and the id's bytes are the domain, the name and the count (R26).

### 3.14 The boundary

- A host's decided data lives in Dagda, on Dannan's engine: one store with a kind per
  space and one commit over both kinds. Dannan stores nothing of a host's. A host with
  its own storage may still use the engine directly (R16).

## 4. The mechanisms

Everything in this section is mechanism: this session's design for carrying the rulings.
Where a review of draft 3 found a hole, the answer is marked with the finding it
answers: "safety B1" to "B6" and "G1" to "G21" are the safety review's, "feas." the
feasibility review's, "conf." the conformance review's, a host's initial and number a
host's (K Kvasir, S AthenaSIP, M Macha, A Ath), "Dagda" Dagda's.

### 4.1 The list is a chain

The agreed list is a chain of records. Record 1 is the founding. Each later record is
one change and carries the hash of the record before it. The list at a version is the
chain read up to that record. Versions only rise. Every member keeps the whole chain,
durably; it is small (one short record a change).

A founding has an identity (the founding id) and a generation: 1 for a cluster founded
new, and one more than the founding it was made over. Everything a node keeps or sends
belongs to one founding: its chain, its stores, each session, each ballot, each
formation and each lease number. A message or a store of another founding is refused
whole (today's handshake and agreement requests already refuse another genesis).

Records:

| Record | Carries | Placement reads it |
|---|---|---|
| `founded` | the founding id and generation; the first list in order, each member with the fields of a `joined` record; the founding it was made over, if any (its id, generation and the version it was made out of, and the ids of that one's own ancestors); former members (old members not carried on, each with the founding it was last of); the stamp; the settings; the placement function's version; for a founding made over old stores, the kind and merge rule of each existing space as the hosts name them, and each existing domain with its object classes and their settings (4.1) | yes |
| `joined` | member id, node incarnation, and for each hosted system it runs: holds heads or not, stores objects or not (a space is held by members that hold heads, which may be more than those that store objects), capacity as the size offered and changed only by an operator's act, never free space, stored-format version, capabilities, that system's incarnation; whether it came as new or as a former member, and of which founding | yes |
| `system` | a member's change to one of those per-system fields | yes, if it changes a field placement reads |
| `incarnation` | a member, and either the node or one system; the new number; the cause | yes |
| `silent` | a member, and the cluster time since which it has not been heard | no |
| `returned` | a member marked silent is back; proposed only by that member | no |
| `leaving` | a member has asked to go; it is placed in no new formation | yes |
| `retired` | the member; the cause (silent, stood down) | yes |
| `hold`, `hold_ended` | a member or "any member", the system holding, the spaces named, the reason | no |
| `gone` | a former member is declared gone for good, by an operator | no |
| `space_settings` | one system's change of settings (replica count, spread, capabilities needed) for any number of its spaces, each by identity with its settings count, or for a domain: a domain's entry sets every space of that domain with no entry of its own, and the settings that domain's objects are placed by. An entry whose count is not one above the present count, or that names an ended space, or that lies at or below the version its space was born at, has no effect, read alike by all | for that space's sets only; it does not change the placement version |
| `setting` | `dead_after`, the heartbeat, the fence time F, the guard G, the two clock rates, the notice time, automatic retire on or off, the time objects are kept after a founding again, the placement function's version | only the last |

Not in the list: a space's birth, end and count (Dagda's, in the domain's directory,
4.7); a clock incarnation (4.10); administrators (section 11). A change of a space's
settings after its birth is in the list, and is the one thing of a space that is
(4.7; section 11 item 34).

The placement version of the list is the version of the newest record that placement
reads. A hold, a silent mark, a return or a declared-gone member does not change it, so
they move no set and restart no repair. A `space_settings` record does not change it
either: the version a set is placed at is the newer of the placement version and the
version of the newest `space_settings` record for its space, so one space's change
moves that space's sets and no other. "Newest" counts only an entry that has effect.

- Objects belong to a domain and are placed by the domain's settings. A
  `space_settings` record naming a domain moves the version that domain's objects are
  placed at and no other domain's, and Dagda's repair record cites that version (Dagda;
  safety G42). A merged space with no decided calls has no directory entry; its
  settings count is read from the chain alone, nought at birth (Dagda).
- A domain is made and ended while the cluster runs, and not by a list record (Ath: a
  volume a domain; Dagda: a host that makes and ends volumes as ordinary work must not
  add two records a volume to the chain). Each system that stores has one catalogue
  of its domains: a root directory, a fixed table of sets whose size and replica
  count are carried by the list record that first shows a member running and storing
  that system (`founded`, `joined` or `system`) and never change (safety G45). The
  replica count is a wanted count, filled as members that store the system join, as
  any set's is, and three unless the record says otherwise (Kvasir). That record also
  carries the domains the system declares fixed, each with a random identity drawn
  once by the record's proposer, so that two cut-off members of one founding never
  make one fixed domain as two (Mimir). A fixed domain declared on a node that the record
  carrying its identity has not reached (a member cut off when its system first
  declares the domain) is refused by name, `no_entry` naming the domain, until the
  decided identity reaches the node: the node makes nothing under an identity of its
  own (the maintainer, 2026-12-26: refuse by name; safety P8; the name is Dagda's). An
  event tells the system when the identity arrives, so that no host tries again on a
  timer (Macha).
  A founding over old stores carries the
  identities its stores already have; an identity is drawn only for a domain made
  new (Dagda). A
  domain is born by a decided, unchanging entry in the catalogue, as a space is born
  in its directory (4.7). The entry carries the domain's random identity, the size of
  its own directory table, which may be one, and that directory's replica count, its
  object classes (below) and the settings its objects are placed by. A member with no
  entry opens nothing decided of the domain. Making a domain moves no placement
  version and restarts no repair (Dagda). Ending one is decided, as a space's end is
  (R18). The end entry carries the digest of an end summary: by space and writer, the
  highest number the ender had merged; a writer's change carries its earlier ones, so
  the highest number merged covers the lower (safety P10; Dagda). For a space of the
  domain the ender does not
  hold, the numbers are those of a member that holds it, asked before the end is
  offered; a space none of whose holders the ender reached is named in the summary
  as not covered, and only that space is handed whole (Dagda). The summary is an object the entry names, so a
  deciding half of the catalogue set holds it before the end is decided (the owner's
  check, B4), and every member keeps it, numbers only, until the entry goes (Dagda).
  From the end the domain takes nothing and answers nothing. Each member answers once
  for the domain: "nothing late", or "late, and these objects are named". What it
  holds that the cluster had not seen at the end (a write the summary does not cover;
  an object a late write names, or one put on this member that nothing the summary
  covers names) it hands to the host as late data, named (R13; Ath: a day of writes in
  a volume the majority ended is not dropped unnamed). The domain's objects and key go
  when every member has read the end or was retired, the moment the entry goes (R16),
  and not before: a late write may name objects the cluster had seen, as a file
  changed while cut off still names its old extents (Dagda). What late data names is
  kept past that moment, until the host answers or an operator ends it. A member with
  nothing late walks no references. A retired member that returns after the entry has
  gone is answered "named, and gone" for what was dropped (R11). The cost: an ended
  domain's bytes are freed only when the last member has read the end or was retired. A domain that a returning, retired or
  former member holds and the catalogue does not know, whether ended and gone or made
  cut off and never decided, is never made again by itself: its data goes to the host
  as late data, said to have no entry and whether its entry was known decided on that
  node, and is never dropped unasked (Ath, Dagda). The host answers in one of two
  ways. "Decide this entry": the entry is decided as its maker fixed it, under the
  same random identity and with the same settings, and the domain's objects and
  merged data stand where they are and are placed and repaired from then as any
  domain's, so every mount, grant and reference that names the identity holds (Ath: a
  node cut off for longer than the silent time is retired, so a volume made cut off
  often comes back this way holding a user's only data). Or "end it": the data is
  the host's to take or drop. Deciding is the host's explicit act and never happens
  by itself; it is refused by name, `domain_ended`, where the catalogue still holds
  the domain's end. Whether the entry was known decided on that node is evidence and
  not a verdict: known decided with no entry now may be an end since gone, or an
  entry lost when its catalogue set was re-formed with a loss; not known decided may
  be never decided, or decided by a peer and ended unheard. So the host is given the
  catalogue set's loss mark beside it. Until the host answers, local reads and merged
  writes of the domain go on at that node, as for a former member that holds stores
  (4.9), and what is written meanwhile stands with the rest; its decided calls are
  refused, `domain_not_decided`, until the entry is decided (safety P7; Dagda). A
  write there meanwhile is taken and held at that
  node only, and its evidence says one copy, here: a write that asks for more copies
  falls short of its spread, which is a report and not a refusal (3.4; Ath,
  Ilmarinen, Dagda).
- Deciding a brought domain's entry is no new path (Dagda): it is the former member's
  join with brought data, for a whole domain (4.9). The decided entry names the
  bringer and carries the digest of a brought summary (by space and writer, the
  highest number the bringer held), an object the entry names, as an end carries its
  end summary. Dagda keeps, for a domain to be, the nodes it was ever placed among,
  and the brought summary names them: an object the bringer does not hold answers
  `copies_unreachable` until each of them has returned or is marked `gone`, and
  "named, and gone" only then (safety P7; Dagda). Until the bringer has told that
  its objects stand at their owners,
  `read_handover` answers the domain's object reads (held, brought, or "named, and
  gone"), every member's repair record carries the domain as an exception, and the
  bringer out of reach is `copies_unreachable`, never "not found". What arrives
  later from a writer of before the deciding and lies above the brought summary is
  late: handed to the host, never merged. Else a second retired member, returning
  with writes the cluster had seen before an end, would merge them back unasked. The
  domain's decided spaces do not stand, since their sets are gone: they open anew in
  the present formation as at a founding over, what the bringer holds being the
  opening level, from one member and marked as possibly behind. Only objects and
  merged data stand where they are. Once an end has gone the catalogue cannot tell an
  ended domain from one it never knew, and keeps nothing to tell them by, since ends
  kept for ever would grow without removal. So this act may bring back an ended
  domain, with only what the bringer holds, and an object its data names and it does
  not hold answers "named, and gone" once each node the brought summary names has
  returned or is marked `gone`; the host's answer is worded so that the host
  knows the domain may have been ended (ruled in round thirty; section 11 item 44). A founding again carries the domains that exist then, each with its first
  object settings, named at the act or read from the nodes; where nodes differ and
  none is named the act is refused, and there is no silent default (Macha).
- A domain made on a cut-off node (R20). The entry-to-be (identity, table size,
  counts, object settings) is fixed by its maker and travels as merged data: the maker
  and the peers it reaches take the domain's merged writes and objects at once and
  place by it, so a cut-off side of four does not keep a new volume on one node
  (Dagda). The decided entry is the maker's, unchanged, and follows when a deciding
  half of its catalogue set is in reach; the identity is random, so nothing is
  judged. Only the domain's decided calls are refused meanwhile, `no_majority`;
  where the maker is not a member the refusal is the one of late data (above),
  `domain_not_decided`, and not `no_majority`, which is false with a majority in
  reach (safety P7; Dagda). A
  domain told to no peer is dropped only by its host's explicit act: it may hold a
  user's only copy (Ath). The entry-to-be names its maker's incarnation and the
  list version it was made at. Its maker drops it when it reads the entry or the end,
  and takes it back from no one; brought by any other member it is late data. The
  catalogue set accepts it only from that incarnation, a member at every version
  since by the chain; any other brings the domain as late data (above). A node whose
  stores were restored offers no entry-to-be; what it holds of them is late data
  (safety P6; Dagda).
- Object classes (Dagda's; ruled in round twenty-nine, "Classes in one domain"). Kinds of object
  with different counts (Macha's film and control objects; any host with bulk and
  metadata) are one domain with a small fixed set of object classes named at its
  birth, each with its count, its spread and the capability its holders need (Macha: a
  node whose record says it holds no film still holds control objects; 4.11). A write
  and a reference name the class, and a
  class's settings change by `space_settings` naming the domain and the class. They
  are not two domains: a value in one naming objects in the other would make a holder
  in one domain keep objects alive in another, and collection does not cross a domain.
  Objects already stored when a domain first has classes (a founding over old stores)
  take their class from the store first: a released store keeps two kinds apart, and
  an object's kind is read from where it lies; the founding names the class each kind
  becomes for a domain. A finer split is the host's naming, and until named an object
  stays in the class the act gave it. An id written under two classes is held for
  each (Dagda). An object neither rule reaches is of unknown class: it is kept at
  every copy, and until its class is known it may be copied to more holders and is
  never removed from one; an end takes an object of unknown class with the rest
  (safety P10; Dagda); the proof on a copy (4.9) counts objects by class (Macha).
- What a domain costs (Dagda). A node pays a key, an entry and the roots of its
  ledgers for a domain: no file, thread, pool or timer of its own. A set with no round
  in progress and no register lease held costs no message and no timer, since the
  fence is the node's lease on the list and not a lease for each set. Sized for
  thousands of domains a node; not measured.
- A host's register table changes its settings only by `space_settings`; its slot
  count is fixed at birth. A shared placement name is fixed at birth, is an input of
  `place` and stands in the birth entry, or, for a merged space with no directory
  entry, comes from the host's open, a differing open meeting `options_differ`
  (Mimir); spaces sharing one have equal settings, so an
  entry for one of several under one name is refused unless the record carries them
  all (Mimir; safety G45).
- Pacing. "One at a time" in the rulings is for join, retire and stand-down. One
  `space_settings` record may carry many spaces of one system, or a domain, and that
  is how a policy is changed: a host with a space for each tenant does not make a list
  step for each. A proposer holding `silent`, `returned`, `retired`, `incarnation`,
  `joined`, `hold` or `hold_ended` goes before one holding `space_settings`, and the lease on the list is renewed
  between steps (safety G41; Kvasir, Mimir, Dagda).
- Growth. The chain grows by a record for each change, for ever, ended spaces
  included, unless it is folded. The fold this design has is a founding again: its
  record 1 carries every live space's changed settings and their counts, and entries
  for ended spaces are left behind. A host's space identities now stand in Dannan's
  chain, as the names in hold records already do (section 11 item 34).

The order of members is the order of record 1's list, then of the `joined` records. A
retired member leaves the order; the next becomes first. A node's id is one type
across Dannan and every hosted system: sixteen bytes, ordered by its bytes, with one
text form of thirty-two lower-case hex digits.

One step. The record at version v+1 is chosen by the members of the list at version v.
The chain has its own small acceptor for this, beside the engine that serves the data
sets (feas. 11): the engine reads its voters from the slot being changed, and a step's
voters must be read from the record the step is made out of.

- The counted group for the step out of v is every member the chain at v shows as not
  retired, counted by the deciding-half rule (4.2). It is a function of the chain alone.
  A member that is restored, has lost stores or is behind is still counted; it may not
  answer (safety G13).
- Every message about a step names the founding, the version v and the hash of record v.
  A member that holds a different record at v refuses with `chains_differ` at once and
  tells its operator (safety G13).
- A member votes on the step out of v only while v is the newest version it holds. A
  member that holds a newer one answers with the records the asker lacks. A member that
  does not yet hold v asks for the records it lacks, checks that each names the hash of
  the one before, and only then votes.
- A member keeps its promise, and what it accepted, durably before it answers. It has
  "voted out of v" when it has accepted a record for v+1; a promise alone is not that
  and stops no acknowledgement (safety B12), so there is always a record to complete.
  A voter never refuses a record for what it says: a record already accepted is
  completed (safety B11). A step is write-once: a proposer that finds a record already accepted for v+1 by any
  member proposes that record, never its own, and a record once chosen is never
  replaced (safety G13).
- Any member may vote on a step, and may complete one already accepted somewhere,
  whether or not it holds the fence's lease (4.6): a step is safe by its own count, and
  a step left unfinished by a crashed proposer must be completable by whoever is left
  (safety G11). A new step needs the pacing below, which is nearly the lease. A step is
  refused, `no: no_majority` naming the list, only when a deciding half of v does not
  answer.
- Steps are paced: a member proposes a new step out of v only after a deciding half of
  v has acknowledged v to it (4.6), and not sooner than one heartbeat after it learnt
  v. Completing a step already voted for is not paced (safety B3).
- Two proposals for one version are settled by the round: one record is chosen, and the
  other proposer reads it and proposes again on top of it, if its change still applies.
- A step is one change. Nothing in the chain's safety needs that; it is the ruling, and
  it keeps each version's meaning plain.

Why this is safe: record v+1 is one write-once decision, made by a group fixed by the
chain at v, under one counting rule in which any two deciding halves share a member. So
within a founding there is one record for each version and the chain never branches.
Nothing rests on who is reachable, on time, or on two versions' majorities overlapping.
What can break it is a member that has forgotten its own vote (4.8).

Size. The list has no fixed bound below the width of a count on the wire. The engine's
voting groups hold sixty-four members today; that bounds a data set, which is a few
members, and not the list, whose acceptor is its own. A decided set asked for "all who
store" where more than sixty-four members store is placed on sixty-four of them by the
placement function; a merged space has no such bound.

A node reads the list locally, always, at the version it holds. Reads never wait.

### 4.2 A deciding half

One function, used for the list and for every set: given an ordered group, a subgroup
may decide if it has more than half the group, or, in a group of even size, exactly half
including the group's first member. Any two deciding halves of one group share a member.
It answers "may decide" only. How many nodes hold a result is a separate, real count,
carried in every decided answer.

The order of a set is the list's order among the set's members, never placement's rank
(4.7). So one membership has one order, and two nodes can never hold two first members
for the same formation (safety G14).

### 4.3 The life of a node

| State | Meaning | Leaves by |
|---|---|---|
| `not_founded` | never founded and never a member; it holds no store and serves nothing | the found act here; or joining |
| `unfounded` | holds identity and data from an older version, no founded record | an operator's founding over (4.9), or joining a founding that lists it |
| `joining` | has asked; its `joined` record is not yet decided | the record decided: `member` |
| `member` | in the list, not retired | `retired` |
| `cut_off` | a member with no lease on the list (4.6) | the lease regained |
| `stores_lost` | a member one of whose recorded stores is missing or changed (4.8), for that store only; with a holder in reach merged writes and object writes are taken at once into the new store, as a new writer under new writer ids (Dagda's row S11; Ilmarinen, Macha); only a node alone refuses them (R14) | the store found whole after all, while its incarnation has not been replaced; a new incarnation of that system, decided, into which the system's whole stores are carried in place (Macha); or an operator's "start again without it" |
| `store_unavailable` | a recorded store cannot be read now (not mounted, refused by the system); nothing is known lost | the store read, or an operator's act that declares it lost (then `stores_lost`) |
| `restored` | a member whose state was put back from a copy | a new node incarnation, decided by the others |
| `leaving` | has asked to go; its sets are moving off it | `retired` |
| `retired` | the list says so | joining again, under the same id with a new node incarnation |
| `former` | of a founding that a newer founding was made over, and not carried on | joining the newer founding as a former member (4.9) |
| `stranger` | wiped, or joined as new, on a machine where stores set aside remain, or where a host reports leftovers of its own (old containers, say) | as `not_founded`; the leftovers are the host's to judge, and the operator is told |

A state is told to every hosted system on the node as an event when gained and when
lost, and is readable at once, so a host never reads such a node as whole (proposed in
the record, not ruled; section 11 item 26). Several can
hold together (a member can be `cut_off` and have one store `stores_lost`).

### 4.4 Founding, waiting, joining

The found act. Run once, on one node, by an operator or by a host's own one-time setup
step; no package runs it by itself. The node makes a random founding id and writes
record 1 with generation 1, itself as the only member, the stamp, the settings and the
placement function's version; its unbound stores are bound to the founding. It is then
a member of a cluster of one and decides everything alone (rule 1). Nobody else is
asked (rule 6). The act answers "already founded", with its own exit code, on a node
that is founded, joining or a member; it refuses, naming the peer, when a configured peer it can
reach is already founded (the node should join); and it refuses `holds_stores` on a
node that holds a store bound to a founding or a store from an older version, bound
or not (that is founding over, 4.9, a different act that says so; Macha). The act can
be called through the library as well as by command, and "already founded" is a
distinct answer there too (AthenaSIP).

A kind that keeps nothing on disk has nothing for a one-time act to mark. For that kind
only, a flag on the start command founds at each start; it is refused when any peer is
configured (R27). A node of that kind that restarts under its old id has lost what it
promised: it gives no vote and no acknowledgement until a new node incarnation for it
is decided without it (Mimir). The explicit act also runs against a running, waiting node of that
kind, peers or not, which is how a memory-only cluster that lost power all at once is
founded anew; and founding again on that kind is made from a running node's memory
(Mimir).

Waiting. A waiting node stays up, says which command founds it, and tries its
configured peers. One that is `not_founded` (new, no store) serves nothing: every
operation answers `no: not_founded`. One that is `unfounded` (stores from before, no
founding) serves merged reads and writes from the stores it holds, under the access
checks its host can make from them; decided operations answer `no: not_founded`; what
it writes merges when it is founded over or joins (R27). It also answers local reads
of decided values it already holds, marked `behind`; strict reads are refused (section
11). "Write" here means cluster data: a waiting node of either kind still keeps its
own identity, keys, logs, status and its host's local files, and a host's local file
never makes a new node look like one with old stores (Macha, Lugh, Louhi, Manannan). It
serves alone: it exchanges
nothing with its peers until it has a founding, so a write is kept at one copy and the
answer says so (a host may refuse such a write instead: a mail host puts intake off with
its protocol's own "try later"; Anghammarad, the maintainer, 2026-12-26), and the released wire and membership by hearing stay out of the new
build (Dagda; section 11). Leases are refused there, and so are writes to a space that
has no merge rule, since that space becomes decided at the founding. The merge rule
that counts is the one the new build names when it opens the space on the waiting node,
since several released stores record none (Manannan, Lir, Fintan, Anghammarad). It is
recorded once on a node, at the first open that names a kind; a later open there naming
another is refused `options_differ`, and `no_merge_given` answers only where an open
names no kind. The found-over reads those records and does not ask again; where the
nodes' records for one space differ the act refuses, naming the space and the nodes,
before it changes anything, and a node absent at the act that recorded another rule
meets `options_differ` at its join, the founding's standing (R17). This covers only
the spaces a host opens before the act: for the rest the host names the kind at the
act, which also takes one kind and rule for every existing space of a domain, with
exceptions by name; a space nothing was said for becomes decided (R17). After its
first write on the new build a store is not read by the old build (Dagda). A waiting node's
states are readable by its host, and it never reads as whole or caught up (Macha,
Louhi). The operator's text says changes made there stay on that node until the act
(Lugh). The upgrade order
(every node stops once, the new build goes on all, all start and wait, the act is run;
Ilmarinen, Manannan) keeps that gap short: the nodes wait, serving as above, only from
their start to the act.

Joining. The joiner shows a member its id, its node incarnation, what it runs, and the
founding its state is bound to, if any. A joiner whose contract or wire version cannot
be served is refused with `version_refused` and no record is made. The cases:

- Bound to no founding: an ordinary join. Any member proposes `joined`. Once the record
  is decided the joiner is given the chain, binds its stores, and is a voting member of
  the list. A joiner asks one founding at a time and keeps durably which it asked,
  before it asks, so a restart does not make it ask another; a `joined` decided for a
  node that bound elsewhere all the same is an absent member there, retired as a
  silent one, and where automatic retire is off the operator is told. An `unfounded` joiner, with
  stores from an older version, joins only a founding that lists it or that names its
  old cluster's identity as the one it was made over; any other refuses it,
  `other_cluster` (R24; Macha). What it holds then merges. It enters data sets only as
  placement puts it there, and votes in a set only once that set's new formation has
  opened with it (4.7).
- This founding, and the list shows it a member: it was away. It is given the records it
  lacks.
- This founding, and the list shows it retired: it first durably closes every formation
  its old seat sat in (4.7; safety G1), then joins again under its id with a new node
  incarnation. Whether what it brings back is late is Dagda's judgement, space by
  space, from what the space has dropped and what the returning member has merged
  (section 10); decided state it holds from formations the cluster has since closed is
  late data for the host.
- A founding that this one was made over, directly or through others: 4.9, whether
  the list names the node as a former member, as carried on, or not at all (a member
  the old founding gained after the version this one was made out of), provided its
  chain agrees by hash with that ancestor.
- Any other founding: refused, `no: other_cluster`, naming both foundings; the operator
  is told on both nodes. Making the node new is the operator's act on that node: it
  sets the node's stores aside, never opened or bound again and deleted only by the
  host or the operator. Stores set aside do not count for `holds_stores` or for the
  cases above, and the node reads `stranger` while they remain, or while a host reports
  leftovers of its own there (its old containers, say): Dannan sees its own stores
  only, so each host is asked at the act and tells when its leftovers are gone (Louhi). From the
  asking until a system answers it, that system counts as not having said, and the node
  reads `stranger`; a word given before the act does not answer it. A system that keeps
  nothing outside its stores may say so once, when it registers, and is not asked (Louhi). The
  asking is an event to the system and the telling a call, whose last word for each
  system Dannan keeps durably outside the founding; a system says it at each start
  and when it changes.

### 4.5 Retiring

Automatic retire, three records, so that hosts are told first (R14):

1. `silent`. A member that has not heard X for `dead_after` asks the members it reaches
   whether any has heard X within `dead_after`. A member that started less than
   `dead_after` ago answers "cannot say" and is not counted. If none has heard X, and
   those who answered "not heard" are a deciding half, it proposes `silent(X, since)`.
   This is the majority agreeing (R1-6). Hosts on every node in touch receive
   `member_silent`.
2. The notice time passes (a setting). A host that must protect what X held proposes a
   hold. If X comes back it proposes `returned(X)` itself, and that is decided like any
   step: X is back only when it reaches a deciding half. Nobody else proposes it, so the
   two marks cannot alternate (safety G10).
3. `retired(X, silent)`, proposed only on a version that shows X silent, after the
   notice time. A member that has heard X since `silent(X)` does not propose it, and
   a proposer asks the members it reaches first, as for `silent`. That is the
   proposer's rule only: a `retired(X)` already accepted somewhere is completed by
   whoever meets it, and X then rejoins by 4.4 (safety B11).

With automatic retire off, step 1 still happens (the mark and its time are needed for
late returns) and step 3 does not.

A hold (R14, R26). `hold(X or any member, system, the spaces named, reason)` is a list
record a host proposes at any time, before a member is silent (a standing hold) or
after. It does not stop `retired(X)`: X leaves the list, placement and every count. What
it does is narrow: while it stands, a formation of a set of a named space that includes
X's seat is never finished without X's own answer (case (b) of 4.7 waits), and Dagda's
cleanup in those spaces treats X as not retired. Where the set's other members are a
deciding half the set moves anyway, by their consent, and loses nothing, because every
decision of that formation is then held by one of them. So a hold costs something only
in the sets that would otherwise be re-formed with a possible loss; in those, nothing is
decided until X returns or the hold ends. A host whose decided data is not in spaces
(registers in engine slots) names its whole system; the effect is the same sets. A hold
ends by `hold_ended` from the host or an operator, never by itself; while X is back and
answering it has no effect. A host may also delay its own member's `retired` at a
stand-down, with a named reason an operator can end (section 5; Manannan). It holds only
`retired(X, stood down)` and never `retired(X, silent)`: the delay is
a record like a hold, shown among the list's holds and marked a delay, and ended by its
version, by the host or an operator. A hold protects only sets not yet opened over X's seat: an
opener reads the holds at its newest version at the moment of its first opening write,
and the answer to the host that proposed the hold names any set of the named spaces
that the answering node knows was already re-formed without X; `set_reformed` tells
the rest (safety G33). It stands across a founding again: the sets it names wait
for X there as well. A hold applies to any way a seat goes (a retire, a new
incarnation), not only to a silent retire (K4).

Asked retire and stand-down (safety G9). Two records. `leaving(X)`, proposed by X or an
operator: hosts are told (`member_leaving`), placement gives X no seat in any new
formation, and X's sets move off it by their own consent with X answering (case (a) of
4.7). `retired(X, stood down)` is proposed by X, or confirmed by X, only when X sits in no open formation (only X can know that), and X
does not stop until a deciding half of the list that results holds the record. A member
that simply stops is silent, and is retired as such. Stopping one's own work locally
stays a local act and is not a membership change.

A pair. In a list of two, the first member retires a silent second alone. The second
cannot retire the first; with the first gone for good, the operator founds again on the
second (4.9).

### 4.6 The fence

The fence is a lease on the list, held by each seat for itself. "Seat" is exact: a
member under one node incarnation; in a set, a seat is that and one system incarnation
as well, and a new system incarnation ends the set seats only. A node that learns a record ending one of its seats
(its `retired`, its node or system `incarnation`) durably closes every formation that
seat sat in before it acknowledges, votes or asks to join under a new one (safety G1).

- The question. At each heartbeat every member asks every other "what is your newest
  version, and have you voted for a step out of it?", and notes its own elapsed-time
  clock when it SENT the question. The question names no version (safety B3). The answer
  carries the responder's newest version u, the hash of record u, whether it has voted
  out of u, and the records the asker lacks.
- An acknowledgement. The answer acknowledges u to the asker, as of that sending time,
  if the responder has not voted out of u and the list at u shows the asker's seat as a
  member, not retired and not replaced by a newer incarnation. A responder that has
  voted out of u (accepted a record for u+1; a promise alone is not that, 4.1) answers
  "step in flight" until it learns record u+1, whatever that
  turns out to be. A member that is `restored` acknowledges nothing (4.8).
- The lease. A seat holds the lease at a moment if, for some one version u at or below
  its newest, a deciding half of u (itself counted as of now while it has not voted out of u; from
  its vote on, as of a moment taken before the vote was written; and not at all for a
  vote kept from before it last started, whose moment nobody knows) has
  acknowledged u as of sending times all within the fence time F before that moment by
  its own elapsed-time clock, and the list it holds does not show the seat retired or
  replaced.
- What the lease is for. A member votes in a data set, and grants or renews a lease on a
  register, only while it holds the fence's lease. The member that keeps a vote checks
  its own lease after it has written the vote durably and before it answers; if the
  lease is gone it answers no (safety G12). Without the lease a member is `cut_off`:
  decided operations asked on it are passed to a member that may decide, or answered
  `no: no_majority` naming the list. Merged writes, local reads, and proposing and
  voting on list steps (4.1) are untouched.
- A member whose lease cannot be renewed because answers say "step in flight" completes
  that step itself.

What the fence gives. Take a record at version w that ends X's seat. Each step from u to
u+1 below w was decided by a deciding half of u, every one of whom, from its vote on,
acknowledges nothing for u. Any deciding half of u that acknowledged u to X shares a
member with them, and that member's acknowledgement was asked for before its vote. So a
lease X holds on any u below w ends within F, on X's clock, of the decision of u+1; and
from w on nobody acknowledges X's seat at all. Hence X holds no lease later than F,
on its own clock, after the decision that ended its seat. Because the vote is written
before the lease is checked, every vote X keeps in a data set was kept before a moment
at which X held the lease.

The guard. A formation opened over seats that are gone without their consent (4.7, case
b) waits the guard time G, on the opener's elapsed-time clock, after the opener learnt,
as decided, the newest of the records that ended them. A restarted opener waits again from its
start. The guard is long enough if

    G / r_fast  >  F / r_slow

where r_slow and r_fast are the slowest and fastest rates any node's elapsed-time clock
runs at, against true time. With G = 2F and clocks within five per cent of true rate the
margin is 0.85 F. No pause of a node matters, provided its elapsed-time clock counts the
time it was paused or suspended; a clock that stands still while the node is suspended
is outside the assumption. This is the one place the design rests on time (safety G12).

If the assumption is broken. Members of the old formation whose clocks stood still can
go on deciding in what they take for their lease, any number of times, after the new
formation opened; each such decision was answered to a caller, as the new formation's
were. Two callers can each have been told they hold one lock. When the old members
return, their state carries an older formation number and is handed to the host as late
data, never merged blind; but that is after the fact. Section 11 states this for the
maintainer.

Leases on registers. After a formation is opened without consent the set owes a lease
wait. The wait belongs to the set and is carried in its state (safety G36; AthenaSIP):
each member holding that state grants and renews no lease on any register until
(F + term) x r_fast / r_slow has passed on its own elapsed-time clock since it learnt,
as decided, the newest of the records that ended the lost seats, or, for a seat that
was restored and so has no such record, since it received that seat's close: the
later of the two where both apply (AthenaSIP). A member
that receives the state by a seed or an opening, in that formation or any later one,
waits the whole of it on its own clock from that receipt, so a re-forming during the
wait does not end it early. The wait is named by the formation it was laid at. A member that
has waited it out notes so durably, of that wait alone, and passes the state on without
it; one that restarts before it has noted so waits again. A later opening without
consent lays a new wait, which every member waits whatever it has noted before (safety
N10). Here term is the longest lease term the space allows, an option
of the space, and F, the rates and the term are the largest F, the widest rates and the
longest term of any version from the one the ended seat could last have been
acknowledged at. The longest term does not shrink under a live lease: a change that
shortens it, which is a `space_settings` record in the list and so has a version,
binds every lease a member grants from the moment that member learns it, and the wait
uses the longer term until (F + the longer term) x r_fast / r_slow has passed since
the waiting member learnt the change as decided (safety N9: a seat that had not yet
learnt the change may grant a long lease up to F after it is decided, and a wait
reckoned at the short term would end under that lease). During the wait a holder the new formation knows of is not renewed
either: what the lost seats decided last is not known, so its lease may lapse once
(the cost, item 29). While it waits a member answers `no: lease_wait` with the time
left, and an event says when the wait ends (Ath). An ordinary decided answer of the set, a
change's or a strict read's, carries the longest wait still running among the members that
answered it, nought when there is none, so a host that keeps locks as values of its own
can grant none in that time (Ath). So a
lease granted only by the lost members has run out (S1), whoever the opener was and
whether or not it lives, and no cap on a term is needed (safety G24). A term is counted
on the holder's clock from the moment it sent its request, never from the answer's
arrival. The settings: a proposer does not propose a `setting` step (the proposer's rule of
4.1) unless G / r_fast > F / r_slow, and
F below `dead_after`, hold for the new value against both the old and the new value of
the others; a lease on the list runs under the F of the version acknowledged; an opener
waits the largest G of any version from the one the ended seat could last have been
acknowledged at (safety G23; AthenaSIP). This replaces draft 3's "F plus the
longest term is shorter than `dead_after`", which ignored rates.

The figures. F, G, the heartbeat and the two rates are settings in the list that hosts
can read. F is shorter than `dead_after` (R15). Defaults proposed: F = `dead_after` / 3,
G = 2F, a heartbeat no longer than F / 4, rates within five per cent.

A pair, and one. A lone member holds the lease by itself. In a list of two the first
member holds it alone; the second needs the first.

The cost (the fence is ruled, R15; that its refusal is a case of "must involve a
majority" is this design's reading, section 11 item 24): a group cut off from the list's majority that holds a deciding
half of some set stops deciding in that set after F, and the rest cannot decide in it
until the cut-off members are retired and the set is re-formed: `dead_after`, the notice
time and G. Between those two moments nobody decides in that set. In particular a set of
two whose first member is down decides nothing for that long. Merged writes go on
everywhere.

### 4.7 Sets and formations

A set is a group that decides one piece of data: for Dagda, a space (held whole by each
holder, one register a key); for a host using the engine directly, one slot of a
space's register table. Each set is its own voting group (R25).

A name finds its set by its slot. A register table's slot count is fixed at birth,
and a name's slot is a fixed function of the name and that count: the engine's own,
or the host's scheme where it gave one at the table's birth (Mimir's hash slots).
Code cannot stand in an entry, so the birth entry carries the scheme's label beside
the count, and an open with another label or count meets `options_differ`; that
every node's build runs the same scheme under one label is the host's to keep. The
set is `place` of that slot. So a host puts two names in one set only by a scheme
that gives them one slot; a change over several registers of one set names registers
of one slot, and names in different slots are a change over several sets; and a
host's transaction record (section 5) is a register like any other, in the slot its
own name falls in, with no set of its own.

Placement is a pure function:

    members = place(the list at a version, the system, the space's identity, the slot,
                    the space's settings: replica count, spread, capabilities)

It considers the members the list shows as not retired and not leaving, running and
storing that system, at their recorded capacity, holding the capabilities needed. A
replica count of "all who store" returns every such member. It reads nothing but the
list and the space's settings, which are those of its birth entry (below) as changed
by the `space_settings` records of the list up to that version. Whether a member is reachable is advice on whom to ask
first, never who holds a copy: a silent member stays in its sets until it is retired.
The list records which version of the function is in force, and a node that does not
have that version does not place (safety G19); changing it is a `setting` step.

A formation of a set is its membership at one point. Its number is

    (the founding's generation, the list version the set is placed at)

ordered in that order, and its membership is `place` at exactly that version, in the
list's order (4.2). Both parts are read from the chain, which every member holds; no
part of the number lives anywhere else (safety B7). A set has a new formation at a number only if its membership
differs there from the formation before, except at a founding again, where every set
has a new formation under the new generation whether or not its members differ (4.9). A member's new incarnation for that system is a
different seat, so it is a difference. The generation leads so that numbers rise across
a founding made over an old one (4.9).

The first formation (safety B1). Every set has a recorded birth, so that the walk back
described below always has an end.

- A domain has a directory: a fixed table of sets, of the domain's own replica count,
  that exist from the domain's catalogue entry (4.1). Their birth is that entry,
  with the list version it was decided at; a catalogue's own sets are born at the
  list record that carries the catalogue, read from the chain. The table's size
  and the directory's replica count are written in that entry, never taken from
  a build or a configuration, so every node places a directory set alike (safety G28).
- A system's catalogue is a directory of the same kind whose entries are domains. A
  domain's identity is random and its entry never changes but to be ended, so any
  copy of an entry is the right one, and a catalogue set re-formed with a loss is
  told its entries again by the members that hold them; no name is at stake. A member
  that has read an end tells the end, and an end told by any member in reach stands
  over the entry. While a catalogue set re-formed with a loss is being told its
  entries, deciding a brought entry is refused, `directory_recovering` (safety P9;
  Dagda).
- A directory set re-formed with a reported loss may have lost a birth, a count or
  an end. So each set's own state carries its directory entry as
  last seen; a member holding state of a space whose entry is missing or older decides
  it into the directory again, and the directory serves no name of that domain until
  its members in reach have done so (`directory_recovering`); `set_reformed` for a
  directory set names the domain, so that hosts know births may be gone (safety G28).
  The stop is on names only, that is on births, ends and lookups or opens by name: a
  space already open goes on deciding, commits and locks included, and moving, since
  each set's state carries its own entry (Ath, Kvasir, AthenaSIP). Opening a space
  this node's store already holds is not an open by name, and making or opening a
  merged space never waits on `directory_recovering` (Aonbharr).
- A name born after such a loss must never be the identity of a birth that was lost
  (safety B13). So every set keeps, readable at once, its loss mark: the formation
  number of its newest formation that opened with a reported loss, with the cause and
  the seats lost (nought if none; Louhi). It is a formation number, read from the
  chain, so a later loss cannot take it back: a formation that opens with a reported
  loss sets it to its own number, an opening at a founding again included, with the
  cause (Louhi). A formation opens with a reported loss whenever it opens by case (b)
  or at a founding again, that is whenever `set_reformed` is raised for it, whether or
  not the walk went past a formation (safety N7). The count a name is born with carries the loss mark
  of its directory set then in force, as a count above nought carries its founding.
  That is for decided spaces. A merged space's identity never depends on the
  directory, or a cut-off node could not make a plain write to it: for a merged space
  that takes decided calls the loss mark belongs to its directory entry and its set,
  which number its formations, and not to its identity (Dagda). A
  name born after a loss therefore differs in identity from any birth lost with it,
  and so in its set, its formations and its stored data. An entry decided into the
  directory again later, for a name that has since been born anew, is a second claim
  on that name: the name stays with the birth that carries the higher loss mark,
  which is the one in use, and the older is kept under its full identity, reached only
  by naming that identity, until its host ends it or takes it over. The host is told
  of both, and neither's data is dropped (safety N8).
- A decided space, or a register table, is born by a decided change in the directory
  set its identity falls in. The entry carries the space's kind, its settings at
  birth, its count, the formation number it is born at, and later its end. Formations
  of that set below its birth do not exist. A member that holds no state for a set and
  no birth entry for it does not open it.
- A merged space that takes decided calls (a conditional write of kind 3 in 3.4, a
  strict read of merged data from a deciding half, which Manannan needs) has a
  directory entry, a set and formations the same way, and a new member or a new
  incarnation answers nothing in it until it has `arrived` (the join agreed with Dagda,
  J1, B1). Only its decided calls wait so: making and opening a merged space, plain
  writes and local reads never wait on a directory entry, on `arriving` or on
  `change_pending` (Aonbharr, Manannan, Ath, Ilmarinen). A merged space that took no
  decided calls starts taking them by a decided change in its directory set that gives
  it a birth entry, at its first decided call or by its host's act; a founding over
  gives existing spaces their entries. A merge rule given for a whole domain is a
  plain name, and a host's open must match it or meets `options_differ` (Ilmarinen).
- A space says at open whether its name can be used again. If not, no count is kept and
  the record of its end is dropped when every member that held it has ended it; if so,
  the entry and its count stay (Dagda; Kvasir).
- Changing a space's settings (its replica count, say) is a list record,
  `space_settings`, asked for by the system that owns the space (K2; safety B7). It
  is a rare act, by an operator or a host's own decision, and costs one list step. A
  settings version kept in the directory alone would be a part of the formation
  number that an opener need not hold: it could then open beside a formation it had
  never heard of. In the list, every formation after a set's birth is read from the
  chain; the birth is in the directory, write-once for an identity, and an identity is
  never given out twice (the loss mark above). A `space_settings` record at or below
  the list version a space is born at has no effect on that space: a birth carries its
  own settings (safety B13).
- Ending a space is recorded in the directory too (below). The list carries nothing
  else of spaces.

A directory of small sets, and not one set of all who store, so that making a decided
space costs one round among a few members whatever the cluster's size. The cost: a
decided space is made only where a deciding half of its directory set is in reach
(section 11).

Votes. Every message of a round names the founding and the formation. A member votes
only in the formation it has open for that set, only while it holds the fence's lease,
and refuses any other formation by naming the one it serves. Ballots order by formation
number first. The state a member keeps for a set says which formation it belongs to and
lives in the store of the system the set belongs to, so that it is lost or put back
together with the data (4.8).

Which formation a member has open. At most one for a set: the highest whose "opened"
mark it holds, unless it has promised a close for a higher one, in which case none
until that one opens at it.

Opening a formation. A formation opens only when it holds everything every earlier
formation could have decided, or, by case (b), reports what it could not learn. Any member of the new formation may be the opener, and
every member of a formation that is due and not open tries, so that an opener that died
part-way is replaced (safety G15).

1. Close. The opener asks the members of the earlier formations, newest first, to close
   for its target formation N. A close is a durable promise: the member votes no more
   in any formation of that set below N (safety B6). A member keeps one close for a
   set, the highest target it has promised: a close binds every formation of the set
   below its target, so a lower target binds nothing more. The answer carries that
   target, any end of the space it knows, the highest formation it
   holds state of, and that state as step 5 gives it (the level the member stands at, by its
   summary, and for each register that differs from the level asked about the accepted
   value, its ballot, the promise, whether an offer there is whole, what an offer not
   yet whole replaced and the offers a value came through), the formation they belong
   to, the removal records it holds, by their digest, the "opened" mark if held and known decided, the set's intents and their
   verdicts, its loss mark, its lease wait and which wait the member has noted, and
   the stamp and lease floors (K3; safety N16). A close is answered by a member with no lease, cut off, leaving or retired;
   that is what lets a set move when its old holders are on the wrong side of a
   partition. It is answered only for a target the member can check against its own
   chain. An opener that learns of a promise or of state above its own target gives up;
   the higher formation's opener goes on. A promise or state at its own target is
   another opener's work on the same formation: it goes on, and its ordinary rounds
   complete what the other began (safety G22). An opener that learns of an end
   opens nothing. An opener that has not learnt of an end may open a formation of an
   ended space; no other formation of it decides, so I3 holds, and what such a
   formation decides is late data for the host from the moment its members learn the
   end (below).
2. Finished. An earlier formation is finished when either
   (a) a deciding half of it has closed, counting only seats whose state is whole (a
       move: the old formation consents); or
   (b) every one of its seats has closed or is shown by the list as retired or replaced
       by a newer incarnation, and the guard time has passed since the opener learnt
       the newest of those records (a re-form: the old formation could not consent). A
       seat under a hold that names the space is not counted as gone: its own answer,
       or the hold's end, is waited for (4.5).
   The close of a seat that is restored or has lost its store never counts towards (a),
   and what it holds is handed over as late data only (safety G3). A store carried whole
   into its system's new incarnation (4.8) is used for its bytes: a value the opening
   confirms, by its ballot, is not sent again. It counts as state only where the opening
   is under (b), marked as carried (Dagda). Nor does the close
   of a member that has started and not yet heard what its peers remember of it (4.8):
   it is marked unchecked until it has (safety G32). A seat that is restored, has
   closed and is not yet replaced satisfies (b) with no record to count the guard
   from; that is safe because it votes nowhere.
3. The walk back. The opener works backwards from the newest earlier formation. When a
   finished formation's answers include its "opened" mark, the walk stops: that
   formation was itself opened over the ones before it. Under (a), a finished formation
   with no mark among its answers never opened and now never can, and the opener goes
   one further back. Under (b) it may have opened and decided among seats now gone; the
   opener goes further back all the same, and that is a reported loss naming that
   formation. The walk ends at the set's birth at the latest.
4. Seeding. The members of the new formation that are not in the old are sent the state
   first, labelled as a seed and not as state of the new formation, so that a deciding
   half of the new formation is in reach and ready before the old one is asked to
   close. A move is not started otherwise.
5. The opening write. It is one act for the set, not a round for each register: the
   stop a move costs must not grow with the number of keys (Mimir). The seed of step 4
   has levelled the new members while the old formation still decided. The opener
   closes itself first and names, in the close question, the one level it then stands
   at, by its summary; for a member new to the set that is the seed's (safety N5,
   N21). The summary is a digest, built as a tree over the registers that hold a
   value so that two members find where they differ by walking it in steps, over
   every such register's value, ballot, count, whole marks, what is kept beneath an
   offer and the offers a value came through, and over the set's intents (below;
   Epona). It covers each register as stored, the mark's ballot being applied when a
   register is read. It covers nothing that is a member's own (its promises, the wait
   it has noted), nothing else of the set's record (the floors are compared beside
   the root), and not a removal's record: members drop a removal's record at
   different moments, so two members that hold the same values answer the same root
   whichever has dropped. The removal records a member holds are compared by a
   digest of their own beside the summaries and exchanged by name where two
   members' digests differ (each member answers its whole state for the name); a
   record is dropped by the engine's own exchange (below). At an opening the answer
   to a close carries the digest of the removal records the member holds, beside its
   level, and where it differs from the opener's the records are answered by name. At
   a key the opener counts a record as the value "nothing" at the record's ballot when
   it takes the value with the highest ballot, and records are dropped at an opening
   only after the level has been taken so; else an opener that holds nothing at a
   key, with a closer that holds only the record answering nothing there and a closer
   behind answering the removed value, would decide that value again by the mark
   (Dagda, with a schedule over five members; to be tested by the model). The
   records' digest is no part of the level a summary names. The summary is a
   second digest beside the space's head, kept in the one tree (Dagda). A member
   keeps it up to date as writes land and never computes it by reading its keys
   during the stop (Mimir). Each member answers only the registers at which it
   differs from the level named, so a register on which any two members differ is in
   at least one answer, and what the opener handles during the stop is bounded by the
   changes since the level named and not by the keys. Where one key of an offer over
   several keys differs, all that offer's keys are compared and answered (Epona). For
   each register that differs the opener takes the value with the highest ballot it
   found; an offer over several keys is taken only whole and settled by the rules
   below, and the mark and a seed are accepts under those rules: the mark names whole
   every offer a value it carries came through (safety N20). It then decides in the
   new formation, by one round, the "opened" mark (K1). The mark names the resulting
   level by its digest, and it is the acceptance, in the new formation, of that
   level's value at every register of the set, named or not: ballots are ordered by
   formation first, so nothing accepted in an older formation outranks it. The
   acceptance is implied by holding the mark: a register not written since the
   opening carries the mark's ballot without being rewritten, and the summary covers
   a register's own ballot only where it has been written in this formation, so
   neither the stop nor the summary grows with the keys (safety N21). The values
   travel ahead of the mark by Dagda's exchange, since a member far behind differs in
   many registers and a value may be large; the mark may name a value by register,
   ballot and digest, and carries values only when they are few and small. Only a
   decided mark opens: a member votes and answers in a formation only when it holds
   the mark durably and knows it decided, and a mark accepted and not yet decided
   opens nothing (safety N22: two openers' marks may differ in a leftover never
   decided, and a member that voted on one and was then levelled to the other would
   lose a change decided in the new formation). When a member first takes the decided
   mark it is levelled, once: it replaces or removes every register of the formations
   below this one that differs from the level, at a lower ballot or a higher, and
   every such register the level does not have. Levelling touches only state of
   older formations: nothing accepted in the formation itself is ever replaced by the
   mark, and no promise made in it is lowered. The levelling is kept in several durable
   steps, each bounded in registers and bytes by a setting: first the decided mark,
   then the registers, then the record that the registers now belong to this formation.
   Between the first and the last the member holds the decided mark and neither votes
   in the formation nor counts as holding its state, and a crash there starts the
   levelling again: it is the same work whatever part of it was done. A member that
   takes the mark later
   takes the level and what the formation has decided since, as a seed (Mimir,
   Dagda).
   Without that, a value one member alone had accepted at a high ballot, never
   decided, and that member silent at the close, would come back above the level
   after a read had answered: a lock appearing by itself (Mimir). Under case (a) what
   such a member removes was never decided: every decision of the old formation is
   held, itself or in a value built on it, by a member that closed. Under case (b)
   every seat not gone has answered, so nothing is removed unseen. In a merged space
   that takes decided calls the level and the mark settle only the decided calls' own
   state (promises, accepted values, offers, intents); merged data has no ballot, and
   is merged at a seed and at an opening by the space's rule, never replaced
   (Manannan). The mark is the
   change "keep what this formation already holds as opened; if it holds nothing,
   this", so a second opener of the same formation completes or confirms the first's
   opening and never replaces it (safety G37). The mark also carries the stamp floor
   (Kvasir): the highest floor found, and under case (b) and at a founding again a
   floor above any stamp a lost seat could have given out, by the bound the stamp's
   kind has (for a stamp taken from time, the lost seat's last possible lease end at
   the widest rates, as the lease wait counts it, plus the clock's bound of 4.10; at a
   founding again, where the nodes given up were never fenced against the new
   founding, the act's own time plus that bound, and stamps of the fork are not
   ordered against it, as its lease numbers are not; while that bound is not known the
   formation gives no stamp taken from time, and stamps of other kinds go on: Kvasir.
   For a kind not taken from time the floor is the highest stamp any member in reach
   has seen, the mark says the floor is not proven, and `set_reformed` tells the host
   so: safety N6); the floor is durable with the mark,
   so no stamp is given below one a reader may already hold. A member has the formation open when it holds the mark
   durably and knows it decided. An opening write of a newer formation closes the older one at a member that
   was not asked to close.
6. After (b), the new formation grants and renews no lease until the lease wait of
   4.6 has passed at each member, the wait being part of the set's state (safety G36).

Under (a) nothing rests on time: a closed deciding half means the old formation can
decide nothing more, whoever else is alive, and every decision it made is held by one
of those who closed. Under (b) the seats that did not close are gone from the list, and
the fence and the guard make sure they have stopped. In (b), every seat of the old
formation that is not gone must answer; one that is silent is waited for until it
answers or is itself retired. That wait ends by retirement, as the waits of R15 and R16
do. It is needed because a decision may be held only by that member among the survivors.

What a re-form may lose, and says: a decision held only by seats now gone. The event
`set_reformed` names the set, both formations, the seats lost and the cause (a retire,
a new incarnation, a founding again), and every later answer from the set carries its
formation number, so a host can treat a re-form as a break in that one set. It is
raised for a seat replaced by a new incarnation exactly as for a retire, so that what a
restored single holder alone decided is named as lost (safety G21).

A lease's number is (the formation number, the register's own count); it carries the
founding's id beside it. Within a founding, and from a founding to one made over it, it
never goes back, even when the count was held only by the lost. Two foundings made from
one have the same generation and their numbers are not ordered; an answer says so by
naming its founding (Dagda R26-5).

While a new formation is due and not yet open, the old one decides if it can, and hosts
see `set_moving` for that set.

Passing on. A decided operation asked on a node that may not vote in the set is passed
to a member that may; it is refused, at once, only when none is in reach. A change
given as a function, which cannot be passed on (a stamped change, a strict read that raises the stamp
floor, one stamp over several sets), is run by the asking node itself as the proposer:
proposing needs no vote, only the list, the formation and a deciding half of the set
in reach, and it takes the stamp floor from the members' answers (Kvasir). The stamp
of a stamped change of one register is picked by the engine, anew at each attempt,
from the proposer's clock, above the floor the members answered and at or above a
bound the caller may give; the function is handed it and the answer tells the one
that stood, so no change of one register is refused for a slow clock. A decided
stamped change raises the set's floor to its stamp. An unstamped change or a strict
read may raise the floor to at least a stamp the caller names, in the same round,
and tells the floor: the raise is taken with the round's first phase at a deciding
half, so it holds whatever the function answered; where the answer is refused or not
known it may or may not hold. The engine keeps one decided value a register and no
history: there is no read of what stood at an earlier stamp (Kvasir).

A decided answer carries: the founding, the list version and formation it was counted
in, which members voted, how many nodes hold the result, and the marks that apply.

A change over several sets (R15; safety G17). The sets are taken in the order of their
identities. Each decides, as an ordinary change, an intent: the change's id, what it
does in this set, and the list of the sets. A set that cannot take the intent (its
condition fails, or it lacks a deciding half) is named, and the change is refused
whole. The first set's register also holds the verdict, a write-once value: when every
set holds the intent the verdict "done" is decided there, which is the point of no
return, and each set then applies its part; if any refused, the verdict is "dropped"
and each set lets its intent go. An intent whose verdict a member cannot learn before
the change's deadline is settled by anyone: it reads the first set's verdict, and where
there is none decides "dropped" there. Intents are part of a set's state and are carried
by an opening like any accepted value, so a formation change part-way loses nothing.
A register that carries an intent with no verdict takes no other decided change,
refused `change_pending` (decided operations only: plain writes and local reads of a
merged space are never refused so); the cost is that the register waits for the first set. A strict read
settles the intents it meets before it answers; where it cannot, the first set being
out of reach, it answers `change_pending`, which names the change and its first set,
and a caller may wait for the verdict up to its own deadline (Mimir). A set that applies its part records
that with the intent; a settler that finds no verdict in a formation opened with a
reported loss asks the other sets first. Its question is itself a decided change in each of them:
the set answers "applied", or else decides "will not apply", write-once beside the
intent, and a set that decided so never applies. The settler decides "done" if any has
applied and "dropped" only when every other set has decided "will not apply" (safety
G40); and
`set_reformed` names the changes whose verdict may have been lost (safety G29).
A change over several keys of one set (Dagda's offer over several keys of one space,
R22) needs one round, and is finished for all its keys or for none, across ordinary
rounds and across an opening alike (Epona: an offer over stock and trade accepted by
one member, then a later offer for stock alone decided by the others, must never leave
the first standing for trade only).

- The offer is one thing: it has an id, names every key it changes with the count of
  changes each register would then stand at, and travels in one message. A condition
  in it may be on a key that is read and not changed (Epona). Such a key is a key of
  the offer all the same: the offer names it with its count unchanged and the digest of the
  decided state its proposer read there (below), and each member takes the offer there with the
  rest, under the offer's ballot, the value standing as it was. A member that does
  not hold that state at that count does not accept the offer until it does, and a
  member that holds at that key a decided state past the count named refuses, naming
  its count, and the proposer reads again; only a member behind waits: at a
  member behind, the value that stands is a stale one, and under the offer's ballot
  it would read as the value the offer was decided on (Dagda's schedule). The digest
  and not the count alone, since two values offered for one count may both be held.
  A decided value is held by a deciding half, so a deciding half can still accept,
  and a member behind catches up by the passing on it already does; the offer does
  not carry the value read, which would put every value read on the wire (wording
  mine, on Dagda's second mend; to be tested by the model). The digest is of
  the decided state at that count: its kind (a value, or nothing held), and for a
  value the count and its bytes. A proposer that reads at such a key a value it does
  not know decided carries it on by its own round first; there is no marking round,
  so a value its proposer never told of is known decided to no member. The offer's
  naming of the state is then its proposer's word that the state is decided: a member
  that holds that value at that count, accepted, takes it as decided by the offer and
  accepts. "Nothing held" is one kind: a member holds that state when it holds
  nothing at the key or holds a removal's record there, and a member that holds a
  value there does not. A proposer that reads a record, or nothing, from the deciding
  half it reaches names it so. A member cannot tell a record it dropped from one it
  never held, and a key never written from a key last removed can be told apart only
  while a record is held, so no rule rests on the difference; a host that must tell
  them apart writes a value of its own that says "removed". It is safe by the drop
  rule: once any member has dropped the record every member has held the removal or
  stood past it, so no member still holds the value removed; and where none has
  dropped, a half that holds neither a value nor a record cannot stand beside a
  decided value or a decided removal, since two halves meet (Dagda, withdrawing "a
  key never written and a key last removed differ" and "dropped everywhere", which
  no member can know without every member's answer; reasoned by hand, and the rule
  the model is to try hardest to break: a member behind beside members that dropped
  the record, with the one holder of the record out of reach). At a read key that
  holds nothing the copy of the offer is kept with the offer's names and leaves with
  them. The rules below count the offer's copies at every one of its keys, and a key
  with no copy would read as an offer never decided; and two offers, each reading the
  key the other changes, must meet at a key or both could be decided. A member
  accepts it at all its keys in one durable write or at none, and refuses it whole if
  it has promised a higher ballot at any of them. One durable write is one change of
  the space's head, so the keys lie in one space (Dagda).
- What it replaces is kept. In that same write the member keeps, at each key, the
  value and ballot the offer replaces, until the offer is whole at that member or let
  go at it; close answers and seeds carry both (Kvasir: else dropping an offer that
  one member had accepted over a decided value would lose that value). A member that
  accepts again an offer it holds keeps the beneath it already had (safety P3). A
  value kept
  so is a holder: what it names is kept from collection until then. A local read at
  a key holding an offer not yet whole answers the value kept beneath, marked
  `behind`, and a watch fires when the offer is whole, never at an accept that may
  be put back (Dagda).
- It is decided when a deciding half has accepted it under one ballot, and the caller
  is answered then. There is no marking round (Mimir: one round trip). A member holds an offer
  either not yet whole or whole. A value built on a decided offer, at any of its
  keys, names the offer as one it came through, and values after it go on naming it
  while a copy may lie not yet whole at some member; the member keeps the offer's own
  record (id, keys, counts) once. A member accepts a value only in a write that
  leaves every offer it names whole at that member, at all the offer's keys: where it
  holds the offer it marks it whole and lets go what was kept beneath; where it does
  not hold it, it does not accept until it has been brought the offer, by the
  proposer or by the exchange, which applies it in one change of the head when the
  member holds every key the offer's record names; the owner's check (B4) is given
  the whole offer, once (Dagda). At a key where the member holds nothing, at or below
  its ballot floor, the offer is brought by the exchange only, in the answer to an
  ask the member made after its last drop (below), and not by the proposer. Until
  then it does not accept a value that names the offer (safety P2).
  Being brought an offer that a value names is a
  learning of a decided value and not an accept: it is taken whatever the member has
  promised, at the offer's own ballot, at every key where what the member holds has a
  lower ballot than the offer's; a key that stands at the offer's ballot or above is
  past the offer and is left as it is (safety N20, P1). At each key where it lands the
  member's promise rises to the offer's ballot, as at an accept: an accept of a lower
  ballot that arrives afterwards, held up or sent twice, is refused, and never
  replaces a value learnt as decided. Where a learning lands on a
  key that holds another offer not yet whole, that offer is put back at its other
  keys in the same change of the head, as at an accept, where the learnt offer did
  not come through it (safety P13); and at a learning the owner's check is told and not
  asked, since a decided value is not refused by a member that learns it late, which
  takes it and fetches what it names afterwards (Dagda). So no member ever holds a value that came through an
  offer without holding that offer whole, or later values through it, at every one of
  its keys. That is true of each member by itself, and so survives the loss of any
  other seats (Epona: a decided sale must not be torn when the members that knew it
  whole are lost). The proposer also tells the members "whole" at once, the caller
  not waiting. A proposer that is a member of the set and holds the offer marks it
  whole at itself before it answers the caller, so the caller reads its own change
  there with no further round trip; the answer to a call that was passed on carries
  the new counts, so the asking node knows what its own copy must reach before it
  shows the change (Epona, Mimir). The mark is durable with the next change of the
  head, and the member tells no other that it holds the offer whole before then;
  after a crash between, the offer is not yet whole there, which is safe (Dagda).
- An offer leaves the names when every member of the formation has told, in the
  ordinary exchange, that it holds it whole or stands past it (at each of its keys, by
  ballot, as defined for a removal's record below), and at an opening,
  which levels every member. The names a register carries are capped, by a setting of
  the set whose default a member in ordinary exchange does not reach at the set's
  full rate of deciding (Mimir; the figure wants measuring under load); a member
  behind the cap is levelled by a seed before it accepts anything in the set: brought
  equal to a named digest by the exchange, only what differs travelling, applied as
  one change of the head, and never lowering a promise the member made in this
  formation. Meanwhile it answers none of the set's rounds but a close, with the reason
  `not_caught_up`, and the set goes on deciding without it; a local read of a decided
  value it holds still answers, marked `behind` (Dagda). A copy of an
  offer's value keeps the offer's id and its whole mark for as long as it stands at
  its key; collection removes only the offer's record and the names (safety N19: else
  a stale copy not yet whole, read beside members that had dropped the record, would
  pass for an offer never decided).
- A member that accepts, at a key where it holds an offer not yet whole, a value that
  is neither that offer nor came through it puts back, in the same write, what it
  kept beneath at the offer's other keys: the offer, at the ballot that member held
  it at, can then never be decided. So a member holds an offer at all its keys or at
  none, and never one offer not yet whole upon another: the beneath it keeps for the
  new value at that key is the old offer's beneath, never the old offer (safety N18).
- A proposer or an opener that finds, as the highest value at a key, an offer not
  whole settles it before anything else there; the proposer that knows it decided
  the offer itself has nothing to settle. It reads every key of the offer, from the same
  members, under one ballot. (a) Where any member read holds the offer whole, or
  holds at one of its keys a value that names the offer as one it came through, it was
  decided and stands: it is carried on whole (a value is built on an offer only by a
  proposer that knew it decided; without this a member past the offer at one key and a
  member holding it not yet whole at another meet none of the three cases). (b) Else, where at any of its keys a
  member read holds a value that is not this offer, does not name it as one it came
  through, and has a higher ballot than every copy of the offer read at that key, the
  offer was never decided: one round under the reader's ballot offers, at each key
  where the offer was the highest, the value with the highest ballot among those kept
  beneath the offer there, none of them the offer, and those that the members read
  hold there which are not the offer, and the members that accept it let the offer go
  (Kvasir: the member that accepted the offer may itself have been behind, and what
  it kept beneath is then older than a value decided without it); where there is
  none, the round offers the key as holding nothing, at the count beneath, and the
  members that accept let the offer go (safety P3, P4); where the value so chosen is
  itself an
  offer not yet whole, held by another member, that offer is settled in its turn
  before anything is offered (safety N18). The test is by ballot and never by count:
  a value standing past the offer's count at a lower ballot may have been built on a
  rival that was never decided, and proves nothing (safety N3, N17). (c) Else the offer is
  the highest at every one of its keys: it is offered again whole, under the
  reader's ballot. The offer's own caller, if still waiting when a member has let
  the offer go, is answered "not known" and not "refused" until a decided value that
  did not come through the offer stands at one of its keys (Epona): until then the offer may yet be offered again by (c) elsewhere.
- In a merged space that takes decided calls a plain write is not a value of a
  register: it has no ballot, so it neither moves a register's count nor is a value
  for any of these rules. A plain write merges into the merged data, never into an
  offer's result; the result joins the merged data as one write over all the offer's
  keys when the offer is whole, and putting an offer back touches no plain write
  (Manannan; safety P11).
  The offer's result is merged data at a member only once the offer is whole there:
  until then it is not exchanged as merged data, and a local read answers the merged
  data without it, so a dropped offer leaves nothing standing that was already passed
  on (Manannan: a DNS update). The offer carries the mark its result will bear as
  merged data (writer and number, or stamp), fixed by its proposer, so the result is
  one merged write at every member however it arrives, never a sibling of itself
  (Dagda). Under a re-form with a loss a result already passed on as merged data
  outlives the offer reported lost, and `set_reformed` says so (safety P11).
- A decided removal leaves its record at the key: the removal, its ballot and its
  count. A member drops that record only when every member of the formation holds
  the removal or stands past it at that key, and at an opening, which levels every
  member (a member retired is no longer of the formation; a formation loses a member
  only by an opening). A member holds the removal when it holds its record at the
  ballot the removal was decided at, or a higher one, and, where the removal is one
  key of an offer, holds that offer whole. A member stands past it when it holds at
  that key, as a plain value or as an offer held whole, something accepted at a
  higher ballot than the one the removal was decided at: by ballot and never by count
  (safety N3, N17). A copy of the removal at a lower ballot, and a copy of an offer
  not yet whole, may yet be replaced or put back, and are not counted; a member seen
  with such a copy is offered the record. Held or stood past so, a member counts from
  then on: what it accepts at that key afterwards is above the decided ballot and
  came through the removal. A member drops only a record it knows decided, told so by
  its proposer or by a learning, with the ballot it was decided at: there is no
  marking round, and a removal merely accepted raises no floor by a drop (Dagda, with
  two schedules over five members: a copy below the decided ballot, and an offer not
  yet whole that is then put back; to be tested by the model). The floors count for nothing here: they are one for the set, and
  another key's record raises them, so a member that holds nothing at the key is not
  counted whatever its floors, since it may yet take a late copy of the value
  removed from a member behind (Dagda, withdrawing its own earlier sentence, with a
  schedule over two keys and five members) (Mimir: with three members, one that missed a
  lock's removal and the record dropped by the other two, a read through one of them
  and the stale member would find the lock again). A removal that is one key of an
  offer over several keys is dropped only where the offer is whole (safety P13). The
  record is outside the summary (above), so the telling does not ride on a
  difference of summaries, which two members have equal where one holds the record
  and the other holds nothing: beside the summaries two members compare the removal
  records each holds for the set (one digest of the records held, beside the root
  and the floors), and where they differ exchange them by name, each answering its
  whole state for a name the other holds a record at; the records held are summed in
  a tree of their own, walked as the summary's is, so that what travels is bounded by
  the records at which two members differ. A record is offered only to a
  member not yet seen to hold it, and with the members its holder has seen hold it:
  the member that takes it counts them as seen, since that a member held the removal
  is a fact about that member, true whoever saw it. It is a fact about one incarnation of
  that member and ends with it: a member restored from an older copy is not counted
  until its new incarnation is seen to hold the record (Mimir). That alone is not enough
  where the others have dropped the record already, for they would take the removed value
  in the answer to an ask of theirs (below). So the seat of a new incarnation starts from
  what its opening gives it and nothing else: what its store held from before is no state
  of the set, answers no ask and no promise, and is told in a close only as a restored
  seat's (4.8). This binds the set's registers alone: the objects and the merged items that
  store holds, retained messages and merged claims among them, are still offered as
  brought data (3.9, 4.8), and a register's value that the opening did not take is kept
  aside and told, never erased (Macha, Lir); a store carried whole is the one exception, and only as 4.7's close
  states it. And no removal's record is dropped between the decision that ends a seat and
  the end of the opening that replaces it: else the members left, each seen to hold it,
  drop it, and the replaced seat's carried store brings the removed value into that
  opening (Dagda; to be tested by the model). A restore that nobody detects is the gap 4.8 states. A member that merely holds nothing at the key is
  not counted as told. A member that holds nothing at the key takes the record when
  it is offered, again if need be, whatever its floors: a removal's own record
  brought late is nothing, and taken (safety P2, P13; Dagda). Which members have
  been seen to hold a record a member keeps in memory, and only for the records it
  holds; a restart loses it, and the next offer or exchange brings it back. Without
  the seen members travelling a restart at the wrong moment sends the record round
  the members for ever, each taker dropping it once the next has taken it (Dagda,
  withdrawing "a restart only delays the drop", with a schedule over three members;
  to be tested by the model). So locks
  that end in large numbers cost what
  the exchange already costs, and a record outlives its removal only while a member
  of the formation is behind or has not yet been seen to hold it, which the retiring
  of a silent seat bounds (4.5); where that retiring is delayed or held, the records
  grow until an operator acts. A
  count never repeats at a key: the set keeps one count floor, the highest count of
  any record a member dropped, kept beside the summary's root and never inside the
  tree, so that raising it rewrites no digest (Dagda), answered with every promise
  and levelled at an opening, and a register born at a key that holds no record
  starts above the highest floor answered, so a condition on a count read before the
  removal never holds again. A condition on a count holds within one formation's
  unbroken line: a re-form with a loss may give again a count whose value was lost
  with its seats, and `set_reformed` voids a condition on a count read before it
  (safety P13; Dagda). Beside the count floor the set keeps a ballot floor, the
  highest
  ballot promised or accepted in any record a member dropped, kept, answered and
  levelled the same way: a member that holds nothing at a key refuses a prepare
  there at or below its ballot floor and an accept there at or below it, but for one:
  the accept at exactly the floor that the promise which raised the floor was given
  for; and a refusal by
  the floor names the floor, so that the proposer goes above it; an accept of an
  offer over several keys is refused whole if this holds at any of its keys (Mimir:
  else an accept held up in the network since before the removal arrives after the
  record is dropped, meets no promise, and decides the removed value again). A
  promise given at a key where the member holds nothing is the member's own and
  outside the summary; it is let go only by raising the member's ballot floor to it,
  and the accept it was given for, at that same ballot, is still taken (safety P5;
  Dagda). A value also arrives by a learning or by a copy from an exchange, and the
  floor binds those too (safety P2). A member that drops a record, or takes a higher
  floor, closes every exchange it has open and asks again. At a key where it holds
  nothing it takes a value at or below its floor only in the answer to an ask it
  made after its last drop (Dagda). That accept, above, is the one value apart from
  that. Both floors are part of the level a summary
  names and are compared beside the root; two members that exchange take the higher
  of each, so members with equal trees come to equal summaries (Dagda).

The reason. A member accepts the offer at all keys or none, so a deciding half that
accepted it holds it at every key, and any later ballot at any of those keys meets one
of them and can only carry the offer on. Once an offer is accepted by a deciding half at ballot b,
no member ever accepts, at one of its keys and a ballot above b, a value that is
neither the offer nor came through it. Take the first such accept: its proposer
prepared that key at a deciding half, one member of which had accepted the offer
before it promised the new ballot (else it refused the offer whole). That member holds
at the key the offer or a value through it: it has put nothing back and accepted no
drop, each of which would be an earlier such accept, and every value above b in the
answers is the offer or through it for the same reason. So the proposer built on the
offer, or settled it and, finding nothing under (b), carried it on; either way its
value names the offer: a contradiction. Hence a value of higher ballot that is neither
the offer nor through it proves the offer was never decided; and since a member holds
an offer at all its keys or at none and the reader reads all the keys from the same
members, no decided offering-again is missed. The whole mark is only an aid to (a)
(the safety review's argument, N17). A member that puts an offer back takes back
nothing that could be decided: the value it accepted instead was proposed at a higher
ballot by one whose deciding half had promised that ballot and held no copy of the
offer, so the offer at the lower ballot never reaches a deciding half. Under a re-form
with seats lost the answers may be fewer than a deciding half: each member's own view
is whole, so the outcome is the offer whole, the offer dropped with what it replaced
put back, or the offer lost and reported with its seats, and never the offer at some
of its keys only. This is an argument and not a proof; the model of section 9 is its
check, and the cases the hosts brought (Kvasir, Epona, Mimir) are its first tests.

Ending a space. The space's own set decides "ending"; from then it takes no change and
answers `no: space_ending`. Its directory entry is then changed to ended, with the count
raised; that is what frees the name and makes a later write for the old count late
data. Whoever sees "ending" without the entry completes it. The count lives in the
directory set, so it never goes back when the space's own set is re-formed.

### 4.8 Incarnations and lost state

The danger guarded against is a voter that has forgotten its own votes.

Where votes live. The chain and a member's votes on its steps are Dannan's own state.
The votes of a data set live in the store of the system the set belongs to, through the
store port, beside the data (feas. 14). So one thing is lost or put back as a whole:
Dannan's state, or one system's store.

- The held mark. Dannan's own state records each store directory and each space identity
  a hosted system on this node has come to hold, as the system tells it, with a random
  stamp that is also written inside the store. At each start a new stamp is written, in
  the store first and then in Dannan's state, and each side keeps the last two; a store
  carrying either is whole, so a crash between the two writes loses nothing (safety
  G16; A1, K6, Dagda B6). A start that finds the store one stamp ahead of Dannan's
  state first writes the store's newest stamp into Dannan's state and only then makes
  a new one, so a run of crashes at the same point never leaves the two without a
  stamp in common (safety G30). The mark also records the system incarnation each
  store belongs to: a store of an incarnation below the list's (a volume that came
  back after its incarnation was replaced) is never voted from; it is brought data,
  unless this node's own record marks it as to be carried (below; safety G31; Macha). A recorded store that is missing, or carries neither stamp,
  is `stores_lost` for exactly that directory or space; the rest serve, and one lost
  disk never stops another. A recorded store that cannot be read now is
  `store_unavailable`: nothing is concluded, the node waits, and a disk that mounts late
  ends the state by itself (Dagda B7, M3). An empty directory never recorded is "founded
  with nothing yet". An ended space leaves the mark.
- Stores lost, peers in reach. The node does not vote in the sets of that store. It
  proposes `incarnation(itself, that system, n+1, stores_lost)`; Dannan's own state is
  whole, so it votes on the list. The new incarnation is a new seat: each set it sat in
  opens a new formation over the old (case (a) where the others are a deciding half;
  case (b) otherwise, with its old seat gone), and the node is seeded. Merged writes
  and object writes go on at once, as a new writer (Dagda's row S11; Ilmarinen). The
  system's stores found whole are recorded durably as to be carried before the new
  incarnation is proposed, and stamped with it once it is decided; a stop between
  the two is finished from that record (Macha). A system that
  keeps nothing on disk takes a new incarnation at every start (K5).
- Stores lost, alone. Reads and writes of the lost spaces answer `no: stores_lost` until
  the node meets a holder or the operator says "start again without them" (R14); other
  spaces serve.
- A restore of the node's own state, announced. The operator's restore tool marks the
  state as restored. The node gives no vote on the list or in any set, acknowledges
  nothing for the fence, and answers a close only with its state marked as a restored
  seat's (safety G3). It asks the others for `incarnation(itself, node, n+1, restored)`,
  which is decided without its vote. From the next version it votes on the list; its
  seats are new and its writers take new ids.
- Dannan's own state lost whole, the node's id kept or drawn as before: the chain and the
  votes on it are one file, and a random mark is written in that file when it is made.
  The list shows each seat with the mark of the disk that has it (from the founding, the
  joining, or the node's `incarnation` record). A node whose seat shows another mark
  gives no vote on the list and no acknowledgement, proposes and completes nothing,
  marks nobody and does not leave. It asks to join as a new node does; a member refuses
  the number it names if the list has reached it, the node reads the chain, and asks
  again under the next number, which is decided without its vote. The asker names the
  number, not the member asked, so that an ask left over from an earlier life never
  takes the seat from the disk that has it now. A process that had the seat and sees it
  go to another mark stops asking and says so: two machines run under one id.
- A restore that leaves nobody to decide the incarnation: a lone node, the first of a
  pair, or a deciding half of the list put back together. This is the whole-cluster
  case, and the restore tool founds again on the restored nodes (4.9). There is no state
  in which a restored node waits for ever (safety G3; conf. F04).
- A restore nobody announced (safety B4). Each store keeps a start number and a count of
  the votes and acknowledgements it has durably given; at each start the member makes a
  random start stamp. Every message carries (start number, start stamp, the count at
  this start, the count now). Each peer remembers, durably, for every other member,
  only that member's highest start it saw (its stamp and the highest count), not
  every start, and peers pass these on with the heartbeat. A member keeps, durably
  and before it votes in its present start, for each member of the list, the start it
  last heard that member remember. It keeps every one of its own starts from the
  lowest of those to the present, and drops the ones below: the memory of a peer the
  member knew as a member of the list when it dropped only moves forward, on receipt
  of a start the member really made, so any start such a peer can hold lies in that
  range. A member cannot know what a peer remembers, only what
  it has heard the peer say, so it never drops by what it supposes. What is kept is
  the starts made since the least recently heard member was last heard: it grows by
  one small entry (a number, a stamp, a count) a start while a member is away, and
  shrinks when that member is heard or leaves the list; there is no hard limit,
  because a limit would make a healthy member stand as restored. A member of the list
  not yet heard counts, from the moment the member durably learns of it, as last
  heard at the lowest start then kept: learning of a member never shortens what is
  kept, only hearing it does. A start that showed its stamp to nobody need not be
  kept; that it was shown is kept durably before the first send, at whatever time in
  the start that is (a node alone that gains a peer part-way marks it then). The count of votes is read for this judgement only: a
  count too high is harmless, a count too low is the fault. After a start a member
  gives no vote and no acknowledgement until it has
  shown its stamp to the members in reach and heard what they remember of it. The
  judgement is the member's own: told "I remember start s, stamp x, count n from you",
  it compares with what it durably holds. Only two things are judged: a start above
  the member's present number, and a start inside the range it keeps. It stands as
  `restored` from then if it is told a start above its present number; or a start
  inside the range that it holds as never shown, or does not hold; or, for a kept
  start s, a count above the count at which its start s+1 began; or, for its present
  start, a count above its count now; or a stamp for a kept start whose stamp it holds
  as another (safety G32). A start below the range is no evidence either way: a
  healthy member may have dropped it before it knew the peer, which learnt the start
  by passing-on, and a peer may itself have been put back from a copy. The member
  answers with its present start, and the peer's memory moves up.
- What an unannounced restore can still do (safety G2). A member that decides on its own
  vote alone (a lone node, the first of a pair or of a set of two) answered nobody, so
  nobody remembers its count: its restore is invisible. And a restored member that can
  reach only members who never saw what it forgot is told nothing: with them it can be
  a deciding half of an old version, so two records for one version and two formations
  deciding can exist for as long as that partition lasts. It ends when the two meet, as
  `chains_differ`, for an operator. A third gap comes of keeping starts by what was
  heard: a restore is missed where its only witness in reach learnt the forgotten
  start by passing-on, before the restored member's line knew that witness as a
  member, and every member that saw the start directly is away or gone. It ends when
  a direct witness is met; closing it would need memory that nothing ever removes.
  Section 11 states these.
- Two live nodes with one id (a copied state directory, a cloned machine). Each makes
  its own start stamp. A peer that sees two stamps for one id and one start number, or
  start numbers from one id that do not rise, counts neither, and tells the operator
  (safety G20).
- A clock incarnation (4.10) is a different thing: it changes writer ids and stamps
  only. It is not a list record, placement does not read it, and no seat changes
  (safety G18; Dagda B5).

### 4.9 Founding again: over old stores, after a lost majority, after a restore

One operator act serves three cases (R14, R26): an existing cluster of the old version
founded over its stores; a cluster that has lost its majority, on the nodes that remain
(what was the force retire); and a cluster, or a deciding half of one, put back from
copies. In each, the nodes named become a new founding made from the state they hold.

The act. Run on one node, naming the nodes that go on.

1. The acting node asks the members of the old list, named or not, at their last
   known addresses for one fence time, counting any member that connects in (a member
   that can only connect out; Ilmarinen), and the act is refused `majority_in_reach` if
   the lease on the old list comes to it or to any named node in that time (safety
   G27). One fence time of asking is a time and not a proof, as for the former
   member's join (section 11 item 35): a majority that was out of reach for that time
   and still works is the fork R26 leaves to the operator, and the warning says so. The named nodes in reach are then brought to the newest version of the old
   list any of them holds.
2. Record 1 of the new founding is made once, by the first run of the act, and
   carries a random label made then. The founding's id is the hash of record 1, label
   included. The run writes the record out; a second run of the same act, on another
   node, is given that record and not the names, so it is the same wherever the act is
   run (safety G7), while a second act on the same state (a second restore from the
   same copies, or the live run after the proof on a copy) makes a different founding
   and never one id for two histories (safety B9, G25). Its generation is the old one's plus one; it takes the
   version after the one it was made out of, so a version read alone still rises; the
   first list is the nodes going on, in the old order with their old fields, a node the
   old list shows retired standing after the others, by node id among such, unless it
   is the only one, when it is first (an
   old-version cluster's list has no order: by node id); the stamp, the settings and each
   live space's changed settings, with their counts, come from the old state; what the act names for spaces and the keep time is in it. It carries the old founding's id and that
   one's own ancestors, and as former members every old member not going on, together
   with any former member the old founding still carried. The act may name a node the old list shows retired or leaving, if its chain
   agrees (safety G26). There are no `joined` records to decide one by one (safety
   G6).
3. A node adopts a founding made over its own only if that record names it as going on;
   it adopts at most one, durably, and from then gives no vote, acknowledgement or lease
   in the old founding. The acting node adopts only after a deciding half of the first
   list, itself counted, has answered that it will. The answer "will adopt" is kept durably and is the
   adoption: from it the node gives no vote, acknowledgement or lease in the old
   founding and adopts no other (safety G47). A run that stops part-way is finished by
   running the act again with the record it wrote out; until then the nodes that
   answered wait and decide nothing in either founding, and none is bound to a
   founding whose record is lost, since the record is written out, to the operator and not
   only to the acting node's disk, before the first node is asked, and the act may be
   run again with it on any node it names (safety G27, N13). Nothing is decided in the new founding
   until a deciding half of its first list has adopted it. The act warns when the
   first member of an even first list is named and not in reach: until it comes, the
   half in reach is not a deciding half.
4. A node named as going on that was not in reach finds itself in the first list when
   it comes back. It adopts by the test a former member joins by (below; safety G35):
   it has held no lease on the old founding's list for the time given there, or it
   holds one that rests on itself alone and it has decided nothing by the test of the
   mark. A node whose lease rests on any other member is of a majority of the old
   founding that lives (safety N11), and it, like a node that holds the lease and has
   decided, does not adopt: it answers `majority_in_reach`, naming the old
   founding, and the operator settles it, as for any two foundings that both decided
   (R26). Having adopted, it takes its place as a member: its stores are rebound, and its
   merged data merges in the ordinary way, as a member's that was away (Manannan). It
   is counted as absent until then, like any silent member. Before it votes in any set
   it proposes the `incarnation` and `system` records that bring its fields in the new
   list to what its own chain and held mark show; the held mark records an incarnation
   as (generation, number), so a number of the old founding is never read as one of
   the new (safety G44). What it decided that the
   others never saw is not dropped (safety B8): on adopting it answers a close, for
   every set it holds, with its state and with the old chain's records above the
   version the founding was made out of. That state may be chosen only for a set no
   formation has opened since the new founding, where nothing can have been removed after it;
   for any other set it is evidence for the hand-over and never state (Dagda). That no
   formation has opened the set since is read from a decided record, never taken from
   silence: an opener that cannot read it treats the state as evidence. Where several
   nodes adopt before any opening, the ballots choose among their states as at any
   opening (Dagda). Each decided value the new founding's opening
   did not take is handed over like a former member's (below), and `set_reformed` is
   raised for that set, naming it. A named node that the new founding retired before
   it adopted is a former member from that record on, and joins as one.

At a founding over stores the first opening of each set takes its state from the stores of the
nodes the act names: that is what those seats' opening gives them (4.7). A member that
joins afterwards with old stores brings them as late or merged data, never as a seat's
state (Dagda). A set for which none of the named nodes holds a store is not opened empty in
silence: its opening is marked as made with no store, and a node that adopts later and
holds one brings it as a hand-over, told by `set_reformed` (Dagda). The mark is part of the
set's loss mark (4.7), with the loss given as unknown: it is readable at any later start,
on every decided answer and in the list of names, and `set_reformed` tells it at the
opening too. So a node that starts later and finds a register absent can tell "never made"
from "lost" (Kvasir, Mimir).

The act is refused, naming the reason, on a node that holds the lease on the old list
(`majority_in_reach`: retire the members instead), and `other_founding` where a named
node in reach has adopted a different founding out of the same one. Two acts naming different nodes
make two foundings of one generation; they are the operator's to choose between, below.
An old-version cluster has no generation: its founding over is generation 1 and names
the old cluster's identity.

What the new founding starts with.

- The list, as above. Settings as they were.
- Spaces. Nothing is renamed and no file is moved: a store is bound to the new founding
  by one record (R26). A count above nought carries the founding it was raised under,
  so that a name ended and made again on two foundings is never taken for one space
  (Dagda R26-1; section 11). Each existing space takes the kind and merge rule its host
  names in the act; one not named becomes decided (R17; section 11).
- Sets. Every set takes a new formation, numbered with the new generation, by the
  ordinary opening (4.7): the nodes going on close the old formations; a seat of an old
  member not going on is counted as gone from the founding, with no guard, because this
  founding does not fence the nodes it gave up. Holds are carried into the new founding
  by record 1, and a set of a space a hold names waits for the held member's own answer
  as in 4.5; the act's warning names the holds and the sets that will wait (Kvasir).
  Where a deciding half of the old
  formation is among the nodes going on and has answered, nothing is lost. Elsewhere,
  and wherever a set is opened while any old member of it, named or not, has not
  answered, nothing the nodes that answered knew of is lost, `set_reformed` is raised
  with the cause "founded again", and each value the set starts with is marked "not
  known to be decided" until every old member of that set has answered, rejoined or
  been declared gone (safety B8). Where the nodes going on were not a deciding half of
  the old list at the version the founding was made out of, they may not hold the
  newest list and so may not know every formation that existed: there every set
  carries the mark until every old member of the list has answered, rejoined or been
  declared gone, and a formation they did not know of is reported when its holder
  comes (safety G43). Lease numbers rise, since the generation leads
  them. The nodes going on keep the old chain, and a joiner that must open a set is
  given it, so that an old formation's membership can always be read (safety G34).
- Leases. In a set opened this way each member grants and renews none until the wait
  of 4.6, (F + term) x r_fast / r_slow, has passed on its own clock since it adopted
  the founding (safety G24). That covers a lease granted by nodes going on. A lease
  held by, or granted only by, a node given up cannot be covered at all; the act's
  warning says so (S1).
- An old-version cluster's sets (safety G8). The first formation is taken from the kept
  state: the old set version orders what the nodes recorded, the highest is the base,
  the others are closed by the old transfer's own rule, and a recorded member that is
  not in the first list is counted as gone. An old-version lease number is below every
  number of the new founding, and a lease taken under the old version is void at the
  founding over. That the old rule gives one base is part of the proof on a copy.
- Keeps. Dagda keeps its deletion marks, finished writers' marks and records of ends
  against every former member until that member rejoins or is declared gone (R26).
  Objects that existed at the founding are not collected for a time named in the act
  and kept as a setting in the list, one for the founding, counted from record 1's time
  by the cluster's time; nought is allowed. It ends early, at once, when every old
  member has rejoined or been declared gone. It applies only to members given up by a
  founding again; a listed member that is merely late stays a member (R16). The act's
  warning gives the time; hosts are told before the first removal (when, how much,
  which members are missing), and until then an operator may lengthen it (Aonbharr,
  Macha). After it they are collected as usual, which means unreferenced objects only,
  a reference not yet readable counting as a reference (Ath, Kvasir); a returning
  member's own copies are never collected before its host has answered the hand-over;
  and
  a reference a former member later brings to one that is gone is late data for its
  host (R27; the details are Dagda's).
- Hosts. Every host on every node going on is told `founded_over` with the old
  founding, the members left missing and the sets re-formed; `member` gives that cause;
  the list of former members still missing is readable at any time (Lir, Lugh).

The warning. Before a founding again that gives members up, the act says what may be
lost and double (and, for a pair, that the first member, if it is running and working,
will be refused by name when it returns and must be moved by the operator): decisions only the nodes given up hold; anything the nodes given up go
on to decide if they are still running; leases held there. Each host adds its own line
("Tasks marked run once may run a second time"; "anything sold, swapped or bid on here
may also be sold there").

The proof, for founding over an old-version cluster: on a copy of live state, found
over it, then count what repair wants to move, run a collector pass, and check the
hosts' own merged histories that are not Dagda spaces (Macha's namespace and catalogue
history). Nothing may move and nothing may be collected (R14; M2).

A node of an older founding meeting a newer one. The node's founding is an ancestor of
the other, and either the other's record lists the node as a former member, or the
node's own chain shows it a member of the ancestor, retired or leaving included, and
agrees by hash with the newer founding's ancestor up to the version it was made out
of (safety G26). A chain that does not agree is `chains_differ`, the operator's.

- It joins by itself when it holds no lease on its own founding's list. Without that
  lease it votes in no set at all (4.6), so "cannot decide" holds for every set at once
  (Kvasir). One moment without the lease is not enough, since a member of a working
  majority loses it for a moment in any network fault: the node must have held none
  for `dead_after` plus the notice time of running time on its elapsed-time clock,
  counted from its start or its resume (time in which the node was stopped or
  suspended does not count; safety G35), across heartbeats at each of which it asked
  every member of its own list at its last known address, and any member that
  connected in (a member that can only connect out; Ilmarinen), and at none of them did those that
  acknowledged, itself counted, make a deciding half of its list (two cut-off former
  members that hear only each other would otherwise never join; safety N12), and
  still hold none when it writes the stop (safety B10).
  That is a time and not a proof (section 11).
- It joins by itself also when it could hold that lease (the first of a pair, a half
  that includes the first member) but has decided nothing the new founding was not made
  from (R27). The test is kept durably: the list it holds is at or below the version
  the new founding was made out of, and its tie-break mark is clear. The test is only
  for a node that is a deciding half of its list by itself (Kvasir). The mark is set,
  in the same durable write that keeps the vote and before the vote or lease is
  answered, the first time the node keeps a vote or grants a lease on a register while
  its own lease on the list rests on a deciding half that is exactly half, and also
  whenever it keeps a vote in a set where the votes it knows kept are exactly half of
  that set, both members up or not (Ath, Aonbharr). It is kept by the set, with the
  set's state in the store: the point of the node's last decision made on exactly half;
  the node's mark is "any set so flagged". The flags lie in stores, and a store can be
  lost or unavailable, so Dannan's own state keeps one durable bit beside the chain:
  written before the first vote or lease that flags any set is answered, and cleared
  only when every recorded store has been read and none holds a flag. The test reads
  that bit, fails while any recorded store is lost or unavailable, and is made again
  in the write that keeps the stop, after the node has stopped voting; a store that
  becomes readable after the join is rebound and handed over then (safety G39). A
  set's flag goes when more than half of the set, as it stood when the flag was set,
  durably hold, for every register decided on exactly half, that decision or a later
  one of the same register, which Dagda tells by the
  set once a member's store has written the entries and holds what their values name (a
  member that was away receives them by Dagda's exchange, which the engine does not
  see). For a host's sets kept in the engine directly there is no such exchange: the
  engine clears the flag itself, when more than half of the set have durably accepted
  the flagged decision or a later one, by its own offer to a member that was away
  (Kvasir). A set of one member is no exception (R28): a vote kept in it while the list
  lease rests on exactly half flags it, and since the node's own holding proves nothing
  to anyone else, that flag goes only when the set has since been moved to more members
  and more than half of them durably hold what was decided in it; a move of the list
  carries nothing of what the set decided and clears nothing (safety N14). The mark is
  cleared only at a moment when the lease rests on more than half and no set is
  flagged, and once cleared it stays clear until a vote sets it; the partner's hearing
  the list is not enough (nine hosts: without this, a first that decided alone, saw
  its partner back for a moment and then died would return with a clear mark).
  Clearing the bit and setting it for a new vote are one ordered sequence in Dannan's
  state: a vote counted by the first member alone is not answered until the bit is
  durably set (safety N15). Clearing may be
  late; a mark left set costs only the operator's act. So a node that was down, or cut off and asked for nothing, passes; a node
  that was cut off and working does not, and is one that can decide: the paragraph
  below. What it decided alone in an earlier spell that has since ended comes over in
  the hand-over like any former member's decided values. So that a node that was merely
  down meets the new founding before it decides anything, a node whose lease would rest
  on the tie-break asks its configured peers and the members of its own list, at their
  last known addresses, once, within the time the lease takes anyway, before it takes
  that lease at a start, and counts any member that connects in; hearing nobody, it
  works alone (rule 1). Passing the test is not "nothing to hand over": the whole
  hand-over below runs, undecided writes and merged writes made alone included (Macha,
  Epona, Lugh).
- The join. The node durably stops in its old founding: no vote, no acknowledgement, no
  lease, every formation closed, before it asks to join and before anything is handed
  over. The stop is not undone: if the `joined` is refused or never decided, the node
  waits as a former member, answers local reads as a waiting node does (R27), and
  asks again. The newer founding decides `joined` for it, under its old id with a new node incarnation, marked as a
  former member of the founding named. Its store is rebound: its old spaces are set
  aside as brought data, kept under the old founding's id and the space's id, and the
  node arrives in each space as a new seat (new writer ids, leases void, repair not
  complete). The rebind resumes after a stop part-way (Dagda R26-3).
- The hand-over. Hosts are told `former_member_joined`, with the node, its old founding
  and the former members still missing. For each key Dagda's `read_handover` gives the
  value as the new founding was founded, its value now and whether it changed since,
  each with the formation, version and founding it stands under (Epona, Lugh),
  and what the node brought: decided values with the formation, version and founding
  they were decided under, and the ballot each was accepted under, marked decided or not known to be decided; undecided writes
  and intents; and merged data that differs from what the cluster holds, as late data
  with its original write stamps, always (Lir). A removal made in the old founding, decided
  or merged (a deletion mark), is handed over as a removal, the host's to apply (Epona, Lugh). Two former members of one old founding may each bring
  a value of one key under the same version, one only proposed and one decided by a member that
  was never told so (Mimir). Of values of one key from one formation, the one with the highest
  ballot is the one that may have been decided: a value decided under a lower ballot would have
  been built on by it, and it would stand at a later version. A later formation beats an earlier
  one. The ballot and formation handed over are those the register is read at, the opening
  mark's where it has not been written since the opening (4.7), never the stored ones: by those, a
  leftover the opening set aside would come before the value it stood at. So the mark is set
  aside with the store and read with it (Dagda). The order says only which value may have been
  decided: the first is still "not known to be decided", unless its bringer knew. So the hand-over puts the values brought for one key in that order, says which the others
  are behind, and does so again when another former member comes back; a value the host has
  already answered is told again where a later arrival stands before it. An offer over several
  keys is settled as an opener settles it (4.7), not key by key. Data equal to what
  the cluster holds is not handed over. Between the two foundings a former member that
  holds stores takes merged writes as well as merged reads, as a waiting node does;
  they come over as late data (Ilmarinen, Ath, Macha). The old chain's `space_settings`,
  `hold`, `hold_ended`, `setting` and `gone` records above the version the new founding
  was made out of, brought by a former member or by a late node named as going on, are
  hand-over items too: each goes to the system that asked for it, and `setting` and
  `gone` to the operator; none is applied (safety G38).
  Each brought item that names objects is marked `held` (the founding holds what it
  names), `brought` (only the returning node's store holds it; its copies are good,
  they stay on that node until the host has answered, and putting the item puts the
  object back) or `named_and_gone` (nobody holds it: final) (Dagda, R27).
  A host that keeps registers in the engine directly reads the same through the
  contract's hand-over call (section 5). An end decided in the old founding after the
  new one was made is handed over, not applied (Dagda). The value as the founding was
  founded is kept until every former member is back or declared gone, so that each
  return is judged against it (Mimir). The hand-over is readable on every member
  (Lugh). The hand-over is kept across restarts until the host has answered each item or an
  operator ends it (R13). The protection of the returning node's own copies from
  collection ends only at the host's explicit answer or, where the host never answers,
  an operator's act (R13; Dagda), also when the hand-over is empty
  and also for a retired member that returns (Macha); late data from a returning
  retired member, writes outside the clock's bound and writes under differing options
  are kept, with their original write stamps, until answered in the same way, by Dagda (Aonbharr, Lir). Nothing handed over grants a role: the founding joined keeps
  its administrators and its sign-in method.
- A former member an operator declares gone for good gets a `gone` record; the keeps
  against it end and hosts are told `member_gone`.

Two foundings that cannot settle it themselves: the node holds its lease (both sides are
alive and decide); or the two foundings were made from one by two acts; or the node
would be going back to the older founding. Each side refuses the other's sessions with
`no: other_founding`, naming both, and tells its operator and its hosts. Nothing is
automatic. The operator picks, and on each node that is to move runs "leave this
founding and join that one as a former member": the same join and hand-over, in either
direction. Where the founding joined still lists the node as a member, the node takes a
new node incarnation there, decided without its vote.

### 4.10 The clock

- `now()` never fails, for want of peers or for any state of the clock. A lone node
  restarted behind its durable ceiling stamps just past the ceiling and tells the
  operator.
- The cluster's time, at a node, is the middle value of the clocks of the members it
  reaches, itself among them, each as last reported and aged by the node's elapsed-time
  clock. When the members reached are a deciding half of the list, that value is the
  cluster's time for everyone and the bound is judged against it. When they are fewer,
  the node still corrects towards the peers it sees and says that its bound is "not
  known" (R11's "a node that can see peers"; conf. F05). A node that reaches nobody uses
  its own clock.
- A node that finds its clock beyond the bound stamps with the cluster's time and
  reports; it does not refuse (R11). A node that ran far ahead takes a clock
  incarnation: new writer ids from the cluster's time on, its old stamps held as out of
  bounds. That is kept in the node's own state and told to peers; it is not a list
  record and changes no seat (4.8).
- At a merge the bound is judged per register from the two heads and the list's
  records, never from the merging node's clock or the arrival time. A write beyond it
  does not win by its stamp and goes to the host marked `clock_out_of_bounds`.
- Hosts are handed, as a clock port, the corrected time, its bound, and whether this
  node is inside it: yes, no, or not known. Today's `true_time()` refuses when it cannot
  bound the clock; its place is taken by that third answer. A caller that must have a
  bounded time asks for it as part of a decided operation, which needs a deciding half
  anyway. Both marks (`late`, `clock_out_of_bounds`) are given on each version of a
  keep-both key at a read.

### 4.11 Capabilities

Whether a member checks guards, keeps the stamp floor, or reads a stored format is a
field of its record in the list. A change that needs a capability reads the list.
Placement leaves a member that lacks a needed capability out of the sets that need it,
so it never stops them. Nothing waits for an advert, and nothing needs every replica to
have published one.

## 5. The contract: what Dannan gives Dagda and hosts

Versioned and asynchronous; every call has a deadline; every completion is posted to the
caller's executor; every answer about more than one node is evidence, never a bare
boolean; a call to a node that is down fails promptly. This is the contract's second
version; a host reports the version it was built against and a mismatch is refused.
Reasons and marks are named values, not free text.

- The founding: its id, generation and ancestors, readable at once from a session and
  from a store (Ath), with the former members still missing.
- The list: read at once, at the version held: the members in order with their fields,
  the placement version, the settings (F, G and the rates among them), holds. Beside
  it, as advice only, which members this node reaches now, and each member's current
  address and when it was last heard (Lir, Macha). Retired members, with the times
  they were marked silent and retired, are readable at any time (Macha). A subscription delivers each
  new record, in order. Events on one node are delivered in one order.
- This node's states (4.3), readable at once and told when gained and lost. For each
  set or space the node is in, four more and a count, told the same way and carried on read
  answers (conf. F06): `arrived` (latched: a formation that includes this seat has
  opened at this node and it holds the set's state; lost at a new incarnation),
  `not_behind` (now: behind no holder of the set that it reaches, however few; a node that
  reaches none is not behind: Ilmarinen), `holders_reached`, the count of holders it reaches, itself not
  counted (so a node whose stores are lost tells "a holder is in reach", where it
  passes calls on, from "alone", where it refuses by name: Mimir), `caught_up` (now: not behind, and it and the holders
  it reaches are more than half the set, so a set of one is caught up),
  and `may_decide` (in touch with a deciding half of the set, arrived, and holding the
  fence's lease). Until a seat has arrived, strict reads and decided operations of
  that set answer "arriving". Plain writes and local reads of a merged space never
  do, and a local read of a decided value the node already holds answers, marked
  `behind`, also between adopting a founding and the set's opening (Manannan: a
  zone's serial; Aonbharr). Each set's loss mark (4.7) is readable at once the same
  way (Louhi).
- Placement: `place(...)` as in 4.7, callable by anyone, at any version held. Several
  spaces may be placed under one shared placement name, so that they sit on the same
  members (Mimir). A member
  placed in a set and not yet arrived is skipped by readers and owed the data.
- Decided operations on a set: a change (a function of the current value); a strict
  read; a change over several sets (refused whole, naming the set that lacked a
  deciding half); a lease on a register: granted with its number and its term, which is
  counted on the holder's clock from the moment it sent its request, renewed, given
  up, with an event when it is lost. A change may carry a stamp, in three forms (4.7):
  a stamped change whose stamp the engine picks; an unstamped change or a strict read
  that raises the set's stamp floor and tells it; and a stamped change over several
  sets under one stamp (Kvasir). A function may hand back an answer of its own beside
  its change, also when it keeps the value: the caller is given the one from the run
  that was decided, and it is never stored or sent (Kvasir). A change may cover several registers of one set (one slot
  of a host's table), given as a function and carrying one stamp: it is an offer over
  several keys (4.7), proposed by the asking node. Within a change over several sets,
  one set's intent may cover several of its registers, laid whole or not at all, by
  such an offer (Kvasir). The transaction record stays (Kvasir): a write-once verdict
  register, lays that are one-register changes, a resolver and a sweep, kept over
  the new formations. The verdict is written once; the record while pending is not. To
  ask a record's state with a snapshot is answered with its verdict; where it is still
  pending, the asking makes it decided that the record commits only above that snapshot.
  That push is part of the register's decided value and so outlives a change of
  formation. A commit's stamp is above every push and above the `after` bound its host
  gave, and the answer tells the stamp (Kvasir). One such transaction may name registers in any slots of any
  spaces of a domain, and of any domain of the founding its host opens: the record is
  one register in the slot its own name falls in, each lay is a one-register change
  in its own set that names the record by space and name, and the resolver reads the
  record strictly. The host's part: its sweep finishes before a space that holds
  lays, or the record's space, is ended (Kvasir). A host's own intents inside its values (Kvasir's rows) are not
  the engine's intents, and the rule "a register that carries an intent with no
  verdict takes no other decided change" (4.7) speaks only of the engine's change
  over several sets. The forms of change that can be passed on to another
  member to decide are at least set and remove, each conditional on the value or the
  count read (Ath). A set's owner may supply a check
  that is run at each member before it accepts a change (the join agreed with Dagda,
  B4, J5). Answers as in 4.7. An operation
  whose round was started and whose end the node could not learn answers "outcome not
  known", never yes or no. The answer carries the ballot, as evidence, and the place
  the change would have taken; no call takes a ballot. A strict read afterwards
  settles the round: a place below that one means the change did not happen and never
  will; that place means this change or another proposer's, told apart by the value;
  a later place cannot say. A host that must know which change stands puts its own id
  in the value. A strict read is itself a round, so once one has answered for the register
  the unknown round can no longer take effect: it stands already in the line of
  values the read answered from, or it never will; and a change asked after that
  answer, by any node, is decided at a later place than the unknown round's, if that
  round was decided at all (Kvasir). Where a failure goes is one rule for every call:
  the fault is one word (`refused` beside a refusal; `timed_out` beside an outcome not
  known, the one fault after which a write may yet land; otherwise the call was not
  made), and the answer's value says the rest. Whatever ends the wait once the change was
  sent (the deadline, a cancel, a shutdown, a lost link) answers `timed_out` with
  `not_known`; `cancelled` is only for a cancel before anything was sent (Ath, Macha).
- A subscription to decided changes of a key or a space. To one key it resumes from a
  formation and count; to a whole space it starts from the present, because a space
  has no place of its own; a caller that must miss nothing subscribes first and then
  reads.
  One that cannot resume from where it stood says "some may be missed, read again" and
  goes on from the present value (Ath).
- Numbers: a block of numbers that belongs to this node alone, and numbers decided in
  one agreed order (R14). A block is taken as 3.12 says; the caller may bound the
  numbers, and a block that would pass the bound is refused, `numbers_spent` (Ath).
- Records a host may ask for: a hold (for one member or standing; naming spaces or its
  whole system) and its end; a change of the settings of a space it owns; its system's incarnation; its system fields; a member's
  `leaving`; a delay of its own member's `retired` at a stand-down, with a named
  reason, shown among the holds as a delay and ended by its version by the host or an
  operator (Manannan); a line in the founding-again warning.
  Under a standing hold for "any member", `hold_ended` may name one member (Kvasir):
  it ends the hold for that membership only, and the member is under the standing
  hold again once it has joined again. The list shows, with a standing hold, the
  members it has been ended for (Kvasir). A `gone` record for a member releases its seat
  from a standing hold the founding carries, as the operator's end of the hold for
  that member.
- Acts an operator runs through Dannan's own tool, needing no host's sign-in: found
  here; found again; leave this founding and join that one; declare a former member
  gone; start again without lost stores; declare an unavailable store lost; end a
  hold; make this node new (its id and Dannan's state are dropped; stores it holds
  are set aside, as a stranger's leftovers, 4.4; what else a host keeps on the node,
  such as containers, is the host's: each host is told by an event and answers by a call whether it keeps leftovers there, which `stranger` then follows, 4.4: Louhi); lengthen the time objects are kept
  after a founding again (Macha); stand as restored, which is also what ends
  `chains_differ`: the operator picks the chain to keep and runs it on the nodes that
  hold the other, and where that leaves nobody to decide, founds again. The tool
  reaches a running node, a waiting one included (it holds its state directory, so no
  second process may open it), over the node's own listener on the loopback address,
  and shows it is the operator by reading the node's key and signing the node's
  challenge with it (of the node's identity algorithm, never RSA: Fintan); a waiting node's message names
  the command. The node always answers this route on the loopback address, and its port
  is read from the state directory. The asking half is in the library as well, so that a
  host's own command can call `found_here` (AthenaSIP). Built with the found
  act (section 8, step 2). A host may register acts of its own on that route: it names
  them when it starts, and the node routes them behind the same check of the key (Ath,
  AthenaSIP; the maintainer, 2026-12-26).
- The hand-over (4.9): `read_handover` and its answer, for a host's registers kept in
  the engine; Dagda gives the same for spaces.
- The held mark: a system tells Dannan each store directory and space identity it comes
  to hold or ends; Dannan answers at start which are whole, lost, unavailable or never
  held.
- The clock port (4.10).
- Events about this node: each state of 4.3, with its cause (`member` says: founded,
  joined, founded over, joined as a former member, back from away). The found and
  join acts answer the same cause, so a setup step run again goes on only where it
  founded and never where it joined (Ilmarinen). A set's events name the slot and the
  life of the space, as a set's standing does (Louhi). `member_gone` is told only at a
  `gone` record, never for a member that was only retired (Lir). About others:
  `member_joined`, `member_silent`, `member_returned`, `member_leaving`, `member_retired`, `member_gone`,
  `hold`, `hold_ended`, `incarnation`, `set_moving`, `set_reformed`, `founded_over`,
  `former_member_joined`, `other_founding`, `objects_due` (told before the first
  removal of objects kept after a founding again; Macha), `lease_wait_ended`, and
  `peer_in_reach` and `peer_out_of_reach` as advice, before any `silent` record
  (Ilmarinen). `set_reformed` and `founded_over` are delivered on a node before the
  first decided answer from the formation or founding they name (Kvasir).
- Reasons, one set for both halves, each a refusal at once: `not_founded`,
  `already_founded`, `holds_stores`, `no_majority` (names the set; names the list when
  the fence is the cause), `majority_in_reach`, `joining` (a decided vote or a list
  vote asked of a node still joining), `arriving`, `not_caught_up`, `leaving` (a new
  seat or a new lease asked of a leaving member, which grants none and passes the
  request on to a member that may; Ath), `retired`, `not_a_member` (a step or
  vote from a node the list at that version does not show), `capability_missing`,
  `version_refused`, `stores_lost`, `store_unavailable`, `options_differ`,
  `space_ending`, `domain_ended`, `change_pending` (naming the change and its first set), `directory_recovering`
  (naming the domain), `lease_wait` (with the time left), `numbers_spent` (a block of a
  node's own numbers would pass the caller's bound; naming the name), `chains_differ`,
  `other_cluster`, `other_founding`, `domain_not_decided` (the domain has no decided
  entry and its maker cannot decide it; the host decides or ends it; Dagda),
  `settings_unfit` (a founding whose times cannot carry the list's fence, 4.6; it names the setting and
  the figures, and changes nothing). This
  list fixes no order; the order of the names is the header's.
  Dagda's half
  alone uses `no_merge_given` (a write to a space opened with no kind given),
  `format_not_read`, `no_entry` (the operation names a domain this node does not hold: no decided entry,
  no entry to be and no brought data of it; never made, or ended and since gone; or a
  fixed domain whose decided identity has not yet reached this node; it names the
  domain),
  `no_such_class` (a write or a reference names a class its domain was not born
  with; it names the class; a class that exists and cannot reach its copies is a
  shortfall and never this) and `no_space_named` (an object put that neither names the
  heads space it is for nor says it is kept for the grace time only).
- Answers to a read that are not refusals: `copies_unreachable` (no copy in reach now)
  and `named_and_gone` (named, and collected; also an event).
- Marks on an answer, not refusals: `late`, `clock_out_of_bounds`, `name_unconfirmed`,
  `number_pending`, `set_moving` (for a decided set: a formation is being opened; for
  objects: the current placement is not yet repaired by all), `options_differ` (on the
  writes of the open that lost), `not_known_decided`, `behind`; and the hand-over's own
  three, `held`, `brought`, `named_and_gone` (4.9).

Identity (conf. F08). A space's identity is its domain, its name and the name's count,
within the founding its store is bound to; it is never made at a first write. A count
above nought carries the founding it was raised under. A count given at a birth
also carries the loss mark of the directory set the name falls in (4.7), so a name born
after a directory loss is never the identity of a birth that was lost. A thing a host makes by an
explicit act has a random identity made at creation, with the name as an attribute.
Stored data is keyed by identity, so two things of one name cannot merge by accident.

Not Dannan's: administrators and the sign-in method. They are each host's own data, of
the kind the host states, seeded by the host's setup step, or at the `member` event with
the cause founded (Ilmarinen); the list carries nothing of them (R16; section 11).

## 6. The state table, Dannan's half

A cell is `may`, `may, reports`, or `no: <reason>` (refused at once, never a wait). A
bare `no` is an act that does not arise in that state and is refused `not_a_member` if
asked; `-` is a row seen from outside, with no act of its own. Tests are drawn from it,
one case a cell. Rows are the states of 4.3 and four conditions (restarted, silent as
others see it, returning, mixed versions), in Dagda's numbering; rows S13, S14 and S14a of draft 3 (forked, yielded, merging) are gone with
their subject, and S13 is reused for a former member.

Membership acts. F the found act run here; L proposes or votes on a list step; R takes
part in retiring a silent member; U found again run here, or its record met; J meets a
node of another founding.

| Row | F | L | R | U | J |
|---|---|---|---|---|---|
| S2 not founded | may: founds, becomes S3; `no: already_founded` naming a founded peer in reach; a memory-only kind may found by its start flag when no peer is configured | `no: not_founded` | no | `no: not_founded` | joins the first founding it reaches, as new |
| S3 alone | `no: already_founded` | may, alone | nothing to retire | may after a restore of itself; else `no: majority_in_reach` | `no: other_cluster`, or as S13 if the other was made over its own |
| S4 one of two | `no: already_founded` | both up: may. Second away: the first may. First away: `no: no_majority` | the first may retire a silent second; the second may not | may on the second when the first is gone; `no: majority_in_reach` on the first | as S5 on the first; on the second alone, as S12 |
| S5 member, lease held | `no: already_founded` | may | may; hosts told first | `no: majority_in_reach` | `no: other_cluster`; `no: other_founding` where the two are related; operator told |
| S6 joining | `no: already_founded` | is the subject; a vote asked of it: `no: joining` | `no: joining` | `no: joining` | `no: joining` |
| S7 restarted | as the state it resumes | may once it has shown its start stamp; never waits to serve merged data | answers "cannot say" until up `dead_after` | as the state it resumes; adopts a founding not before the time of 4.9 has run from its start, which is for a founded node the act did not reach: an unfounded node, and a node in reach answering the act under its step 3, do not wait (Manannan) | as the state it resumes; joins by itself not before the time of 4.9 has run from its start |
| S8 unfounded | `no: holds_stores`; founding over is U | `no: not_founded` | no | may, by the operator's act; or adopts a founding that names it as going on | joins a founding that lists it, keeping id and data |
| S10 restored | `no: already_founded` | counted, gives no vote and no acknowledgement until its new incarnation is decided by the others | no | may: the restore tool founds again where nobody is left to decide its incarnation | no |
| S11 stores lost | `no: already_founded` | may (Dannan's state is whole) | may | as S5 or S12 | as S5 or S12 |
| S11c store unavailable | `no: already_founded` | may | may | as S5 or S12 | as S5 or S12 |
| S12 cut off | `no: already_founded` | may propose and vote; `no: no_majority` only when a deciding half does not answer | may vote; cannot gather a deciding half | may, by the operator: founds again on the nodes named | lease not held for the time of 4.9, or held and nothing decided by the test of 4.9: joins by itself a founding made over its own that lists it as a former member, or adopts one that names it as going on. Otherwise `no: other_founding` (a former member) or `majority_in_reach` (named as going on), the operator's |
| S13 former (its founding was founded over, it was not carried on) | `no: already_founded` | in its old founding, as the state it has there | the same | the same | lease not held for the time of 4.9, or held resting on itself alone and nothing decided by the test of 4.9: joins by itself. Otherwise `no: other_founding`, operator's "leave and join" |
| S15 silent (as others see it) | - | counted, absent | is the subject | - | - |
| S15b leaving | `no: already_founded` | may | may | adopts a founding that names it as going on; else no | as S5 |
| S16 retired | `no: already_founded` | `no: retired` | no | adopts a founding that names it as going on, where its chain agrees; else no | joins a founding made over its own as a former member, listed there or not |
| S17 returning | as S6, with its old id and a new node incarnation, after closing its old seat's formations | as S6 | as S6 | as S6 | as S6 |
| S18 mixed versions | - | may; a joiner that cannot be served: `no: version_refused` | may | may | as S5 |
| S19 stranger | as S2 | as S2 | as S2 | as S2 | as S2; it is left running and the operator is told of the leftovers, which are the host's to judge |

Operations. Da a decided operation asked here; Dv this node votes in a set; Q
`members()` and placement answered here; T the clock; E what hosts here are told.

| Row | Da | Dv | Q | T | E |
|---|---|---|---|---|---|
| S2 not founded | `no: not_founded`; merged operations too (it holds no store) | no | may: itself, marked not founded | stamps from its own clock; corrected at the join | `not_founded`, naming the command that founds |
| S3 alone | may | may, one of one | may | may | `member` |
| S4 one of two | may; passed to the first when asked on the second | the first alone, or both; reports the real holder count | may | may | `member`; `cut_off` on the second when alone |
| S5 member, lease held | may | may, reports holders; the lease checked after the vote is kept | may, with reachability beside it as advice | may; hands hosts the corrected time and bound | `member`, `set_moving`, `set_reformed`, `hold`, `member_silent` and the rest of section 5 |
| S6 joining | passed on | no, until a formation with it has opened at it (`arrived`); strict reads and decided operations answer `arriving`, a decided value already held is read locally marked `behind` | may: the list it was given, marked joining; placement skips it and owes | corrected before its first stamp | `joining`, then `member` |
| S7 restarted | as the state it resumes | the same, once the lease is held and its start stamp shown | may, at once | may | the state it resumes |
| S8 unfounded | `no: not_founded`; merged reads and writes are served from the stores it holds | no | may: itself, marked unfounded | may | `unfounded`, naming the command that founds over its stores |
| S10 restored | passed on | no, until its new seats are seeded and open; `no: not_caught_up` | may, marked behind | may | `restored`, then `member` |
| S11 stores lost, peers in reach | passed on for the lost store's sets; others may | no for the lost store's sets until its new seats have arrived; others may; merged writes and object writes are taken at once, as a new writer | may | may | `stores_lost`, naming the directory and spaces |
| S11b stores lost, alone | `no: stores_lost` for the lost spaces; others may | as Da | may | may | `stores_lost` |
| S11c store unavailable | `no: store_unavailable` for that store's spaces, passed on where a holder is in reach; others may | no for that store's sets; others may | may | may | `store_unavailable`, then the state it resumes |
| S12 cut off | passed on if a member that may decide is in reach, else `no: no_majority`; a local read of a decided value it holds answers, marked `behind` (Kvasir); ending a space `no: no_majority`; a read with no copy in reach `copies_unreachable` | no: no lease; `no: no_majority` naming the list; a close is still answered | may: the list it holds, marked cut off | may: never refuses for want of peers; bound "not known" | `cut_off`, then `member` |
| S13 former | in its old founding as there; once joining, passed on | no in the old founding from the moment it stops there; new seats as S6 | may: both foundings named | takes the joined founding's time | `other_founding` or `former_member_joined`; the hand-over |
| S15 silent (as others see it) | - | counted absent; stays in its sets until retired; under a hold, a re-form of a named space waits for it; "gone for good" and cleanup wait for its return or retire | listed, marked silent | - | `member_silent`, then `member_retired` |
| S15b leaving | may | may, in the formations still open with it; placed in no new one | may, marked leaving | may | `leaving`; others see `member_leaving` |
| S16 retired | `no: retired` | no; a close is still answered | may, marked retired | may | `retired`; it rejoins as a joiner, and whether what it brings back merges or is late is Dagda's judgement, space by space (3.2, 4.4, section 10; Ilmarinen) |
| S17 returning | passed on | as S6 | as S6 | as S6 | `joining`, then `member` |
| S18 mixed versions | may | a member lacking a capability is not placed in sets that need it; asked there: `no: capability_missing` | may | may | `member` |
| S19 stranger | as S2 or S3 | as S2 or S3 | may | may | `stranger` |

## 7. What must always hold, and why it does

- I1. Within a founding there is one record for each version of the list. One write-once
  decision by a group fixed by the chain, whose deciding halves always share a member
  (4.1).
- I2. A founding's chain never branches. A new founding is made only by an operator's
  act, has its own id and a higher generation, and nothing of one founding is counted
  in another (4.1, 4.9). Two chains under one founding id are caught and held, not
  merged (4.8).
- I3. No two formations of one set decide at once. A new formation writes nothing until
  every earlier one is finished: by its own deciding half promising to close (no time
  involved), or by all its seats having closed or left the list and been waited out
  (the fence and the guard) (4.6, 4.7). Every formation after a set's birth is
  read from the chain every member holds, the birth is write-once in the directory for
  an identity, and no identity is given out twice (the loss mark, 4.7); nothing of a formation's number is kept
  anywhere else (4.7).
- I4. A decision of a set is carried into every later formation, unless every seat that
  held it is gone, or, at a founding again, had not answered when the set was opened;
  both are reported, naming the formation, when the set is opened or, where the nodes
  going on did not know the formation, when its holder comes; in the second the value
  is handed over when its holder comes (4.7, 4.9).
- I5. A lease's number never goes back within a founding, nor from a founding to one
  made over it (4.7, 4.9).
- I6. A member that lost or put back its state gives no vote and no acknowledgement
  until the others decide its new incarnation, with the stated worst case for a restore
  nobody announced (4.8).
- I7. A merged write is never refused for want of other nodes, and no read waits. The
  named exceptions are states of one node, not of the cluster: `not_founded` on a new
  node that holds no store, `stores_lost` on a node with no holder in reach and
  `store_unavailable`, for the stores concerned; with a holder in reach `stores_lost`
  refuses no merged write (4.3, 4.4, 5; Ilmarinen).
- I8. Placement is the same answer on every node that holds the same version and the
  placement function the list names, and the same birth entry for the space (4.7).
- I9. Nothing a node holds is dropped without being named: late data, a former member's
  values and marked names go to the host (4.4, 4.9).
- I10. Every set has a first formation that can be read from the chain or from its
  directory entry, which is written once for an identity and never for the identity
  of a birth that may have been lost (the loss mark), and the order of a formation's
  members is fixed by the list (4.2,
  4.7).
- I11. A change over several keys of one set is decided at all its keys or at none; no
  round, no opening and no loss of seats takes it for some of them, and dropping one
  loses nothing it had replaced (4.7).

The rules, checked.

- Rule 1: a list of one decides everything alone; the found act asks nobody (4.4). A
  node not yet founded is not a cluster (R26).
- Rules 2, 3, 5: only decided operations refuse for want of other nodes, with
  `no_majority`, and only for want of a deciding half of their own set or of the list's
  lease. The second is the fence, ruled in R15, and is a case of "must involve a
  majority". Two more refusals touch decided operations only, and are this design's
  reading of rule 2, ruled by the maintainer (section 11 items 37 and 39):
  `change_pending`, a register waiting for the verdict of a change over several sets
  whose first set may be out of reach; and `directory_recovering`, a directory set
  that serves no name of its domain after a reported loss until its members in reach
  have told it their entries again. A third, `lease_wait`, refuses only the grant of a
  lease, for a bounded time after a loss (4.6). A fourth, `domain_not_decided`,
  refuses the decided calls of a domain a returning node brought, or one made cut off
  by a maker no longer a member, until its host
  decides its entry or ends it (4.1; section 11 item 44): `no_majority` would be
  false there, with a majority in reach.
- Rule 4: a merged write uses no round; the list is read locally; a list step and a
  decided change are one round among their own group.
- Rule 6: no step, vote, founding or move needs every member. Three things wait, none
  of them a refused operation: "gone for good" (R15) and cleanup (R16), each ended by
  the member's retirement; and a re-form's wait for a silent survivor, ended by its
  retirement, or for a held seat, ended only by the member's return or the hold's end
  (4.5; section 11 items 3 and 21).

## 8. Where today's code stands

Read on develop at b9e80d6a, read only; redone from the feasibility review, which found
five statements of draft 3's section wrong about the code.

What exists and is kept.

- The single round (prepare, promise, accept, the kept vote), a register per name, and
  the ballot as it is (`agree/caspaxos.h` 42-48). The ballot is not changed: an acceptor
  already refuses a request for a set of a lower version at admission
  (`agree/caspaxos.cpp` 80-83), and the formation number takes the place of that set
  version (feas. 1, 23).
- A genesis different from one's own is refused at the handshake and on each request
  (`node.cpp` 771-783, `agree/wire.h` 34-62). That is the "another founding is refused
  whole" of 4.1, already there; with no merging nothing has to hold two at once.
- The ports for time and timers, one place where a vote is answered, and a question
  sent to every peer each heartbeat (the clock probe): the fence rides on them (feas.
  16).
- A durable file store for Dannan's own small spaces (`agree/file_store.h`), which
  holds the chain's acceptor state (feas. 10).
- The served-spaces record and the served gate (`identity/served_spaces.h` 30-44,
  `placement/served_gate.h` 11-15, `node.cpp` 937-964) and the sealed counters: the
  held mark and the restore finder extend them (feas. 4).
- An ordered incarnation decided by compare-and-set in the roster
  (`placement/roster.h` 58-74): the node incarnation of 4.8 starts from it (feas. 5).
  The gossiped record's "incarnation" (`membership/node_record.h` 73-76) is a different
  thing, the process's start, and is called the start stamp here.
- The registers layer, which already hides sets from a hosted system and forwards
  operations carried as data (`agree/registers.h` 116-125). Decided operations are data;
  a closure is not passed on (feas. 21).
- The joint transfer (`agree/caspaxos.cpp` 748-754, 1333-1343), which gives what case
  (a) gives. It may serve as case (a)'s first implementation, provided it writes the
  same durable promise a close writes; the close message is needed for case (b) and for
  answering a node that holds no lease (feas. 2).

What changes.

- The count. `majority()` is n/2+1 at `agree/caspaxos.h` 58 and at least eight sites,
  with no order to break a tie by; two published rules say the opposite of the first
  member's tie-break. One function of (ordered members, answering members) replaces
  every site (feas. 3, 13).
- Who chooses a set. No majority is counted over the nodes heard; the fault is one step
  back: callers choose sets from the nodes heard, and the local roster is seeded from
  nodes seen to join (`node.cpp` 736-746, 814-834, 842-860, 877-881, 921-934). Sets come
  from placement over the list (feas. 7, 15). Most public agreement signatures stop
  naming a set.
- Placement's input: the list's members, not gossiped records; capacity from the list's
  fields; no demotion by advertised health (`placement/placement.h` 43-61, 74-114)
  (feas. 8).
- The three membership records become two: the gossiped membership stays as
  reachability; the local agreed roster and the roster value are replaced by the chain,
  with the public calls on them (`context.h` 215-246) changing meaning (feas. 22).
- The engine's two waits on a node's own clock (`promise_life`, `recovery_wait`,
  `agree/agreement.h` 418-429) stay as liveness aids; the fence is the only place safety
  rests on time (feas. 9).
- The clock stops refusing in five places (`contract/hlc.cpp` 73-95, 106-115, 164-176;
  `context.h` 173-178, 570-574; `agree/registers.h` 30-36; `node.cpp` 2202-2204) and the
  cluster's time is computed, which it is not today (feas. 19).
- `all_publish` needing every replica's advert (`agree/agreement.cpp` 1576-1582,
  2107-2128) goes with 4.11.
- Founding from a configured genesis that needs every node goes with the found act.

What is new.

- The chain's acceptor: its voters are read from the record before, not from a slot's
  set, so it is not a round of the present engine (feas. 11). Small: one write-once
  decision per version. Not bound by the engine's voting groups of 64
  (`agree/wire.h` 26); a set stays bound by 64, which no replica count approaches (feas.
  12).
- The fence: the lease, the answer's fields, the check after the durable vote write, a
  bound on the whole heartbeat cycle and not on its period (`node.cpp` 1920-1925, 2134),
  and a time adapter that counts suspended time (feas. 24).
- Formations: the formation number, the durable close and "opened" mark in the slot
  record, the walk back, case (b). The store port changes, and with it every hosted
  store (feas. 14); the same change carries the two stamps and the vote count of 4.8
  (feas. 17), so the port changes once.
- The directory of sets, a change over several sets, the found act, founding again, the
  former member's join and hand-over.
- The contract's second version: states, events, named reasons and marks; none exists
  today (feas. 20).

The order of building, each step shippable and tested from the table before the next:

1. The deciding-half function and the list's order, at every site.
2. The chain with its own acceptor, beside the present roster, then in its place; the
   found act; joining; `silent` and `retired`.
3. The fence on the existing probe.
4. Placement over the list behind the registers layer; capabilities in the list.
5. The store port change: formations, the close, case (a) then case (b); the held mark,
   stamps and vote count; incarnations.
6. The directory; changes over several sets; ending a space.
7. The contract's second version: states, events, reasons, marks.
8. The clock.
9. Founding again and the former member's join.

Hosts move to the second contract version at step 7. Steps 1 to 6 keep the first
version's calls working on a cluster of the present shape. The transaction record
stays (Kvasir): its calls of contract version 1 work until step 7, and version 2
declares them beside the registers.

## 9. What would make this more than paper

Nothing here has been run. How the work starts is ruled (round thirty-one, "Build
stable parts, model 4.7"): the parts that have stopped moving (the chain, the fence and
its leases, the founding act, formations, founding again) are built while the rule for
a change over several keys is checked as a model, and that rule is not built until its
model passes; the hosts' agreement stands in for the maintainer's own review of the
table ("Hosts' agreement is enough"). Before code, the four protocols that carry safety are small
enough to be checked exhaustively as models, apart from the product: the chain's step;
the fence with the guard; opening a formation, both cases, with a close racing an
opening write; an offer over several keys of one set, with a second offer for one of
its keys and an opening racing it, an offer one member accepted over a decided value
and then dropped (Kvasir), and the loss of a deciding half after a value was built on
a decided offer (Epona), an offer accepted over another not yet whole, a value past an
offer's count at a lower ballot, and a stale member behind the cap answering a close
(safety N3, N18, N19), an offer dropped where the member that accepted it was behind
a decided value (Kvasir), a decided removal's record dropped while a member still
holds the value removed, a count read before a removal, and an accept
delayed past the drop of a removal's record (Mimir), an offer's result
in a merged space exchanged before it is whole (Manannan), a condition on a key that
is read and not changed (Epona), late and repeated learnings, late copies from an
exchange, and removal floors over two keys of one set (one key alone cannot raise a
floor from another) with a removal's record outside the
summary (safety P1, P2, P5), and with it a member that holds nothing at a key and
takes the removed value late from a member behind, a member counted by a copy below
the decided ballot and by a copy of an offer not yet whole that is then put back, a
member seen to hold the record and then restored from an older copy, with the record
dropped by the other two before and after its new incarnation (Mimir), a
member's store carried into a new incarnation that missed a removal the others then drop
(Dagda), a
restart that forgets which members were seen to hold, an opener that holds nothing at
a key where a closer holds only the record, and an offer that names nothing held at a
key whose record a deciding half has dropped; the opening as one act, a vote on a mark not yet decided
(safety N22), a level summary with the registers
that differ, two openers, and a leftover at a member that did not answer the close
with only reads afterwards (Mimir); and adopting a founding made
over another, with two operators running the act at once. A long run of
`space_settings` records is modelled with them (Kvasir, Mimir). Then the table gives the tests, one a cell, each seen to fail first.
Founding over existing stores is proved on a copy of live state before any live node.

The liveness to be shown by the same models: with a deciding half in touch and steps
proposed no faster than the paced rate, no member loses its lease on the list, and a
due formation opens. One known limit: a member whose acknowledgements straddle two
versions at every heartbeat through a long run of `system` records holds no lease for
that run; the pacing of 4.1 is what bounds it, and the figure wants measurement.

## 10. The joins with Dagda's half

- Decided spaces live in Dagda on this engine (R16). The unit counted is the space; its
  set is placed by the list, and its birth, its settings at birth, its count and its
  end are its directory entry; a later change of its settings is a list record Dagda
  asks for (4.7; section 11 item 34).
- Identity: domain, name and count, in a store bound once to its founding (R26.4). A
  count above nought carries the founding it was raised under (Dagda R26-1). Merged data
  itself names no founding.
- The list gives the placement version, and for each space the version it is placed
  at, which a `space_settings` record raises for that space alone; objects are placed by
  their domain's settings, at the version that domain's objects are placed at (4.1).
  Dagda keeps, in a merged space of its own, the version each storing member's repair
  is complete for; the space is written by the members that store and held by every
  member that runs Dagda for the domain, since any node that answers an object read
  reads it (Dagda). It is kept as one key for each member and incarnation, carrying
  its version and the domains that are exceptions, not a key for each member and
  domain, domains being many (Dagda). Until every storing member is complete for the version a domain's
  objects are now placed at, a final "none" for an object of that domain needs every
  storing member's answer or its retire; after that the object's set is enough (Dagda;
  safety G42).
- The late judgement is Dagda's, from what the space has dropped and what the returning
  member has merged: each space carries, by writer, the highest number whose tombstone
  or mark was dropped; a returning member carries, by writer, what it has merged; it is
  late for that space exactly when its summary does not cover what was dropped. No time
  is needed, and nothing is kept in the list for it. This takes the place of round
  ten's "the agreed list records when each member last merged" (conf. F07; section
  11).
- `arrived`, `not_behind`, `holders_reached`, `caught_up`, `may_decide` and the `arriving` answer are
  defined in section 5; Dagda's half reads them as defined there.
- Taken into Dagda's header from the hosts (2026-12-26): an answer marked "not known
  decided" on ending a domain, deciding an entry and a decided space's birth, where the
  deadline passed with the change sent (Kvasir); the spread a write seeks is bounded
  by the members that may hold its class, in reach or not, with that count beside it,
  so a cluster of one member is not short for ever (Ilmarinen; rule 1); a write may
  name the count it seeks, never above its class's copies (Aonbharr); a brought key
  is kept as written, with its original stamp, as 4.9 promises (Lir).
- A hold makes Dagda's cleanup in the named spaces treat the member as not retired
  (4.5). `gone` ends the keeps of 4.9.
- A lease's number is (formation number, count), with the founding id beside it. The
  fence time is readable from the list and the longest lease term is an option of the
  space, which does not shrink under a live lease (4.6); no lease is granted or renewed
  on a register until the waits of 4.6 and 4.9 have passed, and the wait of 4.6 is
  part of the set's state, which Dagda's store carries with the set (safety G36).
- The held mark is Dannan's; a system tells it what it holds. An ended space leaves it.
- `options_differ` is a reason (the losing open is refused) and a mark (on the writes
  handed to the host).
- Founding again: stores are rebound, sets re-formed with no guard, values marked "not
  known to be decided", deletion marks kept (4.9). The former member's join: the store
  is rebound, its old spaces set aside as brought data, and `read_handover` gives the
  host both sides (Dagda R26-3).
- Moving a key from a merged space to a decided one is one change over both; a space
  whose keys can move should be keep-both. A host that gives each thing a space of its
  own names the space by the thing's random identity.
- Two calls cross the boundary and are joins too (Dagda): the owner's check, which the
  engine runs at a member before that member accepts a change (B4); and Dagda's
  telling, by the set, "this member durably holds everything decided in this set up to
  here", which is what clears a set's tie-break flag (4.9).
- A change over several keys of one set is one durable write because it is one change
  of the space's head, which Dagda has. That holds within one space only: two spaces
  at one member have two heads and no single write, and a change over them is a change
  over several sets, with `change_pending` (Dagda).
- An open that never makes (Louhi). For a decided space, and a merged space with a
  directory entry, "never born" or "ended" is the directory's answer. For a merged
  space with no entry a node can say only "not held here", never "does not exist"
  (Dagda).
- Joins added by the answers on draft 4d, each checked by Dagda before draft 4e and
  its conditions taken: what a member holds
  that the cluster had not seen at a domain's end, and the keeping of it until the
  host answers (4.1; Ath); a class's capability and the class of objects already
  stored (4.1; Macha); the count floor and the ballot floor, kept beside the
  summary's root and never inside the tree, and a removal's record, which is outside
  the summary (4.7; Mimir); an offer's result held out of the merged exchange until whole (4.7;
  Manannan); deciding a brought domain's entry (4.1; Ath); a founding over old stores
  keeping its domains' identities (4.1; Mimir); the whole mark's durability where a
  proposer reads its own change (4.7; Epona, Mimir).

## 11. For the maintainer: choices inside the mechanisms

Each is a choice this design had to make, and each can be made the other way. Items
11, 17, 20 and 21 were put to the maintainer and ruled in round twenty-eight, items 37, 39 and 41
in round twenty-nine, item 44 in round thirty; the rest change no ruling's words.

1. A directory of sets (4.7). A decided space can be made only where a deciding half of
   its directory set is in reach. The other way, one set of all who store, would let
   one silent half stop every new space in the domain.
2. Ending a space is recorded in its directory entry, not in the list as draft 3 had
   it, so spaces can end at a data path's pace.
3. A re-form waits for every survivor of the old formation, or its retirement (4.7).
   Going on without a silent survivor would drop a decision the cluster still holds. A
   set of two whose first member is down therefore decides nothing for `dead_after`
   plus the notice time plus G.
4. The fence rests on clocks' rates and on pauses (4.6). If the assumption breaks, old
   members can decide after they should have stopped, and two callers can each be told
   they hold one lock.
5. A restore nobody announced has a stated gap (4.8): invisible for a lone decider; for
   others, two records for one version until the partition ends, then `chains_differ`;
   and missed, until a member that saw the forgotten start directly is met, where the
   only witness in reach learnt that start by passing-on before the restored member
   knew it as a member.
6. A pair cannot take over by itself: when the first is gone the operator founds again
   on the second (4.5, 4.9).
7. No merging costs seven hosts an export and import for moving data between clusters;
   each is that host's own tool.
8. Founding again run by two operators on two halves makes two sibling foundings. Each
   refuses the other by name; the operator picks one and moves nodes across by the
   "leave and join" act. Nothing is automatic.
9. A node keeps its id with its state directory (3.2); a wipe makes a stranger.
10. Administrators and sign-in are each host's own data, not the list's (section 5).
    AthenaSIP, Macha and Manannan asked; this is the reading of R16.
11. Round ten had the list record when each member last merged. The list records no
    such thing: whether a returning member is late is judged by Dagda inside each
    space, from what was dropped and what the member has merged, with no time (section
    10; Dagda's design). Ruled so in round twenty-eight ("Dagda judges per space").
12. The clock port answers "not known" where `true_time()` refused (4.10). A host that
    relied on the refusal asks through a decided operation.
13. REGISTER's Call-ID and CSeq are read as round nineteen (the node's own guard); R23's
    answer named PUBLISH only.
14. An existing space's kind at a found-over is named by its host (4.9), an extension
    of R17.
15. Kvasir's reading of R26.3: a hold naming a whole system is one hold over all that
    system's spaces, now and later.
16. A count above nought carries its founding (Dagda R26-1), a refinement of "bound
    once" for the one place two foundings' data could be confused.

17. The test for "has decided nothing" (R27, 4.9): the list version and a tie-break
    mark, set at the first vote kept while the node's lease, or the set's decision,
    rests on exactly half, and cleared only when the lease rests on more and what was
    decided meanwhile is held by more than half of each set. Ruled in round
    twenty-eight ("No exception"): any vote kept while the list lease rests on exactly
    half sets the mark, in a set of any size, a set of one member included; such a node
    is refused by name and the operator moves it. A flag on a set whose only member is
    the node goes only when the set has since been moved to more members and more than
    half of them durably hold what was decided in it: the node's own holding proves
    nothing to anyone else, and a move of the list carries nothing of it (safety N14). What it decided still reaches the new founding by the
    hand-over, which always runs. "Since the version the new founding was made
    out of" is read as "in the spell of working alone that the node is still in": the
    node cannot know when the founding was made.
18. A node whose lease would rest on the tie-break asks its configured peers and the
    members of its own list once, counting any member that connects in, before taking
    it at a start (4.9), so that a returning first of a pair meets the
    new founding before it decides anything.

19. An unfounded node serves alone: it exchanges nothing with its peers until it is
    founded over or joins (4.4; Dagda's recommendation). A write made there is at one
    copy until then, and a node of the old build beside it sees it as down.
20. The time objects are kept after a founding-again (R27): one setting for the
    founding, 30 days (ruled in round twenty-eight), nought allowed, ending early when every old
    member is back or declared gone.

21. What a hold does (4.5), ruled in round twenty-eight ("Move if nothing is lost")
    where it departs from the letter of R14 and R26.3 ("keeps the silent
    member's seat in those sets"): the member is retired from the list; in the named
    spaces a set is never re-formed without the member's own answer, but a set whose
    other members are a deciding half moves off it by their consent, since nothing is
    then lost and rule 6 lets no dead seat stay for ever. Kvasir, who asked for holds,
    checked and accepts this.
22. A waiting node with old stores also answers local reads of decided values it
    already holds, marked `behind` (Aonbharr, Kvasir: tenant records, keys, table
    definitions). Strict reads and decided changes are refused. R27 named merged reads
    and writes only.
23. On the path of R27's pair return the whole hand-over of 4.9 runs, mark clear or
    not: the first of a pair can have decided a value in a set, in the last F before
    it stopped, that the second never received. The design hands that value to the
    host marked decided, and joins. Every host accepts the path on that condition
    (Louhi first wished the operator to choose there, and withdrew it).

24. "Must involve a majority" in rules 2 and 5 is read as an operation whose own
    meaning is one winner or one agreed order, and the fence's refusal after F (4.6)
    as a case of it. A set under a hold whose others are not a deciding half stops
    deciding with no bound until the member returns or the hold ends.
25. Numbers given to outside holders rise across a founding; two foundings made from
    one are not ordered against each other (Dagda R26-5), beyond the ruled "a run-once
    promise holds within one line".
26. Readings and proposals of the record this design builds on, none ruled: a state is
    told to every hosted system as an event; a node's own seed or break-glass setting
    for administrators and the sign-in method stays local on a waiting node and never
    crosses the join, while on a named node with old stores administrators and
    accounts are merged data like any other and are never dropped; a stranger is left
    running and the operator told; the cases named under conditional writes in 3.4
    beyond the DNS prerequisite are the hosts' own list; a number's printed form.
27. The rulings on names that round twelve, thirteen and twenty made for a merge
    (refusal at the old name, the marked user, a web host name claimed twice, an
    outside-fixed name made twice, with a SIP realm added) are read as applying
    between cut-off members of one cluster, which is the only place two claims can
    now arise. Round twenty-four reversed them for merging and did not say this.
28. A node named in record 1 as going on, but absent at the act, returns as a member
    and its merged data merges ordinarily; equal data is never handed over. This
    reads R26.1's "joins by itself as a former member" as not covering nodes the act
    named. It is what meets Manannan's condition.
29. The lease rule of 4.6, a wait of (F + term) x fast rate / slow rate at each member
    of a formation opened without consent, with no cap on a term, replaces the join
    agreed with Dagda ("the fence's time plus the longest term is shorter than `dead_after`") on
    which Anghammarad, Fintan and AthenaSIP gave their figures. The wait belongs to the
    set and is carried in its state, so a re-forming does not end it early; no lease
    is granted or renewed during it, so after an opening without consent a lease held
    by a live holder may lapse once, for that time (AthenaSIP asked; renewing it would
    need to know what the lost seats decided last).
30. The notice time (4.5) delays the automatic retire the rulings give without a
    delay, so that a host can place its hold first.
31. `arrived` (section 5) means a formation with this seat has opened here and the
    seat holds the set's state; the agreed meaning was "merged from more than half of
    the set, by real count". Dagda's half and hosts' "try again" answers rest on the
    old words; the new ones are stronger for decided sets and the same for merged.
32. A formation's number is derived from the founding generation and the list
    version the set is placed at; the fence's ruling and draft 2 had a count per
    set kept in the list. The held mark (4.8) decides the record's open point 7.
33. Given up, as R26.4 itself says: one head file copied by hand between two clusters
    under one key would open.
34. A change of a space's settings is a list record (4.1, 4.7), against item 2's
    "nothing of spaces in the list" for this one thing. The safety review found that
    a settings version kept only in the directory let a member that had not seen it
    open a formation beside one it had never heard of, and proposed a strict read of
    the directory entry at every opening. That read would make every move and re-form
    of every set need a deciding half of its directory set in reach. This design puts
    the change in the list instead: one list step for a rare act, a line in the chain
    for each such change, and opening a formation needs nothing but the chain and the
    set's own members. An attempt to do without either (carrying the settings version
    in the close answers) was examined and does not hold where the earlier formation
    was finished without consent.
35. A former member joins by itself after holding no lease for `dead_after` plus the
    notice time, having asked every member of its own list (4.9). That is a time, not
    a proof: a node cut from a working majority for longer than that, which then meets
    a founding made over its own, leaves the working cluster for it. An operator who
    founds again beside a working majority has been refused or warned first (4.9 step
    1).
36. Record 1 of a founding again carries a random label and is carried, as a file, to
    a second run of the same act (4.9). A second run without it is another act and
    makes a sibling founding; the first design derived the id from the names alone,
    which gave two histories one id after a second restore.
37. A register that carries an unfinished change over several sets takes no other
    decided change until the verdict is known, `change_pending` (4.7); plain writes
    and local reads of a merged space go on. It waits on the first
    set of the change, and a strict read that cannot settle the change answers the
    same. This, the directory's stop of item 39 (`directory_recovering`) and a brought
    domain not yet decided (item 44, `domain_not_decided`) refuse a
    decided operation for a reason other than `no_majority`; like the fence (item 24)
    they are a reading of rule 2 (safety G46). The first two were ruled in round
    twenty-nine ("Accept both"); the third follows item 44 (round thirty: the host may
    decide a brought domain) and is named in this draft, with the domain made cut off
    by a maker no longer a member beside it.
38. "Nothing is lost" at a founding again means nothing the nodes that answered knew
    of. A named node that comes late hands over what only it had decided, as a former
    member does; it is not merged in as decided (4.9).
39. A directory set re-formed with a reported loss serves no name of its domain until
    the members in reach have told it again the entries their sets carry (4.7). A
    member out of reach may still hold a birth, so a name born meanwhile carries the
    set's loss mark in its count and can never be the lost birth's identity; the two
    are then two claims on one name (safety B13). The stop is ruled with item 37.
40. Domains are made and ended while the cluster runs, by an entry in the owning
    system's catalogue and not by a list record, and on a cut-off node locally (4.1;
    Ath's condition, Dagda's choice). The other way, domains few and fixed with
    settings by volume inside one, puts a second boundary of key, scope and collection
    inside the first. Many domains a node is not what Dagda's store does today; it is
    Dagda's to build.
41. Object classes (4.1; Dagda's, and it changes Dagda's contract). One domain has a
    small fixed set of object classes named at its birth, each with its count and
    spread, and a write and a reference name the class. The other way, a domain for
    each kind of object, has values in one domain naming objects in another, which
    collection does not follow. Ruled in round twenty-nine ("Classes in one domain");
    Dagda tells the hosts when its contract changes (Ilmarinen).
42. A decided removal's record is kept until every member of the formation has been
    seen to hold it, at the ballot it was decided at or above, or to stand past it at
    that key, or the set opens a new formation (no floor counts at the drop), and counts never repeat at a key, by one count floor a set (4.7;
    Mimir's case).
    The other way, a record dropped after a time, lets a member that was away longer
    bring the removed value back.
43. Ending a domain hands a cut-off member's unseen writes to the host before
    anything is dropped, and keeps them until the host answers (4.1; Ath). The other
    way, the end drops everything at once and loses those writes unnamed, against R13
    and R18.
44. A domain a returning node brings may be decided by its host's explicit act even
    where it had been ended and its end has since gone from the catalogue (4.1; Ath,
    Dagda). The catalogue keeps nothing by which to tell an ended domain from one it
    never knew. It sits beside "a delete the cluster saw always wins" (3.10): only
    what the bringer holds returns, nothing else returns unasked, and the host is told
    the domain may have been ended. The other ways: keep every end for ever; or
    refuse to decide any brought domain, so that a volume made on a node cut off past
    the silent time is copied into a new one and every reference to it breaks. Ruled
    in round thirty ("Host may decide it").

Open in the record and not ruled, carried as this design has them: what "strict" means
for a read (here: answered by a deciding half of the set under the lease); that merged
data needs no founding (ruled in part by R27: stores a node holds are served, a new
node waits); that one place decides whether a node may vote (here: the lease of 4.6).

Nothing here is open with the maintainer. The random identities of a system's fixed
domains are drawn once by the record's proposer, and a fixed domain declared where
that record has not reached is refused by name (4.1; safety P8; ruled 2026-12-26).
The rest is ruled: the four points the hosts
and Dagda raised
on round twenty-six were ruled in round twenty-seven (3.1, 3.6), items 11, 17, 20 and 21 of this
section in round twenty-eight, items 37, 39 and 41 in round twenty-nine, and item 44 in
round thirty.

## 12. Not designed here

- The numbers: `dead_after`, F, G, the notice time, the heartbeat. Defaults are proposed
  in 4.6 and want measurement.
- The wire of every message named here.
- How a host's merge of its own data works, its export and import, and its found step
  in its installer; those are each host's (R7, R26).
- Dagda's half: merged operations, the delete design, repair, the hand-over's storage.

# The clock at join (0.16.0)

The design as built, from the maintainer's rulings of 2027-01-01 (DECISIONS.md). It was sent to Dagda, Ilmarinen, Macha,
Lugh and the coordinating session before the build.


The rule: a joining or restarting node measures its clock against a majority of the agreed roster before it takes part, and refuses if it is past the cluster's one agreed drift (2 s by default). A lone founder founds. A running node whose clock drifts keeps today's behaviour (design 3.11: not ready, no stamps, still a member).

1. The drift is agreed, in the roster. placement::Roster gains clock_drift (std::chrono::milliseconds, 2 s by default), so the roster's encoding goes to format 2; format 1 still reads, as 2 s. placement::founded(members, drift) takes it. placement::with_clock_drift(roster, drift) is new. RosterKeeper::set_clock_drift(drift, deadline, executor, done) is new, and its done gets a RosterOutcome.
2. The setting. cluster.clock_offset_ms (NodeConfig::clock_offset_bound) keeps its key and its 2 s default, but it is now only the value a founding writes into the roster. Every node judges against the roster's drift once it has read the roster, the running judge included.
3. The verdict. membership::ClockVerdict is new: kind (alone, pending, within, off, no_majority), drift, the members judged, each member's offset (none if not yet measured), and why. The judged set is the agreed roster's members, or the candidates where no roster is founded yet. The rules:
   - within, once this node and a majority of the set agree;
   - off, once a majority measured is past the drift;
   - no_majority, once no majority could agree even if every member not yet measured did;
   - pending otherwise: a whole cluster restarting waits and probes, and never refuses for lack of answers.
4. What a node does before its verdict. It declares a startup plane, dannan.clock, so it reads not ready, and its hybrid clock starts out of bounds, so it issues no stamps. It still answers agreement as a member does. The roster driver's join step waits for the verdict. On off or no_majority, readiness().fail(why) carries the evidence and the node is not taken into the roster.
   The consequence for hosts and their tests: a node with peers is not ready until a majority has answered a clock probe (one heartbeat round or so). A test that starts several nodes and waits for readiness still works, but it needs the probes to go round on its stepped clock. A lone node is ready at once, as before.
5. The node program. run_node_program exits non-zero when readiness fails. ProgramSpec gains startup_failed_exit, 1 by default. A host that runs Node directly should watch readiness().failed(), or wait_complete()'s false, and exit.
6. Admin. GET /api/v1/dannan/clock gains drift_ms (the roster's) and verdict {kind, members, offsets: [{node, offset_ms or null}], why}. PUT /api/v1/dannan/clock with {"drift_ms": n} is new, needs scope <service>:write, and answers the roster outcome.

Red tests come first. I'll tell you when it lands.

Where it is built, from the reading of develop at 00f5cd38:
- placement/roster.cpp encode and decode (format 1 to 2), founded(), and with_clock_drift().
- placement/roster_keeper: set_clock_drift.
- membership/clock_offsets: the verdict, beside out_of_bounds. It is pure, with the offsets and the set passed in.
- node.cpp:
  - probe_clocks and judge_clock (about line 2636): the running judge reads the roster's drift.
  - The constructor: declares the dannan.clock plane, and the hybrid clock starts out of bounds.
  - The roster driver's join call waits for the verdict.
- admin/dannan_routes.cpp: GET and PUT /api/v1/dannan/clock. DannanRoutes takes the drift as a function and the setter as a port.
- supervise/node_program.cpp: Running watches readiness and exits with startup_failed_exit.
- docs/guide/clocks.md, CHANGELOG.md and docs/upgrading.md.

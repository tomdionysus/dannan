//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

// Node's stop order as a table: one row for each data member of Node, in declaration order, with the step of
// `Node::stop()` that closes and waits for it (TODO/node-stop-order.md). A member Node is handed is never stopped by it;
// one that runs nothing of its own has nothing to stop and says why. `owed` names the row of the stop order still to
// mend, empty once the step does all it must. node_stop_order_test fails for a member of node.h with no row here, and
// for a row whose member has gone. Not installed: only node.cpp and its test read it.

#include <string_view>

namespace dannan::stop_order {

// Not stopped by Node: a port or context it is handed.
inline constexpr int handed = -1;
// Owned, but nothing of its own runs: a value, a lock, or a part only stopped parts call.
inline constexpr int none = 0;

struct Row {
  std::string_view member;
  int step;
  std::string_view owed;
  std::string_view why;
};

inline constexpr Row rows[] = {
    {"_revocation_watch_mutex", none, "", "a lock"},
    {"_revocation_watchers", none, "", "values, under their lock"},
    {"_next_revocation_watch", none, "", "a value"},
    {"_peer_wait_until", none, "", "a value"},
    {"_io", handed, "", "the io context, run by the hosted system's threads"},
    {"_suite", handed, "", "a port"},
    {"_files", handed, "", "a port"},
    {"_steady", handed, "", "a port"},
    {"_boot_time", handed, "", "a port"},
    {"_wall", handed, "", "a port"},
    {"_environment", handed, "", "a port"},
    {"_log", handed, "", "the ports' sink"},
    {"_config", none, "", "a value"},
    {"_lock", none, "", "the state path's lock, let go when it is destroyed"},
    {"_identity", none, "", "a value"},
    {"_custody", none, "", "the key custody: called by the parts, runs nothing of its own"},
    {"_counters", 10, "", "flush_counters()"},
    {"_hlc_ceiling", none, "", "written by the roster loop, joined at step 9"},
    {"_hlc", none, "", "a clock over the ports"},
    {"_credentials", none, "", "a value"},
    {"_scope_mutex", none, "", "a lock"},
    {"_scope", none, "", "a value, under its lock"},
    {"_revocations", none, "", "a store called by the parts, runs nothing of its own"},
    {"_certificates_mutex", none, "", "a lock"},
    {"_peer_certificates", none, "", "values, under their lock"},
    {"_inbound", none, "", "called by the connectivity loop, joined at step 9"},
    {"_members", 10, "step 10's do-not-wait row", "defer_observed_writes({}) and flush(); called by the parts before"},
    {"_clock_offsets", none, "", "values, written by the loops"},
    {"_agreed", none, "", "values, written by the roster keeper"},
    {"_telemetry", none, "", "values"},
    {"_events", none, "", "values"},
    {"_surface", none, "", "values, read by the hosted system"},
    {"_readiness", 10, "", "control_plane(false)"},
    {"_advertised_health", none, "", "a value"},
    {"_advertised_leaving", none, "", "a value"},
    {"_stamps_ahead", none, "", "a value"},
    {"_worse_since", none, "", "a value"},
    {"_activity", none, "", "values"},
    {"_observations", none, "", "values"},
    {"_threads", none, "", "the supervision of the loops and the workers, which end at steps 7 and 9"},
    {"_memory", none, "", "values"},
    {"_gates", none, "", "values"},
    {"_shares", none, "", "synchronous on its caller's thread; its destructor waits for a change in hand (checked)"},
    {"_workers", 7, "", "stop(): queued work told it stopped, running work waited for"},
    {"_wait_guard", none, "", "values"},
    {"_buffers", none, "", "detached by ~Node after stop()"},
    {"_traffic", none, "", "counters, shared with the transport"},
    {"_table", none, "", "a value"},
    {"_frozen", none, "", "a value"},
    {"_handlers_mutex", none, "", "a lock"},
    {"_handlers", none, "", "values, under their lock"},
    {"_started", none, "", "a flag"},
    {"_roster_mutex", none, "", "a lock"},
    {"_roster_wake", none, "", "the roster loop's wake"},
    {"_roster_wanted", none, "", "a flag"},
    {"_said_stopping", none, "", "a flag"},
    {"_stop_called", none, "", "a flag: a second stop() does nothing"},
    {"_stopping", 2, "", "set: no door opens from here"},
    {"_calls_cancelled", none, "", "a flag"},
    {"_bound_port", none, "", "a value"},
    {"_peers_known", none, "", "a value"},
    {"_peers_active", none, "", "a value"},
    {"_server", 6, "", "through _net: stop_serving()"},
    {"_client", 6, "",
     "through _net: cancel_outbound_calls(); place_call's completions reach the node only from membership and the clock probes, run before the loops' join, or "
     "on a schedule drained by the owner (NodeConfig::schedule)"},
    {"_net", 6, "", "stop_serving(), then stop_calling()"},
    {"_paths", 7, "", "stop(): its workers joined"},
    {"_fanout", 3, "", "stop(), after the roster keeper: its replay steps closed, one in flight waited for; from inside its step, said as a fault"},
    {"_agreement", 4, "", "stop(): closed, a port call under way waited for, no network call"},
    {"_founding", 3, "",
     "stop(): its steps (the act's, a fetch's, a retry's, a timer's) closed, one in flight waited for, the act cut short answered; serve() is bounded "
     "by the transport's stop"},
    {"_chain_log", none, "", "called only by the keep-list drivers, stopped at step 3"},
    {"_chain_member", none, "", "called only by the keep-list drivers, stopped at step 3"},
    {"_chain_driver", 3, "the in-step rule", "stop()"},
    {"_found_act", 3, "",
     "stop(), after the keep-list five: its steps closed, one in flight waited for, an act cut short answered; from inside its step, said as a fault"},
    {"_join_desk", none, "", "served through the routes until step 6; its stamp runs only in the ChainDriver's change step, closed by the driver's stop"},
    {"_joiner", 3, "the in-step rule", "stop()"},
    {"_join_act", 3, "",
     "stop(), after the found act: its steps and its look again closed, one in flight waited for, an act cut short answered; from inside its step, said as a "
     "fault"},
    {"_silence", 3, "the in-step rule", "stop()"},
    {"_leaving", 3, "the in-step rule; _stopped checked first", "stop()"},
    {"_declaring", 3, "the in-step rule; _stopped checked first", "stop()"},
    {"_operator_desk", 2, "row 7", "its posted acts, through a gate it closes"},
    {"_operator_acts", 2, "", "called: no act starts from here"},
    {"_operator_listener", 2, "", "stop(): waits for the acceptor's close, on a real bound"},
    {"_operator_server", 2, "step 2's do-not-wait row", "stop(), which does not wait for a handler running"},
    {"_roster_store", 4, "", "its first-keep hook runs inside the store call, which the agreement's stop waits for; none begins after it"},
    {"_roster_proposal", none, "", "a value"},
    {"_roster_store_mutex", none, "", "a lock"},
    {"_roster_store_why", none, "", "a value, under its lock"},
    {"_recovered_alone", none, "", "a value, under its lock"},
    {"_roster_registers", none, "", "called only by the roster keeper, stopped at step 3"},
    {"_roster_keeper", 3, "", "stop(), after the roster driver and the served gate"},
    {"_gate", 3, "", "stop(): closed, a step in flight waited for; from inside its step, said as a fault"},
    {"_roster_driver", 3, "", "stop(): closed, a step in flight waited for; from inside its step, said as a fault"},
    {"_watch_mutex", none, "", "a lock"},
    {"_watchers", none, "", "values, under their lock"},
    {"_told", none, "", "values, under their lock"},
    {"_told_arrivals", none, "", "values, under their lock"},
    {"_next_watcher", none, "", "a value"},
    {"_partition_watchers", none, "", "values, under their lock"},
    {"_told_partition", none, "", "a value, under its lock"},
    {"_advert_watchers", none, "", "values, under their lock"},
    {"_connectivity", 10, "", "reset, last but one: the mapping this node made"},
    {"_refresh_mutex", none, "", "a lock"},
    {"_refreshes", 10, "", "answered empty"},
    {"_refreshes_open", 10, "", "set false: nothing more is queued"},
    {"_observation_recorder", 10, "", "reset, last"},
    {"_io_cpu", none, "", "shared with posted work, and reaches only itself"},
    {"_dial_back", none, "", "answers through the routes, served until step 6"},
    {"_wait_mutex", none, "", "a lock"},
    {"_wake", none, "", "the loops' wake, notified at step 5"},
    {"_telemetry_demand", none, "", "a value"},
    {"_loops_mutex", none, "", "a lock"},
    {"_loops", 9, "", "asked to stop at step 5, joined"},
    {"_membership_io", none, "", "run only inside the membership loop's steps, joined at step 9"},
    {"_connectivity_io", none, "", "run only inside the connectivity loop's steps, joined at step 9"},
    {"_scheduled", 8, "", "false and end_waits() at step 5; its gate closed, a step under way waited for"},
    {"_nodes", none, "", "a noun of the Context, called by the hosted system, which stops before the node"},
    {"_routes_noun", none, "", "a noun of the Context, called by the hosted system, which stops before the node"},
    {"_channels", none, "", "a noun of the Context, called by the hosted system, which stops before the node"},
    {"_identity_noun", none, "", "a noun of the Context, called by the hosted system, which stops before the node"},
    {"_budget", none, "", "a noun of the Context, called by the hosted system, which stops before the node"},
    {"_faults", none, "", "a noun of the Context, called by the hosted system, which stops before the node"},
    {"_time", none, "", "a noun of the Context, called by the hosted system, which stops before the node"},
    {"_telemetry_noun", none, "", "a noun of the Context, called by the hosted system, which stops before the node"},
};

}  // namespace dannan::stop_order

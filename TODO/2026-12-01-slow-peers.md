# Slow peers (item 8), 0.13.0: the signature, for Lir to read before it is coded

Drafted 2026-12-01 from the plan's item 8 (Lir's SUBACK hold, its L2; Dagda's joiner survey). Today
an advertise, a subscribe or a bulk publish with a deadline waits for every active peer up to that
one deadline, so one slow or far peer holds every caller to the whole deadline. The change: a bound
per peer beside the deadline, and slow peers named apart from failed ones.

```cpp
namespace dannan::net {
/// How long each peer is waited for, beside the call's deadline (0.13.0, Lir's L2).
struct PeerBound {
  /// The least a peer is waited for.
  std::chrono::milliseconds per_peer{0};
  /// A peer with a measured round trip is waited for at least this many of them, so a far peer is
  /// not called slow for its distance; an unmeasured one gets per_peer alone.
  uint32_t latency_multiple = 4;
};
}

// Nodes, Channels: each call with a deadline gains an overload taking a PeerBound:
void Nodes::advertise(key, value, deadline, net::PeerBound bound, executor, done);
uint64_t Channels::subscribe(channel, prefix, executor, handler, deadline, net::PeerBound bound, done_executor, done);
void Channels::publish_bulk(channel, topic, payload, deadline, net::PeerBound bound, executor, done);

// The evidence gains the slow peers, apart from the missed (failed) ones:
struct membership::Pushed { held; missed; std::vector<identity::NodeId> slow; };
struct net::Published     { to; missed;   std::vector<identity::NodeId> slow; };
```

- A peer's bound is max(per_peer, latency_multiple x its measured CONTROL round trip), never past
  the call's deadline. `done` is told once every peer has answered or passed its own bound, or at
  the deadline, whichever is first.
- A slow peer is only not waited for: its push still goes out, and when it lands the peer holds
  the record or the interest as any other does, so publishes reach its subscribers from then on.
  It is in `slow`, not `missed`: `missed` stays "did not take it, and why" (refused, unreachable).
- Without a PeerBound the calls are as today: every peer waited for up to the deadline, `slow`
  empty.

Questions for Lir:
1. Is `slow` apart from `missed` the evidence your SUBACK needs (granted QoS for the held, the
   SUBACK sent at the bound)?
2. Is a multiple of the measured round trip (4 by default) the right floor for a far peer, or do you
   want it absolute only?

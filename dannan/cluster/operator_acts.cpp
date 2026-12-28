//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/operator_acts.h"

#include "dannan/net/codec.h"

namespace dannan::cluster {

namespace {

constexpr uint8_t wire_version = 1;

net::Writer begun() {
  net::Writer out;
  out.u8(wire_version);
  return out;
}

net::Reader begun(std::span<const uint8_t> bytes) {
  net::Reader in(bytes);
  if (in.u8() != wire_version) throw net::DecodeError("an operator's act in a version this build does not know");
  return in;
}

template <typename T>
T one_of(net::Reader& in, T last, const char* what) {
  const uint8_t value = in.u8();
  if (value > static_cast<uint8_t>(last)) throw net::DecodeError(std::string(what) + " this build does not know");
  return static_cast<T>(value);
}

bool flag(net::Reader& in) {
  const uint8_t value = in.u8();
  if (value > 1) throw net::DecodeError("a yes or no that is neither");
  return value == 1;
}

NodeId node(net::Reader& in) {
  NodeId id;
  id.bytes = in.fixed<16>();
  return id;
}

template <typename T, typename Put>
void put_all(net::Writer& out, const std::vector<T>& all, Put put) {
  out.u32(static_cast<uint32_t>(all.size()));
  for (const T& each : all) put(each);
}

// Nothing is set aside for the count claimed: each is read before the next is made room for.
template <typename Take>
auto take_all(net::Reader& in, Take take) {
  std::vector<decltype(take())> all;
  for (uint32_t left = in.u32(); left > 0; --left) all.push_back(take());
  return all;
}

template <typename T, typename Put>
void put_maybe(net::Writer& out, const std::optional<T>& value, Put put) {
  out.u8(value ? 1 : 0);
  if (value) put(*value);
}

template <typename Take>
auto take_maybe(net::Reader& in, Take take) {
  std::optional<decltype(take())> value;
  if (flag(in)) value = take();
  return value;
}

void put(net::Writer& out, const std::vector<NodeId>& nodes) {
  put_all(out, nodes, [&](const NodeId& each) { out.fixed(each.bytes); });
}
std::vector<NodeId> nodes(net::Reader& in) {
  return take_all(in, [&] { return node(in); });
}

void put(net::Writer& out, const std::vector<std::string>& lines) {
  put_all(out, lines, [&](const std::string& each) { out.string(each); });
}
std::vector<std::string> lines(net::Reader& in) {
  return take_all(in, [&] { return in.string(); });
}

void put(net::Writer& out, const Refusal& refusal) {
  out.u8(static_cast<uint8_t>(refusal.reason));
  out.string(refusal.names);
  out.i64(refusal.time_left.count());
}
Refusal refusal(net::Reader& in) {
  Refusal out;
  out.reason = one_of(in, last_reason, "a reason");
  out.names = in.string();
  out.time_left = std::chrono::milliseconds(in.i64());
  return out;
}

void put(net::Writer& out, const Ancestor& ancestor) {
  out.string(ancestor.id);
  out.u64(ancestor.generation);
  out.u64(ancestor.made_out_of);
}
Ancestor ancestor(net::Reader& in) {
  Ancestor out;
  out.id = in.string();
  out.generation = in.u64();
  out.made_out_of = in.u64();
  return out;
}

void put(net::Writer& out, const Founding& founding) {
  out.string(founding.id);
  out.u64(founding.generation);
  put_maybe(out, founding.made_over, [&](const Ancestor& each) { put(out, each); });
  put_all(out, founding.ancestors, [&](const Ancestor& each) { put(out, each); });
  put_all(out, founding.former_missing, [&](const FormerMember& each) {
    out.fixed(each.node.bytes);
    out.string(each.of);
  });
}
Founding founding(net::Reader& in) {
  Founding out;
  out.id = in.string();
  out.generation = in.u64();
  out.made_over = take_maybe(in, [&] { return ancestor(in); });
  out.ancestors = take_all(in, [&] { return ancestor(in); });
  out.former_missing = take_all(in, [&] {
    FormerMember each;
    each.node = node(in);
    each.of = in.string();
    return each;
  });
  return out;
}

}  // namespace

Bytes encode_terms(const FoundAgain& terms) {
  net::Writer out = begun();
  put(out, terms.going_on);
  put_all(out, terms.spaces, [&](const SpaceRule& rule) {
    out.string(rule.domain);
    put_maybe(out, rule.space, [&](const std::string& space) { out.string(space); });
    out.string(rule.kind);
  });
  put_maybe(out, terms.keep_objects_for, [&](std::chrono::seconds time) { out.i64(time.count()); });
  put_maybe(out, terms.record, [&](const Bytes& record) { out.bytes(record); });
  return out.take();
}

FoundAgain decode_found_again(std::span<const uint8_t> bytes) {
  net::Reader in = begun(bytes);
  FoundAgain terms;
  terms.going_on = nodes(in);
  terms.spaces = take_all(in, [&] {
    SpaceRule rule;
    rule.domain = in.string();
    rule.space = take_maybe(in, [&] { return in.string(); });
    rule.kind = in.string();
    return rule;
  });
  terms.keep_objects_for = take_maybe(in, [&] { return std::chrono::seconds(in.i64()); });
  terms.record = take_maybe(in, [&] { return in.bytes(); });
  in.finish();
  return terms;
}

Bytes encode_terms(const JoinTerms& terms) {
  net::Writer out = begun();
  out.string(terms.address);
  out.u8(terms.leave_first ? 1 : 0);
  return out.take();
}

JoinTerms decode_join_terms(std::span<const uint8_t> bytes) {
  net::Reader in = begun(bytes);
  JoinTerms terms;
  terms.address = in.string();
  terms.leave_first = flag(in);
  in.finish();
  return terms;
}

Bytes encode_terms(const GoneTerms& terms) {
  net::Writer out = begun();
  out.fixed(terms.member.bytes);
  return out.take();
}

GoneTerms decode_gone_terms(std::span<const uint8_t> bytes) {
  net::Reader in = begun(bytes);
  GoneTerms terms;
  terms.member = node(in);
  in.finish();
  return terms;
}

Bytes encode_terms(const StoreTerms& terms) {
  net::Writer out = begun();
  out.string(terms.system);
  out.string(terms.directory);
  return out.take();
}

StoreTerms decode_store_terms(std::span<const uint8_t> bytes) {
  net::Reader in = begun(bytes);
  StoreTerms terms;
  terms.system = in.string();
  terms.directory = in.string();
  in.finish();
  return terms;
}

Bytes encode_terms(const HoldTerms& terms) {
  net::Writer out = begun();
  out.u64(terms.hold_version);
  put_maybe(out, terms.member, [&](const NodeId& member) { out.fixed(member.bytes); });
  return out.take();
}

HoldTerms decode_hold_terms(std::span<const uint8_t> bytes) {
  net::Reader in = begun(bytes);
  HoldTerms terms;
  terms.hold_version = in.u64();
  terms.member = take_maybe(in, [&] { return node(in); });
  in.finish();
  return terms;
}

Bytes encode_terms(const KeepTerms& terms) {
  net::Writer out = begun();
  out.i64(terms.time.count());
  return out.take();
}

KeepTerms decode_keep_terms(std::span<const uint8_t> bytes) {
  net::Reader in = begun(bytes);
  KeepTerms terms;
  terms.time = std::chrono::seconds(in.i64());
  in.finish();
  return terms;
}

Bytes encode_found(const Found& found) {
  net::Writer out = begun();
  out.u8(static_cast<uint8_t>(found.result));
  put(out, found.refusal);
  put(out, found.founding);
  out.u8(static_cast<uint8_t>(found.cause));
  out.bytes(found.record);
  put(out, found.adopted);
  put(out, found.not_in_reach);
  put(out, found.warnings);
  return out.take();
}

Found decode_found(std::span<const uint8_t> bytes) {
  net::Reader in = begun(bytes);
  Found found;
  found.result = one_of(in, FoundResult::not_known, "an end of a founding");
  found.refusal = refusal(in);
  found.founding = founding(in);
  found.cause = one_of(in, MemberCause::back_from_away, "a way of becoming a member");
  found.record = in.bytes();
  found.adopted = nodes(in);
  found.not_in_reach = nodes(in);
  found.warnings = lines(in);
  in.finish();
  return found;
}

Bytes encode_acted(const Acted& acted) {
  net::Writer out = begun();
  out.u8(static_cast<uint8_t>(acted.result));
  put(out, acted.refusal);
  out.u64(acted.version);
  put(out, acted.warnings);
  return out.take();
}

Acted decode_acted(std::span<const uint8_t> bytes) {
  net::Reader in = begun(bytes);
  Acted acted;
  acted.result = one_of(in, Result::not_known, "an end of an act");
  acted.refusal = refusal(in);
  acted.version = in.u64();
  acted.warnings = lines(in);
  in.finish();
  return acted;
}

}  // namespace dannan::cluster

//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/change.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

#include "dannan/net/codec.h"

namespace dannan::cluster {

namespace {

using net::DecodeError;
using net::Reader;
using net::Writer;

// The variant's order is RecordKind's: a kind is its place, from 1.
static_assert(std::variant_size_v<ListChange> == static_cast<size_t>(RecordKind::setting));

bool flag(Reader& in) {
  const uint8_t value = in.u8();
  if (value > 1) throw DecodeError("a flag that is neither nought nor one");
  return value == 1;
}

template <class E>
E one_of(Reader& in, E first, E last) {
  const uint8_t value = in.u8();
  if (value < static_cast<uint8_t>(first) || value > static_cast<uint8_t>(last)) throw DecodeError("a value of no known meaning");
  return static_cast<E>(value);
}

template <class T, class Put>
void put_all(Writer& out, const std::vector<T>& values, Put put) {
  out.u32(static_cast<uint32_t>(values.size()));
  for (const T& value : values) put(out, value);
}

// Grows only as values are read, never by the count a record claims.
template <class Take>
auto take_all(Reader& in, Take take) {
  std::vector<decltype(take(in))> values;
  for (uint32_t left = in.u32(); left > 0; --left) values.push_back(take(in));
  return values;
}

template <class T, class Put>
void put_maybe(Writer& out, const std::optional<T>& value, Put put) {
  out.u8(value ? 1 : 0);
  if (value) put(out, *value);
}

template <class Take>
auto take_maybe(Reader& in, Take take) {
  std::optional<decltype(take(in))> value;
  if (flag(in)) value = take(in);
  return value;
}

void put_string(Writer& out, const std::string& value) { out.string(value); }
std::string take_string(Reader& in) { return in.string(); }

void put_node(Writer& out, const NodeId& node) { out.fixed(node.bytes); }
NodeId take_node(Reader& in) {
  NodeId node;
  node.bytes = in.fixed<16>();
  return node;
}

void put_fields(Writer& out, const SystemFields& fields) {
  out.string(fields.system);
  out.u8(fields.holds_heads ? 1 : 0);
  out.u8(fields.stores_objects ? 1 : 0);
  out.u64(fields.capacity);
  out.u32(fields.stored_format);
  put_all(out, fields.capabilities, put_string);
  out.u64(fields.incarnation);
}
SystemFields take_fields(Reader& in) {
  SystemFields fields;
  fields.system = in.string();
  fields.holds_heads = flag(in);
  fields.stores_objects = flag(in);
  fields.capacity = in.u64();
  fields.stored_format = in.u32();
  fields.capabilities = take_all(in, take_string);
  fields.incarnation = in.u64();
  return fields;
}

void put_ancestor(Writer& out, const Ancestor& ancestor) {
  out.string(ancestor.id);
  out.u64(ancestor.generation);
  out.u64(ancestor.made_out_of);
}
Ancestor take_ancestor(Reader& in) {
  Ancestor ancestor;
  ancestor.id = in.string();
  ancestor.generation = in.u64();
  ancestor.made_out_of = in.u64();
  return ancestor;
}

void put_settings(Writer& out, const Settings& settings) {
  out.i64(settings.dead_after.count());
  out.i64(settings.heartbeat.count());
  out.i64(settings.fence.count());
  out.i64(settings.guard.count());
  out.u32(static_cast<uint32_t>(settings.rate_fast_ppm));
  out.u32(static_cast<uint32_t>(settings.rate_slow_ppm));
  out.i64(settings.notice.count());
  out.u8(settings.automatic_retire ? 1 : 0);
  out.i64(settings.keep_objects_for.count());
  out.u32(settings.placement_function);
}
Settings take_settings(Reader& in) {
  Settings settings;
  settings.dead_after = std::chrono::milliseconds(in.i64());
  settings.heartbeat = std::chrono::milliseconds(in.i64());
  settings.fence = std::chrono::milliseconds(in.i64());
  settings.guard = std::chrono::milliseconds(in.i64());
  settings.rate_fast_ppm = static_cast<int32_t>(in.u32());
  settings.rate_slow_ppm = static_cast<int32_t>(in.u32());
  settings.notice = std::chrono::milliseconds(in.i64());
  settings.automatic_retire = flag(in);
  settings.keep_objects_for = std::chrono::seconds(in.i64());
  settings.placement_function = in.u32();
  return settings;
}

void put_entry(Writer& out, const SpaceSettings& entry) {
  out.string(entry.space.domain);
  out.string(entry.space.name);
  out.u64(entry.space_count);
  out.u64(entry.settings_count);
  out.u32(entry.replicas);
  out.string(entry.spread);
  put_all(out, entry.capabilities_needed, put_string);
}
SpaceSettings take_entry(Reader& in) {
  SpaceSettings entry;
  entry.space.domain = in.string();
  entry.space.name = in.string();
  entry.space_count = in.u64();
  entry.settings_count = in.u64();
  entry.replicas = in.u32();
  entry.spread = in.string();
  entry.capabilities_needed = take_all(in, take_string);
  return entry;
}

void put(Writer& out, const FoundedChange& change) {
  out.fixed(change.random);
  out.u64(change.generation);
  put_all(out, change.members, [](Writer& to, const FoundedChange::First& first) {
    put_node(to, first.node);
    to.u64(first.incarnation);
    put_all(to, first.systems, put_fields);
    put_node(to, first.mark);
  });
  put_maybe(out, change.made_over, put_ancestor);
  put_all(out, change.ancestors, put_ancestor);
  put_all(out, change.former, [](Writer& to, const FormerMember& former) {
    put_node(to, former.node);
    to.string(former.of);
  });
  put_settings(out, change.settings);
}
void put(Writer& out, const JoinedChange& change) {
  put_node(out, change.node);
  out.u64(change.incarnation);
  put_all(out, change.systems, put_fields);
  put_maybe(out, change.former_of, put_string);
  put_node(out, change.mark);
}
void put(Writer& out, const SystemChange& change) {
  put_node(out, change.node);
  put_fields(out, change.fields);
}
void put(Writer& out, const IncarnationChange& change) {
  put_node(out, change.node);
  out.string(change.system);
  out.u64(change.incarnation);
  out.string(change.cause);
  put_node(out, change.mark);
}
void put(Writer& out, const SilentChange& change) {
  put_node(out, change.node);
  out.u64(change.since.value);
}
void put(Writer& out, const ReturnedChange& change) { put_node(out, change.node); }
void put(Writer& out, const LeavingChange& change) { put_node(out, change.node); }
void put(Writer& out, const RetiredChange& change) {
  put_node(out, change.node);
  out.u8(static_cast<uint8_t>(change.cause));
}
void put(Writer& out, const HoldChange& change) {
  put_maybe(out, change.member, put_node);
  out.string(change.system);
  put_all(out, change.spaces, put_string);
  out.string(change.reason);
  out.u8(change.delay ? 1 : 0);
}
void put(Writer& out, const HoldEndedChange& change) {
  out.u64(change.hold);
  put_maybe(out, change.member, put_node);
}
void put(Writer& out, const GoneChange& change) { put_node(out, change.node); }
void put(Writer& out, const SpaceSettingsChange& change) {
  out.string(change.system);
  put_all(out, change.entries, put_entry);
}
void put(Writer& out, const SettingChange& change) {
  out.u8(static_cast<uint8_t>(change.name));
  out.i64(change.value);
}

FoundedChange take_founded(Reader& in) {
  FoundedChange change;
  change.random = in.fixed<32>();
  change.generation = in.u64();
  change.members = take_all(in, [](Reader& from) {
    FoundedChange::First first;
    first.node = take_node(from);
    first.incarnation = from.u64();
    first.systems = take_all(from, take_fields);
    first.mark = take_node(from);
    return first;
  });
  change.made_over = take_maybe(in, take_ancestor);
  change.ancestors = take_all(in, take_ancestor);
  change.former = take_all(in, [](Reader& from) {
    FormerMember former;
    former.node = take_node(from);
    former.of = from.string();
    return former;
  });
  change.settings = take_settings(in);
  return change;
}

JoinedChange take_joined(Reader& in) {
  JoinedChange change;
  change.node = take_node(in);
  change.incarnation = in.u64();
  change.systems = take_all(in, take_fields);
  change.former_of = take_maybe(in, take_string);
  change.mark = take_node(in);
  return change;
}

SystemChange take_system(Reader& in) {
  SystemChange change;
  change.node = take_node(in);
  change.fields = take_fields(in);
  return change;
}

IncarnationChange take_incarnation(Reader& in) {
  IncarnationChange change;
  change.node = take_node(in);
  change.system = in.string();
  change.incarnation = in.u64();
  change.cause = in.string();
  change.mark = take_node(in);
  return change;
}

SilentChange take_silent(Reader& in) {
  SilentChange change;
  change.node = take_node(in);
  change.since.value = in.u64();
  return change;
}

RetiredChange take_retired(Reader& in) {
  RetiredChange change;
  change.node = take_node(in);
  change.cause = one_of(in, RetiredFor::silent, RetiredFor::stood_down);
  return change;
}

HoldChange take_hold(Reader& in) {
  HoldChange change;
  change.member = take_maybe(in, take_node);
  change.system = in.string();
  change.spaces = take_all(in, take_string);
  change.reason = in.string();
  change.delay = flag(in);
  return change;
}

HoldEndedChange take_hold_ended(Reader& in) {
  HoldEndedChange change;
  change.hold = in.u64();
  change.member = take_maybe(in, take_node);
  return change;
}

SpaceSettingsChange take_space_settings(Reader& in) {
  SpaceSettingsChange change;
  change.system = in.string();
  change.entries = take_all(in, take_entry);
  return change;
}

SettingChange take_setting(Reader& in) {
  SettingChange change;
  change.name = one_of(in, SettingName::dead_after, SettingName::placement_function);
  change.value = in.i64();
  return change;
}

ListChange take_change(RecordKind kind, Reader& in) {
  switch (kind) {
    case RecordKind::founded:
      return take_founded(in);
    case RecordKind::joined:
      return take_joined(in);
    case RecordKind::system:
      return take_system(in);
    case RecordKind::incarnation:
      return take_incarnation(in);
    case RecordKind::silent:
      return take_silent(in);
    case RecordKind::returned:
      return ReturnedChange{take_node(in)};
    case RecordKind::leaving:
      return LeavingChange{take_node(in)};
    case RecordKind::retired:
      return take_retired(in);
    case RecordKind::hold:
      return take_hold(in);
    case RecordKind::hold_ended:
      return take_hold_ended(in);
    case RecordKind::gone:
      return GoneChange{take_node(in)};
    case RecordKind::space_settings:
      return take_space_settings(in);
    case RecordKind::setting:
      return take_setting(in);
  }
  throw DecodeError("a record of no known kind");
}

// Whom and which system a change is about, where it is about one.
NodeId node_of(const ListChange& change) {
  return std::visit(
      [](const auto& of) -> NodeId {
        if constexpr (requires { NodeId{of.node}; })
          return of.node;
        else if constexpr (requires { of.member.has_value(); })
          return of.member.value_or(NodeId{});
        else
          return {};
      },
      change);
}
System system_of(const ListChange& change) {
  return std::visit(
      [](const auto& of) -> System {
        if constexpr (requires { System{of.system}; })
          return of.system;
        else if constexpr (requires { System{of.fields.system}; })
          return of.fields.system;
        else
          return {};
      },
      change);
}

SystemFields* system_on(Member& member, const System& system) noexcept {
  const auto at = std::ranges::find(member.systems, system, &SystemFields::system);
  return at == member.systems.end() ? nullptr : &*at;
}

template <class T>
bool set(T& field, T value) {
  if (field == value) return false;
  field = value;
  return true;
}
template <class Duration>
bool set_time(Duration& field, int64_t value) {
  return value >= 0 && set(field, Duration(value));
}
template <class T>
bool set_number(T& field, int64_t value) {
  return value >= std::numeric_limits<T>::min() && value <= std::numeric_limits<T>::max() && set(field, static_cast<T>(value));
}

}  // namespace

RecordKind kind_of(const ListChange& change) noexcept { return static_cast<RecordKind>(change.index() + 1); }

Bytes encode_change(const StampedChange& change) {
  Writer out;
  out.u8(static_cast<uint8_t>(kind_of(change.change)));
  out.u64(change.stamp.value);
  std::visit([&out](const auto& of) { put(out, of); }, change.change);
  Bytes bytes = out.take();
  bool readable = false;
  try {
    readable = decode_change(bytes) == change;
  } catch (const DecodeError&) {
    readable = false;
  }
  if (!readable) throw std::invalid_argument("a change no node could read back from its record");
  return bytes;
}

StampedChange decode_change(std::span<const uint8_t> bytes) {
  Reader in(bytes);
  const auto kind = static_cast<RecordKind>(in.u8());
  StampedChange change;
  change.stamp.value = in.u64();
  change.change = take_change(kind, in);
  in.finish();
  return change;
}

std::optional<Record> ListReader::take(const Bytes& record) {
  if (_unread) return std::nullopt;
  _version = _list.version + 1;
  Link link;
  StampedChange stamped;
  try {
    link = read_link(record);
    stamped = decode_change(std::span(record).subspan(link_record(link, {}).size()));
  } catch (const net::DecodeError&) {
    _unread = _version;
    return std::nullopt;
  }
  const RecordKind kind = kind_of(stamped.change);
  // Nothing can be read before a founding; a later one has no effect.
  if (_version == 1 && kind != RecordKind::founded) {
    _unread = _version;
    return std::nullopt;
  }
  const std::string hash = identity::hex(hash_record(record));
  if (_version == 1) _list.founding.id = hash;
  _stamp = stamped.stamp;
  const bool moves = std::visit([this](const auto& change) { return apply(change); }, stamped.change);
  _list.version = _version;
  if (moves) _list.placement_version = _version;
  return Record{.version = _version,
                .kind = kind,
                .member = node_of(stamped.change),
                .system = system_of(stamped.change),
                .placement_reads = moves,
                .stamp = stamped.stamp,
                .previous = identity::hex(link.previous),
                .hash = hash,
                .bytes = record};
}

std::span<const ListReader::Entry> ListReader::space_settings(const System& system) const {
  const auto at = _space_settings.find(system);
  return at == _space_settings.end() ? std::span<const Entry>{} : std::span<const Entry>(at->second);
}

Member* ListReader::member(const NodeId& node) noexcept {
  const auto at = std::ranges::find(_list.members, node, &Member::node);
  return at == _list.members.end() ? nullptr : &*at;
}

bool ListReader::missing_no_longer(const NodeId& node) {
  return std::erase_if(_list.founding.former_missing, [&node](const FormerMember& former) { return former.node == node; }) != 0;
}

// Each apply() answers whether the change moved the placement version.

bool ListReader::apply(const FoundedChange& change) {
  if (_version != 1) return false;
  _list.founding.generation = change.generation;
  _list.founding.made_over = change.made_over;
  _list.founding.ancestors = change.ancestors;
  _list.founding.former_missing = change.former;
  _list.settings = change.settings;
  for (const FoundedChange::First& first : change.members) {
    if (member(first.node) != nullptr) continue;
    _list.members.push_back({.node = first.node,
                             .incarnation = first.incarnation,
                             .systems = first.systems,
                             .came = Came::founded,
                             .former_of = {},
                             .since = _version,
                             .incarnation_since = _version,
                             .silent_since = {},
                             .leaving = false,
                             .mark = first.mark});
  }
  return true;
}

bool ListReader::apply(const JoinedChange& change) {
  if (member(change.node) != nullptr) return false;
  const bool spent = std::ranges::any_of(
      _list.retired, [&change](const Retired& retired) { return retired.node == change.node && retired.incarnation >= change.incarnation; });
  if (spent) return false;
  _list.members.push_back({.node = change.node,
                           .incarnation = change.incarnation,
                           .systems = change.systems,
                           .came = change.former_of ? Came::former : Came::joined,
                           .former_of = change.former_of.value_or(FoundingId{}),
                           .since = _version,
                           .incarnation_since = _version,
                           .silent_since = {},
                           .leaving = false,
                           .mark = change.mark});
  missing_no_longer(change.node);
  for (Hold& hold : _list.holds) std::erase(hold.ended_for, change.node);
  return true;
}

bool ListReader::apply(const SystemChange& change) {
  Member* const of = member(change.node);
  if (of == nullptr) return false;
  SystemFields* const held = system_on(*of, change.fields.system);
  if (held == nullptr) {
    of->systems.push_back(change.fields);
    return true;
  }
  SystemFields next = change.fields;
  next.incarnation = held->incarnation;
  // Placement reads every field but the stored format.
  SystemFields as_placed = next;
  as_placed.stored_format = held->stored_format;
  const bool moves = as_placed != *held;
  *held = std::move(next);
  return moves;
}

bool ListReader::apply(const IncarnationChange& change) {
  Member* const of = member(change.node);
  if (of == nullptr) return false;
  if (!change.system.empty()) {
    SystemFields* const held = system_on(*of, change.system);
    if (held == nullptr || change.incarnation <= held->incarnation) return false;
    held->incarnation = change.incarnation;
    return true;
  }
  if (change.incarnation <= of->incarnation) return false;
  of->incarnation = change.incarnation;
  of->incarnation_since = _version;
  of->mark = change.mark;
  return true;
}

bool ListReader::apply(const SilentChange& change) {
  if (Member* const of = member(change.node); of != nullptr && !of->silent_since) {
    of->silent_since = change.since;
    _marked_silent[change.node] = _stamp;
  }
  return false;
}

bool ListReader::apply(const ReturnedChange& change) {
  if (Member* const of = member(change.node)) of->silent_since.reset();
  _marked_silent.erase(change.node);
  return false;
}

bool ListReader::apply(const LeavingChange& change) {
  Member* const of = member(change.node);
  return of != nullptr && set(of->leaving, true);
}

bool ListReader::apply(const RetiredChange& change) {
  const Member* const of = member(change.node);
  if (of == nullptr) return false;
  Retired retired{.node = of->node, .incarnation = of->incarnation, .cause = change.cause, .silent_at = {}, .retired_at = _stamp, .at_version = _version};
  if (const auto marked = _marked_silent.find(change.node); marked != _marked_silent.end()) {
    retired.silent_at = marked->second;
    _marked_silent.erase(marked);
  }
  _list.retired.push_back(std::move(retired));
  std::erase_if(_list.members, [&change](const Member& each) { return each.node == change.node; });
  // A hold outlasts the member it is for; a delay was of this record alone.
  std::erase_if(_list.holds, [&change](const Hold& hold) { return hold.delay && hold.member == change.node; });
  return true;
}

bool ListReader::apply(const HoldChange& change) {
  _list.holds.push_back({.version = _version,
                         .member = change.member,
                         .system = change.system,
                         .spaces = change.spaces,
                         .reason = change.reason,
                         .ended_for = {},
                         .delay = change.delay});
  return false;
}

bool ListReader::apply(const HoldEndedChange& change) {
  const auto hold = std::ranges::find(_list.holds, change.hold, &Hold::version);
  if (hold == _list.holds.end()) return false;
  if (!change.member || hold->member == change.member) {
    _list.holds.erase(hold);
  } else if (!hold->member && std::ranges::find(hold->ended_for, *change.member) == hold->ended_for.end()) {
    hold->ended_for.push_back(*change.member);
  }
  return false;
}

bool ListReader::apply(const GoneChange& change) {
  if (!missing_no_longer(change.node)) return false;
  for (Hold& hold : _list.holds)
    if (!hold.member) hold.ended_for.push_back(change.node);
  return false;
}

bool ListReader::apply(const SpaceSettingsChange& change) {
  std::vector<Entry>& entries = _space_settings[change.system];
  for (const SpaceSettings& entry : change.entries) entries.push_back({.version = _version, .settings = entry});
  return false;
}

bool ListReader::apply(const SettingChange& change) { return put_setting(_list.settings, change) && change.name == SettingName::placement_function; }

bool Settings::fence_holds() const {
  if (fence.count() == 0) return true;
  constexpr double million = 1'000'000;
  const double fast = million + rate_fast_ppm;
  const double slow = million + rate_slow_ppm;
  return fence < dead_after && slow > 0 && slow <= fast && static_cast<double>(guard.count()) * slow > static_cast<double>(fence.count()) * fast;
}

void set_fence_defaults(Settings& settings) {
  settings.fence = settings.dead_after / 3;
  settings.guard = settings.fence * 2;
  settings.rate_fast_ppm = 50'000;
  settings.rate_slow_ppm = -50'000;
  settings.heartbeat = std::min(settings.heartbeat, std::max(std::chrono::milliseconds(1), settings.fence / 4));
}

std::string_view unfit_for_fence(const Settings& settings) {
  if (settings.heartbeat.count() <= 0) return "heartbeat";
  if (settings.fence.count() <= 0) return "dead_after";
  if (!settings.fence_holds()) return "fence";
  if (settings.heartbeat <= settings.fence / 4) return {};
  // No heartbeat is shorter than a millisecond.
  return settings.heartbeat.count() == 1 ? "dead_after" : "heartbeat";
}

bool put_setting(Settings& settings, const SettingChange& change) {
  switch (change.name) {
    case SettingName::dead_after:
      return set_time(settings.dead_after, change.value);
    case SettingName::heartbeat:
      return set_time(settings.heartbeat, change.value);
    case SettingName::fence:
      return set_time(settings.fence, change.value);
    case SettingName::guard:
      return set_time(settings.guard, change.value);
    case SettingName::rate_fast_ppm:
      return set_number(settings.rate_fast_ppm, change.value);
    case SettingName::rate_slow_ppm:
      return set_number(settings.rate_slow_ppm, change.value);
    case SettingName::notice:
      return set_time(settings.notice, change.value);
    case SettingName::automatic_retire:
      return (change.value == 0 || change.value == 1) && set(settings.automatic_retire, change.value == 1);
    case SettingName::keep_objects_for:
      return set_time(settings.keep_objects_for, change.value);
    case SettingName::placement_function:
      return set_number(settings.placement_function, change.value);
  }
  return false;
}

}  // namespace dannan::cluster

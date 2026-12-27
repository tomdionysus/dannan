//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "dannan/cluster/chain_log.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <utility>

#include "dannan/net/codec.h"

namespace dannan::cluster {

namespace {

constexpr std::array<uint8_t, 8> file_mark{'D', 'N', 'C', 'H', 'A', 'I', 'N', '1'};
// The body's length, the same with every bit turned, and the body's SHA-256. The length is checked
// by itself, so a damaged one is never taken for an entry cut short.
constexpr size_t head_size = 4 + 4 + 32;
enum class EntryKind : uint8_t { record = 1, step = 2, mark = 3 };

void put_ballot(net::Writer& out, const StepBallot& ballot) {
  out.u64(ballot.counter);
  out.fixed(ballot.node.bytes);
  out.fixed(ballot.epoch.bytes);
}

StepBallot take_ballot(net::Reader& in) {
  StepBallot ballot;
  ballot.counter = in.u64();
  ballot.node.bytes = in.fixed<16>();
  ballot.epoch.bytes = in.fixed<16>();
  return ballot;
}

Bytes entry_of(net::Writer body) {
  const Bytes bytes = body.take();
  net::Writer out;
  const auto length = static_cast<uint32_t>(bytes.size());
  out.u32(length);
  out.u32(~length);
  out.fixed(identity::sha256(bytes).bytes);
  out.raw(bytes);
  return out.take();
}

Bytes mark_entry(const NodeId& mark) {
  net::Writer body;
  body.u8(static_cast<uint8_t>(EntryKind::mark));
  body.fixed(mark.bytes);
  return entry_of(std::move(body));
}

Bytes record_entry(std::span<const uint8_t> record) {
  net::Writer body;
  body.u8(static_cast<uint8_t>(EntryKind::record));
  body.bytes(record);
  return entry_of(std::move(body));
}

Bytes step_entry(const StepState& step) {
  net::Writer body;
  body.u8(static_cast<uint8_t>(EntryKind::step));
  body.u64(step.out_of);
  body.u8(step.promised ? 1 : 0);
  if (step.promised) put_ballot(body, *step.promised);
  body.u8(step.accepted ? 1 : 0);
  if (step.accepted) {
    put_ballot(body, step.accepted->ballot);
    body.bytes(step.accepted->record);
  }
  return entry_of(std::move(body));
}

StepState take_step(net::Reader& in) {
  StepState step;
  step.out_of = in.u64();
  if (in.u8() != 0) step.promised = take_ballot(in);
  if (in.u8() != 0) {
    AcceptedStep accepted;
    accepted.ballot = take_ballot(in);
    accepted.record = in.bytes();
    step.accepted = std::move(accepted);
  }
  return step;
}

// Reads the file's entries into `mark`, `chain` and `step`. An entry cut short ends it.
// @throws net::DecodeError for anything that is damaged.
void read_entries(std::span<const uint8_t> file, std::optional<NodeId>& mark, Chain& chain, StepState& step) {
  net::Reader in(file);
  if (in.fixed<file_mark.size()>() != file_mark) throw net::DecodeError("not a chain file");
  while (in.remaining() >= head_size) {
    const uint32_t length = in.u32();
    if (in.u32() != ~length) throw net::DecodeError("a damaged length");
    const std::array<uint8_t, 32> sum = in.fixed<32>();
    if (in.remaining() < length) return;
    const std::span<const uint8_t> bytes = in.view(length);
    if (identity::sha256(bytes).bytes != sum) throw net::DecodeError("a damaged entry");
    net::Reader body(bytes);
    const uint8_t kind = body.u8();
    if (kind == static_cast<uint8_t>(EntryKind::record)) {
      if (!chain.append(body.bytes())) throw net::DecodeError("a record that does not follow");
    } else if (kind == static_cast<uint8_t>(EntryKind::step)) {
      step = take_step(body);
    } else if (kind == static_cast<uint8_t>(EntryKind::mark)) {
      if (mark) throw net::DecodeError("a second mark");
      mark = NodeId{.bytes = body.fixed<16>()};
    } else {
      throw net::DecodeError("an entry of no known kind");
    }
    body.finish();
  }
}

}  // namespace

ChainLog::ChainLog(storage::FileSystem& files, storage::Path path) : _files(files), _path(std::move(path)), _failed(error(EBADF)) {}

storage::Error ChainLog::error(int code) const { return {.operation = "chain log", .path = _path, .code = code, .kind = storage::class_of(code)}; }

storage::Result<void> ChainLog::open(const NodeId& fresh) {
  std::optional<NodeId> mark;
  Chain chain;
  StepState step;
  storage::Result<std::vector<uint8_t>> read = storage::read_whole(_files, _path);
  if (read.ok()) {
    try {
      read_entries(read.value(), mark, chain, step);
    } catch (const net::DecodeError&) {
      return error(EBADMSG);
    }
  } else if (read.error().kind != storage::ErrorClass::absent) {
    return read.error();
  }
  _mark = mark.value_or(fresh);
  _chain = std::move(chain);
  _step = std::move(step);
  return replace();
}

storage::Result<void> ChainLog::replace() {
  storage::Path fresh = _path;
  fresh += ".new";
  net::Writer all;
  all.fixed(file_mark);
  all.raw(mark_entry(_mark));
  for (const Bytes& record : _chain.above(0)) all.raw(record_entry(record));
  if (_step != StepState{}) all.raw(step_entry(_step));

  storage::OpenMode mode = storage::OpenMode::creating();
  mode.truncate = true;
  storage::Result<std::unique_ptr<storage::File>> made = _files.open(fresh, mode);
  if (!made.ok()) return made.error();
  std::unique_ptr<storage::File> file = std::move(made.value());
  if (const auto written = file->append(all.data()); !written.ok()) return written.error();
  if (const auto synced = file->sync(); !synced.ok()) return synced.error();
  if (const auto renamed = _files.rename(fresh, _path); !renamed.ok()) return renamed.error();
  if (const auto synced = _files.sync_directory(_path.parent_path()); !synced.ok()) return synced.error();
  _file = std::move(file);
  _failed.reset();
  return {};
}

storage::Result<void> ChainLog::add(std::span<const uint8_t> entry) {
  if (_failed) return *_failed;
  if (const auto written = _file->append(entry); !written.ok()) {
    _failed = written.error();
    return *_failed;
  }
  if (const auto synced = _file->sync(); !synced.ok()) {
    _failed = synced.error();
    return *_failed;
  }
  return {};
}

storage::Result<void> ChainLog::keep(const Bytes& record) {
  Chain next = _chain;
  if (!next.append(record)) return error(EINVAL);
  if (const auto added = add(record_entry(record)); !added.ok()) return added;
  _chain = std::move(next);
  return {};
}

storage::Result<void> ChainLog::keep(const StepState& step) {
  if (const auto added = add(step_entry(step)); !added.ok()) return added;
  _step = step;
  return {};
}

}  // namespace dannan::cluster

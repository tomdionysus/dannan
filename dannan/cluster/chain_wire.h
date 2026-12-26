//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#pragma once

/// @file
/// The chain's two messages and their answers, as the wire carries them: a step's ask
/// (`chain_step`), and the question every member asks every other at each heartbeat
/// (`chain_question`), by which records spread, versions are acknowledged and the fence is held
/// (the design's 4.1 and 4.6).
///
/// Every decode refuses what is cut short, what is left over and what it does not know, with
/// net::DecodeError.

#include <cstdint>
#include <span>
#include <vector>

#include "dannan/cluster/step.h"
#include "dannan/export.h"

namespace dannan::cluster {

/// "What is your newest version, and have you voted for a step out of it?"
struct DANNAN_API ChainQuestion {
  /// The founding asked about: the asker's own, or the one it means to join.
  RecordHash founding;
  /// The newest version the asker holds, and its hash; noughts where it holds nothing. They say only
  /// which records it lacks: the answer acknowledges the answerer's newest version, never this one.
  uint64_t holds = 0;
  RecordHash hash;
  /// The asker's node incarnation: with its id, the seat an acknowledgement is for.
  uint64_t incarnation = 0;
  bool operator==(const ChainQuestion&) const = default;
};

/// The answer.
struct DANNAN_API ChainStanding {
  /// The answerer's founding, newest version and its hash; noughts where it holds nothing. Of
  /// another founding than the one asked about, the rest says nothing.
  RecordHash founding;
  uint64_t holds = 0;
  RecordHash hash;
  /// It has accepted a record for the version after `holds`: that step is in flight.
  bool voted = false;
  /// It acknowledges `holds` to the asker's seat: it has not voted, may vote, and its list shows the seat.
  bool acknowledges = false;
  /// It holds another record than the asker's at the asker's version. For an operator.
  bool differs = false;
  /// The records the asker lacks, or the first of them (most_records_bytes).
  std::vector<Bytes> records;
  bool operator==(const ChainStanding&) const = default;
};

DANNAN_API Bytes encode_step_ask(const StepAsk& ask);
DANNAN_API StepAsk decode_step_ask(std::span<const uint8_t> bytes);
/// `StepAnswer::keep` is the answerer's own affair, and is not carried.
DANNAN_API Bytes encode_step_answer(const StepAnswer& answer);
DANNAN_API StepAnswer decode_step_answer(std::span<const uint8_t> bytes);
DANNAN_API Bytes encode_question(const ChainQuestion& question);
DANNAN_API ChainQuestion decode_question(std::span<const uint8_t> bytes);
DANNAN_API Bytes encode_standing(const ChainStanding& standing);
DANNAN_API ChainStanding decode_standing(std::span<const uint8_t> bytes);

}  // namespace dannan::cluster

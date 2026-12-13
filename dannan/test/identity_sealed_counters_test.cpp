//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Node-local rollback's first layer (the maintainer, 2026-11-14): counters that only go up,
// sealed beside custody, durable when advanced, lazily when noted (Dagda's review).

#include <gtest/gtest.h>

#include <cerrno>
#include <chrono>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

#include "dannan/contract/hlc.h"
#include "dannan/crypto/openssl/adapters.h"
#include "dannan/identity/sealed_counters.h"
#include "dannan/storage/faulting_file_system.h"
#include "dannan/test/fixtures/crypto_fakes.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace dannan::identity {
namespace {

Secret key_of(uint8_t fill) { return Secret(std::vector<uint8_t>(32, fill)); }

// A value read back after the counters are opened again: what a restart sees.
uint64_t reopened(storage::FileSystem& files, const std::filesystem::path& state, std::string_view label, uint8_t fill = 1) {
  crypto::openssl::SystemEntropy entropy;
  return SealedCounters(files, state, key_of(fill), entropy).read(label);
}

TEST(SealedCounters, AnAdvanceIsDurableAndOnlyGoesUp) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  crypto::openssl::SystemEntropy entropy;
  SealedCounters counters(files, dir.path(), key_of(1), entropy);
  EXPECT_EQ(counters.read("dagda/heads/01/1"), 0u);
  counters.advance("dagda/heads/01/1", 5);
  EXPECT_EQ(counters.read("dagda/heads/01/1"), 5u);
  EXPECT_EQ(reopened(files, dir.path(), "dagda/heads/01/1"), 5u);
  // Equal is nothing to do; lower is refused, naming the label and never a value.
  counters.advance("dagda/heads/01/1", 5);
  try {
    counters.advance("dagda/heads/01/1", 4);
    ADD_FAILURE() << "a counter went down";
  } catch (const std::invalid_argument& error) {
    EXPECT_NE(std::string(error.what()).find("dagda/heads/01/1"), std::string::npos) << error.what();
    EXPECT_EQ(std::string(error.what()).find('5'), std::string::npos) << error.what();
  }
  EXPECT_EQ(counters.read("dagda/heads/01/1"), 5u);
  EXPECT_THROW(counters.advance("", 1), std::invalid_argument);
  EXPECT_EQ(counters.path(), dir.path() / "identity" / "counters");
}

// Several in one durable write, checked all before any is taken.
TEST(SealedCounters, ABatchIsOneWriteAndAllOrNone) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  crypto::openssl::SystemEntropy entropy;
  SealedCounters counters(files, dir.path(), key_of(1), entropy);
  counters.advance(std::map<std::string, uint64_t>{{"a", 1}, {"b", 2}});
  EXPECT_EQ(reopened(files, dir.path(), "a"), 1u);
  EXPECT_EQ(reopened(files, dir.path(), "b"), 2u);
  EXPECT_THROW(counters.advance(std::map<std::string, uint64_t>{{"a", 9}, {"b", 1}}), std::invalid_argument);
  EXPECT_EQ(counters.read("a"), 1u);
  EXPECT_EQ(reopened(files, dir.path(), "a"), 1u);
}

// A note is read at once and made durable at the next flush (Dagda: a counter one
// commit behind refuses nothing it should accept).
TEST(SealedCounters, ANoteIsDurableAtTheNextFlush) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  crypto::openssl::SystemEntropy entropy;
  SealedCounters counters(files, dir.path(), key_of(1), entropy);
  EXPECT_FALSE(counters.flush());
  counters.advance("space", 3);
  counters.note("space", 7);
  EXPECT_EQ(counters.read("space"), 7u);
  EXPECT_EQ(reopened(files, dir.path(), "space"), 3u);
  EXPECT_THROW(counters.note("space", 6), std::invalid_argument);
  EXPECT_TRUE(counters.flush());
  EXPECT_EQ(reopened(files, dir.path(), "space"), 7u);
  EXPECT_FALSE(counters.flush());
}

// The file opens only under its key, and an altered file is refused, naming the path.
TEST(SealedCounters, OpensOnlyUnderItsKeyAndRefusesAnAlteredFile) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  crypto::openssl::SystemEntropy entropy;
  {
    SealedCounters counters(files, dir.path(), key_of(1), entropy);
    counters.advance("x", 1);
  }
  try {
    SealedCounters other(files, dir.path(), key_of(2), entropy);
    ADD_FAILURE() << "opened under another key";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find((dir.path() / "identity" / "counters").string()), std::string::npos) << error.what();
  }
  {
    // The last byte flipped, not overwritten: it is the GCM tag's, random, and a fixed
    // value already there one time in 256 altered nothing (deb arm64 CI).
    std::fstream file(dir.path() / "identity" / "counters", std::ios::in | std::ios::out | std::ios::binary);
    file.seekg(-1, std::ios::end);
    const char last = static_cast<char>(file.get());
    file.seekp(-1, std::ios::end);
    file.put(static_cast<char>(last ^ 0x01));
  }
  EXPECT_THROW(SealedCounters(files, dir.path(), key_of(1), entropy), std::runtime_error);
}

// Re-sealed under another key, every value (a noted one too) opens under that key and no longer
// under the old.
TEST(SealedCounters, RekeyedOpensOnlyUnderTheNewKey) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  crypto::openssl::SystemEntropy entropy;
  {
    SealedCounters counters(files, dir.path(), key_of(1), entropy);
    counters.advance("a", 3);
    counters.note("b", 4);
    counters.rekey(key_of(2));
  }
  EXPECT_EQ(reopened(files, dir.path(), "a", 2), 3u);
  EXPECT_EQ(reopened(files, dir.path(), "b", 2), 4u);
  EXPECT_THROW(SealedCounters(files, dir.path(), key_of(1), entropy), std::runtime_error);
}

// A counters file that cannot be looked at or read is refused, naming the path and the error,
// rather than taken as absent: a counter read as zero would accept a rollback.
TEST(SealedCounters, AFileThatCannotBeReadIsRefused) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  crypto::openssl::SystemEntropy entropy;
  {
    SealedCounters counters(disk, dir.path(), key_of(1), entropy);
    counters.advance("x", 1);
  }
  storage::FaultingFileSystem files(disk);
  const auto path = dir.path() / "identity" / "counters";
  for (const uint32_t operation : {uint32_t{storage::stating}, uint32_t{storage::opening_to_read}}) {
    const auto handle = files.arm({path, operation, EACCES});
    try {
      SealedCounters refused(files, dir.path(), key_of(1), entropy);
      ADD_FAILURE() << "opened a file it could not read";
    } catch (const std::runtime_error& error) {
      EXPECT_NE(std::string(error.what()).find(path.string()), std::string::npos) << error.what();
      EXPECT_NE(std::string(error.what()).find("cannot be read"), std::string::npos) << error.what();
    }
    files.clear(handle);
  }
  EXPECT_EQ(reopened(files, dir.path(), "x"), 1u);
}

// Manannan's finding of 2026-12-11: an advance whose write failed was told as refused and yet read
// back as taken, and the same advance tried again came back as durable with nothing written. A
// caller may refuse an older state on a counter's word, so the word is what a restart would see.
TEST(SealedCounters, AnAdvanceWhoseWriteFailsMovesNothingAndIsWrittenWhenTriedAgain) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  crypto::openssl::SystemEntropy entropy;
  SealedCounters counters(files, dir.path(), key_of(1), entropy);
  counters.advance("a", 3);
  files.arm({dir.path(), storage::writing, ENOSPC});
  EXPECT_THROW(counters.advance("a", 5), std::runtime_error);
  EXPECT_EQ(counters.read("a"), 3u);
  // Again, the disk no better: refused again, not taken for done.
  EXPECT_THROW(counters.advance("a", 5), std::runtime_error);
  // A label never advanced is still one.
  EXPECT_THROW(counters.advance("new", 1), std::runtime_error);
  EXPECT_EQ(counters.read("new"), 0u);
  // Several at once: none of them moves.
  EXPECT_THROW(counters.advance(std::map<std::string, uint64_t>{{"a", 8}, {"b", 2}}), std::runtime_error);
  EXPECT_EQ(counters.read("a"), 3u);
  EXPECT_EQ(counters.read("b"), 0u);
  files.clear_all();
  EXPECT_EQ(reopened(files, dir.path(), "a"), 3u);
  // What was refused left no bound behind it either: the value between is an advance.
  counters.advance("a", 4);
  EXPECT_EQ(reopened(files, dir.path(), "a"), 4u);
  counters.advance("a", 5);
  EXPECT_EQ(counters.read("a"), 5u);
  EXPECT_EQ(reopened(files, dir.path(), "a"), 5u);
}

// A note is read at once by its contract, so a flush or an advance that fails leaves it noted, and
// the next flush writes it.
TEST(SealedCounters, ANoteOutlivesAWriteThatFails) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  crypto::openssl::SystemEntropy entropy;
  SealedCounters counters(files, dir.path(), key_of(1), entropy);
  counters.note("space", 7);
  files.arm({dir.path(), storage::writing, EIO});
  EXPECT_THROW(counters.flush(), std::runtime_error);
  EXPECT_THROW(counters.advance("other", 2), std::runtime_error);
  // To make a note durable is a write, though the value is the one held.
  EXPECT_THROW(counters.advance("space", 7), std::runtime_error);
  EXPECT_EQ(counters.read("space"), 7u);
  files.clear_all();
  EXPECT_TRUE(counters.flush());
  EXPECT_EQ(reopened(files, dir.path(), "space"), 7u);
  EXPECT_EQ(reopened(files, dir.path(), "other"), 0u);
}

// A re-seal that fails leaves the old key in use, so that a later write does not move the file to a
// key its caller was told it had not taken.
TEST(SealedCounters, ARekeyWhoseWriteFailsKeepsTheOldKey) {
  test::TempDir dir;
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  crypto::openssl::SystemEntropy entropy;
  SealedCounters counters(files, dir.path(), key_of(1), entropy);
  counters.advance("a", 1);
  files.arm({dir.path(), storage::writing, EIO});
  EXPECT_THROW(counters.rekey(key_of(2)), std::runtime_error);
  files.clear_all();
  // A restart here opens the file with the old key, and with no other.
  EXPECT_EQ(reopened(files, dir.path(), "a", 1), 1u);
  EXPECT_THROW(reopened(files, dir.path(), "a", 2), std::runtime_error);
  counters.advance("a", 2);
  EXPECT_EQ(reopened(files, dir.path(), "a", 1), 2u);
}

// The hybrid clock's ceiling in a sealed counter, as a node with key custody keeps it.
class CounterCeiling final : public contract::HlcCeiling {
 public:
  explicit CounterCeiling(SealedCounters& counters) : _counters(counters) {}
  uint64_t load() override { return _counters.read("dannan/hlc"); }
  void raise(uint64_t unix_ms) override { _counters.advance("dannan/hlc", unix_ms); }

 private:
  SealedCounters& _counters;
};

// The clock over it: a raise the disk refused is refused again when the same millisecond is tried
// again, so no stamp goes past the ceiling on the disk, and after a restart with the wall set back
// none is issued a second time.
TEST(SealedCounters, AClockWhoseCeilingCannotBeWrittenIssuesNothingPastTheOneOnDisk) {
  constexpr uint64_t t0 = 1'790'000'000'000;
  test::TempDir dir;
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  crypto::openssl::SystemEntropy entropy;
  test::SteppedWall wall(t0);
  std::set<uint64_t> issued;
  {
    SealedCounters counters(files, dir.path(), key_of(1), entropy);
    CounterCeiling ceiling(counters);
    contract::HybridClock clock(wall, ceiling);
    issued.insert(clock.now().value);
    const auto on_disk = reopened(files, dir.path(), "dannan/hlc");
    ASSERT_GT(on_disk, t0);
    wall.advance(std::chrono::milliseconds(on_disk + 1000 - t0));
    files.arm({dir.path(), storage::writing, EIO});
    for (int attempt = 0; attempt < 3; ++attempt) {
      try {
        const auto stamp = clock.now();
        ADD_FAILURE() << "attempt " << attempt << " issued a stamp " << stamp.unix_ms() - on_disk << " ms past the ceiling on disk";
        issued.insert(stamp.value);
      } catch (const std::runtime_error&) {
      }
    }
    files.clear_all();
    EXPECT_EQ(reopened(files, dir.path(), "dannan/hlc"), on_disk);
  }
  // The node restarts with its wall clock set back, and real time goes over the same milliseconds.
  test::SteppedWall set_back(t0);
  SealedCounters counters(files, dir.path(), key_of(1), entropy);
  CounterCeiling ceiling(counters);
  contract::HybridClock clock(set_back, ceiling);
  for (int i = 0; i < 8; ++i) {
    const auto stamp = clock.now();
    EXPECT_TRUE(issued.insert(stamp.value).second) << "a stamp at " << stamp.unix_ms() - t0 << " ms was issued twice";
    set_back.advance(std::chrono::milliseconds(500));
  }
}

// The same with no clock set back: a faster peer has taken the clock ahead of its own wall, the raise past
// that is refused, and the node is back before its wall has reached the stamps it gave.
TEST(SealedCounters, AClockAheadByAPeersStampRepeatsNoneAfterARefusedRaiseAndAQuickRestart) {
  constexpr uint64_t t0 = 1'790'000'000'000;
  test::TempDir dir;
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  crypto::openssl::SystemEntropy entropy;
  test::SteppedWall wall(t0);
  const auto at = [](uint64_t unix_ms) { return contract::HlcStamp::of(unix_ms, 0); };
  std::set<uint64_t> issued;
  uint64_t on_disk = 0;
  {
    SealedCounters counters(files, dir.path(), key_of(1), entropy);
    CounterCeiling ceiling(counters);
    contract::HybridClock clock(wall, ceiling);
    issued.insert(clock.now().value);
    on_disk = reopened(files, dir.path(), "dannan/hlc");
    const uint64_t peers = on_disk + 500;
    ASSERT_LT(peers - t0, static_cast<uint64_t>(clock.max_ahead().count()));
    files.arm({dir.path(), storage::writing, EIO});
    for (int attempt = 0; attempt < 3; ++attempt) {
      try {
        clock.receive(at(peers));
        const auto stamp = clock.now();
        EXPECT_LE(stamp.unix_ms(), on_disk) << "attempt " << attempt << ": past the ceiling on disk";
        issued.insert(stamp.value);
      } catch (const std::runtime_error&) {
      }
    }
    files.clear_all();
  }
  ASSERT_EQ(reopened(files, dir.path(), "dannan/hlc"), on_disk);
  // Back within the second, the wall still behind what was given, and the same peer is heard again.
  wall.advance(std::chrono::milliseconds(200));
  SealedCounters counters(files, dir.path(), key_of(1), entropy);
  CounterCeiling ceiling(counters);
  contract::HybridClock clock(wall, ceiling);
  for (int i = 0; i < 4; ++i) {
    const auto stamp = clock.now();
    EXPECT_TRUE(issued.insert(stamp.value).second) << "a stamp " << stamp.unix_ms() - t0 << " ms on was issued twice";
    wall.advance(std::chrono::milliseconds(200));
  }
  clock.receive(at(on_disk + 500));
  EXPECT_TRUE(issued.insert(clock.now().value).second) << "a stamp after the peer's was issued twice";
}

// Each write is sealed under a nonce of its own, drawn from the entropy the counters were given and
// from nowhere else: one seed writes one file.
TEST(SealedCounters, EachWritesNonceIsDrawnFromTheEntropyGiven) {
  storage::PosixFileSystem files;
  const auto written = [&](uint64_t seed) {
    test::TempDir dir;
    test::SeededEntropy seeded(seed);
    test::CountingEntropy entropy(seeded);
    SealedCounters counters(files, dir.path(), key_of(1), entropy);
    EXPECT_EQ(entropy.calls(), 0u);
    counters.advance("a", 1);
    EXPECT_EQ(entropy.calls(), 1u);
    auto first = storage::read_whole(files, counters.path()).value();
    counters.rekey(key_of(1));
    EXPECT_EQ(entropy.calls(), 2u);
    EXPECT_NE(storage::read_whole(files, counters.path()).value(), first);
    return first;
  };
  EXPECT_EQ(written(1), written(1));
  EXPECT_NE(written(1), written(2));
}

}  // namespace
}  // namespace dannan::identity

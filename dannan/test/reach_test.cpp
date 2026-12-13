//
// Dannan - The Distributed Substrate
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 - see <https://www.gnu.org/licenses/gpl-3.0.html>
//

// Reachability v0: the inventory's "Public connectivity" table and the
// transport rows on `inbound_capable: auto` and an impossible cluster. The
// resolution by dial-back (persisted, sticky, re-probed by cadence), the
// dial-back probe's codec and its rate limit, public connectivity with its
// gateway and lookup injected, and the refusal of a cluster no node could
// reach.

#include <gtest/gtest.h>

#include <atomic>
#include <boost/asio/ip/tcp.hpp>
#include <cerrno>
#include <fstream>
#include <future>
#include <thread>

#include "dannan/reach/connectivity.h"
#include "dannan/reach/dial_back.h"
#include "dannan/reach/inbound.h"
#include "dannan/storage/faulting_file_system.h"
#include "dannan/test/fixtures/gate.h"
#include "dannan/test/fixtures/recording_sink.h"
#include "dannan/test/fixtures/stepped_time.h"
#include "dannan/test/fixtures/temp_dir.h"

namespace {
// These read the real wall clock, as they always have.
const dannan::contract::SystemWallClock real_wall;
}  // namespace

namespace dannan::reach {
namespace {

using namespace std::chrono_literals;

identity::NodeId id(uint8_t n) {
  identity::NodeId out;
  out.bytes[0] = n;
  return out;
}

// A configured value is final; auto starts capable, or from what was
// persisted, so a restart does not look like a join or a leave.
// A full disk costs the record, not the answer: Macha warns and carries on.
TEST(InboundResolution, AnAnswerThatCannotBePersistedStillHolds) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  test::SteppedWall wall;
  std::ofstream(dir.path() / "connectivity") << "a file where the directory goes";
  InboundResolver resolver(Inbound::automatic, files, dir.path(), &wall);
  EXPECT_TRUE(resolver.observe_probe(id(2), false, "refused").persist_error.empty());
  const auto verdict = resolver.observe_probe(id(2), false, "refused");
  EXPECT_FALSE(verdict.persist_error.empty());
  EXPECT_TRUE(verdict.changed);
  EXPECT_FALSE(resolver.capable());
}

TEST(InboundResolution, ConfiguredIsFinalAndAutoStartsFromWhatWasPersisted) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  test::SteppedWall wall;
  EXPECT_FALSE(InboundResolver(Inbound::no, files, dir.path(), &wall).capable());
  EXPECT_EQ(InboundResolver(Inbound::yes, files, dir.path(), &wall).state().source, "configured");
  {
    InboundResolver resolver(Inbound::automatic, files, dir.path(), &wall);
    EXPECT_TRUE(resolver.capable());
    EXPECT_EQ(resolver.state().source, "default");
    resolver.observe_probe(id(2), false, "refused");
    resolver.observe_probe(id(2), false, "refused");
    EXPECT_FALSE(resolver.capable());
  }
  InboundResolver reloaded(Inbound::automatic, files, dir.path(), &wall);
  EXPECT_FALSE(reloaded.capable());
  EXPECT_EQ(reloaded.state().source, "persisted");
  std::ofstream(dir.path() / "connectivity" / "inbound.bin", std::ios::binary) << "junk";
  InboundResolver corrupt(Inbound::automatic, files, dir.path(), &wall);
  EXPECT_TRUE(corrupt.capable());
  EXPECT_EQ(corrupt.state().source, "default");
}

// A file there that the disk cannot read (not absent: a permission, a disk error) starts from the
// default, as a corrupt one does, and says why in load_error; an absent one says nothing.
TEST(InboundResolution, AFileTheDiskCannotReadStartsFromTheDefaultAndSaysWhy) {
  test::TempDir dir;
  test::SteppedWall wall;
  storage::PosixFileSystem disk;
  storage::FaultingFileSystem files(disk);
  const auto path = dir.path() / "connectivity" / "inbound.bin";
  {
    InboundResolver absent(Inbound::automatic, files, dir.path(), &wall);
    EXPECT_TRUE(absent.load_error().empty()) << absent.load_error();
    absent.observe_probe(id(2), false, "refused");
    absent.observe_probe(id(2), false, "refused");
  }
  files.arm({path, storage::opening_to_read, EACCES});
  InboundResolver refused(Inbound::automatic, files, dir.path(), &wall);
  EXPECT_TRUE(refused.capable());
  EXPECT_EQ(refused.state().source, "default");
  EXPECT_NE(refused.load_error().find(path.string()), std::string::npos) << refused.load_error();
  // A configured mode reads nothing, so has nothing to fail.
  EXPECT_TRUE(InboundResolver(Inbound::no, files, dir.path(), &wall).load_error().empty());
  files.clear_all();
  InboundResolver read(Inbound::automatic, files, dir.path(), &wall);
  EXPECT_TRUE(read.load_error().empty()) << read.load_error();
  EXPECT_FALSE(read.capable());
  EXPECT_EQ(read.state().source, "persisted");
}

// The persisted file: DNNINB01, the answer, when it was decided, by whom.
TEST(InboundResolution, PersistsItsFile) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  test::SteppedWall wall;
  InboundResolver resolver(Inbound::automatic, files, dir.path(), &wall);
  resolver.observe_probe(id(2), true, {});
  std::ifstream input(dir.path() / "connectivity" / "inbound.bin", std::ios::binary);
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), {});
  net::Writer expected;
  for (const char c : std::string("DNNINB01")) expected.u8(static_cast<uint8_t>(c));
  expected.u8(1);
  expected.u64(wall.unix_ms());
  expected.string("probe:" + to_string(id(2)));
  EXPECT_EQ(bytes, expected.data());
}

// Sticky: capable to incapable takes two failures in a row, back takes one
// success; the next probe follows the answer's cadence.
TEST(InboundResolution, IsStickyAndFollowsTheCadence) {
  test::TempDir dir;
  storage::PosixFileSystem files;
  test::SteppedWall wall;
  InboundResolver resolver(Inbound::automatic, files, dir.path(), &wall);
  const auto first = resolver.observe_probe(id(2), false, "timeout");
  EXPECT_FALSE(first.changed);
  EXPECT_TRUE(resolver.capable());
  EXPECT_EQ(first.next_probe, InboundResolver::confirm_after);
  const auto second = resolver.observe_probe(id(3), false, "timeout");
  EXPECT_TRUE(second.changed);
  EXPECT_FALSE(resolver.capable());
  EXPECT_EQ(second.next_probe, 10min);
  EXPECT_EQ(resolver.state().consecutive_failures, 2u);
  EXPECT_EQ(resolver.state().last_probe_error, "timeout");
  const auto back = resolver.observe_probe(id(2), true, {});
  EXPECT_TRUE(back.changed);
  EXPECT_TRUE(resolver.capable());
  EXPECT_EQ(back.next_probe, 1h);
  EXPECT_EQ(resolver.state().consecutive_failures, 0u);
}

TEST(DialBack, RequestAndReplyEncodeAsProtocol23) {
  const auto request = encode_dial_back_request({"10.0.0.2", 7437});
  net::Writer expected;
  expected.string("10.0.0.2");
  expected.u16(7437);
  EXPECT_EQ(request, expected.data());
  const auto decoded = decode_dial_back_request(request);
  EXPECT_EQ(decoded.host, "10.0.0.2");
  EXPECT_EQ(decoded.port, 7437);
  const auto reply = encode_dial_back_reply(false, "refused");
  const auto [reachable, error] = decode_dial_back_reply(reply);
  EXPECT_FALSE(reachable);
  EXPECT_EQ(error, "refused");
}

// One probe per asking peer per interval, so the probe cannot be used to
// make this node hammer an address; a request without an address is
// refused.
TEST(DialBack, IsRateLimitedPerAskingPeer) {
  test::SteppedTime time;
  std::vector<net::Endpoint> probed;
  DialBackResponder responder(
      10s,
      [&](const net::Endpoint& endpoint, const identity::NodeId&) {
        probed.push_back(endpoint);
        return std::string();
      },
      &time, std::make_shared<status::NullSink>());
  const auto request = encode_dial_back_request({"10.0.0.2", 7437});
  const auto first = responder.answer(id(2), request);
  ASSERT_EQ(first.outcome(), net::Handled::Outcome::processed);
  EXPECT_EQ(decode_dial_back_reply(first.reply().payload).first, true);
  EXPECT_EQ(responder.answer(id(2), request).outcome(), net::Handled::Outcome::failed);
  EXPECT_EQ(net::refusal_of(responder.answer(id(2), request).reply())->status, 429);
  EXPECT_EQ(responder.answer(id(3), request).outcome(), net::Handled::Outcome::processed);
  time.advance(10s);
  EXPECT_EQ(responder.answer(id(2), request).outcome(), net::Handled::Outcome::processed);
  EXPECT_EQ(probed.size(), 3u);
  EXPECT_EQ(net::refusal_of(responder.answer(id(4), encode_dial_back_request({"", 0})).reply())->status, 400);
}

TEST(DialBack, NeedsALog) {
  test::SteppedTime time;
  const auto probe = [](const net::Endpoint&, const identity::NodeId&) { return std::string(); };
  EXPECT_THROW(DialBackResponder(10s, probe, &time, nullptr), std::invalid_argument);
}

// A gateway that does what a test says.
struct FakeGateway : Gateway {
  bool found = true;
  bool usable = true;
  std::string lan = "192.168.1.10";
  std::string wan = "203.0.113.5";
  std::optional<Mapping> existing;
  bool add_ok = true;
  int deletes = 0;
  int delete_code = 0;
  bool private_wan = false;
  std::optional<Session> discover(std::chrono::milliseconds, std::string& error) override {
    if (!found) {
      error = "no IGD";
      return std::nullopt;
    }
    return Session{usable, lan, wan, 1, private_wan};
  }
  // The gateway says it made the mapping and then does not show it.
  bool forgets = false;
  std::optional<Mapping> mapping(uint16_t) override { return forgets ? std::nullopt : existing; }
  std::string add(uint16_t, uint16_t internal, const std::string& client, const std::string& description, uint32_t) override {
    if (!add_ok) return "refused";
    existing = Mapping{client, internal, description};
    return {};
  }
  int remove(uint16_t) override {
    ++deletes;
    if (delete_code == 0) existing.reset();
    return delete_code;
  }
};

ConnectivityConfig upnp_on() {
  ConnectivityConfig config;
  config.upnp.enabled = true;
  return config;
}

TEST(PublicConnectivity, NeedsALog) {
  EXPECT_THROW(PublicConnectivity({}, id(1), {"10.0.0.1", 7437}, nullptr, nullptr, nullptr, &real_wall, nullptr), std::invalid_argument);
}

// Status reads what is known: a probe in progress, however slow, delays no one.
TEST(PublicConnectivity, StatusNeverWaitsOnAProbe) {
  test::Gate gate;
  ConnectivityConfig config;
  config.check.enabled = true;
  PublicConnectivity connectivity(
      config, id(1), {"10.0.0.1", 7437}, nullptr, nullptr,
      [&](const net::Endpoint&, std::chrono::milliseconds, std::string&) {
        gate.enter_and_wait();
        return true;
      },
      &real_wall, std::make_shared<status::NullSink>());
  std::thread prober([&] { (void)connectivity.refresh(true, true); });
  ASSERT_TRUE(gate.wait_for_entries(1));
  auto read = std::async(std::launch::async, [&] { return connectivity.status(); });
  EXPECT_EQ(read.wait_for(std::chrono::seconds(10)), std::future_status::ready);
  gate.open();
  prober.join();
}

TEST(PublicConnectivity, WhatItFindsIsJournalled) {
  const contract::SystemWallClock wall;
  auto log = std::make_shared<test::RecordingSink>();
  auto gateway = std::make_shared<FakeGateway>();
  {
    auto config = upnp_on();
    config.check.enabled = true;
    PublicConnectivity connectivity(
        config, id(1), {"10.0.0.1", 7437}, gateway, nullptr,
        [](const net::Endpoint&, std::chrono::milliseconds, std::string& error) {
          error = "refused";
          return false;
        },
        &wall, log);
    (void)connectivity.refresh(true);
    EXPECT_EQ(log->count(status::LogLevel::info, "UPnP port mapping active gateway_external=203.0.113.5:7437 internal="), 1u);
    EXPECT_EQ(
        log->count(
            status::LogLevel::warn,
            "connectivity self probe failed endpoint=203.0.113.5:7437 external_reachability=unknown reason=\"refused\" (NAT loopback may be unavailable)"),
        1u);
  }
  EXPECT_EQ(log->count(status::LogLevel::debug, "UPnP port mapping removed external_port=7437"), 1u);
}

TEST(PublicConnectivity, AnExternalIpIsJournalled) {
  const contract::SystemWallClock wall;
  auto log = std::make_shared<test::RecordingSink>();
  ConnectivityConfig config;
  config.external_ip.enabled = true;
  PublicConnectivity found(
      config, id(1), {"10.0.0.1", 7437}, nullptr, [](std::chrono::milliseconds, AddressFamily) { return std::string("198.51.100.1"); }, nullptr, &wall, log);
  (void)found.refresh(false);
  EXPECT_EQ(log->count(status::LogLevel::info, "external IP discovered source=lookup address=198.51.100.1"), 1u);
  PublicConnectivity failing(
      config, id(1), {"10.0.0.1", 7437}, nullptr, [](std::chrono::milliseconds, AddressFamily) -> std::string { throw std::runtime_error("no answer"); },
      nullptr, &wall, log);
  (void)failing.refresh(false);
  EXPECT_EQ(log->count(status::LogLevel::warn, "no answer"), 1u);
}

// The peers' view (0.16.0, design section 4): what a majority of the direct public peers saw this
// node's fresh dial come from. The lookup, a classical relaxation, runs only when no peer can say.
namespace {

ConnectivityConfig peers_on() {
  ConnectivityConfig config;
  config.external_ip.enabled = true;
  config.external_ip.family = AddressFamily::v4;
  return config;
}

PeerView seen(std::vector<PeerSighting> sightings) {
  return [sightings](std::chrono::milliseconds) { return std::optional<std::vector<PeerSighting>>(sightings); };
}

struct CountingLookup {
  std::shared_ptr<int> calls = std::make_shared<int>(0);
  ExternalIpLookup lookup() const {
    return [calls = calls](std::chrono::milliseconds, AddressFamily) {
      ++*calls;
      return std::string("192.0.2.200");
    };
  }
};

}  // namespace

TEST(PublicConnectivity, ThePeersViewIsTakenAndNothingIsLookedUp) {
  const CountingLookup lookup;
  auto log = std::make_shared<test::RecordingSink>();
  PublicConnectivity connectivity(peers_on(), id(1), {"10.0.0.1", 7437}, nullptr, lookup.lookup(), nullptr, &real_wall, log,
                                  seen({{id(2), "198.51.100.7", {}}, {id(3), "198.51.100.7", {}}}));
  const auto status = connectivity.refresh(false);
  EXPECT_EQ(*lookup.calls, 0);
  EXPECT_EQ(status.external_ip.lookups, 0u);
  EXPECT_EQ(status.external_ip.source, "peers");
  EXPECT_EQ(status.external_ip.peers_asked, 2u);
  EXPECT_EQ(status.external_ip.peers_answered, 2u);
  EXPECT_EQ(status.external_ip.address, "198.51.100.7");
  ASSERT_TRUE(status.external_ip.v4);
  EXPECT_EQ(status.external_ip.v4->address, "198.51.100.7");
  EXPECT_EQ(status.advertised.host, "198.51.100.7");
  EXPECT_EQ(status.advertised.port, 7437);
  EXPECT_EQ(status.advertised_source, "peers");
  EXPECT_EQ(log->count(status::LogLevel::info, "external IP discovered source=peers address=198.51.100.7 peers_agreeing=2 peers_answered=2"), 1u);
}

TEST(PublicConnectivity, TheAddressAMajorityOfPeersSawIsTaken) {
  const CountingLookup lookup;
  PublicConnectivity connectivity(peers_on(), id(1), {"10.0.0.1", 7437}, nullptr, lookup.lookup(), nullptr, &real_wall, std::make_shared<status::NullSink>(),
                                  seen({{id(2), "198.51.100.7", {}}, {id(3), "198.51.100.9", {}}, {id(4), "198.51.100.7", {}}}));
  const auto status = connectivity.refresh(false);
  EXPECT_EQ(status.external_ip.address, "198.51.100.7");
  EXPECT_EQ(status.external_ip.error_code, "");
  EXPECT_EQ(*lookup.calls, 0);
}

// Two capable peers that disagree: no address rather than a guess, and no lookup either, as the
// peers could answer. The status names the disagreement.
TEST(PublicConnectivity, PeersThatDisagreeGiveNoAddress) {
  const CountingLookup lookup;
  auto log = std::make_shared<test::RecordingSink>();
  PublicConnectivity connectivity(peers_on(), id(1), {"10.0.0.1", 7437}, nullptr, lookup.lookup(), nullptr, &real_wall, log,
                                  seen({{id(2), "198.51.100.7", {}}, {id(3), "198.51.100.9", {}}, {id(4), {}, "refused"}}));
  const auto status = connectivity.refresh(false);
  EXPECT_EQ(*lookup.calls, 0);
  EXPECT_EQ(status.external_ip.lookups, 0u);
  EXPECT_TRUE(status.external_ip.attempted);
  EXPECT_EQ(status.external_ip.address, "");
  EXPECT_EQ(status.external_ip.source, "");
  EXPECT_EQ(status.external_ip.error_code, "peers_disagree");
  EXPECT_EQ(status.external_ip.error, "no address held by a majority of the peers that answered: 198.51.100.7 (1), 198.51.100.9 (1)");
  EXPECT_EQ(status.external_ip.peers_asked, 3u);
  EXPECT_EQ(status.external_ip.peers_answered, 2u);
  EXPECT_EQ(status.advertised.host, "10.0.0.1");
  EXPECT_EQ(status.advertised_source, "configured");
  EXPECT_EQ(log->count(status::LogLevel::warn, "no address held by a majority of the peers that answered: 198.51.100.7 (1), 198.51.100.9 (1)"), 1u);
}

// A peer whose dial failed has no view: the one that answered is the majority of those that did.
TEST(PublicConnectivity, APeerThatCouldNotBeReachedIsNotCounted) {
  const CountingLookup lookup;
  PublicConnectivity connectivity(peers_on(), id(1), {"10.0.0.1", 7437}, nullptr, lookup.lookup(), nullptr, &real_wall, std::make_shared<status::NullSink>(),
                                  seen({{id(2), {}, "timed out"}, {id(3), "198.51.100.9", {}}}));
  const auto status = connectivity.refresh(false);
  EXPECT_EQ(status.external_ip.address, "198.51.100.9");
  EXPECT_EQ(status.external_ip.peers_asked, 2u);
  EXPECT_EQ(status.external_ip.peers_answered, 1u);
  EXPECT_EQ(*lookup.calls, 0);
}

// No capable peer (a lone node, or every peer behind a NAT or unreachable): the lookup runs, and
// each one is counted for the status, so an operator sees when its relaxation can be refused.
TEST(PublicConnectivity, WithNoCapablePeerTheLookupRunsAndIsCounted) {
  const CountingLookup lookup;
  auto log = std::make_shared<test::RecordingSink>();
  PublicConnectivity lone(peers_on(), id(1), {"10.0.0.1", 7437}, nullptr, lookup.lookup(), nullptr, &real_wall, log, seen({}));
  auto status = lone.refresh(false);
  EXPECT_EQ(*lookup.calls, 1);
  EXPECT_EQ(status.external_ip.lookups, 1u);
  EXPECT_EQ(status.external_ip.source, "lookup");
  EXPECT_EQ(status.external_ip.peers_asked, 0u);
  EXPECT_EQ(status.external_ip.address, "192.0.2.200");
  EXPECT_EQ(status.advertised_source, "external_ip");
  EXPECT_EQ(log->count(status::LogLevel::info, "external IP discovered source=lookup address=192.0.2.200"), 1u);
  EXPECT_EQ(lone.refresh(false).external_ip.lookups, 2u);

  const CountingLookup unreached_lookup;
  PublicConnectivity unreached(peers_on(), id(1), {"10.0.0.1", 7437}, nullptr, unreached_lookup.lookup(), nullptr, &real_wall,
                               std::make_shared<status::NullSink>(), seen({{id(2), {}, "refused"}}));
  status = unreached.refresh(false);
  EXPECT_EQ(*unreached_lookup.calls, 1);
  EXPECT_EQ(status.external_ip.peers_asked, 1u);
  EXPECT_EQ(status.external_ip.peers_answered, 0u);
  EXPECT_EQ(status.external_ip.source, "lookup");
}

// Without a peer view (none built), the lookup runs as before, and is counted.
TEST(PublicConnectivity, WithoutAPeerViewTheLookupRuns) {
  const CountingLookup lookup;
  PublicConnectivity connectivity(peers_on(), id(1), {"10.0.0.1", 7437}, nullptr, lookup.lookup(), nullptr, &real_wall, std::make_shared<status::NullSink>());
  const auto status = connectivity.refresh(false);
  EXPECT_EQ(*lookup.calls, 1);
  EXPECT_EQ(status.external_ip.lookups, 1u);
  EXPECT_EQ(status.external_ip.source, "lookup");
}

// A view not known yet (a node still joining) takes nothing and looks nothing up: a node is not
// lone because its peers have not been heard from.
TEST(PublicConnectivity, AViewNotKnownYetTakesNothingAndLooksNothingUp) {
  const CountingLookup lookup;
  PublicConnectivity connectivity(peers_on(), id(1), {"10.0.0.1", 7437}, nullptr, lookup.lookup(), nullptr, &real_wall, std::make_shared<status::NullSink>(),
                                  [](std::chrono::milliseconds) { return std::optional<std::vector<PeerSighting>>(); });
  const auto status = connectivity.refresh(false);
  EXPECT_EQ(*lookup.calls, 0);
  EXPECT_EQ(status.external_ip.lookups, 0u);
  EXPECT_EQ(status.external_ip.error_code, "peers_pending");
  EXPECT_EQ(status.external_ip.address, "");
  EXPECT_EQ(status.advertised_source, "configured");
}

// The view is asked within the lookup's timeout, and an IPv6 address the peers saw is taken as one.
TEST(PublicConnectivity, ThePeersAreAskedWithinTheTimeoutAndAnIpv6ViewIsKept) {
  auto config = peers_on();
  config.external_ip.family = AddressFamily::any;
  config.external_ip.timeout = std::chrono::milliseconds(1234);
  auto asked = std::make_shared<std::chrono::milliseconds>(0);
  PublicConnectivity connectivity(config, id(1), {"10.0.0.1", 7437}, nullptr, nullptr, nullptr, &real_wall, std::make_shared<status::NullSink>(),
                                  [asked](std::chrono::milliseconds timeout) {
                                    *asked = timeout;
                                    return std::optional<std::vector<PeerSighting>>({{id(2), "2001:db8::7", {}}});
                                  });
  const auto status = connectivity.refresh(false);
  EXPECT_EQ(*asked, std::chrono::milliseconds(1234));
  EXPECT_EQ(status.external_ip.address, "2001:db8::7");
  ASSERT_TRUE(status.external_ip.v6);
  EXPECT_EQ(status.external_ip.v6->address, "2001:db8::7");
  EXPECT_FALSE(status.external_ip.v4);
}

// A sighting that is not an address is not a view: it counts as unanswered.
TEST(PublicConnectivity, ASightingThatIsNotAnAddressIsNotCounted) {
  const CountingLookup lookup;
  PublicConnectivity connectivity(peers_on(), id(1), {"10.0.0.1", 7437}, nullptr, lookup.lookup(), nullptr, &real_wall, std::make_shared<status::NullSink>(),
                                  seen({{id(2), "not-an-address", {}}}));
  const auto status = connectivity.refresh(false);
  EXPECT_EQ(status.external_ip.peers_answered, 0u);
  EXPECT_EQ(status.external_ip.source, "lookup");
  EXPECT_EQ(*lookup.calls, 1);
}

// A mapping whose gateway's WAN address is private (carrier-grade NAT): the peers' view is
// advertised with the mapped port.
TEST(PublicConnectivity, BehindAPrivateWanThePeersViewIsAdvertisedWithTheMappedPort) {
  auto gateway = std::make_shared<FakeGateway>();
  gateway->private_wan = true;
  gateway->wan = "100.64.0.5";
  auto config = peers_on();
  config.upnp.enabled = true;
  config.upnp.external_port = 9000;
  PublicConnectivity connectivity(config, id(1), {"10.0.0.1", 7437}, gateway, nullptr, nullptr, &real_wall, std::make_shared<status::NullSink>(),
                                  seen({{id(2), "198.51.100.7", {}}}));
  const auto status = connectivity.refresh(false);
  EXPECT_EQ(status.advertised.host, "198.51.100.7");
  EXPECT_EQ(status.advertised.port, 9000);
  EXPECT_EQ(status.advertised_source, "upnp+peers");
}

// A mapping made, verified and owned: the gateway's address is advertised;
// removed on exit because this node made it.
TEST(PublicConnectivity, AdvertisesAMappingItMadeAndRemovesItOnExit) {
  auto gateway = std::make_shared<FakeGateway>();
  {
    PublicConnectivity connectivity(upnp_on(), id(1), {"10.0.0.1", 7437}, gateway, nullptr, nullptr, &real_wall, std::make_shared<status::NullSink>());
    const auto status = connectivity.refresh(false);
    EXPECT_TRUE(status.upnp.mapping_active);
    EXPECT_TRUE(status.upnp.mapping_owned);
    EXPECT_EQ(status.advertised.host, "203.0.113.5");
    EXPECT_EQ(status.advertised_source, "upnp");
  }
  EXPECT_EQ(gateway->deletes, 1);
}

TEST(PublicConnectivity, NamesWhyAMappingIsNotThere) {
  auto gateway = std::make_shared<FakeGateway>();
  gateway->existing = Gateway::Mapping{"192.168.1.99", 7437, {}};
  PublicConnectivity elsewhere(upnp_on(), id(1), {"10.0.0.1", 7437}, gateway, nullptr, nullptr, &real_wall, std::make_shared<status::NullSink>());
  auto status = elsewhere.refresh(false);
  EXPECT_EQ(status.upnp.error_code, "port_mapped_elsewhere");
  EXPECT_EQ(status.advertised_source, "configured");
  gateway->existing.reset();
  gateway->usable = false;
  EXPECT_EQ(elsewhere.refresh(false).upnp.error_code, "igd_not_connected");
  gateway->found = false;
  EXPECT_EQ(elsewhere.refresh(false).upnp.error_code, "discovery_failed");
  gateway->found = true;
  gateway->usable = true;
  gateway->add_ok = false;
  EXPECT_EQ(elsewhere.refresh(false).upnp.error_code, "add_mapping_failed");
}

// The description is the caller's, and a mapping this node made to another of its addresses is
// replaced only when asked (0.13.0, the audit); another's is never touched.
TEST(PublicConnectivity, ItsOwnStaleMappingIsReplacedOnlyWhenAsked) {
  auto gateway = std::make_shared<FakeGateway>();
  auto config = upnp_on();
  config.upnp.description = "lugh-node 7437";
  gateway->existing = Gateway::Mapping{"192.168.1.99", 7437, "lugh-node 7437"};
  PublicConnectivity left(config, id(1), {"10.0.0.1", 7437}, gateway, nullptr, nullptr, &real_wall, std::make_shared<status::NullSink>());
  EXPECT_EQ(left.refresh(false).upnp.error_code, "port_mapped_elsewhere");
  EXPECT_EQ(gateway->deletes, 0);
  config.upnp.replace_own = true;
  {
    PublicConnectivity replaced(config, id(1), {"10.0.0.1", 7437}, gateway, nullptr, nullptr, &real_wall, std::make_shared<status::NullSink>());
    const auto status = replaced.refresh(false);
    EXPECT_TRUE(status.upnp.mapping_active) << status.upnp.error;
    ASSERT_TRUE(gateway->existing);
    EXPECT_EQ(gateway->existing->internal_client, "192.168.1.10");
    EXPECT_EQ(gateway->existing->description, "lugh-node 7437");
  }
  gateway->existing = Gateway::Mapping{"192.168.1.99", 7437, "someone else"};
  const auto deletes = gateway->deletes;
  PublicConnectivity theirs(config, id(1), {"10.0.0.1", 7437}, gateway, nullptr, nullptr, &real_wall, std::make_shared<status::NullSink>());
  EXPECT_EQ(theirs.refresh(false).upnp.error_code, "port_mapped_elsewhere");
  EXPECT_EQ(gateway->deletes, deletes);
}

// Without a usable mapping, the external address comes from the lookup.
TEST(PublicConnectivity, FallsBackToTheExternalAddress) {
  ConnectivityConfig config;
  config.external_ip.enabled = true;
  PublicConnectivity found(
      config, id(1), {"10.0.0.1", 7437}, nullptr, [](std::chrono::milliseconds, AddressFamily) { return std::string("198.51.100.7"); }, nullptr, &real_wall,
      std::make_shared<status::NullSink>());
  auto status = found.refresh(false);
  EXPECT_EQ(status.advertised.host, "198.51.100.7");
  EXPECT_EQ(status.advertised.port, 7437);
  EXPECT_EQ(status.advertised_source, "external_ip");
  PublicConnectivity failing(
      config, id(1), {"10.0.0.1", 7437}, nullptr, [](std::chrono::milliseconds, AddressFamily) -> std::string { throw std::runtime_error("no route"); },
      nullptr, &real_wall, std::make_shared<status::NullSink>());
  status = failing.refresh(false);
  EXPECT_EQ(status.external_ip.error_code, "lookup_failed");
  EXPECT_EQ(status.advertised_source, "configured");
}

// Each family is looked up apart and kept with when it was seen (0.13.0, Manannan's A and AAAA):
// IPv4 advertised when found, and a family that fails later keeps its last address.
TEST(PublicConnectivity, EachFamilysAddressIsKeptWithWhenItWasSeen) {
  ConnectivityConfig config;
  config.external_ip.enabled = true;
  std::atomic<bool> six_works{true};
  test::SteppedWall wall(1793700000000ull);
  PublicConnectivity both(
      config, id(1), {"10.0.0.1", 7437}, nullptr,
      [&](std::chrono::milliseconds, AddressFamily family) -> std::string {
        if (family == AddressFamily::v4) return "198.51.100.7";
        if (!six_works) throw std::runtime_error("no IPv6 route");
        return "2001:db8::7";
      },
      nullptr, &wall, std::make_shared<status::NullSink>());
  auto status = both.refresh(false);
  EXPECT_EQ(status.advertised.host, "198.51.100.7");
  ASSERT_TRUE(status.external_ip.v4);
  ASSERT_TRUE(status.external_ip.v6);
  EXPECT_EQ(status.external_ip.v4->address, "198.51.100.7");
  EXPECT_EQ(status.external_ip.v6->address, "2001:db8::7");
  EXPECT_EQ(status.external_ip.v6->observed_unix_ms, 1793700000000ull);
  six_works = false;
  wall.advance(std::chrono::seconds(60));
  status = both.refresh(false);
  EXPECT_TRUE(status.external_ip.error_code.empty()) << status.external_ip.error;
  EXPECT_EQ(status.external_ip.v4->observed_unix_ms, 1793700060000ull);
  EXPECT_EQ(status.external_ip.v6->observed_unix_ms, 1793700000000ull);
  // Asked for one family, only it is looked up; an answer of the other family is refused.
  config.external_ip.family = AddressFamily::v6;
  PublicConnectivity six(
      config, id(1), {"10.0.0.1", 7437}, nullptr, [](std::chrono::milliseconds, AddressFamily) { return std::string("198.51.100.7"); }, nullptr, &real_wall,
      std::make_shared<status::NullSink>());
  status = six.refresh(false);
  EXPECT_EQ(status.external_ip.error_code, "lookup_failed");
  EXPECT_FALSE(status.external_ip.v4);
  EXPECT_FALSE(status.external_ip.v6);
}

// The self-probe connects to the advertised endpoint; a disabled check
// says so unless forced.
TEST(PublicConnectivity, TheSelfProbeConnectsToTheAdvertisedEndpoint) {
  boost::asio::io_context io;
  boost::asio::ip::tcp::acceptor listening(io, {boost::asio::ip::address_v4::loopback(), 0});
  const auto port = listening.local_endpoint().port();
  ConnectivityConfig config;
  PublicConnectivity connectivity(config, id(1), {"127.0.0.1", port}, nullptr, nullptr, tcp_self_probe, &real_wall, std::make_shared<status::NullSink>());
  EXPECT_EQ(connectivity.probe(false).self_probe, "disabled");
  EXPECT_EQ(connectivity.probe(true).self_probe, "reachable");
  listening.close();
  const auto closed = connectivity.probe(true);
  EXPECT_EQ(closed.self_probe, "unreachable");
  EXPECT_FALSE(closed.self_probe_error.empty());
}

membership::NodeRecord record(uint8_t n, const std::string& host, uint16_t port, bool capable) {
  membership::NodeRecord out;
  out.id = id(n);
  out.host = host;
  out.port = port;
  out.capabilities = capable ? membership::capability_inbound : 0;
  return out;
}

// A founding node must take inbound connections; and a node that takes none
// whose every bootstrap peer is known to take none could be reached by
// nobody.
TEST(ImpossibleCluster, IsRefusedWithAReason) {
  EXPECT_NO_THROW(refuse_impossible_cluster(Inbound::automatic, {}, {}, id(1)));
  try {
    refuse_impossible_cluster(Inbound::no, {}, {}, id(1));
    FAIL();
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string(error.what()).find("founding node"), std::string::npos);
  }
  const std::vector<net::Endpoint> bootstrap{{"10.0.0.2", 7437}};
  EXPECT_NO_THROW(refuse_impossible_cluster(Inbound::no, bootstrap, {}, id(1)));
  EXPECT_NO_THROW(refuse_impossible_cluster(Inbound::no, bootstrap, {record(2, "10.0.0.2", 7437, true)}, id(1)));
  EXPECT_THROW(refuse_impossible_cluster(Inbound::no, bootstrap, {record(2, "10.0.0.2", 7437, false)}, id(1)), std::runtime_error);
}

// The rest of the connectivity lines, level and words (first cutover, section 5).
TEST(PublicConnectivity, APrivateWanAddressIsWarnedOf) {
  const contract::SystemWallClock wall;
  auto log = std::make_shared<test::RecordingSink>();
  auto gateway = std::make_shared<FakeGateway>();
  gateway->wan = "100.64.0.5";
  gateway->private_wan = true;
  PublicConnectivity connectivity(upnp_on(), id(1), {"10.0.0.1", 7437}, gateway, nullptr, nullptr, &wall, log);
  (void)connectivity.refresh(false);
  EXPECT_EQ(log->count(status::LogLevel::warn, "UPnP gateway WAN address is private address=100.64.0.5 probable_cgnat=true"), 1u);
}

TEST(PublicConnectivity, AMappingThatFailedIsWarnedOfInItsOwnWords) {
  const contract::SystemWallClock wall;
  auto log = std::make_shared<test::RecordingSink>();
  auto gateway = std::make_shared<FakeGateway>();
  gateway->add_ok = false;
  PublicConnectivity connectivity(upnp_on(), id(1), {"10.0.0.1", 7437}, gateway, nullptr, nullptr, &wall, log);
  const auto status = connectivity.refresh(false);
  ASSERT_FALSE(status.upnp.error.empty());
  EXPECT_EQ(log->count(status::LogLevel::warn, status.upnp.error), 1u);
}

TEST(PublicConnectivity, AFailedExternalIpIsWarnedOfInItsOwnWords) {
  const contract::SystemWallClock wall;
  auto log = std::make_shared<test::RecordingSink>();
  ConnectivityConfig config;
  config.external_ip.enabled = true;
  PublicConnectivity connectivity(
      config, id(1), {"10.0.0.1", 7437}, nullptr, [](std::chrono::milliseconds, AddressFamily) -> std::string { throw std::runtime_error("no answer"); },
      nullptr, &wall, log);
  const auto status = connectivity.refresh(false);
  ASSERT_FALSE(status.external_ip.error.empty());
  EXPECT_EQ(log->count(status::LogLevel::warn, status.external_ip.error), 1u);
}

TEST(PublicConnectivity, AReachableSelfProbeIsSaid) {
  const contract::SystemWallClock wall;
  auto log = std::make_shared<test::RecordingSink>();
  ConnectivityConfig config;
  config.check.enabled = true;
  PublicConnectivity connectivity(
      config, id(1), {"10.0.0.1", 7437}, nullptr, nullptr, [](const net::Endpoint&, std::chrono::milliseconds, std::string&) { return true; }, &wall, log);
  (void)connectivity.refresh(true);
  EXPECT_EQ(log->count(status::LogLevel::info, "connectivity self probe reachable endpoint=10.0.0.1:7437 external_verification=unknown"), 1u);
}

TEST(PublicConnectivity, AMappingChangedSinceIsLeftAndSaid) {
  const contract::SystemWallClock wall;
  auto log = std::make_shared<test::RecordingSink>();
  auto gateway = std::make_shared<FakeGateway>();
  {
    PublicConnectivity connectivity(upnp_on(), id(1), {"10.0.0.1", 7437}, gateway, nullptr, nullptr, &wall, log);
    (void)connectivity.refresh(false);
    gateway->existing = Gateway::Mapping{"192.168.1.99", 7437, {}};
  }
  EXPECT_EQ(gateway->deletes, 0);
  EXPECT_EQ(log->count(status::LogLevel::debug, "UPnP owned mapping no longer matches; leaving external_port=7437"), 1u);
}

TEST(PublicConnectivity, ARemovalTheGatewayRefusesIsSaidWithItsCode) {
  const contract::SystemWallClock wall;
  auto log = std::make_shared<test::RecordingSink>();
  auto gateway = std::make_shared<FakeGateway>();
  gateway->delete_code = 714;
  {
    PublicConnectivity connectivity(upnp_on(), id(1), {"10.0.0.1", 7437}, gateway, nullptr, nullptr, &wall, log);
    (void)connectivity.refresh(false);
  }
  EXPECT_EQ(log->count(status::LogLevel::debug, "UPnP port mapping removal failed code=714"), 1u);
  EXPECT_EQ(log->count(status::LogLevel::debug, "UPnP port mapping removed"), 0u);
}

TEST(PublicConnectivity, NamesAMappingThatCouldNotBeVerified) {
  auto gateway = std::make_shared<FakeGateway>();
  gateway->forgets = true;
  PublicConnectivity connectivity(upnp_on(), id(1), {"10.0.0.1", 7437}, gateway, nullptr, nullptr, &real_wall, std::make_shared<status::NullSink>());
  const auto status = connectivity.refresh(false);
  EXPECT_EQ(status.upnp.error_code, "mapping_verification_failed");
  EXPECT_FALSE(status.upnp.mapping_active);
}

TEST(PublicConnectivity, NamesAGatewayItWasBuiltWithout) {
  PublicConnectivity connectivity(upnp_on(), id(1), {"10.0.0.1", 7437}, nullptr, nullptr, nullptr, &real_wall, std::make_shared<status::NullSink>());
  EXPECT_EQ(connectivity.refresh(false).upnp.error_code, "support_not_built");
}

}  // namespace
}  // namespace dannan::reach

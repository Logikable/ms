#include "server/server.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "absl/log/log_entry.h"
#include "absl/log/log_sink.h"
#include "absl/log/log_sink_registry.h"
#include "server/test_server.h"
#include "src/character/character.h"
#include "src/multiplayer/protocol.h"
#include "src/net/socket.h"
#include "src/protos/boss.pb.h"
#include "src/protos/character.pb.h"
#include "src/protos/mob.pb.h"
#include "src/protos/multiplayer.pb.h"

namespace ms {
namespace {

using ::std::chrono::milliseconds;
using ::std::chrono::seconds;

// How long a test waits for the server to respond.
constexpr milliseconds kPatience(2000);

// A test client that sends whole messages and reads replies without
// blocking.
class TestClient {
 public:
  bool Open(int port) {
    std::optional<Socket> socket = Connect("127.0.0.1", port, kPatience);
    if (!socket.has_value()) {
      return false;
    }
    socket_ = std::move(*socket);
    return true;
  }

  // Opens a connection as the browser game does: a WebSocket carrying the
  // same frames.
  bool OpenWebSocket(int port) {
    if (!Open(port)) {
      return false;
    }
    websocket_ = true;
    std::string request =
        "GET / HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Protocol: binary\r\nSec-WebSocket-Version: 13\r\n\r\n";
    WriteAll(request);
    return true;
  }

  void Send(const ClientMessage& message) {
    std::string stream;
    ASSERT_TRUE(Encode(message, stream));
    if (!websocket_) {
      WriteAll(stream);
      return;
    }
    // Split in two frames, masked, as a browser may send it.
    const size_t half = stream.size() / 2;
    WriteAll(MaskedFrame(stream.substr(0, half), /*first=*/true,
                         /*fin=*/false) +
             MaskedFrame(stream.substr(half), /*first=*/false, /*fin=*/true));
  }

  void SayHello(const std::string& name, const std::string& account_id = "",
                const std::string& token = "",
                int version = kMultiplayerVersion) {
    ClientMessage message;
    message.mutable_hello()->set_protocol_version(version);
    message.mutable_hello()->set_token(token);
    message.mutable_hello()->mutable_player()->set_account_id(account_id);
    message.mutable_hello()->mutable_player()->set_name(name);
    Send(message);
  }

  // Reads the next complete message, if one has arrived.
  bool Take(ServerMessage& message) {
    IoStatus status = Read(socket_, websocket_ ? wire_ : incoming_);
    if (status == IoStatus::kClosed) {
      closed_ = true;
    }
    if (websocket_) {
      Unwrap();
    }
    return Decode(incoming_, message) == DecodeStatus::kOk;
  }

  // What the server answered the WebSocket request with.
  const std::string& handshake_reply() const {
    return handshake_reply_;
  }

  bool closed() const {
    return closed_;
  }

 private:
  void WriteAll(std::string bytes) {
    while (!bytes.empty()) {
      ASSERT_NE(Write(socket_, bytes), IoStatus::kError);
    }
  }

  static std::string MaskedFrame(const std::string& payload, bool first,
                                 bool fin) {
    const unsigned char mask[4] = {0x12, 0x34, 0x56, 0x78};
    std::string frame;
    frame += static_cast<char>((fin ? 0x80 : 0) | (first ? 0x2 : 0x0));
    if (payload.size() < 126) {
      frame += static_cast<char>(0x80 | payload.size());
    } else {
      frame += static_cast<char>(0x80 | 126);
      frame += static_cast<char>(payload.size() >> 8);
      frame += static_cast<char>(payload.size() & 0xFF);
    }
    frame.append(reinterpret_cast<const char*>(mask), 4);
    for (size_t i = 0; i < payload.size(); ++i) {
      frame += static_cast<char>(payload[i] ^ mask[i % 4]);
    }
    return frame;
  }

  // Moves the handshake reply out of the wire, then the payload of every
  // whole server frame (never masked) into `incoming_`.
  void Unwrap() {
    if (handshake_reply_.empty()) {
      size_t end = wire_.find("\r\n\r\n");
      if (end == std::string::npos) {
        return;
      }
      handshake_reply_ = wire_.substr(0, end + 4);
      wire_.erase(0, end + 4);
    }
    while (wire_.size() >= 2) {
      size_t length = static_cast<unsigned char>(wire_[1]) & 0x7F;
      size_t header = 2;
      if (length == 126) {
        if (wire_.size() < 4) {
          return;
        }
        length = (static_cast<unsigned char>(wire_[2]) << 8) |
                 static_cast<unsigned char>(wire_[3]);
        header = 4;
      } else if (length == 127) {
        if (wire_.size() < 10) {
          return;
        }
        length = 0;
        for (size_t i = 2; i < 10; ++i) {
          length = (length << 8) | static_cast<unsigned char>(wire_[i]);
        }
        header = 10;
      }
      if (wire_.size() < header + length) {
        return;
      }
      incoming_ += wire_.substr(header, length);
      wire_.erase(0, header + length);
    }
  }

  Socket socket_;
  bool websocket_ = false;
  std::string wire_;
  std::string handshake_reply_;
  std::string incoming_;
  std::string outgoing_;
  bool closed_ = false;
};

// The test boss: one 1000 HP mob and three player spots.
constexpr int64_t kMobHp = 1000;

std::map<std::string, Boss> Bosses() {
  std::map<std::string, Boss> bosses;
  Boss& zakum = bosses["zakum"];
  zakum.set_name("Zakum");
  BossDifficulty* normal = zakum.add_difficulties();
  normal->set_name("Normal");
  normal->set_time_limit_seconds(300);
  BossPhase* phase = normal->add_phases();
  Spawn* spawn = phase->add_spawns();
  spawn->set_mob("zakum");
  spawn->add_spots()->set_x(1);
  for (int i = 0; i < 3; ++i) {
    phase->add_player_spots()->set_x(i);
  }
  return bosses;
}

std::map<std::string, Mob> Mobs() {
  std::map<std::string, Mob> mobs;
  mobs["zakum"].set_name("Zakum");
  mobs["zakum"].set_max_hp(kMobHp);
  return mobs;
}

// A player update with a level, plus a sheet so tests can check that the
// roster strips it.
ClientMessage UpdateMessage(const std::string& name, int level) {
  ClientMessage message;
  PlayerInfo* player = message.mutable_update_player()->mutable_player();
  player->set_name(name);
  player->set_level(level);
  player->mutable_sheet()->set_level(level);
  return message;
}

// The message a client sends to request a trade.
ClientMessage TradeMessage(const std::string& account_id) {
  ClientMessage message;
  message.mutable_request_trade()->set_account_id(account_id);
  return message;
}

// The message a client sends when it opens the Inspect screen.
ClientMessage WatchMessage(const std::string& account_id) {
  ClientMessage message;
  message.mutable_watch_player()->set_account_id(account_id);
  return message;
}

// The message a client sends to create a party.
ClientMessage CreatePartyMessage() {
  ClientMessage message;
  message.mutable_create_party();
  return message;
}

// Collects the server's log lines so a test can check them.
class LogSpy : public absl::LogSink {
 public:
  LogSpy() {
    absl::AddLogSink(this);
  }
  ~LogSpy() override {
    absl::RemoveLogSink(this);
  }

  void Send(const absl::LogEntry& entry) override {
    lines_ += std::string(entry.text_message());
    lines_ += '\n';
  }

  bool Saw(const std::string& text) const {
    return lines_.find(text) != std::string::npos;
  }

 private:
  std::string lines_;
};

class ServerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(StartSockets());
    std::optional<Socket> listener = Listen(0);
    ASSERT_TRUE(listener.has_value());
    port_ = LocalPort(*listener);
    server_ = std::make_unique<Server>(std::move(*listener), bosses_, mobs_, 7);
  }

  // Steps the server until `ready` returns true. Returns false on timeout.
  bool StepUntil(const std::function<bool()>& ready) {
    std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + kPatience;
    while (std::chrono::steady_clock::now() < deadline) {
      server_->Step(now_, milliseconds(5));
      if (ready()) {
        return true;
      }
    }
    return false;
  }

  // Steps the server until `client` has a message, and returns it.
  ServerMessage Await(TestClient& client) {
    ServerMessage message;
    EXPECT_TRUE(StepUntil([&]() { return client.Take(message); }));
    return message;
  }

  // Steps the server until `client` has a message of `kind`, skipping
  // others.
  ServerMessage AwaitKind(TestClient& client, ServerMessage::KindCase kind) {
    ServerMessage message;
    EXPECT_TRUE(StepUntil(
        [&]() { return client.Take(message) && message.kind_case() == kind; }));
    return message;
  }

  // Returns a welcomed client that has already read its initial party list,
  // so the next list it gets reflects a change.
  std::unique_ptr<TestClient> Greeted(const std::string& name,
                                      Welcome* welcome) {
    std::unique_ptr<TestClient> client = std::make_unique<TestClient>();
    EXPECT_TRUE(client->Open(port_));
    client->SayHello(name);
    *welcome = AwaitKind(*client, ServerMessage::kWelcome).welcome();
    AwaitKind(*client, ServerMessage::kPartyList);
    return client;
  }

  std::map<std::string, Boss> bosses_ = Bosses();
  std::map<std::string, Mob> mobs_ = Mobs();
  int port_ = 0;
  std::unique_ptr<Server> server_;
  // The time passed to the server's Step. Tests move it forward as needed.
  std::chrono::steady_clock::time_point now_ = std::chrono::steady_clock::now();
};

TEST_F(ServerTest, WelcomesANewPlayer) {
  Welcome welcome;
  std::unique_ptr<TestClient> client = Greeted("Dagger", &welcome);

  EXPECT_FALSE(welcome.account_id().empty());
  EXPECT_FALSE(welcome.token().empty());
  EXPECT_EQ(server_->player_count(), 1);
}

// The browser game's connection: the same messages inside a WebSocket, on the
// same port.
TEST_F(ServerTest, WelcomesABrowserPlayerBesideADesktopOne) {
  Welcome desktop_welcome;
  std::unique_ptr<TestClient> desktop = Greeted("Dagger", &desktop_welcome);
  TestClient browser;
  ASSERT_TRUE(browser.OpenWebSocket(port_));
  browser.SayHello("Bow");
  Welcome welcome = AwaitKind(browser, ServerMessage::kWelcome).welcome();

  EXPECT_NE(browser.handshake_reply().find("101 Switching Protocols"),
            std::string::npos);
  EXPECT_FALSE(welcome.account_id().empty());
  EXPECT_NE(welcome.account_id(), desktop_welcome.account_id());
  EXPECT_EQ(server_->player_count(), 2);
}

TEST_F(ServerTest, DrainingTellsABrowserPlayerInsideItsWebSocket) {
  TestClient browser;
  ASSERT_TRUE(browser.OpenWebSocket(port_));
  browser.SayHello("Bow");
  AwaitKind(browser, ServerMessage::kWelcome);
  server_->Drain();
  ServerMessage rejected = AwaitKind(browser, ServerMessage::kRejected);
  EXPECT_EQ(rejected.rejected().reason(), Rejected::REASON_MAINTENANCE);
  EXPECT_TRUE(StepUntil([&]() { return server_->drained(); }));
}

// A request for a page isn't a game, and gets no session.
TEST_F(ServerTest, ClosesAnHttpRequestThatIsntAWebSocket) {
  std::optional<Socket> socket = Connect("127.0.0.1", port_, kPatience);
  ASSERT_TRUE(socket.has_value());
  std::string request = "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n";
  while (!request.empty()) {
    ASSERT_NE(Write(*socket, request), IoStatus::kError);
  }
  std::string ignored;
  EXPECT_TRUE(
      StepUntil([&]() { return Read(*socket, ignored) == IoStatus::kClosed; }));
}

TEST_F(ServerTest, KnowsAPlayerComingBack) {
  Welcome welcome;
  std::unique_ptr<TestClient> first = Greeted("Dagger", &welcome);
  first.reset();
  ASSERT_TRUE(StepUntil([&]() { return server_->player_count() == 0; }));

  TestClient second;
  ASSERT_TRUE(second.Open(port_));
  second.SayHello("Dagger", welcome.account_id(), welcome.token());
  ServerMessage message = Await(second);
  ASSERT_EQ(message.kind_case(), ServerMessage::kWelcome);
  EXPECT_EQ(message.welcome().account_id(), welcome.account_id());
}

TEST_F(ServerTest, AdoptsAnAccountItHasNeverSeen) {
  // Every client does this after the server restarts.
  TestClient client;
  ASSERT_TRUE(client.Open(port_));
  client.SayHello("Dagger", "0123456789abcdef", "an-old-token");

  ServerMessage message = Await(client);
  ASSERT_EQ(message.kind_case(), ServerMessage::kWelcome);
  EXPECT_EQ(message.welcome().account_id(), "0123456789abcdef");
  EXPECT_EQ(message.welcome().token(), "an-old-token");
}

TEST_F(ServerTest, RefusesTheWrongTokenForAKnownAccount) {
  Welcome welcome;
  std::unique_ptr<TestClient> first = Greeted("Dagger", &welcome);

  TestClient impostor;
  ASSERT_TRUE(impostor.Open(port_));
  impostor.SayHello("Dagger", welcome.account_id(), "not-the-token");

  ServerMessage message = Await(impostor);
  ASSERT_EQ(message.kind_case(), ServerMessage::kRejected);
  EXPECT_EQ(message.rejected().reason(), Rejected::REASON_BAD_CREDENTIALS);
  EXPECT_EQ(server_->player_count(), 1);
}

TEST_F(ServerTest, TurnsAwayASecondSessionOnTheSameAccount) {
  Welcome welcome;
  std::unique_ptr<TestClient> first = Greeted("Dagger", &welcome);

  TestClient second;
  ASSERT_TRUE(second.Open(port_));
  second.SayHello("Wand", welcome.account_id(), welcome.token());

  ServerMessage message = Await(second);
  ASSERT_EQ(message.kind_case(), ServerMessage::kRejected);
  EXPECT_EQ(message.rejected().reason(), Rejected::REASON_BAD_CREDENTIALS);
  EXPECT_EQ(server_->player_count(), 1);
}

TEST_F(ServerTest, TurnsAwayAnotherBuild) {
  LogSpy log;
  TestClient client;
  ASSERT_TRUE(client.Open(port_));
  client.SayHello("Dagger", "", "", OtherStamp());

  ServerMessage message = Await(client);
  ASSERT_EQ(message.kind_case(), ServerMessage::kRejected);
  EXPECT_EQ(message.rejected().reason(), Rejected::REASON_UPDATE_REQUIRED);
  EXPECT_EQ(message.rejected().server_protocol_version(), kMultiplayerVersion);
  EXPECT_FALSE(message.rejected().message().empty());

  // The server also closes the connection, and the one line it logs names
  // who it was.
  EXPECT_TRUE(StepUntil([&]() { return server_->session_count() == 0; }));
  EXPECT_TRUE(log.Saw("Dagger"));
  EXPECT_TRUE(log.Saw("from 127.0.0.1 on desktop turned away: another build"));
  EXPECT_FALSE(log.Saw("closed before hello"));
}

// The retired desktop game sent small version numbers. It words a mismatch
// itself and retries; a "malformed" rejection is the one it shows as sent and
// gives up on.
TEST_F(ServerTest, SendsTheDesktopGameToTheWeb) {
  TestClient client;
  ASSERT_TRUE(client.Open(port_));
  client.SayHello("Dagger", "", "", 7);

  ServerMessage message = Await(client);
  ASSERT_EQ(message.kind_case(), ServerMessage::kRejected);
  EXPECT_EQ(message.rejected().reason(), Rejected::REASON_MALFORMED);
  EXPECT_NE(message.rejected().message().find("desktop"), std::string::npos);
}

// A stale pre-stamp browser tab (protocol 1..8 over WebSocket) must be told to
// reload rather than told that the desktop game is retired.
TEST_F(ServerTest, TellsPreStampBrowserToReload) {
  TestClient client;
  ASSERT_TRUE(client.OpenWebSocket(port_));
  client.SayHello("Dagger", "", "", 8);

  ServerMessage message = Await(client);
  ASSERT_EQ(message.kind_case(), ServerMessage::kRejected);
  EXPECT_EQ(message.rejected().reason(), Rejected::REASON_MALFORMED);
  EXPECT_NE(message.rejected().message().find("Reload"), std::string::npos);
  EXPECT_EQ(message.rejected().message().find("desktop"), std::string::npos);
}

TEST_F(ServerTest, WantsHelloFirst) {
  TestClient client;
  ASSERT_TRUE(client.Open(port_));
  ClientMessage ping;
  ping.mutable_ping();
  client.Send(ping);

  ServerMessage message = Await(client);
  ASSERT_EQ(message.kind_case(), ServerMessage::kRejected);
  EXPECT_EQ(message.rejected().reason(), Rejected::REASON_MALFORMED);
}

TEST_F(ServerTest, AnswersAHeartbeat) {
  Welcome welcome;
  std::unique_ptr<TestClient> client = Greeted("Dagger", &welcome);

  ClientMessage ping;
  ping.mutable_ping();
  client->Send(ping);
  EXPECT_EQ(AwaitKind(*client, ServerMessage::kPong).kind_case(),
            ServerMessage::kPong);
}

TEST_F(ServerTest, DropsASessionThatGoesQuiet) {
  Welcome welcome;
  std::unique_ptr<TestClient> client = Greeted("Dagger", &welcome);
  ASSERT_EQ(server_->session_count(), 1);

  now_ += kSessionTimeout + seconds(1);
  EXPECT_TRUE(StepUntil([&]() { return server_->session_count() == 0; }));
}

TEST_F(ServerTest, DropsAConnectionThatNeverSpoke) {
  TestClient client;
  ASSERT_TRUE(client.Open(port_));
  ASSERT_TRUE(StepUntil([&]() { return server_->session_count() == 1; }));

  // Only the timeout can end a connection that never sends anything.
  now_ += kSessionTimeout + seconds(1);
  EXPECT_TRUE(StepUntil([&]() { return server_->session_count() == 0; }));
}

TEST_F(ServerTest, SendsEveryoneAwayWhenDraining) {
  Welcome welcome;
  std::unique_ptr<TestClient> client = Greeted("Dagger", &welcome);

  server_->Drain();
  ServerMessage message = AwaitKind(*client, ServerMessage::kRejected);
  EXPECT_EQ(message.rejected().reason(), Rejected::REASON_MAINTENANCE);
  EXPECT_TRUE(StepUntil([&]() { return server_->drained(); }));

  // New connections are refused while draining.
  TestClient late;
  EXPECT_FALSE(late.Open(port_));
}

TEST_F(ServerTest, ShowsTheListToAPlayerArriving) {
  TestClient client;
  ASSERT_TRUE(client.Open(port_));
  client.SayHello("Dagger");

  // The party list follows the welcome, so a new player sees the lobby
  // without asking.
  AwaitKind(client, ServerMessage::kWelcome);
  ServerMessage listing = AwaitKind(client, ServerMessage::kPartyList);
  EXPECT_EQ(listing.party_list().parties_size(), 0);
}

TEST_F(ServerTest, ListsEveryoneOnlineWithoutTheirSheets) {
  Welcome first_welcome;
  std::unique_ptr<TestClient> first = Greeted("Dagger", &first_welcome);
  first->Send(UpdateMessage("Dagger", 150));
  Welcome second_welcome;
  std::unique_ptr<TestClient> second = Greeted("Wand", &second_welcome);

  // The roster sent when the second player arrived.
  ServerMessage message = AwaitKind(*second, ServerMessage::kOnlinePlayers);
  ASSERT_EQ(message.online_players().players_size(), 2);
  const PlayerInfo& listed = message.online_players().players(0);
  EXPECT_EQ(listed.account_id(), first_welcome.account_id());
  EXPECT_EQ(listed.name(), "Dagger");
  EXPECT_EQ(listed.level(), 150);
  // The roster only shows name and level, so sheets are left out to keep it
  // small.
  EXPECT_FALSE(listed.has_sheet());
  EXPECT_EQ(message.online_players().players(1).name(), "Wand");
}

TEST_F(ServerTest, TakesAPlayerOffTheRosterWhenTheyGo) {
  Welcome first_welcome;
  std::unique_ptr<TestClient> first = Greeted("Dagger", &first_welcome);
  Welcome second_welcome;
  std::unique_ptr<TestClient> second = Greeted("Wand", &second_welcome);
  second.reset();
  // Skip the rosters sent on arrival and wait for the one sent on leaving.
  ServerMessage message;
  ASSERT_TRUE(StepUntil([&]() {
    return first->Take(message) &&
           message.kind_case() == ServerMessage::kOnlinePlayers &&
           message.online_players().players_size() == 1;
  }));
  EXPECT_EQ(message.online_players().players(0).name(), "Dagger");
}

TEST_F(ServerTest, SendsAWatchedPlayersSheetAndKeepsItFresh) {
  Welcome reader_welcome;
  std::unique_ptr<TestClient> reader = Greeted("Dagger", &reader_welcome);
  Welcome read_welcome;
  std::unique_ptr<TestClient> read = Greeted("Wand", &read_welcome);
  read->Send(UpdateMessage("Wand", 120));

  reader->Send(WatchMessage(read_welcome.account_id()));
  ServerMessage message = AwaitKind(*reader, ServerMessage::kPlayerSheet);
  EXPECT_EQ(message.player_sheet().player().account_id(),
            read_welcome.account_id());

  // A change to the watched character sends the sheet again, keeping the
  // Inspect screen current.
  read->Send(UpdateMessage("Wand", 121));
  EXPECT_TRUE(StepUntil([&]() {
    return reader->Take(message) &&
           message.kind_case() == ServerMessage::kPlayerSheet &&
           message.player_sheet().player().sheet().level() == 121;
  }));
}

TEST_F(ServerTest, SendsNoSheetOnceTheWatchIsOver) {
  Welcome reader_welcome;
  std::unique_ptr<TestClient> reader = Greeted("Dagger", &reader_welcome);
  Welcome read_welcome;
  std::unique_ptr<TestClient> read = Greeted("Wand", &read_welcome);
  reader->Send(WatchMessage(read_welcome.account_id()));
  AwaitKind(*reader, ServerMessage::kPlayerSheet);

  reader->Send(WatchMessage(""));
  // A level change also updates the roster, which gives the test a message
  // to wait for after any sheet a live watch would send.
  read->Send(UpdateMessage("Wand", 133));
  ServerMessage message = AwaitKind(*reader, ServerMessage::kOnlinePlayers);
  EXPECT_EQ(message.online_players().players(1).level(), 133);
}

TEST_F(ServerTest, PutsAPartyInFrontOfEverybody) {
  Welcome first_welcome;
  std::unique_ptr<TestClient> first = Greeted("Dagger", &first_welcome);
  Welcome second_welcome;
  std::unique_ptr<TestClient> second = Greeted("Wand", &second_welcome);

  first->Send(CreatePartyMessage());
  ServerMessage state = AwaitKind(*first, ServerMessage::kPartyState);
  ASSERT_EQ(state.party_state().party().members_size(), 1);
  EXPECT_EQ(state.party_state().party().members(0).player().name(), "Dagger");
  std::string party_id = state.party_state().party().id();

  ServerMessage listing = AwaitKind(*second, ServerMessage::kPartyList);
  ASSERT_EQ(listing.party_list().parties_size(), 1);
  EXPECT_EQ(listing.party_list().parties(0).id(), party_id);

  ClientMessage join;
  join.mutable_join_party()->set_party_id(party_id);
  second->Send(join);
  ServerMessage joined = AwaitKind(*second, ServerMessage::kPartyState);
  EXPECT_EQ(joined.party_state().party().members_size(), 2);
  // The party's creator is updated too.
  ServerMessage changed = AwaitKind(*first, ServerMessage::kPartyState);
  EXPECT_EQ(changed.party_state().party().members_size(), 2);
}

// Every player action is logged with who did it, whether or not the lobby
// allowed it.
TEST_F(ServerTest, LogsEveryAction) {
  LogSpy log;
  Welcome leader_welcome;
  std::unique_ptr<TestClient> leader = Greeted("Dagger", &leader_welcome);
  Welcome member_welcome;
  std::unique_ptr<TestClient> member = Greeted("Wand", &member_welcome);

  leader->Send(CreatePartyMessage());
  ServerMessage state = AwaitKind(*leader, ServerMessage::kPartyState);
  std::string party_id = state.party_state().party().id();

  ClientMessage join;
  join.mutable_join_party()->set_party_id(party_id);
  member->Send(join);
  AwaitKind(*member, ServerMessage::kPartyState);

  ClientMessage ready;
  ready.mutable_set_ready()->set_ready(true);
  member->Send(ready);
  AwaitKind(*member, ServerMessage::kPartyState);

  // Members cannot kick, so this is refused and logged as refused.
  ClientMessage kick;
  kick.mutable_kick_member()->set_account_id(leader_welcome.account_id());
  member->Send(kick);
  AwaitKind(*member, ServerMessage::kRefused);

  EXPECT_TRUE(log.Saw("arrived at level 0 from 127.0.0.1 on desktop"));
  EXPECT_TRUE(log.Saw("Dagger (" + leader_welcome.account_id() + ")"));
  EXPECT_TRUE(log.Saw("creates a party"));
  EXPECT_TRUE(log.Saw("joins party " + party_id));
  EXPECT_TRUE(log.Saw("is ready"));
  EXPECT_TRUE(log.Saw("kicks " + leader_welcome.account_id() + ": refused"));

  member.reset();
  EXPECT_TRUE(StepUntil([&]() {
    return log.Saw("Wand (" + member_welcome.account_id() + ") disconnected");
  }));
}

TEST_F(ServerTest, LogsWhatAnUpdateChanged) {
  LogSpy log;
  Welcome welcome;
  std::unique_ptr<TestClient> client = Greeted("Dagger", &welcome);

  ClientMessage renamed;
  PlayerInfo* player = renamed.mutable_update_player()->mutable_player();
  player->set_name("Blade");
  client->Send(renamed);
  EXPECT_TRUE(StepUntil([&]() {
    return log.Saw("Dagger (" + welcome.account_id() + ") is now named Blade");
  }));

  ClientMessage advanced;
  player = advanced.mutable_update_player()->mutable_player();
  player->set_name("Blade");
  player->set_level(60);
  player->set_job(JOB_ADVANCEMENT_CRUSADER);
  client->Send(advanced);
  EXPECT_TRUE(StepUntil(
      [&]() { return log.Saw("is now level 60 and advances to Crusader"); }));
}

TEST_F(ServerTest, RefusesAFightItCannotRun) {
  Welcome welcome;
  std::unique_ptr<TestClient> client = Greeted("Dagger", &welcome);
  client->Send(CreatePartyMessage());
  AwaitKind(*client, ServerMessage::kPartyState);

  ClientMessage start;
  start.mutable_start_fight()->set_boss_key("balrog");
  client->Send(start);

  ServerMessage refused = AwaitKind(*client, ServerMessage::kRefused);
  EXPECT_EQ(refused.refused().reason(), Refused::REASON_UNKNOWN_BOSS);
  EXPECT_FALSE(refused.refused().message().empty());
}

TEST_F(ServerTest, AsksAPlayerToTrade) {
  Welcome mine;
  Welcome theirs;
  std::unique_ptr<TestClient> asker = Greeted("Dagger", &mine);
  std::unique_ptr<TestClient> asked = Greeted("Wand", &theirs);

  asker->Send(TradeMessage(theirs.account_id()));

  // The requester gets a trade state. The invited player only gets a
  // notification until they request back.
  TradeState state =
      AwaitKind(*asker, ServerMessage::kTradeState).trade_state();
  EXPECT_FALSE(state.id().empty());
  EXPECT_EQ(state.partner_account_id(), theirs.account_id());
  EXPECT_EQ(state.partner_name(), "Wand");
  EXPECT_FALSE(state.partner_joined());

  Notification box =
      AwaitKind(*asked, ServerMessage::kNotification).notification();
  ASSERT_EQ(box.lines_size(), 2);
  EXPECT_EQ(box.lines(0), "Trade request from");
  EXPECT_EQ(box.lines(1), "Dagger");
}

TEST_F(ServerTest, OpensTheTradeWhenBothAsk) {
  Welcome mine;
  Welcome theirs;
  std::unique_ptr<TestClient> asker = Greeted("Dagger", &mine);
  std::unique_ptr<TestClient> asked = Greeted("Wand", &theirs);

  asker->Send(TradeMessage(theirs.account_id()));
  AwaitKind(*asker, ServerMessage::kTradeState);
  asked->Send(TradeMessage(mine.account_id()));

  EXPECT_TRUE(AwaitKind(*asked, ServerMessage::kTradeState)
                  .trade_state()
                  .partner_joined());
  EXPECT_TRUE(AwaitKind(*asker, ServerMessage::kTradeState)
                  .trade_state()
                  .partner_joined());

  // An offer shows up on the other side as theirs.
  ClientMessage offer;
  offer.mutable_set_trade_offer()->mutable_offer()->set_meso(5000);
  offer.mutable_set_trade_offer()->mutable_offer()->set_spell_traces(30);
  asker->Send(offer);

  TradeState state =
      AwaitKind(*asked, ServerMessage::kTradeState).trade_state();
  EXPECT_EQ(state.theirs().meso(), 5000);
  EXPECT_EQ(state.theirs().spell_traces(), 30);
  EXPECT_EQ(state.mine().meso(), 0);
}

TEST_F(ServerTest, PaysOutATradeBothSidesConfirm) {
  Welcome mine;
  Welcome theirs;
  std::unique_ptr<TestClient> asker = Greeted("Dagger", &mine);
  std::unique_ptr<TestClient> asked = Greeted("Wand", &theirs);
  asker->Send(TradeMessage(theirs.account_id()));
  AwaitKind(*asker, ServerMessage::kTradeState);
  asked->Send(TradeMessage(mine.account_id()));
  AwaitKind(*asker, ServerMessage::kTradeState);

  ClientMessage offer;
  TradeOffer* put_up = offer.mutable_set_trade_offer()->mutable_offer();
  put_up->set_meso(5000);
  put_up->add_equips()->set_equip_name("Fafnir Mace");
  asker->Send(offer);
  AwaitKind(*asked, ServerMessage::kTradeState);

  ClientMessage accept;
  accept.mutable_accept_trade()->set_accepted(true);
  asker->Send(accept);
  asked->Send(accept);
  AwaitKind(*asker, ServerMessage::kTradeState);

  ClientMessage confirm;
  confirm.mutable_confirm_trade()->set_confirmed(true);
  asker->Send(confirm);
  asked->Send(confirm);

  // Each side receives what the other offered, and the trade ends.
  TradeOffer paid = AwaitKind(*asked, ServerMessage::kTradeCompleted)
                        .trade_completed()
                        .received();
  EXPECT_EQ(paid.meso(), 5000);
  ASSERT_EQ(paid.equips_size(), 1);
  EXPECT_EQ(paid.equips(0).equip_name(), "Fafnir Mace");
  EXPECT_EQ(AwaitKind(*asker, ServerMessage::kTradeCompleted)
                .trade_completed()
                .received()
                .meso(),
            0);
}

TEST_F(ServerTest, RefusesATradeItCannotOpen) {
  Welcome mine;
  Welcome theirs;
  Welcome third;
  std::unique_ptr<TestClient> asker = Greeted("Dagger", &mine);
  std::unique_ptr<TestClient> asked = Greeted("Wand", &theirs);
  std::unique_ptr<TestClient> latecomer = Greeted("Bow", &third);

  asker->Send(TradeMessage(theirs.account_id()));
  AwaitKind(*asker, ServerMessage::kTradeState);
  latecomer->Send(TradeMessage(theirs.account_id()));

  ServerMessage refused = AwaitKind(*latecomer, ServerMessage::kRefused);
  EXPECT_EQ(refused.refused().reason(), Refused::REASON_BUSY);
  EXPECT_EQ(refused.refused().message(), "They're currently busy.");

  // Trading with an unknown account is refused.
  latecomer->Send(TradeMessage("0123456789abcdef"));
  EXPECT_EQ(AwaitKind(*latecomer, ServerMessage::kRefused).refused().reason(),
            Refused::REASON_PLAYER_GONE);
}

TEST_F(ServerTest, ADisconnectEndsTheTrade) {
  Welcome mine;
  Welcome theirs;
  std::unique_ptr<TestClient> asker = Greeted("Dagger", &mine);
  std::unique_ptr<TestClient> asked = Greeted("Wand", &theirs);
  asker->Send(TradeMessage(theirs.account_id()));
  AwaitKind(*asker, ServerMessage::kTradeState);
  asked->Send(TradeMessage(mine.account_id()));
  AwaitKind(*asker, ServerMessage::kTradeState);

  asked.reset();

  EXPECT_TRUE(
      AwaitKind(*asker, ServerMessage::kTradeState).trade_state().id().empty());
}

TEST_F(ServerTest, AFightEndsATrade) {
  Welcome leader;
  Welcome member;
  Welcome outsider;
  std::unique_ptr<TestClient> leading = Greeted("Dagger", &leader);
  std::unique_ptr<TestClient> joining = Greeted("Wand", &member);
  std::unique_ptr<TestClient> trading = Greeted("Bow", &outsider);

  leading->Send(CreatePartyMessage());
  std::string party_id = AwaitKind(*leading, ServerMessage::kPartyState)
                             .party_state()
                             .party()
                             .id();
  ClientMessage join;
  join.mutable_join_party()->set_party_id(party_id);
  joining->Send(join);
  AwaitKind(*joining, ServerMessage::kPartyState);
  ClientMessage ready;
  ready.mutable_set_ready()->set_ready(true);
  joining->Send(ready);
  AwaitKind(*joining, ServerMessage::kPartyState);

  trading->Send(TradeMessage(member.account_id()));
  AwaitKind(*trading, ServerMessage::kTradeState);
  joining->Send(TradeMessage(outsider.account_id()));
  AwaitKind(*trading, ServerMessage::kTradeState);

  ClientMessage start;
  start.mutable_start_fight()->set_boss_key("zakum");
  leading->Send(start);

  EXPECT_TRUE(AwaitKind(*trading, ServerMessage::kTradeState)
                  .trade_state()
                  .id()
                  .empty());
}

// A party of two that has just started a fight.
class FightTest : public ServerTest {
 protected:
  void SetUp() override {
    ServerTest::SetUp();
    leader_ = Greeted("Dagger", &leader_welcome_);
    member_ = Greeted("Wand", &member_welcome_);
    leader_->Send(CreatePartyMessage());
    std::string party_id = AwaitKind(*leader_, ServerMessage::kPartyState)
                               .party_state()
                               .party()
                               .id();
    ClientMessage join;
    join.mutable_join_party()->set_party_id(party_id);
    member_->Send(join);
    AwaitKind(*member_, ServerMessage::kPartyState);
    ClientMessage ready;
    ready.mutable_set_ready()->set_ready(true);
    member_->Send(ready);
    AwaitKind(*member_, ServerMessage::kPartyState);

    ClientMessage start;
    start.mutable_start_fight()->set_boss_key("zakum");
    leader_->Send(start);
  }

  // Steps the server while advancing its clock, since fights run on time
  // rather than socket activity. The pass limit keeps the clock short of the
  // session timeout.
  bool TickUntil(const std::function<bool()>& ready) {
    for (int pass = 0; pass < 400; ++pass) {
      now_ += milliseconds(20);
      server_->Step(now_, milliseconds(1));
      if (ready()) {
        return true;
      }
    }
    return false;
  }

  // Returns the next fight state for `client` that `ready` accepts.
  FightState AwaitFight(TestClient& client,
                        const std::function<bool(const FightState&)>& ready) {
    FightState found;
    ServerMessage message;
    EXPECT_TRUE(TickUntil([&]() {
      if (!client.Take(message) ||
          message.kind_case() != ServerMessage::kFightState ||
          !ready(message.fight_state())) {
        return false;
      }
      found = message.fight_state();
      return true;
    }));
    return found;
  }

  // Returns the next fight state for `client`.
  FightState AwaitFight(TestClient& client) {
    return AwaitFight(client, [](const FightState&) { return true; });
  }

  FightEnded AwaitEnd(TestClient& client) {
    FightEnded found;
    ServerMessage message;
    EXPECT_TRUE(TickUntil([&]() {
      if (!client.Take(message) ||
          message.kind_case() != ServerMessage::kFightEnded) {
        return false;
      }
      found = message.fight_ended();
      return true;
    }));
    return found;
  }

  // A fight report dealing `damage` to the fight's one mob.
  ClientMessage Landed(int64_t damage) {
    ClientMessage message;
    FightUpdate* update = message.mutable_fight_update();
    update->set_attack_name("Blizzard");
    update->set_attack_fraction(0.25);
    FightDamage* line = update->add_lines();
    line->set_damage(damage);
    return message;
  }

  // Waits until both clients see the fight past its countdown.
  void CountIn() {
    AwaitFight(*leader_, [](const FightState& state) {
      return state.stage() == FightState::FIGHTING;
    });
    AwaitFight(*member_, [](const FightState& state) {
      return state.stage() == FightState::FIGHTING;
    });
  }

  Welcome leader_welcome_;
  Welcome member_welcome_;
  std::unique_ptr<TestClient> leader_;
  std::unique_ptr<TestClient> member_;
};

TEST_F(FightTest, EveryoneIsToldTheFightHasBegun) {
  FightState state = AwaitFight(*member_);

  EXPECT_EQ(state.boss_key(), "zakum");
  ASSERT_EQ(state.hp_fractions_size(), 1);
  EXPECT_EQ(state.hp_fractions(0), 1.0);
  ASSERT_EQ(state.players_size(), 2);
  // Each player gets their own spot, in party order.
  EXPECT_EQ(state.players(0).spot(), 0);
  EXPECT_EQ(state.players(1).spot(), 1);
  EXPECT_TRUE(state.players(0).present());
  EXPECT_EQ(server_->fight_count(), 1);
}

TEST_F(FightTest, WhatOnePlayerLandsTheOtherWatches) {
  CountIn();
  leader_->Send(Landed(250));

  FightState state = AwaitFight(*member_, [](const FightState& drawn) {
    return drawn.players_size() > 0 && drawn.players(0).lines_size() > 0;
  });
  EXPECT_EQ(state.hp_fractions(0), 0.75);
  EXPECT_EQ(state.players(0).lines(0).damage(), 250);
  EXPECT_EQ(state.players(0).attack_name(), "Blizzard");

  // Damage lines are sent once, not on every later broadcast.
  state = AwaitFight(*member_);
  EXPECT_EQ(state.players(0).lines_size(), 0);
  EXPECT_EQ(state.hp_fractions(0), 0.75);
}

TEST_F(FightTest, AClearEndsTheFightAndGivesThePartyBack) {
  LogSpy log;
  CountIn();
  leader_->Send(Landed(kMobHp / 2));
  member_->Send(Landed(kMobHp / 2));

  FightEnded ended = AwaitEnd(*leader_);
  EXPECT_EQ(ended.outcome(), FightEnded::CLEARED);
  // Both started the fight, so rewards are split two ways.
  EXPECT_EQ(ended.share_count(), 2);
  AwaitEnd(*member_);
  EXPECT_EQ(server_->fight_count(), 0);
  EXPECT_TRUE(log.Saw(" in 0:0"));

  // The party is listed again, and nobody is still ready.
  ServerMessage listed = AwaitKind(*leader_, ServerMessage::kPartyList);
  ASSERT_EQ(listed.party_list().parties_size(), 1);
  ASSERT_EQ(listed.party_list().parties(0).members_size(), 2);
  for (const PartyMember& member : listed.party_list().parties(0).members()) {
    EXPECT_FALSE(member.ready());
  }
}

TEST_F(FightTest, TheLastClientOutAbandonsTheFight) {
  CountIn();
  member_.reset();
  EXPECT_TRUE(TickUntil([&]() { return server_->player_count() == 1; }));
  EXPECT_EQ(server_->fight_count(), 1);

  leader_.reset();
  EXPECT_TRUE(TickUntil([&]() { return server_->fight_count() == 0; }));
}

TEST_F(ServerTest, TellsAPlayerTheyWereRemoved) {
  Welcome leader_welcome;
  std::unique_ptr<TestClient> leader = Greeted("Dagger", &leader_welcome);
  Welcome member_welcome;
  std::unique_ptr<TestClient> member = Greeted("Wand", &member_welcome);

  leader->Send(CreatePartyMessage());
  ServerMessage made = AwaitKind(*leader, ServerMessage::kPartyState);
  ClientMessage join;
  join.mutable_join_party()->set_party_id(made.party_state().party().id());
  member->Send(join);
  AwaitKind(*member, ServerMessage::kPartyState);

  ClientMessage kick;
  kick.mutable_kick_member()->set_account_id(member_welcome.account_id());
  leader->Send(kick);

  // The state shows they are in no party, and the event says why.
  ServerMessage state = AwaitKind(*member, ServerMessage::kPartyState);
  EXPECT_TRUE(state.party_state().party().id().empty());
  ServerMessage event = AwaitKind(*member, ServerMessage::kPartyEvent);
  EXPECT_EQ(event.party_event().kind(), PartyEvent::KICKED);
  EXPECT_FALSE(event.party_event().message().empty());
}

TEST_F(ServerTest, CutsALongNameDown) {
  const std::string kTooLong(kMaxUsernameLength + 8, 'x');
  TestClient client;
  ASSERT_TRUE(client.Open(port_));
  client.SayHello(kTooLong);
  ASSERT_EQ(AwaitKind(client, ServerMessage::kWelcome).kind_case(),
            ServerMessage::kWelcome);

  client.Send(CreatePartyMessage());
  ServerMessage state = AwaitKind(client, ServerMessage::kPartyState);
  ASSERT_EQ(state.party_state().party().members_size(), 1);
  EXPECT_EQ(state.party_state().party().members(0).player().name(),
            kTooLong.substr(0, kMaxUsernameLength));
}

TEST_F(ServerTest, TakesAPartyWithThePlayerWhoLeft) {
  Welcome first_welcome;
  std::unique_ptr<TestClient> first = Greeted("Dagger", &first_welcome);
  Welcome second_welcome;
  std::unique_ptr<TestClient> second = Greeted("Wand", &second_welcome);

  first->Send(CreatePartyMessage());
  ASSERT_EQ(
      AwaitKind(*second, ServerMessage::kPartyList).party_list().parties_size(),
      1);

  first.reset();
  ServerMessage listing = AwaitKind(*second, ServerMessage::kPartyList);
  EXPECT_EQ(listing.party_list().parties_size(), 0);
}

// A leader and a member in one party, for the seat a reload keeps.
class SeatTest : public ServerTest {
 protected:
  void SetUp() override {
    ServerTest::SetUp();
    leader_ = Greeted("Dagger", &leader_welcome_);
    member_ = Greeted("Wand", &member_welcome_);
    leader_->Send(CreatePartyMessage());
    party_ = AwaitKind(*leader_, ServerMessage::kPartyState)
                 .party_state()
                 .party()
                 .id();
    ClientMessage join;
    join.mutable_join_party()->set_party_id(party_);
    member_->Send(join);
    AwaitParty(*leader_, 2);
  }

  // Waits for a party of `size` on `client`.
  Party AwaitParty(TestClient& client, int size) {
    Party party;
    EXPECT_TRUE(StepUntil([&]() {
      ServerMessage message;
      if (!client.Take(message) || !message.has_party_state()) {
        return false;
      }
      party = message.party_state().party();
      return party.members_size() == size;
    }));
    return party;
  }

  // Has `client` announce a reload and drop its connection.
  void Reload(std::unique_ptr<TestClient>& client) {
    ClientMessage hold;
    hold.mutable_hold_seat();
    client->Send(hold);
    // The pong shows the server has read both.
    ClientMessage ping;
    ping.mutable_ping();
    client->Send(ping);
    AwaitKind(*client, ServerMessage::kPong);
    int before = server_->session_count();
    client.reset();
    EXPECT_TRUE(StepUntil([&]() { return server_->session_count() < before; }));
  }

  std::unique_ptr<TestClient> Return(const std::string& name,
                                     const Welcome& welcome) {
    std::unique_ptr<TestClient> client = std::make_unique<TestClient>();
    EXPECT_TRUE(client->Open(port_));
    client->SayHello(name, welcome.account_id(), welcome.token());
    return client;
  }

  Welcome leader_welcome_;
  Welcome member_welcome_;
  std::unique_ptr<TestClient> leader_;
  std::unique_ptr<TestClient> member_;
  std::string party_;
};

TEST_F(SeatTest, AReloadingLeaderComesBackToTheirParty) {
  Reload(leader_);
  leader_ = Return("Dagger", leader_welcome_);
  Party party = AwaitParty(*leader_, 2);
  EXPECT_EQ(party.id(), party_);
  EXPECT_EQ(party.leader_account_id(), leader_welcome_.account_id());
}

TEST_F(SeatTest, NoFightStartsWhileAMemberReloads) {
  Reload(member_);
  ClientMessage start;
  start.mutable_start_fight()->set_boss_key("zakum");
  leader_->Send(start);
  ServerMessage refused = AwaitKind(*leader_, ServerMessage::kRefused);
  EXPECT_NE(refused.refused().message().find("Wand"), std::string::npos);
  EXPECT_EQ(server_->fight_count(), 0);
}

TEST_F(SeatTest, ASeatIsGivenUpAfterAMinute) {
  Reload(member_);
  now_ += std::chrono::seconds(50);
  // Kept from going quiet itself, as a real client's heartbeat does.
  ClientMessage ping;
  ping.mutable_ping();
  leader_->Send(ping);
  AwaitKind(*leader_, ServerMessage::kPong);
  now_ += std::chrono::seconds(11);
  EXPECT_EQ(AwaitParty(*leader_, 1).id(), party_);
}

TEST_F(SeatTest, APlayerRemovedMeanwhileIsTold) {
  Reload(member_);
  ClientMessage kick;
  kick.mutable_kick_member()->set_account_id(member_welcome_.account_id());
  leader_->Send(kick);
  AwaitParty(*leader_, 1);
  member_ = Return("Wand", member_welcome_);
  EXPECT_EQ(
      AwaitKind(*member_, ServerMessage::kPartyEvent).party_event().kind(),
      PartyEvent::KICKED);
}

TEST_F(SeatTest, AnotherCharacterLosesTheSeat) {
  Reload(member_);
  member_ = Return("Bow", member_welcome_);
  AwaitParty(*leader_, 1);
}

TEST_F(SeatTest, AnOrdinaryDropStillLeavesAtOnce) {
  member_.reset();
  AwaitParty(*leader_, 1);
}

}  // namespace
}  // namespace ms

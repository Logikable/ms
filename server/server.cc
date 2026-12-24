#include "server/server.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "server/ids.h"
#include "server/lobby.h"
#include "server/trade.h"
#include "src/character/character.h"
#include "src/character/job_name.h"
#include "src/combat/boss/boss_timing.h"
#include "src/multiplayer/protocol.h"
#include "src/net/proxy_line.h"
#include "src/net/socket.h"
#include "src/net/websocket.h"
#include "src/protos/multiplayer.pb.h"

namespace ms {
namespace {

// Shown to a player whose game version does not match the server's.
constexpr char kUpdateMessage[] =
    "This version of the game cannot play with others. Update it to join.";
// The retired desktop game shows a REASON_MALFORMED message as sent and stops
// retrying, where it would word any mismatch itself and try every 30s. Pre-
// stamp browser tabs (protocol 1..8 over WebSocket) behave the same way, so
// tell them to reload rather than calling them desktop builds.
constexpr char kDesktopRetiredMessage[] =
    "The desktop game is retired. Play at msidle.logikable.com.";
constexpr char kBrowserReloadMessage[] =
    "A new version is out. Reload the page to play with others.";
// How long a reloading player's place in their party is kept. A reload takes
// seconds; a player gone this long isn't coming back on their own.
constexpr std::chrono::seconds kSeatHold(60);
constexpr char kMaintenanceMessage[] = "The server went down.";

// Account ids are short enough to read in logs. Tokens are long enough that
// guessing one is impractical.
constexpr int kAccountIdCharacters = 16;
constexpr int kTokenCharacters = 32;

// Derives seed number `n` from one seed. The lobby, trades and server each
// generate ids, and with the same seed they would produce identical strings,
// which looks like a bug.
unsigned int Stream(unsigned int seed, int n) {
  return seed ^ (0x9e3779b9u * static_cast<unsigned int>(n));
}

// The name shown when a player sends an empty one.
constexpr char kFallbackName[] = "Adventurer";

// Returns `name` cut to the maximum character name length, or the fallback
// if it is empty.
std::string DisplayName(const std::string& name) {
  std::string trimmed = name.substr(0, kMaxUsernameLength);
  return trimmed.empty() ? kFallbackName : trimmed;
}

// Describes a player update's name, level or job change for the log, or
// returns empty. Updates carry the whole sheet, and most other changes are
// too minor to log.
std::string Became(const PlayerInfo& before, const PlayerInfo& after) {
  std::vector<std::string> changes;
  std::string name = DisplayName(after.name());
  if (name != before.name()) {
    changes.push_back(absl::StrCat("is now named ", name));
  }
  if (after.level() != before.level()) {
    changes.push_back(absl::StrCat("is now level ", after.level()));
  }
  if (after.job() != before.job()) {
    changes.push_back(absl::StrCat(
        "advances to ", ShortJobName(JobForAdvancement(after.job()))));
  }
  return absl::StrJoin(changes, " and ");
}

// Converts a running fight's state to its wire value. End states are sent as
// FightEnded instead.
FightState::Stage StageOf(PartyFightState state) {
  switch (state) {
    case PartyFightState::kCountdown:
      return FightState::COUNTDOWN;
    case PartyFightState::kPhaseGap:
      return FightState::PHASE_GAP;
    default:
      return FightState::FIGHTING;
  }
}

FightEnded::Outcome OutcomeOf(PartyFightState state) {
  switch (state) {
    case PartyFightState::kWon:
      return FightEnded::CLEARED;
    case PartyFightState::kTimedOut:
      return FightEnded::TIMED_OUT;
    default:
      return FightEnded::ABANDONED;
  }
}

// Describes a finished fight's outcome for the log.
std::string Became(PartyFightState state) {
  switch (state) {
    case PartyFightState::kWon:
      return "cleared";
    case PartyFightState::kTimedOut:
      return "ran out of time on";
    default:
      return "abandoned";
  }
}

// One line for a fight's end: the boss, how long it took, and each player
// with what they got. "cleared Normal bellona in 4:31: Ana got
// arcane_symbol x3, enduring_vengeance; Bo left".
std::string FightSummary(const PartyFight& fight) {
  const BossDifficulty* difficulty = fight.difficulty();
  std::string line = absl::StrCat(
      Became(fight.state()), " ",
      difficulty == nullptr ? "" : difficulty->name(), " ", fight.boss_key());
  if (difficulty != nullptr) {
    const int seconds = static_cast<int>(difficulty->time_limit_seconds() -
                                         fight.seconds_left());
    absl::StrAppend(&line, " in ", seconds / 60, ":",
                    absl::Dec(seconds % 60, absl::kZeroPad2));
  }
  std::vector<std::string> players;
  for (const FightPlayer& player : fight.players()) {
    if (!player.present) {
      players.push_back(absl::StrCat(player.name, " left"));
      continue;
    }
    std::vector<std::string> drops;
    for (const FightAward& award : player.awards) {
      const std::string& key = award.has_item() ? award.item() : award.equip();
      drops.push_back(award.count() > 1 ? absl::StrCat(key, " x", award.count())
                                        : key);
    }
    players.push_back(drops.empty() ? player.name
                                    : absl::StrCat(player.name, " got ",
                                                   absl::StrJoin(drops, ", ")));
  }
  absl::StrAppend(&line, ": ", absl::StrJoin(players, "; "));
  return line;
}

// Describes a lobby or trade request for the log.
std::string AskedFor(const ClientMessage& message) {
  switch (message.kind_case()) {
    case ClientMessage::kCreateParty:
      return "creates a party";
    case ClientMessage::kJoinParty:
      return absl::StrCat("joins party ", message.join_party().party_id());
    case ClientMessage::kLeaveParty:
      return "leaves the party";
    case ClientMessage::kStartFight:
      return absl::StrCat("starts ", message.start_fight().boss_key(),
                          " difficulty ",
                          message.start_fight().difficulty_index());
    case ClientMessage::kSetReady:
      return message.set_ready().ready() ? "is ready" : "is not ready";
    case ClientMessage::kKickMember:
      return absl::StrCat("kicks ", message.kick_member().account_id());
    case ClientMessage::kPromoteMember:
      return absl::StrCat("promotes ", message.promote_member().account_id());
    case ClientMessage::kRequestTrade:
      return absl::StrCat("asks to trade with ",
                          message.request_trade().account_id());
    case ClientMessage::kSetTradeOffer:
      return absl::StrCat(
          "offers ", message.set_trade_offer().offer().meso(), " meso, ",
          message.set_trade_offer().offer().spell_traces(), " spell traces, ",
          message.set_trade_offer().offer().v_points(), " V Points and ",
          message.set_trade_offer().offer().equips_size() +
              message.set_trade_offer().offer().stacks_size(),
          " items");
    case ClientMessage::kLeaveTrade:
      return "leaves the trade";
    case ClientMessage::kAcceptTrade:
      return message.accept_trade().accepted() ? "accepts the trade"
                                               : "unaccepts the trade";
    case ClientMessage::kConfirmTrade:
      return message.confirm_trade().confirmed() ? "confirms the trade"
                                                 : "cancels the trade";
    default:
      return "sends something unknown";
  }
}

}  // namespace

Server::Server(Socket listener, const std::map<std::string, Boss>& bosses,
               const std::map<std::string, Mob>& mobs, unsigned int seed,
               int protocol_version)
    : listener_(std::move(listener)),
      bosses_(&bosses),
      mobs_(&mobs),
      lobby_(bosses, Stream(seed, 1)),
      trades_(Stream(seed, 2)),
      rng_(seed),
      protocol_version_(protocol_version) {
}

void Server::Step(std::chrono::steady_clock::time_point now,
                  std::chrono::milliseconds timeout) {
  std::vector<PollTarget> targets;
  targets.reserve(sessions_.size() + 1);
  if (listener_.valid()) {
    PollTarget target;
    target.handle = listener_.handle();
    target.want_read = true;
    targets.push_back(target);
  }
  for (const std::unique_ptr<Session>& session : sessions_) {
    PollTarget target;
    target.handle = session->socket.handle();
    target.want_read = !session->closing;
    target.want_write = HasOutput(*session);
    targets.push_back(target);
  }
  Poll(targets, timeout);

  // Step fights before reading, so a report that arrives just as the
  // countdown ends lands in a fight that has started.
  StepFights(now);
  size_t next = 0;
  if (listener_.valid()) {
    if (targets[0].readable) {
      AcceptWaiting(now);
    }
    next = 1;
  }
  // Read only the sessions that were polled. Ones accepted just now have
  // nothing to read yet.
  size_t polled = targets.size() - next;
  for (size_t i = 0; i < polled; ++i) {
    Session& session = *sessions_[i];
    if (targets[next + i].readable || targets[next + i].closed) {
      if (!ReadSession(session, now)) {
        session.socket.Close();
      }
    }
  }
  ExpireSeats(now);
  // Publish before writing, so changes from the reads go out this pass.
  PublishFights(now);
  PublishLobby();
  PublishTrades();
  PublishOnline();
  for (const std::unique_ptr<Session>& session : sessions_) {
    if (session->socket.valid() && HasOutput(*session) &&
        !WriteSession(*session)) {
      session->socket.Close();
    }
  }
  DropFinished(now);
}

void Server::ExpireSeats(std::chrono::steady_clock::time_point now) {
  for (std::map<std::string, SeatHold>::iterator it = seat_holds_.begin();
       it != seat_holds_.end();) {
    if (now < it->second.until) {
      ++it;
      continue;
    }
    if (it->second.gone) {
      LOG(INFO) << it->first << " never came back, and loses their seat";
      lobby_.Disconnect(it->first);
    }
    it = seat_holds_.erase(it);
  }
}

void Server::ResumeSeat(Session& session) {
  if (seat_holds_.erase(session.account_id) == 0) {
    return;
  }
  const Party party = lobby_.StateFor(session.account_id);
  if (party.id().empty()) {
    // Removed while they were away, when there was nobody to tell.
    ServerMessage message;
    message.mutable_party_event()->set_kind(PartyEvent::KICKED);
    message.mutable_party_event()->set_message(
        "You were removed from the party.");
    Send(session, message);
    return;
  }
  for (const PartyMember& member : party.members()) {
    if (member.player().account_id() == session.account_id &&
        member.player().name() != session.player.name()) {
      // Another character, which leaves the party as switching does.
      lobby_.Leave(session.account_id);
      return;
    }
  }
  // Sends everyone the party, the returning player included.
  lobby_.UpdatePlayer(session.player);
}

std::string Server::ReloadingMember(const std::string& account_id) const {
  const Party party = lobby_.StateFor(account_id);
  for (const PartyMember& member : party.members()) {
    if (seat_holds_.count(member.player().account_id()) > 0) {
      return member.player().name();
    }
  }
  return "";
}

void Server::DropFinished(std::chrono::steady_clock::time_point now) {
  for (const std::unique_ptr<Session>& session : sessions_) {
    // Time out every quiet session, including ones that never said hello.
    // Otherwise an idle open socket would hold a session forever.
    if (session->socket.valid() &&
        now - session->last_heard > kSessionTimeout) {
      LOG(INFO) << "Session " << session->id << " went quiet";
      session->socket.Close();
    }
    if (!session->socket.valid() && !session->greeted &&
        !session->farewell_logged) {
      // Says how far a connection that never said hello got, since a browser
      // whose WebSocket fails shows nothing more than "Cannot reach".
      session->farewell_logged = true;
      LOG(INFO) << "Session " << session->id << " from " << session->address
                << " closed before hello: " << WireName(session->wire)
                << (session->handshaken ? ", handshake answered" : "") << ", "
                << session->wire_in.size() << " byte(s) unread";
    }
    if (!session->socket.valid() && !session->account_id.empty()) {
      LOG(INFO) << Describe(*session) << " disconnected";
      online_changed_ = true;
      PartyFight* fight = FightOf(session->account_id);
      if (fight != nullptr) {
        fight->Disconnect(session->account_id);
      }
      std::map<std::string, SeatHold>::iterator hold =
          seat_holds_.find(session->account_id);
      if (hold != seat_holds_.end() && fight == nullptr) {
        hold->second = {now + kSeatHold, /*gone=*/true};
      } else {
        seat_holds_.erase(session->account_id);
        lobby_.Disconnect(session->account_id);
      }
      trades_.Leave(session->account_id);
      session->account_id.clear();
    }
  }
  sessions_.erase(std::remove_if(sessions_.begin(), sessions_.end(),
                                 [](const std::unique_ptr<Session>& session) {
                                   return !session->socket.valid();
                                 }),
                  sessions_.end());
  // Publish after removing sessions, so remaining players see who left.
  PublishLobby();
  PublishTrades();
  PublishOnline();
}

void Server::OpenFight(const std::string& account_id,
                       const StartFight& request) {
  Party party = lobby_.StateFor(account_id);
  std::map<std::string, Boss>::const_iterator boss =
      bosses_->find(request.boss_key());
  if (party.id().empty() || boss == bosses_->end()) {
    return;
  }
  // A unique id per fight, so a client that left one can tell a late state
  // from the party's next fight.
  std::string id = absl::StrCat(party.id(), "-", next_fight_id_++);
  fights_[party.id()] = std::make_unique<PartyFight>(
      std::move(id), request.boss_key(), boss->second,
      request.difficulty_index(), *mobs_, party, request.options());
  // End any trades, since nobody trades during a fight. The leader can start
  // a fight while a member is on the trade screen.
  for (const PartyMember& member : party.members()) {
    trades_.Leave(member.player().account_id());
  }
  // Send the first state now rather than on the next broadcast. It is how
  // clients learn the fight has started.
  PublishFight(*fights_[party.id()]);
}

PartyFight* Server::FightOf(const std::string& account_id) {
  std::string party_id = lobby_.StateFor(account_id).id();
  if (party_id.empty()) {
    return nullptr;
  }
  std::map<std::string, std::unique_ptr<PartyFight>>::iterator found =
      fights_.find(party_id);
  return found == fights_.end() ? nullptr : found->second.get();
}

void Server::HandleFightUpdate(Session& session, const FightUpdate& update) {
  PartyFight* fight = FightOf(session.account_id);
  if (fight != nullptr) {
    fight->Report(session.account_id, update);
  }
}

void Server::StepFights(std::chrono::steady_clock::time_point now) {
  double dt = std::chrono::duration<double>(now - stepped_at_).count();
  // The first pass has no previous pass to measure from.
  if (stepped_at_ == std::chrono::steady_clock::time_point()) {
    dt = 0.0;
  }
  stepped_at_ = now;
  for (std::pair<const std::string, std::unique_ptr<PartyFight>>& entry :
       fights_) {
    entry.second->Advance(dt);
  }
}

void Server::PublishFights(std::chrono::steady_clock::time_point now) {
  bool beat = now >= publish_fights_at_;
  if (beat) {
    publish_fights_at_ = now + kFightPublishInterval;
  }
  std::vector<std::string> finished;
  for (std::pair<const std::string, std::unique_ptr<PartyFight>>& entry :
       fights_) {
    if (beat) {
      PublishFight(*entry.second);
    }
    if (entry.second->done()) {
      finished.push_back(entry.first);
    }
  }
  for (const std::string& party_id : finished) {
    CloseFight(party_id, *fights_[party_id]);
    fights_.erase(party_id);
  }
}

void Server::PublishFight(PartyFight& fight) {
  ServerMessage message;
  FightState* state = message.mutable_fight_state();
  state->set_fight_id(fight.id());
  state->set_boss_key(fight.boss_key());
  state->set_difficulty_index(fight.difficulty_index());
  *state->mutable_options() = fight.options();
  state->set_stage(StageOf(fight.state()));
  state->set_phase(fight.phase());
  state->set_seconds_left(fight.seconds_left());
  state->set_countdown_left(fight.countdown_left());
  for (double hp : fight.hp_fractions()) {
    state->add_hp_fractions(hp);
  }
  for (double shield : fight.shields()) {
    state->add_shields(shield);
  }
  for (double left : fight.shields_left()) {
    state->add_shields_left(left);
  }
  for (const GuardState& guard : fight.guards()) {
    state->add_guard_opened_at(guard.opened_at);
  }
  for (double next : fight.guard_next_at()) {
    state->add_guard_next_at(next);
  }
  state->set_placements(fight.placements());
  for (const FightPlayer& player : fight.players()) {
    FightPlayerState* drawn = state->add_players();
    drawn->set_account_id(player.account_id);
    drawn->set_name(player.name);
    drawn->set_spot(player.spot);
    drawn->set_present(player.present);
    drawn->set_attack_name(player.attack_name);
    drawn->set_attack_fraction(player.attack_fraction);
    drawn->set_buff_count(player.buff_count);
    for (const FightDamage& line : player.lines) {
      *drawn->add_lines() = line;
    }
  }
  for (const FightPlayer& player : fight.players()) {
    Session* session = FindSession(player.account_id);
    // Skip players who have left the fight.
    if (player.present && session != nullptr && !session->closing) {
      Send(*session, message);
    }
  }
  fight.TakeLines();
}

void Server::CloseFight(const std::string& party_id, const PartyFight& fight) {
  LOG(INFO) << "Party " << party_id << " " << FightSummary(fight);
  for (const FightPlayer& player : fight.players()) {
    Session* session = FindSession(player.account_id);
    if (!player.present || session == nullptr || session->closing) {
      continue;
    }
    // Build one message per player, since each gets their own drops.
    ServerMessage message;
    FightEnded* ended = message.mutable_fight_ended();
    ended->set_outcome(OutcomeOf(fight.state()));
    ended->set_share_count(fight.share_count());
    for (const FightAward& award : player.awards) {
      *ended->add_awards() = award;
    }
    for (const FightPlayer& dealt : fight.players()) {
      FightBreakdown* breakdown = ended->add_breakdowns();
      breakdown->set_account_id(dealt.account_id);
      breakdown->set_name(dealt.name);
      for (const FightBreakdownRow& row : dealt.breakdown) {
        *breakdown->add_rows() = row;
      }
    }
    Send(*session, message);
  }
  lobby_.FinishFight(party_id);
}

void Server::PublishLobby() {
  for (const std::string& account : lobby_.TakeChanged()) {
    Session* session = FindSession(account);
    if (session == nullptr) {
      continue;
    }
    ServerMessage state;
    *state.mutable_party_state()->mutable_party() = lobby_.StateFor(account);
    Send(*session, state);
  }
  // Send events after states, so a player reads an event against their
  // current party rather than their old one.
  for (const LobbyEvent& event : lobby_.TakeEvents()) {
    Session* session = FindSession(event.account_id);
    if (session == nullptr) {
      continue;
    }
    ServerMessage message;
    *message.mutable_party_event() = event.event;
    Send(*session, message);
  }
  if (!lobby_.TakeListingChanged()) {
    return;
  }
  ServerMessage listing;
  *listing.mutable_party_list() = lobby_.Listed();
  for (const std::unique_ptr<Session>& session : sessions_) {
    if (session->greeted && !session->closing && session->socket.valid()) {
      Send(*session, listing);
    }
  }
}

void Server::PublishOnline() {
  if (!online_changed_) {
    return;
  }
  online_changed_ = false;
  ServerMessage message;
  *message.mutable_online_players() = Roster();
  for (const std::unique_ptr<Session>& session : sessions_) {
    if (session->greeted && !session->closing && session->socket.valid()) {
      Send(*session, message);
    }
  }
}

OnlinePlayers Server::Roster() const {
  OnlinePlayers roster;
  for (const std::unique_ptr<Session>& session : sessions_) {
    if (!session->greeted || session->closing || !session->socket.valid()) {
      continue;
    }
    PlayerInfo* player = roster.add_players();
    *player = session->player;
    // The roster only shows name and level. Clients ask for a full sheet
    // with WatchPlayer.
    player->clear_sheet();
    player->clear_boss_locked_until();
    player->clear_achievements();
    player->clear_achievement_progress();
  }
  return roster;
}

void Server::PublishWatched(const std::string& account_id) {
  Session* watched = FindSession(account_id);
  if (watched == nullptr) {
    return;
  }
  for (const std::unique_ptr<Session>& session : sessions_) {
    if (session->watching != account_id || session->closing ||
        !session->socket.valid()) {
      continue;
    }
    ServerMessage message;
    *message.mutable_player_sheet()->mutable_player() = watched->player;
    Send(*session, message);
  }
}

Server::Session* Server::FindSession(const std::string& account_id) {
  for (const std::unique_ptr<Session>& session : sessions_) {
    if (session->socket.valid() && !session->closing &&
        session->account_id == account_id) {
      return session.get();
    }
  }
  return nullptr;
}

void Server::Drain() {
  if (draining_) {
    return;
  }
  draining_ = true;
  listener_.Close();
  LOG(INFO) << "Draining " << sessions_.size() << " session(s)";
  for (const std::unique_ptr<Session>& session : sessions_) {
    Reject(*session, Rejected::REASON_MAINTENANCE, kMaintenanceMessage);
  }
}

bool Server::drained() const {
  return draining_ && sessions_.empty();
}

int Server::player_count() const {
  int count = 0;
  for (const std::unique_ptr<Session>& session : sessions_) {
    if (session->greeted && !session->closing) {
      ++count;
    }
  }
  return count;
}

void Server::AcceptWaiting(std::chrono::steady_clock::time_point now) {
  while (true) {
    std::optional<Socket> accepted = Accept(listener_);
    if (!accepted.has_value()) {
      return;
    }
    if (static_cast<int>(sessions_.size()) >= kMaxSessions) {
      LOG(WARNING) << "Turning a connection away: the server is full";
      return;
    }
    std::unique_ptr<Session> session = std::make_unique<Session>();
    session->socket = std::move(*accepted);
    session->id = next_session_id_++;
    session->last_heard = now;
    session->address = PeerAddress(session->socket);
    sessions_.push_back(std::move(session));
  }
}

std::string Server::WireName(Wire wire) {
  switch (wire) {
    case Wire::kUnknown:
      return "nothing sent";
    case Wire::kTcp:
      return "desktop";
    case Wire::kWebSocket:
      return "WebSocket";
  }
  return "?";
}

bool Server::HasOutput(const Session& session) {
  if (session.wire == Wire::kUnknown) {
    // Nothing can be written before the client shows what it speaks, except
    // that a session closing then has nothing to wait for.
    return session.closing;
  }
  return !session.outgoing.empty() || !session.wire_out.empty();
}

bool Server::Unwrap(Session& session) {
  if (session.wire == Wire::kUnknown) {
    switch (TakeProxyLine(session.wire_in, session.address)) {
      case ProxyLine::kIncomplete:
        return true;
      case ProxyLine::kBroken:
        LOG(INFO) << "Session " << session.id << " sent a broken PROXY line";
        return false;
      case ProxyLine::kTaken:
      case ProxyLine::kNone:
        break;
    }
    if (session.wire_in.size() < 4) {
      return true;
    }
    if (LooksLikeWebSocket(session.wire_in)) {
      session.wire = Wire::kWebSocket;
    } else {
      session.wire = Wire::kTcp;
      session.incoming += session.wire_in;
      session.wire_in.clear();
      return true;
    }
  }
  if (session.wire != Wire::kWebSocket) {
    return true;
  }
  if (!session.handshaken) {
    switch (AnswerHandshake(session.wire_in, session.wire_out)) {
      case HandshakeStatus::kIncomplete:
        return true;
      case HandshakeStatus::kRefused:
        LOG(INFO) << "Session " << session.id
                  << " sent a request that isn't a WebSocket";
        return false;
      case HandshakeStatus::kAccepted:
        session.handshaken = true;
        break;
    }
  }
  if (ReadFrames(session.wire_in, session.incoming, session.wire_out) !=
      WebSocketStatus::kOk) {
    LOG(INFO) << "Session " << session.id << " closed its WebSocket";
    return false;
  }
  return true;
}

bool Server::ReadSession(Session& session,
                         std::chrono::steady_clock::time_point now) {
  IoStatus status =
      Read(session.socket,
           session.wire == Wire::kTcp ? session.incoming : session.wire_in);
  if (status == IoStatus::kClosed || status == IoStatus::kError) {
    return false;
  }
  session.last_heard = now;
  if (!Unwrap(session)) {
    return false;
  }
  while (true) {
    ClientMessage message;
    DecodeStatus decoded = Decode(session.incoming, message);
    if (decoded == DecodeStatus::kIncomplete) {
      return true;
    }
    if (decoded == DecodeStatus::kBroken) {
      Reject(session, Rejected::REASON_MALFORMED, "Unreadable message.");
      return true;
    }
    if (session.closing) {
      // The session is closing, so ignore anything else it sends.
      return true;
    }
    Handle(session, message);
  }
}

bool Server::WriteSession(Session& session) {
  if (session.wire == Wire::kUnknown) {
    // Closing before saying anything: there's no telling how to frame a
    // goodbye, so the connection just ends.
    return false;
  }
  std::string* wire = &session.outgoing;
  if (session.wire == Wire::kWebSocket) {
    if (!session.outgoing.empty() && session.handshaken) {
      AppendWebSocketFrame(session.outgoing, session.wire_out);
      session.outgoing.clear();
    }
    wire = &session.wire_out;
  }
  IoStatus status = Write(session.socket, *wire);
  if (status == IoStatus::kClosed || status == IoStatus::kError) {
    return false;
  }
  return !(session.closing && wire->empty());
}

void Server::Handle(Session& session, const ClientMessage& message) {
  if (!session.greeted) {
    if (message.kind_case() != ClientMessage::kHello) {
      Reject(session, Rejected::REASON_MALFORMED, "Say hello first.");
      return;
    }
    HandleHello(session, message.hello());
    return;
  }
  switch (message.kind_case()) {
    case ClientMessage::kPing: {
      ServerMessage pong;
      pong.mutable_pong();
      Send(session, pong);
      return;
    }
    case ClientMessage::kHello:
      Reject(session, Rejected::REASON_MALFORMED, "Already greeted.");
      return;
    case ClientMessage::kFightUpdate:
      // Not logged, since each player sends ten a second.
      HandleFightUpdate(session, message.fight_update());
      return;
    case ClientMessage::kLeaveFight: {
      PartyFight* fight = FightOf(session.account_id);
      if (fight != nullptr) {
        LOG(INFO) << Describe(session) << " walks out of the fight";
        fight->Disconnect(session.account_id);
      }
      return;
    }
    case ClientMessage::kWatchPlayer:
      HandleWatch(session, message.watch_player());
      return;
    case ClientMessage::kRequestTrade:
    case ClientMessage::kSetTradeOffer:
    case ClientMessage::kLeaveTrade:
    case ClientMessage::kAcceptTrade:
    case ClientMessage::kConfirmTrade:
      HandleTrade(session, message);
      return;
    case ClientMessage::KIND_NOT_SET:
      Reject(session, Rejected::REASON_MALFORMED, "Empty message.");
      return;
    case ClientMessage::kHoldSeat:
      if (!lobby_.StateFor(session.account_id).id().empty()) {
        LOG(INFO) << Describe(session) << " is reloading";
        seat_holds_[session.account_id] = {session.last_heard + kSeatHold};
      }
      return;
    default:
      HandleLobby(session, message);
      return;
  }
}

std::string Server::Describe(const Session& session) const {
  if (session.account_id.empty()) {
    return absl::StrCat("Session ", session.id);
  }
  return absl::StrCat("Session ", session.id, " ", session.player.name(), " (",
                      session.account_id, ")");
}

void Server::SetPlayer(Session& session, const PlayerInfo& player) {
  session.player = player;
  session.player.set_account_id(session.account_id);
  session.player.set_name(DisplayName(player.name()));
}

void Server::HandleWatch(Session& session, const WatchPlayer& watch) {
  session.watching = watch.account_id();
  if (!session.watching.empty()) {
    PublishWatched(session.watching);
  }
}

void Server::HandleLobby(Session& session, const ClientMessage& message) {
  if (message.kind_case() == ClientMessage::kUpdatePlayer) {
    // Compare before applying the update, so the log sees old and new.
    std::string became =
        Became(session.player, message.update_player().player());
    if (!became.empty()) {
      LOG(INFO) << Describe(session) << " " << became;
      // The roster shows exactly what Became checks, so only these changes
      // need a roster update.
      online_changed_ = true;
    }
    SetPlayer(session, message.update_player().player());
    lobby_.UpdatePlayer(session.player);
    PublishWatched(session.account_id);
    return;
  }
  // A player still acting isn't reloading after all.
  seat_holds_.erase(session.account_id);
  std::string asked = AskedFor(message);
  LobbyResult result;
  switch (message.kind_case()) {
    case ClientMessage::kCreateParty:
      result = lobby_.Create(session.player);
      break;
    case ClientMessage::kJoinParty:
      result = lobby_.Join(session.player, message.join_party().party_id());
      break;
    case ClientMessage::kLeaveParty:
      result = lobby_.Leave(session.account_id);
      break;
    case ClientMessage::kStartFight: {
      std::string reloading = ReloadingMember(session.account_id);
      if (!reloading.empty()) {
        result.reason = Refused::REASON_NOT_READY;
        result.message = reloading + " is updating. Try again in a moment.";
        break;
      }
      result = lobby_.Start(session.account_id, message.start_fight(),
                            static_cast<int64_t>(std::time(nullptr)));
      break;
    }
    case ClientMessage::kSetReady:
      result = lobby_.SetReady(session.account_id, message.set_ready().ready());
      break;
    case ClientMessage::kKickMember:
      result =
          lobby_.Kick(session.account_id, message.kick_member().account_id());
      break;
    case ClientMessage::kPromoteMember:
      result = lobby_.Promote(session.account_id,
                              message.promote_member().account_id());
      break;
    default:
      Reject(session, Rejected::REASON_MALFORMED, "Unknown message.");
      return;
  }
  if (!result.ok) {
    LOG(INFO) << Describe(session) << " " << asked << ": refused, "
              << result.message;
    Refuse(session, result.reason, result.message);
    return;
  }
  LOG(INFO) << Describe(session) << " " << asked;
  if (message.kind_case() == ClientMessage::kStartFight) {
    OpenFight(session.account_id, message.start_fight());
  }
}

void Server::HandleTrade(Session& session, const ClientMessage& message) {
  if (message.kind_case() == ClientMessage::kSetTradeOffer) {
    trades_.SetOffer(session.account_id, message.set_trade_offer().offer());
    return;
  }
  if (message.kind_case() == ClientMessage::kLeaveTrade) {
    if (trades_.Busy(session.account_id)) {
      LOG(INFO) << Describe(session) << " " << AskedFor(message);
    }
    trades_.Leave(session.account_id);
    return;
  }
  if (message.kind_case() == ClientMessage::kAcceptTrade) {
    trades_.SetAccept(session.account_id, message.accept_trade().accepted());
    return;
  }
  if (message.kind_case() == ClientMessage::kConfirmTrade) {
    if (trades_.Busy(session.account_id)) {
      LOG(INFO) << Describe(session) << " " << AskedFor(message);
    }
    trades_.SetConfirm(session.account_id, message.confirm_trade().confirmed());
    return;
  }
  std::string asked = AskedFor(message);
  Session* other = FindSession(message.request_trade().account_id());
  if (other == nullptr) {
    LOG(INFO) << Describe(session) << " " << asked << ": refused, they have "
              << "gone";
    Refuse(session, Refused::REASON_PLAYER_GONE, "They're no longer online.");
    return;
  }
  TradeResult result = trades_.Request(session.player, other->player,
                                       FightOf(other->account_id) != nullptr);
  if (!result.ok) {
    LOG(INFO) << Describe(session) << " " << asked << ": refused, "
              << result.message;
    Refuse(session, result.reason, result.message);
    return;
  }
  LOG(INFO) << Describe(session) << " " << asked;
}

void Server::PublishTrades() {
  for (const std::string& account : trades_.TakeChanged()) {
    Session* session = FindSession(account);
    if (session == nullptr) {
      continue;
    }
    ServerMessage state;
    *state.mutable_trade_state() = trades_.StateFor(account);
    Send(*session, state);
  }
  for (const TradeCompletion& paid : trades_.TakeCompletions()) {
    Session* session = FindSession(paid.account_id);
    if (session == nullptr) {
      continue;
    }
    ServerMessage message;
    *message.mutable_trade_completed()->mutable_received() = paid.received;
    Send(*session, message);
  }
  for (const TradeNotice& notice : trades_.TakeNotices()) {
    Session* session = FindSession(notice.account_id);
    if (session == nullptr) {
      continue;
    }
    ServerMessage message;
    *message.mutable_notification() = notice.notification;
    Send(*session, message);
  }
}

void Server::HandleHello(Session& session, const Hello& hello) {
  if (hello.protocol_version() != protocol_version_) {
    const bool pre_stamp =
        hello.protocol_version() > 0 && hello.protocol_version() < kFirstStamp;
    const bool desktop = pre_stamp && session.wire == Wire::kTcp;
    // Who it was goes in the log line, since it is the only record of them.
    session.player = hello.player();
    Reject(session,
           pre_stamp ? Rejected::REASON_MALFORMED
                     : Rejected::REASON_UPDATE_REQUIRED,
           desktop     ? kDesktopRetiredMessage
           : pre_stamp ? kBrowserReloadMessage
                       : kUpdateMessage,
           absl::StrCat(desktop     ? "the desktop game, version "
                        : pre_stamp ? "a pre-stamp browser build, version "
                                    : "another build, stamp ",
                        hello.protocol_version()));
    return;
  }
  if (draining_) {
    Reject(session, Rejected::REASON_MAINTENANCE, kMaintenanceMessage);
    return;
  }
  std::string token;
  std::string account = ResolveAccount(hello, token);
  if (account.empty()) {
    Reject(session, Rejected::REASON_BAD_CREDENTIALS,
           "This account is being played somewhere else.");
    return;
  }
  // One live session per account: the lobby, parties, trades and Inspect all
  // find a player by account. A dropped session times out and frees it.
  if (FindSession(account) != nullptr) {
    Reject(session, Rejected::REASON_BAD_CREDENTIALS,
           "This account is being played somewhere else.");
    return;
  }
  session.greeted = true;
  session.account_id = account;
  SetPlayer(session, hello.player());

  ServerMessage welcome;
  welcome.mutable_welcome()->set_account_id(account);
  welcome.mutable_welcome()->set_token(token);
  Send(session, welcome);
  SendListing(session);
  ResumeSeat(session);
  // The roster now includes them. This pass's broadcast sends it to everyone,
  // the new player included.
  online_changed_ = true;
  LOG(INFO) << Describe(session) << " arrived at level "
            << session.player.level() << " from " << session.address << " on "
            << WireName(session.wire);
}

void Server::SendListing(Session& session) {
  ServerMessage listing;
  *listing.mutable_party_list() = lobby_.Listed();
  Send(session, listing);
}

void Server::Send(Session& session, const ServerMessage& message) {
  if (!Encode(message, session.outgoing)) {
    LOG(ERROR) << "Could not encode a message for session " << session.id;
  }
}

void Server::Refuse(Session& session, Refused::Reason reason,
                    const std::string& message) {
  ServerMessage refusal;
  refusal.mutable_refused()->set_reason(reason);
  refusal.mutable_refused()->set_message(message);
  Send(session, refusal);
}

void Server::Reject(Session& session, Rejected::Reason reason,
                    const std::string& message, const std::string& why) {
  if (session.closing) {
    return;
  }
  // One line says it all: who, from where, on what, and why. Its close is not
  // logged again.
  const PlayerInfo& player = session.player;
  LOG(INFO) << "Session " << session.id
            << (player.name().empty() ? "" : " " + player.name())
            << (player.account_id().empty() ? ""
                                            : " (" + player.account_id() + ")")
            << " from " << session.address << " on " << WireName(session.wire)
            << " turned away: " << (why.empty() ? message : why);
  session.farewell_logged = true;
  ServerMessage rejection;
  rejection.mutable_rejected()->set_reason(reason);
  rejection.mutable_rejected()->set_server_protocol_version(protocol_version_);
  rejection.mutable_rejected()->set_message(message);
  Send(session, rejection);
  session.closing = true;
}

std::string Server::ResolveAccount(const Hello& hello, std::string& token) {
  const std::string& claimed = hello.player().account_id();
  if (claimed.empty()) {
    std::string account = RandomHexId(rng_, kAccountIdCharacters);
    token = RandomHexId(rng_, kTokenCharacters);
    tokens_[account] = token;
    return account;
  }
  std::map<std::string, std::string>::iterator known = tokens_.find(claimed);
  if (known == tokens_.end()) {
    // An account from before a restart. Adopting it keeps the player's
    // identity across an update.
    token = hello.token().empty() ? RandomHexId(rng_, kTokenCharacters)
                                  : hello.token();
    tokens_[claimed] = token;
    return claimed;
  }
  if (known->second != hello.token()) {
    return "";
  }
  token = known->second;
  return claimed;
}

}  // namespace ms

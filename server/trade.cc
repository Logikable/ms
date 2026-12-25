#include "server/trade.h"

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "server/ids.h"
#include "src/protos/multiplayer.pb.h"

namespace ms {
namespace {

// Trade ids are short because they appear in log lines, and only a handful
// of trades are open at once.
constexpr int kTradeIdCharacters = 8;

TradeResult Refusal(Refused::Reason reason, const std::string& message) {
  TradeResult result;
  result.reason = reason;
  result.message = message;
  return result;
}

TradeResult Done() {
  TradeResult result;
  result.ok = true;
  return result;
}

}  // namespace

Trades::Trades(unsigned int seed) : rng_(seed) {
}

TradeResult Trades::Request(const PlayerInfo& from, const PlayerInfo& to,
                            bool to_in_fight) {
  if (from.account_id() == to.account_id()) {
    return Refusal(Refused::REASON_BUSY, "You cannot trade with yourself.");
  }
  if (Record* mine = Find(from.account_id()); mine != nullptr) {
    const Side& other =
        IsOpener(*mine, from.account_id()) ? mine->partner : mine->opener;
    if (other.account != to.account_id()) {
      return Refusal(Refused::REASON_BUSY, "You are already trading.");
    }
    // A request for the trade they are already in. This is how the invited
    // player accepts.
    if (!mine->joined && mine->partner.account == from.account_id()) {
      mine->joined = true;
      NoteChanged(*mine);
    }
    return Done();
  }
  if (to_in_fight || Find(to.account_id()) != nullptr) {
    return Refusal(Refused::REASON_BUSY, "They're currently busy.");
  }

  Record record;
  record.id = NewTradeId();
  record.opener.account = from.account_id();
  record.opener.name = from.name();
  record.partner.account = to.account_id();
  record.partner.name = to.name();

  trade_of_[record.opener.account] = record.id;
  trade_of_[record.partner.account] = record.id;
  changed_.push_back(record.opener.account);

  TradeNotice notice;
  notice.account_id = record.partner.account;
  notice.notification.add_lines("Trade request from");
  notice.notification.add_lines(record.opener.name);
  notices_.push_back(std::move(notice));

  trades_[record.id] = std::move(record);
  return Done();
}

void Trades::SetOffer(const std::string& account_id, const TradeOffer& offer) {
  Record* record = Find(account_id);
  if (record == nullptr) {
    return;
  }
  SideOf(*record, account_id).offer = offer;
  ClearAgreement(*record);
  NoteChanged(*record);
}

void Trades::SetAccept(const std::string& account_id, bool accepted) {
  Record* record = Find(account_id);
  if (record == nullptr) {
    return;
  }
  SideOf(*record, account_id).accepted = accepted;
  NoteChanged(*record);
}

void Trades::SetConfirm(const std::string& account_id, bool confirmed) {
  Record* record = Find(account_id);
  if (record == nullptr) {
    return;
  }
  Side& side = SideOf(*record, account_id);
  if (!confirmed) {
    // Cancelling clears this player's acceptance, which closes the dialog on
    // both sides. The other player stays accepted, so accepting again
    // reopens it.
    side.accepted = false;
    record->opener.confirmed = false;
    record->partner.confirmed = false;
    NoteChanged(*record);
    return;
  }
  // Ignore a confirm unless both sides have accepted. Otherwise it refers to
  // a dialog that has already closed.
  if (!record->opener.accepted || !record->partner.accepted) {
    return;
  }
  side.confirmed = true;
  if (record->opener.confirmed && record->partner.confirmed) {
    Complete(*record);
    return;
  }
  NoteChanged(*record);
}

void Trades::Leave(const std::string& account_id) {
  Record* record = Find(account_id);
  if (record == nullptr) {
    return;
  }
  // Note the change before removing the trade, so both players are updated.
  NoteChanged(*record);
  Erase(*record);
}

bool Trades::Busy(const std::string& account_id) const {
  return Find(account_id) != nullptr;
}

TradeState Trades::StateFor(const std::string& account_id) const {
  TradeState state;
  const Record* record = Find(account_id);
  if (record == nullptr) {
    return state;
  }
  const bool opener = IsOpener(*record, account_id);
  const Side& mine = opener ? record->opener : record->partner;
  const Side& theirs = opener ? record->partner : record->opener;
  state.set_id(record->id);
  state.set_partner_joined(record->joined);
  state.set_partner_name(theirs.name);
  *state.mutable_mine() = mine.offer;
  *state.mutable_theirs() = theirs.offer;
  state.set_mine_accepted(mine.accepted);
  state.set_theirs_accepted(theirs.accepted);
  state.set_mine_confirmed(mine.confirmed);
  return state;
}

std::vector<std::string> Trades::TakeChanged() {
  std::vector<std::string> changed;
  changed.swap(changed_);
  return changed;
}

std::vector<TradeNotice> Trades::TakeNotices() {
  std::vector<TradeNotice> notices;
  notices.swap(notices_);
  return notices;
}

std::vector<TradeCompletion> Trades::TakeCompletions() {
  std::vector<TradeCompletion> completions;
  completions.swap(completions_);
  return completions;
}

bool Trades::IsOpener(const Record& record, const std::string& account_id) {
  return record.opener.account == account_id;
}

Trades::Side& Trades::SideOf(Record& record, const std::string& account_id) {
  return IsOpener(record, account_id) ? record.opener : record.partner;
}

void Trades::ClearAgreement(Record& record) {
  record.opener.accepted = false;
  record.partner.accepted = false;
  record.opener.confirmed = false;
  record.partner.confirmed = false;
}

void Trades::Complete(Record& record) {
  // Each side receives what the other offered.
  completions_.push_back({record.opener.account, record.partner.offer});
  completions_.push_back({record.partner.account, record.opener.offer});
  // Drop any update queued by the first confirm. It would send an empty
  // state, which the client reads as the partner leaving.
  DropChanged(record.opener.account);
  DropChanged(record.partner.account);
  Erase(record);
}

void Trades::Erase(const Record& record) {
  std::string id = record.id;
  trade_of_.erase(record.opener.account);
  trade_of_.erase(record.partner.account);
  trades_.erase(id);
}

Trades::Record* Trades::Find(const std::string& account_id) {
  std::map<std::string, std::string>::iterator in = trade_of_.find(account_id);
  if (in == trade_of_.end()) {
    return nullptr;
  }
  return &trades_.at(in->second);
}

const Trades::Record* Trades::Find(const std::string& account_id) const {
  std::map<std::string, std::string>::const_iterator in =
      trade_of_.find(account_id);
  if (in == trade_of_.end()) {
    return nullptr;
  }
  return &trades_.at(in->second);
}

void Trades::NoteChanged(const Record& record) {
  changed_.push_back(record.opener.account);
  // Skip a partner who has not joined yet. A trade state opens the trade
  // screen, and theirs should open only when they request back.
  if (record.joined) {
    changed_.push_back(record.partner.account);
  }
}

void Trades::DropChanged(const std::string& account_id) {
  changed_.erase(std::remove(changed_.begin(), changed_.end(), account_id),
                 changed_.end());
}

std::string Trades::NewTradeId() {
  return RandomHexId(rng_, kTradeIdCharacters);
}

}  // namespace ms

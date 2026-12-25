/* AccountInstance wraps account-wide state (keybinds, seen keys, progress
 * high-water marks, options, achievements, shared bank).
 */
#ifndef MS_SRC_ACCOUNT_H_
#define MS_SRC_ACCOUNT_H_

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

#include "src/item/bank.h"
#include "src/protos/account.pb.h"
#include "src/protos/achievement.pb.h"
#include "src/protos/equip.pb.h"
#include "src/protos/item.pb.h"
#include "src/protos/keybinds.pb.h"

namespace ms {

inline constexpr int kDefaultBgmVolume = 10;
inline constexpr int kMaxBgmVolume = 100;

// Monotonically raises `account`'s max_level and max_job_stage.
void RecordProgress(Account& account, int level, int job_stage);

class AccountInstance {
 public:
  AccountInstance() = default;
  explicit AccountInstance(Account account);

  // Live bank is not written into `account_`; use ToProto() when saving.
  const Account& proto() const {
    return account_;
  }
  Account ToProto() const;

  const BankInstance& bank() const {
    return bank_;
  }
  BankInstance& mutable_bank() {
    return bank_;
  }
  void RestoreBank(const Bank& saved,
                   const std::map<std::string, const EquipPrototype*>& equips,
                   const std::map<std::string, const ItemPrototype*>& items);

  Keybinds* mutable_keybinds() {
    return account_.mutable_keybinds();
  }
  const Keybinds& keybinds() const {
    return account_.keybinds();
  }

  bool Seen(const std::string& key) const;
  void MarkSeen(const std::string& key);

  int max_level() const {
    return account_.max_level();
  }
  int max_job_stage() const {
    return account_.max_job_stage();
  }

  const std::string& multiplayer_account_id() const {
    return account_.multiplayer_account_id();
  }
  const std::string& multiplayer_token() const {
    return account_.multiplayer_token();
  }
  const google::protobuf::RepeatedPtrField<SoloClear>& solo_clears() const {
    return account_.solo_clears();
  }
  // Returns false if already recorded.
  bool RecordSoloClear(const std::string& boss, const std::string& difficulty);

  const google::protobuf::RepeatedPtrField<BossPity>& boss_pity() const {
    return account_.boss_pity();
  }
  google::protobuf::RepeatedPtrField<BossPity>* mutable_boss_pity() {
    return account_.mutable_boss_pity();
  }

  // Call GameState::MirrorAccount() after editing.
  const Legion& legion() const {
    return account_.legion();
  }
  Legion* mutable_legion() {
    return account_.mutable_legion();
  }

  void SetMultiplayerAccount(const std::string& account_id,
                             const std::string& token);

  // Call GameState::MirrorAccount() after changing.
  bool autoswap_presets() const {
    return account_.options().autoswap_presets();
  }
  void SetAutoswapPresets(bool on) {
    account_.mutable_options()->set_autoswap_presets(on);
  }

  JukeboxMode jukebox_mode() const {
    return account_.options().jukebox_mode();
  }
  void SetJukeboxMode(JukeboxMode mode) {
    account_.mutable_options()->set_jukebox_mode(mode);
  }
  const std::string& jukebox_repeat_track() const {
    return account_.options().jukebox_repeat_track();
  }
  void SetJukeboxRepeatTrack(std::string_view track) {
    account_.mutable_options()->set_jukebox_repeat_track(std::string(track));
  }

  bool buff_indicators() const {
    return account_.options().buff_indicators();
  }
  void SetBuffIndicators(bool on) {
    account_.mutable_options()->set_buff_indicators(on);
  }

  bool inner_ability_emoji() const {
    return !account_.options().plain_ability_locks();
  }
  void SetInnerAbilityEmoji(bool on) {
    account_.mutable_options()->set_plain_ability_locks(!on);
  }

  // Never returns POWER_DISPLAY_UNSPECIFIED.
  PowerDisplay power_display() const {
    if (account_.options().power_display() != POWER_DISPLAY_UNSPECIFIED) {
      return account_.options().power_display();
    }
    return account_.options().gms_combat_power() ? POWER_DISPLAY_GMS_CP
                                                 : POWER_DISPLAY_CUSTOM_CP;
  }
  void SetPowerDisplay(PowerDisplay display) {
    account_.mutable_options()->set_power_display(display);
  }

  bool mute() const {
    return account_.options().mute();
  }
  void SetMute(bool on) {
    account_.mutable_options()->set_mute(on);
  }

  bool void_boss_drops() const {
    return account_.options().void_boss_drops();
  }
  void SetVoidBossDrops(bool on) {
    account_.mutable_options()->set_void_boss_drops(on);
  }

  bool panel_title_blink() const {
    return account_.options().panel_title_blink();
  }
  void SetPanelTitleBlink(bool on) {
    account_.mutable_options()->set_panel_title_blink(on);
  }

  // Volumes in [0, 100]; unset defaults to kDefaultBgmVolume. Setters clamp.
  int map_bgm_volume() const {
    return account_.options().has_map_bgm_volume()
               ? account_.options().map_bgm_volume()
               : kDefaultBgmVolume;
  }
  void SetMapBgmVolume(int volume) {
    account_.mutable_options()->set_map_bgm_volume(
        std::clamp(volume, 0, kMaxBgmVolume));
  }
  int boss_bgm_volume() const {
    return account_.options().has_boss_bgm_volume()
               ? account_.options().boss_bgm_volume()
               : kDefaultBgmVolume;
  }
  void SetBossBgmVolume(int volume) {
    account_.mutable_options()->set_boss_bgm_volume(
        std::clamp(volume, 0, kMaxBgmVolume));
  }

  int64_t created_unix_seconds() const {
    return account_.created_unix_seconds();
  }
  void SetCreatedUnixSeconds(int64_t seconds) {
    account_.set_created_unix_seconds(seconds);
  }

  const google::protobuf::RepeatedPtrField<EarnedAchievement>& achievements()
      const {
    return account_.achievements();
  }
  bool HasAchievement(Achievement achievement) const;
  // Returns false if already earned.
  bool RecordAchievement(Achievement achievement, int64_t unix_seconds);

  void RecordProgress(int level, int job_stage);

 private:
  Account account_;
  BankInstance bank_;
};

}  // namespace ms

#endif  // MS_SRC_ACCOUNT_H_

// The browser build's music player. The page owns the audio (web/music.js):
// it fetches each track the first time it plays and crossfades between two
// <audio> elements, so this only tells it what to play and asks where it is.
#include <emscripten.h>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

#include "src/audio/music_player.h"
#include "src/audio/tracks.h"
#include "src/build_config.h"

namespace ms {

MusicPlayer::MusicPlayer(Backend backend) {
  ready_ = kAudioEnabled && backend == Backend::kDevice;
  SetVolume(volume_);
}

MusicPlayer::~MusicPlayer() {
  if (ready_) {
    MAIN_THREAD_ASYNC_EM_ASM({ msMusic.stop(); });
  }
}

void MusicPlayer::Play(std::string_view track) {
  if (!ready_ || (track == playing_ && looping_)) {
    return;
  }
  if (track == playing_ && !ending()) {
    MAIN_THREAD_ASYNC_EM_ASM({ msMusic.setLooping(true); });
    looping_ = true;
    return;
  }
  Start(track, /*looping=*/true);
}

void MusicPlayer::PlayOnce(std::string_view track) {
  if (ready_) {
    Start(track, /*looping=*/false);
  }
}

void MusicPlayer::StopLooping() {
  if (ready_ && !playing_.empty()) {
    MAIN_THREAD_ASYNC_EM_ASM({ msMusic.setLooping(false); });
    looping_ = false;
  }
}

void MusicPlayer::Pause() {
  if (!ready_ || paused_) {
    return;
  }
  paused_ = true;
  MAIN_THREAD_ASYNC_EM_ASM({ msMusic.pause(); });
}

void MusicPlayer::Resume() {
  if (!ready_ || !paused_) {
    return;
  }
  paused_ = false;
  MAIN_THREAD_ASYNC_EM_ASM({ msMusic.resume(); });
}

void MusicPlayer::Seek(float seconds) {
  if (!ready_ || playing_.empty() || length_seconds_ <= 0.0f) {
    return;
  }
  MAIN_THREAD_ASYNC_EM_ASM(
      { msMusic.seek($0); }, std::clamp(seconds, 0.0f, length_seconds_));
}

float MusicPlayer::position_seconds() const {
  if (!ready_ || playing_.empty()) {
    return 0.0f;
  }
  return static_cast<float>(
      MAIN_THREAD_EM_ASM_DOUBLE({ return msMusic.position(); }));
}

bool MusicPlayer::ending() {
  if (!ready_ || playing_.empty()) {
    return true;
  }
  if (looping_) {
    return false;
  }
  return MAIN_THREAD_EM_ASM_INT(
             { return msMusic.ending($0) ? 1 : 0; }, kFadeMs) != 0;
}

void MusicPlayer::Start(std::string_view track, bool looping) {
  std::optional<TrackData> data = BgmTrack(track);
  if (!data.has_value()) {
    Stop();
    return;
  }
  std::string name(track);
  MAIN_THREAD_EM_ASM(
      { msMusic.play(UTF8ToString($0), $1 != 0, $2); }, name.c_str(),
      looping ? 1 : 0, kFadeMs);
  length_seconds_ = static_cast<float>(data->duration_ms) / 1000.0f;
  looping_ = looping;
  paused_ = false;
  playing_ = std::move(name);
}

void MusicPlayer::Stop() {
  if (!ready_ || playing_.empty()) {
    return;
  }
  MAIN_THREAD_ASYNC_EM_ASM({ msMusic.fadeOut($0); }, kFadeMs);
  playing_.clear();
  looping_ = false;
  length_seconds_ = 0.0f;
}

void MusicPlayer::SetVolume(int volume) {
  volume_ = std::clamp(volume, 0, 100);
  if (ready_) {
    MAIN_THREAD_ASYNC_EM_ASM({ msMusic.setVolume($0); }, volume_ / 100.0);
  }
}

}  // namespace ms

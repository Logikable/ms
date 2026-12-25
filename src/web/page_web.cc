#include <emscripten.h>

#include <atomic>
#include <cstdint>
#include <string>

#include "ftxui/screen/string.hpp"
#include "src/web/page.h"

namespace {

// Set from the page's own thread, read on the game's.
std::atomic<bool> g_save_requested = false;
std::atomic<bool> g_reload_requested = false;
std::atomic<bool> g_update_ready = false;

// Set from the game's thread, read on the page's. A game that hasn't ticked
// yet isn't one to reload.
std::atomic<bool> g_reload_interrupts = true;
std::atomic<bool> g_outdated = false;

}  // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE void ms_request_save() {
  g_save_requested = true;
}

EMSCRIPTEN_KEEPALIVE void ms_prepare_reload() {
  g_reload_requested = true;
}

EMSCRIPTEN_KEEPALIVE void ms_update_ready() {
  g_update_ready = true;
}

EMSCRIPTEN_KEEPALIVE int ms_reload_interrupts() {
  return g_reload_interrupts;
}

EMSCRIPTEN_KEEPALIVE int ms_outdated() {
  return g_outdated;
}

// The columns ftxui lays `codepoint` out in. The page's terminal asks this for
// every character it draws, so a wide glyph takes the same two columns there
// as in the layout; left to its own Unicode tables, xterm.js draws most emoji
// in one and shifts the rest of the row.
EMSCRIPTEN_KEEPALIVE int ms_glyph_width(std::uint32_t codepoint) {
  std::string utf8;
  if (codepoint < 0x80) {
    utf8 += static_cast<char>(codepoint);
  } else if (codepoint < 0x800) {
    utf8 += static_cast<char>(0xC0 | (codepoint >> 6));
    utf8 += static_cast<char>(0x80 | (codepoint & 0x3F));
  } else if (codepoint < 0x10000) {
    utf8 += static_cast<char>(0xE0 | (codepoint >> 12));
    utf8 += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
    utf8 += static_cast<char>(0x80 | (codepoint & 0x3F));
  } else {
    utf8 += static_cast<char>(0xF0 | (codepoint >> 18));
    utf8 += static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F));
    utf8 += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
    utf8 += static_cast<char>(0x80 | (codepoint & 0x3F));
  }
  return ftxui::string_width(utf8);
}

}  // extern "C"

namespace ms {

void PersistSaves() {
  MAIN_THREAD_ASYNC_EM_ASM({ msPage.persist(); });
}

bool TakePageSaveRequest() {
  return g_save_requested.exchange(false);
}

bool TakePageReloadRequest() {
  return g_reload_requested.exchange(false);
}

void ReadyToReload() {
  MAIN_THREAD_ASYNC_EM_ASM({ msPage.readyToReload(); });
}

bool TakePageUpdateNotice() {
  return g_update_ready.exchange(false);
}

void TellPage(bool reload_interrupts, bool outdated) {
  g_reload_interrupts = reload_interrupts;
  g_outdated = outdated;
}

void SignOut() {
  MAIN_THREAD_ASYNC_EM_ASM({ msPage.signOut(); });
}

}  // namespace ms

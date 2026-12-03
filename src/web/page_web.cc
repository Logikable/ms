#include <emscripten.h>

#include <atomic>
#include <cstdint>
#include <string>

#include "ftxui/screen/string.hpp"
#include "src/web/page.h"

namespace {

// Set from the page's own thread, read on the game's.
std::atomic<bool> g_save_requested = false;

}  // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE void ms_request_save() {
  g_save_requested = true;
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

void SignOut() {
  MAIN_THREAD_ASYNC_EM_ASM({ msPage.signOut(); });
}

}  // namespace ms

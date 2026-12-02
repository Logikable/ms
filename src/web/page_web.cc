#include <emscripten.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

#include "ftxui/screen/string.hpp"
#include "src/web/page.h"

namespace {

// Set from the page's own thread, read on the game's.
std::atomic<bool> g_save_requested = false;
std::atomic<bool> g_import_ready = false;

// Where the page leaves an imported file. Beside the save, in the folder it
// already mounts, so a reload mid-import can't strand it somewhere else.
constexpr char kImportPath[] = "/save/ms.save.import";

}  // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE void ms_request_save() {
  g_save_requested = true;
}

EMSCRIPTEN_KEEPALIVE void ms_import_ready() {
  g_import_ready = true;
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

void DownloadSave(const std::string& bytes) {
  MAIN_THREAD_EM_ASM(
      { msPage.download(HEAPU8.slice($0, $0 + $1)); }, bytes.data(),
      bytes.size());
}

void ChooseSaveToImport() {
  MAIN_THREAD_ASYNC_EM_ASM(
      { msPage.chooseImport(UTF8ToString($0)); }, kImportPath);
}

std::optional<std::string> TakeImportedSave() {
  if (!g_import_ready.exchange(false)) {
    return std::nullopt;
  }
  std::ifstream in(kImportPath, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  std::string bytes((std::istreambuf_iterator<char>(in)),
                    std::istreambuf_iterator<char>());
  in.close();
  std::remove(kImportPath);
  return bytes;
}

void ReloadPage() {
  MAIN_THREAD_ASYNC_EM_ASM({ msPage.reload(); });
}

}  // namespace ms

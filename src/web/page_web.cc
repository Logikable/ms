#include <emscripten.h>

#include <atomic>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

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

// The desktop build has no page around it.
#include <optional>
#include <string>

#include "src/web/page.h"

namespace ms {

void PersistSaves() {
}

bool TakePageSaveRequest() {
  return false;
}

void DownloadSave(const std::string&) {
}

void ChooseSaveToImport() {
}

std::optional<std::string> TakeImportedSave() {
  return std::nullopt;
}

void ReloadPage() {
}

}  // namespace ms

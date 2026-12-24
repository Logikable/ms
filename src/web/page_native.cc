// The desktop build has no page around it.
#include "src/web/page.h"

namespace ms {

void PersistSaves() {
}

bool TakePageSaveRequest() {
  return false;
}

bool TakePageReloadRequest() {
  return false;
}

void ReadyToReload() {
}

void TellPage(bool /*reload_interrupts*/, bool /*outdated*/) {
}

void SignOut() {
}

}  // namespace ms

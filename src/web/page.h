/* What the browser build asks of the page it runs in (web/main.js).
 *
 * Every call is safe in the desktop build, where there is no page: the saves
 * need no flushing, nothing asks for a save, and nothing is downloaded or
 * imported.
 */
#ifndef MS_SRC_WEB_PAGE_H_
#define MS_SRC_WEB_PAGE_H_

#include <optional>
#include <string>

namespace ms {

// Where the browser build keeps its save. The page mounts the browser's own
// storage at this folder before the game starts.
inline constexpr char kWebSavePath[] = "/save/ms.save";

// Copies what the game wrote under /save into the browser's storage. Until
// then a write lives only in memory and dies with the tab.
void PersistSaves();

// Whether the page asked for a save (the tab was hidden or is closing) since
// the last call. Reading it clears it.
bool TakePageSaveRequest();

// Hands `bytes` to the player as a downloaded ms.save.
void DownloadSave(const std::string& bytes);

// Opens the page's file picker for a save to import. What the player picks
// arrives later through TakeImportedSave.
void ChooseSaveToImport();

// The file the player picked to import, once the page has read it. Reading it
// clears it.
std::optional<std::string> TakeImportedSave();

// Reloads the page, which starts the game again from the save on disk.
void ReloadPage();

}  // namespace ms

#endif  // MS_SRC_WEB_PAGE_H_

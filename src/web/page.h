/* What the browser build asks of the page it runs in (web/main.js).
 *
 * Every call is safe in the desktop build, where there is no page: the saves
 * need no flushing and nothing asks for a save.
 */
#ifndef MS_SRC_WEB_PAGE_H_
#define MS_SRC_WEB_PAGE_H_

namespace ms {

// Where the browser build keeps its save. The page mounts the browser's own
// storage at this folder before the game starts, and copies the save to and
// from the player's cloud save around it.
inline constexpr char kWebSavePath[] = "/save/ms.save";

// Where the page puts the note an automatic reload left for this launch, and
// where the game writes the next one. In memory, not in the browser's storage:
// the page carries it across in the tab's session.
inline constexpr char kWebReloadNotePath[] = "/reload_note";

// Copies what the game wrote under /save into the browser's storage, and on to
// the cloud save when one is due. Until then a write lives only in memory and
// dies with the tab.
void PersistSaves();

// Whether the page asked for a save (the tab was hidden or is closing) since
// the last call. Reading it clears it.
bool TakePageSaveRequest();

// Whether the page is about to reload for an update and asked the game to get
// ready. Reading it clears it. Answer with ReadyToReload once the save and the
// note are written.
bool TakePageReloadRequest();
void ReadyToReload();

// Whether the page has found a newer version of the game since the last call.
// Reading it clears it.
bool TakePageUpdateNotice();

// Tells the page what decides an automatic update: whether reloading now would
// cost the player something, and whether the server refused this build as out
// of date. Called every tick; the page reads the latest.
void TellPage(bool reload_interrupts, bool outdated);

// Sends the save to the cloud and signs the player out, which leaves the game
// for the sign-in page. Call after the save is written.
void SignOut();

}  // namespace ms

#endif  // MS_SRC_WEB_PAGE_H_

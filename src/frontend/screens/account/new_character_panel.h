/* The New Character screen: an origin to pick, and beside it the 4th jobs that
 * origin can become. The list follows the cursor and is read-only.
 */
#ifndef MS_SRC_FRONTEND_SCREENS_ACCOUNT_NEW_CHARACTER_PANEL_H_
#define MS_SRC_FRONTEND_SCREENS_ACCOUNT_NEW_CHARACTER_PANEL_H_

#include "ftxui/dom/elements.hpp"
#include "src/character/job_branch.h"

namespace ms {

class NewCharacterPanel {
 public:
  void Reset();
  void MoveCursor(int delta);
  // The origin under the cursor.
  JobOrigin origin() const;
  // The whole screen, both windows placed.
  ftxui::Element Render() const;

 private:
  int cursor_ = 0;
};

}  // namespace ms

#endif  // MS_SRC_FRONTEND_SCREENS_ACCOUNT_NEW_CHARACTER_PANEL_H_

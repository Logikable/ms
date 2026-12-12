#include "src/frontend/screens/account/familiar_card.h"

#include <gtest/gtest.h>

#include <string>

#include "src/character/account/familiar.h"
#include "src/frontend/testing/panel_test_base.h"

namespace ms {
namespace {

class FamiliarCardTest : public PanelTest {};

// The card has a row budget on screen, which a card with no lines must
// still fit.
TEST_F(FamiliarCardTest, FitsARowBudget) {
  FamiliarBook book;
  FamiliarCard card;
  card.SetFamiliar(&book, "Snail");
  card.SetMaxRows(30);
  EXPECT_NE(RenderElement(card.Render()).find("Mob: Snail"), std::string::npos);
}

}  // namespace
}  // namespace ms

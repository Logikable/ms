#include "src/frontend/screens/account/new_character_panel.h"

#include <string>
#include <utility>
#include <vector>

#include "ftxui/dom/elements.hpp"
#include "src/character/job_branch.h"
#include "src/character/job_name.h"
#include "src/frontend/placement.h"
#include "src/frontend/widgets/chrome.h"
#include "src/frontend/widgets/text/keys.h"

namespace ms {
namespace {

struct OriginEntry {
  JobOrigin origin;
  const char* name;
  const char* header;
};

constexpr OriginEntry kOrigins[] = {
    {JobOrigin::kExplorer, "Explorer", "Explorers can become:"},
    {JobOrigin::kDemon, "Demon", "Demons can become:"},
};
constexpr int kNumOrigins = 2;

constexpr int kOriginWidth = 25;
constexpr int kJobsWidth = 29;
// The Explorers' ten jobs under the header and its divider, so neither window
// resizes as the cursor moves.
constexpr int kBodyRows = 2 + static_cast<int>(kJobLines.size());

std::vector<std::string> JobOptions(JobOrigin origin) {
  if (origin == JobOrigin::kDemon) {
    // Not in kJobLines until its books are written.
    return {JobName(JOB_DEMON_SLAYER)};
  }
  std::vector<std::string> names;
  for (const JobLine& line : kJobLines) {
    names.push_back(JobName(line.fourth));
  }
  return names;
}

ftxui::Element FixedWindow(const std::string& title, ftxui::Elements rows,
                           int width) {
  return ThemedWindow(title, ftxui::vbox(std::move(rows))) |
         ftxui::size(ftxui::WIDTH, ftxui::EQUAL, width) |
         ftxui::size(ftxui::HEIGHT, ftxui::EQUAL, kBodyRows + 2);
}

}  // namespace

void NewCharacterPanel::Reset() {
  cursor_ = 0;
}

void NewCharacterPanel::MoveCursor(int delta) {
  cursor_ = StepCursor(cursor_, delta, kNumOrigins);
}

JobOrigin NewCharacterPanel::origin() const {
  return kOrigins[cursor_].origin;
}

ftxui::Element NewCharacterPanel::Render() const {
  ftxui::Elements origins = {ftxui::text(" Choose your origin. "),
                             ThemedSeparator()};
  for (int i = 0; i < kNumOrigins; ++i) {
    const bool on_cursor = i == cursor_;
    ftxui::Element name = ftxui::text(kOrigins[i].name);
    origins.push_back(ftxui::hbox(
        {ftxui::text(on_cursor ? " > " : "   "),
         on_cursor ? std::move(name) | ftxui::inverted : std::move(name)}));
  }
  ftxui::Elements jobs = {
      ftxui::text(" " + std::string(kOrigins[cursor_].header)),
      ThemedSeparator()};
  for (const std::string& job : JobOptions(origin())) {
    jobs.push_back(ftxui::text(" " + job));
  }
  return SideBySide(
      {FixedWindow(" New Character ", std::move(origins), kOriginWidth),
       FixedWindow(" Job Options ", std::move(jobs), kJobsWidth)});
}

}  // namespace ms

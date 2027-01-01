/* Mode seeding and boss-tier unlock levels shared between game_state.cc and
 * game_seeding.cc. Private to the game_state library.
 */
#ifndef MS_SRC_GAME_SEEDING_H_
#define MS_SRC_GAME_SEEDING_H_

#include "src/game_state.h"
#include "src/protos/character.pb.h"

namespace ms {

// Boss-tier unlock levels shared between seeding and OwnedFromLevel.
inline constexpr int kRootAbyssLevel = 200;
inline constexpr int kTotemLevel = 200;
inline constexpr int kAbsoLabLevel = 210;
inline constexpr int kGuardianAngelSlimeLevel = 220;
inline constexpr int kLucidAndWillLevel = 230;
inline constexpr int kGloomAndDarknellLevel = 240;
inline constexpr int kVerusHillaLevel = 250;
inline constexpr int kBlackMageLevel = 255;
inline constexpr int kSerenLevel = 260;
inline constexpr int kKalosLevel = 265;
inline constexpr int kFirstAdversaryLevel = 270;
inline constexpr int kKalingLevel = 275;
inline constexpr int kBellonaLevel = 280;

inline constexpr int kArcaneRiverLevel = 200;
inline constexpr char kStarterSymbol[] = "symbol_vanishing_journey";

// The level-1 beginner every character of `origin` starts as.
Character MakeBaseBeginnerProto(JobOrigin origin = JobOrigin::kExplorer);
void ResetToBeginner(GameState& state, JobOrigin origin = JobOrigin::kExplorer);
void SeedPlay(GameState& state);
void SeedTest(GameState& state, const TestOptions& test);
void SeedMax(GameState& state, const TestOptions& options);
void SeedBis(GameState& state, const TestOptions& options);

}  // namespace ms

#endif  // MS_SRC_GAME_SEEDING_H_

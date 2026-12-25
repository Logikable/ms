#ifndef MS_SRC_CHARACTER_USERNAME_H_
#define MS_SRC_CHARACTER_USERNAME_H_

namespace ms {

// The name a character has before the player sets one, which also prompts them
// to set it. Older saves without a name get this one.
inline constexpr char kDefaultUsername[] = "Set Username";

// The longest name a player may set. Every column showing a name is sized from
// this, except the boss arena's twelve-wide nameplate, which scrolls it.
inline constexpr int kMaxUsernameLength = 20;

}  // namespace ms

#endif  // MS_SRC_CHARACTER_USERNAME_H_

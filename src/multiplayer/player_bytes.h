/* A player's message as bytes that compare equal when the players do.
 *
 * SerializeAsString won't do: a sheet has maps, whose entries it writes in any
 * order. MessageDifferencer gives the same answer through reflection, several
 * times slower, and the game compares sheets on every tick.
 */
#ifndef MS_SRC_MULTIPLAYER_PLAYER_BYTES_H_
#define MS_SRC_MULTIPLAYER_PLAYER_BYTES_H_

#include <string>

#include "src/protos/multiplayer.pb.h"

namespace ms {

std::string PlayerBytes(const PlayerInfo& player);

}  // namespace ms

#endif  // MS_SRC_MULTIPLAYER_PLAYER_BYTES_H_

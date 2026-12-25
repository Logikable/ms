#include "src/multiplayer/player_bytes.h"

#include <string>

#include "google/protobuf/io/coded_stream.h"
#include "google/protobuf/io/zero_copy_stream_impl_lite.h"
#include "src/protos/multiplayer.pb.h"

namespace ms {

std::string PlayerBytes(const PlayerInfo& player) {
  std::string bytes;
  {
    // Both streams write what they still hold as they close.
    google::protobuf::io::StringOutputStream stream(&bytes);
    google::protobuf::io::CodedOutputStream coded(&stream);
    coded.SetSerializationDeterministic(true);
    player.SerializeToCodedStream(&coded);
  }
  return bytes;
}

}  // namespace ms

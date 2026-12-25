#include "src/save/save_lock.h"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <cerrno>
#include <string>

namespace ms {

SaveLock::SaveLock(const std::string& save_path) {
  std::string path = save_path + ".lock";
  int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
  if (fd < 0) {
    return;
  }
  if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
    taken_elsewhere_ = errno == EWOULDBLOCK;
    close(fd);
    return;
  }
  fd_ = fd;
}

SaveLock::~SaveLock() {
  if (fd_ >= 0) {
    close(fd_);
  }
}

}  // namespace ms

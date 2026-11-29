#!/bin/sh
# Writes version.h from the version resource: $1 is ms.rc, $2 the header.
set -eu
v=$(sed -n 's/.*VALUE "ProductVersion", "\([0-9.]*\)".*/\1/p' "$1")
test -n "$v"
cat > "$2" <<EOF
#ifndef MS_SRC_VERSION_H_
#define MS_SRC_VERSION_H_

// The release this build is, major.minor.patch, read from src/ms.rc.
inline constexpr char kGameVersion[] = "$v";

#endif  // MS_SRC_VERSION_H_
EOF

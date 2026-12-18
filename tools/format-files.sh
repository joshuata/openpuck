#!/bin/sh
# Print the hand-written C/C++ sources that clang-format owns. Vendored
# libxsm3 keeps its upstream style; untracked-but-not-ignored files count so
# new files are checked before they are added.
cd "$(dirname "$0")/.." || exit 1
git ls-files --cached --others --exclude-standard -- \
	OpenPuck ReversePuckFirmware libraries puck_sniffer pairtui tests |
	grep -E '\.(c|cpp|h|hpp|ino)$' |
	grep -v '^OpenPuck/src/libxsm3/' |
	sort -u

#!/bin/bash
# Runs the tests. With only the Command Line Tools, the Testing macros must be located by hand.
cd "$(dirname "$0")"
PLUGINS="$(xcode-select -p)/usr/lib/swift/host/plugins/testing"
[ -d "$PLUGINS" ] && exec swift test -Xswiftc -plugin-path -Xswiftc "$PLUGINS" "$@"
exec swift test "$@"

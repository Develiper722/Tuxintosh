#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Run in the Intel macOS guest. ZIP extraction must restore file and directory times.
set -eu
export PATH=/usr/bin:/bin TZ=UTC
unset ZIPOPT UNZIP UNZIPOPT
umask 022
work=$(mktemp -d /private/tmp/tuxintosh-zip.XXXXXX)
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir 'Sample App'
printf '%s\n' sample >'Sample App/tool'
chmod 755 'Sample App/tool'
touch -t 202009131226.40 'Sample App/tool'
touch -t 202009131226.42 'Sample App'
zip -qr fixture.zip 'Sample App'
unzip -q fixture.zip -d extracted
cmp 'Sample App/tool' 'extracted/Sample App/tool'
test -x 'extracted/Sample App/tool'
test "$(stat -f %m "extracted/Sample App/tool")" = 1600000000
test "$(stat -f %m "extracted/Sample App")" = 1600000002
echo 'PASS Darwin ZIP extraction'

#!/bin/sh
# Copyright (c) 2026 QuanuX
# SPDX-License-Identifier: AGPL-3.0-only
set -eu
umask 077
hive=$1 tools=$2 fixture=$3 suffix=$4
tmp=$(mktemp -d /tmp/hivedb-probes.XXXXXXXX)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
base=$(pwd -P)
bin="$base/runtime/bin"
modules="$base/indexed/lib/hivedb/plugins/v1"
writers="$base/ordered_ingress/lib/hivedb/plugins/v1"
mkdir -p "$bin" "$modules" "$writers" elsewhere
cp "$tools/hive-explain" "$tools/hive-doctor" "$bin/"
indexed="$modules/hivedb_indexed$suffix"
admission="$writers/hivedb_ordered_ingress$suffix"
cp "$fixture" "$indexed"
cp "$fixture" "$admission"
cp "$fixture" "elsewhere/hivedb_indexed$suffix"
"$hive" create capture 101 7 370

reject() {
  if "$@" >rejected 2>error; then
    echo "Unexpected acceptance in $1" >&2
    exit 1
  else
    test "$?" -eq 1
  fi
  test ! -s rejected
  test -s error
  if grep -q fixture-initialized error; then
    echo 'Rejected after executing native code' >&2
    exit 1
  fi
}
view() { "$bin/hive-explain" capture --exchange-ns 103 --known-through 0 --indexed "$@"; }
replay() { "$bin/hive-explain" capture --indexed "$indexed" --replay "$1"; }
"$bin/hive-doctor" capture --indexed "$indexed" --admission "$admission" >probes
grep -Fq '"provider":"fixture-policy","compatible":true' probes
grep -Fq '"provider":"fixture","compatible":true,"rollback":"verified"' probes
grep -Fq '"provider":"native"' probes
view "$indexed" >answer 2>loaded
grep -q fixture-initialized loaded
view "$indexed" --manifest >study
replay study >result
cmp result answer

# Neither metadata inventory nor the expected basename grants permission.
reject "$bin/hive-doctor" capture --prefix "$base/elsewhere" \
  --indexed "$base/elsewhere/hivedb_indexed$suffix"
reject view "$base/elsewhere/hivedb_indexed$suffix"
reject view "$modules/./hivedb_indexed$suffix"
reject view "$admission"
reject "$bin/hive-explain" capture --known-through
reject replay elsewhere/../study
ln -s study linked
reject replay linked
ln -s "$base" redirected
reject replay redirected/study
ln study duplicate
reject replay duplicate
unlink duplicate
mkfifo pipe
reject replay pipe
dd if=/dev/zero of=large bs=8193 count=1 2>/dev/null
reject replay large

chmod 0666 "$indexed"
reject view "$indexed"
chmod 0600 "$indexed"
mv "$indexed" original
ln -s "$base/original" "$indexed"
reject view "$indexed"
unlink "$indexed"
mv original "$indexed"
mv "$modules" saved
ln -s "$base/saved" "$modules"
reject view "$indexed"
unlink "$modules"
mv saved "$modules"
printf 'changed' >>"$indexed"
reject replay study
echo 'Runtime study, probe selection, rollback and module pins verified'

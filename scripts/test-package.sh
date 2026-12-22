#!/bin/bash
#
# Copyright(c) 2026 Contributors to the Eclipse Foundation
#
# This program and the accompanying materials are made available under the
# terms of the Eclipse Public License v. 2.0 which is available at
# http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
# v. 1.0 which is available at
# http://www.eclipse.org/org/documents/edl-v10.php.
#
# SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause
#
# Checks an archive created by package.sh: unpacks it, runs the router and builds plugins with it.
#
#   scripts/test-package.sh <archive> <directory>
#
# The directory must not exist yet.
set -euo pipefail

if [ $# -ne 2 ]; then
  echo "usage: $0 <archive> <directory>" >&2
  exit 64
fi

absolute () { (cd "$1" && { pwd -W 2>/dev/null || pwd; }); }
fail () { echo "FAILED: $*" >&2; exit 1; }

archive="$(absolute "$(dirname "$1")")/$(basename "$1")"
mkdir "$2"
cd "$2"
cmake -E tar xf "$archive"
root=$(absolute "$(basename "$archive" | sed -E 's/\.(tar\.gz|zip)$//')")
router="$root/bin/cyclonedds-router"
examples="$root/share/cyclonedds-router/examples"

# nothing may depend on the system it was built on
case "$(uname -s)" in
  Darwin)
    if otool -L "$root"/lib/*.dylib "$root"/bin/* | grep -E '^[[:space:]]+/' | grep -vE '^[[:space:]]+/(usr/lib|System)/'; then
      fail "libraries that aren't included"
    fi
    if otool -l "$root"/lib/*.dylib "$root"/bin/* | grep -E '^ +path /'; then fail "absolute paths"; fi
    codesign --verify "$root"/lib/*.dylib "$root"/bin/* || fail "signature"
    ;;
  Linux)
    if ldd "$root"/lib/*.so "$root"/bin/* | grep "not found"; then fail "missing libraries"; fi
    if readelf -d "$root"/lib/*.so "$root"/bin/* | grep -E 'R(UN)?PATH.*(\[|:)/'; then fail "absolute paths"; fi
    ;;
esac

"$router" --version
for config in "$examples"/config/*.xml; do
  echo "$(basename "$config")"
  "$router" --check -c "$config"
done

for plugin in plugin_c aggregate_c; do
  cmake -S "$examples/$plugin" -B "$plugin" -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$root" > "$plugin.log" || { cat "$plugin.log"; fail "$plugin"; }
  cmake --build "$plugin" --config Release >> "$plugin.log" || { cat "$plugin.log"; fail "$plugin"; }
done
library=$(find "$(pwd -W 2>/dev/null || pwd)/aggregate_c" -name '*router_fleet_summary.so' -o -name '*router_fleet_summary.dylib' -o -name 'router_fleet_summary.dll')
[ -n "$library" ] || fail "no plugin"

cat > config.xml <<END
<CycloneDDSRouter xmlns="https://cdds.io/router/config">
  <Plugins>
    <Plugin type="fleet_summary" library="$library"/>
    <Plugin type="std_transforms"/>
    <Plugin type="std_processors"/>
  </Plugins>
  <Domains>
    <Domain name="a" id="101"><CycloneDDS><Domain><General><Interfaces><NetworkInterface address="127.0.0.1"/></Interfaces></General></Domain></CycloneDDS></Domain>
    <Domain name="b" id="102"><CycloneDDS><Domain><General><Interfaces><NetworkInterface address="127.0.0.1"/></Interfaces></General></Domain></CycloneDDS></Domain>
  </Domains>
  <Routes><Route name="all" from="a" to="b"><TopicRename prefix="a/"/></Route></Routes>
  <Processors>
    <FleetSummary name="summary" period="100ms"><Input domains="a" topic="status"/><Output domain="b" topic="summary"/></FleetSummary>
  </Processors>
</CycloneDDSRouter>
END
"$router" -c config.xml > run.log 2>&1 &
pid=$!
for _ in $(seq 100); do
  if grep -q "is running" run.log || ! kill -0 $pid 2>/dev/null; then break; fi
  sleep 0.1
done
sleep 1
kill -TERM $pid 2>/dev/null || true
status=0
wait $pid || status=$?
cat run.log
grep -q "is running" run.log || fail "the router doesn't start"
# there is no such signal on Windows, it is simply terminated
case "$(uname -s)" in Darwin|Linux) [ $status -eq 0 ] || fail "exit code $status" ;; esac
echo "OK"

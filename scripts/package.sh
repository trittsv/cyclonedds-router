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
# Builds the archive for download, which contains everything that is needed for running the router and for
# building plugins:
#
#   scripts/package.sh <source directory of Cyclone DDS> <build directory>
#
# The build directory must not exist yet. The archive is put there. OpenSSL is included except on Linux,
# where the one of the system is used. OPENSSL_ROOT_DIR specifies where it is.
set -euo pipefail

if [ $# -ne 2 ]; then
  echo "usage: $0 <source directory of Cyclone DDS> <build directory>" >&2
  exit 64
fi

# in the form that Windows programs understand
absolute () { (cd "$1" && { pwd -W 2>/dev/null || pwd; }); }

router=$(absolute "$(dirname "$0")/..")
cyclonedds=$(absolute "$1")
mkdir "$2"
build=$(absolute "$2")
prefix="$build/prefix"
jobs=${JOBS:-4}

system=$(uname -s)
case "$system" in
  Darwin) export OPENSSL_ROOT_DIR="${OPENSSL_ROOT_DIR:-$(brew --prefix openssl@3)}" ;;
  Linux) ;;
  *) export OPENSSL_ROOT_DIR="${OPENSSL_ROOT_DIR:-C:/Program Files/OpenSSL}" ;;
esac

cmake -S "$cyclonedds" -B "$build/cyclonedds" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$prefix" \
  -DCMAKE_INSTALL_LIBDIR=lib \
  -DENABLE_SSL=ON \
  -DENABLE_SECURITY=ON \
  -DENABLE_ICEORYX=OFF \
  -DENABLE_ICEORYX2=OFF \
  -DBUILD_DDSPERF=OFF
cmake --build "$build/cyclonedds" --config Release --parallel "$jobs"
cmake --install "$build/cyclonedds" --config Release
rm -rf "$prefix/lib/pkgconfig" # contains absolute paths

licenses="$prefix/share/doc/cyclonedds-router/licenses"
mkdir -p "$licenses"
cp "$cyclonedds/LICENSE" "$licenses/cyclonedds.txt"

case "$system" in
  Darwin)
    # these refer to each other by absolute paths
    cp -L "$OPENSSL_ROOT_DIR"/lib/libssl.3.dylib "$OPENSSL_ROOT_DIR"/lib/libcrypto.3.dylib "$prefix/lib"
    chmod u+w "$prefix"/lib/lib{ssl,crypto}.3.dylib
    for file in "$prefix"/lib/*.dylib "$prefix"/bin/*; do
      [ -L "$file" ] && continue
      args=()
      for lib in $(otool -L "$file" | awk '/lib(ssl|crypto)\.3\.dylib/ && $1 ~ /^\// { print $1 }' | sort -u); do
        args+=(-change "$lib" "@rpath/$(basename "$lib")")
      done
      case "$file" in
        */libssl.3.dylib|*/libcrypto.3.dylib) args+=(-id "@rpath/$(basename "$file")" -add_rpath "@loader_path") ;;
      esac
      if [ ${#args[@]} -gt 0 ]; then
        install_name_tool "${args[@]}" "$file" 2>/dev/null
        codesign --force --sign - "$file" 2>/dev/null
      fi
    done
    cp "$OPENSSL_ROOT_DIR/LICENSE.txt" "$licenses/openssl.txt"
    ;;
  Linux) ;;
  *)
    cp "$OPENSSL_ROOT_DIR"/bin/lib{ssl,crypto}-3*.dll "$prefix/bin"
    for file in "$OPENSSL_ROOT_DIR"/{LICENSE,license}.txt; do
      if [ -f "$file" ]; then cp "$file" "$licenses/openssl.txt"; fi
    done
    [ -f "$licenses/openssl.txt" ]
    ;;
esac

cmake -S "$router" -B "$build/router" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$prefix" \
  -DCMAKE_INSTALL_LIBDIR=lib \
  -DCMAKE_INSTALL_RPATH_USE_LINK_PATH=OFF \
  "-DCPACK_INSTALLED_DIRECTORIES=$prefix;."
cmake --build "$build/router" --config Release --parallel "$jobs"
(cd "$build/router" && cpack -C Release -B "$build/archive")
rm -rf "$build/archive/_CPack_Packages"
ls -l "$build/archive"

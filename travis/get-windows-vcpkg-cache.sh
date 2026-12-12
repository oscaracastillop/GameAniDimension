#!/usr/bin/env bash

set -euxo pipefail

mkdir -p "$VCPKG_ROOT"
cd "$VCPKG_ROOT"
curl --retry 5 --connect-timeout 30 --location --remote-header-name --output installed.zip $VCPKG_CACHE_ZIP_URL
(command -v unzip >/dev/null 2>&1 && unzip -uo installed.zip > /dev/null) || 7z x -y installed.zip > /dev/null
mkdir ports
mkdir triplets
mkdir triplets/community
./vcpkg.exe integrate install

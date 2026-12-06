#!/usr/bin/env bash
set -e

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
source "${HOME}/Projects/git/esp32/esp-idf/export.sh"
idf.py build

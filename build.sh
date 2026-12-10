#!/usr/bin/env bash
set -e

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
project_dir="$PWD"
if [[ $# -gt 1 ]]; then
    echo "Usage: $0 [desktop|p4|s3]" >&2
    exit 2
fi
case "${1:-desktop}" in
    desktop) ;;
    p4) chip=esp32p4 ;;
    s3) chip=esp32s3 ;;
    -h|--help) echo "Usage: $0 [desktop|p4|s3] (default: desktop)"; exit 0 ;;
    *) echo "Unknown profile: $1. Choose desktop, p4, or s3." >&2; exit 2 ;;
esac
profile="${1:-desktop}"
project_path="$project_dir/targets/$profile"
output_path="$project_dir/build/$profile"
if [[ "$profile" == desktop ]]; then
    cmake -S "$project_path" -B "$output_path"
    cmake --build "$output_path" --parallel
    exit 0
fi
idf_install_dir="${IDF_PATH:-$project_dir/../esp-idf}"
if [[ ! -f "$idf_install_dir/export.sh" ]]; then
    echo "ESP-IDF not found. Activate ESP-IDF with: source /path/to/esp-idf/export.sh" >&2
    echo "Alternatively, place esp-idf next to this project or set IDF_PATH to its installation directory." >&2
    exit 1
fi
source "$idf_install_dir/export.sh"
idf.py -C "$project_path" -B "$output_path" -D "IDF_TARGET=$chip" build

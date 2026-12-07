#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 || "$1" == "--help" || "$1" == "-h" ]]; then
    echo "Usage: $0 <ip-address|http://address[:port]>"
    echo "Uploads only build/p4/aquarea_panel.bin; does not build firmware."
    if [[ $# -eq 1 && ( "$1" == "--help" || "$1" == "-h" ) ]]; then
        exit 0
    fi
    exit 2
fi

project_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
firmware="${project_dir}/build/p4/aquarea_panel.bin"
if [[ ! -f "$firmware" || ! -r "$firmware" || ! -s "$firmware" ]]; then
    echo "No readable firmware found: ${firmware}" >&2
    exit 1
fi
if ! command -v curl >/dev/null 2>&1; then
    echo "curl is not available." >&2
    exit 1
fi

case "$1" in
    http://*|https://*) base_url="$1" ;;
    *://*) echo "Use an HTTP or HTTPS address." >&2; exit 2 ;;
    *) base_url="http://$1" ;;
esac
endpoint="${base_url%/}/api/update"
response_file="$(mktemp "${TMPDIR:-/tmp}/aquarea-ota-response.XXXXXX")"
trap 'rm -f -- "$response_file"' EXIT

printf 'Firmware: %s\nUpload to: %s\n' "$firmware" "$endpoint"
if ! status="$(curl --silent --show-error --fail-with-body \
    --connect-timeout 10 --max-time 150 \
    --request POST --header 'Content-Type: application/octet-stream' \
    --data-binary "@${firmware}" \
    --output "$response_file" --write-out '%{http_code}' \
    --url "$endpoint")"; then
    cat "$response_file"
    printf '\nUpload failed. Check the connection and firmware version before uploading again.\n' >&2
    exit 1
fi

cat "$response_file"
printf '\n'
if [[ "$status" != "202" ]]; then
    printf 'Unexpected HTTP status: %s; the OTA server must return 202 Accepted.\n' "$status" >&2
    exit 1
fi
echo "Update accepted. The panel is restarting; check the firmware version afterward."

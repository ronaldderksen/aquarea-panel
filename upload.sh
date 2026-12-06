#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 || "$1" == "--help" || "$1" == "-h" ]]; then
    echo "Gebruik: $0 <ip-adres|http://adres[:poort]>"
    echo "Uploadt alleen build/aquarea_panel.bin; bouwt geen firmware."
    if [[ $# -eq 1 && ( "$1" == "--help" || "$1" == "-h" ) ]]; then
        exit 0
    fi
    exit 2
fi

project_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
firmware="${project_dir}/build/aquarea_panel.bin"
if [[ ! -f "$firmware" || ! -r "$firmware" || ! -s "$firmware" ]]; then
    echo "Geen leesbare firmware gevonden: ${firmware}" >&2
    exit 1
fi
if ! command -v curl >/dev/null 2>&1; then
    echo "curl is niet beschikbaar." >&2
    exit 1
fi

case "$1" in
    http://*|https://*) base_url="$1" ;;
    *://*) echo "Gebruik een HTTP- of HTTPS-adres." >&2; exit 2 ;;
    *) base_url="http://$1" ;;
esac
endpoint="${base_url%/}/api/update"
response_file="$(mktemp "${TMPDIR:-/tmp}/aquarea-ota-response.XXXXXX")"
trap 'rm -f -- "$response_file"' EXIT

printf 'Firmware: %s\nUpload naar: %s\n' "$firmware" "$endpoint"
if ! status="$(curl --silent --show-error --fail-with-body \
    --connect-timeout 10 --max-time 150 \
    --request POST --header 'Content-Type: application/octet-stream' \
    --data-binary "@${firmware}" \
    --output "$response_file" --write-out '%{http_code}' \
    --url "$endpoint")"; then
    cat "$response_file"
    printf '\nUpload mislukt. Controleer verbinding en firmwareversie voordat je opnieuw uploadt.\n' >&2
    exit 1
fi

cat "$response_file"
printf '\n'
if [[ "$status" != "202" ]]; then
    printf 'Onverwachte HTTP-status: %s; de OTA-server moet 202 Accepted teruggeven.\n' "$status" >&2
    exit 1
fi
echo "Update geaccepteerd. Het paneel herstart; controleer daarna de firmwareversie."

#!/usr/bin/env bash
# Runs the toolchain check program (windows-check.exe, built by "windows-report.sh check-exe") with its HTTPS checks: one
# request to a public server whose certificate must verify against the Windows certificate store, and one to a local TLS
# server with a self-signed certificate, which must be refused. The local server is OpenSSL's s_server from the host (Git for
# Windows has one on GitHub's Windows runners), so the negative check depends on no third-party site.
# Usage: run-windows-check.sh <windows-check.exe> [runner...]   e.g. "run-windows-check.sh windows-check.exe wine"
set -euo pipefail

exe="${1:?usage: run-windows-check.sh <windows-check.exe> [runner...]}"
shift
port=8443
goodUrl="https://github.com/"
badUrl="https://localhost:$port/"

work="$(mktemp -d)"
server=""
cleanup() {
    [ -z "$server" ] || kill "$server" 2>/dev/null || true
    rm -rf "$work"
}
trap cleanup EXIT

# MSYS_NO_PATHCONV: Git for Windows' bash would turn "/CN=localhost" into a Windows path
MSYS_NO_PATHCONV=1 openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost" \
    -keyout "$work/key.pem" -out "$work/cert.pem" 2>/dev/null
openssl s_server -accept "127.0.0.1:$port" -cert "$work/cert.pem" -key "$work/key.pem" -www >"$work/server.log" 2>&1 &
server=$!
for _ in $(seq 50); do
    grep -q ACCEPT "$work/server.log" && break
    kill -0 "$server" 2>/dev/null || { cat "$work/server.log"; echo "error: openssl s_server did not start" >&2; exit 1; }
    sleep 0.2
done
grep -q ACCEPT "$work/server.log" || { cat "$work/server.log"; echo "error: openssl s_server is not listening on port $port" >&2; exit 1; }
echo "local TLS server with a self-signed certificate on $badUrl ($(openssl version))"

"$@" "$exe" --https "$goodUrl" --https-bad "$badUrl"

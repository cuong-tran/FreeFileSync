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

# relative to the current folder: the runner's openssl may be a native Windows program, which can't open MSYS paths like
# /tmp/..., and MSYS_NO_PATHCONV below keeps Git for Windows' bash from converting them
work=".windows-check-tls"
rm -rf "$work"
mkdir "$work"
server=""
cleanup() {
    [ -z "$server" ] || kill "$server" 2>/dev/null || true
    rm -rf "$work"
}
trap cleanup EXIT

# MSYS_NO_PATHCONV: Git for Windows' bash would turn "/CN=localhost" into a Windows path
echo "openssl: $(command -v openssl), $(openssl version)"
MSYS_NO_PATHCONV=1 openssl req -x509 -newkey rsa:2048 -nodes -days 1 -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost" \
    -keyout "$work/key.pem" -out "$work/cert.pem" 2>&1 | grep -v '^[.+*-]*$' || true
[ -s "$work/cert.pem" ] || { echo "error: openssl req made no certificate" >&2; exit 1; }
openssl s_server -accept "127.0.0.1:$port" -cert "$work/cert.pem" -key "$work/key.pem" -www >"$work/server.log" 2>&1 &
server=$!
# ready once it answers (checked by connecting: a native s_server may keep its "ACCEPT" line in a buffer)
ready=""
for _ in $(seq 50); do
    if curl -sk -o /dev/null "$badUrl"; then ready=1; break; fi
    kill -0 "$server" 2>/dev/null || break
    sleep 0.2
done
[ -n "$ready" ] || { cat "$work/server.log"; echo "error: openssl s_server is not answering on port $port" >&2; exit 1; }
echo "local TLS server with a self-signed certificate on $badUrl"

"$@" "$exe" --https "$goodUrl" --https-bad "$badUrl"

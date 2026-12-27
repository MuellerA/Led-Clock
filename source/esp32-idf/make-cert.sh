#!/bin/sh
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
OUT_DIR="${1:-$SCRIPT_DIR/storage/certs}"
CN="${2:-Led-Clock}"

mkdir -p "$OUT_DIR"

# Generate ECDSA P-256 key and self-signed certificate (fast TLS handshake on ESP32)
openssl ecparam -name prime256v1 -genkey -noout -out "$OUT_DIR/key.pem"
openssl req -new -x509 -sha256 \
    -key "$OUT_DIR/key.pem" \
    -out "$OUT_DIR/cert.pem" \
    -days 3650 \
    -subj "/CN=$CN" \
    -addext "subjectAltName=DNS:$CN,DNS:clock.local,IP:192.168.4.1"

echo "Generated custom ECDSA P-256 certificate in $OUT_DIR"

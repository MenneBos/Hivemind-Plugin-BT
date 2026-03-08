#!/bin/bash
# 6.build-snapserver-defaultsink.sh
# Bouwt de snapserver_img Docker image (OVOS integratie via Snapcast)
#
# Gedrag van de container:
# - Leest SINKS_CONFIG om snapserver streams te configureren
# - Leest audio FIFOs die wirelessgo_monitor aanmaakt in /tmp
# - Distribueert audio naar snapclients (RPi's per ruimte)
# - Biedt Snapweb UI op poort 1780 voor client-toewijzing
#
# Vereisten:
# - Docker geïnstalleerd
# - wirelessgo_monitor_img al gebouwd (bash 5.build-micspeaker-defaultsink.sh)
# - SINKS_CONFIG geconfigureerd in ~/ovos-docker-compose/.env
#
# Gebruik:
#   bash 6.build-snapserver-defaultsink.sh
#   Daarna: cd ~/ovos-docker-compose && docker-compose up -d
#   Open:   http://<OVOS_IP>:1780  (Snapweb UI voor client-toewijzing)

set -e

IMAGE_NAME="snapserver_img"
BUILD_DIR=$(mktemp -d)

echo "[Build] Bouw $IMAGE_NAME in $BUILD_DIR"
echo ""

# ============================================================
# entrypoint.sh — genereert snapserver.conf en start snapserver
# ============================================================
cat > "$BUILD_DIR/entrypoint.sh" << 'ENTRYPOINT_EOF'
#!/bin/bash
set -e

echo "[snapserver] Snapserver gestart"
echo ""

CONF_FILE="/etc/snapserver.conf"

# Parse SINKS_CONFIG en genereer stream-regels
# Formaat: VIRTUAL_SINK|RPi_HOSTNAME|SNAPCAST_STREAM|LABEL
# De FIFO-paden komen overeen met wat wirelessgo_monitor aanmaakt in /tmp
echo "[snapserver] Genereren snapserver.conf op basis van SINKS_CONFIG..."

STREAM_LINES=""
while IFS= read -r line; do
    [[ -z "$line" ]] && continue
    STREAM_NAME=$(echo "$line" | cut -d'|' -f3)
    FIFO="/tmp/snapfifo_${STREAM_NAME}"
    echo "[snapserver] Stream: $STREAM_NAME → $FIFO"
    STREAM_LINES="${STREAM_LINES}source = pipe:///${FIFO}?name=${STREAM_NAME}&sampleformat=48000:16:2&codec=flac\n"
done <<< "$SINKS_CONFIG"

# Schrijf snapserver.conf
cat > "$CONF_FILE" << CONF
[server]
threads = -1

[http]
enabled = true
port = 1780
doc_root = /usr/share/snapserver/snapweb/

[tcp]
enabled = true
port = 1704

[stream]
$(printf "$STREAM_LINES")
CONF

echo "[snapserver] ✓ snapserver.conf gegenereerd:"
echo ""
cat "$CONF_FILE"
echo ""

echo "[snapserver] Starten snapserver..."
exec snapserver --config "$CONF_FILE"
ENTRYPOINT_EOF

# ============================================================
# Dockerfile
# ============================================================
cat > "$BUILD_DIR/Dockerfile" << 'DOCKERFILE_EOF'
FROM debian:bookworm-slim

# Installeer snapserver (inclusief snapweb)
RUN apt-get update && apt-get install -y --no-install-recommends \
        snapserver \
        && rm -rf /var/lib/apt/lists/*

# Kopieer entrypoint
WORKDIR /app
COPY entrypoint.sh /app/entrypoint.sh
RUN chmod +x /app/entrypoint.sh

# Snapcast poorten:
#   1704 — TCP control/protocol
#   1705 — PCM stream
#   1706 — FLAC stream
#   1780 — Snapweb HTTP UI
EXPOSE 1704 1705 1706 1780

ENTRYPOINT ["/app/entrypoint.sh"]
DOCKERFILE_EOF

# ============================================================
# Bouwen
# ============================================================
echo "[Build] Bouwen van Docker image: $IMAGE_NAME"
echo ""
docker build -t "$IMAGE_NAME" "$BUILD_DIR"

echo ""
echo "[Build] ✓ Image '$IMAGE_NAME' succesvol gebouwd"
echo ""
echo "Volgende stappen:"
echo "  cd ~/ovos-docker-compose && docker-compose up -d"
echo "  Open http://<OVOS_IP>:1780 in een browser (Snapweb UI)"
echo "  Sleep clients naar de juiste stream (eenmalig):"
echo "    VoiceSat1 → woonkamer"
echo "    zeroOVOS  → kantoor"

# Opruimen tijdelijke buildmap
rm -rf "$BUILD_DIR"

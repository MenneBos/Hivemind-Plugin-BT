#!/bin/bash
# 5.build-micspeaker-defaultsink.sh
# Bouwt de wirelessgo_monitor_img Docker image (routering server)
#
# Gedrag van de container:
# - Detecteert Wireless GO dual-channel USB audio input (L/R kanaal)
# - Maakt virtual sinks aan via module-pipe-sink (schrijft naar FIFOs in /tmp)
# - Analyseert L/R RMS om het dominante kanaal te bepalen
# - Luistert naar OVOS wakeword events via de MessageBus
# - Stelt de PulseAudio default sink in op basis van dominant kanaal
#
# Vereisten:
# - Docker geïnstalleerd
# - PulseAudio actief op de host
# - SINKS_CONFIG geconfigureerd in ~/ovos-docker-compose/.env
#
# Gebruik:
#   bash 5.build-micspeaker-defaultsink.sh
#   Daarna: bash 6.build-snapserver-defaultsink.sh
#   Daarna: cd ~/ovos-docker-compose && docker-compose up -d

set -e

IMAGE_NAME="wirelessgo_monitor_img"
BUILD_DIR=$(mktemp -d)

echo "[Build] Bouw $IMAGE_NAME in $BUILD_DIR"
echo ""

# ============================================================
# entrypoint.sh — uitgevoerd bij containerstart
# ============================================================
cat > "$BUILD_DIR/entrypoint.sh" << 'ENTRYPOINT_EOF'
#!/bin/bash
set -e

echo "[entrypoint] Wireless GO Monitor gestart"
echo ""

# Unload module-stream-restore zodat set-default-sink altijd werkt
# (module-stream-restore overschrijft anders de routing per applicatie)
if pactl unload-module module-stream-restore 2>/dev/null; then
    echo "[entrypoint] ✓ module-stream-restore unloaded"
else
    echo "[entrypoint] ℹ module-stream-restore was niet geladen"
fi

# Parse SINKS_CONFIG en maak virtual sinks + FIFOs aan
# Formaat: VIRTUAL_SINK|RPi_HOSTNAME|SNAPCAST_STREAM|LABEL
echo "[entrypoint] SINKS_CONFIG verwerken..."

while IFS= read -r line; do
    [[ -z "$line" ]] && continue
    SINK_NAME=$(echo "$line"   | cut -d'|' -f1)
    STREAM_NAME=$(echo "$line" | cut -d'|' -f3)
    FIFO="/tmp/snapfifo_${STREAM_NAME}"

    echo "[entrypoint] Aanmaken FIFO: $FIFO"
    if [ ! -p "$FIFO" ]; then
        mkfifo "$FIFO"
        echo "[entrypoint] ✓ FIFO aangemaakt: $FIFO"
    else
        echo "[entrypoint] ✓ FIFO bestaat al: $FIFO"
    fi

    echo "[entrypoint] Laden module-pipe-sink: $SINK_NAME → $FIFO"
    pactl load-module module-pipe-sink \
        sink_name="$SINK_NAME" \
        file="$FIFO" \
        format=s16le \
        rate=48000 \
        channels=2 \
        sink_properties="device.description='$SINK_NAME'" \
        2>/dev/null \
        && echo "[entrypoint] ✓ Sink geladen: $SINK_NAME" \
        || echo "[entrypoint] ⚠ Sink $SINK_NAME bestaat mogelijk al — doorgaan"

done <<< "$SINKS_CONFIG"

echo ""
echo "[entrypoint] ✓ Alle sinks geladen"
echo "[entrypoint] Starten Python monitor..."
exec python3 /app/wirelessgo_monitor.py
ENTRYPOINT_EOF

# ============================================================
# wirelessgo_monitor.py — analyseert audio en koppelt OVOS events
# ============================================================
cat > "$BUILD_DIR/wirelessgo_monitor.py" << 'PYTHON_EOF'
#!/usr/bin/env python3
"""
Wireless GO Monitor

Detecteert het dominante kanaal (L/R) van de Wireless GO USB microfoon
en koppelt OVOS wakeword events aan de juiste PulseAudio virtual sink.

Omgevingsvariabelen:
  SINKS_CONFIG  — Sink-configuratie (zie Template.env.template)
  BUS_URL       — OVOS MessageBus URL (standaard: ws://localhost:8181/core)
  PULSE_SOURCE  — Optioneel: handmatig opgeven van de PulseAudio source naam
"""

import os
import sys
import math
import struct
import subprocess
import threading
import json
import time

try:
    from websocket import WebSocketApp
except ImportError:
    print("[Monitor] FOUT: websocket-client niet geïnstalleerd", flush=True)
    sys.exit(1)

# ============================================================
# Configuratie vanuit omgevingsvariabelen
# ============================================================
SINKS_CONFIG  = os.environ.get("SINKS_CONFIG", "")
BUS_URL       = os.environ.get("BUS_URL", "ws://localhost:8181/core")
PULSE_SOURCE  = os.environ.get("PULSE_SOURCE", "")

SAMPLE_RATE    = 48000
CHANNELS       = 2
CHUNK_FRAMES   = 4096
THRESHOLD      = 1e-4     # minimale RMS om kanaal als actief te beschouwen
WINDOW_SECONDS = 2.0      # analysevenster in seconden

# ============================================================
# Parse SINKS_CONFIG
# ============================================================

def parse_sinks_config(config_str):
    """Vertaal SINKS_CONFIG naar een lijst van sink-dicts."""
    sinks = []
    for line in config_str.strip().splitlines():
        line = line.strip()
        if not line:
            continue
        parts = line.split("|")
        if len(parts) >= 4:
            sinks.append({
                "sink":   parts[0].strip(),
                "host":   parts[1].strip(),
                "stream": parts[2].strip(),
                "label":  parts[3].strip(),
            })
    return sinks

SINKS = parse_sinks_config(SINKS_CONFIG)
if not SINKS:
    print("[Monitor] FOUT: SINKS_CONFIG is leeg of ongeldig", flush=True)
    sys.exit(1)

# Eerste sink = links kanaal, tweede = rechts kanaal
SINK_LEFT  = SINKS[0]["sink"] if len(SINKS) >= 1 else None
SINK_RIGHT = SINKS[1]["sink"] if len(SINKS) >= 2 else SINK_LEFT

print(f"[Monitor] Sinks: LEFT={SINK_LEFT}, RIGHT={SINK_RIGHT}", flush=True)

# ============================================================
# Auto-detecteer Wireless GO source
# ============================================================

def detect_wireless_go_source():
    """Auto-detecteer de Wireless GO USB audio source."""
    try:
        result = subprocess.run(
            ["pactl", "list", "short", "sources"],
            capture_output=True, text=True
        )
        # Zoek op naam (Rode / Wireless)
        for line in result.stdout.splitlines():
            lower = line.lower()
            if ("wireless" in lower or "rode" in lower) and ".monitor" not in lower:
                source_name = line.split()[1]
                print(f"[Monitor] Wireless GO source gevonden: {source_name}", flush=True)
                return source_name
        # Terugval: zoek USB stereo source
        for line in result.stdout.splitlines():
            lower = line.lower()
            if "usb" in lower and "stereo" in lower and ".monitor" not in lower:
                source_name = line.split()[1]
                print(f"[Monitor] USB stereo source gevonden: {source_name}", flush=True)
                return source_name
    except Exception as e:
        print(f"[Monitor] Fout bij detecteren source: {e}", flush=True)
    return None

# ============================================================
# RMS-analyse van het audio-signaal
# ============================================================

dominant_channel = "left"
dominant_lock    = threading.Lock()

def rms(samples):
    """Bereken de RMS-waarde van een lijst samples."""
    if not samples:
        return 0.0
    return math.sqrt(sum(s * s for s in samples) / len(samples))

def audio_monitor_thread(source_name):
    """Achtergrondthread: bewaakt L/R RMS van de Wireless GO source."""
    global dominant_channel
    cmd = [
        "parec",
        "--device", source_name,
        "--format=s16le",
        f"--rate={SAMPLE_RATE}",
        f"--channels={CHANNELS}",
        "--raw",
    ]
    bytes_per_window = int(SAMPLE_RATE * WINDOW_SECONDS) * CHANNELS * 2
    buf = b""
    print(f"[Monitor] Audio monitor gestart voor: {source_name}", flush=True)

    try:
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        while True:
            chunk = proc.stdout.read(CHUNK_FRAMES * CHANNELS * 2)
            if not chunk:
                break
            buf += chunk
            if len(buf) >= bytes_per_window:
                samples = struct.unpack(f"<{len(buf[:bytes_per_window])//2}h",
                                        buf[:bytes_per_window])
                buf = buf[bytes_per_window:]
                left  = [samples[i] / 32768.0 for i in range(0, len(samples), 2)]
                right = [samples[i] / 32768.0 for i in range(1, len(samples), 2)]
                rms_l = rms(left)
                rms_r = rms(right)
                if rms_l > THRESHOLD or rms_r > THRESHOLD:
                    ch = "left" if rms_l >= rms_r else "right"
                    with dominant_lock:
                        dominant_channel = ch
    except Exception as e:
        print(f"[Monitor] Audio monitor fout: {e}", flush=True)

# ============================================================
# PulseAudio default sink instellen
# ============================================================

def set_default_sink(sink_name):
    """Stel de PulseAudio default sink in."""
    try:
        subprocess.run(["pactl", "set-default-sink", sink_name], check=True)
        print(f"[Monitor] ✓ Default sink ingesteld: {sink_name}", flush=True)
    except subprocess.CalledProcessError as e:
        print(f"[Monitor] ✗ Fout bij instellen sink: {e}", flush=True)

# ============================================================
# OVOS MessageBus integratie
# ============================================================

def on_ovos_message(ws, message):
    """Verwerk binnenkomende OVOS berichten."""
    try:
        msg      = json.loads(message)
        msg_type = msg.get("type", "")
        if msg_type in ("recognizer_loop:wakeword",
                        "mycroft.speech.recognition.unknown"):
            with dominant_lock:
                ch = dominant_channel
            target_sink = SINK_LEFT if ch == "left" else SINK_RIGHT
            print(
                f"[Monitor] Wakeword gedetecteerd! "
                f"Dominant kanaal: {ch} → sink: {target_sink}",
                flush=True
            )
            set_default_sink(target_sink)
    except json.JSONDecodeError:
        pass

def on_ovos_error(ws, error):
    print(f"[Monitor] MessageBus fout: {error}", flush=True)

def on_ovos_close(ws, close_status_code, close_msg):
    print("[Monitor] MessageBus verbinding gesloten — opnieuw verbinden in 5s...",
          flush=True)

def connect_to_ovos():
    """Verbind met de OVOS MessageBus (automatisch herverbinden)."""
    print(f"[Monitor] Verbinden met OVOS MessageBus: {BUS_URL}", flush=True)
    ws = WebSocketApp(
        BUS_URL,
        on_message=on_ovos_message,
        on_error=on_ovos_error,
        on_close=on_ovos_close,
    )
    ws.run_forever(reconnect=5)

# ============================================================
# Main
# ============================================================

def main():
    source = PULSE_SOURCE or detect_wireless_go_source()
    if not source:
        print(
            "[Monitor] ⚠ Geen Wireless GO source gevonden — "
            "audio-analyse uitgeschakeld",
            flush=True
        )
        print(
            "[Monitor] Stel PULSE_SOURCE in .env in om handmatig te configureren",
            flush=True
        )
    else:
        t = threading.Thread(
            target=audio_monitor_thread, args=(source,), daemon=True
        )
        t.start()

    # Blokkerend verbinden met OVOS (met automatisch herverbinden)
    connect_to_ovos()

if __name__ == "__main__":
    main()
PYTHON_EOF

# ============================================================
# Dockerfile
# ============================================================
cat > "$BUILD_DIR/Dockerfile" << 'DOCKERFILE_EOF'
FROM debian:bookworm-slim

# Installeer systeempakketten
RUN apt-get update && apt-get install -y --no-install-recommends \
        pulseaudio-utils \
        python3 \
        python3-pip \
        && rm -rf /var/lib/apt/lists/*

# Installeer Python-pakketten
RUN pip3 install --no-cache-dir --break-system-packages \
        websocket-client

# Kopieer applicatiebestanden
WORKDIR /app
COPY entrypoint.sh        /app/entrypoint.sh
COPY wirelessgo_monitor.py /app/wirelessgo_monitor.py
RUN chmod +x /app/entrypoint.sh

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
echo "  bash 6.build-snapserver-defaultsink.sh"
echo "  cd ~/ovos-docker-compose && docker-compose up -d"

# Opruimen tijdelijke buildmap
rm -rf "$BUILD_DIR"

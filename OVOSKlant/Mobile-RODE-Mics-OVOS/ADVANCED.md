# Advanced Configuration & Troubleshooting

## Environment Variable Reference

All available environment variables that can be set in `.env`:

### SINKS_CONFIG (Required)
**Type**: String  
**Format**: `VIRTUAL_SINK|RPi_HOSTNAME|SNAPCAST_STREAM|SNAPCAST_CLIENT` (one per line)

Maps Wireless GO channels to audio destinations.

```ini
SINKS_CONFIG="sink1|host1|stream1|client1
sink2|host2|stream2|client2
sink3|host3|stream3|client3"
```

### PULSE_SOURCE (Optional)
**Type**: String  
**Default**: Auto-detected from USB device name

Explicitly set the PulseAudio source if auto-detection fails.

```bash
# Find available sources
pactl list short sources | grep -i wireless
```

Then set:
```ini
PULSE_SOURCE=alsa_input.usb-R__DE_Wireless_GO_RX
```

### BUS_URL (Optional)
**Type**: String  
**Default**: `ws://localhost:8181/core`

OVOS message bus URL for wakeword integration.

```ini
# Remote OVOS instance
BUS_URL=ws://ovos.example.com:8181/core

# Custom port
BUS_URL=ws://localhost:8182/core
```

### UID (Optional)
**Type**: Number  
**Default**: `1000`

User ID for PulseAudio socket access. Automatic in most setups.

```bash
# Check your UID
id -u

# Set if different from 1000
UID=1001
```

## Advanced Sink Configuration

### Dynamic Sink Count

No limit on number of SINKS_CONFIG entries:

```ini
SINKS_CONFIG="sink1|host1|stream1|client1
sink2|host2|stream2|client2
sink3|host3|stream3|client3
sink4|host4|stream4|client4
sink5|host5|stream5|client5"
```

Each creates one virtual sink and corresponding Snapcast stream.

### Named Streams (Different from Sinks)

Virtual sink names don't have to match Snapcast stream names:

```ini
# Sink name:         Stream name:    Purpose:
SINKS_CONFIG="internal_mic_1|rpi-1|living_room|rpi-1
internal_mic_2|rpi-2|kitchen|rpi-2
usb_input_1|rpi-3|backup_audio|rpi-3"
```

### Sink Parameters Tuning

Edit the wirelessgo_monitor entrypoint to customize:

```bash
# In 5.build-micspeaker-route.sh, find this line:
pactl load-module module-null-sink sink_name="$VIRTUAL_SINK" \
  rate=48000 channels=2

# Customize options:
# rate=48000      → Sample rate (44100, 48000, 96000, etc.)
# channels=2      → Stereo (1=mono, 2=stereo, 6=5.1, etc.)
```

Other useful options:
- `object.liveness=0` - Don't suspend idle sink
- `resample_method=src-best` - Better quality resampling
- `format=s16` - Sample format (s16, s32, float32, etc.)

Example with options:
```bash
pactl load-module module-null-sink sink_name="$VIRTUAL_SINK" \
  rate=48000 channels=2 object.liveness=0
```

## Snapserver Advanced Configuration

### Custom Snapserver Config

The snapserver entrypoint generates `/etc/snapserver.conf` at runtime.

To customize beyond SINKS_CONFIG:

1. Edit snapserver entrypoint in 6.build-snapserver.sh
2. Modify the generated snapserver.conf section

Available parameters:

```ini
[server]
threads = -1              # Thread pool size (-1 = CPU count)
latency = 50              # Network latency in ms
codec = flac              # Default codec (flac, pcm, ogg, opus, etc.)
sampleformat = 48000:16:2 # Format: rate:bits:channels

[http]
enabled = true
port = 1780               # HTTP port

[tcp]
enabled = true
port = 1704               # TCP port

[stream]
# Streams defined by SINKS_CONFIG
```

To use, either:
- Modify the script before building
- Or override at runtime with docker-compose volume mount

### Stream-Specific Codecs

Force specific codec for a stream:

```bash
stream = name:flac:///usr/bin/parec \
  --format=s16le --rate=48000 --channels=2 -d sink.monitor
```

Or add to custom snapserver.conf:
```ini
stream = living_room:pcm:///usr/bin/parec ...
stream = kitchen:ogg:///usr/bin/parec ...
```

## Audio Routing Advanced

### RMS Threshold Tuning

The wirelessgo_monitor uses RMS (Root Mean Square) to detect dominant channel.

Current threshold: `1e-4` (very quiet sound)

To adjust:

1. Edit wirelessgo_monitor.py in 5.build-micspeaker-route.sh
2. Find line: `THRESHOLD = 1e-4`
3. Change value:
   - Higher = less sensitive (ignore quieter audio)
   - Lower = more sensitive (detect very quiet sounds)

Suggested values:
- `1e-3` - Less sensitive (ignores background noise)
- `1e-4` - Default (current)
- `1e-5` - More sensitive (detects quiet audio)

### Window Size for Channel Detection

Adjust analysis window in wirelessgo_monitor.py:

```python
WINDOW_SECONDS = 2.0  # Current: 2 second window

# Smaller = faster response (more jittery)
WINDOW_SECONDS = 0.5  # 500ms window

# Larger = smoother (slower to react)
WINDOW_SECONDS = 5.0  # 5 second window
```

### OVOS Integration Tuning

The system detects wakeword events. Customize behavior in wirelessgo_monitor.py:

```python
# Current: Routes both LEFT and RIGHT, based on dominant channel
# Modify the on_message function to:
#   - Always route to same sink
#   - Route to multiple sinks simultaneously
#   - Use different logic than dominant channel
```

## Debugging & Monitoring

### Enable Verbose Container Logging

Add debug environment variable:

```ini
# In docker-compose.yml or .env
DEBUG=1
```

Then modify entrypoint scripts to use it:
```bash
if [ "$DEBUG" = "1" ]; then
  set -x  # Print each command
fi
```

### Monitor Real-time Audio Flow

```bash
# Watch PulseAudio activity
watch -n 0.5 'pactl list short sink-inputs'

# Monitor Snapcast connections
watch -n 1 'snapstatus localhost'

# Container resource usage
docker stats

# Network traffic on Snapcast ports
ss -tuln | grep 170[456]
iftop -i eth0 -n -p  # If iftop installed
```

### Check Audio Quality

```bash
# Record from virtual sink and analyze
parec -d virtual_sink_name.monitor \
  --format=s16le --rate=48000 --channels=2 | \
  ffmpeg -f s16le -acodec pcm_s16le -ar 48000 -ac 2 -i - \
  -f null - -show_entries frame=rms_level -v quiet
```

### Packet Capture (Advanced)

Capture Snapcast protocol:

```bash
# Requires tcpdump
sudo tcpdump -i lo port 1704 or port 1705 or port 1706 -w snapcast.pcap

# Analyze with Wireshark
wireshark snapcast.pcap
```

## Performance Optimization

### Reduce Container Overhead

For low-latency scenarios:

```yaml
# In docker-compose.yml
wirelessgo_monitor:
  cpus: '0.5'           # Limit CPU usage
  memory: '256m'        # Limit memory
  pids_limit: 100       # Limit processes
```

### Optimize PulseAudio Settings

In `~/.config/pulse/daemon.conf`:

```ini
# Lower latency (higher CPU usage)
default-fragments = 2
default-fragment-size-msec = 5

# Higher latency (lower CPU usage)
default-fragments = 4
default-fragment-size-msec = 25
```

Then restart: `pulseaudio --kill && pulseaudio --start`

### Network Optimization

For Snapcast over network:

```ini
[server]
latency = 20           # Reduce from 50ms default
threads = 4            # Tune thread pool
codec = flac:12        # Compression level
```

## Multi-Machine Setup

### Wireless GO on Different Machine

If Wireless GO and Snapserver are on different machines:

1. **Wireless GO host**: Run wirelessgo_monitor container
2. **Snapserver host**: Run snapserver container

**Issue**: wirelessgo_monitor and snapserver need same PulseAudio instance

**Solution**: Use network audio transport

```bash
# From Wireless GO host, export PulseAudio over TCP
pactl load-module module-native-protocol-tcp port=4713 listen=0.0.0.0

# From Snapserver host, connect to remote PulseAudio
export PULSE_SERVER=tcp:wireless_go_host:4713

# Then run containers normally
docker-compose up
```

### Snapserver on Different Host

If you want Snapserver on dedicated hardware:

```bash
# In docker-compose.yml, configure to connect to remote PulseAudio:
snapserver:
  environment:
    - PULSE_SERVER=tcp:wireless_go_host:4713
```

## Troubleshooting Advanced Issues

### "Module already loaded" Errors

PulseAudio modules persist between restarts:

```bash
# Unload all wirelessgo modules first
pactl unload-module module-null-sink

# Or identify specific module IDs
pactl list short modules | grep null-sink
pactl unload-module [ID]
```

### High Latency Issues

Check multiple sources:

```bash
# PulseAudio latency
pactl list sinks | grep latency

# Snapserver latency  
snapstatus localhost | grep latency

# Network latency (ping test)
ping -c 10 client_hostname

# Audio device latency
cat /proc/asound/cards
```

### Audio Dropouts or Glitches

```bash
# Check for buffer underruns in PulseAudio
journalctl -u pulseaudio.service -n 50 --follow

# Monitor CPU usage
top -p $(pgrep -f snapserver)

# Check disk I/O
iostat -x 1
```

### Source Not Detected

```bash
# List all sources
pactl list sources

# Filter by name
pactl list sources | grep -A3 "Name:"

# Check USB devices
lsusb | grep -i wireless

# Use dmesg for USB detection
dmesg | tail -20 | grep -i usb
```

## Rollback & Recovery

### Restore to Working State

```bash
# Stop everything
docker-compose down

# Remove config (will be recreated from templates)
rm ~/ovos-docker-compose/.env ~/ovos-docker-compose/docker-compose.yml

# Restore from templates
cp ~/Batch_files/OVOSKlant/Mobile-mic/.env.template \
   ~/ovos-docker-compose/.env
cp ~/Batch_files/OVOSKlant/Mobile-mic/docker-compose.yml.template \
   ~/ovos-docker-compose/docker-compose.yml

# Start fresh
docker-compose up -d
```

### Reset Docker Images

If containers are corrupted:

```bash
# Remove and rebuild images
docker-compose down
docker rmi wirelessgo_monitor_img snapserver_img

# Rebuild from scripts
cd ~/Batch_files/OVOSKlant/Mobile-mic
./5.build-micspeaker-route.sh
./6.build-snapserver.sh

# Start
cd ~/ovos-docker-compose
docker-compose up -d
```

## Performance Metrics

Typical resource usage (expected values):

```
wirelessgo_monitor:
  CPU: 2-5% (depends on sample rate)
  Memory: 50-100 MB
  Network: ~200 kbps per client

snapserver:
  CPU: 5-15% (per stream)
  Memory: 100-200 MB
  Network: ~200 kbps per client per stream
```

If exceeding these, check:
- Sample rate (reduce from 48000 to 44100)
- Thread pool size in Snapserver
- Network codec (use opus for bandwidth-limited scenarios)

## Common Customizations

### Change Sample Rate

Edit 5.build-micspeaker-route.sh entrypoint:

```bash
# Find: SAMPLE_RATE = 48000
# Change to: SAMPLE_RATE = 44100
```

And parec command:
```bash
--rate=44100
```

### Add Multiple Wireless GO Devices

Repeat the SINKS_CONFIG pattern for multiple sources:

```python
# In wirelessgo_monitor.py, modify:
PULSE_SOURCES = [
    "alsa_input.usb-R__DE_Wireless_GO_RX",
    "alsa_input.usb-Second_Device_RX"
]

# Create separate monitoring threads
```

### Custom Audio Effects

Insert PulseAudio effects between sink and monitor:

```bash
# Load equalizer on virtual sink
pactl load-module module-equalizer-sink sink_master=virtual_sink_name

# Load volume/gain control
pactl load-module module-gain sink_master=virtual_sink_name gain=1.5
```

## References

- PulseAudio: `man pulseaudio`, `man pactl`
- Snapserver: `snapserver --help`, `man snapserver`
- Docker Compose: `docker-compose --help`
- ALSA: `man parec`, `man paplay`

---

**Always test config changes in development environment first!**

import os
import json
import time
import struct
import subprocess
import threading
import numpy as np
import redis

from ovos_utils.log import LOG
from ovos_plugin_manager.templates.phal import PHALPlugin
from ovos_plugin_manager.templates.base import PluginValidator


CONFIG_PATH = "/home/ovos/.config/SpeakerRouting/config.json"


# =====================================================
# VALIDATOR
# =====================================================
class SpeakerRoutingValidator(PluginValidator):
    def validate(self):
        if shutil.which("pactl"):
            return True
        LOG.error("SpeakerRoutingPHAL: pactl not found")
        return False


# =====================================================
# PLUGIN
# =====================================================
class SpeakerRoutingPHAL(PHALPlugin):
    validator = SpeakerRoutingValidator

    def __init__(self, bus=None, config=None):
        super().__init__(bus=bus, name="speaker-routing")

        self.config = self._load_or_create_config()

        # Audio monitor params
        self.monitor_seconds = self.config.get("monitor_seconds", 3)
        self.analysis_window_seconds = self.config.get("analysis_window_seconds", 1)
        audio_cfg = self.config.get("audio", {})
        self.sample_rate = audio_cfg.get("sample_rate", 48000)
        self.channels = audio_cfg.get("channels", 2)
        self.blocksize = audio_cfg.get("blocksize", 2048)
        self.threshold = audio_cfg.get("threshold", 1e-4)

        self.bytes_per_sample = 2
        self.blocks_per_window = int((self.sample_rate * self.analysis_window_seconds) / self.blocksize)
        self.frame_bytes = self.blocksize * self.channels * self.bytes_per_sample

        self.room_to_sink = self.config.get("mapping", {}).get("room_to_sink", {})

        # Default source/sink
        self.default_sink = self._get_default_sink()
        self.default_source = self._get_default_source()
        if not self.config.get("default_sink"):
            self.config["default_sink"] = self.default_sink
            self._save_config()
        self.original_sink = self.config["default_sink"]

        # Runtime state
        self.mic_room_state = {}  # dynamic
        self.monitoring = False
        self.waiting_for_tts = False

        # Redis pub/sub
        self._init_redis()

        # Register message bus events
        self._register_bus_events()

        LOG.info(f"SpeakerRoutingPHAL initialized: source={self.default_source}, sink={self.original_sink}")

    # -----------------------
    # CONFIG
    # -----------------------
    def _load_or_create_config(self):
        if not os.path.exists(CONFIG_PATH):
            LOG.info("Creating default SpeakerRouting config")
            os.makedirs(os.path.dirname(CONFIG_PATH), exist_ok=True)
            default = {
                "monitor_seconds": 3,
                "analysis_window_seconds": 1,
                "audio": {
                    "sample_rate": 48000,
                    "channels": 2,
                    "blocksize": 2048,
                    "threshold": 1e-4
                },
                "redis": {
                    "host": "localhost",
                    "port": 6379,
                    "channel": "mic_room_update"
                },
                "mapping": {
                    "room_to_sink": {
                        "living_room": "alsa_output.usb-LivingRoom",
                        "kitchen": "alsa_output.usb-Kitchen"
                    }
                },
                "default_sink": None
            }
            with open(CONFIG_PATH, "w") as f:
                json.dump(default, f, indent=2)
        with open(CONFIG_PATH) as f:
            return json.load(f)

    def _save_config(self):
        with open(CONFIG_PATH, "w") as f:
            json.dump(self.config, f, indent=2)

    # -----------------------
    # PULSEAUDIO HELPERS
    # -----------------------
    def _get_default_sink(self):
        return subprocess.check_output(["pactl", "get-default-sink"]).decode().strip()

    def _get_default_source(self):
        return subprocess.check_output(["pactl", "get-default-source"]).decode().strip()

    def _switch_sink(self, sink):
        LOG.info(f"Switching default sink → {sink}")
        subprocess.call(["pactl", "set-default-sink", sink])

    # -----------------------
    # REDIS PUB/SUB
    # -----------------------
    def _init_redis(self):
        rconf = self.config.get("redis", {})
        self.redis = redis.Redis(host=rconf.get("host", "localhost"),
                                 port=rconf.get("port", 6379),
                                 decode_responses=True)
        self.pubsub = self.redis.pubsub()
        self.pubsub.subscribe(rconf.get("channel", "mic_room_update"))
        threading.Thread(target=self._redis_listener, daemon=True).start()
        LOG.info("Redis pub/sub listener started")

    def _redis_listener(self):
        for msg in self.pubsub.listen():
            if msg["type"] != "message":
                continue
            try:
                data = json.loads(msg["data"])
                self.mic_room_state.update(data)
                LOG.info(f"Updated mic_room_state: {self.mic_room_state}")
            except Exception as e:
                LOG.error(f"Invalid Redis payload: {e}")

    # -----------------------
    # MESSAGE BUS
    # -----------------------
    def _register_bus_events(self):
        self.bus.on("recognizer_loop:wakeword", self._on_wakeword)
        self.bus.on("mycroft.audio.speech.end", self._on_tts_end)
        self.bus.on("ovos.audio.service.speech.end", self._on_tts_end)

    def _on_wakeword(self, _):
        if self.monitoring:
            LOG.info("Wakeword ignored — monitor already running")
            return
        LOG.info("Wakeword detected → starting dominant mic monitor")
        threading.Thread(target=self._monitor_dominant_mic, daemon=True).start()

    def _on_tts_end(self, _):
        LOG.info("TTS ended → restoring original sink")
        self._switch_sink(self.original_sink)
        self.waiting_for_tts = False

    # -----------------------
    # MIC → ROOM
    # -----------------------
    def get_room_for_mic(self, mic_name):
        return self.mic_room_state.get(mic_name)

    # -----------------------
    # DOMINANT MIC MONITOR
    # -----------------------
    def _monitor_dominant_mic(self):
        self.monitoring = True
        try:
            cmd = [
                "parec",
                "-d", self.default_source,
                "--format=s16le",
                f"--rate={self.sample_rate}",
                f"--channels={self.channels}"
            ]
            proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, bufsize=0)

            left_buffer, right_buffer = [], []
            start_time = time.time()
            best_left, best_right = 0.0, 0.0

            while time.time() - start_time < self.monitor_seconds:
                raw = proc.stdout.read(self.frame_bytes)
                if len(raw) < self.frame_bytes:
                    continue

                samples = np.array(
                    struct.unpack("<" + str(self.channels * self.blocksize) + "h", raw),
                    dtype=np.float32
                ) / 32768.0

                left_buffer.append(samples[0::2])
                right_buffer.append(samples[1::2])

                if len(left_buffer) < self.blocks_per_window:
                    continue

                lw = np.concatenate(left_buffer[-self.blocks_per_window:])
                rw = np.concatenate(right_buffer[-self.blocks_per_window:])

                l_rms = np.sqrt(np.mean(lw**2))
                r_rms = np.sqrt(np.mean(rw**2))

                best_left = max(best_left, l_rms)
                best_right = max(best_right, r_rms)

            if best_left < self.threshold and best_right < self.threshold:
                LOG.info("No dominant mic detected (silence)")
                return

            dominant = "mic-left" if best_left > best_right else "mic-right"
            room = self.get_room_for_mic(dominant)
            if not room:
                LOG.info(f"No room mapped for {dominant}")
                return

            sink = self.room_to_sink.get(room)
            if not sink:
                LOG.info(f"No sink mapped for room {room}")
                return

            LOG.info(f"Dominant mic: {dominant} → room: {room} → sink: {sink}")
            self._switch_sink(sink)
            self.waiting_for_tts = True

        finally:
            proc.kill()
            self.monitoring = False
            LOG.info("Dominant mic monitor finished")

ARG TAG=0.1.0
ARG REGISTRY=docker.io/smartgic

FROM "${REGISTRY}/ovos-sound-base:${TAG}"

HEALTHCHECK --interval=60s --timeout=10s --retries=3 --start-period=60s \
  CMD ovos-hc -s voice || exit 1

ARG BUILD_DATE=unknown
ARG VERSION=unknown
ARG TAG
ARG REGISTRY
ARG USER=ovos

LABEL org.opencontainers.image.title="Open Voice OS OCI listener image (Dinkum implementation)"
LABEL org.opencontainers.image.description="The speech client is responsible for loading wakeword engines and streaming audio"
LABEL org.opencontainers.image.version="${VERSION}"
LABEL org.opencontainers.image.created="${BUILD_DATE}"
LABEL org.opencontainers.image.documentation="https://openvoiceos.github.io/community-docs"
LABEL org.opencontainers.image.source="https://github.com/OpenVoiceOS/ovos-docker"
LABEL org.opencontainers.image.vendor="Open Voice OS"
LABEL org.opencontainers.image.licenses="Apache-2.0"
LABEL org.opencontainers.image.authors="Open Voice OS Community"
LABEL org.opencontainers.image.base.name="${REGISTRY}/ovos-sound-base:${TAG}"

COPY files/requirements.txt /tmp/requirements.txt
COPY --chmod=0755 files/entrypoint.sh /usr/local/bin/entrypoint.sh

USER root
SHELL ["/bin/bash", "-c"]

RUN apt-get update \
  && apt-get install -y --no-install-recommends \
     portaudio19-dev \
     libpulse-dev \
     build-essential \
     python3-dev \
  && uv pip install -f 'https://whl.smartgic.io/' tflite_runtime \
  && uv pip install -r /tmp/requirements.txt \
       -c https://raw.githubusercontent.com/OpenVoiceOS/ovos-requirements/main/constraints.txt \
  \
  # 🔹 EXTRA: Precise ONNX wakeword plugin, werkt alleen in build niet met compose image
  # mogelijke oplossing is in build deze in requirements te zetten. Dan pip tijdens build en niet runtime
  #  && /home/ovos/.venv/bin/pip install ovos-ww-plugin-precise-onnx
  \
  && mkdir -p \
     "/home/${USER}/.local/share/vosk" \
     "/home/${USER}/.local/share/precise-onnx" \
  && chown "${USER}:${USER}" -R "/home/${USER}" \
  \
  && apt-get --purge remove -y \
     portaudio19-dev \
     libpulse-dev \
     build-essential \
     python3-dev \
  && apt-get --purge autoremove -y \
  && apt-get clean \
  && rm -rf \
     /var/lib/apt/lists/* \
     /var/cache/apt/archives/* \
     /var/log/{apt,dpkg.log} \
     /tmp/*

USER "${USER}"

ENTRYPOINT ["/bin/bash", "/usr/local/bin/entrypoint.sh"]
WORKDIR "/home/${USER}"
# syntax=docker/dockerfile:1.7
#
# Images for the self-hosted stack (deploy/compose.yaml).
#
#   target        image                         contents
#   platform      glob2-platform                platform-api, platform-worker, crash-worker and the operator CLI
#   skin-render-worker glob2-skin-render-worker   isolated OpenGL sprite generation
#   music-worker  glob2-music-worker            isolated community audio conversion
#   engine-agent  glob2-engine-agent:<simver>   engine-agent + headless glob2 + data (one per sim version)
#   relay         glob2-relay                   glob2-relay
#   caddy         glob2-caddy                   Caddy + Caddyfile + built apps/web
#
# Build stages: source → cpp-base → relay-build; engine-source
# → engine-build; node-deps → web-build / platform-runtime-deps; crash-tools.

ARG NODE_IMAGE=node:24.23.0-bookworm-slim
ARG UBUNTU_IMAGE=ubuntu:24.04
ARG CADDY_IMAGE=caddy:2.11.4-alpine
ARG RUST_IMAGE=rust:1.99.1-slim-bookworm

# ---------------------------------------------------------------- C++ build

# The repository as a stage, so a build can swap in another source tree for the
# engine (see engine-source below).
FROM scratch AS source
COPY . /

FROM ${UBUNTU_IMAGE} AS cpp-deps
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates ccache git g++ make nasm python3 python3-venv ninja-build scons pkg-config cmake libfreetype-dev libopusfile-dev libopus-dev libogg-dev libspeex-dev \
    libboost-dev libssl-dev zlib1g-dev \
    libx11-dev libxext-dev libxcursor-dev libxi-dev libxrandr-dev libxfixes-dev libxss-dev libxtst-dev \
    libfribidi-dev libpcre3-dev libgl1-mesa-dev libglu1-mesa-dev libepoxy-dev \
    && rm -rf /var/lib/apt/lists/*
COPY deploy/source-identity.sh /usr/local/bin/source-identity
# The C++ builds compile through ccache (CMakeLists.txt uses it when installed)
# into a cache mount shared by every C++ stage of a builder. Content-checked, so a
# hit is the object the same compiler makes from the same preprocessed source.
# deploy-online.yml carries it between CI runs (deploy/ccache.Dockerfile).
# The launcher variables also send the pinned SDL3 family's CMake builds
# (sdl3_dependencies.py) through it; glob2's own build then keeps that launcher.
# GLOB2_DEV_HOME, the development store (buildsys/dev_store.py), keeps the
# content-keyed runtime-asset export (buildsys/shared_assets.py) and the pinned
# dependency prefixes; on its own cache mount, an unchanged export or prefix is
# reused instead of rebuilt (the asset export alone takes about 20 minutes).
ENV CCACHE_DIR=/ccache CCACHE_MAXSIZE=6G CCACHE_COMPILERCHECK=content CCACHE_COMPRESS=true \
    CMAKE_C_COMPILER_LAUNCHER=ccache CMAKE_CXX_COMPILER_LAUNCHER=ccache GLOB2_DEV_HOME=/glob2-dev
WORKDIR /source

FROM cpp-deps AS cpp-base
COPY --from=source / /source
RUN source-identity

FROM cpp-base AS relay-build
ARG JOBS=4
ARG TARGETARCH
# The relay links no SDL library but compiles against SDL3's headers (libgag
# types), so it builds the same pinned SDL3 prefix as the other C++ targets.
ENV GLOB2_SDL3_PREFIX=/source/build/sdl3/prefix
RUN --mount=type=cache,id=glob2-relay-build-${TARGETARCH},target=/source/build,sharing=locked \
    --mount=type=cache,id=glob2-ccache-${TARGETARCH},target=/ccache,sharing=locked \
    --mount=type=cache,id=glob2-dev-${TARGETARCH},target=/glob2-dev,sharing=locked \
    python3 buildsys/sdl3_dependencies.py --prefix "$GLOB2_SDL3_PREFIX" --work /source/build/sdl3/sources --jobs ${JOBS} && \
    python3 tools/dev_build.py role=relay release=1 -j${JOBS} build/linux/relay/release/src/glob2-relay && \
    mkdir -p /output && cp build/linux/relay/release/src/glob2-relay /output/ && \
    strip /output/glob2-relay

# The engine's source tree: this repository by default. To build an engine
# agent for another (older) sim version, pass that release's checkout (trees
# from before the CMake build, which keep the build scripts in scons/, still build with SCons):
#   docker buildx build --build-context engine-source=../glob2-old --target engine-agent …
FROM source AS engine-source

# The headless engine is the ordinary client binary run with SDL's dummy
# drivers. Its content/data/ is what the sim version's data hash covers, computed with
# this repository's deploy/sim_version.py.
FROM cpp-deps AS engine-build
ARG JOBS=4
ARG TARGETARCH
ARG GLOB2_SIM_VERSION=
COPY --from=engine-source / /source
COPY deploy/sim_version.py /usr/local/bin/glob2-sim-version
RUN source-identity
# The pinned SDL3 family is built into a prefix
# and shipped next to the binary, which finds it through $ORIGIN/../lib/glob2.
ENV GLOB2_SDL3_PREFIX=/source/build/sdl3/prefix
RUN --mount=type=cache,id=glob2-engine-build-${TARGETARCH},target=/source/build,sharing=locked \
    --mount=type=cache,id=glob2-ccache-${TARGETARCH},target=/ccache,sharing=locked \
    --mount=type=cache,id=glob2-dev-${TARGETARCH},target=/glob2-dev,sharing=locked \
    tools=buildsys; [ -d buildsys ] || tools=scons; \
    python3 "$tools/sdl3_dependencies.py" --prefix "$GLOB2_SDL3_PREFIX" --work /source/build/sdl3/sources --jobs ${JOBS} && \
    if [ -f buildsys/cmake_generate.py ]; then \
        python3 tools/dev_build.py release=1 -j${JOBS} build/linux/client/release/src/glob2; \
    else \
        scons release=1 server=0 -j${JOBS} build/linux/client/release/src/glob2; \
    fi && \
    mkdir -p /output/bin /output/lib/glob2 /output/share && \
    cp build/linux/client/release/src/glob2 /output/bin/ && strip /output/bin/glob2 && \
    cp -a build/sdl3/prefix/lib/libSDL3* build/sdl3/prefix/lib/libharfbuzz* /output/lib/glob2/ && \
    cp -a build/sdl3/prefix/share/licenses /output/licenses && \
    cp -a build/linux/client/release/runtime-assets/. /output/share/ && \
    find /output/share -name SConscript -delete && \
    python3 /usr/local/bin/glob2-sim-version /source --expect "${GLOB2_SIM_VERSION}" > /output/sim-version && \
    python3 /usr/local/bin/glob2-sim-version /source --hash-only > /output/sim-data-hash && \
    echo "sim version $(cat /output/sim-version)"

# ---------------------------------------------------------------- Node build

FROM ${NODE_IMAGE} AS node-deps
ARG GLOB2_DESIGN_SYSTEM_SHA
ENV GLOB2_DESIGN_SYSTEM_SHA=${GLOB2_DESIGN_SYSTEM_SHA}
LABEL org.glob2.design-system-revision=${GLOB2_DESIGN_SYSTEM_SHA}
RUN apt-get update && apt-get install -y --no-install-recommends git ca-certificates && rm -rf /var/lib/apt/lists/*
WORKDIR /app/services/online
# Manifests first, so dependency layers survive source edits.
COPY services/online/package.json services/online/package-lock.json ./
COPY services/online/scripts/design-system.mjs scripts/design-system.mjs
COPY services/online/packages/protocol/package.json packages/protocol/
COPY services/online/packages/db/package.json packages/db/
COPY services/online/packages/core/package.json packages/core/
COPY services/online/packages/play/package.json packages/play/
COPY services/online/packages/engine/package.json packages/engine/
COPY services/online/packages/hive/package.json packages/hive/
COPY services/online/packages/billing/package.json packages/billing/
COPY services/online/packages/map-studio/package.json packages/map-studio/
COPY services/online/packages/music/package.json packages/music/
COPY services/online/packages/music-studio/package.json packages/music-studio/
COPY services/online/packages/terrain-studio/package.json packages/terrain-studio/
COPY services/online/packages/building-studio/package.json packages/building-studio/
COPY services/online/apps/ai-building-worker/package.json apps/ai-building-worker/
COPY services/online/apps/ai-terrain-worker/package.json apps/ai-terrain-worker/
COPY services/online/apps/ai-music-worker/package.json apps/ai-music-worker/
COPY services/online/apps/music-worker/package.json apps/music-worker/
COPY services/online/apps/skin-render-worker/package.json apps/skin-render-worker/
COPY services/online/apps/ai-map-worker/package.json apps/ai-map-worker/
COPY services/online/apps/api/package.json apps/api/
COPY services/online/apps/worker/package.json apps/worker/
COPY services/online/apps/crash-worker/package.json apps/crash-worker/
COPY services/online/apps/engine-agent/package.json apps/engine-agent/
COPY services/online/apps/web/package.json apps/web/
RUN --mount=type=cache,id=glob2-npm,target=/root/.npm test -n "$GLOB2_DESIGN_SYSTEM_SHA" && npm ci --no-audit --no-fund && node scripts/design-system.mjs

FROM cpp-base AS music-web-build
RUN apt-get update && apt-get install -y --no-install-recommends autoconf automake libtool xz-utils && rm -rf /var/lib/apt/lists/*
RUN python3 tools/music/build_web.py

FROM node-deps AS web-build
# Optional links from the web app to a separately hosted public website and its
# download page (docs/hosting/README.md); empty keeps the defaults.
ARG GLOB2_WEBSITE_URL=
ARG GLOB2_DOWNLOAD_URL=
COPY services/online/ ./
COPY examples/javascript /app/examples/javascript
COPY content/data/generators/toolkit.d.ts /app/content/data/generators/toolkit.d.ts
COPY content/data/fonts/scripts /app/content/data/fonts/scripts
COPY content/data/fonts/LICENSE-Noto.txt /app/content/data/fonts/LICENSE-Noto.txt
COPY content/data/fonts/LICENSE-DejaVu.txt /app/content/data/fonts/LICENSE-DejaVu.txt
COPY content/data/fonts/LICENSE-Droid.txt /app/content/data/fonts/LICENSE-Droid.txt
COPY platforms/web/assets/sans-core.ttf /app/platforms/web/assets/sans-core.ttf
# Colony Studio imports the game's material shader raw (materialShader.ts).
COPY libs/gag/shaders /app/libs/gag/shaders
# Set authoring and Terrain Studio import the shared resource registry.
COPY content/data/resources/registry.json /app/content/data/resources/registry.json
COPY --from=music-web-build /source/services/online/apps/web/public/music/decoder.js apps/web/public/music/decoder.js
COPY --from=music-web-build /source/services/online/apps/web/public/music/decoder.wasm apps/web/public/music/decoder.wasm
RUN VITE_WEBSITE_URL="$GLOB2_WEBSITE_URL" VITE_DOWNLOAD_URL="$GLOB2_DOWNLOAD_URL" \
    npm exec --workspace @glob2/web -- vite build

FROM node-deps AS platform-runtime-deps
RUN --mount=type=cache,id=glob2-npm,target=/root/.npm npm ci --omit=dev --no-audit --no-fund && node scripts/design-system.mjs
COPY services/online/tsconfig.base.json services/online/tsconfig.json ./
COPY services/online/packages packages
COPY services/online/apps/api apps/api
COPY services/online/apps/worker apps/worker
COPY services/online/apps/crash-worker apps/crash-worker
COPY services/online/apps/music-worker apps/music-worker
COPY services/online/apps/skin-render-worker apps/skin-render-worker
COPY services/online/apps/engine-agent apps/engine-agent
COPY services/online/apps/ai-map-worker apps/ai-map-worker
COPY services/online/apps/ai-music-worker apps/ai-music-worker
COPY services/online/apps/ai-terrain-worker apps/ai-terrain-worker
COPY services/online/apps/ai-building-worker apps/ai-building-worker
# Server-rendered account and invite pages use the approved script fonts.
COPY content/data/fonts/scripts /app/content/data/fonts/scripts
COPY content/data/fonts/LICENSE-Noto.txt /app/content/data/fonts/LICENSE-Noto.txt
COPY content/data/fonts/LICENSE-DejaVu.txt /app/content/data/fonts/LICENSE-DejaVu.txt
COPY content/data/fonts/LICENSE-Droid.txt /app/content/data/fonts/LICENSE-Droid.txt
COPY platforms/web/assets/sans-core.ttf /app/platforms/web/assets/sans-core.ttf
# Node strips types at run time; tests and the web sources are not needed.
RUN rm -rf packages/*/test apps/*/test && \
    find packages apps -name '*.test.ts' -delete

# ---------------------------------------------------------------- crash tools

# minidump-stackwalk from rust-minidump (MIT; docs/multiplayer/crash-reports.md)
# for the crash worker, built from its checksum-verified source release with its
# own lockfile. The stage runs on the build machine and cross-compiles for the
# image's architecture (the release ships no arm64 Linux binary), so arm64
# images need no emulated Rust build. The Rust image's Debian release matches
# NODE_IMAGE's, so the binary links against the same glibc.
FROM --platform=$BUILDPLATFORM ${RUST_IMAGE} AS crash-tools
ARG TARGETARCH
ARG MINIDUMP_STACKWALK_VERSION=0.27.0
ARG MINIDUMP_STACKWALK_SOURCE_SHA256=588eecc275b83736307b9e96845837d9872117c9520b123f11c8a107cffc9660
RUN --mount=type=cache,id=glob2-cargo-registry,target=/usr/local/cargo/registry \
    --mount=type=cache,id=glob2-crash-tools-${TARGETARCH},target=/build/target \
    set -eu; \
    case "$TARGETARCH" in \
      amd64) target=x86_64-unknown-linux-gnu; triple=x86_64-linux-gnu ;; \
      arm64) target=aarch64-unknown-linux-gnu; triple=aarch64-linux-gnu ;; \
      *) echo "crash-tools: unsupported architecture $TARGETARCH" >&2; exit 1 ;; \
    esac; \
    if [ "$(dpkg --print-architecture)" = "$TARGETARCH" ]; then packages=gcc; linker=gcc; \
    else packages="gcc-$(echo "$triple" | tr _ -) libc6-dev-$TARGETARCH-cross"; linker="$triple-gcc"; fi; \
    apt-get update; \
    apt-get install -y --no-install-recommends ca-certificates curl libc6-dev $packages; \
    rm -rf /var/lib/apt/lists/*; \
    rustup target add "$target"; \
    curl -fsSL -o /tmp/source.tar.gz \
      "https://github.com/rust-minidump/rust-minidump/releases/download/v$MINIDUMP_STACKWALK_VERSION/source.tar.gz"; \
    echo "$MINIDUMP_STACKWALK_SOURCE_SHA256  /tmp/source.tar.gz" | sha256sum -c -; \
    mkdir -p /src; tar -xzf /tmp/source.tar.gz -C /src --strip-components=1; \
    upper="$(echo "$target" | tr a-z- A-Z_)"; \
    export "CARGO_TARGET_${upper}_LINKER=$linker" "CC_$(echo "$target" | tr - _)=$linker"; \
    cd /src; \
    cargo build --locked --release --package minidump-stackwalk --target "$target" --target-dir /build/target; \
    install -D -m 755 "/build/target/$target/release/minidump-stackwalk" /out/minidump-stackwalk

# ---------------------------------------------------------------- runtime images

# platform-api (default command), platform-worker (`node apps/worker/src/main.ts`)
# and the operator CLI (`platform …`).
FROM ${NODE_IMAGE} AS platform
ARG GLOB2_DESIGN_SYSTEM_SHA
LABEL org.glob2.design-system-revision=${GLOB2_DESIGN_SYSTEM_SHA}
RUN groupadd --gid 10001 glob2 && useradd --uid 10001 --gid 10001 --no-create-home --home-dir /nonexistent glob2 && \
    mkdir -p /var/lib/glob2/blobs /var/lib/glob2/keys /var/lib/glob2/relay /var/lib/glob2/engine-agent \
      /var/lib/glob2/db/migrator /var/lib/glob2/db/api /var/lib/glob2/db/worker /etc/glob2 \
      /var/cache/glob2-crash-symbols && \
    chown -R 10001:10001 /var/lib/glob2 /var/cache/glob2-crash-symbols && \
    chmod 700 /var/lib/glob2/keys /var/lib/glob2/relay /var/lib/glob2/engine-agent /var/lib/glob2/db/*
COPY --from=platform-runtime-deps /app/services/online /app/services/online
COPY --from=crash-tools /out/minidump-stackwalk /usr/local/bin/minidump-stackwalk
COPY --from=platform-runtime-deps /app/content/data/fonts /app/content/data/fonts
COPY --from=platform-runtime-deps /app/platforms/web/assets /app/platforms/web/assets
COPY examples/javascript /app/examples/javascript
COPY content/data/resources/registry.json /app/content/data/resources/registry.json
COPY docs/scripting/javascript.md docs/scripting/javascript-api.md /app/docs/scripting/
COPY docs/map-generators/javascript.md /app/docs/map-generators/javascript.md
COPY content/data/generators/toolkit.d.ts /app/content/data/generators/toolkit.d.ts
COPY content/data/generators/examples/swamp /app/content/data/generators/examples/swamp
COPY deploy/platform-init.sh /usr/local/bin/glob2-platform-init
RUN printf '#!/bin/sh\nexec node /app/services/online/apps/api/src/cli.ts "$@"\n' > /usr/local/bin/platform && \
    chmod 755 /usr/local/bin/platform /usr/local/bin/glob2-platform-init
ENV NODE_ENV=production \
    HTTP_HOST=0.0.0.0 \
    HTTP_PORT=8080 \
    BLOB_STORE=fs \
    BLOB_DIR=/var/lib/glob2/blobs \
    JWT_KEYS_DIR=/var/lib/glob2/keys
WORKDIR /app/services/online
USER 10001:10001
EXPOSE 8080
CMD ["node", "apps/api/src/main.ts"]

FROM ${UBUNTU_IMAGE} AS relay
COPY content/data/mldsa-native-license.txt /usr/local/share/licenses/mldsa-native.txt
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates libssl3t64 wget \
    && rm -rf /var/lib/apt/lists/* \
    && groupadd --gid 10001 glob2 && useradd --uid 10001 --gid 10001 --no-create-home --home-dir /nonexistent glob2 \
    && mkdir -p /var/lib/glob2/relay /var/spool/glob2-relay \
    && chown 10001:10001 /var/lib/glob2/relay /var/spool/glob2-relay && chmod 700 /var/lib/glob2/relay
COPY --from=relay-build /output/glob2-relay /usr/local/bin/
COPY deploy/relay-entrypoint.sh /usr/local/bin/glob2-relay-entrypoint
ENV GLOB2_RELAY_PORT=7495 \
    GLOB2_RELAY_SPOOL_DIR=/var/spool/glob2-relay
USER 10001:10001
EXPOSE 7495
ENTRYPOINT ["/usr/local/bin/glob2-relay-entrypoint"]
CMD ["glob2-relay"]

# One image per sim version. Node comes from the official image's binary, so
# glob2 runs on the glibc it was built against.
FROM ${NODE_IMAGE} AS node-binary
FROM ${UBUNTU_IMAGE} AS engine-agent
ARG GLOB2_SIM_VERSION=
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates bubblewrap \
    libfreetype6 libopusfile0 libopus0 libogg0 libspeex1 libfribidi0 libpcre3 libepoxy0 \
    libgl1 libglu1-mesa libssl3t64 zlib1g \
    && rm -rf /var/lib/apt/lists/* \
    && groupadd --gid 10001 glob2 && useradd --uid 10001 --gid 10001 --no-create-home --home-dir /nonexistent glob2 \
    && mkdir -p /var/lib/glob2/engine-agent && chown 10001:10001 /var/lib/glob2/engine-agent \
    && chmod 700 /var/lib/glob2/engine-agent
COPY --from=node-binary /usr/local/bin/node /usr/local/bin/node
COPY --from=platform-runtime-deps /app/services/online /app/services/online
COPY --from=platform-runtime-deps /app/content/data/fonts /app/content/data/fonts
COPY --from=platform-runtime-deps /app/platforms/web/assets /app/platforms/web/assets
COPY examples/javascript /app/examples/javascript
COPY content/data/resources/registry.json /app/content/data/resources/registry.json
COPY docs/scripting/javascript.md docs/scripting/javascript-api.md /app/docs/scripting/
COPY --from=engine-build /output/bin/glob2 /opt/glob2/bin/glob2
COPY --from=engine-build /output/lib/glob2 /opt/glob2/lib/glob2
COPY --from=engine-build /output/licenses /usr/local/share/licenses
COPY --from=engine-build /output/share /opt/glob2/share
COPY --from=engine-build /output/sim-version /output/sim-data-hash /opt/glob2/
COPY deploy/engine-agent-entrypoint.sh /usr/local/bin/glob2-engine-agent-entrypoint
LABEL org.glob2.sim-version="${GLOB2_SIM_VERSION}"
ENV NODE_ENV=production \
    ENGINE_BINARY=/opt/glob2/bin/glob2 \
    ENGINE_WORKDIR=/opt/glob2/share \
    ENGINE_SCRATCH_DIR=/tmp
WORKDIR /app/services/online
USER 10001:10001
ENTRYPOINT ["/usr/local/bin/glob2-engine-agent-entrypoint"]
CMD ["node", "apps/engine-agent/src/main.ts"]

# Optional authoring service. Sources/descriptions and binary come from the same engine context.
FROM engine-agent AS ai-map-worker
USER root
RUN apt-get update && apt-get install -y --no-install-recommends python3 python3-pil \
    && rm -rf /var/lib/apt/lists/*
COPY --from=engine-source /src/map/generator/generators /opt/glob2/share/src/map/generator/generators
COPY --from=engine-source /.agents/skills/glob2-map-design/references /opt/glob2/share/.agents/skills/glob2-map-design/references
ENV GLOB2_SOURCE_DIR=/opt/glob2/share
USER 10001:10001
CMD ["node", "apps/ai-map-worker/src/main.ts"]

# Terrain Studio shares the engine validator and pinned material production helpers.
FROM engine-agent AS ai-terrain-worker
USER root
RUN apt-get update && apt-get install -y --no-install-recommends python3 python3-venv \
    && rm -rf /var/lib/apt/lists/* \
    && python3 -m venv /opt/terrain
COPY tools/asset-requirements.txt /tmp/terrain-requirements.txt
RUN /opt/terrain/bin/pip install --no-cache-dir -r /tmp/terrain-requirements.txt
COPY tools/artwork/material_tiles.py tools/artwork/terrain_studio.py /opt/glob2/share/tools/artwork/
ENV GLOB2_SOURCE_DIR=/opt/glob2/share TERRAIN_PYTHON=/opt/terrain/bin/python
USER 10001:10001
HEALTHCHECK --interval=30s --timeout=5s --start-period=60s CMD node -e "const t=Number(require('fs').readFileSync('/tmp/glob2-ai-terrain-health','utf8'));process.exit(Date.now()-t<90000?0:1)"
CMD ["node", "apps/ai-terrain-worker/src/main.ts"]

# Building authoring uses the matching native catalog validator and source examples.
FROM engine-agent AS ai-building-worker
USER root
COPY docs/features/building-catalogs.md docs/features/building-semantics.md docs/features/building-authoring.md docs/features/resource-catalogs.md /opt/glob2/share/docs/features/
COPY content/data/gfx/inn0b0.png content/data/gfx/inn0b0r.png content/data/gfx/hosp0b0.png content/data/gfx/hosp0b0r.png content/data/gfx/defencetower0b0.png content/data/gfx/defencetower0b0r.png /opt/glob2/share/studio/building-references/
ENV GLOB2_SOURCE_DIR=/opt/glob2/share
USER 10001:10001
HEALTHCHECK --interval=30s --timeout=5s --start-period=60s CMD node -e "const t=Number(require('fs').readFileSync('/tmp/glob2-ai-building-health','utf8'));process.exit(Date.now()-t<90000?0:1)"
CMD ["node", "apps/ai-building-worker/src/main.ts"]

FROM ${CADDY_IMAGE} AS caddy
ARG GLOB2_DESIGN_SYSTEM_SHA
LABEL org.glob2.design-system-revision=${GLOB2_DESIGN_SYSTEM_SHA}
RUN setcap -r /usr/bin/caddy && chown -R 10001:10001 /data /config
USER 10001:10001
COPY deploy/Caddyfile /etc/caddy/Caddyfile
COPY --from=web-build /app/services/online/apps/web/dist /srv/web
# The WebAssembly client is mounted at /srv/play (see docs/hosting/README.md).

# Community music conversion runs independently of simulation-version agents.
FROM platform AS music-worker
USER root
RUN apt-get update && apt-get install -y --no-install-recommends ffmpeg python3 python3-numpy python3-scipy python3-soundfile python3-pip python3-venv && rm -rf /var/lib/apt/lists/*
RUN python3 -m venv --system-site-packages /opt/music && /opt/music/bin/pip install --no-cache-dir pyloudnorm==0.1.1
COPY tools/encode_music.py /app/tools/encode_music.py
COPY tools/music/glob2music /app/tools/music/glob2music
ENV MUSIC_PYTHON=/opt/music/bin/python
USER 10001:10001
HEALTHCHECK --interval=30s --timeout=5s --start-period=60s CMD node -e "const t=Number(require('fs').readFileSync('/tmp/glob2-music-worker-health','utf8'));process.exit(Date.now()-t<90000?0:1)"
CMD ["node", "apps/music-worker/src/main.ts"]

# Presentation baking uses the production client GL renderer under llvmpipe.
FROM engine-agent AS skin-render-worker
USER root
RUN apt-get update && apt-get install -y --no-install-recommends libgl1 libglu1-mesa libepoxy0 libgl1-mesa-dri libx11-6 libxext6 libxcursor1 libxi6 libxrandr2 libxfixes3 libxss1 libxtst6 xvfb xauth && rm -rf /var/lib/apt/lists/*
ENV LD_LIBRARY_PATH=/opt/glob2/lib/glob2 SDL_VIDEODRIVER=x11 LIBGL_ALWAYS_SOFTWARE=1 LP_NUM_THREADS=2
USER 10001:10001
HEALTHCHECK --interval=30s --timeout=5s --start-period=60s CMD node -e "const t=Number(require('fs').readFileSync('/tmp/glob2-skin-render-health','utf8'));process.exit(Date.now()-t<90000?0:1)"
COPY deploy/skin-render-entrypoint.sh /usr/local/bin/glob2-skin-render-entrypoint
ENTRYPOINT ["/usr/local/bin/glob2-skin-render-entrypoint"]
CMD ["node", "apps/skin-render-worker/src/main.ts"]

# Optional CPU-only composition service. No models, CUDA, or engine binary.
FROM ${UBUNTU_IMAGE} AS ai-music-runtime
USER root
ARG TARGETARCH
RUN test "$TARGETARCH" = amd64 && apt-get update && apt-get install -y --no-install-recommends \
    ffmpeg python3 python3-pip python3-venv bubblewrap util-linux cmake g++ make pkg-config \
    libsndfile1-dev libx11-6 libxext6 libfreetype6 libfontconfig1 libglib2.0-0 ca-certificates \
    && rm -rf /var/lib/apt/lists/*
COPY tools/music/requirements.txt tools/music/requirements-synth.txt /tmp/music-requirements/
RUN python3 -m venv /opt/music && /opt/music/bin/pip install --no-cache-dir -r /tmp/music-requirements/requirements-synth.txt
COPY tools/music/glob2music /app/tools/music/glob2music
COPY tools/music/sets /app/tools/music/sets
COPY tools/music/requirements.txt tools/music/requirements-synth.txt /app/tools/music/
COPY tools/encode_music.py /app/tools/encode_music.py
COPY docs/assets/music-style-guide.md /app/docs/assets/music-style-guide.md
ENV PYTHONPATH=/app/tools/music MUSIC_ROOT=/app/tools/music MUSIC_ASSETS=/opt/music-assets MUSIC_PYTHON=/opt/music/bin/python
RUN --mount=type=cache,id=glob2-music-assets,target=/var/cache/glob2music \
    /opt/music/bin/python -m glob2music.studio.install_assets /var/cache/glob2music && \
    cp -a /var/cache/glob2music /opt/music-assets

# The child filesystem omits /etc. Canonicalize distro library alternatives so
# FFmpeg's transitive BLAS/LAPACK dependencies resolve entirely beneath /usr.
RUN find /usr/lib -type l -lname '/etc/alternatives/*' -exec sh -ec \
    'for link do target="$(readlink -f "$link")"; case "$target" in /usr/*) ;; *) exit 1;; esac; ln -sf "$target" "$link"; done' sh {} +

FROM ai-music-runtime AS ai-music-worker
ARG GLOB2_DESIGN_SYSTEM_SHA
LABEL org.glob2.design-system-revision=${GLOB2_DESIGN_SYSTEM_SHA}
COPY --from=node-binary /usr/local/bin/node /usr/local/bin/node
RUN groupadd --gid 10001 glob2 && useradd --uid 10001 --gid 10001 --no-create-home --home-dir /nonexistent glob2 && \
    mkdir -p /var/lib/glob2/blobs && chown 10001:10001 /var/lib/glob2/blobs
COPY --from=platform-runtime-deps /app/services/online /app/services/online
COPY --from=platform-runtime-deps /app/content/data/fonts /app/content/data/fonts
COPY --from=platform-runtime-deps /app/platforms/web/assets /app/platforms/web/assets
# Shared protocol set-authoring imports the registry when the worker starts.
COPY content/data/resources/registry.json /app/content/data/resources/registry.json
ENV NODE_ENV=production BLOB_STORE=fs BLOB_DIR=/var/lib/glob2/blobs
WORKDIR /app/services/online
USER 10001:10001
HEALTHCHECK --interval=30s --timeout=5s --start-period=120s CMD node -e "const t=Number(require('fs').readFileSync('/tmp/glob2-ai-music-health','utf8'));process.exit(Date.now()-t<90000?0:1)"
CMD ["node", "apps/ai-music-worker/src/main.ts"]

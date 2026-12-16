# syntax=docker/dockerfile:1.7
#
# Commit image for LiteRT-LM. Upstream builds with Bazel (or a CMake superbuild that clones
# TFLite/LiteRT/protobuf at build time); the fuzzed parsers (schema/core section parser,
# sync/ModelSync, runtime/util zip extractor, schema/core/litertlm_read) only need abseil, protobuf,
# flatbuffers, minizip/zlib, sentencepiece and a few LiteRT/TFLite sources, so those are cached here from the exact sources upstream's WORKSPACE
# pins, and mayhem/build.sh compiles the project sources against them offline.
FROM ghcr.io/savantenvs/base:20261023

ARG COMMIT
ARG REPO_URL
ARG SOURCE_DATE_EPOCH
ARG SANITIZER_FLAGS
ARG COVERAGE_FLAGS=
ARG MAYHEM_JOBS=

USER root
RUN [ -n "$SOURCE_DATE_EPOCH" ] && repro-sources-list.sh || true ; \
    apt-get update && apt-get install -yq --no-install-recommends \
      zlib1g-dev pkg-config cmake curl ca-certificates \
 && rm -rf /var/lib/apt/lists/*

# abseil-cpp: the release upstream's WORKSPACE pins (com_google_absl), same sha256.
ARG ABSL_VER=20260526.0
ARG ABSL_SHA256=6e1aee535473414164bf83e4ebc40240dec71a4701f8a642d906e95bea1aea0c
RUN d=/opt/toolchains/deps/abseil-cpp-${ABSL_VER} && mkdir -p "$d/src" /tmp/dep-build \
 && curl -fsSL -o /tmp/dep.tgz https://github.com/abseil/abseil-cpp/archive/${ABSL_VER}.tar.gz \
 && echo "${ABSL_SHA256}  /tmp/dep.tgz" | sha256sum -c - \
 && tar -xzf /tmp/dep.tgz --strip-components=1 -C "$d/src" \
 && cmake -S "$d/src" -B /tmp/dep-build -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DCMAKE_CXX_STANDARD=20 -DABSL_PROPAGATE_CXX_STD=ON -DBUILD_TESTING=OFF \
      -DABSL_BUILD_TESTING=OFF -DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
      -DCMAKE_C_FLAGS="-g -gdwarf-3" -DCMAKE_CXX_FLAGS="-g -gdwarf-3" \
      -DCMAKE_INSTALL_PREFIX="$d" -DCMAKE_INSTALL_LIBDIR=lib \
 && cmake --build /tmp/dep-build -j"$(nproc)" && cmake --install /tmp/dep-build \
 && rm -rf /tmp/dep-build /tmp/dep.tgz && chmod -R a+rX "$d"

# protobuf: the tag upstream's CMake superbuild pins (cmake/packages/protobuf/protobuf.cmake,
# LITERTLM_PROTOBUF_TAG v36.1), built against the abseil above. Gives protoc for runtime/proto/*.proto
# and libprotobuf for upstream's LlmMetadata parser (runtime/util/metadata_util.cc). Uninstrumented.
ARG PROTOBUF_VER=36.1
ARG PROTOBUF_SHA256=dc74fa582f559cbd31614ddfefb4868f43c919d7184bde514bb47f90c6025eb8
RUN d=/opt/toolchains/deps/protobuf-${PROTOBUF_VER} && mkdir -p "$d/src" /tmp/dep-build \
 && curl -fsSL -o /tmp/dep.tgz https://github.com/protocolbuffers/protobuf/releases/download/v${PROTOBUF_VER}/protobuf-${PROTOBUF_VER}.tar.gz \
 && echo "${PROTOBUF_SHA256}  /tmp/dep.tgz" | sha256sum -c - \
 && tar -xzf /tmp/dep.tgz --strip-components=1 -C "$d/src" \
 && cmake -S "$d/src" -B /tmp/dep-build -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DCMAKE_CXX_STANDARD=20 -Dprotobuf_BUILD_TESTS=OFF -Dprotobuf_BUILD_CONFORMANCE=OFF \
      -Dprotobuf_BUILD_EXAMPLES=OFF -Dprotobuf_ABSL_PROVIDER=package -Dprotobuf_BUILD_SHARED_LIBS=OFF \
      -Dprotobuf_INSTALL=ON -DCMAKE_PREFIX_PATH=/opt/toolchains/deps/abseil-cpp-${ABSL_VER} \
      -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
      -DCMAKE_C_FLAGS="-g -gdwarf-3" -DCMAKE_CXX_FLAGS="-g -gdwarf-3" \
      -DCMAKE_INSTALL_PREFIX="$d" -DCMAKE_INSTALL_LIBDIR=lib \
 && cmake --build /tmp/dep-build -j"$(nproc)" && cmake --install /tmp/dep-build \
 && rm -rf /tmp/dep-build /tmp/dep.tgz && chmod -R a+rX "$d"

# minizip: zlib-1.3.1/contrib/minizip, the archive upstream's WORKSPACE pins (@minizip).
ARG ZLIB_VER=1.3.1
ARG ZLIB_SHA256=9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23
RUN d=/opt/toolchains/deps/minizip-${ZLIB_VER} && mkdir -p "$d/src" "$d/include/minizip" "$d/lib" /tmp/dep-build \
 && curl -fsSL -o /tmp/dep.tgz https://zlib.net/fossils/zlib-${ZLIB_VER}.tar.gz \
 && echo "${ZLIB_SHA256}  /tmp/dep.tgz" | sha256sum -c - \
 && tar -xzf /tmp/dep.tgz --strip-components=1 -C "$d/src" \
 && cd /tmp/dep-build \
 && for f in ioapi unzip zip; do clang -O1 -g -gdwarf-3 -fPIC -c "$d/src/contrib/minizip/$f.c" -o $f.o; done \
 && ar rcs "$d/lib/libminizip.a" ioapi.o unzip.o zip.o \
 && cp "$d"/src/contrib/minizip/ioapi.h "$d"/src/contrib/minizip/unzip.h "$d"/src/contrib/minizip/zip.h "$d/include/minizip/" \
 && cd / && rm -rf /tmp/dep-build /tmp/dep.tgz && chmod -R a+rX "$d"

# flatbuffers: the release TFLite's checked-in schema_generated.h at LITERT_REF asserts (25.9.23).
# flatc for schema/core/litertlm_header_schema.fbs and the headers for every C++ target, so the
# project's generated header and TFLite's agree on one flatbuffers version.
ARG FLATBUFFERS_VER=25.9.23
ARG FLATBUFFERS_SHA256=9102253214dea6ae10c2ac966ea1ed2155d22202390b532d1dea64935c518ada
RUN d=/opt/toolchains/deps/flatbuffers-${FLATBUFFERS_VER} && mkdir -p "$d/src" /tmp/dep-build \
 && curl -fsSL -o /tmp/dep.tgz https://github.com/google/flatbuffers/archive/refs/tags/v${FLATBUFFERS_VER}.tar.gz \
 && echo "${FLATBUFFERS_SHA256}  /tmp/dep.tgz" | sha256sum -c - \
 && tar -xzf /tmp/dep.tgz --strip-components=1 -C "$d/src" \
 && cmake -S "$d/src" -B /tmp/dep-build -DCMAKE_BUILD_TYPE=Release -DFLATBUFFERS_BUILD_TESTS=OFF \
      -DCMAKE_INSTALL_PREFIX="$d" -DCMAKE_INSTALL_LIBDIR=lib \
 && cmake --build /tmp/dep-build -j"$(nproc)" && cmake --install /tmp/dep-build \
 && rm -rf /tmp/dep-build /tmp/dep.tgz && chmod -R a+rX "$d"

# sentencepiece: the release upstream's WORKSPACE pins (@sentencepiece v0.2.2), for
# schema/core/litertlm_read.cc's ReadAnySPTokenizer. Built against the abseil and protobuf above
# (not its bundled protobuf-lite, which collides with libprotobuf at link time). Its CMakeLists
# forces C++17; abseil 20260526 needs C++20 (std::*_ordering), so the standard is raised. Uninstrumented.
ARG SENTENCEPIECE_VER=0.2.2
ARG SENTENCEPIECE_SHA256=92381f713e094a15a1ccff1ac4a5315a4c4b82a99ac1332d6ac53c9dc8e1bcf1
RUN d=/opt/toolchains/deps/sentencepiece-${SENTENCEPIECE_VER} && mkdir -p "$d/src" "$d/lib" "$d/include" /tmp/dep-build \
 && curl -fsSL -o /tmp/dep.tgz https://github.com/google/sentencepiece/archive/refs/tags/v${SENTENCEPIECE_VER}.tar.gz \
 && echo "${SENTENCEPIECE_SHA256}  /tmp/dep.tgz" | sha256sum -c - \
 && tar -xzf /tmp/dep.tgz --strip-components=1 -C "$d/src" \
 && sed -i 's/set(CMAKE_CXX_STANDARD 17)/set(CMAKE_CXX_STANDARD 20)/' "$d/src/CMakeLists.txt" \
 && cmake -S "$d/src" -B /tmp/dep-build -DCMAKE_BUILD_TYPE=RelWithDebInfo -DSPM_ENABLE_SHARED=OFF \
      -DSPM_ABSL_PROVIDER=package -DSPM_PROTOBUF_PROVIDER=package \
      -DCMAKE_PREFIX_PATH="/opt/toolchains/deps/abseil-cpp-${ABSL_VER};/opt/toolchains/deps/protobuf-${PROTOBUF_VER}" \
      -DProtobuf_PROTOC_EXECUTABLE=/opt/toolchains/deps/protobuf-${PROTOBUF_VER}/bin/protoc \
      -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_C_FLAGS="-g -gdwarf-3" -DCMAKE_CXX_FLAGS="-g -gdwarf-3" \
 && cmake --build /tmp/dep-build -j"$(nproc)" --target sentencepiece-static \
 && cp /tmp/dep-build/src/libsentencepiece.a "$d/lib/" \
 && cp "$d"/src/src/sentencepiece_processor.h /tmp/dep-build/src/sentencepiece.pb.h \
       /tmp/dep-build/src/sentencepiece_model.pb.h "$d/include/" \
 && mkdir -p "$d/include/third_party" && ln -s /opt/toolchains/deps/abseil-cpp-${ABSL_VER}/include/absl "$d/include/third_party/absl" \
 && rm -rf /tmp/dep-build /tmp/dep.tgz && chmod -R a+rX "$d"

# LiteRT at upstream's LITERT_REF: the litert/ headers (support/util/status_macros.h includes
# litert_macros.h, header-only) and the tflite/ tree, from which build.sh compiles the handful of
# sources behind tflite::FlatBufferModel (model_builder_base, allocation, mmap_allocation,
# error/stderr reporters, minimal logging) that schema/core/litertlm_read.cc links.
ARG LITERT_REF=5d111371db1d24a5be7c32b9497f26e39cfedf31
ARG LITERT_SHA256=e11d5c7d5057bbccd964de0143fa02c741663b1b277b8fc6cfd5f925db728569
RUN d=/opt/toolchains/deps/litert-${LITERT_REF} && mkdir -p "$d/src" "$d/include" \
 && curl -fsSL -o /tmp/dep.tgz https://github.com/google-ai-edge/LiteRT/archive/${LITERT_REF}.tar.gz \
 && echo "${LITERT_SHA256}  /tmp/dep.tgz" | sha256sum -c - \
 && tar -xzf /tmp/dep.tgz --strip-components=1 -C "$d/src" --wildcards \
      '*/litert/cc/*' '*/litert/c/*' '*/litert/build_common/*' '*/tflite/*' '*/LICENSE' \
 && cp -r "$d/src/litert" "$d/include/" \
 && cp "$d/src/litert/build_common/config/build_config_cpu_only.h" "$d/include/litert/build_common/build_config.h" \
 && rm -f /tmp/dep.tgz && chmod -R a+rX "$d"

# Rust nightly + cargo-fuzz for the tool-call parser targets (mayhem/fuzz, cargo-fuzz needs nightly
# for -Zsanitizer=address). Fixed prefix so the registry cache the first build fills is found again by
# the offline re-run; owned by mayhem (2000) so that build can write it.
# nightly-2025-01-15 ICEs on antlr4rust 0.6 (rustc_type_ir binder.rs:806). cargo-fuzz is built with a
# pinned stable: its locked rustix breaks on a recent nightly.
ARG RUST_CHANNEL=nightly-2025-10-01
ARG RUST_STABLE=1.88.0
ARG CARGO_FUZZ_VERSION=0.13.1
ENV RUSTUP_HOME=/opt/toolchains/rust/rustup \
    CARGO_HOME=/opt/toolchains/rust/cargo \
    PATH=/opt/toolchains/rust/cargo/bin:${PATH}
RUN install -d /opt/toolchains/rust \
 && curl --proto '=https' --tlsv1.2 -fsSL https://sh.rustup.rs -o /tmp/rustup-init.sh \
 && sh /tmp/rustup-init.sh -y --no-modify-path --profile minimal --default-toolchain "${RUST_CHANNEL}" \
 && rustup component add rust-src --toolchain "${RUST_CHANNEL}" \
 && rustup toolchain install "${RUST_STABLE}" --profile minimal \
 && cargo "+${RUST_STABLE}" install cargo-fuzz --version "${CARGO_FUZZ_VERSION}" --locked \
 && rm -rf /tmp/rustup-init.sh /opt/toolchains/rust/cargo/registry/src \
 && chown -R 2000:2000 /opt/toolchains/rust

USER mayhem
WORKDIR /mayhem
COPY --chown=2000:2000 . /mayhem

RUN if [ -x /opt/mayhem/ccache/prefill ]; then /opt/mayhem/ccache/prefill bash mayhem/build.sh; \
    else bash mayhem/build.sh; fi

RUN if [ -f mayhem/test.sh ]; then bash mayhem/test.sh; else echo "no mayhem/test.sh — repo ships no functional tests"; fi

LABEL org.opencontainers.image.source="${REPO_URL}" \
      org.opencontainers.image.revision="${COMMIT}" \
      rlenv.tier="commit" \
      rlenv.source_date_epoch="${SOURCE_DATE_EPOCH}" \
      rlenv.user="mayhem"

USER mayhem
WORKDIR /mayhem

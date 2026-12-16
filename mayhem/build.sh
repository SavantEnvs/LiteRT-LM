#!/usr/bin/env bash
#
# mayhem/build.sh — builds the LiteRT-LM fuzz targets and the functional self-test.
#
# Upstream's own build is Bazel (or a CMake superbuild that clones TFLite/LiteRT/protobuf from the
# network). The fuzzed parsers need abseil, protobuf, flatbuffers, minizip/zlib, sentencepiece and LiteRT,
# which the Dockerfile caches under /opt/toolchains/deps from the sources upstream's WORKSPACE
# pins, so this script compiles the project sources directly against them, offline:
#   schema/core/litertlm_section_info.cc   .litertlm header/section-table parser
#   sync/model_sync.cc, sync/sha256.cc     ModelSync delta-download planner/updater
#   runtime/util/zip_utils.cc, zip_readonly_mem_file.cc   .task zip bundle extractor
#   runtime/util/model_asset_bundle_resources.cc          .task bundle resources (GetFile/ListFiles)
#   runtime/util/metadata_util.cc + runtime/proto/*.pb.cc  LlmMetadata parser for the bundle's METADATA
#   schema/core/litertlm_read.cc + LiteRT tflite FlatBufferModel sources  .litertlm ReadAny* readers
#   runtime/components/tool_use/rust/{json,python,fc}_parser.rs  tool-call parsers (cargo-fuzz)
# The schema header is generated with flatc from schema/core/litertlm_header_schema.fbs, as
# upstream's flatbuffer_cc_library rule does.
set -euo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
: "${SRC:=/mayhem}"
export SANITIZER_FLAGS DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

ABSL=/opt/toolchains/deps/abseil-cpp-20260526.0
MINIZIP=/opt/toolchains/deps/minizip-1.3.1
LITERT=/opt/toolchains/deps/litert-5d111371db1d24a5be7c32b9497f26e39cfedf31
PROTOBUF=/opt/toolchains/deps/protobuf-36.1
FLATBUFFERS=/opt/toolchains/deps/flatbuffers-25.9.23
SENTENCEPIECE=/opt/toolchains/deps/sentencepiece-0.2.2
TFLITE="$LITERT/src/tflite"

cd "$SRC"
B="$SRC/mayhem/build"          # gitignored (mayhem/.gitignore)
mkdir -p "$B/gen/schema/core" "$B/fuzz" "$B/test"

# 1) Generate the container schema header (flatc, like upstream's flatbuffer_cc_library).
"$FLATBUFFERS/bin/flatc" --cpp -o "$B/gen/schema/core" schema/core/litertlm_header_schema.fbs
# ... and the LlmMetadata protos (upstream's cc_proto_library rules), with the pinned protoc.
PROTOS=(runtime/proto/llm_metadata.proto runtime/proto/llm_model_type.proto
        runtime/proto/sampler_params.proto runtime/proto/token.proto)
"$PROTOBUF/bin/protoc" -I"$SRC" --cpp_out="$B/gen" "${PROTOS[@]}"

INCS=(-I"$SRC" -I"$B/gen" -I"$FLATBUFFERS/include" -I"$ABSL/include" -I"$PROTOBUF/include" -I"$MINIZIP/include" -I"$LITERT/include")
ABSL_LIBS=$(PKG_CONFIG_PATH="$ABSL/lib/pkgconfig" pkg-config --libs --static \
  absl_status absl_statusor absl_status_builder absl_str_format absl_strings absl_flat_hash_map absl_log absl_check \
  absl_cord absl_hash)
PB_LIBS=$(PKG_CONFIG_PATH="$PROTOBUF/lib/pkgconfig:$ABSL/lib/pkgconfig" pkg-config --libs --static protobuf)
LIBS=("$MINIZIP/lib/libminizip.a" $PB_LIBS $ABSL_LIBS -lz -lpthread -lm)
SRCS=(
  schema/core/litertlm_section_info.cc
  sync/model_sync.cc
  sync/sha256.cc
  runtime/util/zip_utils.cc
  runtime/util/zip_readonly_mem_file.cc
  runtime/util/model_asset_bundle_resources.cc
  support/util/memory_mapped_file_posix.cc
  runtime/util/metadata_util.cc
  mayhem/build/gen/runtime/proto/llm_metadata.pb.cc
  mayhem/build/gen/runtime/proto/llm_model_type.pb.cc
  mayhem/build/gen/runtime/proto/sampler_params.pb.cc
  mayhem/build/gen/runtime/proto/token.pb.cc
)

# The .litertlm reader (litertlm_read_fuzzer only): schema/core/litertlm_read.cc and the TFLite
# sources behind tflite::FlatBufferModel, plus sentencepiece. Kept out of SRCS so the other targets
# and the self-test don't link them.
READ_INCS=(-I"$LITERT/src" -I"$SENTENCEPIECE/include")
READ_SRCS=(
  schema/core/litertlm_read.cc
  schema/core/litertlm_utils.cc
  "$TFLITE/converter/allocation.cc"
  "$TFLITE/converter/mmap_allocation.cc"
  "$TFLITE/converter/core/api/error_reporter.cc"
  "$TFLITE/converter/core/model_builder_base.cc"
  "$TFLITE/stderr_reporter.cc"
  "$TFLITE/minimal_logging.cc"
  "$TFLITE/minimal_logging_default.cc"
)
READ_LIBS=("$SENTENCEPIECE/lib/libsentencepiece.a")

# compile <outdir> <flags...> — compile the project sources into <outdir> (in parallel).
compile() {
  local out="$1"; shift
  local pids=() s
  for s in "${SRCS[@]}"; do
    "$CXX" -std=c++20 "$@" "${INCS[@]}" -c "$s" -o "$out/$(echo "$s" | tr / _).o" & pids+=($!)
  done
  for p in "${pids[@]}"; do wait "$p"; done
}
objs() { local s; for s in "${SRCS[@]}"; do echo "$1/$(echo "$s" | tr / _).o"; done; }

# 2) The project, instrumented, and the harnesses: libFuzzer binary + standalone reproducer each.
# NDEBUG_SANITIZER: abseil is a prebuilt, uninstrumented dependency, so its headers must see the
# same configuration as its library. Without it, absl headers compiled under ASan turn on swisstable
# "generations" (raw_hash_set.h) that the library's out-of-line code never allocates, and UBSan
# reports a null GenerationType load inside flat_hash_map on valid inputs.
# PROTOBUF_MESSAGE_GLOBALS_TEMPORARY_OPTOUT: same reason for the prebuilt protobuf. Under ASan its
# port_def.inc turns on PROTOBUF_MESSAGE_GLOBALS, which changes how the generated *.pb.cc lay out their
# globals; the uninstrumented libprotobuf expects the default layout, and every parse then SEGVs in
# TcParser::TagDispatch, even on valid metadata.
FUZZ_FLAGS=($SANITIZER_FLAGS $DEBUG_FLAGS -O1 -DNDEBUG_SANITIZER -DPROTOBUF_MESSAGE_GLOBALS_TEMPORARY_OPTOUT)
compile "$B/fuzz" "${FUZZ_FLAGS[@]}" -fsanitize=fuzzer-no-link
"$CXX" -std=c++20 "${FUZZ_FLAGS[@]}" -c mayhem/lsan_off.cc -o "$B/fuzz/lsan_off.o"
"$CC" $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$B/fuzz/standalone_main.o"
mapfile -t FUZZ_OBJS < <(objs "$B/fuzz")
mkdir -p "$B/fuzz/read"
pids=()
for s in "${READ_SRCS[@]}"; do
  "$CXX" -std=c++20 "${FUZZ_FLAGS[@]}" -fsanitize=fuzzer-no-link "${INCS[@]}" "${READ_INCS[@]}" \
    -c "$s" -o "$B/fuzz/read/$(basename "$s").o" & pids+=($!)
done
for p in "${pids[@]}"; do wait "$p"; done
READ_OBJS=(); for s in "${READ_SRCS[@]}"; do READ_OBJS+=("$B/fuzz/read/$(basename "$s").o"); done
h=litertlm_read_fuzzer
"$CXX" -std=c++20 "${FUZZ_FLAGS[@]}" -fsanitize=fuzzer-no-link "${INCS[@]}" "${READ_INCS[@]}" \
  -c "mayhem/harnesses/$h.cc" -o "$B/fuzz/$h.o"
"$CXX" "${FUZZ_FLAGS[@]}" $LIB_FUZZING_ENGINE "$B/fuzz/$h.o" "${READ_OBJS[@]}" "${FUZZ_OBJS[@]}" \
  "$B/fuzz/lsan_off.o" "${READ_LIBS[@]}" "${LIBS[@]}" -o "$SRC/$h"
"$CXX" "${FUZZ_FLAGS[@]}" "$B/fuzz/standalone_main.o" "$B/fuzz/$h.o" "${READ_OBJS[@]}" "${FUZZ_OBJS[@]}" \
  "$B/fuzz/lsan_off.o" "${READ_LIBS[@]}" "${LIBS[@]}" -o "$SRC/$h-standalone"

for h in litertlm_section_info_fuzzer model_sync_fuzzer zip_fuzzer; do
  "$CXX" -std=c++20 "${FUZZ_FLAGS[@]}" -fsanitize=fuzzer-no-link "${INCS[@]}" \
    -c "mayhem/harnesses/$h.cc" -o "$B/fuzz/$h.o"
  "$CXX" "${FUZZ_FLAGS[@]}" $LIB_FUZZING_ENGINE "$B/fuzz/$h.o" "${FUZZ_OBJS[@]}" \
    "$B/fuzz/lsan_off.o" "${LIBS[@]}" -o "$SRC/$h"
  "$CXX" "${FUZZ_FLAGS[@]}" "$B/fuzz/standalone_main.o" "$B/fuzz/$h.o" "${FUZZ_OBJS[@]}" \
    "$B/fuzz/lsan_off.o" "${LIBS[@]}" -o "$SRC/$h-standalone"
done

# 2b) The Rust tool-call parsers (mayhem/fuzz, cargo-fuzz): ASan through RUSTFLAGS, DWARF 3. Crates
# come from the cargo registry cache under $CARGO_HOME, filled by the image's first (online) build;
# mayhem/fuzz/Cargo.lock pins them.
: "${RUST_DEBUG_FLAGS=-Cdebuginfo=2 -Zdwarf-version=3}"
export CARGO_BUILD_JOBS="$MAYHEM_JOBS"
# Linked through a wrapper that puts a DWARF-3 anchor object FIRST (rustc's prebuilt ASan runtime is
# DWARF 5 and would otherwise be the first CU in .debug_info) and adds the __lsan_is_turned_off hook.
# CFLAGS/CXXFLAGS reach libfuzzer-sys's C++ (cc crate), so its objects are DWARF 3 as well.
mkdir -p "$B/rust"
echo 'int __mayhem_dwarf3_anchor;' | "$CC" -x c $DEBUG_FLAGS -c - -o "$B/rust/dwarf3_anchor.o"
"$CXX" $DEBUG_FLAGS -c mayhem/lsan_off.cc -o "$B/rust/lsan_off.o"
printf '#!/bin/sh\nexec "%s" "%s" "$@" "%s"\n' "$CC" "$B/rust/dwarf3_anchor.o" "$B/rust/lsan_off.o" \
  > "$B/rust/link.sh"
chmod +x "$B/rust/link.sh"
RUSTFLAGS="${RUSTFLAGS:-} --cfg fuzzing -Zsanitizer=address -Cforce-frame-pointers $RUST_DEBUG_FLAGS -Clinker=$B/rust/link.sh -Clinker-flavor=gcc" \
CFLAGS="$DEBUG_FLAGS" CXXFLAGS="$DEBUG_FLAGS" \
  cargo fuzz build --fuzz-dir mayhem/fuzz -O --debug-assertions
for t in tool_call_json_fuzzer tool_call_python_fuzzer tool_call_fc_fuzzer; do
  cp "mayhem/fuzz/target/x86_64-unknown-linux-gnu/release/$t" "$SRC/$t"
done

# 3) The functional self-test, with normal flags (no sanitizers), for mayhem/test.sh.
compile "$B/test" -O2 -g $COVERAGE_FLAGS
mapfile -t TEST_OBJS < <(objs "$B/test")
"$CXX" -std=c++20 -O2 -g $COVERAGE_FLAGS "${INCS[@]}" mayhem/tests/litertlm_selftest.cc \
  "${TEST_OBJS[@]}" "${LIBS[@]}" -o "$B/litertlm_selftest"
echo "build.sh: done"

// Fuzzes the .litertlm container reader, schema/core/litertlm_read.cc: ReadHeaderFromLiteRTLM and the
// ReadAny* section readers (LlmMetadata proto, SentencePiece model, zlib-compressed HF tokenizer JSON
// through DecompressData, binary data, TFLite model). These are the public API that tools and
// the runtime call on a model file a user downloaded, so the whole file is untrusted.
//
// The readers take a path (they open, seek and mmap the file themselves), so each input is written to
// one file in a per-process scratch dir under $TMPDIR and every reader is called on that path, just as
// a caller would call them on a downloaded model. The file is unlinked after each input; the dir is
// removed at exit.
#include <stdlib.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "runtime/proto/llm_metadata.pb.h"
#include "runtime/util/memory_mapped_file.h"
#include "schema/core/litertlm_header.h"
#include "schema/core/litertlm_read.h"
#include "sentencepiece_processor.h"
#include "tflite/model_builder.h"

namespace {

std::string g_scratch_dir;
std::string g_path;
void RemoveScratchDir() {
  unlink(g_path.c_str());
  rmdir(g_scratch_dir.c_str());
}

}  // namespace

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  const char* tmp = getenv("TMPDIR");
  std::string tmpl = std::string(tmp && *tmp ? tmp : "/tmp") + "/litertlm_read_fuzz.XXXXXX";
  if (mkdtemp(tmpl.data()) == nullptr) abort();
  g_scratch_dir = tmpl;
  g_path = tmpl + "/model.litertlm";
  atexit(RemoveScratchDir);
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  using namespace litert::lm::schema;
  {
    std::ofstream out(g_path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    if (!out) abort();
  }

  // The header on its own: the in-memory variant, then the path variant with the verification
  // upstream recommends for files "from an untrusted source".
  {
    LitertlmHeader header;
    (void)ReadHeaderFromLiteRTLM(data, size, &header);
  }
  {
    LitertlmHeader header;
    ReadHeaderOptions options;
    options.verify = true;
    (void)ReadHeaderFromLiteRTLM(g_path, &header, options);
  }

  // Every ReadAny* reader, the way the tools call them on a model file.
  {
    litert::lm::proto::LlmMetadata metadata;
    (void)ReadAnyLlmMetadata(g_path, &metadata);
  }
  {
    sentencepiece::SentencePieceProcessor sp;
    (void)ReadAnySPTokenizer(g_path, &sp);
  }
  {
    std::string json;
    (void)ReadAnyHfTokenizerJson(g_path, &json);
  }
  {
    std::vector<uint8_t> bin;
    (void)ReadAnyBinaryData(g_path, &bin);
  }
  {
    std::unique_ptr<tflite::FlatBufferModel> model;
    (void)ReadAnyTFLiteFile(g_path, &model);
  }
  {
    std::unique_ptr<tflite::FlatBufferModel> model;
    std::unique_ptr<litert::lm::MemoryMappedFile> mapped;
    (void)ReadAnyTFLiteFile(g_path, &model, &mapped);
  }

  unlink(g_path.c_str());
  return 0;
}

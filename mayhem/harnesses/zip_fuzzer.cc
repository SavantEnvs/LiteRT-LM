// Fuzzes the .task (zip model bundle) loader the way the runtime consumes it:
//   runtime/executor/litert_compiled_model_executor_utils.cc BuildModelResourcesFromTaskFormat
//     -> ModelAssetBundleResources::Create(tag, MemoryMappedFile)   (runtime/util/zip_utils.cc)
//     -> ListFiles() / GetFile(name)
//   runtime/components/model_resources_task.cc
//     HasTFLiteModel:  GetFile(<TfLiteModelType name>) + empty()
//     GetLlmMetadata:  GetFile("METADATA") -> ExtractOrConvertLlmMetadata (runtime/util/metadata_util.cc)
// The bundle is an upstream InMemoryFile (support/util/memory_mapped_file.h, the type the runtime uses
// for model bytes passed in memory), so the bytes live on the heap and any read past them is reported.
// The harness itself never reads the returned views: the consumers above do.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "absl/strings/string_view.h"
#include "runtime/util/memory_mapped_file.h"
#include "runtime/util/metadata_util.h"
#include "runtime/util/model_asset_bundle_resources.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  auto file = litert::lm::InMemoryFile::Create(
      std::string(reinterpret_cast<const char*>(data), size));
  if (!file.ok()) return 0;
  std::shared_ptr<litert::lm::MemoryMappedFile> mapped = std::move(*file);
  auto resources = litert::lm::ModelAssetBundleResources::Create("fuzz", mapped);
  if (!resources.ok()) return 0;
  for (absl::string_view name : (*resources)->ListFiles()) {
    auto view = (*resources)->GetFile(name);
    if (!view.ok() || view->empty()) continue;  // ModelResourcesTask::HasTFLiteModel
  }
  // ModelResourcesTask::GetLlmMetadata.
  if (auto metadata = (*resources)->GetFile("METADATA"); metadata.ok()) {
    (void)litert::lm::ExtractOrConvertLlmMetadata(*metadata);
  }
  return 0;
}

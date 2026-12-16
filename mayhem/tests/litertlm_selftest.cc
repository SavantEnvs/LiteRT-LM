// Known-answer functional tests for the LiteRT-LM code the fuzz targets reach: the .litertlm
// section parser, ModelSync planning/updating and the .task zip extractor. Run from the repo root
// (uses upstream's committed testdata). Prints "PASS <name>" / "FAIL <name>: ..." per test and a
// final "SUMMARY passed=<n> failed=<n>"; exits non-zero if any test failed.
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "runtime/util/memory_mapped_file.h"
#include "runtime/util/metadata_util.h"
#include "runtime/util/model_asset_bundle_resources.h"
#include "runtime/util/zip_utils.h"
#include "schema/core/litertlm_section_info.h"
#include "sync/model_sync.h"
#include "sync/sha256.h"

namespace {
int passed = 0, failed = 0;

void Check(const std::string& name, bool ok, const std::string& detail = "") {
  if (ok) {
    ++passed;
    printf("PASS %s\n", name.c_str());
  } else {
    ++failed;
    printf("FAIL %s: %s\n", name.c_str(), detail.c_str());
  }
}

std::string ReadFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), {});
}

litert::lm::sync::RangeFetcher Fetcher(const std::string* file) {
  return [file](uint64_t start, uint64_t end, std::ostream& out) -> absl::Status {
    if (start >= file->size() || end < start) return absl::OutOfRangeError("range");
    uint64_t last = end < file->size() - 1 ? end : file->size() - 1;
    out.write(file->data() + start, last - start + 1);
    return absl::OkStatus();
  };
}

std::string Describe(const std::vector<litert::lm::schema::SectionInfo>& s) {
  std::string r;
  for (const auto& x : s)
    absl::StrAppend(&r, x.index, ":", static_cast<int>(x.data_type), ":", x.model_type, ":",
                    x.begin_offset, "-", x.end_offset, ";");
  return r;
}
}  // namespace

int main() {
  namespace schema = litert::lm::schema;
  namespace sync = litert::lm::sync;

  // --- .litertlm header / section table ---
  const std::string lm = ReadFile("runtime/testdata/test_hf_tokenizer.litertlm");
  auto end = schema::ReadHeaderEndOffset(lm);
  Check("header_end_offset", end.ok() && *end == 240u,
        end.ok() ? absl::StrCat(*end) : std::string(end.status().message()));
  auto sections = schema::ParseSectionInfos(lm);
  Check("parse_sections", sections.ok() && Describe(*sections) == std::string("0:6::16384-609288;"),
        sections.ok() ? Describe(*sections) : std::string(sections.status().message()));
  std::string bad = lm;
  bad[0] = 'X';
  Check("reject_bad_magic", !schema::ReadHeaderEndOffset(bad).ok());
  Check("reject_truncated_header", !schema::ParseSectionInfos(lm.substr(0, 40)).ok());

  // --- sha256 known answer ---
  Check("sha256_abc",
        sync::ComputeSha256Hex("abc") ==
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        sync::ComputeSha256Hex("abc"));

  // --- ModelSync ---
  const std::string other = ReadFile("runtime/testdata/dummy_audio_only.litertlm");
  auto same = sync::ModelSync::PlanSync(Fetcher(&lm), Fetcher(&lm));
  // test_hf_tokenizer.litertlm carries no per-section sha256, so nothing can be proven reusable
  // and the planner must fall back to downloading every section byte (609288 = last section end).
  Check("plan_without_hashes_full_download",
        same.ok() && !same->is_up_to_date && same->use_full_download &&
            same->bytes_to_reuse == 0 && same->bytes_to_download == 609288 &&
            same->section_diffs.size() == 1 && same->required_ranges.size() >= 1,
        same.ok() ? same->Summary() : std::string(same.status().message()));
  auto diff = sync::ModelSync::PlanSync(Fetcher(&other), Fetcher(&lm));
  Check("plan_different_downloads", diff.ok() && !diff->is_up_to_date &&
                                        diff->total_remote_bytes == 609288 &&
                                        diff->bytes_to_download > 0,
        diff.ok() ? diff->Summary() : std::string(diff.status().message()));
  {
    const std::string local_path = "/tmp/litertlm_selftest_local.litertlm";
    const std::string out_path = "/tmp/litertlm_selftest_out.litertlm";
    std::ofstream(local_path, std::ios::binary) << other;
    sync::SyncOptions opts;
    opts.available_disk_space_override = 1ull << 32;
    auto st = sync::ModelSync::Update(local_path, out_path, Fetcher(&lm), opts);
    Check("update_reproduces_remote", st.ok() && ReadFile(out_path) == lm.substr(0, 609288),
          st.ok() ? "output differs from remote" : std::string(st.message()));
    std::remove(local_path.c_str());
    std::remove(out_path.c_str());
  }
  Check("plan_rejects_garbage_remote",
        !sync::ModelSync::PlanSync(Fetcher(&lm), Fetcher(&bad)).ok());

  // --- .task zip bundle ---
  const std::string task = ReadFile("runtime/testdata/test_lm.task");
  auto files = litert::lm::ExtractFilesfromZipFile(task);
  bool zip_ok = files.ok() && files->size() == 3 &&
                files->contains("TF_LITE_PREFILL_DECODE") && files->contains("TOKENIZER_MODEL") &&
                files->contains("METADATA");
  Check("zip_entries", zip_ok, files.ok() ? absl::StrCat(files->size(), " entries")
                                          : std::string(files.status().message()));
  if (zip_ok) {
    auto at = [&](const char* n) { return files->at(n); };
    Check("zip_offsets", at("TF_LITE_PREFILL_DECODE").offset == 80 &&
                             at("TF_LITE_PREFILL_DECODE").size == 27440104 &&
                             at("TOKENIZER_MODEL").offset == 27440257 &&
                             at("TOKENIZER_MODEL").size == 4689072 &&
                             at("METADATA").offset == 32129395 && at("METADATA").size == 29);
    // The tokenizer entry is stored, so the bytes at its offset are the entry's content.
    Check("zip_entry_content",
          sync::ComputeSha256Hex(absl::string_view(task).substr(
              at("TOKENIZER_MODEL").offset, at("TOKENIZER_MODEL").size)) ==
              "3290cc5309a01b0b1a3f0fe172f86ad82f452d45a6bffaaeb8c4d20683962dff");
  } else {
    Check("zip_offsets", false, "no entries");
    Check("zip_entry_content", false, "no entries");
  }
  Check("zip_rejects_garbage", !litert::lm::ExtractFilesfromZipFile("not a zip file").ok());

  // --- ModelAssetBundleResources over an in-memory .task, and the LlmMetadata parser ---
  {
    std::shared_ptr<litert::lm::MemoryMappedFile> mem =
        std::move(*litert::lm::InMemoryFile::Create(task));
    auto bundle = litert::lm::ModelAssetBundleResources::Create("selftest", mem);
    bool ok = bundle.ok() && (*bundle)->ListFiles().size() == 3;
    absl::string_view meta;
    if (ok) {
      auto m = (*bundle)->GetFile("METADATA");
      ok = m.ok() && *m == absl::string_view(task).substr(32129395, 29) &&
           absl::IsNotFound((*bundle)->GetFile("NO_SUCH_FILE").status());
      if (ok) meta = *m;
    }
    Check("bundle_get_file", ok);
    // test_lm.task's METADATA carries no start_token, so upstream's parser must reject it.
    Check("llm_metadata_rejects_missing_start_token",
          ok && !litert::lm::ExtractOrConvertLlmMetadata(meta).ok());
  }
  {
    const std::string pb = ReadFile("schema/testdata/llm_metadata.pb");
    auto md = litert::lm::ExtractOrConvertLlmMetadata(pb);
    Check("llm_metadata_parse",
          md.ok() && md->start_token().token_str() == "<bos>" && md->stop_tokens_size() == 2 &&
              md->stop_tokens(0).token_str() == "<eos>" &&
              md->stop_tokens(1).token_str() == "<end_of_turn>",
          md.ok() ? md->DebugString() : std::string(md.status().message()));
  }

  printf("SUMMARY passed=%d failed=%d\n", passed, failed);
  return failed ? 1 : 0;
}

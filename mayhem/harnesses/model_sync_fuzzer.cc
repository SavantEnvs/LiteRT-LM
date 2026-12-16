// Fuzzes ModelSync (sync/model_sync.h): planning a delta download of a .litertlm model from a
// remote server and applying it. Both the "remote" file (attacker-controlled: whatever the server
// returns) and the local cached file come from the fuzz input and are served through in-memory
// RangeFetchers, so no network is used.
//
// Input layout: 4 bytes little-endian = length of the local file (taken modulo the remaining
// size), then the local file bytes, then the remote file bytes.
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <ostream>
#include <string>

#include "absl/status/status.h"
#include "absl/strings/string_view.h"
#include "sync/model_sync.h"

namespace {

// Serves inclusive byte ranges of `file` like an HTTP range server: a range past the end is
// truncated, a range starting past the end is unsatisfiable.
litert::lm::sync::RangeFetcher MemoryFetcher(const std::string* file) {
  return [file](uint64_t start, uint64_t end, std::ostream& out) -> absl::Status {
    if (end < start) return absl::InvalidArgumentError("bad range");
    if (start >= file->size()) return absl::OutOfRangeError("range not satisfiable");
    uint64_t last = end < file->size() - 1 ? end : file->size() - 1;
    out.write(file->data() + start, static_cast<std::streamsize>(last - start + 1));
    return out ? absl::OkStatus() : absl::InternalError("write failed");
  };
}

// One scratch dir per process (mkdtemp under $TMPDIR), removed at exit. Every file an input
// writes into it is unlinked before the next input, so no state carries over between inputs.
std::string g_scratch_dir;
void RemoveScratchDir() { rmdir(g_scratch_dir.c_str()); }
std::string ScratchDir() {
  const char* tmp = getenv("TMPDIR");
  std::string tmpl = std::string(tmp && *tmp ? tmp : "/tmp") + "/model_sync_fuzz.XXXXXX";
  if (mkdtemp(tmpl.data()) == nullptr) abort();
  g_scratch_dir = tmpl;
  atexit(RemoveScratchDir);
  return tmpl;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size < 4) return -1;
  uint32_t local_len;
  memcpy(&local_len, data, 4);
  data += 4;
  size -= 4;
  local_len = size ? local_len % (size + 1) : 0;
  const std::string local(reinterpret_cast<const char*>(data), local_len);
  const std::string remote(reinterpret_cast<const char*>(data) + local_len, size - local_len);

  litert::lm::sync::SyncOptions options;
  options.initial_header_fetch_bytes = 64;
  // Keep writes bounded by the input: refuse plans that need more than this much disk.
  options.available_disk_space_override = 16 * 1024 * 1024;

  auto plan = litert::lm::sync::ModelSync::PlanSync(MemoryFetcher(&local), MemoryFetcher(&remote),
                                                    options);
  if (plan.ok()) {
    (void)plan->Summary();
  }

  // Apply the update from the remote bytes on top of the local file, in the process's scratch dir
  // (emptied again below, so each input starts from an empty dir).
  static const std::string dir = ScratchDir();
  const std::string local_path = dir + "/local.litertlm";
  const std::string out_path = dir + "/out.litertlm";
  {
    std::ofstream f(local_path, std::ios::binary | std::ios::trunc);
    f.write(local.data(), static_cast<std::streamsize>(local.size()));
  }
  (void)litert::lm::sync::ModelSync::Update(local_path, out_path, MemoryFetcher(&remote), options);
  unlink(out_path.c_str());
  unlink((out_path + ".tmp_updating").c_str());
  unlink(local_path.c_str());
  return 0;
}

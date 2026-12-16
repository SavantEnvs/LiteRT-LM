// Fuzzes the LiteRT-LM container header parser for untrusted bytes:
// schema::ReadHeaderEndOffset + schema::ParseSectionInfos (schema/core/litertlm_section_info.h),
// which verify the header FlatBuffer and the section table of a .litertlm file. This is the code
// ModelSync runs on headers downloaded from a remote server.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

#include "absl/strings/string_view.h"
#include "schema/core/litertlm_section_info.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  absl::string_view bytes(reinterpret_cast<const char*>(data), size);
  auto end = litert::lm::schema::ReadHeaderEndOffset(bytes);
  if (!end.ok()) return 0;
  // ParseSectionInfos reads the header in place when 8-byte aligned and copies it otherwise;
  // run both paths.
  for (int shift = 0; shift < 2; ++shift) {
    std::string copy(shift, '\0');
    copy.append(bytes.data(), bytes.size());
    absl::string_view view(copy.data() + shift, bytes.size());
    auto sections = litert::lm::schema::ParseSectionInfos(view);
    if (!sections.ok()) continue;
    volatile uint64_t sink = 0;
    for (const auto& s : *sections) {
      sink += s.index + static_cast<uint64_t>(s.data_type) + s.size() + s.model_type.size() +
              s.sha256.size();
    }
    (void)sink;
  }
  return 0;
}

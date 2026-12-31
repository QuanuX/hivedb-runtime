// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "../plugins/checked_file.hpp"
#ifdef __APPLE__
#include <mach-o/dyld.h>
#elif defined(__FreeBSD__)
#include <sys/sysctl.h>
#endif

namespace research {
namespace paths {
namespace fs = std::filesystem;
// Never infer a trust root from argv[0], the working directory, the
// environment, a study file, or a --prefix supplied for metadata inspection.
inline fs::path binary_directory() {
#ifdef __linux__
  const auto image = fs::read_symlink("/proc/self/exe");
#elif defined(__APPLE__)
  std::uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::vector<char> bytes(size);
  if (!size || _NSGetExecutablePath(bytes.data(), &size) != 0)
    throw hivedb::Error(hivedb::Errc::io, "cannot locate research tool");
  const auto image = fs::canonical(bytes.data());
#elif defined(__FreeBSD__)
  int key[] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
  std::array<char, 4096> bytes{};
  std::size_t size = bytes.size();
  if (::sysctl(key, 4, bytes.data(), &size, nullptr, 0) != 0 || !size ||
      size > bytes.size() || bytes[size - 1] != '\0')
    throw hivedb::Error(hivedb::Errc::io, "cannot locate research tool");
  const fs::path image(bytes.data());
#elif defined(_WIN32)
  std::wstring bytes(32768, L'\0');
  const auto n = ::GetModuleFileNameW(nullptr, bytes.data(), static_cast<DWORD>(bytes.size()));
  if (!n || n >= bytes.size())
    throw hivedb::Error(hivedb::Errc::io, "cannot locate research tool");
  const fs::path image(bytes.substr(0, n));
#else
  const fs::path image;
#endif
  if (!image.is_absolute() || !image.has_filename())
    throw hivedb::Error(hivedb::Errc::io, "cannot locate research tool");
  return image.parent_path();
}

// component is chosen by the tool's fixed option table. Return the matching
// installation path, never a user-selected directory with an allowed basename.
inline fs::path module(std::string_view component, const fs::path &requested) {
  const auto filename = "hivedb_" + std::string(component) + HIVEDB_RESEARCH_MODULE_SUFFIX;
  if (!requested.is_absolute() || requested.filename() != filename)
    throw hivedb::Error(hivedb::Errc::invalid_input, "incorrect module for this probe");
  const auto spelling = fs::path(requested).make_preferred().native();
  std::vector<fs::path> locations;
  if constexpr (sizeof(HIVEDB_RESEARCH_MODULE_DIR) > 1)
    locations.emplace_back(HIVEDB_RESEARCH_MODULE_DIR);
  const auto bin = binary_directory();
  if (bin.filename() == "bin") {
    const auto prefix = bin.parent_path();
    for (auto lib : {"lib", "lib64"}) {
      locations.push_back(prefix / lib / "hivedb/plugins/v1");
      // A rolling install keeps each package under its own sibling prefix.
      if (prefix.filename() == "runtime")
        locations.push_back(prefix.parent_path() / component / lib / "hivedb/plugins/v1");
    }
  } else {
    // Combined development builds place modules beside the tools.
    locations.push_back(bin);
  }
  for (const auto &dir : locations) {
    auto candidate = dir / filename;
    if (candidate.is_absolute() && candidate.make_preferred().native() == spelling)
      return candidate;
  }
  throw hivedb::Error(hivedb::Errc::invalid_input,
                      "module outside installed or configured research module directory");
}
} // namespace paths
} // namespace research

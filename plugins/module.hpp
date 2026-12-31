// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "checked_file.hpp"
#include <filesystem>
#include <hivedb/reader.hpp>
#include <memory>
#include <string_view>
#ifdef __linux__
#include <map>
#include <mutex>
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#if defined(__linux__) && defined(__GLIBC__)
#include <link.h>
#endif
#endif

namespace hivedb::plugins::runtime_detail {
std::string_view label(const char (&name)[64]);

// No directory scanning or basename lookup. Only the application may select
// trusted code. Loading executes native initializers before ABI inspection.
class PinnedModule {
  using Image = std::shared_ptr<const CheckedFile>;
  Image file_;
  static Image acquire(const std::filesystem::path &path) {
    Image selected = std::make_shared<CheckedFile>(path, CheckedFile::Purpose::module);
#ifdef __linux__
    // dlopen can coalesce two opens of the same inode and retain its first
    // pathname. Keep that fd number reserved until the last lease releases it.
    struct stat info{};
    if (::fstat(selected->descriptor(), &info) != 0)
      throw Error(Errc::io, "cannot identify module");
    static std::mutex mutex;
    static std::map<std::pair<dev_t, ino_t>, std::weak_ptr<const CheckedFile>> live;
    std::lock_guard lock(mutex);
    std::erase_if(live, [](const auto &item) { return item.second.expired(); });
    auto &slot = live[{info.st_dev, info.st_ino}];
    if (auto active = slot.lock())
      return active;
    slot = selected;
#endif
    return selected;
  }
#ifdef _WIN32
  HMODULE handle_;
#else
  void *handle_;
#endif

public:
  explicit PinnedModule(const std::filesystem::path &path,
                        const std::optional<Digest> &expected = {})
      : file_(acquire(path)) {
    // Native initializers run during loading. Check a study's digest first.
    if (expected && file_->module_digest() != *expected)
      throw Error(Errc::invalid_input, "plugin digest mismatch");
#ifdef _WIN32
    handle_ = ::LoadLibraryExW(path.c_str(), nullptr,
                               LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
#elif defined(__linux__)
    // Bind the loader to the exact checked inode and keep this fd for the
    // entire lifetime of the mapping. Fail closed if procfs is unavailable.
    const auto pinned = "/proc/self/fd/" + std::to_string(file_->descriptor());
    handle_ = ::dlopen(pinned.c_str(), RTLD_NOW | RTLD_LOCAL);
#elif defined(__FreeBSD__)
    handle_ = ::fdlopen(file_->descriptor(), RTLD_NOW | RTLD_LOCAL);
#else
    handle_ = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
    if (!handle_)
      throw Error(Errc::io, "cannot load plugin or a dependency");
  }
  PinnedModule(const PinnedModule &) = delete;
  PinnedModule &operator=(const PinnedModule &) = delete;
  ~PinnedModule() {
#ifdef _WIN32
    ::FreeLibrary(handle_);
#else
    ::dlclose(handle_);
#endif
  }

  template <class Entry> Entry symbol(const char *name) const {
#ifdef _WIN32
    auto address = ::GetProcAddress(handle_, name);
#else
    auto address = ::dlsym(handle_, name);
    // dlsym can return a symbol from a dependency. Only the chosen module
    // is allowed to advertise its entry point.
    Dl_info owner{};
#if defined(__linux__) && defined(__GLIBC__)
    // The loader may reuse a mapping from an earlier lease. Its original
    // /proc/self/fd name can be stale even though this mapping is alive.
    link_map *mapped = nullptr;
    void *exporter = nullptr;
    if (!address || ::dlinfo(handle_, RTLD_DI_LINKMAP, &mapped) != 0 || !mapped ||
        !::dladdr1(address, &owner, &exporter, RTLD_DL_LINKMAP) || exporter != mapped)
#else
    struct stat expected{}, actual{};
    if (!address || !::dladdr(address, &owner) || !owner.dli_fname ||
        ::fstat(file_->descriptor(), &expected) != 0 || ::stat(owner.dli_fname, &actual) != 0 ||
        expected.st_dev != actual.st_dev || expected.st_ino != actual.st_ino)
#endif
      throw Error(Errc::unsupported_feature, "plugin does not export the v1 entry point");
#endif
    if (!address)
      throw Error(Errc::unsupported_feature, "missing plugin entry point");
    return reinterpret_cast<Entry>(address);
  }
};
} // namespace hivedb::plugins::runtime_detail

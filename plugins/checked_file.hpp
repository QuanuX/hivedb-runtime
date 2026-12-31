// Copyright (c) 2026 QuanuX
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <algorithm>
#include <blake3.h>
#include <hivedb/reader.hpp>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace hivedb::plugins::runtime_detail {
// Hold the checked file, including while native code uses the module. A study
// is data. Executable files additionally require an operator-controlled tree.
class CheckedFile {
  using Path = std::filesystem::path;
  std::uint64_t size_{};
#ifdef _WIN32
  struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~Handle() {
      if (value != INVALID_HANDLE_VALUE)
        ::CloseHandle(value);
    }
  } file_;
#else
  struct Handle {
    int value = -1;
    ~Handle() {
      if (value >= 0)
        ::close(value);
    }
  } file_;
  static void check_owner(const struct stat &info, bool directory) {
    // A root-owned sticky parent such as /tmp protects names owned by us.
    const bool sticky = directory && info.st_uid == 0 && (info.st_mode & S_ISVTX);
    if ((info.st_uid != 0 && info.st_uid != ::geteuid()) ||
        (!sticky && (info.st_mode & (S_IWGRP | S_IWOTH))))
      throw Error(Errc::invalid_input, "untrusted module ownership or permissions");
  }
#endif

public:
  enum class Purpose { study, module };
  CheckedFile(const CheckedFile &) = delete;
  CheckedFile &operator=(const CheckedFile &) = delete;
  CheckedFile(const Path &path, Purpose purpose) {
    const bool code = purpose == Purpose::module;
    if (!path.has_filename() || path.filename() == "." || path.filename() == ".." ||
        path.native().find(Path::value_type{}) != Path::string_type::npos ||
        (code && (!path.is_absolute() || path.native() != path.lexically_normal().native())))
      throw Error(Errc::invalid_input, "expected a normalized file path");
    for (const auto &part : path.relative_path())
      if (part == "..")
        throw Error(Errc::invalid_input, "parent traversal is not allowed");
#ifdef _WIN32
    Path absolute = std::filesystem::absolute(path).lexically_normal();
    absolute.make_preferred();
    if (absolute.root_name().native().size() != 2 || absolute.root_name().native()[1] != L':')
      throw Error(Errc::invalid_input, "expected a local drive path");
    Path current = absolute.root_path();
    for (const auto &part : absolute.relative_path()) {
      const auto &name = part.native();
      if (name.empty() || name.back() == L'.' || name.back() == L' ' || name.find(L':') != name.npos)
        throw Error(Errc::invalid_input, "invalid local path component");
      current /= part;
      const auto flags = ::GetFileAttributesW(current.c_str());
      if (flags == INVALID_FILE_ATTRIBUTES || (flags & FILE_ATTRIBUTE_REPARSE_POINT))
        throw Error(Errc::io, "missing or linked path component");
    }
    file_.value = ::CreateFileW(absolute.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    BY_HANDLE_FILE_INFORMATION info{};
    if (file_.value == INVALID_HANDLE_VALUE || ::GetFileType(file_.value) != FILE_TYPE_DISK ||
        !::GetFileInformationByHandle(file_.value, &info) || info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
      throw Error(Errc::io, "expected a regular file with one link");
    // Verify the actual handle path too, in case an ancestor was redirected.
    std::wstring final_path(32768, L'\0');
    auto n = ::GetFinalPathNameByHandleW(file_.value, final_path.data(),
                                         static_cast<DWORD>(final_path.size()), FILE_NAME_NORMALIZED);
    if (!n || n >= final_path.size() || final_path.substr(0, n) != L"\\\\?\\" + absolute.native())
      throw Error(Errc::io, "unexpected file location");
    size_ = (std::uint64_t{info.nFileSizeHigh} << 32) | info.nFileSizeLow;
#else
    constexpr int dirs = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    Handle parent{::open(path.is_absolute() ? "/" : ".", dirs)};
    if (parent.value < 0)
      throw Error(Errc::io, "cannot open starting directory");
    for (const auto &part : path.parent_path().relative_path()) {
      if (part == ".")
        continue;
      const int next = ::openat(parent.value, part.c_str(), dirs);
      if (next < 0)
        throw Error(Errc::io, "missing or linked parent directory");
      ::close(parent.value);
      parent.value = next;
      if (code) {
        struct stat info{};
        if (::fstat(next, &info) != 0 || !S_ISDIR(info.st_mode))
          throw Error(Errc::io, "expected module directory");
        check_owner(info, true);
      }
    }
    file_.value = ::openat(parent.value, path.filename().c_str(),
                           O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY);
    struct stat info{};
    if (file_.value < 0 || ::fstat(file_.value, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_nlink != 1 || info.st_size < 0)
      throw Error(Errc::io, "expected a regular file with one link");
    if (code)
      check_owner(info, false);
    size_ = static_cast<std::uint64_t>(info.st_size);
#endif
    if (!size_ || (!code && size_ > 8192))
      throw Error(Errc::invalid_input, "invalid input size");
  }

#ifndef _WIN32
  [[nodiscard]] int descriptor() const noexcept { return file_.value; }
#endif
  // Read a bounded immutable-length image. A short read, a growing file or a
  // read error cannot be mistaken for a valid shorter study or digest.
  template <typename Accept> void read_once(Accept accept) const {
    std::array<char, 65536> buffer{};
    std::uint64_t at = 0;
    for (;;) {
#ifdef _WIN32
      DWORD n = 0;
      if (!::ReadFile(file_.value, buffer.data(), static_cast<DWORD>(buffer.size()), &n, nullptr))
        throw Error(Errc::io, "file read failed");
#else
      const auto n = ::pread(file_.value, buffer.data(), buffer.size(), static_cast<off_t>(at));
      if (n < 0 && errno == EINTR)
        continue;
      if (n < 0)
        throw Error(Errc::io, "file read failed");
#endif
      if (!n)
        break;
      if (static_cast<std::uint64_t>(n) > size_ - at)
        throw Error(Errc::io, "file grew while being read");
      accept(buffer.data(), static_cast<std::size_t>(n));
      at += static_cast<std::uint64_t>(n);
    }
    if (at != size_)
      throw Error(Errc::io, "incomplete file");
  }

  [[nodiscard]] Digest module_digest() const {
    blake3_hasher h;
    blake3_hasher_init(&h);
    read_once([&](const char *bytes, std::size_t n) { blake3_hasher_update(&h, bytes, n); });
    Digest hash;
    blake3_hasher_finalize(&h, hash.data(), hash.size());
    return hash;
  }
};
} // namespace hivedb::plugins::runtime_detail

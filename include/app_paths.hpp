#pragma once

#include <filesystem>
#include <string>

/// Directory that contains the running executable (falls back to the current directory).
std::filesystem::path executable_dir();

/// Locates the `data/` folder no matter where the app was launched from:
/// current directory, next to the executable, or one/two levels above it (e.g. build/).
/// `found` is false when no folder with the bundled word lists exists (a writable default is returned).
std::filesystem::path find_data_dir(bool* found = nullptr);

/// UTF-8 <-> filesystem::path helpers (Windows narrow strings are not UTF-8 by default).
std::filesystem::path path_from_utf8(const std::string& utf8);
std::string path_to_utf8(const std::filesystem::path& path);

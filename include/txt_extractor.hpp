#pragma once

#include <filesystem>
#include <optional>
#include <string>

/// Reads the full contents of a UTF-8/ASCII .txt file.
/// Returns std::nullopt and populates error_message on failure.
std::optional<std::string> extract_txt(const std::filesystem::path& path,
                                       std::string& error_message);

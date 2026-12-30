#pragma once

#include <filesystem>
#include <optional>
#include <string>

/// Extracts plain text from .txt, .epub, or .pdf files based on file extension.
std::optional<std::string> extract_text_from_file(const std::filesystem::path& path,
                                                  std::string& error_message);

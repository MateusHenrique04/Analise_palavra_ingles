#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

/// Strips HTML/XHTML tags, skips <script>/<style> blocks, and decodes common HTML entities.
std::string strip_html_to_text(std::string_view html);

/// Extracts plain text from all HTML/XHTML chapters inside an .epub archive.
std::optional<std::string> extract_epub(const std::filesystem::path& path,
                                        std::string& error_message);

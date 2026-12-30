#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

/// Joins words broken across PDF lines by a trailing hyphen (e.g. "infor-\nmation" -> "information").
std::string dehyphenate_pdf_text(std::string_view raw);

/// Extracts text from a .pdf file using Poppler's `pdftotext` CLI if installed.
std::optional<std::string> extract_pdf(const std::filesystem::path& path,
                                       std::string& error_message);

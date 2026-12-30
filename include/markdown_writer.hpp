#pragma once

#include "analyzer.hpp"

#include <cstddef>
#include <filesystem>
#include <string>

/// Writes the vocabulary analysis report as a structured Markdown file.
bool write_markdown_report(const std::filesystem::path& output_path,
                           const std::filesystem::path& source_name,
                           const AnalysisResult& result,
                           std::size_t top_n,
                           std::string& error_message);

/// Exports top new words and their context sentences as an Anki-compatible CSV file.
bool write_anki_csv(const std::filesystem::path& csv_path,
                    const AnalysisResult& result,
                    std::size_t top_n,
                    std::string& error_message);

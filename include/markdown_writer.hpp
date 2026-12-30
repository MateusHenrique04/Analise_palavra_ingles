#pragma once

#include "analyzer.hpp"

#include <cstddef>
#include <filesystem>
#include <string>

bool write_markdown_report(const std::filesystem::path& output_path,
                           const std::filesystem::path& source_name,
                           const AnalysisResult& result,
                           std::size_t top_n,
                           std::string& error_message);

bool write_anki_csv(const std::filesystem::path& csv_path,
                    const AnalysisResult& result,
                    std::size_t top_n,
                    std::string& error_message,
                    bool cloze_mode = true);

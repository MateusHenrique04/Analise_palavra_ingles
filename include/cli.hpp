#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

struct CliOptions {
    std::filesystem::path input_path;
    std::filesystem::path output_path;
    std::filesystem::path stopwords_path = "data/stopwords_en.txt";
    std::filesystem::path known_words_path = "data/known_words.txt";
    std::filesystem::path anki_csv_path;
    std::vector<std::string> mark_known_words;
    std::size_t top_n = 50;
    bool lemmatize = false;
    bool show_help = false;
};

/// Parses command-line arguments into CliOptions, or returns std::nullopt on error.
std::optional<CliOptions> parse_cli(int argc, char* argv[], std::string& error_message);

/// Prints CLI usage instructions to stdout.
void print_usage();

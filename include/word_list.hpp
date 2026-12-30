#pragma once

#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

/// Loads a word list file (one word per line, ignoring # comments and blank lines).
/// Returns an empty set if the file does not exist (non-fatal for optional lists).
std::unordered_set<std::string> load_word_list(const std::filesystem::path& path);

/// Appends new words to a word list file (skipping duplicates already in the file).
/// Returns the number of newly added words, or -1 on write error.
int append_known_words(const std::filesystem::path& path,
                       const std::vector<std::string>& words,
                       std::string& error_message);

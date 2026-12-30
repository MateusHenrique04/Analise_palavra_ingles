#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

struct WordEntry {
    std::string word;
    std::size_t count = 0;
    std::string example_sentence;
};

struct AnalysisOptions {
    std::unordered_set<std::string> stopwords;
    std::unordered_set<std::string> known_words;
    bool lemmatize = false;
};

struct AnalysisResult {
    std::size_t total_tokens = 0;
    std::size_t unique_words = 0;
    std::size_t total_sentences = 0;
    std::size_t stopword_tokens = 0;
    std::size_t known_tokens = 0;
    double coverage_percent = 0.0;
    std::vector<WordEntry> ranked_words;
};

/// Applies lightweight English suffix normalization (e.g. stories -> story, builds -> build).
std::string simple_lemmatize(std::string_view word);

/// Tokenizes English text into sentences and normalized words, filtering stopwords and known words.
AnalysisResult analyze_text(std::string_view text, const AnalysisOptions& options = {});

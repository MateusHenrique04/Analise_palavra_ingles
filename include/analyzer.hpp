#pragma once

#include "linguistics.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct WordEntry {
    std::string word;
    std::size_t count = 0;
    std::string example_sentence;
    std::vector<std::size_t> sentence_indices;
    std::vector<std::string> surface_forms;
    std::vector<std::pair<std::string, std::size_t>> collocates;

    int global_rank = 0;
    std::string band = "Off-list";
    std::string cefr = "--";
    std::string gloss_pt;
    double priority_score = 0.0;
    bool is_proper_noun = false;
    bool is_learning = false;
};

struct PhraseEntry {
    std::string phrase;
    std::size_t count = 0;
    bool is_phrasal_verb = false;
    std::string example_sentence;
    std::vector<std::size_t> sentence_indices;
};

struct BandDistribution {
    std::size_t k1_tokens = 0;
    std::size_t k2_tokens = 0;
    std::size_t k3_plus_tokens = 0;
    std::size_t awl_tokens = 0;
    std::size_t offlist_tokens = 0;
};

struct AnalysisOptions {
    std::unordered_set<std::string> stopwords;
    std::unordered_set<std::string> known_words;
    std::unordered_set<std::string> learning_words;
    std::unordered_set<std::string> ignored_words;
    bool lemmatize = false;
    bool separate_proper_nouns = true;
    const LinguisticResources* resources = nullptr;
};

struct AnalysisResult {
    std::size_t total_tokens = 0;
    std::size_t unique_words = 0;
    std::size_t total_sentences = 0;
    std::size_t stopword_tokens = 0;
    std::size_t known_tokens = 0;
    std::size_t learning_tokens = 0;
    std::size_t ignored_tokens = 0;
    std::size_t proper_noun_tokens = 0;
    double coverage_percent = 0.0;
    double roi_top50_coverage = 0.0;
    BandDistribution bands;

    std::vector<std::string> sentences;              // full sentences (never truncated)
    std::vector<char> sentence_starts_paragraph;     // 1 when sentences[i] opens a new paragraph
    std::vector<WordEntry> ranked_words;
    std::vector<WordEntry> proper_nouns;
    std::vector<PhraseEntry> ranked_phrases;
};

/// Normalizes typographic characters (curly quotes, NBSP, soft hyphens, CRLF) to plain ASCII equivalents.
std::string normalize_typography(std::string_view text);

/// Applies lightweight English suffix normalization (e.g. stories -> story, builds -> build).
std::string simple_lemmatize(std::string_view word);

/// Tokenizes English text into sentences and normalized words, filtering stopwords and known words.
AnalysisResult analyze_text(std::string_view text, const AnalysisOptions& options = {});

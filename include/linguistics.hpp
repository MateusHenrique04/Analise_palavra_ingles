#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct FreqInfo {
    int rank = 0;
    std::string band;
    std::string cefr;
    std::string gloss_pt;
};

struct LinguisticResources {
    std::unordered_map<std::string, std::string> lemma_map;
    std::unordered_map<std::string, FreqInfo> freq_map;
    std::unordered_set<std::string> phrasal_verbs;
};

/// Loads lemma mappings, frequency/CEFR data, and phrasal verbs from a data directory.
LinguisticResources load_linguistic_resources(const std::string& data_dir = "data");

/// Lemmatizes a lowercase English token using dictionary mappings first, then safe suffix rules.
std::string lemmatize_word(std::string_view word, const LinguisticResources& res);

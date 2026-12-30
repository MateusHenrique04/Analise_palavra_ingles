#include "linguistics.hpp"
#include "analyzer.hpp"
#include "app_paths.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace {

std::string trim_sv(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

bool ends_with(std::string_view str, std::string_view suffix) {
    return str.size() >= suffix.size() &&
           str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

LinguisticResources load_linguistic_resources(const std::string& data_dir) {
    LinguisticResources res;
    std::filesystem::path base = path_from_utf8(data_dir);

    // 1. Load lemma mappings (form \t lemma)
    if (std::ifstream f(base / "lemmas_en.tsv"); f) {
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            auto tab = line.find('\t');
            if (tab == std::string::npos) continue;
            std::string form = trim_sv(std::string_view(line).substr(0, tab));
            std::string lemma = trim_sv(std::string_view(line).substr(tab + 1));
            if (!form.empty() && !lemma.empty()) {
                res.lemma_map[std::move(form)] = std::move(lemma);
            }
        }
    }

    // 2. Load frequency / CEFR / PT glosses (word \t rank \t band \t cefr \t gloss_pt)
    if (std::ifstream f(base / "frequency_en.tsv"); f) {
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::stringstream ss(line);
            std::string word, rank_s, band, cefr, gloss;
            if (!std::getline(ss, word, '\t')) continue;
            if (!std::getline(ss, rank_s, '\t')) continue;
            if (!std::getline(ss, band, '\t')) continue;
            if (!std::getline(ss, cefr, '\t')) continue;
            std::getline(ss, gloss, '\t');

            word = trim_sv(word);
            if (word.empty()) continue;

            FreqInfo info;
            try {
                info.rank = std::stoi(trim_sv(rank_s));
            } catch (...) {
                info.rank = 0;
            }
            info.band = trim_sv(band);
            info.cefr = trim_sv(cefr);
            info.gloss_pt = trim_sv(gloss);
            res.freq_map[std::move(word)] = std::move(info);
        }
    }

    // 3. Load phrasal verbs / multi-word expressions
    if (std::ifstream f(base / "phrasal_verbs_en.txt"); f) {
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::string cleaned = trim_sv(line);
            if (!cleaned.empty()) {
                res.phrasal_verbs.insert(std::move(cleaned));
            }
        }
    }

    return res;
}

std::string lemmatize_word(std::string_view word, const LinguisticResources& res) {
    if (word.size() <= 2) {
        return std::string(word);
    }

    std::string key(word);
    if (auto it = res.lemma_map.find(key); it != res.lemma_map.end()) {
        return it->second;
    }

    // If the word itself is already a known base entry in freq_map, keep it.
    if (res.freq_map.contains(key)) {
        return key;
    }

    // Try silent-e restoration before falling back to simple_lemmatize
    if (ends_with(word, "ing") && word.size() > 5) {
        std::string stem_e = std::string(word.substr(0, word.size() - 3)) + "e";
        if (res.freq_map.contains(stem_e)) {
            return stem_e;
        }
    }
    if (ends_with(word, "ed") && word.size() > 4) {
        std::string stem_e = std::string(word.substr(0, word.size() - 1)); // e.g. baked -> bake
        if (res.freq_map.contains(stem_e)) {
            return stem_e;
        }
    }

    return simple_lemmatize(word);
}

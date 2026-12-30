#include "analyzer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_map>

namespace {

bool is_ascii_alpha(char ch) {
    return std::isalpha(static_cast<unsigned char>(ch)) != 0;
}

bool is_ascii_upper(char ch) {
    return std::isupper(static_cast<unsigned char>(ch)) != 0;
}

char to_ascii_lower(char ch) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
}

std::string collapse_whitespace(std::string_view input, std::size_t max_len = 240) {
    std::string out;
    out.reserve(input.size());
    bool prev_space = true;
    for (char ch : input) {
        if (std::isspace(static_cast<unsigned char>(ch)) != 0) {
            if (!prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
        } else {
            out.push_back(ch);
            prev_space = false;
        }
    }
    if (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    if (max_len > 10 && out.size() > max_len) {
        std::size_t cut = out.rfind(' ', max_len - 3);
        if (cut == std::string::npos || cut < max_len / 2) {
            cut = max_len - 3;
        }
        out.resize(cut);
        out += "...";
    }
    return out;
}

bool has_alnum(std::string_view text) {
    return std::any_of(text.begin(), text.end(), [](char ch) {
        return std::isalnum(static_cast<unsigned char>(ch)) != 0;
    });
}

bool is_closing_punct(char ch) {
    return ch == '"' || ch == '\'' || ch == ')' || ch == ']';
}

/// True when the '.' at position `dot` ends a common abbreviation or an initial (Mr. / Dr. / J. R. R.).
bool is_abbreviation_dot(std::string_view text, std::size_t dot) {
    std::size_t b = dot;
    while (b > 0 && is_ascii_alpha(text[b - 1])) {
        --b;
    }
    const std::size_t len = dot - b;
    if (len == 0) return false;
    if (len == 1 && is_ascii_upper(text[b])) return true; // initials
    std::string word;
    for (std::size_t k = b; k < dot; ++k) word.push_back(to_ascii_lower(text[k]));
    static const char* kAbbrev[] = {"mr", "mrs", "ms", "dr", "st", "jr", "sr", "vs", "prof", "mt"};
    for (const char* a : kAbbrev) {
        if (word == a) return true;
    }
    return false;
}

struct SplitOutput {
    std::vector<std::string> sentences;
    std::vector<char> starts_paragraph;
};

SplitOutput split_sentences(std::string_view text) {
    SplitOutput out;
    std::size_t start = 0;
    bool pending_paragraph = true;

    auto push_chunk = [&](std::string_view chunk) {
        std::string cleaned = collapse_whitespace(chunk, 0); // never truncate: the reader shows these
        if (!cleaned.empty() && has_alnum(cleaned)) {
            out.sentences.push_back(std::move(cleaned));
            out.starts_paragraph.push_back(pending_paragraph ? 1 : 0);
            pending_paragraph = false;
        }
    };

    for (std::size_t i = 0; i < text.size(); ++i) {
        char ch = text[i];
        bool is_sentence_end = (ch == '.' || ch == '!' || ch == '?');
        bool is_double_newline = false;
        if (ch == '\n') {
            std::size_t j = i + 1;
            while (j < text.size() && (text[j] == ' ' || text[j] == '\t' || text[j] == '\r')) ++j;
            is_double_newline = (j < text.size() && text[j] == '\n');
        }

        if (is_sentence_end) {
            std::size_t k = i;
            while (k + 1 < text.size() && (text[k + 1] == '.' || text[k + 1] == '!' || text[k + 1] == '?')) ++k;
            while (k + 1 < text.size() && is_closing_punct(text[k + 1])) ++k;
            const bool followed_by_break = (k + 1 >= text.size()) ||
                                           std::isspace(static_cast<unsigned char>(text[k + 1])) != 0;
            if (!followed_by_break || (ch == '.' && k == i && is_abbreviation_dot(text, i))) {
                is_sentence_end = false; // 3.14, example.com, Mr. Smith
            } else {
                i = k;
            }
        }

        if (is_sentence_end || is_double_newline) {
            push_chunk(text.substr(start, i - start + (is_sentence_end ? 1 : 0)));
            if (is_double_newline) pending_paragraph = true;
            start = i + 1;
        }
    }

    if (start < text.size()) {
        push_chunk(text.substr(start));
    }
    return out;
}

struct RawToken {
    std::string lower;
    bool was_capitalized = false;
    bool at_sentence_start = false;
};

std::vector<RawToken> tokenize_sentence(std::string_view sentence) {
    std::vector<RawToken> tokens;
    std::string current;
    bool first_char_upper = false;

    auto flush_token = [&]() {
        while (!current.empty() && (current.back() == '\'' || current.back() == '-')) {
            current.pop_back();
        }
        if (!current.empty()) {
            RawToken tok;
            tok.lower = std::move(current);
            tok.was_capitalized = first_char_upper;
            tok.at_sentence_start = tokens.empty();
            tokens.push_back(std::move(tok));
            current.clear();
            first_char_upper = false;
        }
    };

    for (std::size_t i = 0; i < sentence.size(); ++i) {
        char ch = sentence[i];
        if (is_ascii_alpha(ch)) {
            if (current.empty()) {
                first_char_upper = is_ascii_upper(ch);
            }
            current.push_back(to_ascii_lower(ch));
            continue;
        }

        bool is_internal_connector = (ch == '\'' || ch == '-') &&
                                     !current.empty() &&
                                     (i + 1 < sentence.size()) &&
                                     is_ascii_alpha(sentence[i + 1]);
        if (is_internal_connector) {
            current.push_back(ch);
        } else {
            flush_token();
        }
    }
    flush_token();
    return tokens;
}

bool ends_with(std::string_view str, std::string_view suffix) {
    return str.size() >= suffix.size() &&
           str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

void add_unique_limited(std::vector<std::string>& vec, const std::string& val, std::size_t limit) {
    if (vec.size() >= limit) return;
    if (std::find(vec.begin(), vec.end(), val) == vec.end()) {
        vec.push_back(val);
    }
}

} // namespace

std::string normalize_typography(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == '\r') {
            out.push_back('\n');
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            continue;
        }
        if (c == 0xC2 && i + 1 < text.size()) {
            const auto n = static_cast<unsigned char>(text[i + 1]);
            if (n == 0xA0) { out.push_back(' '); ++i; continue; }  // no-break space
            if (n == 0xAD) { ++i; continue; }                      // soft hyphen
        }
        if (c == 0xE2 && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0x80) {
            const auto n = static_cast<unsigned char>(text[i + 2]);
            switch (n) {
                case 0x98: case 0x99: case 0x9B: case 0xB2: out.push_back('\''); i += 2; continue; // ‘ ’ ‛ ′
                case 0x9C: case 0x9D: case 0x9F: case 0xB3: out.push_back('"'); i += 2; continue;  // “ ” ‟ ″
                case 0x8B: case 0x8C: case 0x8D: i += 2; continue;                                // zero-width chars
                case 0xA6: out += "..."; i += 2; continue;                                       // …
                default: break;
            }
        }
        if (c == 0xEF && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xBB &&
            static_cast<unsigned char>(text[i + 2]) == 0xBF) {
            i += 2; // stray BOM
            continue;
        }
        out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string simple_lemmatize(std::string_view word) {
    if (word.size() <= 3 || word.find('\'') != std::string_view::npos) {
        return std::string(word);
    }

    if (ends_with(word, "ies") && word.size() > 4) {
        return std::string(word.substr(0, word.size() - 3)) + "y";
    }
    if ((ends_with(word, "sses") || ends_with(word, "xes") || ends_with(word, "zes") ||
         ends_with(word, "ches") || ends_with(word, "shes")) && word.size() > 4) {
        return std::string(word.substr(0, word.size() - 2));
    }
    if (ends_with(word, "ing") && word.size() > 5) {
        std::string_view stem = word.substr(0, word.size() - 3);
        if (stem.size() >= 2 && stem.back() == stem[stem.size() - 2]) {
            stem.remove_suffix(1);
        }
        return std::string(stem);
    }
    if (ends_with(word, "ed") && word.size() > 4) {
        std::string_view stem = word.substr(0, word.size() - 2);
        if (stem.size() >= 2 && stem.back() == stem[stem.size() - 2]) {
            stem.remove_suffix(1);
        }
        return std::string(stem);
    }
    if (word.back() == 's' && !ends_with(word, "ss") && !ends_with(word, "us") && !ends_with(word, "is")) {
        return std::string(word.substr(0, word.size() - 1));
    }

    return std::string(word);
}

AnalysisResult analyze_text(std::string_view raw_text, const AnalysisOptions& options) {
    AnalysisResult result;
    const std::string text = normalize_typography(raw_text);
    {
        SplitOutput split = split_sentences(text);
        result.sentences = std::move(split.sentences);
        result.sentence_starts_paragraph = std::move(split.starts_paragraph);
    }
    result.total_sentences = result.sentences.size();

    std::unordered_set<std::string> all_unique;

    struct WordAccum {
        WordEntry entry;
        std::size_t mid_sentence_cap_count = 0;
        std::size_t lower_count = 0;
        std::vector<std::pair<std::string, std::size_t>> collocate_counts;

        void add_collocate(const std::string& nb) {
            for (auto& [k, v] : collocate_counts) {
                if (k == nb) {
                    ++v;
                    return;
                }
            }
            if (collocate_counts.size() < 24) {
                collocate_counts.emplace_back(nb, 1);
            }
        }
    };

    std::unordered_map<std::string, WordAccum> study_stats;
    std::unordered_map<std::string, PhraseEntry> phrase_stats;

    for (std::size_t s_idx = 0; s_idx < result.sentences.size(); ++s_idx) {
        const auto& sentence = result.sentences[s_idx];
        const auto tokens = tokenize_sentence(sentence);

        // Precompute lemmas for tokens in this sentence for collocation & phrase detection
        std::vector<std::string> norm_lemmas;
        norm_lemmas.reserve(tokens.size());

        for (std::size_t t_idx = 0; t_idx < tokens.size(); ++t_idx) {
            const auto& tok = tokens[t_idx];
            ++result.total_tokens;

            std::string lemma = tok.lower;
            if (options.lemmatize) {
                lemma = options.resources
                            ? lemmatize_word(tok.lower, *options.resources)
                            : simple_lemmatize(tok.lower);
            }
            norm_lemmas.push_back(lemma);

            // Track global band distribution
            if (options.resources) {
                auto fit = options.resources->freq_map.find(lemma);
                if (fit == options.resources->freq_map.end()) {
                    fit = options.resources->freq_map.find(tok.lower);
                }
                if (fit != options.resources->freq_map.end()) {
                    const auto& b = fit->second.band;
                    if (b == "K1") ++result.bands.k1_tokens;
                    else if (b == "K2") ++result.bands.k2_tokens;
                    else if (b == "AWL") ++result.bands.awl_tokens;
                    else ++result.bands.k3_plus_tokens;
                } else {
                    ++result.bands.offlist_tokens;
                }
            }

            if (options.stopwords.contains(tok.lower) || options.stopwords.contains(lemma)) {
                ++result.stopword_tokens;
                all_unique.insert(tok.lower);
                continue;
            }

            all_unique.insert(lemma);

            if (options.ignored_words.contains(lemma) || options.ignored_words.contains(tok.lower)) {
                ++result.ignored_tokens;
                continue;
            }

            if (options.known_words.contains(lemma) || options.known_words.contains(tok.lower)) {
                ++result.known_tokens;
                continue;
            }

            bool is_learning = options.learning_words.contains(lemma) || options.learning_words.contains(tok.lower);
            if (is_learning) {
                ++result.learning_tokens;
            }

            auto& acc = study_stats[lemma];
            if (acc.entry.count == 0) {
                acc.entry.word = lemma;
                acc.entry.example_sentence = collapse_whitespace(sentence, 240);
                acc.entry.is_learning = is_learning;
            }
            ++acc.entry.count;
            if (acc.entry.sentence_indices.size() < 40 &&
                (acc.entry.sentence_indices.empty() || acc.entry.sentence_indices.back() != s_idx)) {
                acc.entry.sentence_indices.push_back(s_idx);
            }
            add_unique_limited(acc.entry.surface_forms, tok.lower, 6);

            if (!tok.at_sentence_start) {
                if (tok.was_capitalized) {
                    ++acc.mid_sentence_cap_count;
                } else {
                    ++acc.lower_count;
                }
            }
        }

        // Collect collocations (neighboring non-stopword words in window +-2)
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            const std::string& w = norm_lemmas[i];
            auto sit = study_stats.find(w);
            if (sit == study_stats.end()) continue;

            for (int offset = -2; offset <= 2; ++offset) {
                if (offset == 0) continue;
                int j = static_cast<int>(i) + offset;
                if (j < 0 || j >= static_cast<int>(tokens.size())) continue;
                const std::string& nb = tokens[static_cast<std::size_t>(j)].lower;
                if (nb.size() >= 2 && !options.stopwords.contains(nb) && nb != w) {
                    sit->second.add_collocate(nb);
                }
            }
        }

        // Detect Phrasal Verbs & Multi-word Expressions (2-grams and 3-grams)
        if (options.resources && !options.resources->phrasal_verbs.empty()) {
            for (std::size_t i = 0; i < tokens.size(); ++i) {
                // Check 3-gram first (e.g. "look forward to", "get rid of")
                if (i + 2 < tokens.size()) {
                    std::string p3 = norm_lemmas[i] + " " + tokens[i + 1].lower + " " + tokens[i + 2].lower;
                    if (options.resources->phrasal_verbs.contains(p3)) {
                        auto& pe = phrase_stats[p3];
                        if (pe.count == 0) {
                            pe.phrase = p3;
                            pe.is_phrasal_verb = true;
                            pe.example_sentence = collapse_whitespace(sentence, 240);
                        }
                        ++pe.count;
                        if (pe.sentence_indices.size() < 20) pe.sentence_indices.push_back(s_idx);
                    }
                }
                // Check 2-gram (e.g. "figure out", "give up")
                if (i + 1 < tokens.size()) {
                    std::string p2 = norm_lemmas[i] + " " + tokens[i + 1].lower;
                    if (options.resources->phrasal_verbs.contains(p2)) {
                        auto& pe = phrase_stats[p2];
                        if (pe.count == 0) {
                            pe.phrase = p2;
                            pe.is_phrasal_verb = true;
                            pe.example_sentence = collapse_whitespace(sentence, 240);
                        }
                        ++pe.count;
                        if (pe.sentence_indices.size() < 20) pe.sentence_indices.push_back(s_idx);
                    }
                }
            }
        }
    }

    result.unique_words = all_unique.size();
    if (result.total_tokens > 0) {
        const std::size_t understood = result.stopword_tokens + result.known_tokens + result.ignored_tokens;
        result.coverage_percent = (static_cast<double>(understood) * 100.0) /
                                  static_cast<double>(result.total_tokens);
    }

    // Finalize entries: enrich with global freq/CEFR, collocates, proper noun detection
    for (auto& [_, acc] : study_stats) {
        WordEntry& e = acc.entry;

        if (options.resources) {
            auto fit = options.resources->freq_map.find(e.word);
            if (fit != options.resources->freq_map.end()) {
                e.global_rank = fit->second.rank;
                e.band = fit->second.band;
                e.cefr = fit->second.cefr;
                e.gloss_pt = fit->second.gloss_pt;
            }
        }

        // Proper noun heuristic: appeared capitalized mid-sentence, never lowercase, and not in general frequency list
        if (options.separate_proper_nouns &&
            e.global_rank == 0 &&
            acc.mid_sentence_cap_count > 0 &&
            acc.lower_count == 0) {
            e.is_proper_noun = true;
            result.proper_noun_tokens += e.count;
            result.proper_nouns.push_back(std::move(e));
            continue;
        }

        // Priority (ROI) score: text frequency boosted by general usefulness
        double global_boost = 1.0;
        if (e.global_rank > 0) {
            global_boost = 1.0 + (2000.0 / (static_cast<double>(e.global_rank) + 400.0));
        }
        e.priority_score = static_cast<double>(e.count) * global_boost;

        // Top 5 collocates
        auto& cols = acc.collocate_counts;
        std::sort(cols.begin(), cols.end(), [](const auto& a, const auto& b) {
            return a.second != b.second ? a.second > b.second : a.first < b.first;
        });
        if (cols.size() > 5) cols.resize(5);
        e.collocates = std::move(cols);

        result.ranked_words.push_back(std::move(e));
    }

    auto word_sorter = [](const WordEntry& a, const WordEntry& b) {
        if (a.count != b.count) return a.count > b.count;
        if (std::abs(a.priority_score - b.priority_score) > 1e-6) return a.priority_score > b.priority_score;
        return a.word < b.word;
    };

    std::sort(result.ranked_words.begin(), result.ranked_words.end(), word_sorter);
    std::sort(result.proper_nouns.begin(), result.proper_nouns.end(), word_sorter);

    for (auto& [_, pe] : phrase_stats) {
        result.ranked_phrases.push_back(std::move(pe));
    }
    std::sort(result.ranked_phrases.begin(), result.ranked_phrases.end(),
              [](const PhraseEntry& a, const PhraseEntry& b) {
                  return a.count != b.count ? a.count > b.count : a.phrase < b.phrase;
              });

    // Calculate projected coverage if user learns the top 50 study words
    if (result.total_tokens > 0) {
        std::size_t top50_gain = 0;
        const std::size_t n = std::min<std::size_t>(50, result.ranked_words.size());
        for (std::size_t i = 0; i < n; ++i) {
            top50_gain += result.ranked_words[i].count;
        }
        const std::size_t projected = result.stopword_tokens + result.known_tokens + result.ignored_tokens + top50_gain;
        result.roi_top50_coverage = std::min(100.0, (static_cast<double>(projected) * 100.0) /
                                                    static_cast<double>(result.total_tokens));
    }

    return result;
}

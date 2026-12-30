#include "analyzer.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace {

bool is_ascii_alpha(char ch) {
    return std::isalpha(static_cast<unsigned char>(ch)) != 0;
}

char to_ascii_lower(char ch) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
}

std::string collapse_whitespace(std::string_view input) {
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
    if (out.size() > 160) {
        out.resize(157);
        out += "...";
    }
    return out;
}

bool has_alnum(std::string_view text) {
    return std::any_of(text.begin(), text.end(), [](char ch) {
        return std::isalnum(static_cast<unsigned char>(ch)) != 0;
    });
}

std::vector<std::string> split_sentences(std::string_view text) {
    std::vector<std::string> sentences;
    std::size_t start = 0;

    for (std::size_t i = 0; i < text.size(); ++i) {
        char ch = text[i];
        bool is_sentence_end = (ch == '.' || ch == '!' || ch == '?');
        bool is_double_newline = (ch == '\n' && i + 1 < text.size() && text[i + 1] == '\n');

        if (is_sentence_end) {
            while (i + 1 < text.size() &&
                   (text[i + 1] == '"' || text[i + 1] == '\'' || text[i + 1] == ')' || text[i + 1] == ']')) {
                ++i;
            }
        }

        if (is_sentence_end || is_double_newline) {
            std::string cleaned = collapse_whitespace(
                text.substr(start, i - start + (is_sentence_end ? 1 : 0)));
            if (!cleaned.empty() && has_alnum(cleaned)) {
                sentences.push_back(std::move(cleaned));
            }
            start = i + 1;
        }
    }

    if (start < text.size()) {
        std::string tail = collapse_whitespace(text.substr(start));
        if (!tail.empty() && has_alnum(tail)) {
            sentences.push_back(std::move(tail));
        }
    }
    return sentences;
}

std::vector<std::string> tokenize_sentence(std::string_view sentence) {
    std::vector<std::string> tokens;
    std::string current;

    auto flush_token = [&]() {
        while (!current.empty() && (current.back() == '\'' || current.back() == '-')) {
            current.pop_back();
        }
        if (!current.empty()) {
            tokens.push_back(std::move(current));
            current.clear();
        }
    };

    for (std::size_t i = 0; i < sentence.size(); ++i) {
        char ch = sentence[i];
        if (is_ascii_alpha(ch)) {
            current.push_back(to_ascii_lower(ch));
            continue;
        }

        // Preserve internal apostrophes (don't) and hyphens (well-known) only between letters.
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

} // namespace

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

AnalysisResult analyze_text(std::string_view text, const AnalysisOptions& options) {
    AnalysisResult result;
    const auto sentences = split_sentences(text);
    result.total_sentences = sentences.size();

    std::unordered_set<std::string> all_unique;
    std::unordered_map<std::string, WordEntry> study_stats;

    for (const auto& sentence : sentences) {
        const auto tokens = tokenize_sentence(sentence);
        for (const auto& raw_word : tokens) {
            ++result.total_tokens;

            if (options.stopwords.contains(raw_word)) {
                ++result.stopword_tokens;
                all_unique.insert(raw_word);
                continue;
            }

            std::string word = options.lemmatize ? simple_lemmatize(raw_word) : raw_word;
            all_unique.insert(word);

            if (options.stopwords.contains(word)) {
                ++result.stopword_tokens;
                continue;
            }
            if (options.known_words.contains(word) || options.known_words.contains(raw_word)) {
                ++result.known_tokens;
                continue;
            }

            auto& entry = study_stats[word];
            if (entry.count == 0) {
                entry.word = word;
                entry.example_sentence = sentence;
            }
            ++entry.count;
        }
    }

    result.unique_words = all_unique.size();
    if (result.total_tokens > 0) {
        const std::size_t understood = result.stopword_tokens + result.known_tokens;
        result.coverage_percent = (static_cast<double>(understood) * 100.0) /
                                  static_cast<double>(result.total_tokens);
    }

    result.ranked_words.reserve(study_stats.size());
    for (auto& [_, entry] : study_stats) {
        result.ranked_words.push_back(std::move(entry));
    }

    std::sort(result.ranked_words.begin(), result.ranked_words.end(),
              [](const WordEntry& a, const WordEntry& b) {
                  if (a.count != b.count) {
                      return a.count > b.count;
                  }
                  return a.word < b.word;
              });

    return result;
}

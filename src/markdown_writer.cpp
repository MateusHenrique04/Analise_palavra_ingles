#include "markdown_writer.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>

namespace {

std::string escape_markdown_cell(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        if (ch == '|') {
            out += "\\|";
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

std::string escape_csv_field(std::string_view text) {
    std::string out = "\"";
    for (char ch : text) {
        if (ch == '"') {
            out += "\"\"";
        } else {
            out.push_back(ch);
        }
    }
    out.push_back('"');
    return out;
}

std::string make_cloze_sentence(std::string_view sentence, const std::vector<std::string>& forms, const std::string& base_word) {
    std::string lower_sent;
    lower_sent.reserve(sentence.size());
    for (char ch : sentence) {
        lower_sent.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }

    auto try_replace = [&](const std::string& target) -> std::string {
        if (target.empty()) return {};
        std::size_t pos = 0;
        while ((pos = lower_sent.find(target, pos)) != std::string::npos) {
            bool left_ok = (pos == 0) || !std::isalpha(static_cast<unsigned char>(sentence[pos - 1]));
            bool right_ok = (pos + target.size() >= sentence.size()) ||
                            !std::isalpha(static_cast<unsigned char>(sentence[pos + target.size()]));
            if (left_ok && right_ok) {
                std::string out(sentence.substr(0, pos));
                out += "{{c1::";
                out += sentence.substr(pos, target.size());
                out += "}}";
                out += sentence.substr(pos + target.size());
                return out;
            }
            pos += target.size();
        }
        return {};
    };

    for (const auto& f : forms) {
        if (auto res = try_replace(f); !res.empty()) return res;
    }
    if (auto res = try_replace(base_word); !res.empty()) return res;
    return std::string(sentence);
}

bool ensure_parent_dir(const std::filesystem::path& path, std::string& error_message) {
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            error_message = "Failed to create output directory: " + ec.message();
            return false;
        }
    }
    return true;
}

} // namespace

bool write_markdown_report(const std::filesystem::path& output_path,
                           const std::filesystem::path& source_name,
                           const AnalysisResult& result,
                           std::size_t top_n,
                           std::string& error_message) {
    if (!ensure_parent_dir(output_path, error_message)) {
        return false;
    }

    std::ofstream out(output_path, std::ios::binary);
    if (!out) {
        error_message = "Failed to write output file: " + output_path.string();
        return false;
    }

    const std::size_t limit = std::min(top_n, result.ranked_words.size());

    out << std::format("# Vocabulary Report: `{}`\n\n", source_name.filename().string());
    out << "## Summary\n\n";
    out << std::format("- **Total words (tokens):** {}\n", result.total_tokens);
    out << std::format("- **Unique words (types):** {}\n", result.unique_words);
    out << std::format("- **Total sentences:** {}\n", result.total_sentences);
    out << std::format("- **Lexical coverage (understood):** {:.1f}%\n", result.coverage_percent);
    out << std::format("- **Projected coverage after top 50 words:** {:.1f}%\n", result.roi_top50_coverage);
    out << std::format("- **New words to study:** {} (showing top {})\n\n", result.ranked_words.size(), limit);

    out << "## Top Words to Study\n\n";
    if (limit == 0) {
        out << "_No new words found outside stop words and known words._\n";
    } else {
        out << "| # | Word | CEFR | Freq | Gloss (PT) | Example in context |\n";
        out << "| ---: | :--- | :---: | :---: | :--- | :--- |\n";

        for (std::size_t i = 0; i < limit; ++i) {
            const auto& entry = result.ranked_words[i];
            out << std::format("| {} | `{}` | {} | {} | {} | *\"{}\"* |\n",
                               i + 1,
                               entry.word,
                               entry.cefr,
                               entry.count,
                               escape_markdown_cell(entry.gloss_pt.empty() ? "-" : entry.gloss_pt),
                               escape_markdown_cell(entry.example_sentence));
        }
    }

    if (!result.ranked_phrases.empty()) {
        const std::size_t plimit = std::min<std::size_t>(25, result.ranked_phrases.size());
        out << "\n## Phrasal Verbs & Expressions\n\n";
        out << "| # | Expression | Freq | Example in context |\n";
        out << "| ---: | :--- | :---: | :--- |\n";
        for (std::size_t i = 0; i < plimit; ++i) {
            const auto& p = result.ranked_phrases[i];
            out << std::format("| {} | `{}` | {} | *\"{}\"* |\n",
                               i + 1, p.phrase, p.count, escape_markdown_cell(p.example_sentence));
        }
    }

    out << "\n## Study Checklist\n\n";
    for (std::size_t i = 0; i < std::min<std::size_t>(limit, 20); ++i) {
        out << std::format("- [ ] `{}`\n", result.ranked_words[i].word);
    }

    return true;
}

bool write_anki_csv(const std::filesystem::path& csv_path,
                    const AnalysisResult& result,
                    std::size_t top_n,
                    std::string& error_message,
                    bool cloze_mode) {
    if (!ensure_parent_dir(csv_path, error_message)) {
        return false;
    }

    std::ofstream out(csv_path, std::ios::binary);
    if (!out) {
        error_message = "Failed to write Anki CSV file: " + csv_path.string();
        return false;
    }

    const std::size_t limit = std::min(top_n, result.ranked_words.size());
    out << "Word,ClozeSentence,Example,GlossPT,CEFR,Frequency\n";
    for (std::size_t i = 0; i < limit; ++i) {
        const auto& entry = result.ranked_words[i];
        std::string cloze = cloze_mode
                                ? make_cloze_sentence(entry.example_sentence, entry.surface_forms, entry.word)
                                : entry.example_sentence;
        out << escape_csv_field(entry.word) << ','
            << escape_csv_field(cloze) << ','
            << escape_csv_field(entry.example_sentence) << ','
            << escape_csv_field(entry.gloss_pt) << ','
            << escape_csv_field(entry.cefr) << ','
            << entry.count << '\n';
    }
    return true;
}

#include "analyzer.hpp"
#include "app_paths.hpp"
#include "cli.hpp"
#include "extractor.hpp"
#include "linguistics.hpp"
#include "markdown_writer.hpp"
#include "word_list.hpp"

#include <format>
#include <iostream>
#include <string>

int main(int argc, char* argv[]) {
    std::string error_message;
    auto opts = parse_cli(argc, argv, error_message);
    if (!opts) {
        std::cerr << std::format("Error: {}\n\n", error_message);
        print_usage();
        return 1;
    }

    if (opts->show_help) {
        print_usage();
        return 0;
    }

    // Default list paths are relative to data/; resolve them next to the executable when needed.
    const auto data_dir = find_data_dir();
    auto resolve_default = [&](std::filesystem::path& p) {
        std::error_code ec;
        if (p.is_relative() && !std::filesystem::exists(p, ec) && p.parent_path() == "data") {
            p = data_dir / p.filename();
        }
    };
    resolve_default(opts->stopwords_path);
    resolve_default(opts->known_words_path);

    if (!opts->mark_known_words.empty()) {
        int added = append_known_words(opts->known_words_path, opts->mark_known_words, error_message);
        if (added < 0) {
            std::cerr << std::format("Error: {}\n", error_message);
            return 1;
        }
        std::cout << std::format("Added {} new word(s) to '{}'.\n",
                                 added,
                                 opts->known_words_path.string());
        if (opts->input_path.empty()) {
            return 0;
        }
    }

    auto text = extract_text_from_file(opts->input_path, error_message);
    if (!text) {
        std::cerr << std::format("Error: {}\n", error_message);
        return 1;
    }

    const LinguisticResources resources = load_linguistic_resources(path_to_utf8(data_dir));

    AnalysisOptions analysis_opts;
    analysis_opts.stopwords = load_word_list(opts->stopwords_path);
    analysis_opts.known_words = load_word_list(opts->known_words_path);
    analysis_opts.lemmatize = opts->lemmatize;
    analysis_opts.resources = &resources;

    const AnalysisResult result = analyze_text(*text, analysis_opts);

    if (!write_markdown_report(opts->output_path, opts->input_path, result, opts->top_n, error_message)) {
        std::cerr << std::format("Error: {}\n", error_message);
        return 1;
    }

    if (!opts->anki_csv_path.empty()) {
        if (!write_anki_csv(opts->anki_csv_path, result, opts->top_n, error_message)) {
            std::cerr << std::format("Error: {}\n", error_message);
            return 1;
        }
        std::cout << std::format("Anki CSV exported to '{}'.\n", opts->anki_csv_path.string());
    }

    std::cout << std::format("Analyzed '{}' ({} tokens, {} unique, {:.1f}% coverage).\n",
                             opts->input_path.filename().string(),
                             result.total_tokens,
                             result.unique_words,
                             result.coverage_percent);
    std::cout << std::format("Report written to '{}'.\n", opts->output_path.string());
    return 0;
}

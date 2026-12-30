#include "cli.hpp"

#include <charconv>
#include <iostream>
#include <string_view>

namespace {

std::optional<std::size_t> parse_positive_size(std::string_view value) {
    std::size_t parsed = 0;
    const auto* begin = value.data();
    const auto* end = value.data() + value.size();
    auto [ptr, ec] = std::from_chars(begin, end, parsed);
    if (ec != std::errc{} || ptr != end || parsed == 0) {
        return std::nullopt;
    }
    return parsed;
}

void split_comma_words(std::string_view csv, std::vector<std::string>& out) {
    std::size_t start = 0;
    while (start < csv.size()) {
        auto comma = csv.find(',', start);
        if (comma == std::string_view::npos) {
            out.emplace_back(csv.substr(start));
            break;
        }
        if (comma > start) {
            out.emplace_back(csv.substr(start, comma - start));
        }
        start = comma + 1;
    }
}

} // namespace

void print_usage() {
    std::cout << "corpus-analyzer v0.2.0 - English Corpus & Vocabulary Analyzer\n\n"
              << "Usage:\n"
              << "  corpus-analyzer <input.(txt|epub|pdf)> [options]\n"
              << "  corpus-analyzer --mark-known <w1,w2,...> [--known <file.txt>]\n\n"
              << "Options:\n"
              << "  -o, --output <file.md>      Output Markdown report path (default: <input>_report.md)\n"
              << "  --top <N>                   Number of top words to include (default: 50)\n"
              << "  --stopwords <file.txt>      Stop words list (default: data/stopwords_en.txt)\n"
              << "  --known <file.txt>          Known words list (default: data/known_words.txt)\n"
              << "  --lemmatize                 Group basic English inflections (-s, -ed, -ing)\n"
              << "  --anki-csv <file.csv>       Export top words and examples as Anki CSV\n"
              << "  --mark-known <w1,w2,...>    Add learned words to known words file\n"
              << "  -h, --help                  Show this help message\n";
}

std::optional<CliOptions> parse_cli(int argc, char* argv[], std::string& error_message) {
    CliOptions opts;

    auto require_value = [&](int& idx, std::string_view flag) -> std::optional<std::string_view> {
        if (idx + 1 >= argc) {
            error_message = "Missing value for " + std::string(flag);
            return std::nullopt;
        }
        return std::string_view(argv[++idx]);
    };

    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];

        if (arg == "-h" || arg == "--help") {
            opts.show_help = true;
            return opts;
        }
        if (arg == "-o" || arg == "--output") {
            auto val = require_value(i, arg);
            if (!val) return std::nullopt;
            opts.output_path = *val;
            continue;
        }
        if (arg == "--top") {
            auto val = require_value(i, arg);
            if (!val) return std::nullopt;
            auto parsed = parse_positive_size(*val);
            if (!parsed) {
                error_message = "Invalid --top value (expected a positive integer)";
                return std::nullopt;
            }
            opts.top_n = *parsed;
            continue;
        }
        if (arg == "--stopwords") {
            auto val = require_value(i, arg);
            if (!val) return std::nullopt;
            opts.stopwords_path = *val;
            continue;
        }
        if (arg == "--known") {
            auto val = require_value(i, arg);
            if (!val) return std::nullopt;
            opts.known_words_path = *val;
            continue;
        }
        if (arg == "--anki-csv") {
            auto val = require_value(i, arg);
            if (!val) return std::nullopt;
            opts.anki_csv_path = *val;
            continue;
        }
        if (arg == "--mark-known") {
            auto val = require_value(i, arg);
            if (!val) return std::nullopt;
            split_comma_words(*val, opts.mark_known_words);
            continue;
        }
        if (arg == "--lemmatize") {
            opts.lemmatize = true;
            continue;
        }
        if (!arg.empty() && arg.front() == '-') {
            error_message = "Unknown option: " + std::string(arg);
            return std::nullopt;
        }
        if (!opts.input_path.empty()) {
            error_message = "Multiple input files specified; expected only one.";
            return std::nullopt;
        }
        opts.input_path = arg;
    }

    if (opts.input_path.empty() && opts.mark_known_words.empty()) {
        error_message = "No input file provided.";
        return std::nullopt;
    }

    if (!opts.input_path.empty() && opts.output_path.empty()) {
        opts.output_path = opts.input_path.stem().string() + "_report.md";
    }

    return opts;
}

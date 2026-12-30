#include "word_list.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>

namespace {

std::string normalize_entry(std::string_view raw) {
    std::size_t start = 0;
    while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start]))) {
        ++start;
    }
    std::size_t end = raw.size();
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1]))) {
        --end;
    }

    std::string out;
    out.reserve(end - start);
    for (std::size_t i = start; i < end; ++i) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(raw[i]))));
    }
    return out;
}

} // namespace

std::unordered_set<std::string> load_word_list(const std::filesystem::path& path) {
    std::unordered_set<std::string> words;
    std::ifstream file(path);
    if (!file) {
        return words;
    }

    std::string line;
    while (std::getline(file, line)) {
        auto hash_pos = line.find('#');
        if (hash_pos != std::string::npos) {
            line.resize(hash_pos);
        }
        std::string cleaned = normalize_entry(line);
        if (!cleaned.empty()) {
            words.insert(std::move(cleaned));
        }
    }
    return words;
}

int append_known_words(const std::filesystem::path& path,
                       const std::vector<std::string>& words,
                       std::string& error_message) {
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            error_message = "Failed to create directory for known words: " + ec.message();
            return -1;
        }
    }

    auto existing = load_word_list(path);
    std::ofstream out(path, std::ios::app);
    if (!out) {
        error_message = "Failed to open known words file for writing: " + path.string();
        return -1;
    }

    int added = 0;
    for (const auto& raw : words) {
        std::string word = normalize_entry(raw);
        if (!word.empty() && existing.insert(word).second) {
            out << word << '\n';
            ++added;
        }
    }
    return added;
}

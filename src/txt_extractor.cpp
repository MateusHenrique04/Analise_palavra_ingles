#include "txt_extractor.hpp"

#include <fstream>
#include <sstream>

std::optional<std::string> extract_txt(const std::filesystem::path& path,
                                       std::string& error_message) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        error_message = "File not found: " + path.string();
        return std::nullopt;
    }
    if (!std::filesystem::is_regular_file(path, ec)) {
        error_message = "Path is not a regular file: " + path.string();
        return std::nullopt;
    }

    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error_message = "Failed to open file: " + path.string();
        return std::nullopt;
    }

    std::ostringstream buffer;
    buffer << file.rdbuf();
    std::string content = buffer.str();

    // Strip UTF-8 BOM if present so the first word isn't polluted.
    if (content.size() >= 3 &&
        static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB &&
        static_cast<unsigned char>(content[2]) == 0xBF) {
        content.erase(0, 3);
    }

    return content;
}

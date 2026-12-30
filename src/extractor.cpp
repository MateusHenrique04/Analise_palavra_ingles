#include "extractor.hpp"

#include "epub_extractor.hpp"
#include "pdf_extractor.hpp"
#include "txt_extractor.hpp"

#include <cctype>
#include <string>

namespace {

std::string lowercase_ext(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    for (char& ch : ext) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext;
}

} // namespace

std::optional<std::string> extract_text_from_file(const std::filesystem::path& path,
                                                  std::string& error_message) {
    const std::string ext = lowercase_ext(path);
    if (ext == ".txt") {
        return extract_txt(path, error_message);
    }
    if (ext == ".epub") {
        return extract_epub(path, error_message);
    }
    if (ext == ".pdf") {
        return extract_pdf(path, error_message);
    }

    error_message = "Unsupported file format '" + ext + "' (expected .txt, .epub, or .pdf).";
    return std::nullopt;
}

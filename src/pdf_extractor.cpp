#include "pdf_extractor.hpp"

#include <array>
#include <cctype>
#include <cstdio>

namespace {

bool is_alpha(char ch) {
    return std::isalpha(static_cast<unsigned char>(ch)) != 0;
}

} // namespace

std::string dehyphenate_pdf_text(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());

    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '-' && !out.empty() && is_alpha(out.back())) {
            std::size_t next = i + 1;
            if (next < raw.size() && raw[next] == '\r') {
                ++next;
            }
            if (next < raw.size() && raw[next] == '\n') {
                std::size_t after_nl = next + 1;
                while (after_nl < raw.size() && (raw[after_nl] == ' ' || raw[after_nl] == '\t')) {
                    ++after_nl;
                }
                if (after_nl < raw.size() && is_alpha(raw[after_nl])) {
                    i = after_nl - 1;
                    continue;
                }
            }
        }
        out.push_back(raw[i]);
    }
    return out;
}

std::optional<std::string> extract_pdf(const std::filesystem::path& path,
                                       std::string& error_message) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec)) {
        error_message = "PDF file not found.";
        return std::nullopt;
    }

#ifdef _WIN32
    // Wide command line so paths with accents (e.g. "Área de Trabalho") work.
    const std::wstring path_w = path.wstring();
    if (path_w.find(L'"') != std::wstring::npos) {
        error_message = "PDF path contains unsupported quote character.";
        return std::nullopt;
    }
    const std::wstring cmd = L"pdftotext -enc UTF-8 \"" + path_w + L"\" - 2>nul";
    FILE* pipe = _wpopen(cmd.c_str(), L"rb");
#else
    const std::string path_str = path.string();
    if (path_str.find('"') != std::string::npos) {
        error_message = "PDF path contains unsupported quote character.";
        return std::nullopt;
    }
    const std::string cmd = "pdftotext -enc UTF-8 \"" + path_str + "\" - 2>/dev/null";
    FILE* pipe = popen(cmd.c_str(), "r");
#endif
    if (!pipe) {
        error_message = "Failed to launch 'pdftotext'.";
        return std::nullopt;
    }

    std::string raw_output;
    std::array<char, 4096> buffer{};
    while (std::size_t n = std::fread(buffer.data(), 1, buffer.size(), pipe)) {
        raw_output.append(buffer.data(), n);
    }

#ifdef _WIN32
    int status = _pclose(pipe);
#else
    int status = pclose(pipe);
#endif

    if (status != 0) {
        error_message = "PDF extraction failed (is Poppler's 'pdftotext' installed and in PATH?).";
        return std::nullopt;
    }

    return dehyphenate_pdf_text(raw_output);
}

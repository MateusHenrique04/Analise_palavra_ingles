#include "epub_extractor.hpp"

#include <miniz.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::string to_lower_ascii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

bool is_html_chapter_entry(std::string_view filename) {
    std::string lower = to_lower_ascii(filename);
    auto has_ext = [&](std::string_view ext) {
        return lower.size() >= ext.size() &&
               lower.compare(lower.size() - ext.size(), ext.size(), ext) == 0;
    };
    if (!has_ext(".xhtml") && !has_ext(".html") && !has_ext(".htm")) {
        return false;
    }
    // Skip navigation/TOC files when possible.
    if (lower.find("nav.") != std::string::npos || lower.find("toc.") != std::string::npos) {
        return false;
    }
    return true;
}

std::string decode_html_entity(std::string_view entity) {
    if (entity == "amp") return "&";
    if (entity == "lt") return "<";
    if (entity == "gt") return ">";
    if (entity == "quot") return "\"";
    if (entity == "apos" || entity == "#39" || entity == "#x27") return "'";
    if (entity == "nbsp" || entity == "#160") return " ";
    if (entity == "rsquo" || entity == "lsquo" || entity == "#8217" || entity == "#8216") return "'";
    if (entity == "rdquo" || entity == "ldquo" || entity == "#8220" || entity == "#8221") return "\"";
    if (entity == "mdash" || entity == "#8212") return " -- ";
    if (entity == "ndash" || entity == "#8211") return "-";
    if (entity == "hellip" || entity == "#8230") return "...";
    return " ";
}

bool is_block_tag(std::string_view tag_name) {
    return tag_name == "p" || tag_name == "div" || tag_name == "br" ||
           tag_name == "li" || tag_name == "h1" || tag_name == "h2" ||
           tag_name == "h3" || tag_name == "h4" || tag_name == "h5" ||
           tag_name == "h6" || tag_name == "blockquote" || tag_name == "tr";
}

} // namespace

std::string strip_html_to_text(std::string_view html) {
    std::string out;
    out.reserve(html.size() / 2);

    bool in_script_or_style = false;

    for (std::size_t i = 0; i < html.size(); ++i) {
        char ch = html[i];

        if (ch == '<') {
            auto close = html.find('>', i + 1);
            if (close == std::string_view::npos) {
                break;
            }

            std::string_view raw_tag = html.substr(i + 1, close - i - 1);
            std::string lower_tag = to_lower_ascii(raw_tag);

            // Extract tag name (strip leading '/' and attributes).
            std::string_view tag_view = lower_tag;
            bool is_closing = false;
            if (!tag_view.empty() && tag_view.front() == '/') {
                is_closing = true;
                tag_view.remove_prefix(1);
            }
            auto space_pos = tag_view.find_first_of(" \t\r\n/");
            if (space_pos != std::string_view::npos) {
                tag_view = tag_view.substr(0, space_pos);
            }

            if (tag_view == "script" || tag_view == "style") {
                in_script_or_style = !is_closing;
            } else if (!in_script_or_style && is_block_tag(tag_view)) {
                if (!out.empty() && out.back() != '\n') {
                    out.push_back('\n');
                }
            }

            i = close;
            continue;
        }

        if (in_script_or_style) {
            continue;
        }

        if (ch == '&') {
            auto semi = html.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 12) {
                out += decode_html_entity(html.substr(i + 1, semi - i - 1));
                i = semi;
                continue;
            }
        }

        out.push_back(ch);
    }

    return out;
}

std::optional<std::string> extract_epub(const std::filesystem::path& path,
                                        std::string& error_message) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec)) {
        error_message = "EPUB file not found: " + path.string();
        return std::nullopt;
    }

    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, path.string().c_str(), 0)) {
        error_message = "Failed to open EPUB archive (invalid ZIP): " + path.string();
        return std::nullopt;
    }

    const mz_uint num_files = mz_zip_reader_get_num_files(&zip);
    std::vector<std::string> chapter_names;
    for (mz_uint i = 0; i < num_files; ++i) {
        mz_zip_archive_file_stat stat{};
        if (mz_zip_reader_file_stat(&zip, i, &stat) && !stat.m_is_directory) {
            if (is_html_chapter_entry(stat.m_filename)) {
                chapter_names.emplace_back(stat.m_filename);
            }
        }
    }
    std::sort(chapter_names.begin(), chapter_names.end());

    std::string full_text;
    for (const auto& name : chapter_names) {
        std::size_t uncomp_size = 0;
        void* raw = mz_zip_reader_extract_file_to_heap(&zip, name.c_str(), &uncomp_size, 0);
        if (!raw) {
            continue;
        }
        std::string_view html(static_cast<const char*>(raw), uncomp_size);
        full_text += strip_html_to_text(html);
        full_text += "\n\n";
        mz_free(raw);
    }

    mz_zip_reader_end(&zip);

    if (full_text.empty()) {
        error_message = "No readable HTML/XHTML chapters found in EPUB: " + path.string();
        return std::nullopt;
    }
    return full_text;
}

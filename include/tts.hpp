#pragma once

#include <string>

/// Opens an external URL (e.g., YouGlish, SkELL, Cambridge Dictionary) in the default browser.
void open_external_url(const std::string& url);

/// URL-encodes a word or phrase for dictionary/corpus lookup links.
std::string url_encode(const std::string& text);

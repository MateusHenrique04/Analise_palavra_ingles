#include "app_paths.hpp"

#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

fs::path executable_dir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 4] = {};
    const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len > 0 && len < std::size(buf)) {
        return fs::path(std::wstring(buf, len)).parent_path();
    }
#else
    std::error_code ec;
    auto p = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) return p.parent_path();
#endif
    std::error_code ec2;
    return fs::current_path(ec2);
}

namespace {

bool looks_like_data_dir(const fs::path& dir) {
    std::error_code ec;
    return fs::exists(dir / "stopwords_en.txt", ec) || fs::exists(dir / "frequency_en.tsv", ec);
}

} // namespace

fs::path find_data_dir(bool* found) {
    std::error_code ec;
    const fs::path exe = executable_dir();
    const fs::path candidates[] = {
        fs::current_path(ec) / "data",
        exe / "data",
        exe.parent_path() / "data",
        exe.parent_path().parent_path() / "data",
    };
    for (const auto& c : candidates) {
        if (looks_like_data_dir(c)) {
            if (found) *found = true;
            return c.lexically_normal();
        }
    }
    if (found) *found = false;
    return (exe / "data").lexically_normal();
}

fs::path path_from_utf8(const std::string& utf8) {
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string path_to_utf8(const fs::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
}

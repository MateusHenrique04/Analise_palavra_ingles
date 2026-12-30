#include "analyzer.hpp"
#include "app_paths.hpp"
#include "extractor.hpp"
#include "linguistics.hpp"
#include "markdown_writer.hpp"
#include "tts.hpp"
#include "vocab_store.hpp"
#include "word_list.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <imgui_stdlib.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
std::optional<fs::path> open_file_dialog(const wchar_t* filter) {
    wchar_t filename[4096] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = filename;
    ofn.nMaxFile = static_cast<DWORD>(std::size(filename));
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) {
        return fs::path(std::wstring(filename));
    }
    return std::nullopt;
}

std::optional<fs::path> save_file_dialog(const wchar_t* filter,
                                         const wchar_t* default_ext,
                                         const std::string& default_name_utf8) {
    wchar_t filename[4096] = {};
    int wlen = MultiByteToWideChar(CP_UTF8, 0,
                                   default_name_utf8.c_str(),
                                   static_cast<int>(default_name_utf8.size()),
                                   filename,
                                   static_cast<int>(std::size(filename)) - 1);
    if (wlen > 0 && wlen < static_cast<int>(std::size(filename))) {
        filename[wlen] = L'\0';
    }
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = filename;
    ofn.nMaxFile = static_cast<DWORD>(std::size(filename));
    ofn.lpstrDefExt = default_ext;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn)) {
        return fs::path(std::wstring(filename));
    }
    return std::nullopt;
}
#endif

enum class WorkspaceTab {
    Home = 0,
    Reader = 1,
    Vocabulary = 2,
    Flashcards = 3
};

struct Fonts {
    ImFont* ui = nullptr;
    ImFont* ui_small = nullptr;
    ImFont* heading = nullptr;
    ImFont* title = nullptr;
    std::array<ImFont*, 4> reader_sizes{nullptr, nullptr, nullptr, nullptr};
};

struct PageRange {
    int start_sentence = 0; // inclusive
    int end_sentence = 0;   // exclusive
};

struct WordSnapshot {
    std::string word;
    std::optional<VocabRecord> before;
};

struct UndoAction {
    std::string label;
    std::vector<WordSnapshot> snapshots;
};

struct Toast {
    std::string message;
    bool is_error = false;
    bool can_undo = false;
    double expires_at = 0.0;
};

struct AsyncJob {
    std::atomic<bool> running{false};
    std::atomic<bool> ready{false};
    std::thread worker;
    std::mutex mtx;
    std::string source_label;
    fs::path source_path;
    bool is_file = false;
    std::string extracted_text;
    AnalysisResult result;
    std::string error;

    void join_if_needed() {
        if (worker.joinable()) {
            worker.join();
        }
    }
};

struct AppState {
    WorkspaceTab active_tab = WorkspaceTab::Home;
    Fonts fonts;
    float ui_scale = 1.0f;

    fs::path data_dir;
    bool data_found = true;
    fs::path stopwords_path;
    fs::path state_path;
    fs::path legacy_known_path;
    fs::path library_path;
    fs::path settings_path;
    fs::path current_file_path;

    std::string paste_buffer;
    char filter_text[128] = "";
    std::string note_buffer;
    bool note_dirty = false;
    double note_saved_until = 0.0;

    // Persisted settings
    int top_n = 100;
    int reader_font_idx = 1; // 0=18px, 1=21px, 2=24px, 3=28px
    bool use_stopwords = true;
    bool use_known_words = true;
    bool lemmatize = true;
    bool separate_proper_nouns = true;
    bool auto_advance_word = true;
    bool calibration_dismissed = false;

    // Filters & modals
    int cefr_filter = 0; // 0=Todos, 1=Essenciais (A1-B1), 2=Intermediário (B2), 3=Avançado (C1+)
    int vocab_mode = 0;  // 0=Palavras Novas, 1=Estudando, 2=Expressões, 3=Nomes Próprios
    bool show_paste_modal = false;
    bool show_settings_modal = false;
    bool focus_paste_next = false;

    // Reader state
    std::vector<PageRange> pages;
    int reader_page = 0;
    bool scroll_reader_top = false;

    // Selected word card
    std::string selected_word;
    std::string selected_sentence;

    // Flashcards SRS
    std::vector<VocabRecord> srs_queue;
    std::size_t srs_index = 0;
    std::size_t srs_reviewed_count = 0;
    bool srs_show_answer = false;
    bool srs_cram_mode = false;
    bool srs_session_finished = false;

    // Data stores
    LinguisticResources resources;
    std::unordered_set<std::string> stopwords;
    VocabStore vocab;
    std::vector<LibraryEntry> library;

    // Active analysis
    bool has_result = false;
    std::string current_title;
    std::string cached_text;
    AnalysisResult result;
    std::vector<std::size_t> filtered_indices;
    bool filter_dirty = true;
    std::string last_filter_text;
    int last_cefr_filter = -1;
    int last_vocab_mode = -1;

    // Undo & feedback
    std::vector<UndoAction> undo_stack;
    Toast toast;

    AsyncJob job;
};

AppState* g_drop_state = nullptr;

std::int64_t now_epoch() {
    return static_cast<std::int64_t>(std::time(nullptr));
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

std::string canonical_path_key(const fs::path& p) {
    std::error_code ec;
    fs::path abs = fs::weakly_canonical(p, ec);
    if (ec) abs = p.lexically_normal();
    std::string key = path_to_utf8(abs);
#ifdef _WIN32
    for (char& ch : key) {
        if (ch == '\\') ch = '/';
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
#endif
    return key;
}

void show_toast(AppState& state, const std::string& msg, bool is_error = false, bool can_undo = false, double duration = 4.5) {
    state.toast.message = msg;
    state.toast.is_error = is_error;
    state.toast.can_undo = can_undo;
    state.toast.expires_at = ImGui::GetTime() + duration;
}

// -----------------------------------------------------------------------------
// Settings persistence (data/settings.ini)
// -----------------------------------------------------------------------------
void load_settings(AppState& state) {
    std::ifstream in(state.settings_path);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string val = line.substr(eq + 1);
        while (!val.empty() && (val.back() == '\r' || val.back() == '\n' || val.back() == ' ')) val.pop_back();
        try {
            if (key == "lemmatize") state.lemmatize = (val == "1");
            else if (key == "use_stopwords") state.use_stopwords = (val == "1");
            else if (key == "use_known_words") state.use_known_words = (val == "1");
            else if (key == "separate_proper_nouns") state.separate_proper_nouns = (val == "1");
            else if (key == "auto_advance_word") state.auto_advance_word = (val == "1");
            else if (key == "calibration_dismissed") state.calibration_dismissed = (val == "1");
            else if (key == "reader_font_idx") state.reader_font_idx = std::clamp(std::stoi(val), 0, 3);
            else if (key == "top_n") state.top_n = std::clamp(std::stoi(val), 10, 1000);
        } catch (...) {}
    }
}

void save_settings(const AppState& state) {
    std::error_code ec;
    if (state.settings_path.has_parent_path()) {
        fs::create_directories(state.settings_path.parent_path(), ec);
    }
    std::ofstream out(state.settings_path, std::ios::binary);
    if (!out) return;
    out << "# Corpus Studio settings\n"
        << "lemmatize=" << (state.lemmatize ? 1 : 0) << '\n'
        << "use_stopwords=" << (state.use_stopwords ? 1 : 0) << '\n'
        << "use_known_words=" << (state.use_known_words ? 1 : 0) << '\n'
        << "separate_proper_nouns=" << (state.separate_proper_nouns ? 1 : 0) << '\n'
        << "auto_advance_word=" << (state.auto_advance_word ? 1 : 0) << '\n'
        << "calibration_dismissed=" << (state.calibration_dismissed ? 1 : 0) << '\n'
        << "reader_font_idx=" << state.reader_font_idx << '\n'
        << "top_n=" << state.top_n << '\n';
}

// -----------------------------------------------------------------------------
// Deduplicated library helpers & reading position
// -----------------------------------------------------------------------------
fs::path resolve_library_path(const std::string& raw_utf8, const fs::path& project_root) {
    fs::path p = path_from_utf8(raw_utf8);
    std::error_code ec;
    if (p.is_relative() && !fs::exists(p, ec)) {
        fs::path alt = project_root / p;
        if (fs::exists(alt, ec)) return alt;
    }
    return p;
}

void deduplicate_library(std::vector<LibraryEntry>& lib, const fs::path& project_root) {
    std::vector<LibraryEntry> clean;
    std::unordered_set<std::string> seen;
    for (auto& e : lib) {
        fs::path resolved = resolve_library_path(e.path, project_root);
        std::error_code ec;
        if (fs::exists(resolved, ec)) {
            fs::path canon = fs::weakly_canonical(resolved, ec);
            if (!ec) e.path = path_to_utf8(canon);
        }
        std::string key = canonical_path_key(resolved);
        if (seen.insert(key).second) {
            clean.push_back(std::move(e));
        }
    }
    lib = std::move(clean);
}

void persist_reading_position(AppState& state) {
    if (!state.has_result || state.current_file_path.empty() || state.pages.empty()) return;
    const int p = std::clamp(state.reader_page, 0, static_cast<int>(state.pages.size()) - 1);
    const std::size_t sent = static_cast<std::size_t>(state.pages[static_cast<std::size_t>(p)].start_sentence);
    const std::string cur_key = canonical_path_key(state.current_file_path);

    for (auto& entry : state.library) {
        if (canonical_path_key(path_from_utf8(entry.path)) == cur_key) {
            entry.last_sentence = sent;
            entry.last_coverage = state.result.coverage_percent;
            entry.last_opened_epoch = now_epoch();
            save_library(state.library_path, state.library);
            return;
        }
    }
}

void rebuild_pages(AppState& state) {
    state.pages.clear();
    const int n = static_cast<int>(state.result.sentences.size());
    if (n == 0) return;

    // Character-budget pagination (~1050 chars/page), breaking neatly at paragraph boundaries when near target.
    constexpr std::size_t kTargetChars = 1050;
    constexpr std::size_t kSoftParagraphMin = 700;
    constexpr std::size_t kMaxChars = 1450;

    int start = 0;
    while (start < n) {
        std::size_t chars = 0;
        int end = start;
        while (end < n) {
            const bool starts_para = (end > start) &&
                                     (static_cast<std::size_t>(end) < state.result.sentence_starts_paragraph.size()) &&
                                     (state.result.sentence_starts_paragraph[static_cast<std::size_t>(end)] != 0);
            if (starts_para && chars >= kSoftParagraphMin) {
                break;
            }
            const std::size_t slen = state.result.sentences[static_cast<std::size_t>(end)].size() + 2;
            if (end > start && chars + slen > kMaxChars) {
                break;
            }
            chars += slen;
            ++end;
            if (chars >= kTargetChars) {
                break;
            }
        }
        state.pages.push_back(PageRange{start, end});
        start = end;
    }
}

int page_for_sentence(const AppState& state, std::size_t sent_idx) {
    for (int i = 0; i < static_cast<int>(state.pages.size()); ++i) {
        const auto& r = state.pages[static_cast<std::size_t>(i)];
        if (static_cast<int>(sent_idx) >= r.start_sentence && static_cast<int>(sent_idx) < r.end_sentence) {
            return i;
        }
    }
    return 0;
}

void go_to_page(AppState& state, int new_page) {
    if (state.pages.empty()) return;
    int clamped = std::clamp(new_page, 0, static_cast<int>(state.pages.size()) - 1);
    if (clamped != state.reader_page) {
        state.reader_page = clamped;
        state.scroll_reader_top = true;
        persist_reading_position(state);
    }
}

// -----------------------------------------------------------------------------
// Analysis, Vocab updates, Undo, and SRS helpers
// -----------------------------------------------------------------------------
const WordEntry* find_word_entry(const AnalysisResult& res, const std::string& lemma) {
    for (const auto& e : res.ranked_words) {
        if (e.word == lemma) return &e;
    }
    for (const auto& e : res.proper_nouns) {
        if (e.word == lemma) return &e;
    }
    return nullptr;
}

void push_undo(AppState& state, UndoAction action) {
    if (action.snapshots.empty()) return;
    state.undo_stack.push_back(std::move(action));
    if (state.undo_stack.size() > 50) {
        state.undo_stack.erase(state.undo_stack.begin());
    }
}

WordSnapshot capture_snapshot(const AppState& state, const std::string& word) {
    const VocabRecord* rec = state.vocab.get_record(word);
    return WordSnapshot{word, rec ? std::optional<VocabRecord>(*rec) : std::nullopt};
}

void save_vocab_with_toast(AppState& state) {
    std::string err;
    if (!state.vocab.save(state.state_path, state.legacy_known_path, err)) {
        show_toast(state, "Erro ao salvar vocabulário: " + err, true);
    }
}

void reanalyze_cached(AppState& state) {
    if (state.cached_text.empty()) return;

    int prev_sentence = 0;
    if (!state.pages.empty()) {
        const int p = std::clamp(state.reader_page, 0, static_cast<int>(state.pages.size()) - 1);
        prev_sentence = state.pages[static_cast<std::size_t>(p)].start_sentence;
    }

    AnalysisOptions opts;
    if (state.use_stopwords) opts.stopwords = state.stopwords;
    if (state.use_known_words) opts.known_words = state.vocab.known_word_set();
    opts.learning_words = state.vocab.learning_word_set();
    opts.ignored_words = state.vocab.ignored_word_set();
    opts.lemmatize = state.lemmatize;
    opts.separate_proper_nouns = state.separate_proper_nouns;
    opts.resources = &state.resources;

    state.result = analyze_text(state.cached_text, opts);
    state.has_result = true;
    state.filter_dirty = true;
    rebuild_pages(state);
    state.reader_page = page_for_sentence(state, static_cast<std::size_t>(prev_sentence));
}

void recompute_coverage_fast(AppState& state) {
    if (!state.has_result || state.result.total_tokens == 0) return;
    const std::size_t understood = state.result.stopword_tokens +
                                   state.result.known_tokens +
                                   state.result.ignored_tokens;
    state.result.coverage_percent = std::min(
        100.0,
        (static_cast<double>(understood) * 100.0) / static_cast<double>(state.result.total_tokens));

    std::size_t top50_gain = 0;
    const std::size_t n = std::min<std::size_t>(50, state.result.ranked_words.size());
    for (std::size_t i = 0; i < n; ++i) {
        top50_gain += state.result.ranked_words[i].count;
    }
    state.result.roi_top50_coverage = std::min(
        100.0,
        (static_cast<double>(understood + top50_gain) * 100.0) / static_cast<double>(state.result.total_tokens));
}

void apply_fast_status_update(AppState& state, const std::string& word, VocabStatus new_status) {
    save_vocab_with_toast(state);
    if (!state.has_result) return;

    auto& rw = state.result.ranked_words;
    bool found_in_ranked = false;
    for (std::size_t i = 0; i < rw.size(); ++i) {
        if (rw[i].word == word) {
            found_in_ranked = true;
            if (new_status == VocabStatus::Known || new_status == VocabStatus::Ignored) {
                if (rw[i].is_learning && state.result.learning_tokens >= rw[i].count) {
                    state.result.learning_tokens -= rw[i].count;
                }
                if (new_status == VocabStatus::Known) state.result.known_tokens += rw[i].count;
                else state.result.ignored_tokens += rw[i].count;
                rw.erase(rw.begin() + static_cast<std::ptrdiff_t>(i));
                state.filter_dirty = true;
            } else {
                const bool now_learning = (new_status == VocabStatus::Learning);
                if (now_learning && !rw[i].is_learning) state.result.learning_tokens += rw[i].count;
                else if (!now_learning && rw[i].is_learning && state.result.learning_tokens >= rw[i].count) {
                    state.result.learning_tokens -= rw[i].count;
                }
                rw[i].is_learning = now_learning;
                state.filter_dirty = true;
            }
            break;
        }
    }

    if (!found_in_ranked && (new_status == VocabStatus::New || new_status == VocabStatus::Learning)) {
        // Word was previously Known/Ignored so it's not in ranked_words: reanalyze cleanly.
        reanalyze_cached(state);
    } else {
        recompute_coverage_fast(state);
    }
    persist_reading_position(state);
}

void commit_note(AppState& state, bool show_saved_feedback = true) {
    if (!state.note_dirty || state.selected_word.empty()) return;
    state.note_dirty = false;

    const std::string& w = state.selected_word;
    const VocabStatus prev_status = state.vocab.get_status(w);
    state.vocab.set_note(w, state.note_buffer);

    // Like LingQ/Lute: writing a translation/note on a New word starts studying it automatically.
    if (prev_status == VocabStatus::New && !state.note_buffer.empty()) {
        if (!state.selected_sentence.empty()) {
            state.vocab.set_context(w, state.selected_sentence);
        }
        state.vocab.record_srs_review(w, 0, now_epoch());
        apply_fast_status_update(state, w, VocabStatus::Learning);
    } else {
        save_vocab_with_toast(state);
    }
    if (show_saved_feedback) {
        state.note_saved_until = ImGui::GetTime() + 2.0;
    }
}

void select_word(AppState& state, const std::string& word, const std::string& sentence = "") {
    if (state.note_dirty && state.selected_word != word) {
        commit_note(state, false);
    }
    state.selected_word = word;
    if (!sentence.empty()) {
        state.selected_sentence = sentence;
    } else {
        state.selected_sentence.clear();
        if (const WordEntry* e = find_word_entry(state.result, word)) {
            state.selected_sentence = e->example_sentence;
        }
    }
    const VocabRecord* rec = state.vocab.get_record(word);
    state.note_buffer = rec ? rec->note : "";
    state.note_dirty = false;
    state.note_saved_until = 0.0;
}

void refresh_srs_queue(AppState& state, bool cram_ahead = false) {
    state.srs_cram_mode = cram_ahead;
    state.srs_queue = state.vocab.get_due_cards(now_epoch(), cram_ahead);
    state.srs_index = 0;
    state.srs_reviewed_count = 0;
    state.srs_show_answer = false;
    state.srs_session_finished = false;
}

void perform_undo(AppState& state) {
    if (state.undo_stack.empty()) return;
    UndoAction action = std::move(state.undo_stack.back());
    state.undo_stack.pop_back();

    for (const auto& snap : action.snapshots) {
        state.vocab.restore(snap.word, snap.before);
    }
    save_vocab_with_toast(state);
    if (state.has_result) {
        reanalyze_cached(state);
        persist_reading_position(state);
    }
    if (!state.selected_word.empty()) {
        const VocabRecord* rec = state.vocab.get_record(state.selected_word);
        state.note_buffer = rec ? rec->note : "";
        state.note_dirty = false;
    }
    if (state.active_tab == WorkspaceTab::Flashcards) {
        refresh_srs_queue(state, state.srs_cram_mode);
    }
    show_toast(state, "Desfeito: " + action.label, false, !state.undo_stack.empty(), 3.0);
}

void start_analysis_async(AppState& state, const fs::path& file_path, const std::string& label, bool is_file, const std::string& raw_text = "") {
    if (state.job.running.load()) return;
    commit_note(state, false);
    state.job.join_if_needed();

    state.job.running = true;
    state.job.ready = false;

    AnalysisOptions opts;
    if (state.use_stopwords) opts.stopwords = state.stopwords;
    if (state.use_known_words) opts.known_words = state.vocab.known_word_set();
    opts.learning_words = state.vocab.learning_word_set();
    opts.ignored_words = state.vocab.ignored_word_set();
    opts.lemmatize = state.lemmatize;
    opts.separate_proper_nouns = state.separate_proper_nouns;
    opts.resources = &state.resources;

    state.job.worker = std::thread([&state, file_path, label, is_file, raw_text, opts]() {
        std::string err;
        std::string text = raw_text;
        if (is_file) {
            auto extracted = extract_text_from_file(file_path, err);
            if (!extracted) {
                std::lock_guard<std::mutex> lk(state.job.mtx);
                state.job.error = err;
                state.job.extracted_text.clear();
                state.job.running = false;
                state.job.ready = true;
                return;
            }
            text = std::move(*extracted);
        }

        AnalysisResult res = analyze_text(text, opts);
        {
            std::lock_guard<std::mutex> lk(state.job.mtx);
            state.job.error.clear();
            state.job.source_label = label;
            state.job.source_path = file_path;
            state.job.is_file = is_file;
            state.job.extracted_text = std::move(text);
            state.job.result = std::move(res);
        }
        state.job.running = false;
        state.job.ready = true;
    });
}

void poll_async_job(AppState& state) {
    if (!state.job.ready.exchange(false)) return;

    std::lock_guard<std::mutex> lk(state.job.mtx);
    if (!state.job.error.empty()) {
        show_toast(state, "Não foi possível abrir: " + state.job.error, true, false, 6.0);
        return;
    }

    state.cached_text = std::move(state.job.extracted_text);
    state.result = std::move(state.job.result);
    state.has_result = true;
    state.filter_dirty = true;
    state.selected_word.clear();
    state.selected_sentence.clear();
    state.note_buffer.clear();
    state.note_dirty = false;

    rebuild_pages(state);

    std::size_t resume_sentence = 0;
    if (state.job.is_file) {
        state.current_file_path = state.job.source_path;
        state.current_title = path_to_utf8(state.job.source_path.filename());
        if (state.current_title.empty()) state.current_title = state.job.source_label;

        std::error_code ec;
        if (fs::exists(state.current_file_path, ec)) {
            const std::string key = canonical_path_key(state.current_file_path);
            auto it = std::find_if(state.library.begin(), state.library.end(), [&](const LibraryEntry& e) {
                return canonical_path_key(path_from_utf8(e.path)) == key;
            });
            if (it != state.library.end()) {
                resume_sentence = it->last_sentence;
                state.library.erase(it);
            }
            LibraryEntry entry{
                path_to_utf8(fs::weakly_canonical(state.current_file_path, ec)),
                state.current_title,
                now_epoch(),
                state.result.coverage_percent,
                state.result.total_tokens,
                resume_sentence
            };
            if (ec) entry.path = path_to_utf8(state.current_file_path);
            state.library.insert(state.library.begin(), std::move(entry));
            if (state.library.size() > 10) state.library.resize(10);
            save_library(state.library_path, state.library);
        }
    } else {
        state.current_file_path.clear();
        state.current_title = state.job.source_label;
    }

    state.reader_page = page_for_sentence(state, resume_sentence);
    state.scroll_reader_top = true;

    if (state.active_tab == WorkspaceTab::Home) {
        state.active_tab = WorkspaceTab::Reader;
    }

    if (resume_sentence > 0 && state.reader_page > 0) {
        show_toast(state,
                   std::format("Retomando '{}' na página {} de {}.",
                               state.current_title,
                               state.reader_page + 1,
                               std::max<std::size_t>(1, state.pages.size())),
                   false, false, 3.5);
    }
}

void glfw_drop_callback(GLFWwindow* /*window*/, int count, const char** paths) {
    if (!g_drop_state || count <= 0 || !paths || !paths[0]) return;
    fs::path p = path_from_utf8(paths[0]);
    start_analysis_async(*g_drop_state, p, path_to_utf8(p.filename()), true);
}

// -----------------------------------------------------------------------------
// Theme & Formatting helpers
// -----------------------------------------------------------------------------
void apply_clean_theme(float scale) {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 0.0f;
    s.ChildRounding = 10.0f;
    s.FrameRounding = 7.0f;
    s.PopupRounding = 9.0f;
    s.GrabRounding = 7.0f;
    s.ScrollbarRounding = 8.0f;
    s.TabRounding = 7.0f;

    s.WindowPadding = ImVec2(16.0f, 14.0f);
    s.FramePadding = ImVec2(11.0f, 7.0f);
    s.ItemSpacing = ImVec2(9.0f, 8.0f);
    s.ChildBorderSize = 1.0f;
    s.WindowBorderSize = 0.0f;
    s.PopupBorderSize = 1.0f;
    s.ScrollbarSize = 11.0f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = ImVec4(0.92f, 0.94f, 0.97f, 1.00f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.55f, 0.60f, 0.69f, 1.00f);
    c[ImGuiCol_WindowBg] = ImVec4(0.08f, 0.09f, 0.13f, 1.00f);
    c[ImGuiCol_ChildBg] = ImVec4(0.11f, 0.13f, 0.18f, 1.00f);
    c[ImGuiCol_PopupBg] = ImVec4(0.12f, 0.14f, 0.20f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.24f, 0.29f, 0.38f, 0.38f);
    c[ImGuiCol_Separator] = ImVec4(0.24f, 0.29f, 0.38f, 0.38f);
    c[ImGuiCol_FrameBg] = ImVec4(0.15f, 0.18f, 0.24f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.20f, 0.24f, 0.32f, 1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.23f, 0.28f, 0.38f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.23f, 0.51f, 0.96f, 1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.31f, 0.58f, 0.98f, 1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.17f, 0.42f, 0.84f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.23f, 0.51f, 0.96f, 0.30f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.23f, 0.51f, 0.96f, 0.48f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.23f, 0.51f, 0.96f, 0.65f);
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.13f, 0.15f, 0.21f, 1.00f);
    c[ImGuiCol_TableRowBg] = ImVec4(0.11f, 0.13f, 0.18f, 0.00f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(0.14f, 0.17f, 0.23f, 0.45f);
    c[ImGuiCol_PlotHistogram] = ImVec4(0.12f, 0.75f, 0.51f, 1.00f);
    c[ImGuiCol_CheckMark] = ImVec4(0.35f, 0.68f, 1.00f, 1.00f);

    if (scale > 1.01f) {
        s.ScaleAllSizes(scale);
    }
}

ImVec4 coverage_color(double cov) {
    if (cov >= 95.0) return ImVec4(0.20f, 0.84f, 0.54f, 1.0f);
    if (cov >= 88.0) return ImVec4(0.96f, 0.76f, 0.26f, 1.0f);
    return ImVec4(0.95f, 0.44f, 0.44f, 1.0f);
}

const char* coverage_hint(double cov) {
    if (cov >= 95.0) return "Leitura fluida (ideal)";
    if (cov >= 88.0) return "Bom nível de desafio";
    return "Texto desafiador";
}

std::string format_interval_pt(double days) {
    if (days < 1.0 / 24.0) {
        int mins = std::max(1, static_cast<int>(std::round(days * 1440.0)));
        return std::format("{} min", mins);
    }
    if (days < 1.0) {
        int hrs = std::max(1, static_cast<int>(std::round(days * 24.0)));
        return std::format("{} h", hrs);
    }
    int d = std::max(1, static_cast<int>(std::round(days)));
    return d == 1 ? "1 dia" : std::format("{} dias", d);
}

std::string format_time_until_pt(std::int64_t target_epoch, std::int64_t now) {
    if (target_epoch <= now) return "agora";
    const double secs = static_cast<double>(target_epoch - now);
    if (secs < 3600.0) {
        int m = std::max(1, static_cast<int>(std::ceil(secs / 60.0)));
        return m == 1 ? "em 1 minuto" : std::format("em {} minutos", m);
    }
    if (secs < 86400.0) {
        int h = std::max(1, static_cast<int>(std::round(secs / 3600.0)));
        return h == 1 ? "em 1 hora" : std::format("em {} horas", h);
    }
    int d = std::max(1, static_cast<int>(std::round(secs / 86400.0)));
    return d == 1 ? "em 1 dia" : std::format("em {} dias", d);
}

std::string make_cloze_mask(std::string_view sentence, const std::string& target, const std::vector<std::string>& forms) {
    std::string lower = to_lower_ascii(sentence);
    auto replace_one = [&](const std::string& tok) -> std::string {
        if (tok.empty()) return {};
        std::size_t pos = 0;
        while ((pos = lower.find(tok, pos)) != std::string::npos) {
            bool l = (pos == 0) || !std::isalpha(static_cast<unsigned char>(sentence[pos - 1]));
            bool r = (pos + tok.size() >= sentence.size()) || !std::isalpha(static_cast<unsigned char>(sentence[pos + tok.size()]));
            if (l && r) {
                return std::string(sentence.substr(0, pos)) + "[ _____ ]" + std::string(sentence.substr(pos + tok.size()));
            }
            pos += tok.size();
        }
        return {};
    };
    for (const auto& f : forms) {
        if (auto res = replace_one(f); !res.empty()) return res;
    }
    if (auto res = replace_one(target); !res.empty()) return res;
    // Fallback: prefix match for simple inflections when the book isn't open (e.g. target="reluctant" or "build" -> "builds")
    if (target.size() >= 4) {
        std::size_t pos = 0;
        while ((pos = lower.find(target, pos)) != std::string::npos) {
            bool l = (pos == 0) || !std::isalpha(static_cast<unsigned char>(sentence[pos - 1]));
            if (l) {
                std::size_t end = pos + target.size();
                while (end < sentence.size() && std::isalpha(static_cast<unsigned char>(sentence[end]))) ++end;
                if (end - pos <= target.size() + 4) {
                    return std::string(sentence.substr(0, pos)) + "[ _____ ]" + std::string(sentence.substr(end));
                }
            }
            pos += target.size();
        }
    }
    return std::string(sentence);
}

// -----------------------------------------------------------------------------
// Reader tokenization & page-level word helpers
// -----------------------------------------------------------------------------
struct ReaderSpan {
    std::string text;
    bool is_word = false;
    std::string lemma;
    VocabStatus status = VocabStatus::Known;
};

std::vector<ReaderSpan> tokenize_for_reader(const AppState& state, const std::string& sentence) {
    std::vector<ReaderSpan> spans;
    std::size_t i = 0;
    while (i < sentence.size()) {
        if (std::isalpha(static_cast<unsigned char>(sentence[i]))) {
            std::size_t j = i;
            while (j < sentence.size()) {
                char c = sentence[j];
                if (std::isalpha(static_cast<unsigned char>(c))) {
                    ++j;
                } else if ((c == '\'' || c == '-') && j + 1 < sentence.size() &&
                           std::isalpha(static_cast<unsigned char>(sentence[j + 1]))) {
                    ++j;
                } else {
                    break;
                }
            }
            std::string raw = sentence.substr(i, j - i);
            std::string low = to_lower_ascii(raw);
            std::string lemma = state.lemmatize ? lemmatize_word(low, state.resources) : low;

            VocabStatus st = VocabStatus::Known;
            if (!state.use_stopwords || (!state.stopwords.contains(low) && !state.stopwords.contains(lemma))) {
                st = state.vocab.get_status(lemma);
            }
            spans.push_back({std::move(raw), true, std::move(lemma), st});
            i = j;
        } else {
            std::size_t j = i;
            while (j < sentence.size() && !std::isalpha(static_cast<unsigned char>(sentence[j]))) {
                ++j;
            }
            spans.push_back({sentence.substr(i, j - i), false, {}, VocabStatus::Known});
            i = j;
        }
    }
    return spans;
}

struct PageNewWord {
    std::string lemma;
    std::string sentence;
};

std::vector<PageNewWord> collect_new_words_on_page(const AppState& state, int page_idx) {
    std::vector<PageNewWord> out;
    if (page_idx < 0 || page_idx >= static_cast<int>(state.pages.size())) return out;
    const auto& range = state.pages[static_cast<std::size_t>(page_idx)];
    std::unordered_set<std::string> seen;

    for (int s = range.start_sentence; s < range.end_sentence; ++s) {
        const auto& sent = state.result.sentences[static_cast<std::size_t>(s)];
        auto spans = tokenize_for_reader(state, sent);
        for (const auto& sp : spans) {
            if (sp.is_word && sp.status == VocabStatus::New && seen.insert(sp.lemma).second) {
                out.push_back({sp.lemma, sent});
            }
        }
    }
    return out;
}

void jump_to_adjacent_new_word(AppState& state, bool backwards = false) {
    auto words = collect_new_words_on_page(state, state.reader_page);
    if (words.empty()) {
        state.selected_word.clear();
        state.selected_sentence.clear();
        return;
    }
    int cur = -1;
    for (int i = 0; i < static_cast<int>(words.size()); ++i) {
        if (words[static_cast<std::size_t>(i)].lemma == state.selected_word) {
            cur = i;
            break;
        }
    }
    int next = 0;
    if (cur >= 0) {
        next = backwards ? (cur - 1 + static_cast<int>(words.size())) % static_cast<int>(words.size())
                         : (cur + 1) % static_cast<int>(words.size());
    } else if (backwards) {
        next = static_cast<int>(words.size()) - 1;
    }
    const auto& pick = words[static_cast<std::size_t>(next)];
    select_word(state, pick.lemma, pick.sentence);
}

void set_word_status_with_undo(AppState& state,
                               const std::string& word,
                               VocabStatus target,
                               const std::string& context_sentence,
                               bool allow_auto_advance = false) {
    commit_note(state, false);

    // Find next blue word BEFORE mutating so auto-advance flows naturally.
    std::optional<PageNewWord> next_word;
    if (allow_auto_advance && state.auto_advance_word && state.active_tab == WorkspaceTab::Reader) {
        auto page_words = collect_new_words_on_page(state, state.reader_page);
        for (std::size_t i = 0; i < page_words.size(); ++i) {
            if (page_words[i].lemma == word) {
                if (i + 1 < page_words.size()) next_word = page_words[i + 1];
                else if (i > 0) next_word = page_words[0];
                break;
            }
        }
    }

    UndoAction undo;
    const char* verb = (target == VocabStatus::Learning) ? "Estudar"
                     : (target == VocabStatus::Known)    ? "Já conheço"
                     : (target == VocabStatus::Ignored)  ? "Ignorar"
                                                         : "Nova";
    undo.label = std::format("{}: {}", verb, word);
    undo.snapshots.push_back(capture_snapshot(state, word));
    push_undo(state, std::move(undo));

    state.vocab.set_status(word, target);
    if (target == VocabStatus::Learning) {
        if (!context_sentence.empty()) {
            state.vocab.set_context(word, context_sentence);
        }
        state.vocab.record_srs_review(word, 0, now_epoch());
    }
    apply_fast_status_update(state, word, target);

    if (allow_auto_advance && state.auto_advance_word && state.active_tab == WorkspaceTab::Reader) {
        if (next_word && next_word->lemma != word) {
            select_word(state, next_word->lemma, next_word->sentence);
        } else {
            state.selected_word.clear();
            state.selected_sentence.clear();
        }
    }
}

void finish_current_page_and_advance(AppState& state) {
    if (!state.has_result || state.pages.empty()) return;
    commit_note(state, false);

    auto new_words = collect_new_words_on_page(state, state.reader_page);
    if (!new_words.empty()) {
        UndoAction undo;
        undo.label = std::format("Concluir página ({} palavra{})",
                                 new_words.size(),
                                 new_words.size() == 1 ? "" : "s");
        for (const auto& nw : new_words) {
            undo.snapshots.push_back(capture_snapshot(state, nw.lemma));
            state.vocab.set_status(nw.lemma, VocabStatus::Known);
        }
        push_undo(state, std::move(undo));
        save_vocab_with_toast(state);
        reanalyze_cached(state);
        persist_reading_position(state);

        show_toast(state,
                   std::format("Página concluída: {} palavra{} marcada{} como conhecida{}.",
                               new_words.size(),
                               new_words.size() == 1 ? "" : "s",
                               new_words.size() == 1 ? "" : "s",
                               new_words.size() == 1 ? "" : "s"),
                   false, true, 5.0);
    }

    state.selected_word.clear();
    state.selected_sentence.clear();

    if (state.reader_page + 1 < static_cast<int>(state.pages.size())) {
        go_to_page(state, state.reader_page + 1);
    } else if (new_words.empty()) {
        show_toast(state, "Você chegou ao final deste texto!", false, false, 3.5);
    }
}

// -----------------------------------------------------------------------------
// Export helpers with real feedback
// -----------------------------------------------------------------------------
#ifdef _WIN32
void export_anki_csv_dialog(AppState& state) {
    std::string stem = state.current_file_path.empty()
                           ? "corpus_study"
                           : path_to_utf8(state.current_file_path.stem());
    if (auto out = save_file_dialog(L"CSV para Anki (*.csv)\0*.csv\0", L"csv", stem + "_anki.csv")) {
        std::string err;
        if (write_anki_csv(*out, state.result, static_cast<std::size_t>(state.top_n), err, true)) {
            show_toast(state, "Anki CSV exportado: " + path_to_utf8(out->filename()));
        } else {
            show_toast(state, "Erro ao exportar CSV: " + err, true, false, 6.0);
        }
    }
}

void export_markdown_dialog(AppState& state) {
    std::string stem = state.current_file_path.empty()
                           ? "corpus_study"
                           : path_to_utf8(state.current_file_path.stem());
    if (auto out = save_file_dialog(L"Relatório Markdown (*.md)\0*.md\0", L"md", stem + "_report.md")) {
        std::string err;
        if (write_markdown_report(*out, path_from_utf8(state.current_title), state.result, static_cast<std::size_t>(state.top_n), err)) {
            show_toast(state, "Relatório salvo: " + path_to_utf8(out->filename()));
        } else {
            show_toast(state, "Erro ao exportar relatório: " + err, true, false, 6.0);
        }
    }
}

void open_file_via_dialog(AppState& state) {
    if (auto chosen = open_file_dialog(L"Livros e Textos (*.epub;*.pdf;*.txt)\0*.epub;*.pdf;*.txt\0Todos (*.*)\0*.*\0")) {
        start_analysis_async(state, *chosen, path_to_utf8(chosen->filename()), true);
    }
}
#endif

// -----------------------------------------------------------------------------
// UI Components
// -----------------------------------------------------------------------------
void render_badge(const char* text, ImVec4 bg, ImVec4 fg) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 sz = ImGui::CalcTextSize(text);
    ImVec2 pad(7.0f * ImGui::GetFontSize() / 17.0f, 2.5f);
    ImVec2 p = ImGui::GetCursorScreenPos();
    dl->AddRectFilled(p, ImVec2(p.x + sz.x + pad.x * 2.0f, p.y + sz.y + pad.y * 2.0f),
                      ImGui::ColorConvertFloat4ToU32(bg), 6.0f);
    dl->AddText(ImVec2(p.x + pad.x, p.y + pad.y), ImGui::ColorConvertFloat4ToU32(fg), text);
    ImGui::Dummy(ImVec2(sz.x + pad.x * 2.0f, sz.y + pad.y * 2.0f));
}

void render_word_card_panel(AppState& state) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.12f, 0.15f, 0.21f, 1.0f));
    ImGui::BeginChild("WordCard", ImVec2(0, 0), ImGuiChildFlags_Borders);
    ImGui::PopStyleColor();

    const std::string w = state.selected_word;
    const WordEntry* entry = find_word_entry(state.result, w);
    auto freq_it = state.resources.freq_map.find(w);
    const VocabStatus st = state.vocab.get_status(w);

    // Header + Close button
    if (state.fonts.heading) ImGui::PushFont(state.fonts.heading);
    ImGui::TextColored(ImVec4(0.45f, 0.80f, 1.0f, 1.0f), "%s", w.c_str());
    if (state.fonts.heading) ImGui::PopFont();

    ImGui::SameLine(ImGui::GetContentRegionMax().x - 32.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.19f, 0.23f, 0.31f, 1.0f));
    if (ImGui::SmallButton(" × ")) {
        commit_note(state, false);
        state.selected_word.clear();
        state.selected_sentence.clear();
        ImGui::PopStyleColor();
        ImGui::EndChild();
        return;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Fechar (Esc)");
    ImGui::PopStyleColor();

    // Metadata pills: CEFR, global rank, occurrences
    if (freq_it != state.resources.freq_map.end()) {
        render_badge(freq_it->second.cefr.c_str(), ImVec4(0.20f, 0.35f, 0.58f, 0.65f), ImVec4(0.76f, 0.89f, 1.0f, 1.0f));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("#%d mais usada", freq_it->second.rank);
    } else {
        ImGui::TextDisabled("Vocabulário específico");
    }
    if (entry) {
        ImGui::SameLine();
        ImGui::TextDisabled("• %zu× no texto", entry->count);
    }

    ImGui::Spacing();

    // Meaning / Gloss
    if (freq_it != state.resources.freq_map.end() && !freq_it->second.gloss_pt.empty()) {
        ImGui::TextDisabled("Significado offline");
        ImGui::TextWrapped("%s", freq_it->second.gloss_pt.c_str());
    } else {
        ImGui::TextDisabled("Sem definição offline — traduza com 1 clique abaixo:");
    }

    ImGui::Spacing();

    // Personal Note (auto-saves on Enter or focus loss)
    ImGui::TextDisabled("Sua tradução / nota");
    if (ImGui::GetTime() < state.note_saved_until) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.24f, 0.82f, 0.55f, 1.0f), "• Salvo");
    }
    ImGui::SetNextItemWidth(-1.0f);
    bool enter_pressed = ImGui::InputTextWithHint("##Note",
                                                  "Digite sua tradução e pressione Enter...",
                                                  &state.note_buffer,
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::IsItemEdited()) {
        state.note_dirty = true;
    }
    if (enter_pressed || ImGui::IsItemDeactivatedAfterEdit()) {
        commit_note(state, true);
    }

    ImGui::Spacing();

    // Big status buttons with keyboard shortcut hints
    ImGui::TextDisabled("Status da palavra (atalhos 1, 2, 3)");
    auto action_btn = [&](const char* label, VocabStatus target, ImVec4 active_col, float w_btn) {
        bool active = (st == target);
        ImGui::PushStyleColor(ImGuiCol_Button, active ? active_col : ImVec4(0.18f, 0.21f, 0.28f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? active_col : ImVec4(active_col.x * 0.7f, active_col.y * 0.7f, active_col.z * 0.7f, 0.9f));
        if (ImGui::Button(label, ImVec2(w_btn, 36.0f))) {
            set_word_status_with_undo(state, w, target, state.selected_sentence, true);
        }
        ImGui::PopStyleColor(2);
    };

    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float bw = (ImGui::GetContentRegionAvail().x - gap * 2.0f) / 3.0f;
    action_btn("1 Estudar", VocabStatus::Learning, ImVec4(0.85f, 0.56f, 0.12f, 1.0f), bw);
    ImGui::SameLine();
    action_btn("2 Conheço", VocabStatus::Known, ImVec4(0.14f, 0.66f, 0.44f, 1.0f), bw);
    ImGui::SameLine();
    action_btn("3 Ignorar", VocabStatus::Ignored, ImVec4(0.42f, 0.45f, 0.53f, 1.0f), bw);

    ImGui::Spacing();

    // Translation & Pronunciation links (always accessible)
    ImGui::TextDisabled("Traduzir e ouvir pronúncia");
    const std::string enc_w = url_encode(w);
    const float half_w = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;

    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.17f, 0.22f, 0.31f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.23f, 0.30f, 0.42f, 1.0f));

    if (ImGui::Button("Google Tradutor", ImVec2(half_w, 32.0f))) {
        open_external_url("https://translate.google.com/?sl=en&tl=pt&text=" + enc_w + "&op=translate");
    }
    ImGui::SameLine();
    const bool has_sent = !state.selected_sentence.empty();
    if (!has_sent) ImGui::BeginDisabled();
    if (ImGui::Button("Traduzir Frase", ImVec2(half_w, 32.0f))) {
        open_external_url("https://translate.google.com/?sl=en&tl=pt&text=" + url_encode(state.selected_sentence) + "&op=translate");
    }
    if (!has_sent) ImGui::EndDisabled();

    if (ImGui::Button("YouGlish (Áudio)", ImVec2(half_w, 30.0f))) {
        open_external_url("https://youglish.com/pronounce/" + enc_w + "/english");
    }
    ImGui::SameLine();
    if (ImGui::Button("Cambridge Dict", ImVec2(half_w, 30.0f))) {
        open_external_url("https://dictionary.cambridge.org/dictionary/english/" + enc_w + "");
    }
    ImGui::PopStyleColor(2);

    // Context occurrences in current text
    if (entry && !entry->sentence_indices.empty()) {
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextDisabled("Ocorrências no texto (clique para ir até a página)");
        ImGui::BeginChild("CardExamples", ImVec2(0, 0), ImGuiChildFlags_None);
        std::size_t shown = 0;
        for (std::size_t idx : entry->sentence_indices) {
            if (idx >= state.result.sentences.size() || shown >= 10) break;
            ++shown;
            ImGui::PushID(static_cast<int>(idx));
            const int pg = page_for_sentence(state, idx);
            ImGui::TextColored(ImVec4(0.45f, 0.72f, 0.98f, 0.85f), "Pág. %d", pg + 1);
            ImGui::SameLine();
            if (ImGui::SmallButton("Ir")) {
                state.active_tab = WorkspaceTab::Reader;
                go_to_page(state, pg);
            }
            ImGui::TextWrapped("%s", state.result.sentences[idx].c_str());
            ImGui::Spacing();
            ImGui::PopID();
        }
        ImGui::EndChild();
    } else if (!state.selected_sentence.empty()) {
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextDisabled("Frase atual");
        ImGui::TextWrapped("%s", state.selected_sentence.c_str());
    }

    ImGui::EndChild();
}

void render_home_tab(AppState& state) {
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float card_w = std::min(760.0f, std::max(460.0f, avail_w - 32.0f));
    const float left_pad = std::max(0.0f, (avail_w - card_w) * 0.5f);

    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + left_pad);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::BeginChild("HomeCenter", ImVec2(card_w, 0), ImGuiChildFlags_None);
    ImGui::PopStyleColor();

    ImGui::Spacing();
    if (state.fonts.title) ImGui::PushFont(state.fonts.title);
    ImGui::Text("O que você quer ler em inglês hoje?");
    if (state.fonts.title) ImGui::PopFont();
    ImGui::TextDisabled("Importe um livro (.epub, .pdf), artigo (.txt) ou cole qualquer texto para ler com apoio de vocabulário.");

    ImGui::Spacing();
    ImGui::Spacing();

    // Main Drop / Action Card
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.12f, 0.15f, 0.22f, 1.0f));
    ImGui::BeginChild("DropCard", ImVec2(card_w, 158.0f), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();

    ImGui::SetCursorPos(ImVec2(22.0f, 20.0f));
    if (state.fonts.heading) ImGui::PushFont(state.fonts.heading);
    ImGui::TextColored(ImVec4(0.45f, 0.78f, 1.0f, 1.0f), "Arraste e solte um arquivo aqui");
    if (state.fonts.heading) ImGui::PopFont();

    ImGui::SetCursorPosX(22.0f);
    ImGui::TextDisabled("Suporte a .epub, .pdf e .txt  •  Atalhos: Ctrl+O abrir arquivo, Ctrl+V colar texto");
    ImGui::Spacing();
    ImGui::Spacing();

    ImGui::SetCursorPosX(22.0f);
#ifdef _WIN32
    if (ImGui::Button("Escolher Arquivo...", ImVec2(190.0f, 40.0f))) {
        open_file_via_dialog(state);
    }
    ImGui::SameLine();
#endif
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.22f, 0.30f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.29f, 0.40f, 1.0f));
    if (ImGui::Button("Colar Texto", ImVec2(148.0f, 40.0f))) {
        state.show_paste_modal = true;
        state.focus_paste_next = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Abrir Exemplo", ImVec2(148.0f, 40.0f))) {
        fs::path sample = state.data_dir.parent_path() / "samples" / "sample.txt";
        std::error_code ec;
        if (!fs::exists(sample, ec)) sample = fs::path("samples/sample.txt");
        start_analysis_async(state, sample, "sample.txt", true);
    }
    ImGui::PopStyleColor(2);
    ImGui::EndChild();

    // Level Calibration Banner
    if (state.vocab.count_by_status(VocabStatus::Known) < 50 && !state.calibration_dismissed) {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.16f, 0.14f, 0.11f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.75f, 0.58f, 0.20f, 0.38f));
        ImGui::BeginChild("CalibBanner", ImVec2(card_w, 118.0f), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleColor(2);

        ImGui::SetCursorPos(ImVec2(20.0f, 16.0f));
        ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.32f, 1.0f), "Primeira vez aqui? Calibre seu nível aproximado de inglês:");
        ImGui::SameLine(card_w - 76.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.22f, 0.18f, 1.0f));
        if (ImGui::SmallButton("Pular")) {
            state.calibration_dismissed = true;
            save_settings(state);
        }
        ImGui::PopStyleColor();

        ImGui::SetCursorPosX(20.0f);
        ImGui::TextDisabled("Marca palavras básicas (time, good, work) como conhecidas para destacar só o que é novo.");
        ImGui::Spacing();
        ImGui::SetCursorPosX(20.0f);

        auto calib_btn = [&](const char* label, const char* level) {
            if (ImGui::Button(label, ImVec2(165.0f, 32.0f))) {
                UndoAction undo;
                undo.label = std::format("Calibração {}", level);
                for (const auto& [w, info] : state.resources.freq_map) {
                    undo.snapshots.push_back(capture_snapshot(state, w));
                }
                int added = state.vocab.calibrate_by_cefr(state.resources, level);
                if (added > 0) {
                    push_undo(state, std::move(undo));
                    save_vocab_with_toast(state);
                    if (state.has_result) reanalyze_cached(state);
                    show_toast(state, std::format("{} palavras até {} marcadas como conhecidas.", added, level), false, true, 5.0);
                } else {
                    show_toast(state, std::format("As palavras até {} já estavam marcadas.", level));
                }
            }
        };
        calib_btn("Iniciante (A1)", "A1");
        ImGui::SameLine();
        calib_btn("Básico (A2)", "A2");
        ImGui::SameLine();
        calib_btn("Intermediário (B1)", "B1");
        ImGui::EndChild();
    }

    // Recent readings
    if (!state.library.empty()) {
        ImGui::Spacing();
        ImGui::Spacing();
        ImGui::TextDisabled("Leituras recentes");
        ImGui::Spacing();

        int remove_idx = -1;
        for (std::size_t i = 0; i < state.library.size(); ++i) {
            const auto& item = state.library[i];
            const fs::path item_path = resolve_library_path(item.path, state.data_dir.parent_path());
            std::error_code ec;
            const bool exists = fs::exists(item_path, ec);

            ImGui::PushID(static_cast<int>(i));
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.11f, 0.14f, 0.19f, 1.0f));
            ImGui::BeginChild("RecItem", ImVec2(card_w, 64.0f), ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::PopStyleColor();

            ImGui::SetCursorPos(ImVec2(16.0f, 12.0f));
            if (exists) {
                ImGui::Text("%s", item.title.c_str());
            } else {
                ImGui::TextDisabled("%s", item.title.c_str());
            }

            ImGui::SetCursorPos(ImVec2(16.0f, 35.0f));
            if (!exists) {
                ImGui::TextColored(ImVec4(0.92f, 0.45f, 0.45f, 0.9f), "Arquivo não encontrado");
            } else if (item.last_sentence > 0) {
                ImGui::TextDisabled("%zu palavras • Leitura em andamento", item.total_tokens);
            } else {
                ImGui::TextDisabled("%zu palavras", item.total_tokens);
            }

            ImGui::SetCursorPos(ImVec2(card_w - 265.0f, 22.0f));
            ImGui::TextColored(coverage_color(item.last_coverage), "%.0f%% conhecido", item.last_coverage);

            ImGui::SetCursorPos(ImVec2(card_w - 142.0f, 17.0f));
            if (!exists) ImGui::BeginDisabled();
            if (ImGui::Button(item.last_sentence > 0 ? "Retomar" : "Abrir", ImVec2(88.0f, 30.0f))) {
                start_analysis_async(state, item_path, item.title, true);
            }
            if (!exists) ImGui::EndDisabled();

            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.21f, 0.28f, 1.0f));
            if (ImGui::Button("×", ImVec2(32.0f, 30.0f))) {
                remove_idx = static_cast<int>(i);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remover dos recentes");
            ImGui::PopStyleColor();

            ImGui::EndChild();
            ImGui::PopID();
        }
        if (remove_idx >= 0) {
            state.library.erase(state.library.begin() + remove_idx);
            save_library(state.library_path, state.library);
        }
    }

    ImGui::EndChild();
}

void render_reader_tab(AppState& state) {
    if (!state.has_result || state.result.sentences.empty() || state.pages.empty()) {
        render_home_tab(state);
        return;
    }

    const int total_pages = static_cast<int>(state.pages.size());
    state.reader_page = std::clamp(state.reader_page, 0, total_pages - 1);
    const PageRange& range = state.pages[static_cast<std::size_t>(state.reader_page)];
    const auto page_new_words = collect_new_words_on_page(state, state.reader_page);

    // Reader Keyboard Shortcuts (only when not typing in an input and no popup is open)
    const bool shortcuts_ok = !ImGui::GetIO().WantTextInput &&
                              !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    if (shortcuts_ok) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false) || ImGui::IsKeyPressed(ImGuiKey_PageUp, false)) {
            go_to_page(state, state.reader_page - 1);
        } else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false) || ImGui::IsKeyPressed(ImGuiKey_PageDown, false)) {
            go_to_page(state, state.reader_page + 1);
        } else if (ImGui::IsKeyPressed(ImGuiKey_Tab, false)) {
            jump_to_adjacent_new_word(state, ImGui::GetIO().KeyShift);
        } else if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
            finish_current_page_and_advance(state);
        } else if (!state.selected_word.empty()) {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                commit_note(state, false);
                state.selected_word.clear();
                state.selected_sentence.clear();
            } else if (ImGui::IsKeyPressed(ImGuiKey_1, false) || ImGui::IsKeyPressed(ImGuiKey_S, false)) {
                set_word_status_with_undo(state, state.selected_word, VocabStatus::Learning, state.selected_sentence, true);
            } else if (ImGui::IsKeyPressed(ImGuiKey_2, false) || ImGui::IsKeyPressed(ImGuiKey_K, false)) {
                set_word_status_with_undo(state, state.selected_word, VocabStatus::Known, state.selected_sentence, true);
            } else if (ImGui::IsKeyPressed(ImGuiKey_3, false) || ImGui::IsKeyPressed(ImGuiKey_X, false)) {
                set_word_status_with_undo(state, state.selected_word, VocabStatus::Ignored, state.selected_sentence, true);
            }
        }
    }

    // Top Reader Bar
    const float bar_w = ImGui::GetContentRegionAvail().x;
    render_badge("Nova", ImVec4(0.22f, 0.50f, 0.94f, 0.28f), ImVec4(0.55f, 0.83f, 1.0f, 1.0f));
    ImGui::SameLine();
    render_badge("Estudando", ImVec4(0.92f, 0.68f, 0.14f, 0.28f), ImVec4(0.99f, 0.80f, 0.30f, 1.0f));
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    if (page_new_words.empty()) {
        ImGui::TextColored(ImVec4(0.24f, 0.82f, 0.55f, 1.0f), "  Página 100%% dominada");
    } else {
        ImGui::TextDisabled("  %zu nova%s nesta página",
                            page_new_words.size(),
                            page_new_words.size() == 1 ? "" : "s");
    }

    // Right side controls: A- / A+, page nav, shortcuts help
    const float right_group_w = 340.0f;
    if (bar_w > 640.0f) {
        ImGui::SameLine(bar_w - right_group_w);
    }
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.17f, 0.20f, 0.27f, 1.0f));
    if (ImGui::SmallButton(" A− ") && state.reader_font_idx > 0) {
        --state.reader_font_idx;
        save_settings(state);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Diminuir fonte");
    ImGui::SameLine(0.0f, 4.0f);
    if (ImGui::SmallButton(" A+ ") && state.reader_font_idx < 3) {
        ++state.reader_font_idx;
        save_settings(state);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Aumentar fonte");

    ImGui::SameLine(0.0f, 14.0f);
    if (ImGui::SmallButton(" ← ")) go_to_page(state, state.reader_page - 1);
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::Text("Pág. %d / %d", state.reader_page + 1, total_pages);
    ImGui::SameLine(0.0f, 8.0f);
    if (ImGui::SmallButton(" → ")) go_to_page(state, state.reader_page + 1);

    ImGui::SameLine(0.0f, 14.0f);
    ImGui::SmallButton(" ? ");
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::TextColored(ImVec4(0.45f, 0.80f, 1.0f, 1.0f), "Atalhos do Leitor");
        ImGui::Separator();
        ImGui::Text("Tab / Shift+Tab   Próxima / anterior palavra azul");
        ImGui::Text("1 (ou S)          Marcar selecionada como Estudar");
        ImGui::Text("2 (ou K)          Marcar selecionada como Já conheço");
        ImGui::Text("3 (ou X)          Ignorar palavra");
        ImGui::Text("Espaço            Concluir página (azuis → conhecidas)");
        ImGui::Text("← / →             Voltar / avançar página sem marcar");
        ImGui::Text("Ctrl+Z            Desfazer última ação");
        ImGui::Text("Esc               Fechar painel lateral");
        ImGui::EndTooltip();
    }
    ImGui::PopStyleColor();

    ImGui::Spacing();

    // Main split: Reading area + optional Word Card on right
    const bool has_selection = !state.selected_word.empty();
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float avail_h = ImGui::GetContentRegionAvail().y;
    const float card_w = std::min(385.0f, avail_w * 0.36f);
    const float reader_w = has_selection ? (avail_w - card_w - ImGui::GetStyle().ItemSpacing.x) : avail_w;
    const float footer_h = 54.0f;

    ImGui::BeginGroup();

    // Scrollable reading canvas
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.10f, 0.12f, 0.16f, 1.0f));
    ImGui::BeginChild("ReaderColumn", ImVec2(reader_w, std::max(120.0f, avail_h - footer_h)), ImGuiChildFlags_Borders);
    ImGui::PopStyleColor();

    if (state.scroll_reader_top) {
        ImGui::SetScrollY(0.0f);
        state.scroll_reader_top = false;
    }

    const float text_area_w = std::min(740.0f, std::max(260.0f, reader_w - 56.0f));
    const float left_margin = std::max(24.0f, (reader_w - text_area_w) * 0.5f);

    ImFont* reader_font = state.fonts.reader_sizes[static_cast<std::size_t>(std::clamp(state.reader_font_idx, 0, 3))];
    if (reader_font) ImGui::PushFont(reader_font);

    ImGui::Dummy(ImVec2(0.0f, 10.0f));
    ImGui::SetCursorPosX(left_margin);
    const float max_x = ImGui::GetWindowPos().x + left_margin + text_area_w;
    const float line_step_y = ImGui::GetTextLineHeight() * 1.55f;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    bool line_has_content = false;

    for (int s_idx = range.start_sentence; s_idx < range.end_sentence; ++s_idx) {
        const bool is_new_para = (s_idx > range.start_sentence) &&
                                 (static_cast<std::size_t>(s_idx) < state.result.sentence_starts_paragraph.size()) &&
                                 (state.result.sentence_starts_paragraph[static_cast<std::size_t>(s_idx)] != 0);
        if (is_new_para) {
            ImGui::Dummy(ImVec2(0.0f, ImGui::GetTextLineHeight() * 0.65f));
            ImGui::SetCursorPosX(left_margin);
            line_has_content = false;
        } else if (s_idx > range.start_sentence && line_has_content) {
            // Space between sentences within the same paragraph
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::TextUnformatted(" ");
        }

        const std::string& sentence = state.result.sentences[static_cast<std::size_t>(s_idx)];
        const auto spans = tokenize_for_reader(state, sentence);

        ImGui::PushID(s_idx);
        for (std::size_t k = 0; k < spans.size(); ++k) {
            const auto& sp = spans[k];

            // Trim leading whitespace if we're at the beginning of a line
            std::string_view display_text = sp.text;
            if (!line_has_content && !sp.is_word) {
                while (!display_text.empty() && display_text.front() == ' ') {
                    display_text.remove_prefix(1);
                }
                if (display_text.empty()) continue;
            }

            // Compute width (for words, include immediately following non-space punctuation so commas/periods never wrap orphaned)
            ImVec2 text_sz = ImGui::CalcTextSize(display_text.data(), display_text.data() + display_text.size());
            float check_w = text_sz.x;
            if (sp.is_word && k + 1 < spans.size() && !spans[k + 1].is_word) {
                const auto& next_txt = spans[k + 1].text;
                std::size_t punct_len = 0;
                while (punct_len < next_txt.size() && next_txt[punct_len] != ' ') ++punct_len;
                if (punct_len > 0) {
                    check_w += ImGui::CalcTextSize(next_txt.data(), next_txt.data() + punct_len).x;
                }
            }

            if (line_has_content) {
                float cur_right = ImGui::GetItemRectMax().x;
                if (cur_right + check_w <= max_x) {
                    ImGui::SameLine(0.0f, 0.0f);
                } else {
                    // Wrap cleanly to next line with generous reading line-height
                    float extra = std::max(0.0f, line_step_y - ImGui::GetTextLineHeightWithSpacing());
                    if (extra > 0.5f) ImGui::Dummy(ImVec2(0.0f, extra));
                    ImGui::SetCursorPosX(left_margin);
                    line_has_content = false;
                    if (!sp.is_word) {
                        while (!display_text.empty() && display_text.front() == ' ') {
                            display_text.remove_prefix(1);
                        }
                        if (display_text.empty()) continue;
                        text_sz = ImGui::CalcTextSize(display_text.data(), display_text.data() + display_text.size());
                    }
                }
            }

            if (!sp.is_word) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.82f, 0.85f, 0.90f, 1.0f));
                ImGui::TextUnformatted(display_text.data(), display_text.data() + display_text.size());
                ImGui::PopStyleColor();
                line_has_content = true;
            } else {
                const bool is_sel = (state.selected_word == sp.lemma);
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const ImVec2 p0(pos.x - 2.0f, pos.y - 1.0f);
                const ImVec2 p1(pos.x + text_sz.x + 2.0f, pos.y + text_sz.y + 1.0f);

                ImVec4 fg(0.90f, 0.92f, 0.96f, 1.0f);
                ImU32 bg_col = 0;
                if (sp.status == VocabStatus::New) {
                    fg = ImVec4(0.58f, 0.85f, 1.0f, 1.0f);
                    bg_col = IM_COL32(48, 122, 232, 54);
                } else if (sp.status == VocabStatus::Learning) {
                    fg = ImVec4(1.00f, 0.82f, 0.34f, 1.0f);
                    bg_col = IM_COL32(232, 166, 28, 56);
                } else if (sp.status == VocabStatus::Ignored) {
                    fg = ImVec4(0.55f, 0.58f, 0.65f, 1.0f);
                }

                if (bg_col != 0) {
                    dl->AddRectFilled(p0, p1, bg_col, 5.0f);
                }
                if (is_sel) {
                    dl->AddRectFilled(p0, p1, IM_COL32(59, 130, 246, 95), 5.0f);
                    dl->AddRect(p0, p1, IM_COL32(125, 190, 255, 220), 5.0f, 0, 1.5f);
                }

                ImGui::PushID(static_cast<int>(k));
                ImGui::InvisibleButton("##w", text_sz);
                const bool hovered = ImGui::IsItemHovered();
                if (hovered) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    if (!is_sel) {
                        dl->AddRectFilled(p0, p1, IM_COL32(255, 255, 255, 26), 5.0f);
                    }
                    // Hover quick preview tooltip
                    if (state.fonts.ui) ImGui::PushFont(state.fonts.ui);
                    ImGui::BeginTooltip();
                    auto fit = state.resources.freq_map.find(sp.lemma);
                    const VocabRecord* rec = state.vocab.get_record(sp.lemma);
                    ImGui::TextColored(ImVec4(0.52f, 0.82f, 1.0f, 1.0f), "%s", sp.lemma.c_str());
                    if (fit != state.resources.freq_map.end()) {
                        ImGui::SameLine();
                        ImGui::TextDisabled("(%s)", fit->second.cefr.c_str());
                    }
                    if (rec && !rec->note.empty()) {
                        ImGui::Text("%s", rec->note.c_str());
                    } else if (fit != state.resources.freq_map.end() && !fit->second.gloss_pt.empty()) {
                        ImGui::Text("%s", fit->second.gloss_pt.c_str());
                    } else {
                        ImGui::TextDisabled("Clique para traduzir ou estudar");
                    }
                    ImGui::EndTooltip();
                    if (state.fonts.ui) ImGui::PopFont();
                }
                if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                    select_word(state, sp.lemma, sentence);
                }
                dl->AddText(pos, ImGui::ColorConvertFloat4ToU32(fg), display_text.data(), display_text.data() + display_text.size());
                ImGui::PopID();
                line_has_content = true;
            }
        }
        ImGui::PopID();
    }

    ImGui::Dummy(ImVec2(0.0f, 24.0f));
    if (reader_font) ImGui::PopFont();
    ImGui::EndChild();

    // Bottom Page Action Bar (LingQ / Lute style)
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.17f, 0.20f, 0.27f, 1.0f));
    if (state.reader_page == 0) ImGui::BeginDisabled();
    if (ImGui::Button("← Anterior", ImVec2(110.0f, 38.0f))) {
        go_to_page(state, state.reader_page - 1);
    }
    if (state.reader_page == 0) ImGui::EndDisabled();
    ImGui::PopStyleColor();

    ImGui::SameLine();

    const float center_btn_w = std::max(200.0f, reader_w - 240.0f);
    std::string main_cta;
    ImVec4 cta_col;
    if (!page_new_words.empty()) {
        main_cta = page_new_words.size() == 1
                       ? "Concluir página (1 azul → conhecida)  [Espaço]"
                       : std::format("Concluir página ({} azuis → conhecidas)  [Espaço]", page_new_words.size());
        cta_col = ImVec4(0.13f, 0.64f, 0.44f, 1.0f);
    } else if (state.reader_page + 1 < total_pages) {
        main_cta = "Próxima página →  [Espaço]";
        cta_col = ImVec4(0.23f, 0.51f, 0.96f, 1.0f);
    } else {
        main_cta = "Leitura concluída ✓";
        cta_col = ImVec4(0.16f, 0.54f, 0.38f, 1.0f);
    }
    ImGui::PushStyleColor(ImGuiCol_Button, cta_col);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(cta_col.x * 1.12f, cta_col.y * 1.12f, cta_col.z * 1.12f, 1.0f));
    if (ImGui::Button(main_cta.c_str(), ImVec2(center_btn_w, 38.0f))) {
        finish_current_page_and_advance(state);
    }
    if (ImGui::IsItemHovered() && !page_new_words.empty()) {
        ImGui::SetTooltip("Marca todas as palavras azuis restantes nesta página como conhecidas e avança (você pode desfazer com Ctrl+Z).");
    }
    ImGui::PopStyleColor(2);

    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.17f, 0.20f, 0.27f, 1.0f));
    if (state.reader_page + 1 >= total_pages) ImGui::BeginDisabled();
    if (ImGui::Button("Pular →", ImVec2(110.0f, 38.0f))) {
        go_to_page(state, state.reader_page + 1);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Avança sem marcar as palavras azuis");
    if (state.reader_page + 1 >= total_pages) ImGui::EndDisabled();
    ImGui::PopStyleColor();

    ImGui::EndGroup();

    if (has_selection) {
        ImGui::SameLine();
        render_word_card_panel(state);
    }
}

void render_vocabulary_tab(AppState& state) {
    if (!state.has_result) {
        render_home_tab(state);
        return;
    }

    // Top Summary + direct Export buttons
    ImGui::TextColored(coverage_color(state.result.coverage_percent),
                       "Você já domina %.1f%% deste texto.",
                       state.result.coverage_percent);
    ImGui::SameLine();
    ImGui::TextDisabled("Aprendendo as 50 mais frequentes, sobe para %.1f%%.",
                        state.result.roi_top50_coverage);

#ifdef _WIN32
    const float avail_w_top = ImGui::GetContentRegionAvail().x;
    if (avail_w_top > 760.0f) {
        ImGui::SameLine(avail_w_top - 280.0f);
    }
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.17f, 0.21f, 0.29f, 1.0f));
    if (ImGui::SmallButton("Exportar Anki CSV")) {
        export_anki_csv_dialog(state);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Relatório .md")) {
        export_markdown_dialog(state);
    }
    ImGui::PopStyleColor();
#endif

    ImGui::Spacing();

    // Filters bar
    ImGui::SetNextItemWidth(230.0f);
    ImGui::InputTextWithHint("##FilterWords", "Buscar palavra ou tradução...", state.filter_text, sizeof(state.filter_text));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(175.0f);
    const char* cefr_items[] = {"Nível: Todos", "Essenciais (A1–B1)", "Intermediário (B2)", "Avançado (C1+)"};
    ImGui::Combo("##CefrFilter", &state.cefr_filter, cefr_items, 4);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(205.0f);
    const char* mode_items[] = {"Palavras para Estudar", "Em Estudo (Amarelas)", "Expressões (Phrasal)", "Nomes Próprios"};
    ImGui::Combo("##VocabMode", &state.vocab_mode, mode_items, 4);

    ImGui::Spacing();

    const bool has_selection = !state.selected_word.empty();
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float card_w = std::min(385.0f, avail_w * 0.36f);
    const float table_w = has_selection ? (avail_w - card_w - ImGui::GetStyle().ItemSpacing.x) : avail_w;

    ImGui::BeginChild("VocabTablePane", ImVec2(table_w, 0), ImGuiChildFlags_Borders);

    if (state.vocab_mode == 0 || state.vocab_mode == 1 || state.vocab_mode == 3) {
        const auto& source_vec = (state.vocab_mode == 3) ? state.result.proper_nouns : state.result.ranked_words;

        if (state.filter_dirty ||
            state.last_filter_text != state.filter_text ||
            state.last_cefr_filter != state.cefr_filter ||
            state.last_vocab_mode != state.vocab_mode) {
            state.filtered_indices.clear();
            const std::string q = to_lower_ascii(state.filter_text);
            for (std::size_t i = 0; i < source_vec.size(); ++i) {
                const auto& e = source_vec[i];
                if (state.vocab_mode == 1 && !e.is_learning) continue;
                if (state.cefr_filter == 1 && e.cefr != "A1" && e.cefr != "A2" && e.cefr != "B1") continue;
                if (state.cefr_filter == 2 && e.cefr != "B2") continue;
                if (state.cefr_filter == 3 && e.cefr != "C1" && e.cefr != "C2" && e.cefr != "--") continue;
                if (!q.empty()) {
                    const VocabRecord* rec = state.vocab.get_record(e.word);
                    bool hit = (e.word.find(q) != std::string::npos) ||
                               (to_lower_ascii(e.gloss_pt).find(q) != std::string::npos) ||
                               (rec && to_lower_ascii(rec->note).find(q) != std::string::npos);
                    if (!hit) continue;
                }
                state.filtered_indices.push_back(i);
            }
            state.filter_dirty = false;
            state.last_filter_text = state.filter_text;
            state.last_cefr_filter = state.cefr_filter;
            state.last_vocab_mode = state.vocab_mode;
        }

        if (state.filtered_indices.empty()) {
            ImGui::SetCursorPos(ImVec2(20.0f, 20.0f));
            ImGui::TextDisabled("Nenhuma palavra encontrada com esses filtros.");
        } else {
            ImGuiTableFlags tflags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_PadOuterX;
            if (ImGui::BeginTable("CleanVocabTable", 6, tflags, ImVec2(0, 0))) {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Palavra", ImGuiTableColumnFlags_WidthFixed, 140.0f);
                ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 76.0f);
                ImGui::TableSetupColumn("Nível", ImGuiTableColumnFlags_WidthFixed, 46.0f);
                ImGui::TableSetupColumn("Vezes", ImGuiTableColumnFlags_WidthFixed, 48.0f);
                ImGui::TableSetupColumn("Significado", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Ações", ImGuiTableColumnFlags_WidthFixed, 172.0f);
                ImGui::TableHeadersRow();

                std::string pending_word;
                std::string pending_ctx;
                std::optional<VocabStatus> pending_status;

                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(state.filtered_indices.size()));
                while (clipper.Step()) {
                    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                        const std::size_t orig_idx = state.filtered_indices[static_cast<std::size_t>(row)];
                        const auto& e = source_vec[orig_idx];
                        const VocabRecord* rec = state.vocab.get_record(e.word);

                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        bool selected = (state.selected_word == e.word);
                        ImVec4 wcol = e.is_learning ? ImVec4(0.99f, 0.78f, 0.28f, 1.0f)
                                                    : ImVec4(0.52f, 0.82f, 1.0f, 1.0f);
                        ImGui::PushStyleColor(ImGuiCol_Text, wcol);
                        if (ImGui::Selectable(e.word.c_str(), selected, ImGuiSelectableFlags_None)) {
                            select_word(state, e.word, e.example_sentence);
                        }
                        ImGui::PopStyleColor();

                        ImGui::TableSetColumnIndex(1);
                        if (e.is_learning) {
                            ImGui::TextColored(ImVec4(0.98f, 0.76f, 0.26f, 1.0f), "Estudando");
                        } else {
                            ImGui::TextDisabled("Nova");
                        }

                        ImGui::TableSetColumnIndex(2);
                        ImGui::TextDisabled("%s", e.cefr.c_str());

                        ImGui::TableSetColumnIndex(3);
                        ImGui::Text("%zu", e.count);

                        ImGui::TableSetColumnIndex(4);
                        if (rec && !rec->note.empty()) {
                            ImGui::TextUnformatted(rec->note.c_str());
                        } else if (!e.gloss_pt.empty()) {
                            ImGui::TextUnformatted(e.gloss_pt.c_str());
                        } else {
                            ImGui::TextDisabled("— (clique para traduzir)");
                        }

                        ImGui::TableSetColumnIndex(5);
                        ImGui::PushID(row);
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.22f, 0.30f, 1.0f));
                        if (ImGui::SmallButton("Estudar")) {
                            pending_word = e.word;
                            pending_ctx = e.example_sentence;
                            pending_status = VocabStatus::Learning;
                        }
                        ImGui::SameLine(0.0f, 4.0f);
                        if (ImGui::SmallButton("Sei")) {
                            pending_word = e.word;
                            pending_ctx = e.example_sentence;
                            pending_status = VocabStatus::Known;
                        }
                        ImGui::SameLine(0.0f, 4.0f);
                        if (ImGui::SmallButton("Ignorar")) {
                            pending_word = e.word;
                            pending_ctx = e.example_sentence;
                            pending_status = VocabStatus::Ignored;
                        }
                        ImGui::PopStyleColor();
                        ImGui::PopID();
                    }
                }
                ImGui::EndTable();

                if (pending_status) {
                    set_word_status_with_undo(state, pending_word, *pending_status, pending_ctx, false);
                }
            }
        }
    } else {
        if (state.result.ranked_phrases.empty()) {
            ImGui::SetCursorPos(ImVec2(20.0f, 20.0f));
            ImGui::TextDisabled("Nenhuma expressão (phrasal verb) detectada neste texto.");
        } else if (ImGui::BeginTable("PhraseCleanTable", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_PadOuterX)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Expressão", ImGuiTableColumnFlags_WidthFixed, 175.0f);
            ImGui::TableSetupColumn("Vezes", ImGuiTableColumnFlags_WidthFixed, 60.0f);
            ImGui::TableSetupColumn("Exemplo no texto", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (const auto& p : state.result.ranked_phrases) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextColored(ImVec4(0.75f, 0.64f, 1.0f, 1.0f), "%s", p.phrase.c_str());
                ImGui::TableSetColumnIndex(1);
                ImGui::Text("%zu", p.count);
                ImGui::TableSetColumnIndex(2);
                ImGui::TextWrapped("%s", p.example_sentence.c_str());
            }
            ImGui::EndTable();
        }
    }

    ImGui::EndChild();

    if (has_selection) {
        ImGui::SameLine();
        render_word_card_panel(state);
    }
}

void render_flashcards_tab(AppState& state) {
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float card_w = std::min(660.0f, std::max(440.0f, avail_w - 40.0f));
    const float left_pad = std::max(0.0f, (avail_w - card_w) * 0.5f);

    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + left_pad);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::BeginChild("SrsCenter", ImVec2(card_w, 0), ImGuiChildFlags_None);
    ImGui::PopStyleColor();

    const std::size_t total_learning = state.vocab.count_by_status(VocabStatus::Learning);

    // Empty / Session Finished states
    if (state.srs_queue.empty() || state.srs_session_finished || state.srs_index >= state.srs_queue.size()) {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.12f, 0.15f, 0.22f, 1.0f));
        ImGui::BeginChild("SrsEmpty", ImVec2(card_w, 225.0f), ImGuiChildFlags_Borders);
        ImGui::PopStyleColor();

        ImGui::SetCursorPos(ImVec2(26.0f, 26.0f));
        if (total_learning == 0) {
            if (state.fonts.heading) ImGui::PushFont(state.fonts.heading);
            ImGui::Text("Você ainda não tem cards de revisão");
            if (state.fonts.heading) ImGui::PopFont();
            ImGui::Spacing();
            ImGui::SetCursorPosX(26.0f);
            ImGui::TextWrapped("Abra um texto no Leitor, clique em uma palavra desconhecida e pressione 1 (Estudar). A frase do livro é salva automaticamente no flashcard.");
            if (state.has_result) {
                ImGui::Spacing();
                ImGui::SetCursorPosX(26.0f);
                if (ImGui::Button("Voltar ao Leitor", ImVec2(170.0f, 36.0f))) {
                    state.active_tab = WorkspaceTab::Reader;
                }
            }
        } else {
            if (state.fonts.heading) ImGui::PushFont(state.fonts.heading);
            ImGui::TextColored(ImVec4(0.24f, 0.84f, 0.55f, 1.0f),
                               state.srs_reviewed_count > 0 ? "Sessão de revisão concluída!" : "Tudo em dia por enquanto!");
            if (state.fonts.heading) ImGui::PopFont();
            ImGui::Spacing();

            ImGui::SetCursorPosX(26.0f);
            if (state.srs_reviewed_count > 0) {
                ImGui::Text("Você revisou %zu card%s nesta sessão.",
                            state.srs_reviewed_count,
                            state.srs_reviewed_count == 1 ? "" : "s");
                ImGui::SetCursorPosX(26.0f);
            }

            const std::int64_t next_due = state.vocab.next_due_epoch();
            if (next_due > 0) {
                ImGui::TextDisabled("Você tem %zu palavra%s em estudo • Próxima revisão %s.",
                                    total_learning,
                                    total_learning == 1 ? "" : "s",
                                    format_time_until_pt(next_due, now_epoch()).c_str());
            }

            ImGui::Spacing();
            ImGui::Spacing();
            ImGui::SetCursorPosX(26.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.23f, 0.32f, 1.0f));
            if (ImGui::Button(std::format("Praticar antecipadamente ({} cards)", total_learning).c_str(), ImVec2(270.0f, 38.0f))) {
                refresh_srs_queue(state, true);
            }
            ImGui::PopStyleColor();
        }
        ImGui::EndChild();
        ImGui::EndChild();
        return;
    }

    const VocabRecord card = state.srs_queue[state.srs_index];
    const WordEntry* entry = state.has_result ? find_word_entry(state.result, card.word) : nullptr;
    auto freq_it = state.resources.freq_map.find(card.word);

    // Pick context sentence: saved record context first, then active book entry
    std::string ctx_sentence = card.context;
    if (ctx_sentence.empty() && entry && !entry->example_sentence.empty()) {
        ctx_sentence = entry->example_sentence;
    }

    auto submit_review = [&](int quality) {
        UndoAction undo;
        undo.label = "Revisão: " + card.word;
        undo.snapshots.push_back(capture_snapshot(state, card.word));
        push_undo(state, std::move(undo));

        state.vocab.record_srs_review(card.word, quality, now_epoch());
        apply_fast_status_update(state, card.word, state.vocab.get_status(card.word));
        ++state.srs_reviewed_count;

        if (quality == 0) {
            // Re-queue failed card later in this same session (like Anki!)
            if (const VocabRecord* updated = state.vocab.get_record(card.word)) {
                state.srs_queue.push_back(*updated);
            }
        }
        ++state.srs_index;
        state.srs_show_answer = false;
        if (state.srs_index >= state.srs_queue.size()) {
            state.srs_session_finished = true;
        }
    };

    // Anki-style keyboard shortcuts
    const bool shortcuts_ok = !ImGui::GetIO().WantTextInput &&
                              !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    if (shortcuts_ok) {
        if (!state.srs_show_answer) {
            if (ImGui::IsKeyPressed(ImGuiKey_Space, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false)) {
                state.srs_show_answer = true;
            }
        } else {
            if (ImGui::IsKeyPressed(ImGuiKey_1, false)) { submit_review(0); ImGui::EndChild(); return; }
            if (ImGui::IsKeyPressed(ImGuiKey_2, false)) { submit_review(1); ImGui::EndChild(); return; }
            if (ImGui::IsKeyPressed(ImGuiKey_3, false)) { submit_review(2); ImGui::EndChild(); return; }
            if (ImGui::IsKeyPressed(ImGuiKey_4, false)) { submit_review(3); ImGui::EndChild(); return; }
        }
    }

    // Session header + progress bar
    const std::size_t remaining = state.srs_queue.size() - state.srs_index;
    ImGui::TextDisabled("%sCard %zu de %zu  •  %zu restante%s",
                        state.srs_cram_mode ? "[Prática antecipada]  " : "",
                        state.srs_index + 1,
                        state.srs_queue.size(),
                        remaining,
                        remaining == 1 ? "" : "s");
    float prog = static_cast<float>(state.srs_index) / static_cast<float>(std::max<std::size_t>(1, state.srs_queue.size()));
    ImGui::ProgressBar(prog, ImVec2(card_w, 6.0f), "");
    ImGui::Spacing();

    // Flashcard surface
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.12f, 0.15f, 0.22f, 1.0f));
    ImGui::BeginChild("FlashCard", ImVec2(card_w, 400.0f), ImGuiChildFlags_Borders);
    ImGui::PopStyleColor();

    ImGui::SetCursorPos(ImVec2(28.0f, 26.0f));
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(card_w - 28.0f);

    ImFont* card_font = state.fonts.reader_sizes[1] ? state.fonts.reader_sizes[1] : state.fonts.heading;
    if (card_font) ImGui::PushFont(card_font);
    if (!ctx_sentence.empty()) {
        std::vector<std::string> forms = entry ? entry->surface_forms : std::vector<std::string>{};
        std::string masked = make_cloze_mask(ctx_sentence, card.word, forms);
        ImGui::TextWrapped("%s", state.srs_show_answer ? ctx_sentence.c_str() : masked.c_str());
    } else {
        ImGui::TextWrapped("Qual o significado de: %s", card.word.c_str());
    }
    if (card_font) ImGui::PopFont();

    ImGui::Spacing();
    ImGui::Spacing();

    if (state.srs_show_answer) {
        ImGui::Separator();
        ImGui::Spacing();
        if (state.fonts.title) ImGui::PushFont(state.fonts.title);
        ImGui::TextColored(ImVec4(0.32f, 0.86f, 0.56f, 1.0f), "%s", card.word.c_str());
        if (state.fonts.title) ImGui::PopFont();

        if (freq_it != state.resources.freq_map.end() && !freq_it->second.gloss_pt.empty()) {
            ImGui::TextWrapped("%s  (%s)", freq_it->second.gloss_pt.c_str(), freq_it->second.cefr.c_str());
        }
        if (!card.note.empty()) {
            ImGui::TextColored(ImVec4(0.75f, 0.85f, 1.0f, 1.0f), "Sua nota: %s", card.note.c_str());
        }

        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.22f, 0.30f, 1.0f));
        if (ImGui::SmallButton("Ouvir no YouGlish")) {
            open_external_url("https://youglish.com/pronounce/" + url_encode(card.word) + "/english");
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Google Tradutor")) {
            open_external_url("https://translate.google.com/?sl=en&tl=pt&text=" + url_encode(card.word) + "&op=translate");
        }
        ImGui::PopStyleColor();
    }

    ImGui::PopTextWrapPos();
    ImGui::EndGroup();

    // Bottom buttons docked cleanly inside the card
    if (!state.srs_show_answer) {
        ImGui::SetCursorPos(ImVec2(28.0f, 326.0f));
        if (ImGui::Button("Mostrar Resposta  [Espaço]", ImVec2(card_w - 56.0f, 46.0f))) {
            state.srs_show_answer = true;
        }
    } else {
        ImGui::SetCursorPos(ImVec2(28.0f, 318.0f));
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const float bw = (card_w - 56.0f - gap * 3.0f) / 4.0f;

        auto rev = [&](const char* key_lbl, const std::string& sub, int q, ImVec4 col) {
            ImGui::PushStyleColor(ImGuiCol_Button, col);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(col.x * 1.12f, col.y * 1.12f, col.z * 1.12f, 1.0f));
            std::string full = std::format("{}\n{}", key_lbl, sub);
            if (ImGui::Button(full.c_str(), ImVec2(bw, 54.0f))) {
                submit_review(q);
            }
            ImGui::PopStyleColor(2);
        };

        rev("1 Errei", "Nesta sessão", 0, ImVec4(0.76f, 0.24f, 0.26f, 1.0f));
        ImGui::SameLine();
        rev("2 Difícil", format_interval_pt(VocabStore::preview_interval_days(card, 1)), 1, ImVec4(0.80f, 0.50f, 0.14f, 1.0f));
        ImGui::SameLine();
        rev("3 Bom", format_interval_pt(VocabStore::preview_interval_days(card, 2)), 2, ImVec4(0.15f, 0.60f, 0.40f, 1.0f));
        ImGui::SameLine();
        rev("4 Fácil", format_interval_pt(VocabStore::preview_interval_days(card, 3)), 3, ImVec4(0.20f, 0.49f, 0.88f, 1.0f));
    }

    ImGui::EndChild();
    ImGui::EndChild();
}

void render_modals(AppState& state) {
    if (state.show_paste_modal) {
        ImGui::OpenPopup("Colar Texto em Inglês");
        state.show_paste_modal = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Colar Texto em Inglês", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextDisabled("Cole qualquer artigo, capítulo ou letra de música em inglês (sem limite de tamanho):");
        if (state.focus_paste_next) {
            ImGui::SetKeyboardFocusHere();
            state.focus_paste_next = false;
        }
        ImGui::InputTextMultiline("##PasteModalArea", &state.paste_buffer, ImVec2(580.0f, 260.0f));
        ImGui::TextDisabled("%zu caracteres", state.paste_buffer.size());

        ImGui::Spacing();
        if (state.paste_buffer.empty()) ImGui::BeginDisabled();
        if (ImGui::Button("Analisar Texto", ImVec2(160.0f, 36.0f))) {
            start_analysis_async(state, {}, "Texto Colado", false, state.paste_buffer);
            ImGui::CloseCurrentPopup();
        }
        if (state.paste_buffer.empty()) ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.19f, 0.22f, 0.30f, 1.0f));
        if (ImGui::Button("Limpar", ImVec2(95.0f, 36.0f))) {
            state.paste_buffer.clear();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar", ImVec2(110.0f, 36.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor();
        ImGui::EndPopup();
    }

    if (state.show_settings_modal) {
        ImGui::OpenPopup("Opções e Exportação");
        state.show_settings_modal = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Opções e Exportação", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextColored(ImVec4(0.45f, 0.80f, 1.0f, 1.0f), "Análise e Leitura");
        if (ImGui::Checkbox("Agrupar conjugações e plurais (Lematizar)", &state.lemmatize)) {
            save_settings(state);
            reanalyze_cached(state);
        }
        if (ImGui::Checkbox("Ignorar palavras funcionais (the, and, of)", &state.use_stopwords)) {
            save_settings(state);
            reanalyze_cached(state);
        }
        if (ImGui::Checkbox("Separar nomes próprios da lista de estudo", &state.separate_proper_nouns)) {
            save_settings(state);
            reanalyze_cached(state);
        }
        if (ImGui::Checkbox("Avançar automaticamente para a próxima palavra azul", &state.auto_advance_word)) {
            save_settings(state);
        }

        ImGui::Spacing();
        ImGui::SetNextItemWidth(140.0f);
        if (ImGui::InputInt("Limite ao exportar (Top N)", &state.top_n, 10, 50)) {
            state.top_n = std::clamp(state.top_n, 10, 1000);
            save_settings(state);
        }

#ifdef _WIN32
        if (state.has_result) {
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextColored(ImVec4(0.45f, 0.80f, 1.0f, 1.0f), "Exportar Resultados");
            if (ImGui::Button("Exportar Anki CSV (Cloze)", ImVec2(225.0f, 36.0f))) {
                export_anki_csv_dialog(state);
            }
            ImGui::SameLine();
            if (ImGui::Button("Exportar Relatório .md", ImVec2(205.0f, 36.0f))) {
                export_markdown_dialog(state);
            }
        }
#endif

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextDisabled("Pasta de dados: %s", path_to_utf8(state.data_dir).c_str());

        ImGui::Spacing();
        if (ImGui::Button("Fechar", ImVec2(120.0f, 34.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void render_toast_overlay(AppState& state) {
    if (state.toast.message.empty() || ImGui::GetTime() >= state.toast.expires_at) return;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float margin = 20.0f;
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - margin,
                                   vp->WorkPos.y + vp->WorkSize.y - margin),
                            ImGuiCond_Always,
                            ImVec2(1.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.96f);

    ImGui::PushStyleColor(ImGuiCol_WindowBg,
                          state.toast.is_error ? ImVec4(0.32f, 0.13f, 0.15f, 1.0f)
                                               : ImVec4(0.14f, 0.18f, 0.26f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border,
                          state.toast.is_error ? ImVec4(0.90f, 0.36f, 0.36f, 0.85f)
                                               : ImVec4(0.28f, 0.56f, 0.96f, 0.65f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 10.0f));

    ImGuiWindowFlags tflags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                              ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                              ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
    if (ImGui::Begin("##ToastOverlay", nullptr, tflags)) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(state.toast.message.c_str());
        if (state.toast.can_undo && !state.undo_stack.empty()) {
            ImGui::SameLine(0.0f, 12.0f);
            if (ImGui::SmallButton("Desfazer (Ctrl+Z)")) {
                perform_undo(state);
            }
        }
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        if (ImGui::SmallButton("×")) {
            state.toast.expires_at = 0.0;
        }
        ImGui::PopStyleColor();
    }
    ImGui::End();

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

void render_ui(AppState& state) {
    poll_async_job(state);

    // Global shortcuts: Ctrl+Z (Undo), Ctrl+O (Open), Ctrl+V (Paste on Home)
    const bool no_modal = !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    if (no_modal && ImGui::GetIO().KeyCtrl && !ImGui::GetIO().WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Z, false) && !state.undo_stack.empty()) {
            perform_undo(state);
        }
#ifdef _WIN32
        else if (ImGui::IsKeyPressed(ImGuiKey_O, false)) {
            open_file_via_dialog(state);
        }
#endif
        else if (ImGui::IsKeyPressed(ImGuiKey_V, false) && state.active_tab == WorkspaceTab::Home) {
            if (const char* clip = ImGui::GetClipboardText(); clip && clip[0] != '\0') {
                state.paste_buffer = clip;
            }
            state.show_paste_modal = true;
            state.focus_paste_next = true;
        }
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoBringToFrontOnFocus;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("CorpusStudioRoot", nullptr, flags);
    ImGui::PopStyleVar();

    const float sidebar_w = 232.0f * state.ui_scale;
    const std::size_t due_now = state.vocab.count_due(now_epoch());

    // Left Sidebar
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.06f, 0.07f, 0.11f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::BeginChild("Sidebar", ImVec2(sidebar_w, 0.0f), ImGuiChildFlags_Borders);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SetCursorPos(ImVec2(18.0f, 18.0f));
    if (state.fonts.heading) ImGui::PushFont(state.fonts.heading);
    ImGui::TextColored(ImVec4(0.45f, 0.80f, 1.0f, 1.0f), "Corpus Studio");
    if (state.fonts.heading) ImGui::PopFont();

    ImGui::SetCursorPosX(18.0f);
    ImGui::PushTextWrapPos(sidebar_w - 18.0f);
    ImGui::TextDisabled("%s", state.current_title.empty() ? "Nenhum texto aberto" : state.current_title.c_str());
    ImGui::PopTextWrapPos();

    ImGui::Spacing();
    ImGui::Spacing();

    auto side_nav = [&](const char* label, WorkspaceTab tab, bool enabled, std::size_t badge_count = 0) {
        ImGui::SetCursorPosX(12.0f);
        bool active = (state.active_tab == tab);
        if (!enabled) ImGui::BeginDisabled();
        ImGui::PushStyleColor(ImGuiCol_Button, active ? ImVec4(0.23f, 0.51f, 0.96f, 1.0f) : ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ImVec4(0.29f, 0.57f, 0.98f, 1.0f) : ImVec4(0.14f, 0.17f, 0.24f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.06f, 0.5f));
        const float btn_w = sidebar_w - 24.0f;
        if (ImGui::Button(label, ImVec2(btn_w, 38.0f))) {
            commit_note(state, false);
            state.active_tab = tab;
            if (tab == WorkspaceTab::Flashcards) refresh_srs_queue(state, false);
        }
        if (badge_count > 0) {
            ImVec2 rmax = ImGui::GetItemRectMax();
            ImVec2 rmin = ImGui::GetItemRectMin();
            std::string btxt = badge_count > 99 ? "99+" : std::to_string(badge_count);
            ImVec2 tsz = ImGui::CalcTextSize(btxt.c_str());
            float bw = std::max(22.0f, tsz.x + 12.0f);
            float bh = 20.0f;
            ImVec2 bp0(rmax.x - bw - 10.0f, (rmin.y + rmax.y - bh) * 0.5f);
            ImVec2 bp1(bp0.x + bw, bp0.y + bh);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(bp0, bp1, active ? IM_COL32(255, 255, 255, 55) : IM_COL32(235, 162, 24, 220), 10.0f);
            dl->AddText(ImVec2(bp0.x + (bw - tsz.x) * 0.5f, bp0.y + (bh - tsz.y) * 0.5f),
                        active ? IM_COL32(255, 255, 255, 255) : IM_COL32(20, 22, 28, 255),
                        btxt.c_str());
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        if (!enabled) ImGui::EndDisabled();
    };

    side_nav("  Início / Importar", WorkspaceTab::Home, true);
    side_nav("  Leitor Imersivo", WorkspaceTab::Reader, state.has_result);
    side_nav("  Vocabulário", WorkspaceTab::Vocabulary, state.has_result);
    side_nav("  Revisar (Cards)", WorkspaceTab::Flashcards, true, due_now);

    // Bottom of Sidebar: Coverage, Undo, Settings
    const float bottom_block_h = state.has_result ? 156.0f : 112.0f;
    const float side_h = ImGui::GetWindowHeight();
    if (side_h > bottom_block_h + 240.0f) {
        ImGui::SetCursorPosY(side_h - bottom_block_h);
    } else {
        ImGui::Spacing();
        ImGui::Separator();
    }

    ImGui::SetCursorPosX(16.0f);
    if (state.has_result) {
        ImGui::TextColored(coverage_color(state.result.coverage_percent),
                           "%.0f%% compreendido", state.result.coverage_percent);
        ImGui::SetCursorPosX(16.0f);
        ImGui::ProgressBar(static_cast<float>(state.result.coverage_percent / 100.0), ImVec2(sidebar_w - 32.0f, 7.0f), "");
        ImGui::SetCursorPosX(16.0f);
        ImGui::TextDisabled("%s", coverage_hint(state.result.coverage_percent));
        ImGui::Spacing();
    }

    ImGui::SetCursorPosX(16.0f);
    ImGui::TextDisabled("%zu conhecidas • %zu em estudo",
                        state.vocab.count_by_status(VocabStatus::Known),
                        state.vocab.count_by_status(VocabStatus::Learning));

    ImGui::Spacing();
    if (!state.undo_stack.empty()) {
        ImGui::SetCursorPosX(12.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.20f, 0.28f, 1.0f));
        if (ImGui::Button("Desfazer (Ctrl+Z)", ImVec2(sidebar_w - 24.0f, 32.0f))) {
            perform_undo(state);
        }
        ImGui::PopStyleColor();
    }

    ImGui::SetCursorPosX(12.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.17f, 0.24f, 1.0f));
    if (ImGui::Button("Opções e Exportar", ImVec2(sidebar_w - 24.0f, 34.0f))) {
        state.show_settings_modal = true;
    }
    ImGui::PopStyleColor();

    ImGui::EndChild();

    // Main Content Area
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f, 18.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.08f, 0.09f, 0.13f, 1.0f));
    ImGui::BeginChild("MainContent", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    if (!state.data_found) {
        ImGui::TextColored(ImVec4(0.96f, 0.72f, 0.26f, 1.0f),
                           "Aviso: pasta 'data/' com dicionários não encontrada. Usando diretório padrão: %s",
                           path_to_utf8(state.data_dir).c_str());
        ImGui::Spacing();
    }

    if (state.job.running.load()) {
        const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 5.0f);
        ImGui::TextColored(ImVec4(0.45f, 0.80f, 1.0f, 1.0f), "Processando e analisando texto...");
        ImGui::ProgressBar(pulse, ImVec2(320.0f, 6.0f), "");
        ImGui::Spacing();
    }

    switch (state.active_tab) {
        case WorkspaceTab::Home:       render_home_tab(state); break;
        case WorkspaceTab::Reader:     render_reader_tab(state); break;
        case WorkspaceTab::Vocabulary: render_vocabulary_tab(state); break;
        case WorkspaceTab::Flashcards: render_flashcards_tab(state); break;
    }

    render_modals(state);
    ImGui::EndChild();

    ImGui::End();

    render_toast_overlay(state);
}

} // namespace

int main(int argc, char* argv[]) {
    if (!glfwInit()) {
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    // Fit cleanly inside the primary monitor's work area (never hidden behind the Windows taskbar!)
    int wx = 40, wy = 40, ww = 1280, wh = 760;
    if (GLFWmonitor* mon = glfwGetPrimaryMonitor()) {
        glfwGetMonitorWorkarea(mon, &wx, &wy, &ww, &wh);
    }
    const int win_w = std::min(1280, std::max(900, ww - 48));
    const int win_h = std::min(800, std::max(580, wh - 64));

    GLFWwindow* window = glfwCreateWindow(win_w, win_h, "Corpus Studio — Leitura e Vocabulário em Inglês", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return 1;
    }

    glfwSetWindowSizeLimits(window, 880, 540, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwSetWindowPos(window, wx + std::max(0, (ww - win_w) / 2), wy + std::max(28, (wh - win_h) / 2));

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    float xscale = 1.0f, yscale = 1.0f;
    glfwGetWindowContentScale(window, &xscale, &yscale);
    const float dpi_scale = std::clamp(std::max(xscale, yscale), 1.0f, 2.0f);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    apply_clean_theme(dpi_scale);

    auto state_ptr = std::make_unique<AppState>();
    AppState& state = *state_ptr;
    state.ui_scale = dpi_scale;
    g_drop_state = &state;
    glfwSetDropCallback(window, glfw_drop_callback);

    // Build glyph ranges: Latin + Portuguese accents (0x0020..0x00FF) + typography/arrows
    ImGuiIO& io = ImGui::GetIO();
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
    static const ImWchar extra_ranges[] = {
        0x2010, 0x2027, // dashes, quotes, bullet •, ellipsis …
        0x2190, 0x2193, // ← ↑ → ↓
        0x2212, 0x2212, // minus sign −
        0x2713, 0x2713, // check mark ✓
        0
    };
    builder.AddRanges(extra_ranges);
    ImVector<ImWchar> glyph_ranges;
    builder.BuildRanges(&glyph_ranges);

    auto load_font = [&](const char* path, float px) -> ImFont* {
        std::error_code ec;
        if (fs::exists(path, ec)) {
            return io.Fonts->AddFontFromFileTTF(path, px * dpi_scale, nullptr, glyph_ranges.Data);
        }
        return nullptr;
    };

    const char* ui_path = "C:/Windows/Fonts/segoeui.ttf";
    const char* semi_path = fs::exists("C:/Windows/Fonts/seguisb.ttf")
                                ? "C:/Windows/Fonts/seguisb.ttf"
                                : "C:/Windows/Fonts/segoeuib.ttf";
    const char* reader_path = "C:/Windows/Fonts/georgia.ttf";

    state.fonts.ui = load_font(ui_path, 16.5f);
    if (!state.fonts.ui) state.fonts.ui = io.Fonts->AddFontDefault();
    state.fonts.ui_small = load_font(ui_path, 14.0f);
    if (!state.fonts.ui_small) state.fonts.ui_small = state.fonts.ui;
    state.fonts.heading = load_font(semi_path, 19.5f);
    if (!state.fonts.heading) state.fonts.heading = state.fonts.ui;
    state.fonts.title = load_font(semi_path, 25.0f);
    if (!state.fonts.title) state.fonts.title = state.fonts.heading;

    const float reader_px[4] = {18.0f, 21.0f, 24.5f, 28.0f};
    for (int i = 0; i < 4; ++i) {
        state.fonts.reader_sizes[static_cast<std::size_t>(i)] = load_font(reader_path, reader_px[i]);
        if (!state.fonts.reader_sizes[static_cast<std::size_t>(i)]) {
            state.fonts.reader_sizes[static_cast<std::size_t>(i)] = state.fonts.ui;
        }
    }

    // Resolve data directory reliably no matter where the .exe was launched from
    state.data_dir = find_data_dir(&state.data_found);
    state.stopwords_path = state.data_dir / "stopwords_en.txt";
    state.state_path = state.data_dir / "vocab_state.tsv";
    state.legacy_known_path = state.data_dir / "known_words.txt";
    state.library_path = state.data_dir / "library.tsv";
    state.settings_path = state.data_dir / "settings.ini";

    load_settings(state);
    state.resources = load_linguistic_resources(path_to_utf8(state.data_dir));
    state.stopwords = load_word_list(state.stopwords_path);
    state.vocab.load(state.state_path, state.legacy_known_path);
    state.library = load_library(state.library_path);
    deduplicate_library(state.library, state.data_dir.parent_path());
    save_library(state.library_path, state.library);

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330");

    if (argc > 1) {
        fs::path arg_path = path_from_utf8(argv[1]);
        start_analysis_async(state, arg_path, path_to_utf8(arg_path.filename()), true);
    }

    while (!glfwWindowShouldClose(window)) {
        glfwWaitEventsTimeout(state.job.running.load() ? 0.03 : 0.12);

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        render_ui(state);

        ImGui::Render();
        int display_w = 0;
        int display_h = 0;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        glClearColor(0.08f, 0.09f, 0.13f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window);
    }

    commit_note(state, false);
    persist_reading_position(state);
    state.job.join_if_needed();
    g_drop_state = nullptr;

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}

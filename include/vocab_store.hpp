#pragma once

#include "linguistics.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

enum class VocabStatus {
    New = 0,
    Learning = 1,
    Known = 2,
    Ignored = 3
};

struct VocabRecord {
    std::string word;
    VocabStatus status = VocabStatus::New;
    int srs_reps = 0;
    double srs_interval_days = 0.0;
    double srs_ease = 2.5;
    std::int64_t next_review_epoch = 0;
    std::string note;
    std::string context; // sentence where the word was met (used on flashcards)
};

struct LibraryEntry {
    std::string path;
    std::string title;
    std::int64_t last_opened_epoch = 0;
    double last_coverage = 0.0;
    std::size_t total_tokens = 0;
    std::size_t last_sentence = 0; // reading position (resume where you stopped)
};

class VocabStore {
public:
    bool load(const std::filesystem::path& state_path,
              const std::filesystem::path& legacy_known_path);

    bool save(const std::filesystem::path& state_path,
              const std::filesystem::path& legacy_known_path,
              std::string& error_message) const;

    VocabStatus get_status(const std::string& word) const;
    void set_status(const std::string& word, VocabStatus status);
    void set_note(const std::string& word, const std::string& note);
    void set_context(const std::string& word, const std::string& context);
    const VocabRecord* get_record(const std::string& word) const;

    /// Restores a record snapshot (used by Undo). std::nullopt removes the word entirely.
    void restore(const std::string& word, const std::optional<VocabRecord>& snapshot);

    /// Records an SRS review (quality: 0=Again, 1=Hard, 2=Good, 3=Easy).
    void record_srs_review(const std::string& word, int quality, std::int64_t now_epoch);

    /// Pure SRS step applied to a record (shared by record_srs_review and previews).
    static void apply_srs(VocabRecord& rec, int quality, std::int64_t now_epoch);

    /// Interval (in days) the card would get for the given answer, without modifying anything.
    static double preview_interval_days(const VocabRecord& rec, int quality);

    /// Returns words currently in Learning status due for review (or all Learning words).
    std::vector<VocabRecord> get_due_cards(std::int64_t now_epoch, bool include_upcoming = false) const;

    /// Number of Learning cards due now.
    std::size_t count_due(std::int64_t now_epoch) const;

    /// Earliest future review among Learning cards (0 when there are none).
    std::int64_t next_due_epoch() const;

    /// Marks words up to a given CEFR level ("A1", "A2", "B1") as Known from frequency resources.
    int calibrate_by_cefr(const LinguisticResources& res, const std::string& max_cefr);

    std::unordered_set<std::string> known_word_set() const;
    std::unordered_set<std::string> learning_word_set() const;
    std::unordered_set<std::string> ignored_word_set() const;

    std::size_t count_by_status(VocabStatus status) const;

private:
    std::unordered_map<std::string, VocabRecord> records_;
};

std::vector<LibraryEntry> load_library(const std::filesystem::path& path);
bool save_library(const std::filesystem::path& path, const std::vector<LibraryEntry>& entries);

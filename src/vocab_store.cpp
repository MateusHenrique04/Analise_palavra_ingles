#include "vocab_store.hpp"
#include "word_list.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace {

std::string norm(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (char ch : raw) {
        if (!std::isspace(static_cast<unsigned char>(ch))) {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
    }
    return out;
}

int cefr_rank(const std::string& cefr) {
    if (cefr == "A1") return 1;
    if (cefr == "A2") return 2;
    if (cefr == "B1") return 3;
    if (cefr == "B2") return 4;
    if (cefr == "C1") return 5;
    if (cefr == "C2") return 6;
    return 99;
}

} // namespace

bool VocabStore::load(const std::filesystem::path& state_path,
                      const std::filesystem::path& legacy_known_path) {
    records_.clear();

    if (std::ifstream f(state_path); f) {
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::stringstream ss(line);
            std::string word, status_s, reps_s, ivl_s, ease_s, due_s, note, context;
            if (!std::getline(ss, word, '\t')) continue;
            if (!std::getline(ss, status_s, '\t')) continue;
            std::getline(ss, reps_s, '\t');
            std::getline(ss, ivl_s, '\t');
            std::getline(ss, ease_s, '\t');
            std::getline(ss, due_s, '\t');
            std::getline(ss, note, '\t');
            std::getline(ss, context, '\t');

            word = norm(word);
            if (word.empty()) continue;

            VocabRecord rec;
            rec.word = word;
            try {
                int st = std::stoi(status_s);
                if (st >= 0 && st <= 3) rec.status = static_cast<VocabStatus>(st);
                if (!reps_s.empty()) rec.srs_reps = std::stoi(reps_s);
                if (!ivl_s.empty()) rec.srs_interval_days = std::stod(ivl_s);
                if (!ease_s.empty()) rec.srs_ease = std::stod(ease_s);
                if (!due_s.empty()) rec.next_review_epoch = std::stoll(due_s);
            } catch (...) {}
            rec.note = note;
            rec.context = context;
            records_[word] = std::move(rec);
        }
    }

    // Merge any words added directly to legacy known_words.txt (e.g. via CLI --mark-known)
    auto legacy = load_word_list(legacy_known_path);
    for (const auto& w : legacy) {
        auto it = records_.find(w);
        if (it == records_.end()) {
            VocabRecord rec;
            rec.word = w;
            rec.status = VocabStatus::Known;
            records_[w] = std::move(rec);
        }
    }

    return true;
}

bool VocabStore::save(const std::filesystem::path& state_path,
                      const std::filesystem::path& legacy_known_path,
                      std::string& error_message) const {
    if (state_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(state_path.parent_path(), ec);
    }

    std::ofstream out(state_path, std::ios::binary);
    if (!out) {
        error_message = "Failed to save vocab state: " + state_path.string();
        return false;
    }

    out << "# word\tstatus(0=New,1=Learning,2=Known,3=Ignored)\treps\tinterval_days\tease\tdue_epoch\tnote\tcontext\n";

    std::vector<const VocabRecord*> sorted;
    sorted.reserve(records_.size());
    for (const auto& [_, rec] : records_) {
        sorted.push_back(&rec);
    }
    std::sort(sorted.begin(), sorted.end(), [](const VocabRecord* a, const VocabRecord* b) {
        return a->word < b->word;
    });

    std::ofstream legacy_out(legacy_known_path, std::ios::binary);
    if (legacy_out) {
        legacy_out << "# Personal known English words (auto-synced with vocab_state.tsv)\n";
    }

    auto sanitize = [](std::string s) {
        std::replace(s.begin(), s.end(), '\t', ' ');
        std::replace(s.begin(), s.end(), '\n', ' ');
        std::replace(s.begin(), s.end(), '\r', ' ');
        return s;
    };

    for (const auto* rec : sorted) {
        if (rec->status == VocabStatus::New && rec->note.empty()) {
            continue;
        }
        const std::string safe_note = sanitize(rec->note);
        const std::string safe_context = sanitize(rec->context);

        out << rec->word << '\t'
            << static_cast<int>(rec->status) << '\t'
            << rec->srs_reps << '\t'
            << rec->srs_interval_days << '\t'
            << rec->srs_ease << '\t'
            << rec->next_review_epoch << '\t'
            << safe_note << '\t'
            << safe_context << '\n';

        if (legacy_out && rec->status == VocabStatus::Known) {
            legacy_out << rec->word << '\n';
        }
    }

    return true;
}

VocabStatus VocabStore::get_status(const std::string& word) const {
    auto it = records_.find(word);
    return it == records_.end() ? VocabStatus::New : it->second.status;
}

void VocabStore::set_status(const std::string& word, VocabStatus status) {
    std::string key = norm(word);
    if (key.empty()) return;
    auto& rec = records_[key];
    rec.word = key;
    rec.status = status;
}

void VocabStore::set_note(const std::string& word, const std::string& note) {
    std::string key = norm(word);
    if (key.empty()) return;
    auto& rec = records_[key];
    rec.word = key;
    rec.note = note;
}

void VocabStore::set_context(const std::string& word, const std::string& context) {
    std::string key = norm(word);
    if (key.empty()) return;
    auto& rec = records_[key];
    rec.word = key;
    rec.context = context.size() > 400 ? context.substr(0, 400) : context;
}

void VocabStore::restore(const std::string& word, const std::optional<VocabRecord>& snapshot) {
    std::string key = norm(word);
    if (key.empty()) return;
    if (snapshot) {
        records_[key] = *snapshot;
    } else {
        records_.erase(key);
    }
}

const VocabRecord* VocabStore::get_record(const std::string& word) const {
    auto it = records_.find(word);
    return it == records_.end() ? nullptr : &it->second;
}

void VocabStore::record_srs_review(const std::string& word, int quality, std::int64_t now_epoch) {
    std::string key = norm(word);
    if (key.empty()) return;
    auto& rec = records_[key];
    rec.word = key;
    apply_srs(rec, quality, now_epoch);
}

void VocabStore::apply_srs(VocabRecord& rec, int quality, std::int64_t now_epoch) {
    if (quality <= 0) {
        // Again
        rec.status = VocabStatus::Learning;
        rec.srs_reps = 0;
        rec.srs_interval_days = 0.25; // 6 hours
        rec.srs_ease = std::max(1.3, rec.srs_ease - 0.2);
    } else {
        if (rec.srs_reps == 0) {
            rec.srs_interval_days = 1.0;
        } else if (rec.srs_reps == 1) {
            rec.srs_interval_days = 3.0;
        } else {
            double mult = (quality == 1) ? 1.2 : (quality == 2 ? rec.srs_ease : rec.srs_ease * 1.3);
            rec.srs_interval_days = std::min(180.0, rec.srs_interval_days * mult);
        }
        ++rec.srs_reps;
        rec.srs_ease = std::clamp(rec.srs_ease + (quality == 3 ? 0.15 : (quality == 1 ? -0.15 : 0.0)), 1.3, 3.0);
        if (rec.srs_reps >= 4 && quality >= 2) {
            rec.status = VocabStatus::Known;
        } else {
            rec.status = VocabStatus::Learning;
        }
    }

    rec.next_review_epoch = now_epoch + static_cast<std::int64_t>(rec.srs_interval_days * 86400.0);
}

double VocabStore::preview_interval_days(const VocabRecord& rec, int quality) {
    VocabRecord copy = rec;
    apply_srs(copy, quality, 0);
    return copy.srs_interval_days;
}

std::size_t VocabStore::count_due(std::int64_t now_epoch) const {
    std::size_t n = 0;
    for (const auto& [_, rec] : records_) {
        if (rec.status == VocabStatus::Learning && rec.next_review_epoch <= now_epoch) ++n;
    }
    return n;
}

std::int64_t VocabStore::next_due_epoch() const {
    std::int64_t best = 0;
    for (const auto& [_, rec] : records_) {
        if (rec.status != VocabStatus::Learning) continue;
        if (best == 0 || rec.next_review_epoch < best) best = rec.next_review_epoch;
    }
    return best;
}

std::vector<VocabRecord> VocabStore::get_due_cards(std::int64_t now_epoch, bool include_upcoming) const {
    std::vector<VocabRecord> out;
    for (const auto& [_, rec] : records_) {
        if (rec.status == VocabStatus::Learning) {
            if (include_upcoming || rec.next_review_epoch <= now_epoch) {
                out.push_back(rec);
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const VocabRecord& a, const VocabRecord& b) {
        return a.next_review_epoch < b.next_review_epoch;
    });
    return out;
}

int VocabStore::calibrate_by_cefr(const LinguisticResources& res, const std::string& max_cefr) {
    int limit_rank = cefr_rank(max_cefr);
    int added = 0;
    for (const auto& [word, info] : res.freq_map) {
        if (cefr_rank(info.cefr) <= limit_rank) {
            auto& rec = records_[word];
            if (rec.word.empty()) {
                rec.word = word;
                rec.status = VocabStatus::Known;
                ++added;
            } else if (rec.status == VocabStatus::New) {
                rec.status = VocabStatus::Known;
                ++added;
            }
        }
    }
    return added;
}

std::unordered_set<std::string> VocabStore::known_word_set() const {
    std::unordered_set<std::string> s;
    for (const auto& [w, rec] : records_) {
        if (rec.status == VocabStatus::Known) s.insert(w);
    }
    return s;
}

std::unordered_set<std::string> VocabStore::learning_word_set() const {
    std::unordered_set<std::string> s;
    for (const auto& [w, rec] : records_) {
        if (rec.status == VocabStatus::Learning) s.insert(w);
    }
    return s;
}

std::unordered_set<std::string> VocabStore::ignored_word_set() const {
    std::unordered_set<std::string> s;
    for (const auto& [w, rec] : records_) {
        if (rec.status == VocabStatus::Ignored) s.insert(w);
    }
    return s;
}

std::size_t VocabStore::count_by_status(VocabStatus status) const {
    std::size_t n = 0;
    for (const auto& [_, rec] : records_) {
        if (rec.status == status) ++n;
    }
    return n;
}

std::vector<LibraryEntry> load_library(const std::filesystem::path& path) {
    std::vector<LibraryEntry> out;
    std::ifstream f(path);
    if (!f) return out;

    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::stringstream ss(line);
        LibraryEntry e;
        std::string epoch_s, cov_s, tok_s, sent_s;
        if (!std::getline(ss, e.path, '\t')) continue;
        if (!std::getline(ss, e.title, '\t')) continue;
        std::getline(ss, epoch_s, '\t');
        std::getline(ss, cov_s, '\t');
        std::getline(ss, tok_s, '\t');
        std::getline(ss, sent_s, '\t');
        try {
            if (!epoch_s.empty()) e.last_opened_epoch = std::stoll(epoch_s);
            if (!cov_s.empty()) e.last_coverage = std::stod(cov_s);
            if (!tok_s.empty()) e.total_tokens = std::stoull(tok_s);
            if (!sent_s.empty()) e.last_sentence = std::stoull(sent_s);
        } catch (...) {}
        out.push_back(std::move(e));
    }
    return out;
}

bool save_library(const std::filesystem::path& path, const std::vector<LibraryEntry>& entries) {
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out << "# path\ttitle\tlast_opened\tcoverage\ttokens\tlast_sentence\n";
    for (const auto& e : entries) {
        out << e.path << '\t' << e.title << '\t' << e.last_opened_epoch << '\t'
            << e.last_coverage << '\t' << e.total_tokens << '\t' << e.last_sentence << '\n';
    }
    return true;
}

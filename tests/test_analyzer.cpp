#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "analyzer.hpp"
#include "epub_extractor.hpp"
#include "linguistics.hpp"
#include "markdown_writer.hpp"
#include "pdf_extractor.hpp"
#include "vocab_store.hpp"
#include "word_list.hpp"

#include <filesystem>
#include <fstream>
#include <miniz.h>

TEST_CASE("Tokenizer preserves contractions and hyphens while stripping punctuation") {
    const std::string sample = "It's a well-known fact: don't panic! (Really?)";
    const auto result = analyze_text(sample);

    REQUIRE(result.total_sentences == 2);
    REQUIRE(result.total_tokens == 7);
    REQUIRE(result.unique_words == 7);

    auto has_word = [&](std::string_view w) {
        for (const auto& entry : result.ranked_words) {
            if (entry.word == w) return true;
        }
        return false;
    };

    CHECK(has_word("it's"));
    CHECK(has_word("well-known"));
    CHECK(has_word("don't"));
    CHECK(has_word("really"));
}

TEST_CASE("Stopwords and known words filtering calculates lexical coverage") {
    AnalysisOptions opts;
    opts.stopwords = {"the", "is", "a"};
    opts.known_words = {"book"};

    const auto result = analyze_text("The book is a masterpiece. Great book!", opts);

    // Tokens: the, book, is, a, masterpiece, great, book (7 total)
    // Stopwords: the, is, a (3), Known: book (2) => 5/7 = 71.43%
    REQUIRE(result.total_tokens == 7);
    REQUIRE(result.stopword_tokens == 3);
    REQUIRE(result.known_tokens == 2);
    CHECK(result.coverage_percent == Catch::Approx(71.428).epsilon(0.01));
    REQUIRE(result.ranked_words.size() == 2);
    CHECK(result.ranked_words[0].word == "great");
    CHECK(result.ranked_words[1].word == "masterpiece");
}

TEST_CASE("Basic lemmatization groups inflections") {
    CHECK(simple_lemmatize("stories") == "story");
    CHECK(simple_lemmatize("builds") == "build");
    CHECK(simple_lemmatize("stopping") == "stop");
    CHECK(simple_lemmatize("learned") == "learn");
    CHECK(simple_lemmatize("glass") == "glass");
}

TEST_CASE("HTML stripping removes tags/scripts and decodes entities") {
    const std::string html =
        "<html><head><style>body{color:red}</style><script>alert(1);</script></head>"
        "<body><h1>Chapter 1</h1><p>Don&rsquo;t stop &amp; keep reading&hellip;</p></body></html>";

    const std::string plain = strip_html_to_text(html);
    CHECK(plain.find("color:red") == std::string::npos);
    CHECK(plain.find("alert") == std::string::npos);
    CHECK(plain.find("Chapter 1") != std::string::npos);
    CHECK(plain.find("Don't stop & keep reading...") != std::string::npos);
}

TEST_CASE("PDF dehyphenation joins words split across lines") {
    const std::string raw = "This is infor-\nmation and some-\r\n  thing else.";
    CHECK(dehyphenate_pdf_text(raw) == "This is information and something else.");
}

TEST_CASE("EPUB extractor reads zipped XHTML chapters") {
    const auto temp_epub = std::filesystem::temp_directory_path() / "test_corpus_sample.epub";
    std::filesystem::remove(temp_epub);

    mz_zip_archive zip{};
    REQUIRE(mz_zip_writer_init_file(&zip, temp_epub.string().c_str(), 0));
    const std::string chapter =
        "<?xml version=\"1.0\"?><html xmlns=\"http://www.w3.org/1999/xhtml\">"
        "<body><p>Hello epub world! Reluctant readers become fluent.</p></body></html>";
    REQUIRE(mz_zip_writer_add_mem(&zip, "OEBPS/ch1.xhtml", chapter.data(), chapter.size(), MZ_DEFAULT_COMPRESSION));
    REQUIRE(mz_zip_writer_finalize_archive(&zip));
    mz_zip_writer_end(&zip);

    std::string err;
    auto extracted = extract_epub(temp_epub, err);
    std::filesystem::remove(temp_epub);

    REQUIRE(extracted.has_value());
    CHECK(extracted->find("Reluctant readers become fluent.") != std::string::npos);
}

TEST_CASE("Known words append avoids duplicates and Anki CSV exports cleanly") {
    const auto temp_known = std::filesystem::temp_directory_path() / "test_known_words.txt";
    const auto temp_csv = std::filesystem::temp_directory_path() / "test_anki.csv";
    std::filesystem::remove(temp_known);
    std::filesystem::remove(temp_csv);

    std::string err;
    int first = append_known_words(temp_known, {"Reluctant", "glimpse", "reluctant"}, err);
    REQUIRE(first == 2);
    int second = append_known_words(temp_known, {"glimpse", "momentum"}, err);
    REQUIRE(second == 1);

    const auto loaded = load_word_list(temp_known);
    CHECK(loaded.contains("reluctant"));
    CHECK(loaded.contains("glimpse"));
    CHECK(loaded.contains("momentum"));

    const auto res = analyze_text("Remarkable momentum builds confidence.");
    REQUIRE(write_anki_csv(temp_csv, res, 10, err));
    REQUIRE(std::filesystem::exists(temp_csv));

    std::filesystem::remove(temp_known);
    std::filesystem::remove(temp_csv);
}

TEST_CASE("Linguistic resources lemmatize irregulars and detect phrasal verbs") {
    LinguisticResources res;
    res.lemma_map["went"] = "go";
    res.lemma_map["making"] = "make";
    res.freq_map["bake"] = FreqInfo{1200, "K2", "B1", "assar"};
    res.freq_map["figure"] = FreqInfo{850, "K1", "B1", "descobrir / calcular"};
    res.freq_map["make"] = FreqInfo{105, "K1", "A1", "fazer"};
    res.phrasal_verbs.insert("figure out");

    CHECK(lemmatize_word("went", res) == "go");
    CHECK(lemmatize_word("making", res) == "make");
    CHECK(lemmatize_word("baked", res) == "bake");

    AnalysisOptions opts;
    opts.lemmatize = true;
    opts.resources = &res;
    const auto analysis = analyze_text("Alice went home and figured out how to bake bread.", opts);

    REQUIRE(analysis.ranked_phrases.size() == 1);
    CHECK(analysis.ranked_phrases[0].phrase == "figure out");
    CHECK(analysis.ranked_phrases[0].count == 1);
}

TEST_CASE("Proper nouns mid-sentence are separated from study vocabulary") {
    AnalysisOptions opts;
    opts.separate_proper_nouns = true;

    const auto analysis = analyze_text("Yesterday I met Bartholomew in London.", opts);
    bool has_bartholomew_in_study = false;
    for (const auto& w : analysis.ranked_words) {
        if (w.word == "bartholomew") has_bartholomew_in_study = true;
    }
    CHECK_FALSE(has_bartholomew_in_study);
    REQUIRE(analysis.proper_nouns.size() >= 2);
}

TEST_CASE("VocabStore tracks SRS reviews and CEFR calibration") {
    LinguisticResources res;
    res.freq_map["book"] = FreqInfo{45, "K1", "A1", "livro"};
    res.freq_map["reluctant"] = FreqInfo{2850, "K3", "B2", "relutante"};

    VocabStore store;
    int added = store.calibrate_by_cefr(res, "A1");
    CHECK(added == 1);
    CHECK(store.get_status("book") == VocabStatus::Known);
    CHECK(store.get_status("reluctant") == VocabStatus::New);

    store.record_srs_review("reluctant", 2, 1000);
    CHECK(store.get_status("reluctant") == VocabStatus::Learning);
    const auto due = store.get_due_cards(1000, true);
    REQUIRE(due.size() == 1);
    CHECK(due[0].word == "reluctant");
}

TEST_CASE("Typography normalization, untruncated sentences, and paragraphs") {
    const std::string raw =
        "Mr. Smith said, \xE2\x80\x9C" "don\xE2\x80\x99t panic!\xE2\x80\x9D It\xE2\x80\x99s fine.\r\n\r\n"
        "Second paragraph has a very long sentence: " + std::string(360, 'a') + " end.";

    const auto res = analyze_text(raw);
    REQUIRE(res.sentences.size() == 3);
    CHECK(res.sentence_starts_paragraph.size() == 3);
    CHECK(res.sentence_starts_paragraph[0] == 1);
    CHECK(res.sentence_starts_paragraph[1] == 0);
    CHECK(res.sentence_starts_paragraph[2] == 1);
    // Reader sentences must never be truncated at 320 chars
    CHECK(res.sentences[2].size() > 380);
    CHECK(res.sentences[2].find("end.") != std::string::npos);

    // Contractions with curly apostrophes must stay intact ("don't", "it's"), not split into "don" + "t"
    bool has_dont = false;
    bool has_its = false;
    bool has_stray_t = false;
    for (const auto& w : res.ranked_words) {
        if (w.word == "don't") has_dont = true;
        if (w.word == "it's") has_its = true;
        if (w.word == "t") has_stray_t = true;
    }
    CHECK(has_dont);
    CHECK(has_its);
    CHECK_FALSE(has_stray_t);
}

TEST_CASE("VocabStore persists context sentences, supports undo restore, and tracks due counts") {
    const auto temp_state = std::filesystem::temp_directory_path() / "test_vocab_state.tsv";
    const auto temp_known = std::filesystem::temp_directory_path() / "test_vocab_known.txt";
    std::filesystem::remove(temp_state);
    std::filesystem::remove(temp_known);

    VocabStore store;
    store.set_status("glimpse", VocabStatus::Learning);
    store.set_note("glimpse", "vislumbre");
    store.set_context("glimpse", "She caught a brief glimpse of the harbor.");
    store.record_srs_review("glimpse", 2, 1000); // next review = 1000 + 86400

    CHECK(store.count_due(1000) == 0);
    CHECK(store.count_due(1000 + 86400) == 1);
    CHECK(store.next_due_epoch() == 1000 + 86400);

    const auto* rec_before = store.get_record("glimpse");
    REQUIRE(rec_before != nullptr);
    CHECK(VocabStore::preview_interval_days(*rec_before, 2) == Catch::Approx(3.0));

    std::string err;
    REQUIRE(store.save(temp_state, temp_known, err));

    VocabStore reloaded;
    REQUIRE(reloaded.load(temp_state, temp_known));
    const auto* rec = reloaded.get_record("glimpse");
    REQUIRE(rec != nullptr);
    CHECK(rec->note == "vislumbre");
    CHECK(rec->context == "She caught a brief glimpse of the harbor.");

    // Undo restore removes the word when given std::nullopt
    reloaded.restore("glimpse", std::nullopt);
    CHECK(reloaded.get_status("glimpse") == VocabStatus::New);
    CHECK(reloaded.get_record("glimpse") == nullptr);

    std::filesystem::remove(temp_state);
    std::filesystem::remove(temp_known);
}

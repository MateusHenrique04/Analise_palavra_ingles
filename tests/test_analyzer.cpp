#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "analyzer.hpp"
#include "epub_extractor.hpp"
#include "markdown_writer.hpp"
#include "pdf_extractor.hpp"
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

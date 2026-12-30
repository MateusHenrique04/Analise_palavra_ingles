#include "analyzer.hpp"
#include "extractor.hpp"
#include "markdown_writer.hpp"
#include "word_list.hpp"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#endif

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <vector>

namespace {

#ifdef _WIN32
std::optional<std::filesystem::path> open_file_dialog(const char* filter) {
    char filename[MAX_PATH] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = filename;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) {
        return std::filesystem::path(filename);
    }
    return std::nullopt;
}

std::optional<std::filesystem::path> save_file_dialog(const char* filter, const char* default_ext, const char* default_name) {
    char filename[MAX_PATH] = {};
    if (default_name) {
        std::strncpy(filename, default_name, MAX_PATH - 1);
    }
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = filename;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = default_ext;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (GetSaveFileNameA(&ofn)) {
        return std::filesystem::path(filename);
    }
    return std::nullopt;
}
#endif

struct AppState {
    char input_path[512] = "samples/sample.txt";
    char stopwords_path[512] = "data/stopwords_en.txt";
    char known_path[512] = "data/known_words.txt";
    char filter_text[128] = "";

    int top_n = 50;
    bool use_stopwords = true;
    bool use_known_words = true;
    bool lemmatize = true;

    bool has_result = false;
    std::string cached_text;
    AnalysisResult result;
    std::string status_message = "Select a .txt, .epub, or .pdf file and click Analyze.";
    bool status_is_error = false;
};

void run_analysis(AppState& state, bool reload_file) {
    std::string error_message;

    if (reload_file || state.cached_text.empty()) {
        auto extracted = extract_text_from_file(state.input_path, error_message);
        if (!extracted) {
            state.status_message = error_message;
            state.status_is_error = true;
            state.has_result = false;
            return;
        }
        state.cached_text = std::move(*extracted);
    }

    AnalysisOptions opts;
    if (state.use_stopwords) {
        opts.stopwords = load_word_list(state.stopwords_path);
    }
    if (state.use_known_words) {
        opts.known_words = load_word_list(state.known_path);
    }
    opts.lemmatize = state.lemmatize;

    state.result = analyze_text(state.cached_text, opts);
    state.has_result = true;
    state.status_is_error = false;
    state.status_message = std::format(
        "Analyzed {} tokens ({} unique) | {:.1f}% coverage | {} study words.",
        state.result.total_tokens,
        state.result.unique_words,
        state.result.coverage_percent,
        state.result.ranked_words.size());
}

void apply_modern_theme() {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 5.0f;
    style.GrabRounding = 5.0f;
    style.FramePadding = ImVec2(8.0f, 5.0f);
    style.ItemSpacing = ImVec2(8.0f, 7.0f);

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_WindowBg] = ImVec4(0.09f, 0.10f, 0.13f, 1.00f);
    colors[ImGuiCol_FrameBg] = ImVec4(0.15f, 0.17f, 0.22f, 1.00f);
    colors[ImGuiCol_Button] = ImVec4(0.22f, 0.44f, 0.78f, 1.00f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(0.28f, 0.52f, 0.88f, 1.00f);
    colors[ImGuiCol_ButtonActive] = ImVec4(0.18f, 0.36f, 0.68f, 1.00f);
    colors[ImGuiCol_Header] = ImVec4(0.20f, 0.34f, 0.56f, 0.65f);
    colors[ImGuiCol_TableHeaderBg] = ImVec4(0.14f, 0.16f, 0.21f, 1.00f);
    colors[ImGuiCol_PlotHistogram] = ImVec4(0.26f, 0.68f, 0.45f, 1.00f);
}

void render_ui(AppState& state) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;

    ImGui::Begin("CorpusAnalyzerMain", nullptr, flags);

    ImGui::TextColored(ImVec4(0.45f, 0.76f, 1.0f, 1.0f), "corpus-analyzer");
    ImGui::SameLine();
    ImGui::TextDisabled("English Vocabulary & Corpus Analyzer");
    ImGui::Separator();

    // Input file row
    ImGui::SetNextItemWidth(-190.0f);
    ImGui::InputText("##InputFile", state.input_path, sizeof(state.input_path));
    ImGui::SameLine();
#ifdef _WIN32
    if (ImGui::Button("Browse...", ImVec2(85.0f, 0.0f))) {
        if (auto chosen = open_file_dialog("Supported Files (*.txt;*.epub;*.pdf)\0*.txt;*.epub;*.pdf\0All Files (*.*)\0*.*\0")) {
            std::strncpy(state.input_path, chosen->string().c_str(), sizeof(state.input_path) - 1);
            run_analysis(state, true);
        }
    }
    ImGui::SameLine();
#endif
    if (ImGui::Button("Analyze", ImVec2(85.0f, 0.0f))) {
        run_analysis(state, true);
    }

    // Options row
    ImGui::Checkbox("Stop words", &state.use_stopwords);
    ImGui::SameLine();
    ImGui::Checkbox("Known words", &state.use_known_words);
    ImGui::SameLine();
    ImGui::Checkbox("Lemmatize", &state.lemmatize);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100.0f);
    ImGui::InputInt("Top N", &state.top_n);
    state.top_n = std::clamp(state.top_n, 1, 5000);

    // Status bar
    ImVec4 status_color = state.status_is_error
                              ? ImVec4(0.95f, 0.35f, 0.35f, 1.0f)
                              : ImVec4(0.45f, 0.85f, 0.55f, 1.0f);
    ImGui::TextColored(status_color, "%s", state.status_message.c_str());

    if (state.has_result) {
        ImGui::Separator();

        // Coverage bar + Export buttons
        float fraction = static_cast<float>(state.result.coverage_percent / 100.0);
        std::string overlay = std::format("Lexical Coverage: {:.1f}%", state.result.coverage_percent);
        ImGui::ProgressBar(fraction, ImVec2(320.0f, 0.0f), overlay.c_str());
        ImGui::SameLine();

        ImGui::SetNextItemWidth(180.0f);
        ImGui::InputTextWithHint("##Filter", "Filter words...", state.filter_text, sizeof(state.filter_text));

#ifdef _WIN32
        ImGui::SameLine();
        if (ImGui::Button("Export .md")) {
            std::string def_name = std::filesystem::path(state.input_path).stem().string() + "_report.md";
            if (auto out = save_file_dialog("Markdown (*.md)\0*.md\0", "md", def_name.c_str())) {
                std::string err;
                if (write_markdown_report(*out, state.input_path, state.result, static_cast<std::size_t>(state.top_n), err)) {
                    state.status_is_error = false;
                    state.status_message = "Report exported to " + out->string();
                } else {
                    state.status_is_error = true;
                    state.status_message = err;
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Export Anki .csv")) {
            std::string def_name = std::filesystem::path(state.input_path).stem().string() + "_anki.csv";
            if (auto out = save_file_dialog("CSV (*.csv)\0*.csv\0", "csv", def_name.c_str())) {
                std::string err;
                if (write_anki_csv(*out, state.result, static_cast<std::size_t>(state.top_n), err)) {
                    state.status_is_error = false;
                    state.status_message = "Anki CSV exported to " + out->string();
                } else {
                    state.status_is_error = true;
                    state.status_message = err;
                }
            }
        }
#endif

        // Vocabulary table
        ImGuiTableFlags table_flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                      ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
        if (ImGui::BeginTable("VocabTable", 5, table_flags, ImVec2(0.0f, -1.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 42.0f);
            ImGui::TableSetupColumn("Word", ImGuiTableColumnFlags_WidthFixed, 140.0f);
            ImGui::TableSetupColumn("Freq", ImGuiTableColumnFlags_WidthFixed, 55.0f);
            ImGui::TableSetupColumn("Example in context", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 95.0f);
            ImGui::TableHeadersRow();

            const std::size_t limit = std::min(static_cast<std::size_t>(state.top_n),
                                               state.result.ranked_words.size());
            std::string word_to_mark;

            for (std::size_t i = 0; i < limit; ++i) {
                const auto& entry = state.result.ranked_words[i];
                if (state.filter_text[0] != '\0' &&
                    entry.word.find(state.filter_text) == std::string::npos) {
                    continue;
                }

                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::Text("%zu", i + 1);

                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(entry.word.c_str());

                ImGui::TableSetColumnIndex(2);
                ImGui::Text("%zu", entry.count);

                ImGui::TableSetColumnIndex(3);
                ImGui::TextWrapped("%s", entry.example_sentence.c_str());

                ImGui::TableSetColumnIndex(4);
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::SmallButton("+ Known")) {
                    word_to_mark = entry.word;
                }
                ImGui::PopID();
            }

            ImGui::EndTable();

            if (!word_to_mark.empty()) {
                std::string err;
                if (append_known_words(state.known_path, {word_to_mark}, err) >= 0) {
                    run_analysis(state, false);
                } else {
                    state.status_is_error = true;
                    state.status_message = err;
                }
            }
        }
    }

    ImGui::End();
}

} // namespace

int main(int argc, char* argv[]) {
    if (!glfwInit()) {
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    GLFWwindow* window = glfwCreateWindow(1080, 720, "corpus-analyzer — English Vocabulary Studio", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return 1;
    }

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    apply_modern_theme();

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330");

    AppState state;
    if (argc > 1) {
        std::strncpy(state.input_path, argv[1], sizeof(state.input_path) - 1);
        run_analysis(state, true);
    }

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        render_ui(state);

        ImGui::Render();
        int display_w = 0;
        int display_h = 0;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        glClearColor(0.09f, 0.10f, 0.13f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window);
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}

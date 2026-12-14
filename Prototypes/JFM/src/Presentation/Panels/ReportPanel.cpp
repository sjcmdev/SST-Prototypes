#include "Core/dspch.hpp"

#include "Presentation/Panels/ReportPanel.hpp"

#include "Core/JobSystem/JobEvents.hpp"

#include <sst/ui/Widgets/LabelledControls.hpp>
#include <sst/ui/Widgets/MarkdownView.hpp>

#include <glad/gl.h>
#include <imgui.h>

#include <fstream>

namespace SST::Prototypes::JFM
{
    namespace
    {
        std::string utf8(const std::filesystem::path& path)
        {
            const auto value = path.u8string();
            return {value.begin(), value.end()};
        }
        std::filesystem::path fromUtf8(const std::string& value) { return std::filesystem::path(std::u8string(value.begin(), value.end())); }

        std::int64_t stamp(const std::string& path)
        {
            std::error_code error;
            if (path.empty()) return 0;
            const auto time = std::filesystem::last_write_time(fromUtf8(path), error);
            return error ? -1 : static_cast<std::int64_t>(time.time_since_epoch().count());
        }

        std::string defaultSavePath(const JFMWorkspaceStore& store, ProjectHandle project, const std::string& measurement)
        {
            const auto projectPath = store.GetProjectPath(project);
            auto directory = projectPath ? projectPath->Native().parent_path() : std::filesystem::current_path();
            std::string name = measurement.empty() ? "report" : measurement;
            for (auto& c : name) if (std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) c = '_';
            return utf8(directory / "reports" / fromUtf8(name + ".md"));
        }
    } // namespace

    ReportPanel::ReportPanel(Ref<JFMWorkspaceStore> store, Ref<EventBus> eventBus)
        : EditorWindow("jfm.report", "Report", false, {.kind = PanelKind::Tool, .home = DockZone::Right}),
          m_Store(std::move(store)), m_EventBus(std::move(eventBus))
    {
        if (m_EventBus) AddSubscription(m_EventBus->Subscribe<JFMReportFinished>([this](const JFMReportFinished& event) { finished(event); }));
    }

    ReportPanel::~ReportPanel() { releaseTextures(); }

    void ReportPanel::releaseTextures()
    {
        for (const auto& [_, texture] : m_Textures)
            if (texture[0] && glDeleteTextures) glDeleteTextures(1, &texture[0]);
        m_Textures.clear();
    }

    void ReportPanel::loadSaved(sst::report::Answers& answers)
    {
        m_Saved.reset();
        auto instance = fromUtf8(m_SavePath);
        instance.replace_extension(".report.json");
        std::error_code error;
        if (m_SavePath.empty() || !std::filesystem::is_regular_file(instance, error)) return;
        try {
            m_Saved = sst::report::loadInstance(instance);
            if (answers.empty()) answers = m_Saved->answers; // replay the earlier choices
        } catch (const std::exception& failure) {
            m_Status = "Cannot read " + utf8(instance) + ": " + failure.what();
        }
    }

    void ReportPanel::prepare(const Key& key)
    {
        m_Key = key;
        m_PrepareError.clear();
        m_Prepared = {};
        m_Scope = {};
        m_Measurement.clear();
        try {
            m_Template = LoadJFMReportTemplate(fromUtf8(key.templatePath));
            const auto state = m_Store->CaptureProjectState(key.project);
            if (state && key.characteristic != InvalidCharacteristicId) {
                for (const auto& c : state->project.characteristics) if (c.id == key.characteristic) m_Measurement = c.name;
                m_Scope = BuildJFMReportScope(*state, key.characteristic, JFMReportBuild());
                m_Prepared = sst::report::prepareReport(m_Template, m_Scope, key.answers);
            }
        } catch (const std::exception& error) {
            m_PrepareError = error.what();
        }
        if (m_Prepared.plan) {
            m_PreviewRequest = m_NextRequest++;
            m_EventBus->Queue(JobSubmitRequested{CreateRef<JFMReportJob>(m_EventBus, m_PreviewRequest, m_Template, *m_Prepared.plan), JobPriority::Normal, "jfm.report"});
        } else {
            m_PreviewRequest = 0;
            m_Preview.reset();
            releaseTextures();
        }
    }

    void ReportPanel::submit(const std::filesystem::path& path)
    {
        if (!m_Prepared.plan) return;
        m_SaveRequest = m_NextRequest++;
        m_Status = "Saving " + utf8(path) + " ...";
        m_EventBus->Queue(JobSubmitRequested{CreateRef<JFMReportJob>(m_EventBus, m_SaveRequest, m_Template, *m_Prepared.plan, path), JobPriority::Normal, "jfm.report"});
    }

    void ReportPanel::finished(const JFMReportFinished& event)
    {
        if (event.request == m_SaveRequest) {
            m_SaveRequest = 0;
            m_Status = event.error.empty() ? "Saved " + utf8(event.path) + " (with assets/ and .report.json)."
                                           : "Not saved, the previous report is unchanged: " + event.error;
            if (event.error.empty() && event.output) m_Saved = event.output->instance;
            return;
        }
        if (event.request != m_PreviewRequest) return; // superseded by a newer preview
        m_PreviewRequest = 0;
        if (!event.error.empty() || !event.output) { m_PrepareError = "Preview failed: " + event.error; return; }
        releaseTextures();
        m_Preview = event.output;
        for (const auto& figure : m_Preview->figures) {
            if (figure.bgra.size() != std::size_t(figure.width) * figure.height * 4) continue;
            GLuint texture = 0;
            glGenTextures(1, &texture);
            GLint previous = 0;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, figure.width, figure.height, 0, GL_BGRA, GL_UNSIGNED_BYTE, figure.bgra.data());
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
            m_Textures[figure.path] = {texture, unsigned(figure.width), unsigned(figure.height)};
        }
    }

    void ReportPanel::RenderContent()
    {
        namespace w = sst::ui::widgets;
        const auto project = m_Store->GetActiveProjectHandle();
        const auto characteristic = m_Store->GetSelectedCharacteristicId();
        auto& answers = m_Answers[characteristic];
        const Key key{project, m_Store->GetProjectRevision(project), characteristic, answers, m_TemplatePath, stamp(m_TemplatePath)};
        if (!m_Key || !(*m_Key == key)) prepare(key);

        const std::string& measurement = m_Measurement;
        if (m_SaveFor != characteristic && !measurement.empty()) {
            m_SaveFor = characteristic;
            m_SavePath = defaultSavePath(*m_Store, project, measurement);
            m_Status.clear();
            loadSaved(answers);
        }

        if (w::BeginLabelledRow("Measurement")) {
            if (measurement.empty()) ImGui::TextDisabled("Select a measurement in the project tree.");
            else ImGui::TextUnformatted(measurement.c_str());
            w::EndLabelledRow();
        }
        w::Text("Template", &m_TemplatePath, 0, "Markdown file with {{fields}} (Mustache). Empty = built-in JFM template.");
        if (!m_TemplatePath.empty() && !std::filesystem::exists(fromUtf8(m_TemplatePath))) {
            ImGui::SameLine();
            if (ImGui::Button("Create from built-in")) {
                std::error_code ignored;
                std::filesystem::create_directories(fromUtf8(m_TemplatePath).parent_path(), ignored);
                std::ofstream(fromUtf8(m_TemplatePath), std::ios::binary) << DefaultJFMReportTemplate().text;
            }
        }
        for (const auto& question : m_Prepared.questions) {
            ImGui::PushID(question.name.c_str());
            const auto chosen = answers.find(question.name);
            std::string preview = "Choose...";
            for (const auto& [id, label] : question.options) if (chosen != answers.end() && chosen->second == id) preview = label;
            if (w::BeginCombo(question.text.c_str(), preview.c_str(), 0, question.note.empty() ? nullptr : question.note.c_str())) {
                for (const auto& [id, label] : question.options)
                    if (ImGui::Selectable(label.c_str(), chosen != answers.end() && chosen->second == id)) answers[question.name] = id;
                w::EndCombo();
            }
            if (!question.note.empty()) ImGui::TextDisabled("%s", question.note.c_str());
            ImGui::PopID();
        }
        if (m_Prepared.plan && !m_Prepared.plan->answers.empty()) {
            for (const auto& choice : m_Prepared.plan->answers)
                if (!answers.contains(choice.first)) ImGui::TextDisabled("%s: the only candidate (%s) is used.", choice.first.c_str(), choice.second.c_str());
            if (!answers.empty() && ImGui::SmallButton("Ask again")) answers.clear();
        }
        for (const auto& problem : m_Prepared.errors) {
            if (problem.line) ImGui::TextColored({1, .35f, .3f, 1}, "Template line %d: %s", problem.line, problem.message.c_str());
            else ImGui::TextColored({1, .35f, .3f, 1}, "Template: %s", problem.message.c_str());
        }
        if (!m_PrepareError.empty()) ImGui::TextColored({1, .35f, .3f, 1}, "%s", m_PrepareError.c_str());

        if (w::Text("Save to", &m_SavePath, 0, "The .md file; figures go to assets/ next to it, answers and sources to <name>.report.json."))
            loadSaved(answers);
        if (m_Saved) {
            m_SavedOutdated = sst::report::updateAvailable(*m_Saved, m_Scope);
            if (m_SavedOutdated) ImGui::TextColored({1, .75f, .2f, 1}, "Update available: the data or fit changed since this report was saved (%s).", m_Saved->generatedAt.c_str());
            else ImGui::TextDisabled("Saved report is up to date (%s).", m_Saved->generatedAt.c_str());
        }
        ImGui::BeginDisabled(!m_Prepared.plan || m_SaveRequest != 0 || m_SavePath.empty());
        if (ImGui::Button("Save .md")) submit(fromUtf8(m_SavePath));
        ImGui::EndDisabled();
        if (!m_Status.empty()) { ImGui::SameLine(); ImGui::TextWrapped("%s", m_Status.c_str()); }

        ImGui::Separator();
        if (ImGui::BeginChild("##report_preview", {0, 0}, ImGuiChildFlags_Borders)) {
            if (m_Preview && m_Prepared.plan)
                w::MarkdownView(m_Preview->markdown, [this](const std::string& href) -> std::optional<w::MarkdownImage> {
                    const auto found = m_Textures.find(href);
                    if (found == m_Textures.end()) return std::nullopt;
                    // Figures are rendered at 150 dpi; show them at about their printed size.
                    const float scale = ImGui::GetFontSize() / 13.f * 96.f / 150.f;
                    return w::MarkdownImage{ImTextureID(found->second[0]), found->second[1] * scale, found->second[2] * scale};
                });
            else if (m_PreviewRequest) ImGui::TextDisabled("Rendering preview...");
            else if (!m_Prepared.questions.empty()) ImGui::TextDisabled("Answer the question above to see the report.");
            else ImGui::TextDisabled("No report to preview.");
        }
        ImGui::EndChild();
    }
} // namespace SST::Prototypes::JFM

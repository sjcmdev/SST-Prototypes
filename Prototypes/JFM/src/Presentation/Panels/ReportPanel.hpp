#pragma once

#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/EventSystem/BusEventSystem/EventReceiver.hpp"
#include "Core/Utils/Memory.hpp"
#include "IO/JFMReport.hpp"
#include "Presentation/Panels/EditorWindow.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"

#include <map>
#include <optional>

namespace SST::Prototypes::JFM
{
    // "Report..." for the selected measurement: questions (labels left), live Markdown preview, Save .md as a host job.
    class ReportPanel final : public EditorWindow, public EventReceiver
    {
    public:
        ReportPanel(Ref<JFMWorkspaceStore> store, Ref<EventBus> eventBus);
        ~ReportPanel() override;

        void RenderContent() override;

    private:
        struct Key
        {
            ProjectHandle project = InvalidProjectHandle;
            std::uint64_t revision = 0;
            CharacteristicId characteristic = InvalidCharacteristicId;
            sst::report::Answers answers;
            std::string templatePath;
            std::int64_t templateStamp = 0;
            bool operator==(const Key&) const = default;
        };
        void prepare(const Key& key);
        void submit(const std::filesystem::path& path);
        void finished(const JFMReportFinished& event);
        void releaseTextures();
        void loadSaved(sst::report::Answers& answers);

        Ref<JFMWorkspaceStore> m_Store;
        Ref<EventBus> m_EventBus;
        // View state only; answers are replayed from <report>.report.json when a report is saved again.
        std::map<CharacteristicId, sst::report::Answers> m_Answers;
        std::string m_TemplatePath, m_SavePath, m_Status, m_Measurement;
        CharacteristicId m_SaveFor = InvalidCharacteristicId;
        std::optional<sst::report::Instance> m_Saved; // <save path>.report.json, if one exists
        bool m_SavedOutdated = false;
        std::optional<Key> m_Key;
        sst::report::Template m_Template;
        sst::report::Scope m_Scope;
        sst::report::Prepared m_Prepared;
        std::string m_PrepareError;
        std::uint64_t m_NextRequest = 1, m_PreviewRequest = 0, m_SaveRequest = 0;
        std::shared_ptr<const JFMReportOutput> m_Preview;
        std::map<std::string, std::array<unsigned, 3>> m_Textures; // figure path -> {GL texture, width, height}
    };
} // namespace SST::Prototypes::JFM

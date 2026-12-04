#pragma once
#include "IO/JFMCampaignJobs.hpp"
#include "App/JFMUserSettings.hpp"
#include "Presentation/Panels/EditorWindow.hpp"
#include <unordered_set>

namespace SST::Prototypes::JFM {
class CampaignPanel final:public EditorWindow {
public:
    CampaignPanel(Ref<JFMWorkspaceStore> store,Ref<JFMUserSettingsStore> settings,WeakRef<CommandRegistry> commands);
    void RenderContent() override;
private:
    Ref<JFMCampaignResponse> Execute(JFMCampaignRequest request);
    Ref<JFMWorkspaceStore> m_Store;
    Ref<JFMUserSettingsStore> m_Settings;
    WeakRef<CommandRegistry> m_Commands;
    Ref<const JFMCampaign> m_Preview;
    ProjectHandle m_Project=InvalidProjectHandle;
    std::unordered_set<std::string> m_SelectedCells,m_SelectedRuns;
    std::vector<float> m_Noise{1.f};
    std::vector<int> m_Counts{512},m_Seeds{42};
    std::array<bool,10> m_Models{false,false,false,true,false,false,false,false,false,false};
    bool m_SummaryOnly=false,m_NoiseSensitivity=false;
    int m_ChunkSize=256,m_DiskBudgetMiB=1024;
    int m_Backend=0;
    char m_Name[128]="Campaign";
    std::string m_Status;
};
}

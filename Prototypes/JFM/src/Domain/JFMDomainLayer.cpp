#include "Core/dspch.hpp"

#include "Domain/JFMDomainLayer.hpp"
#include "App/JFMModelDocument.hpp"

#include "Core/Logging/Logger.hpp"

namespace SST::Prototypes::JFM
{
	JFMDomainLayer::JFMDomainLayer(Ref<JFMWorkspaceStore> store, Ref<EventBus> bus, Ref<JFMModelDocuments> models)
		: Layer("JFMDomain"), m_Store(std::move(store)), m_Models(std::move(models)), m_Bus(std::move(bus))
	{
	}

	void JFMDomainLayer::OnAttach()
	{
		const JFMProject snapshot = m_Store != nullptr ? m_Store->GetProjectSnapshot() : JFMProject{};
		DS_LOG_INFO("JFM domain layer attached: project={}", snapshot.name);
	}
    void JFMDomainLayer::OnUpdate(float deltaTime) {
        if(m_Models)m_Models->OnUpdate(deltaTime);
        m_Elapsed+=deltaTime;
        if (m_Elapsed<0.25f || !m_Store || !m_Bus) return;
        m_Elapsed=0;
        for (const auto& document:m_Store->GetProjects()) {
            const auto project=m_Store->GetProjectSnapshot(document.handle);
            const auto setting=project.metadata.find("auto_refresh");
            if (setting==project.metadata.end() || setting->second!="true") { m_Watches.erase(document.handle); continue; }
            auto& watches=m_Watches[document.handle];
            std::vector<CharacteristicId> changed;
            std::unordered_map<std::string,bool> ready;
            for (const auto& info:project.characteristics) {
                if (info.sourcePath.Empty()) continue;
                const auto path=info.sourcePath.Utf8();
                if (!ready.contains(path)) ready[path]=watches[path].Poll(info.sourcePath,JFMFileDebounce::Clock::now());
                if (ready[path]) changed.push_back(info.id);
            }
            if (!changed.empty()) { RefreshRequested event; event.project=document.handle; event.ids=std::move(changed); m_Bus->Queue(std::move(event)); }
        }
    }
} // namespace SST::Prototypes::JFM

#pragma once

#include "Core/Layer.hpp"
#include "Core/Utils/Memory.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"
#include "IO/JFMRefresh.hpp"

namespace SST::Prototypes::JFM
{
    class JFMModelDocuments;
	class JFMDomainLayer final : public Layer
	{
	public:
		explicit JFMDomainLayer(Ref<JFMWorkspaceStore> store, Ref<EventBus> bus = {}, Ref<JFMModelDocuments> models = {});

		void OnAttach() override;
        void OnUpdate(float deltaTime) override;

	private:
		Ref<JFMWorkspaceStore> m_Store;
        Ref<JFMModelDocuments> m_Models;
        Ref<EventBus> m_Bus;
        float m_Elapsed = 0;
        std::unordered_map<ProjectHandle,std::unordered_map<std::string,JFMFileDebounce>> m_Watches;
	};
} // namespace SST::Prototypes::JFM

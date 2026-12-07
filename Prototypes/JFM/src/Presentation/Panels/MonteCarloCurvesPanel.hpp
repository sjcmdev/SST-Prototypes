#pragma once

#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/EventSystem/BusEventSystem/EventReceiver.hpp"
#include "Events/JFMEvents.hpp"
#include "Presentation/Panels/EditorWindow.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"
#include "Presentation/JFMPlotDocument.hpp"
#include "sst/plotlab/host/NativeGraph.hpp"
#include "sst/plotlab/host/NativeGraphJson.hpp"
#include "Presentation/JFMPlotSessionJson.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace SST::Prototypes::JFM
{
    struct JFMMonteCarloCurveOptions {
        bool showIdeal = true, showNoisy = true, showFitted = true, showRejected = false;
        bool semiLog = false, singleIteration = false;
        int iteration = 0;
        NLOHMANN_DEFINE_TYPE_INTRUSIVE(JFMMonteCarloCurveOptions, showIdeal, showNoisy, showFitted, showRejected, semiLog, singleIteration, iteration)
    };
    struct JFMMonteCarloCurveCache {
        std::weak_ptr<const JFMMonteCarloResult> result;
        std::string model;double temperatureK=0;int iteration=-1;
        std::vector<std::vector<double>> fitted,noisy;
    };
    std::shared_ptr<sst::plotlab::GraphSnapshot> JFMMonteCarloCurvesSnapshot(const JFMMonteCarloResult&,
        const JFMCharacteristicInfo&, const JFMMonteCarloCurveOptions&, std::array<double,2>, std::size_t maxSamples=0);
    void PopulateJFMMonteCarloCurves(JFMPlotDocument&, const Ref<const JFMMonteCarloResult>&,
        const JFMCharacteristicInfo&, const JFMMonteCarloCurveOptions&, JFMMonteCarloCurveCache&);
	class MonteCarloCurvesPanel final : public EditorWindow, public EventReceiver
	{
	public:
		MonteCarloCurvesPanel(Ref<JFMWorkspaceStore> store, Ref<EventBus> eventBus, std::string title = "MC Curves", bool visibleByDefault = false);

		[[nodiscard]] WindowDuplicate Duplicate() const override;
		void RenderContent() override;
        int WindowFlags() const override;

	private:
        bool ProjectViewOnly() const override { return true; }
        bool ClearProjectViewSettings() override;
        std::any CaptureViewState() const override;
        bool RestoreViewState(const std::any&) override;
        std::string EncodeViewState(const std::any&) const override;
        std::any DecodeViewState(const std::string&) const override;
        struct ViewState {
            JFMMonteCarloCurveOptions options;
            std::vector<CharacteristicId> characteristics;
            std::map<CharacteristicId,NativeGraphState> views;
            Ref<JFMPlotDocument> exportDocument;
            NLOHMANN_DEFINE_TYPE_INTRUSIVE(ViewState, options, characteristics, views, exportDocument)
        };
        Ref<int> m_Lifetime = CreateRef<int>(0);
        std::map<ProjectHandle,std::uint64_t> m_PlotGeneration;
        Ref<JFMPlotDocument> ExportDocument(ProjectHandle) const;
		void AddPlot(JFMCharacteristicRef ref);

		Ref<JFMWorkspaceStore> m_Store;
		Ref<EventBus> m_EventBus;
		std::vector<JFMCharacteristicRef> m_Plots;
        std::map<std::pair<ProjectHandle,CharacteristicId>,JFMMonteCarloCurveCache> m_Caches;
        mutable std::map<ProjectHandle,JFMMonteCarloCurveOptions> m_Options;
        std::map<std::pair<ProjectHandle,CharacteristicId>, NativeGraphState> m_Views;
        mutable std::map<ProjectHandle, Ref<JFMPlotDocument>> m_ExportDocuments;
	};
} // namespace SST::Prototypes::JFM

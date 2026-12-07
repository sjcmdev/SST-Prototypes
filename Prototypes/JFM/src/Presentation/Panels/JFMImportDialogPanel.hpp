#pragma once
#include "Core/IO/ImportPreview.hpp"
#include "Presentation/Panels/HostedWindows.hpp"
#include <sst/ui/Plot/RangeSelector.hpp>

#include <array>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/EventSystem/BusEventSystem/EventReceiver.hpp"
#include "Core/Utils/Memory.hpp"
#include "Core/Utils/Path.hpp"
#include "App/JFMUserSettings.hpp"
#include "Events/JFMEvents.hpp"
#include "Presentation/Panels/IPanel.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"
#include "Presentation/JFMPlotDocument.hpp"
#include "sst/plotlab/host/NativeGraph.hpp"

namespace SST
{
	class CommandRegistry;
	class UndoStack;
}

namespace SST::Prototypes::JFM
{
	struct ImportPreviewCompleted;
	struct ImportPreviewFailed;
	struct ImportCompleted;
	struct ImportFailed;
	struct JFMImportPreviewItem;
	struct JFMImportPreviewPayload;
    struct JFMReimportPlan;
    class JFMReimportJob;

	struct JFMImportDialogRequest
	{
		std::vector<Path> paths;
		std::string targetSeriesId;
		bool recursive = false;
		ProjectHandle project = InvalidProjectHandle;
		std::string targetGroupId;
		JFMImportPlacement placement = JFMImportPlacement::NewSeries;
        std::vector<CharacteristicId> reimportIds;
	};

	class JFMImportDialogState
	{
	public:
		void Open(JFMImportDialogRequest request) { std::scoped_lock lock(m_Mutex); m_Request=std::move(request); }
		[[nodiscard]] std::optional<JFMImportDialogRequest> ConsumeOpenRequest();

	private:
		std::mutex m_Mutex;
		std::optional<JFMImportDialogRequest> m_Request;
	};

	class JFMImportDialogPanel final : public IPanel, public EventReceiver
	{
	public:
		JFMImportDialogPanel(
			Ref<EventBus> eventBus,
			Ref<JFMWorkspaceStore> store,
			Ref<JFMImportDialogState> state,
			Ref<JFMUserSettingsStore> settings,
			WeakRef<CommandRegistry> commandRegistry,
			WeakRef<UndoStack> undoStack);

		[[nodiscard]] Ref<IPanel> Clone() const override;
		void Render() override;

	private:
#ifdef SST_GUI_TESTS
        friend struct JFMPlotSessionTestAccess;
#endif
        HostedWindows m_Windows;
		struct VariableRuleDraft
		{
			std::array<char, 32> name = {};
			int source = 0;
			int tokenIndex = -1;
			int substringStart = 0;
			int substringLength = -1;
		};

		struct StagedSeries
		{
			std::string targetSeriesId;
			std::vector<std::string> groupPath;
			std::string seriesName;
			std::vector<CharacteristicId> characteristicIds;
		};

		void loadRequest(JFMImportDialogRequest request);
        void requestReimport();
        void renderReimport();
		void requestPreview();
		void handleImportCompleted(const ImportCompleted &event);
		void handleImportFailed(const ImportFailed &event);
		void handlePreviewCompleted(const ImportPreviewCompleted &event);
		void handlePreviewFailed(const ImportPreviewFailed &event);
		void resetStaging();
		void submitStagingImport(bool selectFitTabAfterImport);
		void buildStagingProject();
		[[nodiscard]] std::vector<ImportCompleted> buildApplyBatchesFromStaging() const;
		void refreshPreviewFiles();
		void applyPreviewFolderFilter();
		void renderCustomVariables();
		void renderVariablePreviewTable() const;
		void renderPreviewPlot(const char *plotId, float plotHeight) const;
        void bindPublicationExport(const char*, NativeSnapshotSource) const;
		void renderPreviewWindow();
		void renderAnalysisTab(bool fitMode);
		void renderAnalysisTree(const JFMProject &project);
		void renderAnalysisGroup(const JFMProject &project, const JFMGroup &group, const std::vector<CharacteristicId> &visibleIds);
		void renderAnalysisSeries(const JFMSeries &series, const std::vector<CharacteristicId> &visibleIds);
		void handleAnalysisKeyboard(const JFMProject &project, const std::vector<CharacteristicId> &visibleIds, CharacteristicId active);
		void selectAnalysisIds(std::vector<CharacteristicId> ids, CharacteristicId primary, std::string seriesId = {});
		void selectAnalysisCharacteristic(const JFMSeries &series, CharacteristicId id, const std::vector<CharacteristicId> &visibleIds);
		void renderAnalysisPlot(ProjectHandle project, const std::vector<CharacteristicId> &ids, CharacteristicId active, bool showFit);
		void renderParameterTable(ProjectHandle project, CharacteristicId active);
		void renderFitMonteCarloResults(ProjectHandle project, CharacteristicId active, const std::vector<CharacteristicId> &selectedIds);
		void requestPrefit(ProjectHandle project, std::vector<CharacteristicId> ids) const;
		void requestFit(ProjectHandle project, std::vector<CharacteristicId> ids) const;
		void finishRangeUndoGroup(bool cancel = false);
		[[nodiscard]] JFMImportOptions buildOptions() const;
		[[nodiscard]] std::vector<JFMNameVariableRule> buildVariableRules() const;
		[[nodiscard]] std::string previewName() const;
		[[nodiscard]] std::string previewShortName() const;
		[[nodiscard]] Path selectedPreviewPath() const;
		[[nodiscard]] std::vector<Path> selectedPreviewPaths() const;
		[[nodiscard]] const JFMImportPreviewItem *previewItem(const Path &path) const;

	private:
		Ref<EventBus> m_EventBus;
		Ref<JFMWorkspaceStore> m_Store;
		Ref<JFMImportDialogState> m_State;
        Ref<JFMPlotDocument> m_ExportDocument = CreateRef<JFMPlotDocument>();
        mutable std::map<std::string, NativeGraphState> m_ExportViews;
		Ref<JFMUserSettingsStore> m_Settings;
		WeakRef<CommandRegistry> m_CommandRegistry;
		WeakRef<UndoStack> m_UndoStack;
		JFMImportDialogRequest m_Request;
        Ref<JFMReimportJob> m_ReimportJob;
        Ref<const JFMReimportPlan> m_ReimportPlan;
        bool m_ReimportOpen=false,m_ReimportReplaceLocal=false,m_ReimportAcceptGrid=false;
        std::string m_ReimportError;
		bool m_Open = false;
		bool m_PreviewOpen = false;
		bool m_PlotAfterImport = true;
		bool m_ImportSubmitted = false;
        bool m_StagingFailed = false;
		bool m_SelectImportTab = false;
		bool m_SelectAnalysisTab = false;
		bool m_SelectFitTab = false;
		bool m_PrepareTargetFitTab = false;
		bool m_ShowOnlyActive = false;
		bool m_DataAddedToProject = false;
		bool m_AnalysisAutoFit = true;
		bool m_AnalysisShowLegend = false;
		bool m_AnalysisShowCurves = true;
		bool m_AnalysisShowPrefitCurves = true;
		bool m_AnalysisShowFitCurves = true;
		int m_AnalysisScale = 0;
		int m_AnalysisTreeOpenRequest = 0;
		float m_AnalysisFitPadding = 0.08f;
		std::string m_AnalysisOnlySeriesId;
		JFMOperationId m_NextImportOperation = 1;
		JFMOperationId m_ImportOperation = InvalidJFMOperationId;
		ProjectHandle m_StagingProject = InvalidProjectHandle;
		ProjectHandle m_AutoDetectAppliedFor = InvalidProjectHandle;
		CharacteristicId m_RangeCharacteristic = InvalidCharacteristicId;
		double m_RangeLower = 0.0;
		double m_RangeUpper = 0.0;
		bool m_RangeInitialized = false;
		bool m_RangeUndoGroupOpen = false;
		sst::ui::plot::RangeSelectorState m_RangeInteraction;
		std::optional<sst::plotlab::ImportRecipe> m_MeasurementProfile;
        std::map<std::string,sst::plotlab::ImportRecipe> m_ImportProfiles;
        std::string m_SelectedImportProfile,m_ProfileMessage;
		int m_Parser = 0;
		int m_DecimalSeparator = 0;
		int m_TemperatureExtraction = 0;
        int m_SeriesLayout = 0; bool m_SplitForwardReverse = true;
        std::unordered_map<std::string,double> m_SeriesTemperaturesK;
		int m_PreviewFileIndex = 0;
		int m_PreviewScale = 0;
		int m_PreviewFolderIndex = 0;
		PreviewGeneration m_PreviewGeneration;
		bool m_PreviewLoading = false;
		std::string m_PreviewError;
		std::optional<JFMImportOptions> m_LastPreviewOptions;
		Ref<const JFMImportPreviewPayload> m_PreviewPayload;
		std::vector<ImportCompleted> m_StagedImportBatches;
		std::vector<StagedSeries> m_StagedSeries;
		std::vector<Path> m_AllPreviewFiles;
		std::vector<Path> m_PreviewFiles;
		std::vector<std::string> m_PreviewFolders;
		std::vector<std::string> m_PreviewFolderLabels;
		std::vector<int> m_SelectedPreviewFileIndices;
		std::vector<VariableRuleDraft> m_CustomVariables;
		std::array<char, 160> m_NamePattern = {};
		std::array<char, 160> m_ShortNamePattern = {};
		std::array<char, 32> m_VariableDelimiter = {};
		std::array<char, 32> m_Delimiter = {};
		std::array<char, 320> m_CustomScriptPath = {};
	};
} // namespace SST::Prototypes::JFM

#pragma once
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/IO/ImportPreview.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include "Core/Layer.hpp"
#include "Core/Undo/UndoStack.hpp"
#include "Domain/Analysis.hpp"
#include "IO/ProjectFiles.hpp"
#include <map>
#include <mutex>

namespace SST::Prototypes::SunsVocLab {
	enum class Operation { Analyze, Preview, Open, Save, Export, ExportCurve };
	struct Request {
		Operation operation = Operation::Analyze;
		std::vector<Path> paths;
		std::string sample;
		bool csv = false;
		std::string measurement;
	};
	struct Edit {
		std::shared_ptr<const Project> project;
		std::uint64_t gesture = 0;
	};
	struct PlotChange {
		std::string id;
		PlotSettings before, after;
		std::uint64_t gesture = 0;
	};
	struct Published {
		std::shared_ptr<const Result> result;
		std::string error;
		std::uint64_t revision = 0;
		ErrorCode code = ErrorCode::FitFailed;
	};
	class Work final : public IJob {
	public:
		Request request;
		std::shared_ptr<const Project> project;
		std::map<std::string, Published> results;
		std::vector<ImportPreviewItem<Data>> preview;
		ProjectFile file;
		bool committed = false;
		std::string GetName() const override
		{
			return "SunsVocLab";
		}
		std::string GetType() const override
		{
			return "sunsvoc.operation";
		}
		void Execute(JobContext &) override;
		std::vector<std::pair<std::string, Published>> TakeCompleted();

	private:
		std::mutex mutex;
		std::vector<std::pair<std::string, Published>> completed;
	};
	class Workflow final : public Layer {
	public:
		Workflow(Ref<JobSystem>, Ref<CommandRegistry>, Ref<UndoStack>);
		void RegisterCommands();
		void Apply(std::shared_ptr<const Project>);
		void Run(Request);
		void AcceptPreview(const std::vector<bool> &enabled);
		void ChangeInputs(const std::string &, const Inputs &, std::uint64_t gesture = 0, bool wholeSample = false);
		void ChangePlot(PlotChange);
		void Select(const std::string &);
		void OnUpdate(float) override;
		void Dispatch(Request);
		std::vector<SummaryRow> Summary() const;
		std::shared_ptr<const Project> project = std::make_shared<Project>();
		Ref<JobSystem> jobs;
		Ref<CommandRegistry> commands;
		Ref<UndoStack> undo;
		JobId active = 0;
		std::uint64_t revision = 0;
		std::uint64_t documentVersion = 0;
		bool dirty = false, live = true;
		Path path;
		std::string status, selectedSample;
		std::map<std::string, Published> results;
		std::vector<ImportPreviewItem<Data>> preview;
		std::map<std::string, PlotSettings> plots;
		std::map<std::string, ColumnMap> profiles; // remembered column mapping per import profile ("numeric-3")
		std::function<std::string()> captureLayout;
		std::function<void(const std::string &)> restoreLayout;

	private:
		void PublishCompleted();
		Ref<Work> pending;
		std::uint64_t pendingRevision = 0;
		std::uint64_t pendingDocumentVersion = 0;
		bool recalculate = false;
		float debounce = 0;
	};
	std::shared_ptr<const Result> analyzeHeadless(std::shared_ptr<const Data>, const Inputs &);
} // namespace SST::Prototypes::SunsVocLab

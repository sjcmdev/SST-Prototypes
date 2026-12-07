#include "IO/Workflow.hpp"
#include <chrono>
#include <filesystem>
#include <thread>

namespace SST::Prototypes::SunsVocLab {
	namespace {
		class PlotCommand final : public ICommand {
			Workflow *workflow;
			PlotChange change;

		public:
			PlotCommand(Workflow *w, PlotChange c) : workflow(w), change(std::move(c)) {}
			SST::Result<void> Execute(CommandContext &) override
			{
				workflow->plots[change.id] = change.after;
				workflow->dirty = true;
				++workflow->documentVersion;
				return {};
			}
			SST::Result<void> Undo(CommandContext &) override
			{
				workflow->plots[change.id] = change.before;
				workflow->dirty = true;
				++workflow->documentVersion;
				return {};
			}
			SST::Result<void> Redo(CommandContext &c) override
			{
				return Execute(c);
			}
			std::string Description() const override
			{
				return "Edit Suns-Voc plot";
			}
			bool IsUndoable() const noexcept override
			{
				return true;
			}
			bool CanMerge(const ICommand &next) const noexcept override
			{
				auto p = dynamic_cast<const PlotCommand *>(&next);
				return p && p->workflow == workflow && p->change.id == change.id && change.gesture &&
				       p->change.gesture == change.gesture;
			}
			SST::Result<void> Merge(Unique<ICommand> next) override
			{
				change.after = std::move(static_cast<PlotCommand &>(*next).change.after);
				return {};
			}
		};
		class EditCommand final : public ICommand {
			Workflow *workflow;
			std::shared_ptr<const Project> before, after;
			std::uint64_t gesture;

		public:
			EditCommand(Workflow *w, Edit e)
			    : workflow(w), before(w->project), after(std::move(e.project)), gesture(e.gesture)
			{}
			SST::Result<void> Execute(CommandContext &) override
			{
				workflow->Apply(after);
				return {};
			}
			SST::Result<void> Undo(CommandContext &) override
			{
				workflow->Apply(before);
				return {};
			}
			SST::Result<void> Redo(CommandContext &c) override
			{
				return Execute(c);
			}
			std::string Description() const override
			{
				return "Edit Suns-Voc project";
			}
			bool IsUndoable() const noexcept override
			{
				return true;
			}
			bool CanMerge(const ICommand &next) const noexcept override
			{
				auto n = dynamic_cast<const EditCommand *>(&next);
				return n && n->workflow == workflow && gesture && gesture == n->gesture;
			}
			SST::Result<void> Merge(Unique<ICommand> next) override
			{
				after = std::move(static_cast<EditCommand &>(*next).after);
				return {};
			}
		};
		class RunCommand final : public ICommand {
			Workflow *workflow;
			Request request;

		public:
			RunCommand(Workflow *w, Request r) : workflow(w), request(std::move(r)) {}
			SST::Result<void> Execute(CommandContext &) override
			{
				try {
					workflow->Dispatch(request);
					return {};
				} catch (const std::exception &e) {
					return StructuredError{ErrorCategory::Validation,
					                       Severity::Error,
					                       e.what(),
					                       e.what(),
					                       "Check the request paths and inputs",
					                       "SunsVocLab",
					                       "sunsvoc.invalid_request"};
				}
			}
			std::string Description() const override
			{
				return "Suns-Voc operation";
			}
		};
	} // namespace
	std::vector<std::pair<std::string, Published>> Work::TakeCompleted()
	{
		std::scoped_lock lock(mutex);
		return std::exchange(completed, {});
	}
	void Work::Execute(JobContext &ctx)
	{
		ctx.ThrowIfCancellationRequested();
		if (request.operation == Operation::Preview) {
			auto sources = CollectSources(request.paths, true, [](const Path &p) {
				return p.Native().extension().empty() || p.Native().extension() == ".tsv" ||
				       p.Native().extension() == ".txt" || p.Native().extension() == ".dat";
			});
			preview = PreviewSources<Data>(ctx, sources, [](const ImportSource &s) -> SST::Result<Data> {
				try {
					if (isLabDat(s.path.Utf8()))
						return importLabDat(s.path.Utf8());
					return importSinton(s.path.Utf8());
				} catch (const AnalysisError &e) {
					if (e.code != ErrorCode::InvalidFormat)
						throw;
					return importNumeric(s.path.Utf8()); // no Sinton headers: headerless numeric table
				}
			});
			return;
		}
		if (request.operation == Operation::Open) {
			file = loadProject(request.paths.at(0));
			return;
		}
		if (request.operation == Operation::Save) {
			saveProject(request.paths.at(0), file);
			committed = true;
			return;
		}
		if (request.operation == Operation::Export) {
			std::vector<SummaryRow> rows;
			for (auto &m : project->measurements) {
				auto it = results.find(m.id);
				rows.push_back({m.id, m.sample, m.name, it == results.end() ? "Not analyzed" : it->second.error,
				                it == results.end() ? nullptr : it->second.result, m.data});
			}
			exportSummary(request.paths.at(0), rows, request.csv ? ',' : '\t');
			committed = true;
			return;
		}
		if (request.operation == Operation::ExportCurve) {
			auto m = std::find_if(project->measurements.begin(), project->measurements.end(),
			                      [&](auto &m) { return m.id == request.measurement; });
			auto r = results.find(request.measurement);
			if (m == project->measurements.end() || r == results.end() || !r->second.result)
				throw std::invalid_argument("Select an analyzed measurement before exporting curves");
			exportCurve(request.paths.at(0), *m->data, *r->second.result);
			committed = true;
			return;
		}
		ctx.SetStage("Analyze measurements");
		ctx.SetProgress(0, float(project->measurements.size()));
		int done = 0;
		for (auto &m : project->measurements) {
			ctx.ThrowIfCancellationRequested();
			if (!request.sample.empty() && m.sample != request.sample)
				continue;
			Published p;
			try {
				p.result = std::make_shared<const Result>(analyze(*m.data, m.inputs));
				p.error = p.result->status;
			} catch (const AnalysisError &e) {
				p.error = e.what();
				p.code = e.code;
			} catch (const std::exception &e) {
				p.error = e.what();
			}
			{
				std::scoped_lock lock(mutex);
				completed.emplace_back(m.id, std::move(p));
			}
			ctx.SetMessage(m.name);
			ctx.SetProgress(float(++done), float(project->measurements.size()));
		}
	}
	Workflow::Workflow(Ref<JobSystem> j, Ref<CommandRegistry> c, Ref<UndoStack> u)
	    : Layer("SunsVocLabWorkflow"), jobs(std::move(j)), commands(std::move(c)), undo(std::move(u))
	{}
	void Workflow::RegisterCommands()
	{
		auto e = commands->Register({CommandID{"sunsvoc.edit"}, "Edit Suns-Voc project", "SunsVocLab"},
		                            [this](CommandContext &c) -> Unique<ICommand> {
			                            auto *e = c.TryGet<Edit>("edit");
			                            if (!e || !e->project)
				                            return {};
			                            return CreateUnique<EditCommand>(this, *e);
		                            });
		auto r = commands->Register({CommandID{"sunsvoc.run"}, "Analyze / import / save Suns-Voc", "SunsVocLab"},
		                            [this](CommandContext &c) -> Unique<ICommand> {
			                            auto *r = c.TryGet<Request>("request");
			                            if (!r)
				                            return {};
			                            return CreateUnique<RunCommand>(this, *r);
		                            });
		if (!e || !r)
			throw std::runtime_error("Cannot register SunsVocLab commands");
		auto p = commands->Register({CommandID{"sunsvoc.plot"}, "Edit Suns-Voc plot", "SunsVocLab"},
		                            [this](CommandContext &c) -> Unique<ICommand> {
			                            auto *p = c.TryGet<PlotChange>("plot");
			                            return p ? CreateUnique<PlotCommand>(this, *p) : Unique<ICommand>{};
		                            });
		if (!p)
			throw std::runtime_error("Cannot register plot command");
	}
	void Workflow::Apply(std::shared_ptr<const Project> next)
	{
		for (auto &m : next->measurements) {
			auto old = std::find_if(project->measurements.begin(), project->measurements.end(),
			                        [&](auto &p) { return p.id == m.id; });
			if (old == project->measurements.end() || old->data != m.data)
				results.erase(m.id);
		}
		project = std::move(next);
		Select(project->selected);
		++revision;
		++documentVersion;
		dirty = true;
		recalculate = true;
		debounce = .15f;
		if (active && pending && pending->request.operation == Operation::Analyze)
			(void)jobs->RequestCancel(active);
	}
	void Workflow::Run(Request r)
	{
		CommandContext c;
		c.Set("request", std::move(r));
		auto ok = commands->Execute(CommandID{"sunsvoc.run"}, std::move(c));
		if (!ok)
			status = ok.Error().userMessage;
	}
	void Workflow::ChangePlot(PlotChange p)
	{
		CommandContext c;
		c.Set("plot", std::move(p));
		auto ok = commands->Execute(CommandID{"sunsvoc.plot"}, std::move(c));
		if (!ok)
			status = ok.Error().userMessage;
	}
	void Workflow::Dispatch(Request r)
	{
		if (active) {
			status = "Wait for the current operation, or cancel it";
			return;
		}
		if (r.operation != Operation::Analyze && r.paths.empty())
			throw std::invalid_argument("Operation requires a path");
		if (r.operation == Operation::Analyze && !r.sample.empty() &&
		    std::none_of(project->samples.begin(), project->samples.end(), [&](auto &s) { return s.id == r.sample; }))
			throw AnalysisError(ErrorCode::InvalidInput, "Unknown sample ID");
		if (r.operation == Operation::Open && dirty) {
			status = "Save changes before opening another project";
			return;
		}
		pending = CreateRef<Work>();
		pending->request = std::move(r);
		pending->project = project;
		pendingRevision = revision;
		pendingDocumentVersion = documentVersion;
		if (pending->request.operation == Operation::Save) {
			pending->file = {*project, captureLayout ? captureLayout() : std::string{}, plots};
			pending->file.profiles = profiles;
			for (auto &[id, p] : results)
				pending->file.results[id] = {p.result, p.error, p.revision != revision};
		}
		if (pending->request.operation == Operation::Export || pending->request.operation == Operation::ExportCurve) {
			pending->results = results;
			for (auto &[id, p] : pending->results)
				if (p.revision != revision)
					p.error = "Stale: " + p.error;
		}
		active = jobs->Submit(pending);
		if (!active) {
			pending.reset();
			throw std::runtime_error("SunsVocLab job submission failed");
		}
		status = "Running";
	}
	void Workflow::AcceptPreview(const std::vector<bool> &enabled)
	{
		auto next = std::make_shared<Project>(*project);
		bool added = false;
		for (size_t i = 0; i < preview.size(); ++i)
			if (i < enabled.size() && enabled[i] && preview[i].value) {
				auto source = preview[i].source.path.Native();
				std::string sample = Path::FromResolved(source.parent_path().filename()).Utf8();
				if (preview[i].value->labFormat && !preview[i].value->sampleName.empty())
					sample = preview[i].value->sampleName;
				if (sample.empty())
					sample = "Imported";
				auto s = std::find_if(next->samples.begin(), next->samples.end(),
				                      [&](const auto &a) { return a.name == sample; });
				if (s == next->samples.end()) {
					next->samples.push_back({"s" + std::to_string(next->samples.size() + 1), sample, {}});
					s = std::prev(next->samples.end());
				}
				std::string id = "m" + std::to_string(next->measurements.size() + 1);
				Inputs inputs = s->metadata;
				const Data &raw = *preview[i].value;
				if (raw.headerless) {
					profiles[profileKey(raw)] = raw.map;
					if (std::isfinite(raw.suggestedT_K) && raw.applySuggestedT)
						inputs.temperature_K = raw.suggestedT_K;
					if (raw.map.area_cm2 > 0 && !(inputs.area_cm2 > 0))
						inputs.area_cm2 = raw.map.area_cm2;
					if (raw.labFormat) { // metadata edited in the preview wins; select all points above the threshold
						if (raw.suggestedArea_cm2 > 0)
							inputs.area_cm2 = raw.suggestedArea_cm2;
						inputs.use_threshold = true;
						inputs.suns_threshold = raw.threshold_suns;
					}
				}
				next->measurements.push_back({id, Path::FromResolved(source.filename()).Utf8(), s->id,
				                              std::make_shared<const Data>(std::move(*preview[i].value)), inputs});
				next->selected = id;
				added = true;
			}
		if (!added) {
			preview.clear();
			return;
		}
		CommandContext c;
		c.Set("edit", Edit{next});
		(void)commands->Execute(CommandID{"sunsvoc.edit"}, std::move(c));
		preview.clear();
	}
	void Workflow::ChangeInputs(const std::string &id, const Inputs &in, std::uint64_t gesture, bool wholeSample)
	{
		validate(in);
		auto next = std::make_shared<Project>(*project);
		auto selected =
		    std::find_if(next->measurements.begin(), next->measurements.end(), [&](auto &m) { return m.id == id; });
		if (selected == next->measurements.end())
			throw AnalysisError(ErrorCode::InvalidInput, "Unknown measurement ID");
		std::string sample = selected->sample;
		for (auto &m : next->measurements)
			if (m.id == id || (wholeSample && m.sample == sample))
				m.inputs = in;
		if (wholeSample)
			for (auto &s : next->samples)
				if (s.id == sample)
					s.metadata = in;
		CommandContext c;
		c.Set("edit", Edit{next, gesture});
		(void)commands->Execute(CommandID{"sunsvoc.edit"}, std::move(c));
	}
	void Workflow::Select(const std::string &id)
	{
		auto m = std::find_if(project->measurements.begin(), project->measurements.end(),
		                      [&](auto &m) { return m.id == id; });
		if (m == project->measurements.end())
			return;
		selectedSample = m->sample;
		if (project->selected == id)
			return;
		auto next = std::make_shared<Project>(*project);
		next->selected = id;
		project = std::move(next);
		++documentVersion;
		dirty = true;
	}
	void Workflow::PublishCompleted()
	{
		if (pendingRevision != revision)
			return;
		for (auto &[id, p] : pending->TakeCompleted()) {
			auto previous = results.find(id);
			p.revision = revision;
			if (!p.result && previous != results.end() && previous->second.result) {
				p.result = previous->second.result;
				p.revision = previous->second.revision;
			}
			results[id] = std::move(p);
			++documentVersion;
			dirty = true;
		}
	}
	void Workflow::OnUpdate(float dt)
	{
		debounce -= dt;
		if (active) {
			PublishCompleted();
			auto snap = jobs->GetJob(active);
			if (!snap) {
				status = "Job removed before completion";
				pending.reset();
				active = 0;
				return;
			}
			if (snap->status == JobStatus::Queued || snap->status == JobStatus::Running)
				return;
			PublishCompleted();
			if (snap->status == JobStatus::Completed || pending->committed) {
				status = "Completed";
				switch (pending->request.operation) {
					case Operation::Preview:
						preview = std::move(pending->preview);
						break;
					case Operation::Open:
						if (pendingRevision == revision) {
							project = std::make_shared<const Project>(std::move(pending->file.project));
							Select(project->selected);
							plots = std::move(pending->file.plots);
							profiles = std::move(pending->file.profiles);
							path = pending->request.paths.at(0);
							++revision;
							++documentVersion;
							dirty = false;
							undo->Clear();
							results.clear();
							for (auto &[id, s] : pending->file.results)
								results[id] = {s.result, s.status, s.stale ? revision - 1 : revision};
							recalculate = true;
							if (restoreLayout && !pending->file.layout.empty())
								try {
									restoreLayout(pending->file.layout);
								} catch (const std::exception &e) {
									status = e.what();
								}
						}
						break;
					case Operation::Save:
						path = pending->request.paths.at(0);
						if (documentVersion == pendingDocumentVersion) {
							dirty = false;
							undo->MarkClean();
						}
						break;
					default:
						break;
				}
			} else
				status =
				    snap->status == JobStatus::Cancelled ? "Cancelled; completed rows retained" : snap->errorMessage;
			pending.reset();
			active = 0;
		}
		if (live && recalculate && debounce <= 0 && !project->measurements.empty()) {
			recalculate = false;
			Run({Operation::Analyze});
		}
	}
	std::vector<SummaryRow> Workflow::Summary() const
	{
		std::vector<SummaryRow> rows;
		for (auto &m : project->measurements) {
			auto it = results.find(m.id);
			std::string state = it == results.end()               ? "Not analyzed"
			                    : it->second.revision != revision ? "Stale"
			                                                      : it->second.error;
			rows.push_back({m.id, m.sample, m.name, state, it == results.end() ? nullptr : it->second.result, m.data});
		}
		return rows;
	}
	std::shared_ptr<const Result> analyzeHeadless(std::shared_ptr<const Data> d, const Inputs &in)
	{
		auto jobs = CreateRef<JobSystem>(nullptr, 1);
		auto commands = CreateRef<CommandRegistry>();
		auto undo = CreateRef<UndoStack>();
		commands->SetUndoStack(undo);
		Workflow w(jobs, commands, undo);
		w.live = false;
		w.RegisterCommands();
		auto p = std::make_shared<Project>();
		p->samples.push_back({"sample", "Sample", in});
		p->measurements.push_back({"measurement", "Measurement", "sample", std::move(d), in});
		w.project = p;
		w.Run({Operation::Analyze});
		while (w.active) {
			w.OnUpdate(0);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		auto &result = w.results.at("measurement");
		if (!result.result)
			throw AnalysisError(result.code, result.error);
		return result.result;
	}
} // namespace SST::Prototypes::SunsVocLab

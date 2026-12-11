#include "Core/dspch.hpp"
#include "IO/PrototypeWorkflow.hpp"
#include "Domain/CapLabIS.hpp"
#include "Domain/CapLabBundleImport.hpp"
#include "Domain/CapLabCompare.hpp"
#include "Domain/CapLabSourceOperations.hpp"
#include "IO/PrototypePythonBindings.hpp"
#include "Core/Platform/ProcessRunner.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/IO/RecentFiles.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <cctype>
namespace SST::Prototypes::CapLab
{
    void DocumentJob::Execute(JobContext &context)
    {
        context.SetProgress(0, 1);
        context.SetStage(operation == Operation::Preview ? "Reading import data" : operation == Operation::Open || operation == Operation::OpenOrImport ? "Opening project / import file" : operation == Operation::Save ? "Saving project" : "Exporting data / graph snapshots");
        context.ThrowIfCancellationRequested();
        std::string error;
        if (operation==Operation::Relink) {
            context.SetStage("Checking source provenance");
            std::string text;
            if (!TextFileIO::Load(path,text,error)) throw std::runtime_error(error);
            const auto origin=ReadLabAS(text,path,decimal,context,{},true);
            auto draft=std::move(input); RelinkSource(draft,measurementId,origin);
            sourceDiff.measurementId=measurementId;sourceDiff.source=path.Utf8();
            context.ThrowIfCancellationRequested(); opened=std::move(draft); context.SetProgress(1,1); return;
        }
        if (operation == Operation::Open || operation == Operation::Preview || operation == Operation::OpenOrImport || operation==Operation::Reimport)
        {
            std::string text;
            if (operation == Operation::Open || operation == Operation::OpenOrImport) {
                if (!TextFileIO::Load(path, text, error)) throw std::runtime_error(error);
                if (operation == Operation::OpenOrImport) {
                    const auto json=Json::parse(text,nullptr,false);
                    operation=json.is_object() && json.contains("schema_version") ? Operation::Open : Operation::Preview;
                }
            }
            if (operation == Operation::Open) opened.emplace(Parse(text));
            else {
                if (sources.empty()) sources.push_back(path);
                const auto collected = CollectSources(sources, recursive, [&](const Path &source) {
                    return importer->recognizes(source.Utf8(), "");
                });
                sourcePreviews = PreviewSources<ImportData>(context, collected, [&](const ImportSource &source) -> Result<ImportData> {
                    std::string content, readError;
                    if(sampleOnly && operation!=Operation::Reimport)content=ReadImportSample(source.path);
                    else if (!TextFileIO::Load(source.path, content, readError)) throw std::runtime_error(readError);
                    auto parserOptions = importOptions;
                    if (parserOptions.empty()) {
                        auto extension = source.path.extension().Utf8();
                        std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                        if (extension == ".json") parserOptions.profile="propho_json";
                        else if (extension == ".cf") parserOptions.profile="scaps_cf";
                        else if (extension == ".cv") parserOptions.profile="scaps_cv";
                    }
                    const bool deferred=sampleOnly && operation!=Operation::Reimport && (parserOptions.profile.value_or("")=="propho_json" || source.path.extension().Utf8()==".json");
                    ImportData value;
                    if(deferred) {value.bundle=true;value.metadata.source=source.path.Utf8();value.metadata.raw_preview=content.substr(0,4096);value.metadata.present={"source","historical","raw_preview"};}
                    else value=importer->preview(content,source.path,decimal,parserOptions,context);
                    value.recipe=measurementProfile;
                    if(value.bundle)for(auto& sample:value.samples)for(auto& m:sample.measurements)PrepareImportMetadata(m,measurementProfile);
                    else PrepareImportMetadata(value.measurement,measurementProfile);
                    value.path=source.path.Utf8();value.fingerprint=pl::importFingerprint(content);
                    value.fullyValidated=!deferred && content.size()==std::filesystem::file_size(source.path.Native());
                    // Validate before rendering metadata from an untrusted file.
                    if (value.bundle && value.fullyValidated) { Project checked; BundleChange validation(checked,value); }
                    else if(!value.bundle) {
                        const auto temperature=value.measurement.metadata.temperature_K;
                        ValidatePreview(value.measurement,temperature);
                        if (!temperature) (void)Optional(Nullable(value.measurement.metadata.suggested_temperature_K));
                    }
                    return value;
                });
                if (sourcePreviews.empty()) throw std::runtime_error("No supported CapLab data files were found.");
                for (const auto &item : sourcePreviews) if (item.value) { imported=*item.value; break; }
                if (operation==Operation::Reimport) {
                    if (sourcePreviews.size()!=1 || !sourcePreviews[0].value) throw std::runtime_error("Source preview failed: "+(sourcePreviews[0].error ? sourcePreviews[0].error->technicalDetails : std::string{}));
                    auto draft=std::move(input);
                    sourceDiff=ReplaceMeasurement(draft,measurementId,*imported);
                    opened=std::move(draft);
                }
            }
        }
        else if (operation == Operation::Plot)
        {
            auto p=std::move(input);
            context.ThrowIfCancellationRequested();
            BuildCompareGraph(p,analysisOptions,plotView);
            context.ThrowIfCancellationRequested();
            opened=std::move(p);
        }
        else if (operation==Operation::SuggestCV || operation==Operation::AnalyzeCV)
        {
            context.SetStage(operation==Operation::SuggestCV?"Assessing CV range candidates":"Fitting CV preview");
            if(!cvSettings)throw std::invalid_argument("Missing typed CV settings");
            auto measurement=AnalysisMeasurement(input,cvSettings->measurement_id);
            if(operation==Operation::SuggestCV)cvProposal=SuggestCVRange(measurement,*cvSettings,context);
            else {
                AnalysisMeasurementData xd;
                if(cvSettings->contains("xd_measurement_id") && cvSettings->xd_measurement_id)xd=AnalysisMeasurement(input,cvSettings->xd_measurement_id);
                auto result=AnalyzeCV(measurement,*cvSettings,xd,context);
                result.record.input_revision=cvSettings->input_revision;result.record.include("input_revision");
                AppendAnalysis(input,std::move(result));opened=std::move(input);
            }
        }
        else if (operation==Operation::Batch)
        {
            context.SetStage("Running the series rule");
            if(!batchPlan)throw std::invalid_argument("Missing batch plan");
            const auto p=std::move(input);
            batchRun=RunBatch(*batchPlan,batchSettings,[&p](Id id){return AnalysisMeasurement(p,id);},context);
            context.SetProgress(1,1);
        }
        else if (operation == Operation::Analyze)
        {
            auto p = std::move(input);
            AnalysisSettings options;ReadRecordField(analysisOptions,options);
            AnalysisMeasurementData measurement;
            std::vector<AnalysisMeasurementData> measurements,pointInputs;
            if (analysisOptions.at("type")=="WalterSaved") {
                bool found=false;
                for (const auto &h : p.historical) if (h.sample_id==analysisOptions.at("sample_id").get<pl::Id>()) {
                    if (found) throw std::runtime_error("Ambiguous historical Walter record");
                    options.historical=h;options.include("historical"); found=true;
                }
                if (!found) throw std::runtime_error("Missing historical Walter record");
            } else if (analysisOptions.at("type")=="Walter") {
                const auto ids=analysisOptions.contains("measurement_ids") ? analysisOptions.at("measurement_ids") : Json::array({analysisOptions.at("measurement_id")});
                std::set<pl::Id> seen;
                for (const auto &id : ids) {
                    const auto mid=id.get<pl::Id>();
                    if (!seen.insert(mid).second) throw std::runtime_error("Duplicate Walter measurement");
                    measurements.push_back(AnalysisMeasurement(p,mid));
                }
                if (ids.empty()) throw std::runtime_error("Select Walter measurements");
                measurement=measurements.front();
                options.source_analyses.clear();options.include("source_analyses");
                for (const auto *key : {"cv_fit_id","arrhenius_fit_id","dlcp_fit_id"}) if (analysisOptions.contains(key)) {
                    bool found=false;
                    for (const auto &a : p.analyses) if (a.id==analysisOptions.at(key).get<pl::Id>()) {
                        if (a.status!="valid" || a.type!=(std::string(key)=="cv_fit_id" ? "CV" : std::string(key)=="dlcp_fit_id" ? "DLCPPolynomial" : "Arrhenius"))
                            throw std::runtime_error("Stale/invalid Walter source analysis");
                        options.source_analyses.push_back(a); found=true;
                    }
                    if (!found) throw std::runtime_error("Missing Walter source analysis");
                }
            } else if (analysisOptions.at("type")=="Arrhenius") {
                bool found=false;
                for (const auto &d : p.defects) if (d.id==analysisOptions.at("defect_id")) { options.defect=d;options.include("defect"); found=true; }
                if (!found) throw std::runtime_error("Missing defect.");
                std::set<pl::Id> seen;
                for (const auto &point : options.defect.points)
                    if (point.enabled && point.measurement_id.has_value()) {
                        const auto id=point.measurement_id.value();
                        const auto m=AnalysisMeasurement(p,id);
                        const auto &rows=*m.rowIds;
                        const auto row=std::find(rows.begin(),rows.end(),point.row_id.value());
                        const auto names=m.metadata.names;
                        const auto f=std::find(names.begin(),names.end(),"f");
                        if (row==rows.end() || f==names.end() || m.metadata.temperature_K!=point.temperature_K ||
                            m.columns.at(std::distance(names.begin(),f))->at(std::distance(rows.begin(),row))!=point.frequency_Hz.value())
                            throw std::runtime_error("Point input changed; reassign the point before fitting.");
                        if (seen.insert(id).second) pointInputs.push_back(m);
                    }
            } else if (analysisOptions.at("type")!="Circuit" || analysisOptions.value("fit",false) || analysisOptions.contains("measurement_id"))
                measurement=AnalysisMeasurement(p,analysisOptions.at("measurement_id").get<pl::Id>());
            AnalysisMeasurementData xd;
            if (analysisOptions.at("type")=="Walter" && analysisOptions.value("xd_source",std::string("CV"))=="CV" &&
                !analysisOptions.contains("xd_measurement_id") && analysisOptions.contains("cv_fit_id"))
                for (const auto &a : options.source_analyses) if (a.type=="CV") {
                    options.xd_measurement_id=a.inputs.at(0).id;options.include("xd_measurement_id");
                    if (!analysisOptions.contains("material")) {
                        options.material="project"; options.project_material=a.material;options.include("material");options.include("project_material");
                    }
                }
            if (analysisOptions.at("type")=="Walter" && analysisOptions.value("xd_source",std::string("CV"))=="DLCP" && analysisOptions.contains("dlcp_fit_id"))
                for (const auto &a : options.source_analyses) if (a.type=="DLCPPolynomial") {
                    options.xd_measurement_id=a.inputs.at(0).id;options.include("xd_measurement_id");}
            if (options.contains("xd_measurement_id")) xd = AnalysisMeasurement(p,options.xd_measurement_id);
            AnalysisResult result;
            if (analysisOptions.at("type")=="Circuit") {
                const auto it=std::find_if(p.circuits.begin(),p.circuits.end(),[&](const auto &c) {return c.id==analysisOptions.at("circuit_id");});
                if (it==p.circuits.end()) throw std::runtime_error("Missing circuit");
                if (analysisOptions.value("fit",false)) {
                    result=FitIS(measurement,*it,options,context);
                    *it=*result.circuitData.circuit;
                    RefreshAnalyses(p);
                } else {
                    result=SimulateIS(measurement,*it,options,context);
                    if (measurement.empty()) {
                        auto overlay=[&](pl::Id id) {
                            context.ThrowIfCancellationRequested();
                            const auto m=AnalysisMeasurement(p,id);
                            if (m.metadata.sample_id==it->sample_id && m.metadata.kind=="FrequencySweep" &&
                                (m.metadata.variant=="ReZ_ImZ" || m.metadata.variant=="C_G" || m.metadata.variant=="Cp_Rp"))
                                OverlayISMeasurement(result,m);
                        };
                        for (const auto &m : p.sweeps) overlay(m.id);
                        for (const auto &m : p.measurements) overlay(m.id);
                    }
                }
            } else if(options.type=="CV")result=AnalyzeCV(measurement,options,xd,context);
            else result = ReadAnalysis(measurement,options,xd,measurements,pointInputs,p.analysisInputs,context);
            result.record.input_revision=options.input_revision;result.record.include("input_revision");
            AppendAnalysis(p,std::move(result)); opened = std::move(p);
        }
        else if (operation == Operation::Save)
        {
            auto project = std::move(input);
            if (FileSystem::Exists(path.Native()))
            {
                std::string existing;
                if (!TextFileIO::Load(path,existing,error)) throw std::runtime_error(error);
                (void)Parse(existing);
            }
            context.ThrowIfCancellationRequested();
            if (!TextFileIO::Save(path,Serialize(project),error)) throw std::runtime_error(error);
            saveCommitted = true;
        }
        else
        {
            const auto format=path.Native().extension().string();
            if (format==".csv" || format==".xlsx") {
                exportResult=ExportData(input,path,context);
            } else {
            if (format.empty() || !sst::ui::plot::IsGraphExportFormat(format.substr(1))) throw std::runtime_error("Choose CSV, XLSX or a supported graph image format.");
            if (!snapshot && snapshots.empty()) throw std::runtime_error("No current graph snapshot.");
            if (snapshots.empty()) graphExport.graphs.push_back({snapshot,path});
            else {
                graphExport.batch=true;
                for (const auto& graph : snapshots) {
                    auto destination=path.Native().parent_path() / path.Native().stem();
                    destination+=std::filesystem::path("-"+std::to_string(graph->graph)+format);
                    graphExport.graphs.push_back({graph,Path::FromResolved(destination)});
                }
            }
            ExportGraphs(graphExport,dpi,context);
            }
        }
        // A cancelled batch keeps the items finished before Stop (run.cancelled marks the rest).
        if (!saveCommitted && operation!=Operation::Export && operation!=Operation::Batch) context.ThrowIfCancellationRequested();
        context.SetProgress(1,1);
    }
    Result<void> CapLabWorkflow::RequestCV(AnalysisSettings settings,bool suggest) {
        if(activeJob || analysisQueued || closeRequested)return StructuredError{ErrorCategory::Validation,Severity::Error,"CV is busy","Wait for the current job or resolve close","","CapLab","caplab.cv"};
        settings.type="CV";settings.include("type");analysisDraft.reset();if(suggest)cvProposal.reset();cvSettings=std::move(settings);analysisQueued=true;
        const auto result=commands->Execute(CommandID{suggest?"caplab.suggest_cv":"caplab.preview_cv"});
        if(!result){cvSettings.reset();analysisQueued=false;return result.Error();}return {};
    }
    Result<void> CapLabWorkflow::RequestBatch(BatchPlan plan,BatchRunSettings settings) {
        if(activeJob || analysisQueued || closeRequested)return StructuredError{ErrorCategory::Validation,Severity::Error,"Batch is busy","Wait for the current job or resolve close","","CapLab","caplab.batch"};
        if(plan.IncludedCount()==0)return StructuredError{ErrorCategory::Validation,Severity::Error,"Nothing to run","The accepted plan has no included measurement","","CapLab","caplab.batch"};
        analysisDraft.reset();batchRun.reset();batchRequest=std::move(plan);batchRequestSettings=std::move(settings);analysisQueued=true;
        const auto result=commands->Execute(CommandID{"caplab.batch"});
        if(!result){batchRequest.reset();analysisQueued=false;return result.Error();}return {};
    }
    Result<void> CapLabWorkflow::DraftBatch(const std::vector<std::size_t>& items) {
        if(!batchRun || batchRevision!=Document().revision)
            return StructuredError{ErrorCategory::Validation,Severity::Error,"Stale batch","Run the batch again","","CapLab","caplab.batch.stale"};
        try {
            auto draft=EditSnapshot();
            std::size_t count=0;
            for(const auto index:items) {
                if(index>=batchRun->items.size() || !batchRun->items[index].result)continue;
                AppendAnalysis(draft,AnalysisResult(*batchRun->items[index].result));++count;
            }
            if(!count)throw std::runtime_error("No selected item has a result to accept.");
            Validate(draft);
            analysisDraft=std::move(draft);analysisRevision=Document().revision;
            status="Batch preview of "+std::to_string(count)+" analysis(es); review and accept (one Undo step) or discard.";
            return {};
        } catch(const std::exception& e) {
            status=e.what();return StructuredError{ErrorCategory::Validation,Severity::Error,"Batch accept failed",e.what(),"","CapLab","caplab.batch"};
        }
    }
    Result<void> CapLabWorkflow::PreviewCV(std::size_t candidate) {
        if(!cvProposal || candidate>=cvProposal->candidates.size() || cvProposalRevision!=Document().revision || cvProposalSelectionRevision!=Document().selectionRevision)
            return StructuredError{ErrorCategory::Validation,Severity::Error,"Stale CV suggestion","Propose again before preview","","CapLab","caplab.cv.stale"};
        return RequestCV(cvProposal->candidates[candidate].settings,false);
    }
    void CapLabWorkflow::Start(Operation operation, Path target, std::vector<Path> sources, bool recursive)
    {
        if(operation==Operation::AnalyzeCV || operation==Operation::SuggestCV) {
            analysisQueued=false;
            if(!cvSettings){status="Discarded CV request.";return;}
        }
        if(operation==Operation::Analyze)analysisQueued=false;
        if(operation==Operation::Batch){analysisQueued=false;if(!batchRequest){status="Discarded batch request.";return;}}
        try
        {
            if (activeJob) throw std::runtime_error("Wait for the current job or cancel it.");
            if (closeRequested && operation != Operation::Save && operation != Operation::SaveAs && operation != Operation::Close)
                throw std::runtime_error("Resolve the pending close request first.");
            if (operation == Operation::New) {
                CapLabDocument fresh; fresh.project.importProfiles=Document().project.importProfiles;
                const auto handle = workspace.Open(std::move(fresh), false);
                (void)Activate(handle); status = "New project."; return;
            }
            if (operation == Operation::Close) { (void)RequestClose(); return; }
            auto &document = Document();
            if (operation==Operation::Reimport || operation==Operation::Relink) {
                if (!sourceMeasurement) sourceMeasurement=document.selectedMeasurement;
                if(auto workspace=windows.lock())for(const auto& panel:workspace->Windows())if(panel->GetType()=="caplab.import")
                    (void)workspace->Apply({WindowAction::Activate,panel->GetId()});
                const auto meta=SourceMetadata(document.project,sourceMeasurement);
                measurementProfile=document.project.sources.at(sourceMeasurement).measurementProfile.value_or(pl::ImportRecipe{});
                if (target.Empty()) {
                    if (operation==Operation::Relink) {
                        const auto selected=OpenFileDialog({"Moved measurement source","dat,txt,csv,cf,cv,json"});
                        if (!selected) {status="Dialog cancelled."; return;}
                        target=*selected;
                    } else target=Path::FromResolved(std::filesystem::u8path(meta.source));
                }
                const auto& source=document.project.sources.at(sourceMeasurement);
                importOptions=source.parserOptions.value_or(MeasurementImportOptions{});importOptions.profile=source.profile;
                if(!source.parserOptions && meta.temperature_K.has_value())importOptions.temperatureK=*meta.temperature_K;
                decimal=source.decimal;
                sourceDraft.reset(); sourceDiff={};
                sourceMetadataConfirmed=false;sourceReplaceLocal=sourceAcceptGrid=false;
            }
            const bool saveAs = operation == Operation::SaveAs;
            if (saveAs) operation = Operation::Save;
            if (operation == Operation::PreviewFolder) {
                if (target.Empty() && sources.empty()) sources=PickFoldersDialog(true);
                operation=Operation::Preview;
                if (target.Empty() && sources.empty()) { status="Dialog cancelled."; return; }
            }
            if (operation == Operation::Preview) {
                if (!target.Empty()) sources.push_back(target);
                if (sources.empty()) sources=OpenFilesDialog({"CapLab measurements / ProPho", "dat,txt,csv,cf,cv,json"});
                if (sources.empty()) { status="Dialog cancelled."; return; }
                target=sources.front();
            }
            if (operation != Operation::Analyze && operation != Operation::AnalyzeCV && operation != Operation::SuggestCV && operation != Operation::Batch && operation != Operation::Plot && target.Empty())
            {
                if (operation == Operation::Save && !saveAs) target = document.path.value_or(Path{});
                if (target.Empty())
                {
                    const NativeFileDialogFilter filter{operation == Operation::Preview ? "CapLab measurements / ProPho" : operation == Operation::Export ? "CapLab export (choose extension)" : "CapLab project", operation == Operation::Preview ? "dat,txt,csv,cf,cv,json" : operation == Operation::Export ? "csv,xlsx,png,svg,pdf,eps,jpg,jpeg,tif,tiff,bmp,webp" : "json"};
                    const auto selected = operation == Operation::Save || operation == Operation::Export
                        ? SaveFileDialog(filter,operation == Operation::Save ? "project.caplab.json" : ("graph."+exportFormat).c_str()) : OpenFileDialog(filter);
                    if (!selected) { status = "Dialog cancelled."; return; }
                    target = *selected;
                }
            }
            if (operation == Operation::Open || operation == Operation::OpenOrImport) {
                if (const auto existing = workspace.FindByPath(target)) { (void)Activate(*existing); TouchRecent(recent,*Document().path); status = "Project already open."; return; }
            }
            if (operation == Operation::Save) {
                if (const auto existing = workspace.FindByPath(target); existing && *existing != workspace.active)
                    throw std::runtime_error("This path belongs to another open project.");
            }
            if (operation==Operation::Save) {
                if (document.project.graph && view.viewport) StoreGraphView(document.project.graph,view);
                for (const auto &[id,value]:graphViews) StoreGraphView(id,value);
            }
            auto job = CreateRef<DocumentJob>(operation,operation == Operation::Analyze || operation == Operation::AnalyzeCV || operation == Operation::SuggestCV || operation == Operation::Batch || operation == Operation::Plot || operation == Operation::Save || operation == Operation::Reimport || operation == Operation::Relink ? EditSnapshot() : operation == Operation::Export ? CloneProject(document.project) : Project{},target);
            job->measurementId=sourceMeasurement;
            job->plotView=plotView;
            if(cvSettings && (operation==Operation::AnalyzeCV || operation==Operation::SuggestCV)) {
                job->cvSettings=std::move(cvSettings);cvSettings.reset();pendingCVGeneration=cvGeneration.Next();
                job->cvSettings->input_revision=document.revision;job->cvSettings->include("input_revision");
                if(!vbiModel.empty()){job->cvSettings->vbi_model=vbiModel;job->cvSettings->include("vbi_model");}
            } else if(operation==Operation::Batch) {
                job->analysisOptions=Json::object();
                job->batchPlan=std::move(batchRequest);batchRequest.reset();job->batchSettings=std::move(batchRequestSettings);
                job->batchSettings.input_revision=document.revision;
                if(!vbiModel.empty()){job->batchSettings.cv.vbi_model=vbiModel;job->batchSettings.cv.include("vbi_model");}
            } else {
                job->analysisOptions = analysisOptions; job->analysisOptions["input_revision"] = document.revision;
                if(!vbiModel.empty() && job->analysisOptions.value("type",std::string{})=="CV" && !job->analysisOptions.contains("vbi_model"))job->analysisOptions["vbi_model"]=vbiModel;
            }
            job->sources=std::move(sources); job->recursive=recursive;
            job->measurementProfile=measurementProfile;
            job->sampleOnly=!validateImport; validateImport=false;
            job->decimal = decimal; job->importOptions = importOptions; job->importer = labImporter;
            if (operation == Operation::Save) if (auto owner = windows.lock()) job->windowSession = owner->CaptureProjectSession();
            const auto extension=target.Native().extension();
            if (operation == Operation::Export && !extension.empty() && sst::ui::plot::IsGraphExportFormat(extension.string().substr(1))) {
                job->dpi=exportDpi;
                if (exportGraphs.empty()) job->snapshot=pl::snapshotGraph(*document.project.engine,document.project.graph,view.viewport ? view : GraphView(document.project.graph));
                else {
                    std::set<pl::Id> seen;
                    for (auto id : exportGraphs) {
                        if (!seen.insert(id).second) throw std::runtime_error("Duplicate export graph_id");
                        job->snapshots.push_back(pl::snapshotGraph(*document.project.engine,id,GraphView(id)));
                    }
                }
            }
            pendingRevision = document.revision; pendingProject = workspace.active;
            pendingSelectionRevision = document.selectionRevision;
            activeJob = jobs->Submit(job);
            if (!activeJob) throw std::runtime_error("Job submission failed.");
            pending = std::move(job); status.clear(); failure.reset();
            if (operation==Operation::Analyze || operation==Operation::AnalyzeCV) analysisDraft.reset();
            if (operation == Operation::Preview || operation == Operation::OpenOrImport) {
                pendingGeneration=previewGeneration.Next();
                metadataConfirmed=false;
                preview.reset(); sourcePreviews.clear(); selectedSources.clear(); sourceTemperatures.clear(); previewSourceIndex=-1;
            }
        }
        catch (const std::exception &error) {
            status=error.what();
            failure=StructuredError{ErrorCategory::Validation,Severity::Error,"Document operation failed",status,"Check the file and import settings.","CapLab","caplab.document"};
        }
    }
    void CapLabWorkflow::ClearPreview()
    {
        previewGeneration.Next(); preview.reset(); sourcePreviews.clear();
        selectedSources.clear(); sourceTemperatures.clear(); previewSourceIndex=-1;
        metadataConfirmed=false;
    }
    void CapLabWorkflow::OnEvent(Event &event)
    {
        EventDispatcher dispatcher(event);
        dispatcher.Dispatch<FilesDroppedEvent>([&](const auto &drop) {
            if (drop.paths.empty() || !commands) return false;
            CommandContext context; context.Set("paths",drop.paths); context.Set("recursive",recursiveImport);
            (void)commands->Execute(CommandID{"caplab.preview"},std::move(context));
            return true;
        });
    }
    std::vector<ImportGroup> CapLabWorkflow::ImportGroups(bool includeRows) const
    {
        std::vector<ImportGroup> groups;
        for (const auto &source:sourcePreviews) if (source.value) {
            auto add=[&](const MeasurementMetadata &m,std::size_t sample,std::size_t measurement) {
                auto addPartition=[&](const MeasurementGroup* part) {
                    ImportGroupKey key{importTargetSample,m.kind.empty()?"FrequencySweep":m.kind,
                        m.variant.empty()?"Cp_Rp":m.variant,
                        part && part->contains("temperature_K")?part->temperature_K:m.temperature_K,
                        part && part->contains("frequency_Hz")?part->frequency_Hz:m.frequency_Hz,
                        part && part->contains("bias_V")?part->bias_V:m.bias_V};
                    auto group=std::find_if(groups.begin(),groups.end(),[&](const auto& item){return item.key==key;});
                    if(group==groups.end()){groups.push_back({std::move(key),{}});group=std::prev(groups.end());}
                    group->sources.push_back({source.source.path.Utf8(),sample,measurement,includeRows && part?part->rows:std::nullopt});
                };
                if(!m.groups || m.groups->empty())addPartition(nullptr);
                else for(const auto& part:*m.groups)addPartition(&part);
            };
            if (source.value->bundle) {
                const auto &samples=source.value->samples;
                for (std::size_t s=0;s<samples.size();++s) {
                    const auto &measurements=samples[s].measurements;
                    for (std::size_t m=0;m<measurements.size();++m) add(measurements[m].metadata,s,m);
                }
            } else add(source.value->measurement.metadata,0,0);
        }
        return groups;
    }
    void CapLabWorkflow::SelectPreview(int index)
    {
        if (index==previewSourceIndex) return;
        if (previewSourceIndex>=0 && previewSourceIndex<static_cast<int>(sourceTemperatures.size()))
            sourceTemperatures[previewSourceIndex]=temperature;
        previewSourceIndex=index; preview.reset(); temperature.reset();
        if (index<0 || index>=static_cast<int>(sourcePreviews.size())) return;
        preview=sourcePreviews[index].value;
        if (preview && !preview->bundle) {
            temperature=sourceTemperatures.at(index);
        }
    }
    Project CapLabWorkflow::EditSnapshot() const
    {
        return CloneProject(Document().project,Document().identityHighWater);
    }
    void CapLabWorkflow::Changed(bool inputsChanged)
    {
        auto &document = Document();
        if (inputsChanged) ++document.inputRevision;
        document.identityHighWater=std::max(document.identityHighWater,NextEntityId(*document.project.engine));
        RefreshAnalyses(document.project);
        RefreshComparisonLabels(document.project);
        ReconcileSelection();
        document.Changed(); view = {}; graphViews.clear(); exportGraphs.clear();
        if (bus) { DocumentChanged e; e.project = document.handle; e.revision = document.revision; bus->Queue(e); }
    }
    void CapLabWorkflow::OnUpdate(float)
    {
        // OWN1210_50: window moves reach the active document's .windows.json live, only for a document whose session this
        // workflow loaded or saved; a new or other document unbinds it, so no layout lands in a project that is not on screen.
        if (auto owner = windows.lock()) {
            std::filesystem::path bound;
            if (const auto& path = Document().path; path && sessionPaths.contains(path->Native())) bound = path->Native();
            if (owner->BoundProjectSession() != bound) owner->BindProjectSession(bound);
        }
        if (!activeJob) return;
        auto &document = *workspace.Find(pendingProject);
        const auto job = jobs->GetJob(activeJob);
        if (job && (job->status == JobStatus::Queued || job->status == JobStatus::Running)) return;
        const bool saved = pending->saveCommitted;
        if (!job) status = "Job removed before completion.";
        else if (pending->saveCommitted) {
            status = "Saved.";
            Result<void> sessionResult;
            if (auto owner = windows.lock(); owner && pending->windowSession)
                sessionResult = owner->SaveProjectSession(pending->path.Native(), *pending->windowSession);
            if (sessionResult) { document.Saved(pending->path,pendingRevision); sessionPaths.insert(pending->path.Native()); }
            else { status = sessionResult.Error().userMessage + ": " + sessionResult.Error().technicalDetails; failure = sessionResult.Error(); }
            TouchRecent(recent,pending->path);
        }
        else if (job->status == JobStatus::Completed)
        {
            status = "Completed.";
            if (pending->operation == Operation::Export) {status = "Exported."; exportResult=std::move(pending->exportResult); graphExport=std::move(pending->graphExport);}
            else if ((pending->cvSettings && !cvGeneration.IsCurrent(pendingCVGeneration)) || document.revision != pendingRevision ||
                ((pending->cvSettings || pending->analysisOptions.value("preview",false)) && document.selectionRevision!=pendingSelectionRevision) ||
                (pending->operation==Operation::Preview && !previewGeneration.IsCurrent(pendingGeneration))) status = "Stale revision: result discarded.";
            else if(pending->operation==Operation::Batch) {
                batchRun=std::move(pending->batchRun);batchRevision=pendingRevision;++batchSerial;
                if(batchRun)status=std::string(batchRun->cancelled?"Batch stopped: ":"Batch finished: ")+std::to_string(batchRun->ready)+" ready, "+std::to_string(batchRun->needs_decision)+" need a decision, "+std::to_string(batchRun->refused)+" refused; review and accept the items you choose.";
            }
            else if(pending->operation==Operation::SuggestCV) {
                cvProposal=std::move(pending->cvProposal);cvProposalRevision=pendingRevision;cvProposalSelectionRevision=pendingSelectionRevision;
                status=cvProposal && cvProposal->status==CVProposalStatus::Ready?"Experimental CV suggestions; review a candidate before Accept.":"Needs input: no admissible CV window.";
            }
            else if (pending->operation==Operation::Reimport || pending->operation==Operation::Relink) {
                sourceDraft=std::move(pending->opened); sourceDiff=pending->sourceDiff; sourceImported=std::move(pending->imported);
                sourceRevision=pendingRevision; sourceRelink=pending->operation==Operation::Relink; sourceMetadataConfirmed=false;sourceReplaceLocal=sourceAcceptGrid=false;
                status="Source diff ready; review and confirm.";
            }
            else if (pending->operation == Operation::Analyze || pending->operation == Operation::AnalyzeCV || pending->operation == Operation::Plot)
            {
                analysisDraft = std::move(pending->opened); analysisRevision = pendingRevision;
                if (pending->cvSettings || pending->analysisOptions.value("fit",false) || pending->analysisOptions.value("preview",false)) status="Preview ready; review and accept or discard. Accepted results are unchanged.";
                else if (commands) (void)commands->Execute(CommandID{"caplab.accept_analysis"});
            }
            else if (pending->operation == Operation::Open)
            {
                CapLabDocument opened;
                opened.Opened(std::move(*pending->opened),pending->path,0);
                for (const auto &[name,profile]:Document().project.importProfiles) opened.project.importProfiles.try_emplace(name,profile);
                const auto handle = workspace.Open(std::move(opened), false);
                // Release the completed job before switching the active document.
                activeJob = 0;
                (void)Activate(handle);
                if (auto owner = windows.lock()) {
                    const auto result = owner->LoadProjectSession(pending->path.Native());
                    if (!result) { status = result.Error().userMessage + ": " + result.Error().technicalDetails; failure = result.Error(); }
                    else sessionPaths.insert(pending->path.Native());
                }
                TouchRecent(recent,pending->path);
            }
            else if (pending->operation == Operation::Preview)
            {
                previewRevision = pendingRevision;
                sourcePreviews=std::move(pending->sourcePreviews);
                previewInputs=pending->sources; previewRecursive=pending->recursive;
                selectedSources.clear(); sourceTemperatures.clear(); previewSourceIndex=-1;
                for (int i=0;i<static_cast<int>(sourcePreviews.size());++i) {
                    std::optional<double> value;
                    if (sourcePreviews[i].value) {
                        selectedSources.push_back(i);
                        const auto &item=*sourcePreviews[i].value;
                        if (!item.bundle) {
                            value=item.measurement.metadata.temperature_K;
                        }
                    }
                    sourceTemperatures.push_back(value);
                }
                SelectPreview(selectedSources.empty() ? 0 : selectedSources.front());
                status="Preview ready; select sources and inspect units and metadata before confirming.";
                if (selectedSources.empty()) {
                    status=sourcePreviews.front().error->technicalDetails;
                    failure=StructuredError{ErrorCategory::Validation,Severity::Error,"Import preview failed",status,
                        "Check the file and import settings.","CapLab","caplab.preview"};
                }
            }
        }
        else {
            status = job->status == JobStatus::Cancelled ? "Cancelled." : job->errorMessage;
            // Stop keeps the batch items finished before it (accepted results survive Stop).
            if (job->status==JobStatus::Cancelled && pending->operation==Operation::Batch && pending->batchRun && document.revision==pendingRevision) {
                batchRun=std::move(pending->batchRun);batchRevision=pendingRevision;++batchSerial;status="Batch stopped; the finished items are kept for review.";
            }
            if (job->status!=JobStatus::Cancelled)
                failure=StructuredError{ErrorCategory::Validation,Severity::Error,"Document operation failed",status,"Check the file and import settings.","CapLab",pending->operation==Operation::Preview ? "caplab.preview" : "caplab.document"};
        }
        activeJob = 0; pending.reset();
        if (saveBeforeClose) {
            saveBeforeClose = false;
            if (saved && !Document().IsDirty()) ResolveClose("discard");
            else if (saved) status = "Newer edits remain unsaved; review before closing.";
        }
    }
}

namespace SST::Prototypes::CapLab
{
    void CapLabWorkflow::ResetProjectUI()
    {
        sourceDraft.reset(); sourceDiff={}; sourceMeasurement=0;
        ClearPreview(); graphViews.clear(); exportGraphs.clear(); importTargetSample=0;
        analysisDraft.reset(); cvProposal.reset();cvSettings.reset(); batchRun.reset(); batchRequest.reset(); pendingCandidate = nullptr;
        analysisOptions = Json::object(); view = {}; failure.reset(); status = "Ready.";
        const auto &p = Document().project;
        if (p.graph) view=std::get<pl::Layer>(p.engine->object(p.engine->children(p.graph).at(0)).data).view;
        if (bus) { DocumentChanged event; event.project = workspace.active; event.revision = Document().revision; bus->Queue(event); }
    }
    bool CapLabWorkflow::Activate(std::uint64_t handle)
    {
        if (activeJob || analysisQueued || !workspace.Find(handle)) return false;
        if (workspace.active == handle) return true;
        if (undo) std::swap(*undo, Document().history);
        (void)workspace.Activate(handle);
        if (undo) std::swap(*undo, Document().history);
        ResetProjectUI(); return true;
    }
    bool CapLabWorkflow::IsDirty() const
    {
        return std::any_of(workspace.projects.begin(), workspace.projects.end(), [](const auto &d) { return d.IsDirty(); });
    }
    bool CapLabWorkflow::CloseProject(bool discard)
    {
        if (activeJob || analysisQueued || (Document().IsDirty() && !discard)) return false;
        if (undo) undo->Clear();
        (void)workspace.Close(workspace.active);
        if (workspace.projects.empty()) (void)workspace.Open(CapLabDocument{});
        if (undo) std::swap(*undo, Document().history);
        ResetProjectUI(); return true;
    }
    bool CapLabWorkflow::RequestClose(bool application)
    {
        if (application && !activeJob && !IsDirty()) return true;
        if (!application && !activeJob && !Document().IsDirty()) return CloseProject();
        closeApplication = application; closeReady = false; closeRequested = true;
        if (application && !activeJob && !Document().IsDirty())
            for (const auto &d : workspace.projects) if (d.IsDirty()) { (void)Activate(d.handle); break; }
        return false;
    }
    void CapLabWorkflow::ResolveClose(const std::string &decision, Path target)
    {
        if (decision == "cancel") { closeRequested = false; closeApplication = false; saveBeforeClose = false; return; }
        if (!closeRequested || activeJob) return;
        if (decision == "save") {
            Start(Operation::Save, std::move(target)); saveBeforeClose = activeJob != 0; return;
        }
        if (decision != "discard") throw std::runtime_error("Unknown close decision.");
        const bool application = closeApplication;
        if (!CloseProject(true)) return;
        closeRequested = false;
        if (application) {
            if (IsDirty()) (void)RequestClose(true);
            else closeReady = true;
        }
    }
    Json CapLabWorkflow::WorkspaceJson() const
    {
        Json projects = Json::array();
        for (const auto &d : workspace.projects) projects.push_back({{"project_id",d.handle},
            {"project",ProjectJson(d.project)},{"path",d.path ? Json(d.path->Utf8()) : Json(nullptr)},
            {"revision",d.revision},{"saved_revision",d.savedRevision},{"dirty",d.IsDirty()},
            {"next_entity_id",d.identityHighWater},
            {"selection",{{"kind",d.selectionKind},{"sample_id",d.selectedSample},{"measurement_id",d.selectedMeasurement},
                {"defect_id",d.selectedDefect},{"analysis_id",d.selectedAnalysis},{"circuit_id",d.selectedCircuit}}}});
        Json files = Json::array(); for (const auto &path : recent) files.push_back(path.Utf8());
        return {{"projects",projects},{"active_project_id",workspace.active},{"next_project_id",workspace.nextHandle},
            {"recent_projects",files},{"close_requested",closeRequested},{"close_application",closeApplication},{"close_ready",closeReady}};
    }
    void CapLabWorkflow::RestoreWorkspace(const Json &value)
    {
        ProjectWorkspace<CapLabDocument> restored;
        for (const auto &item : value.at("projects")) {
            if (!item.at("project_id").is_number_unsigned() || !item.at("revision").is_number_unsigned() || !item.at("saved_revision").is_number_unsigned())
                throw std::runtime_error("Project IDs and revisions must be nonnegative integers.");
            CapLabDocument d; d.handle = item.at("project_id").get<std::uint64_t>();
            if (!d.handle || d.handle == UINT64_MAX || restored.Find(d.handle)) throw std::runtime_error("Invalid or duplicate project_id.");
            if (item.contains("next_entity_id") && !item.at("next_entity_id").is_number_unsigned()) throw std::runtime_error("Invalid next_entity_id.");
            d.identityHighWater=item.value("next_entity_id",pl::Id{0});
            auto project=item.at("project");
            // Reconcile an external workspace counter once, before native Undo snapshots.
            if (project.at("engine").at("nextId").get<pl::Id>()<d.identityHighWater) project["engine"]["nextId"]=d.identityHighWater;
            d.project = ProjectFromJson(project);
            if (item.contains("selection")) {
                const auto &s=item.at("selection");
                d.selectionKind=s.value("kind",std::string{}); d.selectedSample=s.value("sample_id",pl::Id{0});
                d.selectedMeasurement=s.value("measurement_id",pl::Id{0}); d.selectedDefect=s.value("defect_id",pl::Id{0});
                d.selectedAnalysis=s.value("analysis_id",pl::Id{0}); d.selectedCircuit=s.value("circuit_id",pl::Id{0});
            }
            if (!item.at("path").is_null()) d.path = Path{item.at("path").get<std::string>()};
            d.revision = item.at("revision"); d.savedRevision = item.at("saved_revision");
            if (d.revision == UINT64_MAX || (d.path && d.path->Empty()) || d.savedRevision > d.revision) throw std::runtime_error("Invalid saved revision.");
            if (d.path && restored.FindByPath(*d.path)) throw std::runtime_error("Duplicate project path.");
            restored.nextHandle = std::max(restored.nextHandle, d.handle + 1);
            restored.projects.push_back(std::move(d));
        }
        if (!value.at("active_project_id").is_number_unsigned() || !restored.Activate(value.at("active_project_id"))) throw std::runtime_error("Missing active project.");
        if (value.contains("next_project_id") && !value.at("next_project_id").is_number_unsigned()) throw std::runtime_error("Invalid next_project_id.");
        restored.nextHandle = std::max(restored.nextHandle,value.value("next_project_id",restored.nextHandle));
        if (restored.nextHandle == UINT64_MAX) throw std::runtime_error("Project handles exhausted.");
        std::vector<Path> files;
        const auto paths=value.at("recent_projects").get<std::vector<std::string>>();
        for (auto it=paths.rbegin();it!=paths.rend();++it) TouchRecent(files,Path{*it});
        const bool requested=value.value("close_requested",false), application=value.value("close_application",false), ready=value.value("close_ready",false);
        workspace = std::move(restored); if (undo) undo->Clear(); recent=std::move(files);
        closeRequested=requested; closeApplication=application; closeReady=ready;
        ReconcileSelection();
    }
    Result<void> CapLabWorkflow::WorkspaceRequest(const Json &request)
    {
        try {
            const std::string operation = request.at("operation");
            if (operation == "close_decision") {
                if (!closeRequested) throw std::runtime_error("No pending close request.");
                const std::string decision=request.at("decision");
                if (decision!="save" && decision!="discard" && decision!="cancel") throw std::runtime_error("Unknown close decision.");
                const auto target=Path{request.value("path",std::string{})};
                if (decision=="save" && target.Empty() && !Document().path) throw std::runtime_error("Save requires an explicit path.");
                ResolveClose(decision,target);
            } else {
                if (activeJob || analysisQueued) throw std::runtime_error("Wait for the current job or cancel it.");
                if (closeRequested && operation != "workspace") throw std::runtime_error("Resolve the pending close request first.");
                if (operation == "new") Start(Operation::New);
                else if (operation == "activate") {
                    if (!request.at("project_id").is_number_unsigned() || !Activate(request.at("project_id"))) throw std::runtime_error("Unknown project_id.");
                } else if (operation == "close") (void)RequestClose(request.value("application",false));
                else if (operation != "workspace") throw std::runtime_error("Unknown workspace operation.");
            }
            return {};
        } catch (const std::exception &e) {
            return StructuredError{ErrorCategory::Validation,Severity::Error,"Workspace operation failed",e.what(),"Check the project and active jobs.","CapLab","caplab.workspace"};
        }
    }
}

namespace SST::Prototypes::CapLab {
Json CapLabWorkflow::SelectionJson() const {
    const auto &d=Document();
    return {{"sample_id",d.selectedSample},{"measurement_id",d.selectedMeasurement},{"defect_id",d.selectedDefect},
        {"analysis_id",d.selectedAnalysis},{"circuit_id",d.selectedCircuit}};
}
void CapLabWorkflow::ReconcileSelection() {
    auto &d=Document(); auto &p=d.project; const auto before=SelectionJson();
    if (d.selectedSample && std::none_of(p.samples.begin(),p.samples.end(),[&](const auto &s) {return s.id==d.selectedSample;})) {
        d.selectedSample=d.selectedMeasurement=d.selectedDefect=d.selectedAnalysis=d.selectedCircuit=0;
        p.graph=0;
    }
    if (d.selectedMeasurement) {
        try {d.selectedSample=AnalysisMeasurement(p,d.selectedMeasurement).metadata.sample_id;}
        catch (const std::exception &) {d.selectedMeasurement=0; if (d.selectionKind=="measurement") p.graph=0;}
    }
    auto exists=[&](const auto &items,pl::Id id) {return std::any_of(items.begin(),items.end(),[&](const auto &v) {return v.id==id;});};
    if (!exists(p.defects,d.selectedDefect)) d.selectedDefect=0;
    if (std::none_of(p.circuits.begin(),p.circuits.end(),[&](const auto& c){return c.id==d.selectedCircuit;})) d.selectedCircuit=0;
    if (std::none_of(p.analyses.begin(),p.analyses.end(),[&](const auto& a){return a.id==d.selectedAnalysis;})) d.selectedAnalysis=0;
    if (d.selectionKind=="analysis") for (const auto &a:p.analyses) if (a.id==d.selectedAnalysis) d.selectedSample=AnalysisSample(a);
    if (d.selectionKind=="circuit") for (const auto &c:p.circuits) if (c.id==d.selectedCircuit) d.selectedSample=c.sample_id;
    if (d.selectionKind=="defect") for (const auto &v:p.defects) if (v.id==d.selectedDefect) d.selectedSample=v.sample_id;
    if (d.selectedMeasurement && AnalysisMeasurement(p,d.selectedMeasurement).metadata.sample_id!=d.selectedSample) d.selectedMeasurement=0;
    for (const auto &c:p.circuits) if (c.id==d.selectedCircuit && c.sample_id!=d.selectedSample) d.selectedCircuit=0;
    for (const auto &v:p.defects) if (v.id==d.selectedDefect && v.sample_id!=d.selectedSample) d.selectedDefect=0;
    if (importTargetSample && std::none_of(p.samples.begin(),p.samples.end(),[&](const auto &s) {return s.id==importTargetSample;})) importTargetSample=0;
    if (SelectionJson()!=before) ++d.selectionRevision;
}
void CapLabWorkflow::Select(const Json &request) {
        auto &d=Document(); auto &p=d.project;
    if (!request.at("id").is_number_integer() || (request.at("id").is_number_integer() && request.at("id").get<std::int64_t>()<0)) throw std::runtime_error("Selection ID must be a nonnegative integer.");
    const std::string kind=request.at("kind"); const auto id=request.at("id").get<pl::Id>();
    if (kind=="graph") {ShowGraph(id); analysisDraft.reset(); cvProposal.reset(); ++d.selectionRevision; return;}
    pl::Id sample=0, graph=0, measurement=0, defect=0, analysis=0, circuit=0;
    if (kind=="clear") {if (id) throw std::runtime_error("Clear selection requires id=0.");}
    else if (kind=="sample") {
        for (const auto &s:p.samples) if (s.id==id) sample=id;
    } else if (kind=="measurement") {
        sample=AnalysisMeasurement(p,id).metadata.sample_id; measurement=id;
        for (auto it=p.analyses.rbegin();it!=p.analyses.rend();++it)
            for (const auto &input:it->inputs) if (input.id==id && !graph && !it->graphs.empty()) graph=it->graphs.at(0);
        if (!graph) for (const auto &[oid,o]:p.engine->objects()) if (const auto *plot=std::get_if<pl::Plot>(&o->data); plot && plot->worksheet==id) graph=p.engine->object(o->parent).parent;
        if (!graph) {
            std::vector<pl::Id> columns;
            for (const auto &m:p.measurements) if (m.id==id) columns=m.columns;
            for (const auto &m:p.sweeps) if (m.id==id) columns={m.frequency,m.capacitance};
            if (columns.size()>=2) {
                p.engine=EditSnapshot().engine;
                graph=p.engine->reserveId(); const auto layer=p.engine->reserveId();
                pl::Layer axes; const auto m=AnalysisMeasurement(p,id);
                axes.spec.x.label=m.metadata.names.at(0)+" ["+m.metadata.units.at(0)+"]";
                axes.spec.y.label=m.metadata.names.at(1)+" ["+m.metadata.units.at(1)+"]";
                if (m.metadata.names.at(0)=="f") axes.spec.x.scale=sst::ui::plot::AxisScale::Log10;
                auto op=p.engine->change("Measurement plot",{{graph,p.engine->root(),"Measurement "+std::to_string(id),0,pl::Graph{}},
                    {layer,graph,"Measured",0,axes},{p.engine->reserveId(),layer,"Measured",0,pl::Plot{id,columns[0],columns[1]}}});
                op.apply(*p.engine); d.Changed(); d.identityHighWater=NextEntityId(*p.engine);
            }
        }
    } else if(kind=="circuit") {
        for(const auto& c:p.circuits)if(c.id==id){sample=c.sample_id;circuit=id;}
    } else {
        if(kind=="analysis") {
            for(const auto& item:p.analyses)if(item.id==id) {
                analysis=id;
                if(const auto c=p.analysisCircuits.find(id);c!=p.analysisCircuits.end() && c->second.circuit)circuit=c->second.circuit->id;
                if(item.contains("defect"))defect=item.defect.id;
                sample=AnalysisSample(item);
                if(!item.graphs.empty())graph=item.graphs.front();
                if(!item.inputs.empty())measurement=item.inputs.front().id;
            }
        } else if(kind=="defect") {
            for(const auto& item:p.defects)if(item.id==id){sample=item.sample_id;defect=id;}
        } else throw std::runtime_error("Unknown selection kind.");
    }

    if (kind!="clear" && !sample) throw std::runtime_error("Missing selection ID.");
    if (kind=="sample" || kind=="circuit" || kind=="defect") {
        for (auto it=p.analyses.rbegin();it!=p.analyses.rend();++it) {
            const bool matches=kind=="sample" ? AnalysisSample(*it)==sample : kind=="circuit" ?
                p.analysisCircuits.contains(it->id) && p.analysisCircuits.at(it->id).circuit->id==id :
                it->contains("defect") && it->defect.id==id;
            if (matches && !it->graphs.empty()) {graph=it->graphs.at(0); break;}
        }
    }
    const bool sameSample=d.selectedSample==sample;
    d.selectionKind=kind;
    d.selectedSample=sample; d.selectedMeasurement=measurement ? measurement : sameSample && kind!="sample" ? d.selectedMeasurement : 0;
    d.selectedDefect=defect ? defect : sameSample && kind!="sample" ? d.selectedDefect : 0;
    d.selectedCircuit=circuit ? circuit : sameSample && kind!="sample" ? d.selectedCircuit : 0;
    d.selectedAnalysis=analysis;
    ShowGraph(graph);
    analysisDraft.reset(); cvProposal.reset();
    ++d.selectionRevision; ReconcileSelection();
}
sst::ui::plot::PlotViewState CapLabWorkflow::GraphView(pl::Id graph) const {
    if (const auto it=graphViews.find(graph);it!=graphViews.end()) return it->second;
    const auto &p=*Document().project.engine;
    if (!std::holds_alternative<pl::Graph>(p.object(graph).data)) throw std::runtime_error("Expected graph_id.");
    return std::get<pl::Layer>(p.object(p.children(graph).at(0)).data).view;
}
void CapLabWorkflow::StoreGraphView(pl::Id graph, const sst::ui::plot::PlotViewState &value) {
    if (!graph || !value.viewport) return;
    auto &engine=Document().project.engine;
    auto &p=*engine;
    auto layer=p.object(p.children(graph).at(0));
    auto &saved=std::get<pl::Layer>(layer.data).view;
    if (SameStoredView(saved,value)) return;
    const bool hadView=saved.viewport.has_value();
    saved=value;
    if (engine.use_count()>1) engine=CloneEngine(*engine);
    engine->change("Graph view",{std::move(layer)}).apply(*engine);
    if (hadView) Document().Changed();
}
void CapLabWorkflow::ShowGraph(pl::Id graph) {
    auto &p=Document().project;
    if (graph==p.graph) return;
    if (graph) (void)GraphView(graph);
    StoreGraphView(p.graph,view);
    if (p.graph && view.viewport) graphViews[p.graph]=view;
    p.graph=graph; view=graph ? GraphView(graph) : sst::ui::plot::PlotViewState{};
}
}

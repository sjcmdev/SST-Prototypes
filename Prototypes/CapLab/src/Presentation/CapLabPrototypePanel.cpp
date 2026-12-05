#include <format>
#include "IO/ImportScript.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/Presentation/Panels/MeasurementImportPanel.hpp"
#include "sst/plotlab/host/PlotEditing.hpp"
#include "sst/plotlab/host/GraphExportUi.hpp"
#include "Core/dspch.hpp"
#include "Presentation/CapLabPrototypePanel.hpp"
#include "Presentation/SelectionLabel.hpp"
#include "Domain/CapLabCompare.hpp"
#include <imgui.h>
#include "Core/Presentation/Panels/ImportSourceList.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <sst/ui/Plot/ImPlotRenderer.hpp>
#include <cstdlib>
#include <cstdio>
namespace SST::Prototypes::CapLab {
void CapLabPrototypePanel::RenderImport() {
    MeasurementImportPanel panel;if(!panel.Begin())return;
    if(RenderImportProfiles(state->measurementProfile,importProfiles,selectedImportProfile,profileMessage))state->ClearPreview();
    if(!profileMessage.empty())ImGui::TextWrapped("%s",profileMessage.c_str());
    RenderImportVariableRules(state->measurementProfile);
    auto &formats=state->Document().project.importProfiles;
    if (!savedFormat.empty() && !formats.contains(savedFormat)) savedFormat.clear();
    if (sst::ui::widgets::BeginCombo("Saved format",savedFormat.empty() ? "Custom controls" : savedFormat.c_str())) {
        if (ImGui::Selectable("Custom controls",savedFormat.empty())) {savedFormat.clear(); state->ClearPreview();}
        for (const auto &[name,value]:formats) {
            ImGui::PushID(name.c_str());
            if (ImGui::Selectable(name.c_str(),name==savedFormat)) {
                CommandContext context; context.Set("request",Json{{"action","load"},{"name",name}});
                if (commands->Execute(CommandID{"caplab.profile"},std::move(context))) savedFormat=name;
            }
            ImGui::PopID();
        }
        sst::ui::widgets::EndCombo();
    }
    if (sst::ui::widgets::BeginCombo("Target sample",SelectionLabel(state->Document().project,state->importTargetSample,"Create new samples").c_str())) {
        if (ImGui::Selectable("Create new samples",!state->importTargetSample)) state->importTargetSample=0;
        for (const auto &s:state->Document().project.samples) {
            ImGui::PushID(std::to_string(s.id).c_str());
            if (ImGui::Selectable(s.name.c_str(),s.id==state->importTargetSample)) state->importTargetSample=s.id;
            ImGui::PopID();
        }
        sst::ui::widgets::EndCombo();
    }
    auto &doc = state->Document();
    static char targetSampleName[256]="";
    if (!state->importTargetSample) sst::ui::widgets::Text("New sample name (empty = per source)",targetSampleName,sizeof(targetSampleName));
    auto confirmImport=[&] {
        CommandContext context;
        if (!state->importTargetSample && targetSampleName[0]) context.Set("target_sample_name",std::string(targetSampleName));
        (void)commands->Execute(CommandID{"caplab.import"},std::move(context));
    };
    ImGui::Text("%s%s", !doc.path.has_value() ? "Untitled" : doc.path->Utf8().c_str(), doc.IsDirty() ? " (unsaved)" : "");
    ImGui::SeparatorText("Import settings and metadata");
    MeasurementImportOptions options;
    const bool custom=savedFormat.empty();
    if (!custom) options=formats.at(savedFormat).options;
    if (custom) {
    bool comma = state->decimal == ',';
    if (sst::ui::widgets::Checkbox("Decimal comma (semicolon/whitespace columns)", &comma)) state->decimal = comma ? ',' : '.';
    static int profile = 0;
    const char *profiles[] = {"Automatic (file extension)", "Lab AS Cp/Rp (mapped)", "Converted AS C/G", "ProPho DL/CV", "Lab CV", "Lab DLCP raw", "Lab IS Z", "Lab IS C/G", "Lab IS Cp/Rp", "SCAPS .cf", "SCAPS .cv", "ProPho manifest / project"};
    const char *keys[] = {"auto", "lab_as_cp_rp", "converted_as_c_g", "propho_dl", "lab_cv", "lab_dlcp_raw", "lab_is_z", "lab_is_c_g", "lab_is_cp_rp", "scaps_cf", "scaps_cv", "propho_json"};
    if (state->preview && !state->importOptions.empty()) {
        const auto importedProfile=state->importOptions.profile.value_or("");
        for (int i=0;i<IM_ARRAYSIZE(keys);++i) if (importedProfile==keys[i]) profile=i;
    }
    static int mapping[5] = {1,2,3,4,5}, unitChoice[5] = {}, sign = -1, amplitude = 0, asVariant = -1;
    static bool areaKnown = false, temperatureKnown = false, frequencyKnown = false, biasKnown = false, optionalG = false, columnTF = false, maxKnown = false, maxConstant = false;
    static double area = 0, temperature = 0, frequency = 0, bias = 0;
    static char baseDir[1024] = "", biasDefinition[256] = "";
    static int excludeRow = 0;
    static std::vector<int> excluded;
    if (sst::ui::widgets::Combo("Import profile", &profile, profiles, IM_ARRAYSIZE(profiles))) {
        state->ClearPreview();
        for (int i=0;i<5;++i) { mapping[i]=i+1; unitChoice[i]=0; }
        excluded.clear();
    }
    options.profile = keys[profile];
    if (profile) {
        sst::ui::widgets::Checkbox("Area known", &areaKnown);
        if (areaKnown) { sst::ui::widgets::Double("Area (mm2)", &area, .01f, "%.6g"); options.areaM2 = area * 1e-6; }
        sst::ui::widgets::Checkbox("Confirm temperature", &temperatureKnown);
        if (temperatureKnown) { sst::ui::widgets::Double("Temperature (K)", &temperature, .01f, "%.6g"); options.temperatureK = temperature; }
        sst::ui::widgets::Checkbox("Confirm frequency", &frequencyKnown);
        if (frequencyKnown) { sst::ui::widgets::LogValue("Frequency (Hz)", &frequency); options.frequencyHz = frequency; }
        sst::ui::widgets::Checkbox("Confirm bias", &biasKnown);
        if (biasKnown) { sst::ui::widgets::Double("Bias (V)", &bias, .01f, "%.6g"); options.biasV = bias; }
        if (profile == 11) {
            sst::ui::widgets::Text("Manifest base directory (empty = automatic)", baseDir, sizeof(baseDir));
            if (baseDir[0]) options.baseDir = baseDir;
            sst::ui::widgets::Combo("AS columns in manifest / project", &asVariant, "Cp / Rp\0C / G\0");
            if (asVariant >= 0) options.asProfile = asVariant ? "converted_as_c_g" : "lab_as_cp_rp";
        }
        if (profile == 6) {
            sst::ui::widgets::Combo("Input imaginary impedance", &sign, "Im Z\0-Im Z\0");
            if (sign >= 0) options.imaginarySign = sign ? "-ImZ" : "ImZ";
        }
        if (profile == 5) {
            sst::ui::widgets::Combo("Amplitude convention", &amplitude, "Unknown\0peak\0RMS\0peak-to-peak\0");
            if (amplitude) options.amplitudeDefinition = amplitude == 1 ? "peak" : amplitude == 2 ? "RMS" : "peak-to-peak";
            sst::ui::widgets::Text("Bias meaning", biasDefinition, sizeof(biasDefinition));
            if (biasDefinition[0]) options.biasDefinition = biasDefinition;
            sst::ui::widgets::Checkbox("Maximum voltage condition known", &maxKnown);
            if (maxKnown) { sst::ui::widgets::Checkbox("Constant maximum voltage", &maxConstant); options.constantMaximumVoltage = maxConstant; }
            sst::ui::widgets::Checkbox("T and f in columns 4 and 5", &columnTF);
        }
        if (profile == 4) sst::ui::widgets::Checkbox("Map conductance column", &optionalG);
        if (profile <= 8 && profile != 3) {
            std::vector<std::pair<std::string,std::string>> fields;
            if (profile == 4) { fields={{"V","V"},{"C","F"}}; if (optionalG) fields.push_back({"G","S"}); }
            else if (profile == 5) { fields={{"V_bias","V"},{"deltaV","V"},{"C","F"}}; if (columnTF) { fields.push_back({"temperature_K","K"}); fields.push_back({"frequency_Hz","Hz"}); } }
            else if (profile == 6) fields={{"f","Hz"},{"ReZ","Ohm"},{"ImZ","Ohm"}};
            else fields={{"f","Hz"},{"C","F"},{profile == 2 || profile == 7 ? "G" : "Rp",profile == 2 || profile == 7 ? "S" : "Ohm"}};
            for (std::size_t i=0;i<fields.size();++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::Spacing(); ImGui::SeparatorText(fields[i].first.c_str());
                sst::ui::widgets::Int("Source column (1 = first)", &mapping[i]);
                const auto &unit = fields[i].second;
                const std::vector<std::string> choices = unit == "Hz" ? std::vector<std::string>{"Hz","kHz","MHz"} :
                    unit == "F" ? std::vector<std::string>{"F","nF","pF"} : unit == "S" ? std::vector<std::string>{"S","mS","uS"} :
                    unit == "V" ? std::vector<std::string>{"V","mV"} : unit == "Ohm" ? std::vector<std::string>{"Ohm","kOhm"} : std::vector<std::string>{"K"};
                if (unitChoice[i] >= static_cast<int>(choices.size())) unitChoice[i]=0;
                auto unitLabel = [](const std::string &value) { return value == "Ohm" ? "Ω" : value == "kOhm" ? "kΩ" : value.c_str(); };
                if (sst::ui::widgets::BeginCombo("Input unit", unitLabel(choices[unitChoice[i]]))) {
                    for (std::size_t u=0;u<choices.size();++u) if (ImGui::Selectable(unitLabel(choices[u]),unitChoice[i] == static_cast<int>(u))) unitChoice[i]=static_cast<int>(u);
                    sst::ui::widgets::EndCombo();
                }
                if(!options.mapping)options.mapping.emplace();if(!options.units)options.units.emplace();
                options.mapping->insert_or_assign(fields[i].first,mapping[i]-1);
                options.units->insert_or_assign(fields[i].first,choices[unitChoice[i]]);
                ImGui::PopID();
            }
        }
        if (profile != 11) {
            sst::ui::widgets::Int("Source row to exclude", &excludeRow);
            if (ImGui::Button("Exclude row") && excludeRow > 0 && std::find(excluded.begin(),excluded.end(),excludeRow) == excluded.end()) excluded.push_back(excludeRow);
            ImGui::SameLine(); if (ImGui::Button("Clear exclusions")) excluded.clear();
            options.excludeRows = excluded;
            ImGui::Text("Excluded source rows: %zu",excluded.size());for(int row:excluded){ImGui::SameLine();ImGui::Text("%d",row);}
        }
    }
    if (ImGui::TreeNode("Filename / folder candidates")) {
        ImGui::TextWrapped("Rules use {stem_0}, {folder_0}, {parent_folder_0} or custom variables. Candidates never override a header automatically.");
        sst::ui::widgets::Text("Token delimiter",variableDelimiter,sizeof(variableDelimiter));
        sst::ui::widgets::Text("Sample name rule",sampleRule,sizeof(sampleRule));
        sst::ui::widgets::Text("Treatment rule",treatmentRule,sizeof(treatmentRule));
        sst::ui::widgets::Text("Temperature rule (K)",temperatureRule,sizeof(temperatureRule));
        sst::ui::widgets::Text("Frequency rule (Hz)",frequencyRule,sizeof(frequencyRule));
        sst::ui::widgets::Text("Bias rule (V)",biasRule,sizeof(biasRule));
        if(ImGui::Button("Add custom variable"))customVariables.push_back({"variable"+std::to_string(customVariables.size()+1)});
        for(std::size_t i=0;i<customVariables.size();++i) {
            ImGui::PushID(static_cast<int>(i));auto& rule=customVariables[i];
            if(ImGui::TreeNode("variable","%s",rule.name.c_str())) {
                sst::ui::widgets::Text("Variable name",&rule.name);sst::ui::widgets::Text("Variable source",&rule.source);
                int token=rule.tokenIndex+1,start=rule.substringStart+1;
                if(sst::ui::widgets::Int("Token (0 = whole)",&token,1,0,100000))rule.tokenIndex=token-1;
                if(sst::ui::widgets::Int("First character",&start,1,1,100000))rule.substringStart=start-1;
                sst::ui::widgets::Int("Character count",&rule.substringLength,1,-1,100000);
                const bool remove=ImGui::Button("Remove variable");ImGui::TreePop();
                if(remove){customVariables.erase(customVariables.begin()+i);ImGui::PopID();break;}
            }
            ImGui::PopID();
        }
        sst::ui::widgets::Checkbox("Use filename / folder candidates",&useMetadataCandidates);
        ImGui::TreePop();
    }
    options.variableDelimiter=variableDelimiter;
    options.useMetadataCandidates=useMetadataCandidates;
    options.customVariables=customVariables;
    for (const auto &[field,rule]:{std::pair{"sample_name",sampleRule},{"treatment",treatmentRule},{"temperature_K",temperatureRule},{"frequency_Hz",frequencyRule},{"bias_V",biasRule}})
        if(rule[0]){if(!options.metadataRules)options.metadataRules.emplace();options.metadataRules->insert_or_assign(field,rule);}
    } else ImGui::Text("Saved parser profile: %s",options.profile.value_or("automatic").c_str());
    const int selectedProfile=[&] {const auto key=options.profile.value_or(""); return key=="propho_json" ? 11 : 1;}();
    sst::ui::widgets::Text("Format name",formatName,sizeof(formatName));
    if (ImGui::Button("Save named format") && formatName[0]) {
        state->importOptions=options;
        CommandContext context; context.Set("request",Json{{"action","save"},{"name",formatName}});
        (void)commands->Execute(CommandID{"caplab.profile"},std::move(context));
    }
    ImGui::SameLine(); ImGui::BeginDisabled(savedFormat.empty());
    if (ImGui::Button("Delete named format")) {
        CommandContext context; context.Set("request",Json{{"action","delete"},{"name",savedFormat}});
        (void)commands->Execute(CommandID{"caplab.profile"},std::move(context)); savedFormat.clear();
    }
    ImGui::EndDisabled();
    if (ImGui::Button("Read import preview...")) {
        state->importOptions = options;
        CommandContext c; c.Set("recursive",state->recursiveImport);
        (void)commands->Execute(CommandID{"caplab.preview"},std::move(c));
    }
    ImGui::SameLine();
    if (ImGui::Button("Read folders...")) {
        state->importOptions=options;
        CommandContext c; c.Set("recursive",state->recursiveImport);
        (void)commands->Execute(CommandID{"caplab.preview_folder"},std::move(c));
    }
    sst::ui::widgets::Checkbox("Include subfolders", &state->recursiveImport);
    if (!state->sourcePreviews.empty() && ImGui::TreeNode("Series groups (T / f / bias / type)")) {
        const auto number=[](std::optional<double> value){return value?std::format("{}",*value):std::string("null");};
        for (const auto &group:state->ImportGroups()) ImGui::TextWrapped("%s / %s; T=%s K; f=%s Hz; bias=%s V; %zu source blocks",
            group.key.kind.c_str(),group.key.variant.c_str(),number(group.key.temperatureK).c_str(),
            number(group.key.frequencyHz).c_str(),number(group.key.biasV).c_str(),group.sources.size());
        ImGui::TreePop();
    }
    sst::ui::widgets::Checkbox("Confirm metadata conflicts",&state->metadataConfirmed);
    ImGui::TextUnformatted("Ctrl/Shift + click selects several sources. Confirm imports the selected sources as one Undo step.");
    if (ImGui::Button("Save project")) (void)commands->Execute(CommandID{"project.save"});
    if(ImGui::Button("Save import script..."))if(auto path=SaveFileDialog({"Python import script","py"},"imports.py")) {
        std::string error;if(!TextFileIO::Save(*path,ImportHistoryAsPython(doc.project),error))state->status=error;
    }
    if (sst::ui::widgets::BeginCombo("Source measurement",SelectionLabel(doc.project,state->sourceMeasurement,"Select measurement").c_str())) {
        auto choose=[&](pl::Id id) {ImGui::PushID(std::to_string(id).c_str()); if (ImGui::Selectable(SelectionLabel(doc.project,id).c_str(),state->sourceMeasurement==id)) state->sourceMeasurement=id; ImGui::PopID();};
        for (const auto &m:doc.project.measurements) choose(m.at("id").get<pl::Id>());
        for (const auto &m:doc.project.sweeps) choose(m.id);
        sst::ui::widgets::EndCombo();
    }
    ImGui::BeginDisabled(!state->sourceMeasurement || state->activeJob!=0);
    if (ImGui::Button("Preview re-import")) (void)commands->Execute(CommandID{"caplab.reimport"});
    ImGui::SameLine(); if (ImGui::Button("Relink moved source...")) (void)commands->Execute(CommandID{"caplab.relink"});
    ImGui::EndDisabled();
    panel.Preview();
    if (state->sourceDraft) {
        sst::ui::widgets::Checkbox("Confirm metadata conflicts##source-diff",&state->sourceMetadataConfirmed);
        const auto &diff=state->sourceDiff;
        if(state->sourceRelink)ImGui::TextWrapped("Provenance only: %s",diff.source.c_str());
        else {
            ImGui::Text("Rows: %zu -> %zu",diff.oldRows,diff.newRows);
            RenderMeasurementImportDiff(diff.changes,diff.names,diff.units);
            if(diff.changes.localEdits)sst::ui::widgets::Checkbox("Replace imported data after review",&state->sourceReplaceLocal);
            if(diff.changes.gridChanged)sst::ui::widgets::Checkbox("Accept grid invalidation",&state->sourceAcceptGrid,"Clear row references. Undo restores them.");
            if(state->sourceImported && ImGui::Button("Import as New")) {
                state->sourcePreviews.clear();state->preview=state->sourceImported;state->previewRevision=doc.revision;
                state->metadataConfirmed=state->sourceMetadataConfirmed;confirmImport();state->sourceDraft.reset();
            }
        }
    }
    auto renderDetails = [&] {
    if (state->preview) {
        const auto &imported = *state->preview;
        const auto &preview = imported.bundle?imported.metadata:imported.measurement.metadata;
        if(!imported.bundle || (!imported.samples.empty() && !imported.samples.front().measurements.empty())) {
            const auto& m=imported.bundle?imported.samples.front().measurements.front():imported.measurement;
            pl::ImportPlan plan;plan.path=m.metadata.value("source",std::string{});plan.parsedPreview.metadata=m.metadataFields;
            RenderImportMetadata(plan,state->measurementProfile);
        }
        if(!imported.fullyValidated) ImGui::TextWrapped("Sample only; Validate All reads the complete source and bundle before import.");
        if (imported.bundle) {
            ImGui::SeparatorText("Import preview");
            ImGui::TextWrapped("%s",preview.at("source").get<std::string>().c_str());
            if (preview.contains("base_dir")) ImGui::TextWrapped("Base directory: %s",preview.at("base_dir").get<std::string>().c_str());
            if (ImGui::BeginChild("manifest-measurements", ImVec2(0, 300), ImGuiChildFlags_Borders)) {
            for (const auto &sample : imported.samples) {
                ImGui::TextUnformatted(sample.name.c_str());
                if(!sample.areaM2)ImGui::TextUnformatted("Area: unknown");else ImGui::Text("Area: %.6g m2",*sample.areaM2);
                for (const auto &measurement : sample.measurements) {
                    const auto& m=measurement.metadata;
                    ImGui::PushID(&m);
                    ImGui::Text("%s / %s; %zu rows; T=%s K; f=%s Hz",m.at("kind").get<std::string>().c_str(),
                        m.at("variant").get<std::string>().c_str(),m.at("source_rows").size(),
                        m.at("temperature_K").dump().c_str(),m.at("frequency_Hz").dump().c_str());
                    ImGui::Text("Bias=%s V; group type=%s",m.at("bias_V").dump().c_str(),m.at("kind").get<std::string>().c_str());
                    if (m.contains("metadata_candidates")) ImGui::TextWrapped("Filename / folder candidates: %s",m.at("metadata_candidates").dump().c_str());
                    if (m.contains("metadata_conflicts") && !m.at("metadata_conflicts").empty()) ImGui::TextWrapped("Conflicts requiring confirmation: %s",m.at("metadata_conflicts").dump().c_str());
                    ImGui::TextWrapped("Header T=%s; filename T suggestion=%s. Header f=%s; filename f suggestion=%s.",
                        m.at("header_temperature_K").dump().c_str(),m.at("suggested_temperature_K").dump().c_str(),
                        m.at("header_frequency_Hz").dump().c_str(),m.at("suggested_frequency_Hz").dump().c_str());
                    ImGui::TextWrapped("Columns %s; SI units %s",m.at("names").dump().c_str(),m.at("units").dump().c_str());
                    for (const auto &diagnostic : m.at("diagnostics")) ImGui::TextWrapped("Warning: %s",diagnostic.get<std::string>().c_str());
                    if (!m.at("quality").empty()) ImGui::TextWrapped("Invalid values retained with quality flags: %s",m.at("quality").dump().c_str());
                    if (ImGui::TreeNode(m.at("source").get<std::string>().c_str())) {
                        ImGui::TextWrapped("%s",m.dump(2).c_str()); ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
            }
            }
            ImGui::EndChild();
            if (!preview.at("historical").empty()) ImGui::TextUnformatted("Saved ProPho fits, results and selections will be imported as historical.");
            ImGui::TextWrapped("To correct metadata, mapping or units, change import fields and read preview again. Filename values are suggestions only.");
            auto previousOptions=state->importOptions,comparisonOptions=options;
            if(selectedProfile!=11 && !previousOptions.excludeRows)previousOptions.excludeRows.emplace();
            if(selectedProfile!=11 && !comparisonOptions.excludeRows)comparisonOptions.excludeRows.emplace();
            const bool settingsChanged = previousOptions != comparisonOptions || preview.value("decimal",std::string(1,state->decimal)) != std::string(1,state->decimal);
            if (ImGui::Button("Refresh preview with current fields")) {
                const Path source{preview.at("source").get<std::string>()};
                state->importOptions = options; state->Start(Operation::Preview,{},state->previewInputs.empty() ? std::vector<Path>{source} : state->previewInputs,state->previewRecursive);
            }
            ImGui::BeginDisabled(settingsChanged);

            
            ImGui::EndDisabled();
            ImGui::SameLine(); if (ImGui::Button("Discard preview")) state->ClearPreview();
        } else {
        ImGui::SeparatorText("Import preview: lab Cp/Rp (SI)");
        ImGui::TextWrapped("%s", preview.at("source").get<std::string>().c_str());
        ImGui::TextUnformatted("Columns: f [Hz], Cp [F], Rp [Ω]; additional columns kept as source data.");
        ImGui::Text("Header T: %s K; filename suggestion: %s K", preview.at("temperature_K").dump().c_str(),
            preview.at("suggested_temperature_K").dump().c_str());
        ImGui::TextUnformatted("Confirm temperature below; filename is only a suggestion.");
        bool known = state->temperature.has_value();
        if (sst::ui::widgets::Checkbox("Temperature known", &known)) state->temperature = known ? std::optional<double>{300} : std::nullopt;
        if (state->temperature) sst::ui::widgets::Double("Temperature (K)##legacy-preview", &*state->temperature, .01f, "%.6g");
        if (state->temperature && !preview.at("temperature_K").is_null() && *state->temperature != preview.at("temperature_K").get<double>())
            ImGui::TextWrapped("Temperature conflict: confirmation will override header T.");
        const auto& columns = imported.measurement.columns;
        ImGui::Text("%zu points; %zu columns", columns[0]->size(), columns.size());
        if (ImGui::BeginTable("preview", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY, ImVec2(0, 150))) {
            for (auto name : {"Source row", "f (Hz)", "Cp (F)", "Rp (Ω)"}) ImGui::TableSetupColumn(name);
            ImGui::TableHeadersRow();
            ImGuiListClipper clipper; clipper.Begin(static_cast<int>(columns[0]->size()));
            while (clipper.Step()) for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                ImGui::TableNextRow(); ImGui::TableNextColumn();
                ImGui::Text("%zu", preview.at("source_rows").at(row).get<std::size_t>());
                for (int c = 0; c < 3; ++c) { ImGui::TableNextColumn(); ImGui::Text("%.8g", columns[c]->at(row)); }
            }
            ImGui::EndTable();
        }

        
        ImGui::SameLine(); if (ImGui::Button("Discard preview")) state->ClearPreview();
    }
    }
    };
    if (state->sourcePreviews.empty()) renderDetails();
    else {
        std::vector<ImportSourceRow> rows;
        for (const auto &item : state->sourcePreviews)
            rows.push_back({ImportSourceLabel(item.source),item.source.path.Utf8(),item.error ? item.error->technicalDetails : std::string{}});
        int focused=state->previewSourceIndex;
        RenderImportSources(rows,state->selectedSources,focused,[&](int index) {
            state->SelectPreview(index);
            if (state->sourcePreviews[index].error) ImGui::TextWrapped("%s",state->sourcePreviews[index].error->technicalDetails.c_str());
            renderDetails();
        });
    }
    panel.Footer();
    if(state->sourceDraft) {
        const auto& changes=state->sourceDiff.changes;
        const bool canApply=state->sourceRevision==doc.revision && !state->activeJob && (state->sourceRelink || (changes.canApply && (!changes.localEdits || state->sourceReplaceLocal) && (!changes.gridChanged || state->sourceAcceptGrid)));
        if (ImGui::Button("Refresh Preview") || ImportRefreshShortcut()) (void)commands->Execute(CommandID{state->sourceRelink?"caplab.relink":"caplab.reimport"});
        ImGui::SameLine();ImGui::BeginDisabled(!canApply);
        if (ImGui::Button("Apply") || (canApply && sst::ui::widgets::DialogAcceptShortcut())) (void)commands->Execute(CommandID{"caplab.accept_source"});
        ImGui::EndDisabled(); ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImportCancelShortcut()) {state->sourceDraft.reset(); state->sourceDiff={}; auto layout=GetState();layout.visible=false;ApplyState(layout);}
    } else {
    if(ImGui::Button("Validate All")) {state->importOptions=options;state->validateImport=true;state->Start(Operation::Preview,{},state->previewInputs,state->previewRecursive);}
    ImGui::SameLine();
    const bool ready=state->preview && state->preview->fullyValidated && !state->activeJob && state->preview->recipe==state->measurementProfile && state->importOptions==options;
    ImGui::BeginDisabled(!ready);
    if(ImGui::Button("Confirm import") || (ready && sst::ui::widgets::DialogAcceptShortcut()))confirmImport();
    ImGui::EndDisabled();
    if(!ready && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Validate All with the current settings before importing.");
    if(ImportRefreshShortcut()){state->importOptions=options;state->validateImport=true;state->Start(Operation::Preview,{},state->previewInputs,state->previewRecursive);}
    }

}
void CapLabPrototypePanel::RenderExport() {
    const auto& project=state->Document().project;
    bool spatial=false;
    for(auto id:project.engine->children(project.engine->children(project.graph).at(0))) {
        const auto kind=project.engine->series(id).kind;
        spatial |= sst::ui::plot::Is3D(kind) || sst::ui::plot::IsGrid(kind);
    }
    if (!ImGui::CollapsingHeader("Export data and figures",spatial ? ImGuiTreeNodeFlags_None : ImGuiTreeNodeFlags_DefaultOpen)) return;
    auto exportToFile=[&](bool batch, bool data=false) {
        if(!data) {
            auto source=CapLabGraphExportSource(*state,project.graph);
            if(batch)source.all=[owner=state,handle=state->workspace.active,ids=selectedExportGraphs]{
                if(owner->workspace.active!=handle)throw std::invalid_argument("The active project changed; select its graphs before exporting");
                std::vector<GraphExportSource> result;for(auto id:ids)result.push_back(CapLabGraphExportSource(*owner,id));return result;
            };
            OpenGraphExport(std::move(source),false,batch);return;
        }
        state->exportFormat="csv";
        state->exportGraphs.clear();
        if (batch) state->exportGraphs.assign(selectedExportGraphs.begin(),selectedExportGraphs.end());
        (void)commands->Execute(CommandID{"caplab.export"});
    };
    ImGui::BeginDisabled(state->activeJob || !state->view.viewport);
    if (ImGui::Button("Export selected graph...")) exportToFile(false);
    ImGui::EndDisabled();
    ImGui::BeginDisabled(state->activeJob!=0);
    ImGui::SameLine(); if (ImGui::Button("Export CSV / XLSX tables...")) exportToFile(false,true);
    ImGui::EndDisabled();
    if (ImGui::TreeNode("Batch graphs")) {
        ImGui::TextWrapped("Exports use the saved or current ranges and visibility of each graph.");
        const auto& engine=*state->Document().project.engine;
        bool ready=!selectedExportGraphs.empty();
        std::set<pl::Id> graphs;
        for (auto id : engine.children(engine.root())) if (std::holds_alternative<pl::Graph>(engine.object(id).data)) {
            graphs.insert(id);
            ImGui::PushID(std::to_string(id).c_str());
            bool selected=selectedExportGraphs.contains(id);
            if (sst::ui::widgets::Checkbox(engine.object(id).name.c_str(),&selected)) {
                if (selected) selectedExportGraphs.insert(id); else selectedExportGraphs.erase(id);
            }
            ImGui::PopID();
        }
        std::erase_if(selectedExportGraphs,[&](auto id) { return !graphs.contains(id); });
        for (auto id : selectedExportGraphs) ready &= state->GraphView(id).viewport.has_value();
        ImGui::BeginDisabled(state->activeJob || !ready || selectedExportGraphs.empty());
        if (ImGui::Button("Export selected graphs...")) exportToFile(true);
        ImGui::EndDisabled();
        ImGui::TreePop();
    }
}
void CapLabPrototypePanel::RenderBrowser() {
    auto &p=state->Document().project;
    ImGui::BeginDisabled(state->activeJob!=0 || state->analysisDraft.has_value());
    if (sst::ui::widgets::BeginCombo("Graph",p.graph ? p.engine->object(p.graph).name.c_str() : "Select graph")) {
        for (auto id:p.engine->children(p.engine->root())) if (std::holds_alternative<pl::Graph>(p.engine->object(id).data)) {
            ImGui::PushID(std::to_string(id).c_str());
            if (ImGui::Selectable(p.engine->object(id).name.c_str(),id==p.graph)) SelectObject("graph",id);
            ImGui::PopID();
        }
        sst::ui::widgets::EndCombo();
    }
    if (const auto section=std::getenv("SST_CAPLAB_GALLERY_SECTION"))
        ImGui::SetNextItemOpen(std::string_view(section)=="Compare",ImGuiCond_Once);
    if (ImGui::CollapsingHeader("Compare stored data / AS maps")) {
        const char *types[]={"C-V","Mott-Schottky","N_CV(W)","N_DLCP(W)","C-f","G/omega-f","Nyquist","Bode magnitude","Bode phase","AS C(f,T)","AS G/omega(f,T)"};
        sst::ui::widgets::Combo("Measurement plot",&compareType,types,IM_ARRAYSIZE(types));
        const bool asMap=compareType>=9;
        const char *mapViews[]={"Per-temperature 3D lines","3D surface","Heatmap"};
        const char *gridPolicies[]={"Measured grids (no interpolation)","Interpolate in log f (explicit grid)"};
        if (asMap) {
            sst::ui::widgets::Combo("AS view",&asMapView,mapViews,3);
            sst::ui::widgets::Combo("Frequency grid policy",&asMapGrid,gridPolicies,2);
            if (asMapGrid) {
                sst::ui::widgets::LogValue("Grid minimum f (Hz)",&asMapMinHz);
                sst::ui::widgets::LogValue("Grid maximum f (Hz)",&asMapMaxHz);
                sst::ui::widgets::Int("Grid frequency count",&asMapPoints,1,2,1201);
            }
            ImGui::TextWrapped("One sample and bias, distinct confirmed temperatures. Unequal measured grids use 3D lines. Interpolation never extrapolates or fills missing cells.");
        }
        sst::ui::widgets::Text("Filter sample / source / result",&compareFilter);
        ImGui::BeginChild("Compare sources",ImVec2(0,180),ImGuiChildFlags_Borders);
        std::set<pl::Id> measurements,graphs;
        auto choose=[&](pl::Id id,const std::string &label,std::set<pl::Id> &selection) {
            if (!compareFilter.empty() && label.find(compareFilter)==std::string::npos) return;
            ImGui::PushID(std::to_string(id).c_str());
            bool selected=selection.contains(id);
            if (sst::ui::widgets::BeginLabelledRow(label.c_str(),("Source ID: "+std::to_string(id)).c_str())) {
                if (ImGui::Checkbox("##selected",&selected)) {if (selected) selection.insert(id); else selection.erase(id);}
                auto color=sst::ui::plot::ScientificColor(id);
                if (measurements.contains(id)) {const auto m=AnalysisMeasurement(p,id,false); color=SampleTemperatureColor(m.metadata.at("sample_id"),m.metadata.value("temperature_K",Json(nullptr)));}
                const auto key=std::to_string(id);
                if (compareColors.contains(key)) color=compareColors.at(key).get<sst::ui::plot::Color>();
                ImGui::SameLine();
                if (ImGui::ColorEdit4("##colour",color.data(),ImGuiColorEditFlags_NoInputs|ImGuiColorEditFlags_NoLabel)) compareColors[key]=color;
                sst::ui::widgets::EndLabelledRow();
            }
            ImGui::PopID();
        };
        for (const auto &sample:p.samples) {
            auto measurement=[&](pl::Id id) {
                measurements.insert(id);
                choose(id,sample.name+" / "+SelectionLabel(p,id),compareMeasurements);
            };
            for (const auto &m:p.sweeps) if (m.sample_id==sample.id) measurement(m.id);
            for (const auto &m:p.measurements) if (m.at("sample_id")==sample.id) measurement(m.at("id"));
            for (const auto &a:p.analyses) if (AnalysisSample(a)==sample.id) for (const auto &g:a.at("graphs")) {
                const auto id=g.get<pl::Id>(); graphs.insert(id);
                choose(id,sample.name+" / "+p.engine->object(id).name+" / "+a.at("status").get<std::string>(),compareGraphs);
            }
        }
        std::erase_if(compareMeasurements,[&](auto id) {return !measurements.contains(id);});
        std::erase_if(compareGraphs,[&](auto id) {return !graphs.contains(id);});
        ImGui::EndChild();
        ImGui::TextWrapped(asMap ? "AS maps use selected measurements only; clear any analysis graph selections." : "Analysis graphs include Arrhenius defects, Walter spectra and IS. Only identical quantities and scales can share axes.");
        const bool invalidGrid=asMap && asMapGrid && (!std::isfinite(asMapMinHz) || !std::isfinite(asMapMaxHz) || asMapMinHz<=0 || asMapMaxHz<=asMapMinHz || asMapPoints<2 || asMapPoints>1201);
        ImGui::BeginDisabled((compareMeasurements.empty() && compareGraphs.empty()) || invalidGrid || (asMap && (!compareGraphs.empty() || compareMeasurements.size()<2)));
        if (ImGui::Button("Build comparison")) {
            state->analysisOptions={{"plot_type",types[compareType]},{"measurement_ids",compareMeasurements},{"graph_ids",compareGraphs}};
            auto colors=Json::object();
            for (const auto &[key,color]:compareColors.items()) if (compareMeasurements.contains(std::stoull(key)) || compareGraphs.contains(std::stoull(key))) colors[key]=color;
            state->analysisOptions["source_colors"]=colors;
            if (asMap) {
                state->analysisOptions["view_kind"]=asMapView==0?"lines":asMapView==1?"surface":"heatmap";
                state->analysisOptions["grid_policy"]=asMapGrid?"interpolate_log_f":"measured";
                if (asMapGrid) {
                    std::vector<double> grid;
                    for (int i=0;i<asMapPoints;++i) grid.push_back(std::exp(std::lerp(std::log(asMapMinHz),std::log(asMapMaxHz),static_cast<double>(i)/(asMapPoints-1))));
                    grid.front()=asMapMinHz; grid.back()=asMapMaxHz;
                    state->analysisOptions["frequency_Hz"]=grid;
                }
            }
            (void)commands->Execute(CommandID{"caplab.plot"});
        }
        ImGui::EndDisabled(); ImGui::SameLine();
        if (ImGui::Button("Clear sources")) {compareMeasurements.clear(); compareGraphs.clear();}
    }
    if (p.graph && ImGui::CollapsingHeader("Axes / view")) {
        const auto &layer=std::get<pl::Layer>(p.engine->object(p.engine->children(p.graph).at(0)).data);
        int x=layer.spec.x.scale==sst::ui::plot::AxisScale::Log10, y=layer.spec.y.scale==sst::ui::plot::AxisScale::Log10;
        const char *scales[]={"Linear","Log10"};
        bool changed=sst::ui::widgets::Combo("X scale",&x,scales,2);
        changed |= sst::ui::widgets::Combo("Y scale",&y,scales,2);
        if (changed) {
            state->analysisOptions={{"action","view"},{"graph_id",p.graph},{"x_scale",x ? "log10" : "linear"},{"y_scale",y ? "log10" : "linear"}};
            (void)commands->Execute(CommandID{"caplab.plot"});
        }
        if (ImGui::Button("Fit all data")) {
            state->analysisOptions={{"action","view"},{"graph_id",p.graph},{"refit",true}};
            (void)commands->Execute(CommandID{"caplab.plot"});
        }
        const auto plots=p.engine->children(p.engine->children(p.graph).at(0));
        if (!plots.empty() && sst::ui::plot::IsGrid(p.engine->series(plots.front()).kind)) {
            const char *maps[]={"Viridis","Plasma","Greys"};
            bool zero=layer.spec.z.range && (*layer.spec.z.range)[0]<=0 && (*layer.spec.z.range)[1]>=0;
            if (sst::ui::widgets::Checkbox("Include zero (Z / colour)",&zero)) {
                auto automatic=layer.spec; automatic.colorRange.reset();
                auto limits=sst::ui::plot::ColorLimits(p.engine->series(plots.front()).data,automatic);
                limits[0]=std::min(0.,limits[0]); limits[1]=std::max(0.,limits[1]);
                state->analysisOptions={{"action","view"},{"graph_id",p.graph},{"z_range_F",zero?Json(limits):Json(nullptr)},{"color_range_F",zero?Json(limits):Json(nullptr)}};
                (void)commands->Execute(CommandID{"caplab.plot"});
            }
            int cmap=layer.spec.colormap=="Plasma"?1:layer.spec.colormap=="Greys"?2:0;
            bool colorChanged=sst::ui::widgets::Combo("Colour map",&cmap,maps,3);
            bool automatic=!layer.spec.colorRange;
            colorChanged |= sst::ui::widgets::Checkbox("Automatic colour range",&automatic);
            auto range=layer.spec.colorRange.value_or(sst::ui::plot::ColorLimits(p.engine->series(plots.front()).data,layer.spec));
            if (!automatic) {
                colorChanged |= sst::ui::widgets::Double("Colour minimum (F)",&range[0],1e-12f,"%.6g");
                colorChanged |= sst::ui::widgets::Double("Colour maximum (F)",&range[1],1e-12f,"%.6g");
            }
            if (colorChanged) {
                state->analysisOptions={{"action","view"},{"graph_id",p.graph},{"colormap",maps[cmap]},
                    {"color_range_F",automatic?Json(nullptr):Json(range)}};
                (void)commands->Execute(CommandID{"caplab.plot"});
            }
        }
        ImGui::TextWrapped("Drag to pan; wheel to zoom; click legend to hide a curve. Engineering units and logarithmic tick labels are retained in export.");
        ImGui::TextWrapped("3D: drag to rotate the camera; wheel to zoom. Camera and colour range are saved with the graph.");
    }
    ImGui::EndDisabled();
}
void CapLabPrototypePanel::RenderPlot() {
    RenderBrowser();
    auto &doc = state->Document();
    auto &project=state->analysisDraft && state->analysisRevision==doc.revision ? *state->analysisDraft : doc.project;
    if (project.graph) {
        if (!state->analysisDraft) RenderExport();
        else ImGui::TextUnformatted("Preview plot; accepted results remain in the project tree.");
        for (const auto &a:project.analyses) if (std::find(a.at("graphs").begin(),a.at("graphs").end(),Json(project.graph))!=a.at("graphs").end())
            ImGui::Text("%s result: %s",state->analysisDraft ? "Preview" : "Accepted",a.at("status").get<std::string>().c_str());
        for (const auto &c:project.comparisons) if (c.at("graph_id")==project.graph) {
            ImGui::Text("Stored comparison: %s",CompareStatus(project,c).c_str());
            for (const auto &d:c.value("diagnostics",Json::array())) ImGui::TextWrapped("%s",d.get<std::string>().c_str());
        }
        for (const auto& a : project.analyses) if (a.at("type")=="Circuit") {
            const auto& graphs=a.at("graphs");
            if (std::find(graphs.begin(),graphs.end(),Json(project.graph))!=graphs.end()) {
                RenderISTabs(project,a,state->view);
                state->graphViews[project.graph]=state->view;
                if (!state->analysisDraft) state->StoreGraphView(project.graph,state->view);
                return;
            }
        }
        const auto &p = *project.engine;
        auto window=GetState();
        const auto& title=p.object(project.graph).name;
        if (window.shortName!=title) {window.shortName=title; window.longName=title; ApplyState(window);}
        const auto layer = p.children(project.graph).at(0);
        if (!state->view.viewport) state->view=std::get<pl::Layer>(p.object(layer).data).view;
        std::vector<sst::ui::plot::SeriesEntryView> series;
        for (auto id : p.children(layer)) {
            auto entry = p.series(id);
            entry.id = p.object(id).name + "###" + entry.id;
            series.push_back(std::move(entry));
        }
        ImGui::PushID(std::to_string(project.graph).c_str());
        auto spec = std::get<pl::Layer>(p.object(layer).data).spec; spec.customAxes = true;
        auto& editor = plotEditors[project.graph];
        editor.layer=layer;
        if(editor.details) editor.context=pl::describePlotDetails(p,layer);
        else editor.context.graph=0;
        const auto& page=std::get<pl::Graph>(p.object(project.graph).data);
        editor.context.page={page.widthMm,page.heightMm,page.background};
        editor.source=[owner=state](pl::Id sheet) {return pl::describePlotSource(*owner->Document().project.engine,sheet);};
        editor.undo=[history=state->undo] {(void)history->Undo();};
        editor.redo=[history=state->undo] {(void)history->Redo();};
        ConfigurePlotLayout(p,layer,editor);
        editor.layoutEditable=!state->analysisDraft;
        BindGraphExport(editor,CapLabGraphExportSource(*state,project.graph));
        const auto preview=sst::ui::plot::InteractivePreview({ImGui::GetContentRegionAvail().x,ImGui::GetContentRegionAvail().y});
        try {
            ImGui::PushFont(nullptr, 0);
            try {sst::ui::plot::RenderPlot("##cf", spec,series.data(),series.size(),state->view,preview.metrics,preview.size,&editor);}
            catch (...) {ImGui::PopFont();throw;}
            ImGui::PopFont();
        } catch (const std::exception& e) {state->status=e.what();ImGui::TextWrapped("%s",e.what());}
        ImGui::PopID();
        if (state->view.picked && state->view.picked->series==0) {
            for (const auto &a : project.analyses) if (a.at("type")=="AS" && a.at("status")=="valid" &&
                a.at("graphs").at(1)==project.graph && state->view.picked->point<a.at("candidates").size())
                {state->pendingCandidate=a.at("candidates").at(state->view.picked->point); state->pendingCandidate["analysis_id"]=a.at("id");}
            state->view.picked.reset();
        }
        state->graphViews[project.graph]=state->view;
        if (!state->analysisDraft) {
            state->StoreGraphView(project.graph,state->view);
            for (const auto& edit : editor.pending) {
                const auto result = ExecuteCapLabPlotEdit(*state, layer, edit);
                if (!result) editor.error = state->status = result.Error().technicalDetails;
            }
        }
        editor.pending.clear();
    }
}
void CapLabPrototypePanel::RenderContent() {
    if (shownProject!=state->workspace.active) {
        plotEditors.clear();
        savedFormat.clear();
        shownProject=state->workspace.active; compareColors=Json::object(); areaDraft.clear(); treeMeasurements.clear(); compareMeasurements.clear(); compareGraphs.clear(); selectedExportGraphs.clear(); detailsSample=moveTarget=0; selectionSeen=UINT64_MAX;
        selectedCircuit=circuitMeasurement=selectedDefect=fitCircuit=isPlotAnalysis=isPlotGraph=0;
        circuitDocument.clear(); circuitEditor.reset(); modelAutoReady=circuitAutoReady=circuitRecalc=false; isParameters=Json::array(); fitView={}; bodePhaseView={};
    }
    state->ReconcileSelection();
    auto &document=state->Document();
    if (selectionSeen!=document.selectionRevision) {
        selectionSeen=document.selectionRevision;
        if (selectedCircuit!=document.selectedCircuit) {modelAutoReady=false; circuitEditor.reset(); fitCircuit=0;}
        selectedCircuit=document.selectedCircuit; selectedDefect=document.selectedDefect; circuitMeasurement=document.selectedMeasurement;
        previousPreviewOptions.clear(); previewPending.clear();
    }
    ImGui::PushID(std::to_string(state->workspace.active).c_str());

    switch (view) {
    case View::Project: RenderTree(); break;
    case View::Plot: RenderPlot(); break;
    case View::CV: RenderAnalysis(); break;
    case View::AS: RenderAS(); break;
    case View::Walter: ImGui::SetNextItemOpen(true,ImGuiCond_Once); RenderWalter(); break;
    case View::IS: ImGui::SetNextItemOpen(true,ImGuiCond_Once); RenderIS(); break;
    case View::Import: RenderImport(); break;
    }
    ImGui::Spacing(); ImGui::SeparatorText("Status");
    if (state->failure) ImGui::TextWrapped("%s",state->failure->code.c_str());
    ImGui::TextWrapped("%s", state->status.c_str());
    if (state->analysisDraft) {
        const bool stale=state->analysisRevision!=document.revision;
        ImGui::TextWrapped("Preview: %s. Accepted results retain their own status.",stale ? "stale" : "ready");
        ImGui::BeginDisabled(stale || state->activeJob!=0);
        if (ImGui::Button("Accept preview (Undo)")) (void)commands->Execute(CommandID{"caplab.accept_analysis"});
        ImGui::EndDisabled(); ImGui::SameLine();
        if (ImGui::Button("Discard preview")) (void)commands->Execute(CommandID{"caplab.cancel"});
    }
    if (const auto job = state->jobs->GetJob(state->activeJob)) {
        ImGui::TextUnformatted(job->currentStage.c_str());
        ImGui::ProgressBar(job->totalWork > 0 ? job->completedWork / job->totalWork : 0);
        if (ImGui::Button("Cancel")) (void)commands->Execute(CommandID{"caplab.cancel"});
    }
    ImGui::PopID();
}

void CapLabPrototypePanel::PreviewAfterEdit(const Json &options, bool calculate) {
    const std::string type=options.at("type");
    const Json inputs{{"options",options},{"revision",state->Document().inputRevision}};
    if (previousPreviewOptions[type]!=inputs) {previousPreviewOptions[type]=inputs; previewPending.insert(type);}
    if (calculate) previewPending.insert(type);
    if (state->analysisQueued) return;
    if (!previewPending.contains(type) || state->closeRequested || ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left)) return;
    if (state->activeJob) {
        if (state->analysisOptions.value("preview",false) && state->analysisOptions.value("type",std::string{})==options.value("type",std::string{}))
            (void)state->jobs->RequestCancel(state->activeJob);
        return;
    }
    previewPending.erase(type); state->analysisOptions=options; state->analysisOptions["preview"]=true;
    state->analysisQueued=bool(commands->Execute(CommandID{"caplab.analyze"}));
}

}

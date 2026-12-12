#include "PlotWorkflowPanel.hpp"
#include "PlotLabWorkspace.hpp"
#include "PlotTypesPanel.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <sst/ui/Plot/ImPlotRenderer.hpp>
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <imgui.h>
#include <numeric>
#include <sst/plotlab/Tags.hpp>
#include <sst/plotlab/FolderContents.hpp>
#include <sst/plotlab/host/ImPlotSnapshotPainter.hpp>
#include <sst/plotlab/host/PlotExport.hpp>

namespace SST::Prototypes::PlotLab {
namespace w=sst::ui::widgets;
PlotWorkflowPanel::PlotWorkflowPanel(Session& s):session(s),batchAnalysis(*s.document),analysisRevision(s.document->Workflow().panel.StateRevision()) {calibration.xUnit=calibration.yUnit="px";calibration.zUnit="counts";calibration.spec.colorScale=true;}
void PlotWorkflowPanel::OpenMap(pl::Id sheet,plot::SeriesKind kind,std::span<const pl::Id> selected) {
    mapLayer=0;map={};map.worksheet=sheet;map.kind=kind;map.spec.colorScale=true;map.spec.colormap="Viridis";
    auto columns=session.document->project->children(sheet);if(!selected.empty())columns.assign(selected.begin(),selected.end());if(columns.size()>=3) {map.x=columns[0];map.y=columns[1];map.z=columns[2];}
    map.gridColumns=2;mapOpen=true;session.document->Workflow().PreviewMap(map);
}
void PlotWorkflowPanel::EditMap(pl::Id graph) {
    const auto& p=*session.document->project;auto layer=p.children(graph).front();const auto plots=p.children(layer);
    if(plots.size()!=1)throw std::invalid_argument("Select a single-series heatmap layer");const auto& source=std::get<pl::Plot>(p.object(plots.front()).data);
    if(source.kind!=plot::SeriesKind::Heatmap && !plot::Is3D(source.kind))throw std::invalid_argument("Select a heatmap graph");
    map={};map.worksheet=source.worksheet;map.x=source.x;map.y=source.y;map.z=source.z;map.gridColumns=source.gridColumns;map.mask=source.mask;map.spec=std::get<pl::Layer>(p.object(layer).data).spec;map.kind=source.kind;map.name=p.object(graph).name;mapLayer=layer;mapOpen=true;session.document->Workflow().PreviewMap(map);
}
void PlotWorkflowPanel::OpenAnalysis(pl::Id sheet,pl::Id graph) {
    auto& panel=session.document->Workflow().panel;auto recipe=panel.Recipe();
    if(sheet && recipe.worksheet!=sheet) {recipe={};recipe.worksheet=sheet;recipe.id="analysis-"+std::to_string(sheet);recipe.name="Scientific analysis";
        const auto columns=session.document->project->children(sheet);if(columns.size()>=2){recipe.xColumn=columns[0];recipe.yColumn=columns[1];}}
    const auto& p=*session.document->project;
    if(graph) {
        const auto layer=pl::activeLayer(p,graph);auto plots=p.children(layer);auto& selected=session.plotEditors[layer].selected;
        if(!selected.empty()) {const auto id=std::stoull(selected.front());if(std::find(plots.begin(),plots.end(),id)!=plots.end())plots={id};}
        if(!plots.empty()) {const auto& source=std::get<pl::Plot>(p.object(plots.front()).data);recipe.worksheet=source.worksheet;recipe.xColumn=source.x;recipe.yColumn=source.y;recipe.sigmaColumn=source.yError;}
    }
    panel.SetRecipe(std::move(recipe));panel.open=true;
}
void PlotWorkflowPanel::Render() {
    if(frame==ImGui::GetFrameCount())return;frame=ImGui::GetFrameCount();
    auto& workflow=session.document->Workflow();workflow.PollBatch();workflow.panel.Draw();Maps();Templates();Data();Image();batchAnalysis.Draw(workflow);
    if(workflow.panel.StateRevision()!=analysisRevision || workflow.panel.open!=session.document->workflowState.analysisOpen) {session.document->workflowDirty=true;analysisRevision=workflow.panel.StateRevision();session.document->workflowState.analysisOpen=workflow.panel.open;}
}
void PlotWorkflowPanel::Maps() {
    if(!mapOpen)return;ImGui::SetNextWindowSize({620,780},ImGuiCond_FirstUseEver);
    if(ImGui::Begin("Map / contour",&mapOpen)) {
        auto& workflow=session.document->Workflow();const auto& status=workflow.PollMap();
        auto edit=DrawPlotTypesPanel(*session.document->project,map,{},!mapLayer);
        if(edit.changed)Attempt([&]{workflow.PreviewMap(map);});
        if(edit.apply)Attempt([&]{if(mapLayer){session.document->Execute(pl::editMapPlot(*session.document->project,mapLayer,map.spec));session.views[session.document->project->object(mapLayer).parent].dataChanged=true;}else {auto graph=workflow.CreateMap(map);session.Show(graph);}mapOpen=false;});
        if(edit.cancel)mapOpen=false;
        ImGui::TextWrapped("%s",message.empty()?status.message.c_str():message.c_str());
        if(status.project && status.graph) {
            const auto layer=status.project->children(status.graph).front();const auto& spec=std::get<pl::Layer>(status.project->object(layer).data).spec;
            std::vector<plot::SeriesEntryView> entries;for(auto id:status.project->children(layer))entries.push_back(status.project->series(id));
            mapView.dataChanged=edit.changed;plot::PreviewMetrics metrics;metrics.interactive=true;
            plot::RenderPlot("Map preview",spec,entries.data(),entries.size(),mapView,metrics,{0,260});
        }
    }ImGui::End();
}
void PlotWorkflowPanel::Templates() {
    if(!templatesOpen)return;ImGui::SetNextWindowSize({720,760},ImGuiCond_FirstUseEver);
    if(ImGui::Begin("Graph templates / batch",&templatesOpen)) {
        auto& p=*session.document->project;auto& workflow=session.document->Workflow();
        std::erase_if(batchStyleSelected,[&](auto id){return !p.objects().contains(id);});
        auto invalidate=[&]{plan.reset();batchPreview.reset();batchThumbnails.clear();batchSelected.clear();};
        if(plan && (planOwner.lock()!=session.document->project || planRevision!=p.revision()))invalidate();
        if(ImGui::Button("Capture selected graph"))Attempt([&]{graphTemplate=std::make_shared<const pl::GraphTemplate>(pl::captureGraphTemplate(p,session.selected));templateBindings.clear();invalidate();});
        if(ImGui::IsItemHovered())ImGui::SetTooltip("Select a graph in Project Explorer, then capture its construction and style without copying data.");
        ImGui::SameLine();if(ImGui::Button("Load template..."))Attempt([&]{if(auto path=OpenFileDialog({"Graph template","plottemplate"})){graphTemplate=std::make_shared<const pl::GraphTemplate>(pl::loadGraphTemplate(path->Native()));templateBindings.clear();invalidate();}});
        if(graphTemplate) {
            ImGui::Text("Template: %s (v%u)",graphTemplate->name.c_str(),graphTemplate->version());
            if(ImGui::Button("Save template..."))Attempt([&]{if(auto path=SaveFileDialog({"Graph template","plottemplate"},"graph.plottemplate"))pl::saveGraphTemplate(*graphTemplate,path->Native());});
            if(w::Combo("Export format",&batchFormat,"PNG\0JPEG\0SVG\0PDF\0EPS\0"))invalidate();
            if(w::Text("Name pattern",&batchNamePattern,0,"{group}, {book}, {sheet} and any {tag name}. Values come from the source tag resolver; missing or conflicting tags require correction."))invalidate();
            if(w::Double("Width [mm]",&batchWidthMm,.5f) | w::Double("Height [mm]",&batchHeightMm,.5f))invalidate();
            if(ImGui::Button("Output directory..."))Attempt([&]{if(auto path=SaveFileDialog({"Choose a filename in output directory","png"},"batch.png")){outputDirectory=path->Native().parent_path();invalidate();}});
            if(!outputDirectory.empty())ImGui::TextWrapped("Output: %s",Path(outputDirectory).Utf8().c_str());
            if(w::BeginCombo("Workbook",p.objects().contains(batchBook)?p.object(batchBook).name.c_str():"All workbooks")) {
                if(ImGui::Selectable("All workbooks",!batchBook)){batchBook=0;batchSheets.clear();invalidate();}
                for(const auto& [id,o]:p.objects())if(std::holds_alternative<pl::Workbook>(o->data)) {ImGui::PushID(static_cast<int>(id));if(ImGui::Selectable(o->name.c_str(),batchBook==id)){batchBook=id;batchSheets.clear();invalidate();}ImGui::PopID();}
                w::EndCombo();
            }
            auto tagCombo=[&](const char* label,std::string& key) {
                const auto* definition=pl::tagDefinition(p,key);
                const auto caption=key.empty()?"None":definition?definition->name:key;
                if(w::BeginCombo(label,caption.c_str(),0,"Any resolved worksheet tag, including inherited tags. Missing/conflicting values require input.")) {
                    if(ImGui::Selectable("None",key.empty())){key.clear();invalidate();}
                    std::set<std::string> names;for(const auto& [id,o]:p.objects())if(std::holds_alternative<pl::Worksheet>(o->data))for(const auto& name:pl::tagNames(p,id))names.insert(name);
                    for(const auto& name:names) {const auto* d=pl::tagDefinition(p,name);const auto value=d?d->id:name;if(ImGui::Selectable(name.c_str(),key==value)){if(&key==&batchGroupTag && key.empty()){batchExportFiles=false;if(batchNamePattern=="{book}_{sheet}")batchNamePattern="{group}";}key=value;invalidate();}}
                    w::EndCombo();
                }
            };
            tagCombo("One graph per tag",batchGroupTag);tagCombo("Order curves by tag",batchOrderTag);
            if(w::Checkbox("Export files",&batchExportFiles,"Off creates project graphs only. On validates every destination before publication."))invalidate();
            const auto& savedViews=pl::savedTagViews(p);
            const auto saved=std::find_if(savedViews.begin(),savedViews.end(),[&](const auto& v){return v.id==batchTagView;});
            if(w::BeginCombo("Saved tag view",saved==savedViews.end()?"All worksheets":saved->name.c_str())) {
                if(ImGui::Selectable("All worksheets",!batchTagView)){batchTagView=0;batchSheets.clear();invalidate();}
                for(const auto& view:savedViews){ImGui::PushID(static_cast<int>(view.id));if(ImGui::Selectable(view.name.c_str(),batchTagView==view.id)){batchTagView=view.id;batchSheets.clear();invalidate();}ImGui::PopID();}w::EndCombo();
            }
            std::set<pl::Id> viewMatches;
            if(saved!=savedViews.end()){const auto matches=pl::filterTags(p,saved->filter);for(auto id:matches)if(pl::inFolder(p,id,saved->folder))viewMatches.insert(id);}
            if(w::Text("Metadata key",&batchMetadataKey) | w::Text("Metadata value",&batchMetadataValue,0,"Exact value; leave the key empty to show all worksheets.")){batchSheets.clear();invalidate();}
            std::vector<pl::Id> available;
            for(const auto& [id,o]:p.objects())if(std::holds_alternative<pl::Worksheet>(o->data) && (!batchBook || o->parent==batchBook)) {
                bool matches=saved==savedViews.end() || viewMatches.contains(id);
                if(!batchMetadataKey.empty())try {matches=matches && pl::batchPlotMetadata(p,id,batchMetadataKey)==std::optional<std::string>{batchMetadataValue};}
                catch(const std::exception& e){matches=false;ImGui::TextWrapped("%s",e.what());}
                if(matches)available.push_back(id);
            }
            if(ImGui::Button("Select matching sheets")){batchSheets.insert(available.begin(),available.end());invalidate();}
            ImGui::SameLine();if(ImGui::Button("Clear sheets")){batchSheets.clear();invalidate();}
            ImGui::Text("Selected sheets: %zu",batchSheets.size());
            if(ImGui::TreeNode("Input worksheets")) {
            for(auto id:available) {ImGui::PushID(static_cast<int>(id));bool selected=batchSheets.contains(id);const auto caption=p.object(p.object(id).parent).name+" / "+p.object(id).name;
                if(w::Checkbox(caption.c_str(),&selected,"Select this stable worksheet as a template batch input.")){if(selected)batchSheets.insert(id);else batchSheets.erase(id);invalidate();}ImGui::PopID();}
            ImGui::TreePop();}
            if(ImGui::TreeNode("Column mappings")) {
            for(auto sheet:batchSheets)if(p.objects().contains(sheet)) {
                ImGui::PushID(static_cast<int>(sheet));ImGui::Text("Mapping: %s",p.object(sheet).name.c_str());
                for(const auto& ref:graphTemplate->columns) {ImGui::PushID(ref.key.c_str());auto& id=templateBindings[sheet][ref.key];const auto caption=p.objects().contains(id)?p.object(id).name:"Automatic by Long Name / role / units";
                    if(w::BeginCombo((ref.longName.empty()?ref.name:ref.longName).c_str(),caption.c_str(),0,"Explicit stable column binding; sheet, role, units and type are validated at preflight.")) {
                        if(ImGui::Selectable("Automatic",!id)){id=0;invalidate();}
                        for(auto column:p.children(sheet)){ImGui::PushID(static_cast<int>(column));const auto& c=std::get<pl::Column>(p.object(column).data);const auto label=p.object(column).name+(c.longName.empty()?"":" / "+c.longName);if(ImGui::Selectable(label.c_str(),id==column)){id=column;invalidate();}ImGui::PopID();}w::EndCombo();}
                    ImGui::PopID();
                }ImGui::PopID();
            }
            ImGui::TreePop();}
            if(ImGui::Button("Preflight mapping / destinations"))Attempt([&]{
                invalidate();static const char* formats[]={"png","jpg","svg","pdf","eps"};std::vector<pl::BatchPlotInput> inputs;
                if(batchNamePattern.empty() && batchGroupTag.empty())throw std::invalid_argument("Enter a batch name pattern");
                for(auto sheet:batchSheets) {std::map<std::string,pl::Id> overrides;for(const auto& [key,id]:templateBindings[sheet])if(id)overrides.emplace(key,id);inputs.push_back({sheet,{},std::move(overrides)});}
                pl::BatchPlotOptions options;options.namePattern=batchNamePattern;options.groupTag=batchGroupTag;options.orderTag=batchOrderTag;options.exportFiles=batchExportFiles;options.outputDirectory=outputDirectory;options.format=formats[batchFormat];options.sizeMm=std::array<double,2>{batchWidthMm,batchHeightMm};
                plan=pl::planBatchPlots(p,graphTemplate,inputs,options);planRevision=p.revision();planOwner=session.document->project;
            });
            const auto& status=workflow.PollBatch();
            if(plan) {
                ImGui::Text("Graphs: %zu | %s",plan->items.size(),plan->valid()?"Ready":"Needs input");
                if(w::Checkbox("Show thumbnail grid",&batchGrid,"Creates thumbnails only for visible cards; selecting cards limits publication to those graphs."))batchThumbnails.clear();
                if(batchGrid)ThumbnailGrid();
                if(ImGui::Button("Select all graphs")){for(std::size_t i=0;i<plan->items.size();++i)batchSelected.insert(i);}
                ImGui::SameLine();if(ImGui::Button("Clear graph selection"))batchSelected.clear();
                if(!batchGrid)for(std::size_t i=0;i<plan->items.size();++i) {const auto& item=plan->items[i];ImGui::PushID(static_cast<int>(i));
                    ImGui::Text("%s -> %s",item.graphName.c_str(),Path(item.destination.filename()).Utf8().c_str());
                    for(const auto& [key,id]:item.mapping.columns)ImGui::Text("  %s = %llu",key.c_str(),static_cast<unsigned long long>(id));
                    for(const auto& issue:item.mapping.issues)ImGui::TextWrapped("%s",issue.message.c_str());
                    ImGui::BeginDisabled(!item.mapping.valid());
                    if(ImGui::SmallButton("Preview thumbnail"))Attempt([&]{
                        const auto preview=PreviewBatchPlot(p,*plan,i);const auto snapshot=PublicationSnapshot(*preview.project,preview.graph);
                        const auto paper=plot::PublicationPreview(snapshot->widthMm,snapshot->heightMm,{280,180});batchPreviewSize=paper.size;
                        batchPreviewFont=ResolvePlotFontAsset(snapshot->fontFamily,snapshot->fontFile,snapshot->fontWeight,snapshot->fontFaceIndex);
                        batchPreviewFontPx=paper.metrics.ToPixels(float(snapshot->fontSizePt));batchPreviewPixelsPerPoint=paper.metrics.Dpi()/72;
                        batchPreview=std::make_shared<const PlotGeometry::Geometry>(PlotGeometry::Build(*snapshot,int(paper.size.x),int(paper.size.y),paper.metrics.Dpi(),nullptr,true,PlotGeometry::All,&batchPreviewFont));batchPreviewItem=i;
                    });ImGui::EndDisabled();
                    if(batchPreview && batchPreviewItem==i) {
                        const auto paper=ImGui::GetCursorScreenPos();ImGui::GetWindowDrawList()->AddRectFilled(paper,{paper.x+batchPreviewSize.x,paper.y+batchPreviewSize.y},IM_COL32_WHITE);
                        PlotGeometry::ImPlotCanvas canvas{*ImGui::GetWindowDrawList(),paper,batchPreviewFontPx,PlotGeometry::SceneFont(batchPreviewFont,batchPreviewFontPx),batchPreviewPixelsPerPoint};
                        PlotGeometry::Paint(*batchPreview,canvas);ImGui::Dummy(batchPreviewSize);
                    }
                    ImGui::PopID();
                }
                const bool ready=batchSelected.empty()?plan->valid():std::all_of(batchSelected.begin(),batchSelected.end(),[&](auto i){return plan->items.at(i).mapping.valid();});
                ImGui::BeginDisabled(!ready || status.running);
                if(ImGui::Button("Run template batch"))Attempt([&]{static const char* formats[]={"png","jpg","svg","pdf","eps"};auto selected=*plan;if(!batchSelected.empty()){selected.items.clear();for(auto i:batchSelected)selected.items.push_back(plan->items.at(i));}workflow.StartBatch(std::move(selected),formats[batchFormat],session.pythonRoot);batchStyleSelected.clear();});ImGui::EndDisabled();
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Resolve required mappings and output collisions; wait for the current batch to finish.");
            }
            ImGui::BeginDisabled(!status.running);if(ImGui::Button("Cancel batch"))workflow.CancelBatch();ImGui::EndDisabled();
            static const char* stages[]={"Pending","Creating graph","Exporting","Completed","Failed","Cancelled"};
            for(std::size_t i=0;i<status.items.size();++i) {const auto& item=status.items[i];ImGui::PushID(static_cast<int>(i));ImGui::PushID("batch-status");
                ImGui::Text("%s: %s",item.name.c_str(),stages[static_cast<int>(item.stage)]);
                if(item.graph && p.objects().contains(item.graph)){ImGui::SameLine();if(ImGui::SmallButton("Show graph"))session.Show(item.graph);}
                if(!item.message.empty())ImGui::TextWrapped("%s",item.message.c_str());
                if(item.graph && p.objects().contains(item.graph)) {
                    bool selected=batchStyleSelected.contains(item.graph);if(w::Checkbox("Select for style",&selected)){if(selected)batchStyleSelected.insert(item.graph);else batchStyleSelected.erase(item.graph);}
                }
                ImGui::PopID();ImGui::PopID();
            }
            if(!status.graphs.empty()) {
                if(w::BeginCombo("Style source",p.objects().contains(batchStyleSource)?p.object(batchStyleSource).name.c_str():"Choose a graph")) {
                    for(const auto& [id,o]:p.objects())if(std::holds_alternative<pl::Graph>(o->data)){ImGui::PushID(static_cast<int>(id));if(ImGui::Selectable(o->name.c_str(),batchStyleSource==id))batchStyleSource=id;ImGui::PopID();}w::EndCombo();
                }
                ImGui::BeginDisabled(status.running || !p.objects().contains(batchStyleSource) || batchStyleSelected.empty());
                if(ImGui::Button("Apply style to selected"))Attempt([&]{session.document->Execute(pl::pasteFormat(p,pl::getFormat(p,batchStyleSource),{batchStyleSelected.begin(),batchStyleSelected.end()},plot::FormatScope::All));for(auto id:batchStyleSelected)session.views[id].dataChanged=true;});
                ImGui::EndDisabled();if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Choose a source graph and completed graphs above. Applies format once, as one Undo step.");
            }
            for(const auto& error:status.errors)ImGui::TextWrapped("%s",error.c_str());
        }
        ImGui::TextWrapped("%s",message.c_str());
    }ImGui::End();
}
void PlotWorkflowPanel::Data() {
    if(!dataOpen)return;ImGui::SetNextWindowSize({560,540},ImGuiCond_FirstUseEver);
    if(ImGui::Begin("Export worksheet data",&dataOpen)) {
        auto& p=*session.document->project;
        if(p.objects().contains(dataSheet)) {
            for(auto id:p.children(dataSheet)){ImGui::PushID(static_cast<int>(id));bool selected=dataColumns.contains(id);if(w::Checkbox(p.object(id).name.c_str(),&selected,"Export this column with its name and units.")){if(selected)dataColumns.insert(id);else dataColumns.erase(id);}ImGui::PopID();}
            w::Combo("Format",&dataFormat,"CSV\0TSV\0DAT\0");w::Combo("Rows",&rowScope,"All rows\0Visible rows\0Selected rows\0");
            w::Combo("Masks",&maskPolicy,"Preserve flags\0Write missing\0Omit masked rows\0");w::Combo("Missing values",&missingPolicy,"Empty\0NaN\0");
            if(ImGui::Button("Export data..."))Attempt([&]{
                pl::DataExportSelection selection;selection.worksheet=dataSheet;selection.columns={dataColumns.begin(),dataColumns.end()};selection.masks=static_cast<pl::DataMaskPolicy>(maskPolicy);selection.missing=static_cast<pl::DataMissingPolicy>(missingPolicy);
                const auto& sheet=std::get<pl::Worksheet>(p.object(dataSheet).data);
                if(rowScope==0 || (rowScope==1 && sheet.filters.empty())){selection.rows.resize(sheet.rows.size());std::iota(selection.rows.begin(),selection.rows.end(),0);}
                else if(rowScope==1)selection.rows=sheet.visibleRows;
                else {if(p.selection().worksheet!=dataSheet || p.selection().rows.empty())throw std::invalid_argument("Select rows in this worksheet first");for(auto row:p.selection().rows){auto it=std::find(sheet.rows.begin(),sheet.rows.end(),row);if(it!=sheet.rows.end())selection.rows.push_back(it-sheet.rows.begin());}}
                static const char* formats[]={"csv","tsv","dat"};if(auto path=SaveFileDialog({"Worksheet data",formats[dataFormat]},("data."+std::string(formats[dataFormat])).c_str())) {
                    ExportRequest request;request.data=pl::snapshotData(p,selection);request.destination=path->Native();request.format=formats[dataFormat];request.pythonRoot=session.pythonRoot;session.exporting=session.document->Workflow().Export(std::move(request));dataOpen=false;
                }
            });
        }ImGui::TextWrapped("%s",message.c_str());
    }ImGui::End();
}
void PlotWorkflowPanel::ThumbnailGrid() {
    const auto& p=*session.document->project;
    const int columns=std::max(1,int(ImGui::GetContentRegionAvail().x/300));
    const float width=ImGui::GetContentRegionAvail().x/columns,rowHeight=245;
    std::set<std::size_t> visible;
    if(ImGui::BeginChild("Batch thumbnail grid",{0,330},ImGuiChildFlags_Borders)) {
        ImGuiListClipper clipper;clipper.Begin(int((plan->items.size()+columns-1)/columns),rowHeight);
        while(clipper.Step())for(int row=clipper.DisplayStart;row<clipper.DisplayEnd;++row) {
            const auto origin=ImGui::GetCursorPos();
            for(int col=0;col<columns;++col) {
                const auto i=std::size_t(row*columns+col);if(i>=plan->items.size())break;
                visible.insert(i);const auto& item=plan->items[i];ImGui::PushID(static_cast<int>(i));ImGui::SetCursorPos({origin.x+col*width,origin.y});const auto card=ImGui::GetCursorScreenPos();ImGui::PushClipRect(card,{card.x+width-8,card.y+rowHeight-6},true);ImGui::BeginGroup();
                const auto label=item.graphName+"##graph";
                if(ImGui::Selectable(label.c_str(),batchSelected.contains(i),0,{width-12,ImGui::GetFrameHeight()})) {if(!ImGui::GetIO().KeyCtrl)batchSelected.clear();if(!batchSelected.erase(i))batchSelected.insert(i);}
                ImGui::Text("%zu input(s) | %s",item.members.empty()?1:item.members.size(),item.mapping.valid()?"Ready":"Needs input");
                if(!item.mapping.valid()) {ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+width-16);ImGui::TextWrapped("%s",item.mapping.issues.front().message.c_str());ImGui::PopTextWrapPos();}
                else {
                    if(!batchThumbnails.contains(i))Attempt([&]{
                        const auto preview=PreviewBatchPlot(p,*plan,i);const auto snapshot=PublicationSnapshot(*preview.project,preview.graph);
                        const auto paper=plot::PublicationPreview(snapshot->widthMm,snapshot->heightMm,{width-20,180});Thumbnail thumbnail;thumbnail.size=paper.size;
                        thumbnail.font=ResolvePlotFontAsset(snapshot->fontFamily,snapshot->fontFile,snapshot->fontWeight,snapshot->fontFaceIndex);
                        thumbnail.fontPx=paper.metrics.ToPixels(float(snapshot->fontSizePt));thumbnail.pixelsPerPoint=paper.metrics.Dpi()/72;
                        thumbnail.geometry=std::make_shared<const PlotGeometry::Geometry>(PlotGeometry::Build(*snapshot,int(paper.size.x),int(paper.size.y),paper.metrics.Dpi(),nullptr,true,PlotGeometry::All,&thumbnail.font));
                        batchThumbnails.emplace(i,std::move(thumbnail));
                    });
                    if(const auto found=batchThumbnails.find(i);found!=batchThumbnails.end()) {
                        const auto& t=found->second;const auto paper=ImGui::GetCursorScreenPos();ImGui::GetWindowDrawList()->AddRectFilled(paper,{paper.x+t.size.x,paper.y+t.size.y},IM_COL32_WHITE);PlotGeometry::ImPlotCanvas canvas{*ImGui::GetWindowDrawList(),paper,t.fontPx,PlotGeometry::SceneFont(t.font,t.fontPx),t.pixelsPerPoint};
                        PlotGeometry::Paint(*t.geometry,canvas);ImGui::Dummy(t.size);
                    }
                }
                ImGui::EndGroup();ImGui::PopClipRect();ImGui::PopID();
            }
            ImGui::SetCursorPos({origin.x,origin.y+rowHeight});ImGui::Dummy({1,0});
        }
    }ImGui::EndChild();
    std::erase_if(batchThumbnails,[&](const auto& pair){return !visible.contains(pair.first);});
}
void PlotWorkflowPanel::Image() {
    if(!imageOpen)return;ImGui::SetNextWindowSize({620,540},ImGuiCond_FirstUseEver);
    if(ImGui::Begin("Calibrated image map",&imageOpen)) {
        if(ImGui::Button("Choose intensity image..."))Attempt([&]{if(auto path=OpenFileDialog({"Intensity image","png,tif,tiff,jpg,jpeg"}))imageFile=path->Native();});
        ImGui::TextUnformatted(Path(imageFile.filename()).Utf8().c_str());
        w::Double(("First X centre"+plot::UnitSuffix(calibration.xUnit)).c_str(),&calibration.firstX);w::Double(("First Y centre"+plot::UnitSuffix(calibration.yUnit)).c_str(),&calibration.firstY);w::Double(("Pixel step X"+plot::UnitSuffix(calibration.xUnit)).c_str(),&calibration.stepX);w::Double(("Pixel step Y"+plot::UnitSuffix(calibration.yUnit)).c_str(),&calibration.stepY);
        w::Text("X units",&calibration.xUnit);w::Text("Y units",&calibration.yUnit);w::Text("Intensity units",&calibration.zUnit);
        ImGui::TextWrapped("Rows retain image order. Set negative Y step for a downward image axis. Multichannel images require an explicit intensity channel before import.");
        if(ImGui::Button("Create image map"))Attempt([&]{auto grid=LoadIntensityImage(imageFile,calibration);auto graph=session.document->Workflow().CreateImage(std::move(grid));session.Show(graph);imageOpen=false;});
        ImGui::TextWrapped("%s",message.c_str());
    }ImGui::End();
}
}

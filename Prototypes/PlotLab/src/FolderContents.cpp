#include "Vendor/ImGuiNotify/win32Example/fonts/IconsFontAwesome6.h"
#include "PlotLabWorkspace.hpp"
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <algorithm>
#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>

namespace SST::Prototypes::PlotLab {
const char* FolderItemIcon(pl::FolderItemKind kind) {
    constexpr const char* icons[]={ICON_FA_FOLDER,ICON_FA_TABLE,ICON_FA_CHART_LINE,ICON_FA_FILE_CODE,ICON_FA_NOTE_STICKY};
    return icons[static_cast<unsigned>(kind)];
}
namespace {
const char* KindName(pl::FolderItemKind kind) {
    constexpr const char* names[]={"Folder","Workbook","Graph","Script","Note"};
    return names[static_cast<unsigned>(kind)];
}
bool FolderChoice(const char* label,const pl::Project& p,pl::Id& id) {
    bool changed=false;
    if(sst::ui::widgets::BeginCombo(label,p.object(id).name.c_str())) {
        for(const auto& [key,o]:p.objects())if(std::holds_alternative<pl::Folder>(o->data)) {
            ImGui::PushID(std::to_string(key).c_str());
            const auto title=o->name+" ["+std::to_string(key)+"]";
            if(ImGui::Selectable(title.c_str(),key==id)){id=key;changed=true;}
            ImGui::PopID();
        }
        sst::ui::widgets::EndCombo();
    }
    return changed;
}
}
void WorkspacePanel::OpenContentsItem(pl::Id id) {
    const auto& object=state->document->project->object(id);
    if(std::holds_alternative<pl::Folder>(object.data)) {
        contentsFolder=id;contentsView=0;contentsSelection.clear();state->selected=id;
    } else if(std::holds_alternative<pl::Script>(object.data))OpenScript(id);
    else state->Show(id);
}
void WorkspacePanel::SelectContentsItem(pl::Id id,bool extend,bool toggle) {
    if(extend && contentsAnchor) {
        auto first=std::find_if(contentsRows.begin(),contentsRows.end(),[&](const auto& row){return row.id==contentsAnchor;});
        auto last=std::find_if(contentsRows.begin(),contentsRows.end(),[&](const auto& row){return row.id==id;});
        if(first!=contentsRows.end() && last!=contentsRows.end()) {
            if(!toggle)contentsSelection.clear();if(first>last)std::swap(first,last);
            for(;first<=last;++first)contentsSelection.insert(first->id);
        }
    } else {
        if(!toggle)contentsSelection.clear();
        if(toggle && contentsSelection.contains(id))contentsSelection.erase(id);else contentsSelection.insert(id);
        contentsAnchor=id;
    }
    state->selected=id;
}
void WorkspacePanel::ContentsMenu() {
    const bool any=!contentsSelection.empty();
    if(ImGui::MenuItem("Open", "Enter",false,any)) {
        const auto ids=contentsSelection;for(auto id:ids)Attempt([&]{OpenContentsItem(id);});
    }
    // LAP-47: same actions as Ctrl+C / Ctrl+V / Ctrl+D while the list has focus.
    if(ImGui::MenuItem("Copy", "Ctrl+C",false,any))Attempt([&]{CopyWindows({contentsSelection.begin(),contentsSelection.end()});});
    if(ImGui::MenuItem("Paste", "Ctrl+V",false,!windowClipboard.empty()))Attempt([&]{PasteWindows(contentsFolder?contentsFolder:pl::enteredFolder(*state->document->project));});
    if(ImGui::MenuItem("Duplicate", "Ctrl+D",false,any))Attempt([&]{DuplicateWindows({contentsSelection.begin(),contentsSelection.end()});});
    if(ImGui::MenuItem("Rename", "F2",false,contentsSelection.size()==1))RunAction("rename");
    if(ImGui::MenuItem("Move to folder...",nullptr,false,any)){moveFolder=contentsFolder;moveDialog=true;}
    if(ImGui::MenuItem("Delete...", "Delete",false,any)){remove=*contentsSelection.begin();removeColumns={contentsSelection.begin(),contentsSelection.end()};}
    if(ImGui::MenuItem("Tags...",nullptr,false,contentsSelection.size()==1))RunAction("tags");
    if(contentsSelection.size()==1 && std::holds_alternative<pl::Folder>(state->document->project->object(*contentsSelection.begin()).data))
        if(ImGui::MenuItem("Enter subproject"))Attempt([&]{state->EnterSubproject(*contentsSelection.begin());contentsFolder=pl::enteredFolder(*state->document->project);contentsView=0;});
}
void WorkspacePanel::AcceptFolderDrop(pl::Id folder) {
    if(ImGui::BeginDragDropTarget()) {
        if(const auto* payload=ImGui::AcceptDragDropPayload("SST_FOLDER_ITEMS");payload && payload->DataSize>=static_cast<int>(2*sizeof(pl::Id)) && payload->DataSize%sizeof(pl::Id)==0) {
            const auto* ids=static_cast<const pl::Id*>(payload->Data);
            if(ids[0]==state->document->project->id())Attempt([&]{state->document->MoveObjects({ids+1,ids+payload->DataSize/sizeof(pl::Id)},folder);});
        }
        ImGui::EndDragDropTarget();
    }
}
void WorkspacePanel::FolderContents() {
    namespace widgets=sst::ui::widgets;
    auto& p=*state->document->project;const auto scope=pl::enteredFolder(p);
    if(!p.objects().contains(contentsFolder) || !std::holds_alternative<pl::Folder>(p.object(contentsFolder).data) || !pl::inFolder(p,contentsFolder,scope))contentsFolder=scope;
    if(contentsView && std::none_of(pl::savedTagViews(p).begin(),pl::savedTagViews(p).end(),[&](const auto& view){return view.id==contentsView;}))contentsView=0;
    ImGui::PushID("FolderContents");
    if(widgets::BeginCombo("View",contentsView?pl::savedTagView(p,contentsView).name.c_str():"Folder contents")) {
        if(ImGui::Selectable("Folder contents",!contentsView)){contentsView=0;contentsSelection.clear();}
        for(const auto& view:pl::savedTagViews(p)) {
            ImGui::PushID(std::to_string(view.id).c_str());
            if(ImGui::Selectable((view.name+"###saved").c_str(),contentsView==view.id)){contentsView=view.id;contentsSelection.clear();}
            ImGui::PopID();
        }
        widgets::EndCombo();
    }
    if(ImGui::SmallButton("Save tag view...")) {
        viewDraft={};viewDraft.folder=contentsFolder;viewDraft.filter.comparison=pl::TagComparison::Equal;
        if(!pl::tagDefinitions(p).empty())viewDraft.filter.key=pl::tagDefinitions(p).front().name;
        filterValue.clear();filterNumeric=false;filterNumber=0;viewDialog=true;
    }
    if(contentsView) {
        ImGui::SameLine();
        if(ImGui::SmallButton("Edit view...")) {
            viewDraft=pl::savedTagView(p,contentsView);if(const auto* definition=pl::tagDefinition(p,viewDraft.filter.key))viewDraft.filter.key=definition->name;
            filterNumeric=viewDraft.filter.value && std::holds_alternative<double>(*viewDraft.filter.value);
            filterNumber=filterNumeric?std::get<double>(*viewDraft.filter.value):0;
            filterValue=viewDraft.filter.value && !filterNumeric?std::get<std::string>(*viewDraft.filter.value):"";viewDialog=true;
        }
    }
    const auto parent=p.object(contentsFolder).parent;
    if(!contentsView && contentsFolder!=scope){if(ImGui::SmallButton("Up")){contentsFolder=parent;contentsSelection.clear();}ImGui::SameLine();}
    ImGui::TextUnformatted(contentsView?"Live tag results":p.object(contentsFolder).name.c_str());
    bool rebuilt=contentsRevision!=p.revision() || cachedFolder!=contentsFolder || cachedView!=contentsView || cachedScope!=scope;
    if(rebuilt) {
        if(cachedFolder!=contentsFolder || cachedView!=contentsView || cachedScope!=scope){contentsSelection.clear();contentsAnchor=0;}
        contentsRows=pl::folderContents(p,contentsFolder,contentsView);
        std::erase_if(contentsRows,[&](const auto& row){return !pl::inFolder(p,row.id,scope);});
        std::erase_if(contentsSelection,[&](auto id){return std::none_of(contentsRows.begin(),contentsRows.end(),[&](const auto& row){return row.id==id;});});
        if(std::none_of(contentsRows.begin(),contentsRows.end(),[&](const auto& row){return row.id==contentsAnchor;}))contentsAnchor=0;
        contentsRevision=p.revision();cachedFolder=contentsFolder;cachedView=contentsView;cachedScope=scope;
    }
    ImGui::TextDisabled("%zu items | %zu selected",contentsRows.size(),contentsSelection.size());
    const auto tableHeight=std::max(80.f,ImGui::GetContentRegionAvail().y-ImGui::GetTextLineHeightWithSpacing()*3);
    if(ImGui::BeginTable("Items",4,ImGuiTableFlags_BordersOuter|ImGuiTableFlags_RowBg|ImGuiTableFlags_Resizable|ImGuiTableFlags_Hideable|ImGuiTableFlags_Sortable|ImGuiTableFlags_ScrollY|ImGuiTableFlags_ScrollX,{0,tableHeight},ImGui::GetContentRegionAvail().x)) {
        ImGui::TableSetupColumn("Name",ImGuiTableColumnFlags_WidthStretch|ImGuiTableColumnFlags_DefaultSort,1,0);
        ImGui::TableSetupColumn("Type",ImGuiTableColumnFlags_WidthFixed,80,1);
        ImGui::TableSetupColumn("Folder",ImGuiTableColumnFlags_WidthFixed|ImGuiTableColumnFlags_DefaultHide,100,2);
        ImGui::TableSetupColumn("ID",ImGuiTableColumnFlags_WidthFixed|ImGuiTableColumnFlags_DefaultHide,60,3);
        ImGui::TableSetupScrollFreeze(0,1);ImGui::TableHeadersRow();
        if(auto* sort=ImGui::TableGetSortSpecs();sort && sort->SpecsCount && (sort->SpecsDirty || rebuilt)) {
            const auto spec=sort->Specs[0];
            std::sort(contentsRows.begin(),contentsRows.end(),[&](const auto& a,const auto& b){
                int order=0;
                // ImGui's string comparator returns str2 - str1.
                if(spec.ColumnUserID==0)order=-ImStricmp(a.name.c_str(),b.name.c_str());
                else if(spec.ColumnUserID==1)order=-ImStricmp(KindName(a.kind),KindName(b.kind));
                else if(spec.ColumnUserID==2)order=-ImStricmp(p.object(a.folder).name.c_str(),p.object(b.folder).name.c_str());
                else order=a.id<b.id?-1:a.id>b.id?1:0;
                if(!order)order=a.id<b.id?-1:a.id>b.id?1:0;
                return spec.SortDirection==ImGuiSortDirection_Descending?order>0:order<0;
            });sort->SpecsDirty=false;
        }
        pl::Id open=0;
        ImGuiListClipper clipper;clipper.Begin(static_cast<int>(contentsRows.size()));
        while(clipper.Step())for(int i=clipper.DisplayStart;i<clipper.DisplayEnd;++i) {
            const auto& row=contentsRows[i];ImGui::PushID(std::to_string(row.id).c_str());
            ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);
            const auto textPos=ImGui::GetCursorScreenPos();
            const auto rowLabel="##item:"+std::to_string(row.id);
            const bool clicked=ImGui::Selectable(rowLabel.c_str(),contentsSelection.contains(row.id),ImGuiSelectableFlags_SpanAllColumns|ImGuiSelectableFlags_AllowDoubleClick,{0,ImGui::GetTextLineHeight()});
            if(ImGui::IsItemHovered())ImGui::SetTooltip("%s\nFolder: %s\nID: %llu",row.name.c_str(),p.object(row.folder).name.c_str(),static_cast<unsigned long long>(row.id));
            if(clicked){SelectContentsItem(row.id,ImGui::GetIO().KeyShift,ImGui::GetIO().KeyCtrl);if(ImGui::IsMouseDoubleClicked(0))open=row.id;}
            if(ImGui::BeginDragDropSource()) {
                if(!contentsSelection.contains(row.id))SelectContentsItem(row.id,false,false);
                std::vector<pl::Id> ids{p.id()};ids.insert(ids.end(),contentsSelection.begin(),contentsSelection.end());
                ImGui::SetDragDropPayload("SST_FOLDER_ITEMS",ids.data(),ids.size()*sizeof(pl::Id));
                ImGui::Text("Move %zu objects",contentsSelection.size());ImGui::EndDragDropSource();
            }
            if(row.kind==pl::FolderItemKind::Folder)AcceptFolderDrop(row.id);
            if(ImGui::IsItemClicked(ImGuiMouseButton_Right)){if(!contentsSelection.contains(row.id))SelectContentsItem(row.id,false,false);state->selected=row.id;}
            if(row.id==state->selected && ImGui::IsWindowFocused() && ImGui::GetIO().KeyShift && ImGui::IsKeyPressed(ImGuiKey_F10))ImGui::OpenPopup("Actions");
            if(ImGui::BeginPopupContextItem("Actions")){ContentsMenu();ImGui::EndPopup();}
            {const auto label=std::string(FolderItemIcon(row.kind))+" "+row.name;ImGui::GetWindowDrawList()->AddText(textPos,ImGui::GetColorU32(ImGuiCol_Text),label.c_str());}
            ImGui::TableSetColumnIndex(1);ImGui::TextUnformatted(KindName(row.kind));
            ImGui::TableSetColumnIndex(2);ImGui::TextUnformatted(p.object(row.folder).name.c_str());
            ImGui::TableSetColumnIndex(3);ImGui::Text("%llu",static_cast<unsigned long long>(row.id));
            ImGui::PopID();
        }
        contentsFocused=ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetIO().WantTextInput;
        if(contentsFocused && !ImGui::IsPopupOpen("",ImGuiPopupFlags_AnyPopupId)) {
            const auto& io=ImGui::GetIO();
            if(io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A)){for(const auto& row:contentsRows)contentsSelection.insert(row.id);}
            if(ImGui::IsKeyPressed(ImGuiKey_Escape))contentsSelection.clear();
            if(!contentsSelection.empty()) {
                if(ImGui::IsKeyPressed(ImGuiKey_Enter))open=state->selected;
                if(ImGui::IsKeyPressed(ImGuiKey_F2) && contentsSelection.size()==1)RunAction("rename");
                if(ImGui::IsKeyPressed(ImGuiKey_Delete)){remove=*contentsSelection.begin();removeColumns={contentsSelection.begin(),contentsSelection.end()};}
            }
            int direction=ImGui::IsKeyPressed(ImGuiKey_DownArrow)?1:ImGui::IsKeyPressed(ImGuiKey_UpArrow)?-1:0;
            if(direction && !contentsRows.empty()) {
                auto it=std::find_if(contentsRows.begin(),contentsRows.end(),[&](const auto& row){return row.id==state->selected;});
                const auto index=it==contentsRows.end()?0:std::clamp(static_cast<int>(it-contentsRows.begin())+direction,0,static_cast<int>(contentsRows.size())-1);
                SelectContentsItem(contentsRows[index].id,io.KeyShift,io.KeyCtrl);
                ImGui::SetScrollY(index*ImGui::GetTextLineHeightWithSpacing());
            }
        }
        if(ImGui::IsWindowHovered() && ImGui::IsMouseClicked(0) && !ImGui::IsAnyItemHovered())contentsSelection.clear();
        ImGui::EndTable();
        if(open)Attempt([&]{OpenContentsItem(open);});
    }
    ImGui::PopID();
}
void WorkspacePanel::FolderDialogs() {
    namespace widgets=sst::ui::widgets;
    auto& doc=*state->document;auto& p=*doc.project;
    if(moveDialog){ImGui::OpenPopup("Move to folder");moveDialog=false;}
    ImGui::SetNextWindowSize({460,0},ImGuiCond_Appearing);
    if(ImGui::BeginPopupModal("Move to folder",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
        if(!p.objects().contains(moveFolder))moveFolder=pl::enteredFolder(p);
        FolderChoice("Destination",p,moveFolder);
        ImGui::Text("%zu selected objects; one Undo step",contentsSelection.size());
        if(ImGui::Button("Move"))Attempt([&]{doc.MoveObjects({contentsSelection.begin(),contentsSelection.end()},moveFolder);ImGui::CloseCurrentPopup();});
        ImGui::SameLine();if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape))ImGui::CloseCurrentPopup();
        ImGui::TextWrapped("%s",state->status.c_str());ImGui::EndPopup();
    }
    if(viewDialog){ImGui::OpenPopup("Saved tag view");viewDialog=false;}
    ImGui::SetNextWindowSize({460,0},ImGuiCond_Appearing);
    if(ImGui::BeginPopupModal("Saved tag view",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
        widgets::Text("Name",&viewDraft.name);
        if(!p.objects().contains(viewDraft.folder))viewDraft.folder=pl::enteredFolder(p);
        FolderChoice("Folder (recursive)",p,viewDraft.folder);
        widgets::Text("Tag",&viewDraft.filter.key,0,"Any project tag name; the view follows its stable definition ID.");
        int comparison=static_cast<int>(viewDraft.filter.comparison);
        widgets::Combo("Comparison",&comparison,"Equal\0Greater\0Less\0Missing\0Conflict\0");viewDraft.filter.comparison=static_cast<pl::TagComparison>(comparison);
        if(viewDraft.filter.comparison<=pl::TagComparison::Less) {
            widgets::Checkbox("Numeric value",&filterNumeric);
            if(filterNumeric)widgets::Double("Value",&filterNumber,.1f,"%.9g","Value in the unit below. Ctrl+click to type exactly.");
            else widgets::Text("Value",&filterValue);
            widgets::Text("Unit",&viewDraft.filter.unit);
        }
        if(ImGui::Button("Save view"))Attempt([&]{
            viewDraft.filter.value.reset();
            if(viewDraft.filter.comparison<=pl::TagComparison::Less)viewDraft.filter.value=filterNumeric?pl::MetadataValue{filterNumber}:pl::MetadataValue{filterValue};
            contentsView=doc.SaveTagView(viewDraft);contentsSelection.clear();ImGui::CloseCurrentPopup();
        });
        ImGui::SameLine();if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape))ImGui::CloseCurrentPopup();
        if(viewDraft.id){ImGui::SameLine();if(ImGui::Button("Delete view"))Attempt([&]{doc.RemoveTagView(viewDraft.id);contentsView=0;ImGui::CloseCurrentPopup();});}
        ImGui::TextWrapped("%s",state->status.c_str());ImGui::EndPopup();
    }
}
void WorkspacePanel::NoteWindows() {
    auto& doc=*state->document;auto& p=*doc.project;
    for(auto it=state->notes.begin();it!=state->notes.end();) {
        const auto id=*it++;if(!p.objects().contains(id) || !std::holds_alternative<pl::Note>(p.object(id).data) || !pl::windowInSubproject(p,id))continue;
        const auto& object=p.object(id);bool open=true;
        const auto title="Note: "+object.name+"###Note: "+std::to_string(p.id())+":"+std::to_string(id);
        ImGui::SetNextWindowSize({580,420},ImGuiCond_FirstUseEver);
        windows.Render(title,open,0,[&]{
            auto text=std::get<pl::Note>(p.object(id).data).text;
            if(!noteGestures[id])noteGestures[id]=++noteGesture;
            if(ImGui::InputTextMultiline("##text",&text,{-1,-1}))Attempt([&]{doc.SetNote(id,std::move(text),noteGestures[id]);});
            if(ImGui::IsItemDeactivated())noteGestures[id]=0;
            if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))state->selected=id;
        },false,contentDock,layoutRebuilt,PanelKind::Document);
        if(!open)state->notes.erase(id);
    }
}
}

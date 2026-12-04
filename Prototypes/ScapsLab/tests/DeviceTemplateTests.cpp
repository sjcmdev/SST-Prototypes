#include <gtest/gtest.h>
#include "Workflow.hpp"
#include "Commands/Commands.hpp"
#include "Library/PythonLibrary.hpp"
#include "Io.hpp"
#include <thread>
using namespace SST;
using namespace SST::ScapsLab;
namespace Lib=SST::ScapsLab::Library;
namespace {
void Finish(Workflow& w){const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(60);while(w.Pending() && std::chrono::steady_clock::now()<end){w.OnUpdate(0);std::this_thread::sleep_for(std::chrono::milliseconds(1));}ASSERT_FALSE(w.Pending());}
void Do(Workflow& w,Lib::Request r){ASSERT_TRUE(w.Exec(Cmd::LibraryOperation::Make(std::move(r))).value("ok",false));Finish(w);ASSERT_TRUE(w.library.errorCode.empty())<<w.library.message;}
std::filesystem::path Evidence(const char* name){const auto env=std::getenv("ASSETS1_EVIDENCE");auto p=(env?std::filesystem::path(env):std::filesystem::path("build/device-tests"))/name;std::filesystem::create_directories(p);return p;}
}
TEST(DeviceTemplates,SaveNewRevisionSnapshotsUndoAndNoImplicitUpdate){
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.lightResponse=true;
    auto d=std::make_shared<ProjectDraft>(*MakeDeviceTemplate("PV cell"));d->classification.tags={"CIGS","owner"};d->project.left_contact.flat_band=false;d->project.left_contact.phi_m_eV=4.8;d->project.illumination.uniform_generation_m3s=3e26;
    AddDraftDefect(*d,0,false);AddDraftDefect(*d,0,true);w.Current().SetDraft(d);
    Lib::Request save;save.action=Lib::Action::SaveDevice;save.libraryId="user";save.metadata.name="Owner device";save.metadata.tags={"CIGS"};save.metadata.description="My stack";save.metadata.collection="Devices/CIGS";Do(w,save);
    const auto first=w.library.selected;ASSERT_TRUE(first);EXPECT_EQ(first->version,1u);EXPECT_EQ(first->meta.tags,save.metadata.tags);EXPECT_EQ(first->meta.description,"My stack");
    ASSERT_TRUE(w.Exec(Cmd::Undo{}).value("ok",false));EXPECT_TRUE(w.library.state->libraries.at("user").catalog.Items().empty());ASSERT_TRUE(w.Exec(Cmd::Redo{}).value("ok",false));
    Lib::Request create;create.action=Lib::Action::NewDevice;create.libraryId="user";create.itemId=first->meta.id;create.version=1;const auto count=w.project.devices.size();Do(w,create);
    ASSERT_EQ(w.project.devices.size(),count+1);EXPECT_EQ(w.Current().name,first->meta.name);const auto created=w.Current().draft;
    EXPECT_EQ(ProjectNumbers(created->project),ProjectNumbers(d->project));EXPECT_EQ(created->classification,d->classification);EXPECT_EQ(created->project.layers[0].defects.size(),1u);EXPECT_EQ(created->project.interface_defects.size(),1u);EXPECT_EQ(created->project.left_contact.phi_m_eV,4.8);EXPECT_TRUE(created->project.illumination.enabled);
    EXPECT_EQ(created->assetUses.back().source,(Assets::Reference{"user",first->meta.id,1}));
    auto edited=std::make_shared<ProjectDraft>(*created);edited->project.layers[0].material.Eg_eV=1.3;w.Current().SetDraft(edited);save.metadata.collection.clear();Do(w,save);
    const auto latest=w.library.selected;EXPECT_EQ(latest->meta.collection,"Devices/CIGS");EXPECT_EQ(latest->meta.id,first->meta.id);EXPECT_EQ(latest->version,2u);Lib::Request compare;compare.action=Lib::Action::Compare;compare.libraryId="user";compare.itemId=first->meta.id;compare.version=1;Do(w,compare);EXPECT_FALSE(w.library.comparison.empty());EXPECT_EQ(std::get<Lib::Device>(*first->payload).value.layers[0].material.Eg_eV,d->project.layers[0].material.Eg_eV);
    EXPECT_EQ(created->project.layers[0].material.Eg_eV,d->project.layers[0].material.Eg_eV);EXPECT_TRUE(Lib::UpdateAvailable(created->assetUses.back(),w.library.state->libraries.at("user").catalog));
    auto current=std::make_shared<ProjectDraft>(*created);current->project.layers[0].thickness_m=7e-6;w.Current().SetDraft(current);Lib::Request inspect;inspect.libraryId="user";inspect.itemId=latest->meta.id;Do(w,inspect);EXPECT_EQ(w.Current().draft,current);
}
TEST(DeviceTemplates,ComposeKeepsDuplicateOccurrencesContactsAndOneUndo){
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.lightResponse=true;const auto previous=w.Current().id;const auto count=w.project.devices.size();
    Lib::Request r;r.action=Lib::Action::ComposeDevice;r.metadata.name="Three layers";r.layers={{"sst-examples","si-layer",1},{"sst-examples","si-layer",1},{"sst-examples","si-layer",1}};r.leftContact.flat_band=false;r.leftContact.phi_m_eV=4.7;r.rightContact.Sn_mps=123;
    Do(w,r);EXPECT_EQ(w.project.devices.size(),count+1);const auto draft=w.Current().draft;ASSERT_EQ(draft->layers.size(),3u);ASSERT_EQ(draft->assetUses.size(),3u);EXPECT_NE(draft->layers[0].id,draft->layers[1].id);EXPECT_NE(draft->assetUses[0].target,draft->assetUses[1].target);EXPECT_FALSE(draft->project.left_contact.flat_band.value_or(true));EXPECT_EQ(draft->project.right_contact.Sn_mps,123);
    ASSERT_TRUE(w.Exec(Cmd::Undo{}).value("ok",false));EXPECT_EQ(w.project.devices.size(),count);EXPECT_EQ(w.Current().id,previous);ASSERT_TRUE(w.Exec(Cmd::Redo{}).value("ok",false));EXPECT_EQ(w.project.devices.size(),count+1);
    std::swap(r.layers[0],r.layers[2]);r.layers.pop_back();Do(w,r);EXPECT_EQ(w.Current().draft->layers.size(),2u);
    r.layers={{"sst-examples","si-default",1}};ASSERT_TRUE(w.Exec(Cmd::LibraryOperation::Make(r)).value("ok",false));Finish(w);EXPECT_FALSE(w.library.errorCode.empty());EXPECT_EQ(w.Current().draft->layers.size(),2u);
}
TEST(DeviceTemplates,MissingLiteratureValuesSurviveFilesSaveAndOwnerAcceptance){
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.lightResponse=true;const auto& catalog=w.library.state->libraries.at("cigs-literature-libdata1").catalog;auto source=catalog.Find("cds-ou2013");const auto& layer=std::get<Lib::Layer>(*source->payload);ASSERT_FALSE(layer.missingParameters.empty());
    Lib::Request r;r.action=Lib::Action::ComposeDevice;r.layers={{catalog.id,"zno-za2021",1},{catalog.id,"cds-za2021",1},{catalog.id,"cigs-za2021-x030",1}};Do(w,r);EXPECT_EQ(w.Current().draft->layers.size(),3u);EXPECT_THROW(Lib::ValidateLinks(*w.Current().draft,*w.library.state),Assets::Error);
    r.layers={{catalog.id,source->meta.id,1}};Do(w,r);ASSERT_FALSE(w.Current().draft->parameterGaps.empty());EXPECT_THROW(Lib::ValidateLinks(*w.Current().draft,*w.library.state),Assets::Error);
    auto result=w.Exec(Cmd::RecalculateLive::Make(ActionKind::Iv));EXPECT_FALSE(result.value("ok",true));EXPECT_NE(result.dump().find("missing"),std::string::npos);
    auto duplicate=*w.Current().draft;const auto gaps=duplicate.parameterGaps.size();EditLayer(duplicate,"add");EXPECT_EQ(duplicate.parameterGaps.size(),gaps*2);EXPECT_NE(duplicate.parameterGaps.front().layerId,duplicate.parameterGaps.back().layerId);
    const auto document=DraftDocument(*w.Current().draft);const auto round=DraftFromDocument(document);EXPECT_EQ(round->parameterGaps,w.Current().draft->parameterGaps);EXPECT_EQ(DraftDocument(*round),document);
    Lib::Request save;save.action=Lib::Action::SaveDevice;save.metadata.name="Incomplete literature stack";Do(w,save);const auto item=w.library.selected;
    for(const auto* name:{"device.sstlibrary.yaml","device.sstlibrary.json"}){const auto path=Evidence("missing")/name;if(std::filesystem::exists(path))std::filesystem::remove(path);Lib::Save(w.library.state->libraries.at("user").catalog,path);auto loaded=Lib::Load(path).catalog.Find(item->meta.id);ASSERT_TRUE(std::get<Lib::Device>(*loaded->payload).snapshot);EXPECT_EQ(std::get<Lib::Device>(*loaded->payload).snapshot->parameterGaps,round->parameterGaps);}
    auto accepted=std::make_shared<ProjectDraft>(*round);for(auto& gap:accepted->parameterGaps){gap.accepted=true;gap.acceptedValue=ProjectParameter(accepted->project,"layers[0]."+gap.path);}ASSERT_TRUE(w.Exec(Cmd::EditDocument::Make(accepted)).value("ok",false));Finish(w);EXPECT_NO_THROW(Lib::ValidateLinks(*w.Current().draft,*w.library.state));ASSERT_TRUE(w.Exec(Cmd::Undo{}).value("ok",false));EXPECT_THROW(Lib::ValidateLinks(*w.Current().draft,*w.library.state),Assets::Error);
}
TEST(DeviceTemplates,ProjectReopensWithoutSourceAndOldDocumentRoundTrips){
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.lightResponse=true;w.Current().SetDraft(MakeDeviceTemplate("pn"));const auto dir=Evidence("offline");auto state=std::make_shared<Lib::State>(*w.library.state);auto catalog=Lib::Empty("external","External");Assets::Metadata meta;meta.id="device";meta.name="Detached source";auto snapshot=MakeDeviceTemplate("pin");catalog.Create(meta,std::make_shared<const Lib::Payload>(Lib::Device{snapshot->project,snapshot->classification,snapshot}));state->libraries.emplace(catalog.id,Lib::Mounted{catalog,{}});w.library.state=state;
    Lib::Request r;r.action=Lib::Action::NewDevice;r.libraryId="external";r.itemId="device";Do(w,r);const auto document=DraftDocument(*w.Current().draft);auto offline=std::make_shared<Lib::State>(*w.library.state);offline->libraries.erase("external");w.library.state=offline;
    const auto path=dir/"offline.scapslab";ASSERT_TRUE(w.Exec(Cmd::SaveProject::Make(path.string(),false)).value("ok",false));Finish(w);ASSERT_TRUE(w.response.value("ok",false))<<w.status;
    Workflow loaded(CreateRef<JobSystem>(nullptr,1));loaded.lightResponse=true;ASSERT_TRUE(loaded.Exec(Cmd::LoadProject::Make(path.string())).value("ok",false));Finish(loaded);EXPECT_TRUE(loaded.response.value("ok",false))<<loaded.status;EXPECT_EQ(DraftDocument(*loaded.Current().draft),document);EXPECT_FALSE(loaded.library.state->libraries.contains("external"));EXPECT_NO_THROW(Lib::ValidateLinks(*loaded.Current().draft,*loaded.library.state));
    const auto old=DraftDocument(*DraftFromProject(scaps_core::make_default_device_project()));EXPECT_FALSE(old.contains("asset_uses"));EXPECT_FALSE(old.contains("parameter_gaps"));EXPECT_EQ(DraftDocument(*DraftFromDocument(old)),old);
}
TEST(DeviceTemplates,PythonBoundaryUsesTheSameTypedRequests){
    const auto save=Lib::Python::ReadRequest({{"action","save_device"},{"metadata",{{"name","CIGS"},{"tags",{"CIGS"}},{"description","Owner stack"}}}});EXPECT_EQ(save.action,Lib::Action::SaveDevice);EXPECT_TRUE(save.metadata.id.empty());
    const auto compose=Lib::Python::ReadRequest({{"action","compose_device"},{"layers",{{{"library_id","sst-examples"},{"item_id","si-layer"},{"version",1}}}},{"left_contact",{{"flat_band",false},{"phi_m_eV",4.8},{"Sn_m_s",".inf"}}}});EXPECT_TRUE(std::isinf(compose.leftContact.Sn_mps));EXPECT_EQ(compose.layers.size(),1u);EXPECT_EQ(compose.leftContact.phi_m_eV,4.8);
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.lightResponse=true;w.Current().SetDraft(MakeDeviceTemplate("pn"));Do(w,save);Do(w,compose);EXPECT_EQ(w.Current().draft->layers.size(),1u);
}

namespace {
std::shared_ptr<const ProjectDraft> LegacyDeviceTemplate(const std::string& name) {
    if(std::none_of(std::begin(DeviceTemplates),std::end(DeviceTemplates),[&](const char* t){return name==t;}))throw std::invalid_argument("Unknown device template: "+name);
    auto project=scaps_core::make_default_device_project();project.case_id=name;project.interface_defects.clear();
    const auto silicon=project.layers.front();project.layers.clear();
    const std::string sequence=name=="npn"?"npn":name=="pnp"?"pnp":name=="pin"?"pin":name=="MOS capacitor" || name=="Schottky"?"p":"pn";
    for(char kind:sequence){auto layer=silicon;layer.name=std::string(1,kind)+"-Si";layer.thickness_m=1e-6;layer.Nd_m3=kind=='n'?1e22:0;layer.Na_m3=kind=='p'?1e22:0;layer.defects.clear();project.layers.push_back(std::move(layer));}
    if(name=="MOS capacitor"){
        auto oxide=silicon;oxide.name="SiO2";oxide.thickness_m=10e-9;oxide.Na_m3=oxide.Nd_m3=0;oxide.defects.clear();
        oxide.material.Eg_eV=9;oxide.material.chi_eV=.95;oxide.material.eps_r=3.9;project.layers.insert(project.layers.begin(),std::move(oxide));
    }
    project.illumination.enabled=name=="PV cell";
    if(name=="Schottky" || name=="MOS capacitor"){project.left_contact.flat_band=false;project.left_contact.phi_m_eV=4.5;}
    auto out=std::make_shared<ProjectDraft>(*DraftFromProject(std::move(project)));
    out->classification.type=name=="npn"?"bjt_npn":name=="pnp"?"bjt_pnp":name=="MOS capacitor"?"mis_mos_capacitor":name=="Schottky"?"schottky_diode":name=="PV cell"?"pv_cell":"pn_diode";
    ValidateDraft(*out);return out;
}
}
TEST(DeviceTemplates,AllSevenBuiltinsEqualTheOriginalFactory){
    for(const auto* name:DeviceTemplates){const auto old=LegacyDeviceTemplate(name),now=MakeDeviceTemplate(name);EXPECT_EQ(ProjectNumbers(now->project),ProjectNumbers(old->project))<<name;EXPECT_EQ(now->classification,old->classification)<<name;auto copy=std::make_shared<ProjectDraft>(*now);copy->assetUses.clear();EXPECT_EQ(DraftDocument(*copy),DraftDocument(*old))<<name;}
}

TEST(DeviceTemplates,NewProjectKeepsUserLibraryAndClearsProjectLibrary){
    Workflow w(CreateRef<JobSystem>(nullptr,1));w.lightResponse=true;w.Current().SetDraft(MakeDeviceTemplate("pn"));Lib::Request save;save.action=Lib::Action::SaveDevice;save.metadata.name="Reusable";Do(w,save);save.libraryId="project";Do(w,save);
    ASSERT_TRUE(w.Exec(Cmd::NewProject::With({{"template","pin"}})).value("ok",false));Finish(w);EXPECT_EQ(w.library.state->libraries.at("user").catalog.Items().size(),1u);EXPECT_TRUE(w.library.state->libraries.at("project").catalog.Items().empty());
}

TEST(DeviceTemplates,CompareIncludesTopologyTextAndScientificCompleteness){
    auto old=std::make_shared<ProjectDraft>(*MakeDeviceTemplate("pn"));old->project.left_contact.flat_band=true;auto next=std::make_shared<ProjectDraft>(*old);next->project.left_contact.flat_band=false;next->project.layers[0].name="Renamed";next->classification.type="photodetector";EditLayer(*next,"add");next->parameterGaps.push_back({next->layers[0].id,"material.chi_eV"});
    const auto diff=Lib::Compare(Lib::Device{old->project,old->classification,old},Lib::Device{next->project,next->classification,next});std::set<std::string> paths;for(const auto& d:diff)paths.insert(d.path);EXPECT_TRUE(paths.contains("device_type"));EXPECT_TRUE(paths.contains("parameter_completeness"));EXPECT_TRUE(paths.contains("layers[0].name"));EXPECT_TRUE(paths.contains("layers[2].thickness_m"));EXPECT_TRUE(paths.contains("contacts.left.flat_band"));
}

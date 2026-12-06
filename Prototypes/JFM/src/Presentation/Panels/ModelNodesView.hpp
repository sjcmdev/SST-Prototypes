#pragma once
#include "App/JFMModelDocument.hpp"
#include <imgui.h>
#include <imnodes.h>
#include <map>
#include <tuple>

namespace SST::Prototypes::JFM {
class ModelNodesView {
    struct Canvas {
        ImNodesContext* context = nullptr;
        std::map<std::tuple<int,sst::math::model::NodeId,std::size_t>,int> ids;
        int nextId = 1;
        std::optional<sst::math::model::NodeId> selected;
        int Id(int kind,sst::math::model::NodeId node,std::size_t pin=0);
    };
    std::map<ProjectHandle,Canvas> canvases;
    Ref<JFMModelDocuments> models;
    Ref<JFMWorkspaceStore> store;
    std::uint64_t gesture = 0;
    ProjectHandle gestureProject = InvalidProjectHandle;
    double frameMs = 0;
    void AddMenu(const JFMModelDraft&,std::optional<JFMNodeEdit>&);
    void FinishGesture();
public:
    ModelNodesView(Ref<JFMModelDocuments>,Ref<JFMWorkspaceStore>);
    ~ModelNodesView();
    void Render(ProjectHandle,JFMModelSession&,bool readOnly);
    void Deactivate() {FinishGesture();}
    double FrameMs() const {return frameMs;}
#ifdef SST_GUI_TESTS
    std::map<std::tuple<sst::math::model::NodeId,int>,ImVec2> pinPositions;
    std::map<sst::math::model::NodeId,ImVec2> titlePositions;
#endif
};
}

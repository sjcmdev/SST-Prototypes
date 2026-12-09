#pragma once
#include "PlotWorkflow.hpp"
#include "BatchAnalysisPanel.hpp"
#include <imgui.h>
namespace SST::PlotGeometry {struct Geometry;}
namespace SST::Prototypes::PlotLab {
struct Session;
class PlotWorkflowPanel {
public:
    explicit PlotWorkflowPanel(Session&);
    void OpenMap(pl::Id worksheet, plot::SeriesKind kind = plot::SeriesKind::Heatmap, std::span<const pl::Id> selected = {});
    void EditMap(pl::Id graph);
    void OpenAnalysis(pl::Id worksheet,pl::Id graph=0);
    void OpenTemplates() {templatesOpen=true;}
    void OpenData(pl::Id worksheet) {if(dataSheet!=worksheet)dataColumns.clear();dataSheet=worksheet;dataOpen=true;}
    void OpenImage() {imageOpen=true;}
    void OpenBatchAnalysis() {batchAnalysis.Open();}
    void Render();
private:
    friend struct BatchPanelTestAccess;
    Session& session;
    BatchAnalysisPanel batchAnalysis;
    int frame=-1;
    std::uint64_t analysisRevision=0;
    bool mapOpen=false,templatesOpen=false,dataOpen=false,imageOpen=false;
    pl::MapPlotRequest map;
    pl::Id mapLayer=0;
    plot::PlotViewState mapView;
    pl::Id dataSheet=0;
    std::set<pl::Id> dataColumns,batchSheets;
    std::map<pl::Id,std::map<std::string,pl::Id>> templateBindings;
    int dataFormat=0,rowScope=0,maskPolicy=0,missingPolicy=0,batchFormat=0;
    std::string message;
    std::shared_ptr<const pl::GraphTemplate> graphTemplate;
    std::optional<pl::BatchPlotPlan> plan;
    std::filesystem::path outputDirectory;
    pl::Id batchBook=0, batchTagView=0, batchStyleSource=0;
    std::string batchGroupTag,batchOrderTag;
    bool batchExportFiles=true,batchGrid=false;
    std::set<std::size_t> batchSelected;
    std::set<pl::Id> batchStyleSelected;
    struct Thumbnail {
        std::shared_ptr<const PlotGeometry::Geometry> geometry;
        plot::FontAsset font;
        ImVec2 size;
        float fontPx=10,pixelsPerPoint=1;
    };
    std::map<std::size_t,Thumbnail> batchThumbnails;
    void ThumbnailGrid();
    std::string batchMetadataKey,batchMetadataValue,batchNamePattern="{book}_{sheet}";
    double batchWidthMm=160,batchHeightMm=100;
    std::shared_ptr<const PlotGeometry::Geometry> batchPreview;
    plot::FontAsset batchPreviewFont;
    ImVec2 batchPreviewSize;
    float batchPreviewFontPx=10,batchPreviewPixelsPerPoint=1;
    std::size_t batchPreviewItem=0;
    std::uint64_t planRevision=0;
    std::weak_ptr<pl::Project> planOwner;
    pl::ImageGrid calibration;
    std::filesystem::path imageFile;
    void Maps();
    void Templates();
    void Data();
    void Image();
    template<class F>void Attempt(F&& f) {try{f();message.clear();}catch(const std::exception& e){message=e.what();}}
};
}

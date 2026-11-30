#pragma once
#include "PlotClipboard.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/ScientificRuntime/Python/PythonApi.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include <nanobind/eval.h>
#include <nanobind/stl/string.h>
#endif
namespace SST {
class PlotCopyJob final:public IJob {
public:
    std::shared_ptr<const PlotClipboard::Snapshot> snapshot;
    PlotClipboard::Settings settings;
    PlotClipboard::Image image;
    bool previewOnly=false,fileOnly=false,page=true;
    std::string GetName() const override{return "Render plot for clipboard";}
    std::string GetType() const override{return "plot.copy";}
    void Execute(JobContext& c) override{c.ThrowIfCancellationRequested();if(!snapshot)throw std::invalid_argument("Missing plot snapshot");image=PlotClipboard::Render(*snapshot,settings,previewOnly?PlotClipboard::RenderPurpose::Preview:fileOnly?PlotClipboard::RenderPurpose::File:page?PlotClipboard::RenderPurpose::Page:PlotClipboard::RenderPurpose::Image);c.SetProgress(1,1);}
};
struct NamedPlot {std::string name;std::shared_ptr<const PlotClipboard::Snapshot> snapshot;};
class PlotImportJob final:public IJob {
public:
    std::filesystem::path path;bool clipboard=false;
    std::shared_ptr<const PlotClipboard::Snapshot> snapshot;
    std::string GetName() const override{return "Open editable plot";}
    std::string GetType() const override{return "plot.open_image";}
    void Execute(JobContext& c) override{c.ThrowIfCancellationRequested();snapshot=clipboard?PlotClipboard::Read():PlotClipboard::FromFile(path);if(!snapshot)throw std::invalid_argument("No editable SST plot metadata");c.SetProgress(1,1);}
};
class PlotOfficeJob final:public IJob {
public:
    std::vector<NamedPlot> plots;
    PlotClipboard::Settings settings;
    std::filesystem::path path;
    bool emf=true;
    std::string GetName() const override{return "Send graphs to Office";}
    std::string GetType() const override{return "plot.send_office";}
    bool UsesPythonRuntime() const override{return true;}
    void Execute(JobContext& c) override {
        auto extension=path.extension().string();std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return char(std::tolower(c));});
        if(plots.empty() || (extension!=".pptx" && extension!=".docx"))throw std::invalid_argument("Choose plots and a .pptx or .docx destination");
#if DS_PYTHON_CAPI_AVAILABLE
        std::vector<PlotClipboard::Image> images;images.reserve(plots.size());
        auto options=settings;options.format=emf?3:0;
        for(std::size_t i=0;i<plots.size();++i){c.ThrowIfCancellationRequested();if(!plots[i].snapshot)throw std::invalid_argument("Missing plot snapshot");c.SetStage(plots[i].name);images.push_back(PlotClipboard::Render(*plots[i].snapshot,options,PlotClipboard::RenderPurpose::Office,emf && extension==".docx"));c.SetProgress(float(i+1),float(plots.size()+1));}
        namespace nb=nanobind;nb::gil_scoped_acquire gil;
        try {
            nb::dict vars;nb::list entries;
            for(std::size_t i=0;i<plots.size();++i){const auto& picture=emf?images[i].emf:images[i].png;entries.append(nb::make_tuple(plots[i].name,nb::bytes(picture.data(),picture.size()),nb::bytes(images[i].png.data(),images[i].png.size()),images[i].width,images[i].height));}
            const auto target=path.u8string();vars["plots"]=entries;vars["destination"]=nb::str(reinterpret_cast<const char*>(target.c_str()));vars["use_emf"]=emf;
            c.ThrowIfCancellationRequested();
            nb::exec(R"PY(
import io, os, tempfile
from pathlib import Path
target = Path(destination)
if target.suffix.lower() == '.pptx':
    from pptx import Presentation
    from pptx.util import Inches
    document = Presentation(target) if target.exists() else Presentation()
    margin = Inches(0.5)
    for name, picture, png, width, height in plots:
        layout = next((item for item in document.slide_layouts if item.name.lower() == 'blank'), document.slide_layouts[-1])
        slide = document.slides.add_slide(layout)
        title = slide.shapes.add_textbox(margin, margin/2, document.slide_width-2*margin, margin)
        title.text = name
        max_w, max_h = document.slide_width-2*margin, document.slide_height-3*margin
        scale = min(max_w/width, max_h/height)
        w, h = int(width*scale), int(height*scale)
        slide.shapes.add_picture(io.BytesIO(picture), int((document.slide_width-w)/2), int(2*margin), width=w, height=h)
else:
    from docx import Document
    from docx.opc.packuri import PackURI
    document = Document(target) if target.exists() else Document()
    section = document.sections[-1]
    available = section.page_width-section.left_margin-section.right_margin
    max_height = section.page_height-section.top_margin-section.bottom_margin-914400
    for name, picture, png, width, height in plots:
        run = document.add_paragraph().add_run()
        scale = min(available/width, max_height/height)
        shape = run.add_picture(io.BytesIO(png), width=int(width*scale), height=int(height*scale))
        if use_emf:
            image_part = document.part.related_parts[shape._inline.graphic.graphicData.pic.blipFill.blip.embed]
            image_part._blob = picture
            image_part._content_type = 'image/x-emf'
            image_part.partname = PackURI(str(image_part.partname).rsplit('.', 1)[0]+'.emf')
        document.add_paragraph(name, style='Caption')
# Replace only after a successful package save; preserve existing documents on failure.
fd, temporary = tempfile.mkstemp(dir=target.parent, suffix=target.suffix)
os.close(fd)
try:
    document.save(temporary)
    os.replace(temporary, target)
finally:
    if os.path.exists(temporary):
        os.unlink(temporary)
)PY",vars);
        }catch(const nb::python_error& e){throw std::runtime_error(e.what());}
        c.SetProgress(1,1);
#else
        (void)c;throw std::runtime_error("Embedded Python is unavailable");
#endif
    }
};
// GUI and Python bindings submit exactly the same typed job through the command registry.
class PlotTransferCommand final:public ICommand {
    JobSystem& jobs;Ref<IJob> job;Ref<JobId> result;
public:
    PlotTransferCommand(JobSystem& jobs,Ref<IJob> job,Ref<JobId> result):jobs(jobs),job(std::move(job)),result(std::move(result)){}
    Result<void> Execute(CommandContext&) override{*result=jobs.Submit(job);return {};}
    std::string Description() const override{return "Transfer plots";}
};
inline void RegisterPlotTransferJobs(CommandRegistry& commands,JobSystem& jobs) {
    const auto result=commands.Register({CommandID{"plot.transfer.submit"},"Transfer plots","Plots",{}, {},CommandFlags::HiddenFromPalette},[&jobs](CommandContext& c){
        auto* job=c.TryGet<Ref<IJob>>("plot.transfer.job");auto* id=c.TryGet<Ref<JobId>>("plot.transfer.id");if(!job || !*job || !id || !*id)throw std::invalid_argument("Missing typed plot transfer request");return CreateUnique<PlotTransferCommand>(jobs,*job,*id);
    });if(!result)throw std::runtime_error(result.Error().userMessage);
}
}

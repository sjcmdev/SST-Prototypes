#pragma once
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include <sst/plotlab/GraphSnapshot.hpp>
#include <functional>
#include <cmath>

namespace SST {
// The adapter is the Python/file edge; every caller passes the same typed snapshot.
class PlotExportJob final : public IJob {
public:
    using Writer = std::function<void(JobContext&, std::shared_ptr<const sst::plotlab::GraphSnapshot>, const std::string&, const std::string&, double)>;
    std::shared_ptr<const sst::plotlab::GraphSnapshot> snapshot;
    std::string path, format;
    double dpi = 300;
    Writer writer;
    std::string GetName() const override { return "Export figure"; }
    std::string GetType() const override { return "plot.export"; }
    void Execute(JobContext& context) override {
        context.ThrowIfCancellationRequested();
        writer(context, snapshot, path, format, dpi);
        context.SetProgress(1, 1);
    }
};
inline void ValidatePlotExport(const sst::plotlab::GraphSnapshot& snapshot, const std::string& path, const std::string& format, double dpi) {
    if ((format!="png" && format!="svg" && format!="pdf" && format!="csv") || path.empty() ||
        !std::isfinite(dpi) || dpi<=0 || !std::isfinite(snapshot.widthMm) || snapshot.widthMm<=0 ||
        !std::isfinite(snapshot.heightMm) || snapshot.heightMm<=0)
        throw std::invalid_argument("Expected PNG/SVG/PDF/CSV, destination, positive width_mm, height_mm and dpi");
}
class PlotExportCommand final : public ICommand {
    JobSystem& jobs;
    Ref<PlotExportJob> job;
    Ref<JobId> id;
public:
    PlotExportCommand(JobSystem& jobs, Ref<PlotExportJob> job, Ref<JobId> id):jobs(jobs),job(std::move(job)),id(std::move(id)) {}
    Result<void> Execute(CommandContext&) override { *id=jobs.Submit(job);return {}; }
    std::string Description() const override { return "Export figure"; }
};
}

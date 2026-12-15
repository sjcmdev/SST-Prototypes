#pragma once
// JFM measurement report (rptjfm1, owner 12-14): one measurement -> Markdown + PNG figures.
// The GUI job and sst_jfm.report_prepare/report_render call these same functions (M05).
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/JobSystem/JobSystemTypes.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"

#include <sst/report/Report.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace SST::Prototypes::JFM
{
    sst::report::Template DefaultJFMReportTemplate();
    // Empty path = built-in template; otherwise the user's Markdown file (UTF-8).
    sst::report::Template LoadJFMReportTemplate(const std::filesystem::path& path);

    // Typed scope of one measurement; the "fit" choice lists every fit / runtime run of it (0 = missing, 1 = bound, >1 = question).
    sst::report::Scope BuildJFMReportScope(const JFMProjectStateSnapshot& state, CharacteristicId characteristic, const std::string& build);

    struct JFMReportFigure
    {
        std::string path; // relative to the report, e.g. assets/jfm-7-iv.png
        std::vector<unsigned char> png;
        int width = 0, height = 0;
        std::vector<unsigned char> bgra; // top-down pixels for the in-app preview
    };
    struct JFMReportOutput
    {
        std::string markdown;
        std::vector<JFMReportFigure> figures;
        sst::report::Instance instance;
    };
    // Figures go through the PlotLab WYSIWYG raster (same pixels as "Copy Graph as Image" / export).
    JFMReportOutput RenderJFMReport(const sst::report::Template& report, const sst::report::Plan& plan, const std::string& generatedAt,
        const std::function<bool()>& cancelled = {});
    // Writes <name>.md, <name>.report.json and assets/ next to it. All files are staged first; a failure or
    // cancellation before the final renames leaves the previous report untouched.
    void WriteJFMReport(const JFMReportOutput& output, const std::filesystem::path& markdownPath, const std::function<bool()>& cancelled = {});
    std::string JFMReportBuild();
    std::string JFMReportTimestamp(); // UTC, ISO 8601

    struct JFMReportFinished final : public BusEvent
    {
        std::uint64_t request = 0;
        std::shared_ptr<const JFMReportOutput> output; // set when rendering succeeded
        std::filesystem::path path;                      // empty = preview only
        std::string error;                               // empty = done
    };

    // Host job (M04): render (and write when a path is given), then queue JFMReportFinished.
    class JFMReportJob final : public IJob
    {
    public:
        JFMReportJob(Ref<EventBus> eventBus, std::uint64_t request, sst::report::Template report, sst::report::Plan plan, std::filesystem::path path = {});
        [[nodiscard]] std::string GetName() const override;
        [[nodiscard]] std::string GetType() const override;
        void Execute(JobContext& context) override;

    private:
        Ref<EventBus> m_EventBus;
        std::uint64_t m_Request = 0;
        sst::report::Template m_Template;
        sst::report::Plan m_Plan;
        std::filesystem::path m_Path;
    };
} // namespace SST::Prototypes::JFM

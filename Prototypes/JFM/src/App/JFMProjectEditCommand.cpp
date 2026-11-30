#include "Core/dspch.hpp"

#include "App/JFMCommands.hpp"

namespace SST::Prototypes::JFM
{
	namespace ProjectEditDetail
	{
		StructuredError makeEditError(std::string message, std::string details)
		{
			return StructuredError{
				ErrorCategory::Runtime,
				Severity::Error,
				std::move(message),
				std::move(details),
				"Retry the edit while the target project is open.",
				"JFMProjectEditCommand",
				"jfm.project.edit"};
		}

		class ProjectEditCommand final : public ICommand
		{
		public:
			ProjectEditCommand(Ref<JFMWorkspaceStore> workspace, JFMProjectEditRequest request)
				: m_Workspace(std::move(workspace)), m_Request(std::move(request))
			{
			}

			Result<void> Execute(CommandContext &) override
			{
				if (m_Workspace == nullptr || m_Request.project == InvalidProjectHandle || !m_Request.apply)
					return makeEditError("Project edit failed.", "The edit command has no valid project or mutation.");
				m_Before = m_Workspace->CaptureProjectState(m_Request.project);
				if (!m_Before)
					return makeEditError("Project edit failed.", "The target project is no longer open.");
				auto result = m_Request.apply(*m_Workspace, m_Request.project);
				if (!result)
				{
					(void)m_Workspace->RestoreProjectState(m_Request.project, *m_Before);
					return result;
				}
				m_After = m_Workspace->CaptureProjectState(m_Request.project);
				m_Request.apply = {};
				if (!m_After)
					return makeEditError("Project edit failed.", "The edited project disappeared before its state could be captured.");
				if (m_Request.afterChange)
					m_Request.afterChange();
				return {};
			}

			Result<void> Undo(CommandContext &) override
			{
				if (!m_Before || !m_Workspace->RestoreProjectState(m_Request.project, *m_Before))
					return makeEditError("Undo failed.", "The target JFM project is no longer open.");
				if (m_Request.afterChange)
					m_Request.afterChange();
				return {};
			}

			Result<void> Redo(CommandContext &) override
			{
				if (!m_After || !m_Workspace->RestoreProjectState(m_Request.project, *m_After))
					return makeEditError("Redo failed.", "The target JFM project is no longer open.");
				if (m_Request.afterChange)
					m_Request.afterChange();
				return {};
			}

			std::string Description() const override
			{
				return m_Request.description.empty() ? "Edit JFM project" : m_Request.description;
			}

			bool IsUndoable() const noexcept override
			{
				return true;
			}

		private:
			Ref<JFMWorkspaceStore> m_Workspace;
			JFMProjectEditRequest m_Request;
			std::optional<JFMProjectStateSnapshot> m_Before;
			std::optional<JFMProjectStateSnapshot> m_After;
		};
	} // namespace ProjectEditDetail
	using namespace ProjectEditDetail;

	Unique<ICommand> CreateJFMProjectEditCommand(Ref<JFMWorkspaceStore> workspace, JFMProjectEditRequest request)
	{
		return CreateUnique<ProjectEditCommand>(std::move(workspace), std::move(request));
	}
} // namespace SST::Prototypes::JFM

#include "IO/JFMRefresh.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Input/KeymapResolver.hpp"
namespace SST::Prototypes::JFM {
namespace {
class RefreshCommand final : public ICommand {
    Ref<JFMWorkspaceStore> store;
    Ref<EventBus> bus;
    bool force;
public:
    RefreshCommand(Ref<JFMWorkspaceStore> workspace,Ref<EventBus> events,bool forced)
        :store(std::move(workspace)),bus(std::move(events)),force(forced) {}
    std::string Description() const override { return "Refresh JFM characteristics"; }
    Result<void> Execute(CommandContext& ctx) override {
        RefreshRequested event;
        event.project=store->GetActiveProjectHandle();
        if (auto* project=ctx.TryGet<ProjectHandle>("project")) event.project=*project;
        event.ids=store->GetSelectedCharacteristicIds();
        if (auto* ids=ctx.TryGet<std::vector<CharacteristicId>>("characteristic_ids")) event.ids=*ids;
        event.force=force;
        if (auto* value=ctx.TryGet<bool>("force")) event.force=*value;
        bus->Queue(std::move(event)); return {};
    }
};
}
void RegisterJFMRefreshCommands(const JFMCommandRegistrationContext& context) {
    const auto registry=context.commandRegistry.lock(); const auto resolver=context.keymapResolver.lock();
    const auto workspace=context.workspace; const auto eventBus=context.eventBus;
    if (!registry || !resolver || !workspace || !eventBus) throw std::runtime_error("Refresh command services unavailable.");
    for (const auto* id:{JFMRefreshCommandId,JFMForceRefreshCommandId}) {
        auto result=registry->Register(CommandMeta{CommandID{id},id==JFMRefreshCommandId?"Refresh":"Force Refresh","JFM",
            "Read source files again and repeat their analysis.",{},CommandFlags::AsyncCapable},
            [workspace,eventBus,force=id==JFMForceRefreshCommandId](CommandContext&) -> Unique<ICommand> {return CreateUnique<RefreshCommand>(workspace,eventBus,force);});
        if (!result) throw std::runtime_error("Cannot register Refresh.");
    }
    if (!resolver->RegisterBinding({"jfm.refresh",KeyChord{KeyCode::F5,KeyModifiers::None},CommandID{JFMRefreshCommandId},{},KeymapLayer::Project,true}))
        throw std::runtime_error("Cannot register F5.");
    auto result=registry->Register(CommandMeta{CommandID{JFMAutoRefreshCommandId},"Auto-refresh source files","JFM","Watch stable source files for changes.",{},CommandFlags::Undoable},
        [workspace](CommandContext& ctx) -> Unique<ICommand> {
            const auto project=workspace->GetActiveProjectHandle(); const auto snapshot=workspace->GetProjectSnapshot(project);
            const auto setting=snapshot.metadata.find("auto_refresh");
            bool enabled=setting==snapshot.metadata.end() || setting->second!="true";
            if (auto* value=ctx.TryGet<bool>("enabled")) enabled=*value;
            return CreateJFMProjectEditCommand(workspace,{project,"Toggle auto-refresh",
                [enabled](JFMWorkspaceStore& store,ProjectHandle handle) -> Result<void> {
                    auto state=store.CaptureProjectState(handle);
                    if (state) { state->project.metadata["auto_refresh"]=enabled?"true":"false"; ++state->revision; store.RestoreProjectState(handle,std::move(*state),false); }
                    return {};
                },{}});
        });
    if (!result) throw std::runtime_error("Cannot register auto-refresh.");
}
}

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "Core/App/Managers/ConfigManager.hpp"
#include "Core/App/Serialization/YamlConfigSerializer.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Diagnostics/ActionTrace.hpp"
#include "Core/Diagnostics/LocalDiagnostics.hpp"

using namespace SST;

namespace
{
	struct ResultCommand final : ICommand
	{
		bool fail = false;
		Result<void> Execute(CommandContext &) override
		{
			if (!fail)
				return Result<void>{};
			return StructuredError{ErrorCategory::Validation, Severity::Error, "No graph.", "unit failure", "Select a graph.", "Test", "unit.fail"};
		}
		std::string Description() const override { return "unit"; }
	};

	std::string read(const std::filesystem::path &path)
	{
		std::ifstream file(path, std::ios::binary);
		std::stringstream text;
		text << file.rdbuf();
		return text.str();
	}

	Path fresh(const char *name)
	{
		const Path root = DiagnosticsDirectory() / "cmdtrace1-tests" / name;
		std::error_code error;
		std::filesystem::remove_all(root.Native(), error);
		return root;
	}
} // namespace

TEST(ActionTrace, CommandLinesCarryStateSourceErrorAndContext)
{
	const Path root = fresh("commands");
	auto trace = CreateRef<ActionTrace>(ActionTrace::Options{root, "UnitApp"});
	trace->Write("command", "unit.before_enable");
	trace->SetEnabled(true);
	(void)trace->AddContextProvider([] { return std::string("focus=\"Graph1\" layer=2/2"); });

	CommandRegistry commands;
	for (const bool fail : {false, true})
		ASSERT_TRUE(commands.Register({CommandID{fail ? "unit.fail" : "unit.ok"}, "Unit", "Test"}, [fail](CommandContext &) {
			auto command = CreateUnique<ResultCommand>();
			command->fail = fail;
			return command;
		}));
	(void)commands.AddObserver([trace](const CommandExecutionEvent &event) { trace->OnCommand(event); });
	CommandContext menu;
	menu.SetSource("menu Graph/Rescale");
	ASSERT_TRUE(commands.Execute(CommandID{"unit.ok"}, std::move(menu)));
	EXPECT_FALSE(commands.Execute(CommandID{"unit.fail"}));

	const std::string text = read(trace->CurrentFile().Native());
	EXPECT_EQ(text.rfind("#\t", 0), 0u) << text;
	EXPECT_NE(text.find("\tcommit="), std::string::npos);
	EXPECT_EQ(text.find("unit.before_enable"), std::string::npos);
	EXPECT_NE(text.find("\tUnitApp\tcommand\tunit.ok\tStarted\tmenu Graph/Rescale\tfocus=\"Graph1\" layer=2/2\n"), std::string::npos) << text;
	EXPECT_NE(text.find("\tunit.ok\tSucceeded\tmenu Graph/Rescale\t"), std::string::npos);
	EXPECT_NE(text.find("\tunit.fail\tFailed: unit.fail No graph. unit failure\t-\t"), std::string::npos) << text;
	EXPECT_TRUE(trace->CurrentFile().Native().filename().string().starts_with("actions-UnitApp-"));
}

TEST(ActionTrace, RotatesAtSizeCapAndKeepsFieldsOnOneLine)
{
	const Path root = fresh("rotation");
	ActionTrace trace(ActionTrace::Options{root, "UnitApp", 2000, 3});
	trace.SetEnabled(true);
	for (int i = 0; i < 100; ++i)
		trace.Write("edit", "Title\twith\ntabs", std::string(30, 'x'), "Axis editor");
	const auto active = trace.CurrentFile().Native();
	const auto first = std::filesystem::path(active).replace_extension(".1.log");
	const auto second = std::filesystem::path(active).replace_extension(".2.log");
	const auto third = std::filesystem::path(active).replace_extension(".3.log");
	EXPECT_TRUE(std::filesystem::exists(first));
	EXPECT_TRUE(std::filesystem::exists(second));
	EXPECT_FALSE(std::filesystem::exists(third));
	EXPECT_LE(std::filesystem::file_size(active), 2000u);
	const std::string text = read(active);
	EXPECT_EQ(text.rfind("#\t", 0), 0u); // each rotated file starts with the build header
	EXPECT_NE(text.find("\tedit\tTitle with tabs\t"), std::string::npos) << text;
}

TEST(ActionTrace, RecordActionsSettingRoundTrips)
{
	auto original = ConfigManager::CreateDefaultConfig(fresh("config"));
	EXPECT_TRUE(original.log.recordActions);
	original.log.recordActions = false;
	YamlConfigSerializer codec;
	std::string text, error;
	ASSERT_TRUE(codec.SerializeUserSettings(original, text, error)) << error;
	auto loaded = ConfigManager::CreateDefaultConfig(original.directory);
	ASSERT_TRUE(codec.DeserializeUserSettings(text, loaded, error)) << error;
	EXPECT_FALSE(loaded.log.recordActions);
}

#include "GuiTestFileDialogs.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include <utility>
namespace { std::vector<SST::Path> answers; int requests=0; }
namespace SST::GuiTests {
void SetFileDialogAnswers(std::vector<Path> paths) { answers=std::move(paths); }
int FileDialogRequests() {return requests;}
}
namespace SST {
std::vector<Path> OpenFilesDialog(const NativeFileDialogFilter&,const Path&) {++requests;return std::exchange(answers,{});}
std::vector<Path> PickFoldersDialog(bool,const Path&) {++requests;return std::exchange(answers,{});}
std::optional<Path> OpenFileDialog(const NativeFileDialogFilter&,const Path&) {
    ++requests;auto result=std::exchange(answers,{});return result.empty()?std::nullopt:std::optional{std::move(result.front())};
}
std::optional<Path> SaveFileDialog(const NativeFileDialogFilter&,const char*,const Path&) {
    return OpenFileDialog({},{});
}
}

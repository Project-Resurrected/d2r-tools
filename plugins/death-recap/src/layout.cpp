#include "panel.h"
#include "view.h"
#include <filesystem>
#include <fstream>
#include <memory>
#include <StormLib.h>

namespace recap::panel {
namespace {
// Loader supplies either the active MPQ itself or the directory containing
// its loose data tree. Read one bounded entry without touching game files.
bool PackedBanner(const std::filesystem::path& archive) {
	HANDLE raw = nullptr;
	if (!SFileOpenArchive(archive.c_str(), 0, MPQ_OPEN_READ_ONLY | MPQ_OPEN_NO_LISTFILE | MPQ_OPEN_NO_ATTRIBUTES, &raw))
		return false;
	std::unique_ptr<void, decltype(&SFileCloseArchive)> handle(raw, SFileCloseArchive);
	HANDLE member = nullptr;
	if (!SFileOpenFileEx(raw, "data\\global\\ui\\layouts\\youdiedmodalhd.json", SFILE_OPEN_FROM_MPQ, &member)) return false;
	std::unique_ptr<void, decltype(&SFileCloseFile)> file(member, SFileCloseFile);
	DWORD high = 0, count = 0;
	const auto length = SFileGetFileSize(member, &high);
	if (high || !length || length > 128 * 1024) return false;
	std::string layout(length, ' ');
	return SFileReadFile(member, layout.data(), length, &count, nullptr) && count == length &&
	       view::CompatibleBanner(layout);
}
} // namespace
bool CompatibleLayout(const D2RL::PluginContext* ctx) noexcept {
	try {
		using std::filesystem::path;
		auto matches = [](const path& root) {
			std::error_code ec;
			if (std::filesystem::is_regular_file(root, ec)) return PackedBanner(root);
			std::ifstream file(root / L"data/global/ui/layouts/youdiedmodalhd.json", std::ios::binary | std::ios::ate);
			if (!file || file.tellg() <= 0 || file.tellg() > 128 * 1024) return false;
			std::string layout(size_t(file.tellg()), ' ');
			file.seekg(0);
			return file.read(layout.data(), std::streamsize(layout.size())) && view::CompatibleBanner(layout);
		};
		if (ctx->modDirectory && *ctx->modDirectory) {
			const path root(ctx->modDirectory);
			if (root.extension() == L".mpq") return matches(root);
			if (matches(root)) return true;
			if (ctx->activeMod && *ctx->activeMod &&
			    matches(root / (path(reinterpret_cast<const char8_t*>(ctx->activeMod)).wstring() + L".mpq"))) return true;
		}
		// In mod-scoped installs the loader also identifies the mod by its
		// support directory, adjacent to the loose MPQ directory.
		if (ctx->pluginConfigPath && *ctx->pluginConfigPath) {
			const auto mod = path(ctx->pluginConfigPath).parent_path().parent_path().parent_path();
			if (!_wcsicmp(mod.parent_path().filename().c_str(), L"mods") &&
			    matches(mod / (mod.filename().wstring() + L".mpq"))) return true;
		}
	} catch (...) { return false; }
	return false;
}
} // namespace recap::panel

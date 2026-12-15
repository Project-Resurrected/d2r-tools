#include "panel.h"
#include <StormLib.h>
#include <fstream>
#include <iostream>

#define CHECK(expr) do { if (!(expr)) { std::cerr << "failed at " << __LINE__ << '\n'; return 1; } } while (false)

int wmain(int argc, wchar_t** argv) {
	namespace fs = std::filesystem;
	CHECK(argc == 2);
	const auto root = fs::temp_directory_path() / (L"recap-layout-" + std::to_wstring(GetCurrentProcessId()));
	CHECK(fs::create_directory(root));
	const auto loose = root / L"Fixture.mpq";
	const auto file = loose / L"data/global/ui/layouts/youdiedmodalhd.json";
	CHECK(fs::create_directories(file.parent_path()));
	D2RL::PluginContext context{};
	context.modDirectory = loose.c_str();
	context.activeMod = "Fixture";
	CHECK(!recap::panel::CompatibleLayout(&context));
	std::ofstream(file) << R"({"name":"YouDiedModal"})";
	CHECK(!recap::panel::CompatibleLayout(&context));
	for (int current : {0, 1}) {
		if (current) fs::copy_file(argv[1], file, fs::copy_options::overwrite_existing);
		context.modDirectory = root.c_str();
		CHECK(recap::panel::CompatibleLayout(&context) == bool(current));
		const auto archive = root / (current ? L"current.mpq" : L"stale.mpq");
		HANDLE h = nullptr;
		CHECK(SFileCreateArchive(archive.c_str(), MPQ_CREATE_ARCHIVE_V1, 16, &h));
		CHECK(SFileAddFileEx(h, file.c_str(), "data\\global\\ui\\layouts\\youdiedmodalhd.json",
		                     MPQ_FILE_COMPRESS, MPQ_COMPRESSION_ZLIB, MPQ_COMPRESSION_NEXT_SAME));
		CHECK(SFileCloseArchive(h));
		context.modDirectory = archive.c_str();
		CHECK(recap::panel::CompatibleLayout(&context) == bool(current));
		CHECK(fs::remove(archive));
	}
	fs::remove_all(root);
}

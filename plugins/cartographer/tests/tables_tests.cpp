// Host tests for Cartographer's table loader, gates and signature scanner. No game, no SDK.
#define _CRT_SECURE_NO_WARNINGS
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "core/coexist.h"
#include "core/consume_patch.h"
#include "core/part_signatures.h"
#include "core/request.h"
#include "core/sig.h"
#include "core/tables.h"
#include "core/tsv.h"
#include "events.h"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

using namespace carto;

namespace {

const char* const Header = "Name\tTileset\tShape\tSize\tLevel\tItem\tBoss\tMonsters\tMinCharLevel\tEventChance\n";

auto Names() -> GameNames {
	GameNames n;
	n.haveMonsters = n.haveSuperUniques = n.haveItems = true;
	n.monsters = {"zombie1", "skeleton1", "Diablo", "andariel", "colossal1", "leoricMapBoss"};
	n.haveMods = true;
	for (int i = 0; i <= 44; ++i) {
		n.monsterMods.push_back(i);
	}
	n.superUniques = {"Bonebreak", "The Countess"};
	n.itemCodes = {"tsc", "shm1", "t20", "t21", "t22", "t23", "t24"};
	return n;
}

auto Load(const std::string& body, Report& report) -> std::vector<MapDef> {
	return LoadMaps(std::string(Header) + body, Names(), report);
}

auto Joined(const Report& report) -> std::string {
	std::string out;
	for (const Problem& p : report.problems) {
		out += Report::Line(p) + "\n";
	}
	return out;
}

auto TestMap() -> MapDef {
	MapDef map;
	map.name = "Test";
	map.tileset = "Cave";
	map.shape = "Corridor";
	map.item = "t20";
	return map;
}

}  // namespace

TEST_CASE("a four-cell map loads with every default") {
	Report report;
	const auto maps = LoadMaps("Name\tTileset\tShape\tItem\nFirst\tCave\tCorridor\tt20\n", Names(), report);
	REQUIRE(maps.size() == 1);
	CHECK(report.problems.empty());
	CHECK(maps[0].name == "First");
	CHECK(maps[0].item == "t20");
	CHECK(maps[0].size == "Large");
	CHECK(maps[0].level == 85);
	CHECK(maps[0].eventChance == -1);
}

TEST_CASE("our own words ignore case, the game's names do not") {
	Report report;
	const auto maps = Load("a\tCAVE\tcorridor\tmedium\t\tt20\t\t\n", report);
	REQUIRE(maps.size() == 1);
	CHECK(maps[0].tileset == "Cave");
	CHECK(maps[0].shape == "Corridor");
	CHECK(maps[0].size == "Medium");
	Report exact;
	const auto bad = Load("b\tCave\tCorridor\t\t\tt21\t\tZombie1\n", exact);
	CHECK(bad.empty());
	CHECK(Joined(exact).find("monster 'Zombie1' is not in monstats.txt") != std::string::npos);
	CHECK(Joined(exact).find("Did you mean 'zombie1'?") != std::string::npos);
}

TEST_CASE("a typo gets a plain-English message with a suggestion and the row number") {
	Report report;
	const auto maps = Load("Good\tCave\tCorridor\t\t\tt20\nBad\tJungel\tCorridor\t\t\tt21\n", report);
	CHECK(maps.size() == 1);  // the bad row is skipped, the good one loads
	const std::string text = Joined(report);
	CHECK(text.find("maps.txt row 3: tileset 'Jungel' is not known. Did you mean 'Jungle'?") != std::string::npos);
	CHECK(report.Errors() == 1);
}

TEST_CASE("the Open shape loads for Cave, Crypt and Jungle; Snow takes no Shape, so Open is refused there with a report line") {
	Report report;
	const auto maps = Load(
		"A\tCave\tOpen\t\t\tt20\n"
		"B\tCrypt\topen\tSmall\t\tt21\n"
		"C\tJungle\tOpen\t\t\tt22\n"
		"D\tSnow\tOpen\t\t\tt23\n"
		"E\tSnow\tSprawl\t\t\tt24\n",
		report);
	REQUIRE(maps.size() == 4);
	CHECK(maps[0].shape == "Open");
	CHECK(maps[1].shape == "Open");
	CHECK(maps[2].tileset == "Jungle");
	CHECK(maps[3].name == "E");  // Snow ignores every other Shape, so those rows still load
	CHECK(report.Errors() == 1);
	const std::string text = Joined(report);
	CHECK(text.find("'Snow' cannot build the Open shape") != std::string::npos);
	CHECK(text.find("This map is skipped.") != std::string::npos);
}

TEST_CASE("a blank Shape loads for Snow and Siege, which ignore it, and is still refused for the tilesets that build from it") {
	Report report;
	const auto maps = Load(
		"A\tSnow\t\t\t\tt20\n"
		"B\tSiege\t\tLarge\t\tt21\n"
		"C\tSnow\tSprawl\t\t\tt22\n"
		"D\tCave\t\t\t\tt23\n"
		"E\tJungle\t\t\t\tt24\n",
		report);
	REQUIRE(maps.size() == 3);
	CHECK(maps[0].name == "A");
	CHECK(maps[0].shape.empty());
	CHECK(maps[1].name == "B");
	CHECK(maps[1].shape.empty());
	CHECK(maps[2].shape == "Sprawl");  // a Shape that is set keeps working
	CHECK(report.Errors() == 2);
	const std::string text = Joined(report);
	CHECK(text.find("the Shape cell is empty: the Cave tileset needs one") != std::string::npos);
	CHECK(text.find("shape '' is not known") == std::string::npos);
}

TEST_CASE("a Jungle map whose shapes.txt Open row has a MinPath the capped grid cannot reach is refused with a report line") {
	Report report;
	const auto shapes = LoadShapes("Name\tBase\tMinPath\tMaxPath\tWidth\tHeight\nLong\tOpen\t20\t60\t20\t20\nWide\tOpen\t\t\t20\t20\n", report);
	REQUIRE(shapes.shapes.size() == 2);
	std::vector<MapDef> maps = LoadMaps(std::string(Header) + "A\tJungle\tLong\tExtraLarge\t\tt20\nB\tJungle\tWide\tExtraLarge\t\tt21\nC\tCave\tLong\tExtraLarge\t\tt22\n", Names(), report, &shapes);
	REQUIRE(maps.size() == 2);
	CHECK(maps[0].name == "B");
	CHECK(maps[1].name == "C");
	const std::string text = Joined(report);
	CHECK(text.find("capped at 9 x 9 cells, and MinPath 20 is too long for it. Lower MinPath in shapes.txt.") != std::string::npos);
	CHECK(text.find("seed") == std::string::npos);
	CHECK(text.find("Width and Height") == std::string::npos);
}

TEST_CASE("a shapes.txt row based on Open is Open for Snow too") {
	Report report;
	const auto shapes = LoadShapes("Name\tBase\nPlains\tOpen\nTwisty\tWinding\n", report);
	REQUIRE(shapes.shapes.size() == 2);
	std::vector<MapDef> maps = LoadMaps(std::string(Header) + "A\tSnow\tPlains\t\t\tt20\nB\tSnow\tTwisty\t\t\tt21\nC\tCave\tPlains\t\t\tt22\n", Names(), report, &shapes);
	REQUIRE(maps.size() == 2);
	CHECK(maps[0].name == "B");
	CHECK(maps[1].name == "C");
	CHECK(Joined(report).find("Open shape") != std::string::npos);
}

TEST_CASE("Cave, Crypt and Lava are accepted tilesets; the settings file knows MazeProbe") {
	Report report;
	const auto maps = Load("Cave One\tcave\tWinding\t\t\tt20\nCrypt One\tCrypt\tLoop\t\t\tt21\n", report);
	CHECK(maps.size() == 2);
	CHECK(maps[0].tileset == "Cave");
	CHECK(report.Errors() == 0);
	Report settingsReport;
	CHECK(LoadSettings("", settingsReport).mazeProbe == 0);
	CHECK(LoadSettings("Setting\tValue\nMazeProbe\t1\n", settingsReport).mazeProbe == 1);
	CHECK(settingsReport.Errors() == 0);
	CHECK(LoadSettings("Setting\tValue\nMazeProbe\t5\n", settingsReport).mazeProbe == 0);
	CHECK(settingsReport.Errors() == 1);
}

TEST_CASE("AutoCheck is off by default; AutoCheckMap keeps the map name as written") {
	Report report;
	const Settings off = LoadSettings("", report);
	CHECK(off.autoCheck == 0);
	CHECK(off.autoCheckMap.empty());
	const Settings on = LoadSettings("Setting\tValue\nAutoCheck\t1\nautocheckmap\tColossal Summit\n", report);
	CHECK(on.autoCheck == 1);
	CHECK(on.autoCheckMap == "Colossal Summit");
	CHECK(report.Errors() == 0);
	CHECK(LoadSettings("Setting\tValue\nAutoCheck\t2\n", report).autoCheck == 0);
	CHECK(report.Errors() == 1);
}

TEST_CASE("bad numbers, shapes, bosses, items and duplicates skip only their row") {
	Report report;
	const auto maps = Load(
		"Ok\tCave\tLoop\t\t\tt20\n"
		"BadShape\tCave\tZigzag\t\t\tt21\n"
		"BadLevel\tCave\tLoop\t\t999\tt22\n"
		"BadBoss\tCave\tLoop\t\t\tt23\tNobody\n"
		"BadItem\tCave\tLoop\t\t\tzzzz\n"
		"ok\tCave\tLoop\t\t\tt24\n",
		report);
	CHECK(maps.size() == 2);  // the Nobody boss is refused, the map still loads
	CHECK(report.Errors() == 5);
	const std::string text = Joined(report);
	CHECK(text.find("shape 'Zigzag'") != std::string::npos);
	CHECK(text.find("Level '999' is not a whole number between 1 and 255") != std::string::npos);
	CHECK(text.find("Boss 'Nobody'") != std::string::npos);
	CHECK(text.find("item code 'zzzz'") != std::string::npos);
	CHECK(text.find("already on row 2") != std::string::npos);
}

namespace {

auto Bosses() -> std::vector<BossDef> {
	Report report;
	const auto bosses = LoadBosses("Name\tBase\tMods\tMinions\nThe Drowned King\tzombie1\t5,9\t3\nGrave Warden\tskeleton1\n", Names(), report);
	REQUIRE(report.problems.empty());
	return bosses;
}

}  // namespace

TEST_CASE("bosses.txt rows load with their mods and minions") {
	const auto bosses = Bosses();
	REQUIRE(bosses.size() == 2);
	CHECK(bosses[0].name == "The Drowned King");
	CHECK(bosses[0].base == "zombie1");
	CHECK(bosses[0].mods == std::vector<int>{5, 9});
	CHECK(bosses[0].minions == 3);
	CHECK(bosses[1].mods.empty());
	CHECK(bosses[1].minions == 0);
}

TEST_CASE("a bosses.txt Name is trimmed of space, tab, CR and LF only (tools/install.ps1 does the same)") {
	Report report;
	const auto bosses = LoadBosses("Name\tBase\n  Pad\xA0 \tzombie1\n\xA0Lead\tzombie1\n", Names(), report);
	REQUIRE(bosses.size() == 2);
	CHECK(bosses[0].name == "Pad\xA0");  // a trailing non-breaking space stays, so the installer's key matches
	CHECK(BossKey(bosses[0].name) == "cartoboss:Pad_A0");
	CHECK(bosses[1].name == "\xA0Lead");
}

TEST_CASE("a bosses.txt Name is compared folding only A-Z (tools/install.ps1 does the same)") {
	Report report;
	const auto bosses = LoadBosses("Name\tBase\nRen\xC9\tzombie1\nREN\xE9\tzombie1\nrene\tzombie1\nRENE\tzombie1\n", Names(), report);
	REQUIRE(bosses.size() == 3);  // 0xC9 and 0xE9 are two names, rene and RENE are one
	CHECK(bosses[0].name == "Ren\xC9");
	CHECK(bosses[1].name == "REN\xE9");
	CHECK(bosses[2].name == "rene");
}

TEST_CASE("a bosses.txt entry named like a vanilla boss or monster, or with a bad cell, is skipped") {
	Report report;
	const auto bosses = LoadBosses(
		"Name\tBase\tMods\tMinions\n"
		"Bonebreak\tzombie1\n"
		"diablo\tzombie1\n"
		"NoBase\tnobody\n"
		"BadMods\tzombie1\t1,2,3,4\n"
		"BadMinions\tzombie1\t\t11\n"
		"Fine\tzombie1\n"
		"fine\tskeleton1\n",
		Names(), report);
	REQUIRE(bosses.size() == 1);
	CHECK(bosses[0].name == "Fine");
	CHECK(report.Errors() == 6);
	CHECK(Joined(report).find("vanilla boss or monster") != std::string::npos);
}

TEST_CASE("a bosses.txt Base that is a vanilla boss, a Mods id outside monumod.txt, or a 17th entry is skipped") {
	Report report;
	std::string body = "Name\tBase\tMods\nA\tandariel\nB\tzombie1\t200\nC\tzombie1\t44\nD\tleoricMapBoss\nE\tcolossal1\n";
	CHECK(LoadBosses(body, Names(), report).size() == 2);
	CHECK(report.Errors() == 3);
	const std::string text = Joined(report);
	CHECK(text.find("Base 'colossal1' is a vanilla boss") != std::string::npos);
	CHECK(text.find("Base 'andariel' is a vanilla boss") != std::string::npos);
	CHECK(text.find("not an id in monumod.txt") != std::string::npos);
	Report many;
	body = "Name\tBase\n";
	for (size_t i = 0; i < 40; ++i) {  // more than the old cap of 16: bosses.txt has no entry limit (issue #552)
		body += "Boss" + std::to_string(i) + "\tzombie1\n";
	}
	CHECK(LoadBosses(body, Names(), many).size() == 40);
	CHECK(many.Errors() == 0);
}

TEST_CASE("a Boss that names a cartoboss: key gets its own refusal") {
	const auto bosses = Bosses();
	Report report;
	const auto maps = LoadMaps(std::string(Header) + "A\tCave\tLoop\t\t\tt20\tcartoboss:The Drowned King\n", Names(), report, nullptr, &bosses);
	REQUIRE(maps.size() == 1);
	CHECK(maps[0].boss.empty());
	const std::string text = Joined(report);
	CHECK(text.find("superuniques.txt key the installer writes") != std::string::npos);
	CHECK(text.find("vanilla") == std::string::npos);
}

TEST_CASE("table text is UTF-8: Latin-1 and UTF-8 files with the same Boss name give the same name and key") {
	const std::string utf8 = "Name\tBase\nG\xC3\xA9rard \xC3\x96stberg\tzombie1\nR\xC3\xB6n\xC3\xA9, Jr.\tskeleton1\n";
	const std::string latin1 = "Name\tBase\nG\xE9rard \xD6stberg\tzombie1\nR\xF6n\xE9, Jr.\tskeleton1\n";
	bool fromLatin1 = true;
	CHECK(NormalizeTableText(utf8, &fromLatin1) == utf8);
	CHECK_FALSE(fromLatin1);
	CHECK(NormalizeTableText(latin1, &fromLatin1) == utf8);
	CHECK(fromLatin1);
	Report a, b;
	const auto fromUtf8 = LoadBosses(NormalizeTableText(utf8), Names(), a);
	const auto fromAnsi = LoadBosses(NormalizeTableText(latin1), Names(), b);
	REQUIRE(fromUtf8.size() == 2);
	REQUIRE(fromAnsi.size() == 2);
	CHECK(fromAnsi[0].name == "G\xC3\xA9rard \xC3\x96stberg");
	CHECK(fromAnsi[0].name == fromUtf8[0].name);
	CHECK(fromAnsi[1].name == fromUtf8[1].name);
	CHECK(BossKey(fromAnsi[0].name) == "cartoboss:G_C3_A9rard_20_C3_96stberg");
	CHECK(BossKey(fromAnsi[1].name) == BossKey(fromUtf8[1].name));
}

TEST_CASE("table text: a UTF-8 byte order mark is dropped, invalid UTF-8 takes the Latin-1 path, ASCII is untouched") {
	bool fromLatin1 = true;
	CHECK(NormalizeTableText("\xEF\xBB\xBFName\n", &fromLatin1) == "Name\n");
	CHECK_FALSE(fromLatin1);
	CHECK(NormalizeTableText("plain\ttext\n", &fromLatin1) == "plain\ttext\n");
	CHECK_FALSE(fromLatin1);
	CHECK(NormalizeTableText("", &fromLatin1).empty());
	CHECK(IsValidUtf8("\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"));
	for (const char* bad : {"\xE9", "\xC3", "\xC3(", "\xC0\x80", "\xE0\x80\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xFF", "\x80", "ab\xE2\x82"}) {
		CHECK_FALSE(IsValidUtf8(bad));
	}
	CHECK(NormalizeTableText("Ren\xE9", &fromLatin1) == "Ren\xC3\xA9");
	CHECK(fromLatin1);
	CHECK(NormalizeTableText("\xA0", &fromLatin1) == "\xC2\xA0");  // a lone Latin-1 non-breaking space
}

TEST_CASE("UTF-8 validator boundaries: invalid first bytes, overlong, surrogate and out-of-range forms are rejected, the edges are kept") {
	// Bytes that can never start a sequence (C0 C1 are always overlong, F5 and above are past U+10FFFF).
	for (const char* bad : {"\xC0\x80", "\xC1\xBF", "\xF5\x80\x80\x80", "\xFF"}) {
		CHECK_FALSE(IsValidUtf8(bad));
	}
	// Second byte outside the range its lead byte allows: overlong E0/F0, surrogates ED A0..BF, F0 below U+10000, F4 above U+10FFFF.
	for (const char* bad : {"\xE0\x9F\xBF", "\xE0\x80\x80", "\xED\xA0\x80", "\xED\xBF\xBF", "\xF0\x8F\xBF\xBF", "\xF0\x80\x80\x80",
	                        "\xF4\x90\x80\x80"}) {
		CHECK_FALSE(IsValidUtf8(bad));
	}
	// The first and last code point of each length class.
	for (const char* good : {"\xC2\x80", "\xDF\xBF", "\xE0\xA0\x80", "\xED\x9F\xBF", "\xEE\x80\x80", "\xEF\xBF\xBF", "\xF0\x90\x80\x80",
	                         "\xF4\x8F\xBF\xBF"}) {
		CHECK(IsValidUtf8(good));
	}
	// A Latin-1 string that happens to be valid UTF-8 is kept as UTF-8 (C3 A9 reads as one character, not as two Latin-1 ones).
	bool fromLatin1 = true;
	CHECK(NormalizeTableText("\xC3\xA9", &fromLatin1) == "\xC3\xA9");
	CHECK_FALSE(fromLatin1);
	// The same kind of bytes with a boundary violation fall back to Latin-1 and are converted.
	CHECK(NormalizeTableText("\xED\xA0\x80", &fromLatin1) == "\xC3\xAD\xC2\xA0\xC2\x80");
	CHECK(fromLatin1);
}

TEST_CASE("a boss entry's superuniques key can never equal a vanilla row") {
	CHECK(BossKey("The Drowned King") == "cartoboss:The_20Drowned_20King");
	CHECK(BossKey("King: a_b \"x\" Ren\xE9") == "cartoboss:King_3A_20a_5Fb_20_22x_22_20Ren_E9");  // ASCII only, one-to-one
	CHECK(BossKey("a_b") != BossKey("a b"));
	for (const std::string& vanilla : Names().superUniques) {
		CHECK(BossKey(vanilla) != vanilla);
	}
}

TEST_CASE("boss keys of UTF-8 names with different case match the installer's") {
	// Same keys tools/install.ps1 wrote for these names on a scratch copy of the vanilla tables (A-Z folded only, U+00A0 kept).
	CHECK(BossKey("Ren\xC3\xA9 Lost") == "cartoboss:Ren_C3_A9_20Lost");
	CHECK(BossKey("REN\xC3\x89 LOST") == "cartoboss:REN_C3_89_20LOST");
	CHECK(BossKey("Nbsp\xC2\xA0") == "cartoboss:Nbsp_C2_A0");
	CHECK(BossKey("\xC2\xA0Lead") == "cartoboss:_C2_A0Lead");
}

TEST_CASE("a map's Boss resolves to a bosses.txt entry only") {
	const auto bosses = Bosses();
	Report report;
	const auto maps = LoadMaps(std::string(Header) + "A\tCave\tLoop\t\t\tt20\tthe drowned king\n", Names(), report, nullptr, &bosses);
	REQUIRE(maps.size() == 1);
	CHECK(maps[0].boss == "The Drowned King");
	CHECK(report.problems.empty());
}

TEST_CASE("a vanilla or unknown Boss is refused with a message and the map opens without it") {
	const auto bosses = Bosses();
	Report report;
	const auto maps = LoadMaps(std::string(Header) +
		"A\tCave\tLoop\t\t\tt20\tBonebreak\n"
		"B\tCave\tLoop\t\t\tt21\tDiablo\n"
		"C\tCave\tLoop\t\t\tt22\tNobody\n"
		"D\tCave\tLoop\t\t\tt23\n",
		Names(), report, nullptr, &bosses);
	REQUIRE(maps.size() == 4);
	for (const MapDef& map : maps) {
		CHECK(map.boss.empty());
	}
	CHECK(report.Errors() == 3);
	const std::string text = Joined(report);
	CHECK(text.find("Boss 'Bonebreak' is a vanilla boss") != std::string::npos);
	CHECK(text.find("Boss 'Diablo' is a vanilla monster") != std::string::npos);
	CHECK(text.find("Boss 'Nobody' is not an entry in bosses.txt") != std::string::npos);
	CHECK(text.find("The map opens without a Boss.") != std::string::npos);
}

TEST_CASE("without bosses.txt every Boss is refused") {
	Report report;
	const auto maps = Load("A\tCave\tLoop\t\t\tt20\tAnything\n", report);
	REQUIRE(maps.size() == 1);
	CHECK(maps[0].boss.empty());
	CHECK(Joined(report).find("(there are none)") != std::string::npos);
}

TEST_CASE("the boss spawn path: its own row, else the base monster plain, else none") {
	CHECK(PickBossPath(true, true) == BossPath::Superunique);
	CHECK(PickBossPath(true, false) == BossPath::Superunique);
	CHECK(PickBossPath(false, true) == BossPath::PlainMonster);
	CHECK(PickBossPath(false, false) == BossPath::None);
}

TEST_CASE("a missing required column is a whole-file error and loads nothing") {
	Report report;
	CHECK(LoadMaps("Name\tTileset\nA\tCave\n", Names(), report).empty());
	CHECK(Joined(report).find("no 'Shape' column") != std::string::npos);
	Report noItem;
	CHECK(LoadMaps("Name\tTileset\tShape\nA\tCave\tLoop\n", Names(), noItem).empty());
	CHECK(Joined(noItem).find("no 'Item' column") != std::string::npos);
	Report empty;
	CHECK(LoadMaps("", Names(), empty).empty());
	CHECK(empty.Errors() == 1);
}

TEST_CASE("unknown columns are a note, not an error") {
	Report report;
	const auto maps = LoadMaps("Name\tTileset\tShape\tItem\tLvl\nA\tCave\tLoop\tt20\t5\n", Names(), report);
	CHECK(maps.size() == 1);
	CHECK(report.Errors() == 0);
	CHECK(Joined(report).find("note: maps.txt row 1: the column 'Lvl'") != std::string::npos);
}

TEST_CASE("names that cannot be checked are accepted when the game tables were unreadable") {
	Report report;
	const GameNames none;
	const auto maps = LoadMaps("Name\tTileset\tShape\tBoss\tItem\nA\tCave\tLoop\tAnything\tabcd\n", none, report);
	CHECK(maps.size() == 1);
}

TEST_CASE("windows line endings and a byte order mark are fine") {
	Report report;
	const auto maps = LoadMaps("\xEF\xBB\xBFName\tTileset\tShape\tItem\r\nA\tCave\tLoop\tt20\r\n", Names(), report);
	CHECK(maps.size() == 1);
	CHECK(report.problems.empty());
}

TEST_CASE("settings default to 20 percent events, Harrogath") {
	Report report;
	const Settings defaults = LoadSettings("", report);
	CHECK(defaults.eventChance == 20);
	CHECK(defaults.town == "Harrogath");
	CHECK(report.Errors() == 0);
	REQUIRE(report.problems.size() == 1);  // an empty optional file is a note
	CHECK(report.problems[0].severity == Severity::Note);
}

TEST_CASE("settings: blank means default, a bad value keeps it and says why") {
	Report report;
	const Settings s = LoadSettings("Setting\tValue\nEventChance\t\nTown\tLut Gholein\nEventChanse\t3\nPlayerStats\t7\n", report);
	CHECK(s.eventChance == 20);
	CHECK(s.town == "Harrogath");
	CHECK(s.playerStats == 1);
	CHECK(report.Errors() == 3);
	CHECK(Joined(report).find("Did you mean") != std::string::npos);
}

TEST_CASE("settings: PlayerStats is on by default and takes 0 or 1")
{
	Report report;
	CHECK(LoadSettings("Setting\tValue\nMapNames\t1\n", report).playerStats == 1);
	CHECK(LoadSettings("Setting\tValue\nplayerstats\t0\n", report).playerStats == 0);
	CHECK(report.Errors() == 0);
	CHECK(LoadSettings("Setting\tValue\nPlayerStats\t2\n", report).playerStats == 1);
	CHECK(report.Errors() == 1);
}

TEST_CASE("slots load and are found ignoring case") {
	Report report;
	const auto slots = LoadSlots("Slot\tLevel\nMaze\t138\nbroken\tx\n", report);
	REQUIRE(slots.size() == 1);
	CHECK(SlotLevel(slots, "maze") == 138);
	CHECK(SlotLevel(slots, "Other") == -1);
	CHECK(report.Errors() == 1);
}

TEST_CASE("slot level types are read from levels.txt") {
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nMaze\t138\nOther\t139\nGone\t500\n", report);
	ReadSlotLevelTypes(slots, "Name\tId\tLevelType\nA\t138\t3\nB\t139\t4\n");
	REQUIRE(slots.size() == 3);
	CHECK(slots[0].levelType == 3);
	CHECK(slots[1].levelType == 4);
	CHECK(slots[2].levelType == -1);
	ReadSlotLevelTypes(slots, "Name\tId\n");  // no LevelType column: nothing changes
	CHECK(slots[1].levelType == 4);
}

TEST_CASE("the Siege border rows are read from lvlprest.txt only when lvltypes.txt row 30 has their files (#549)") {
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nOutdoorSiege\t140\nOutdoor\t141\n", report);
	const std::string prest =
	    "Name\tDef\tDt1Mask\nAct 5 - Barricade Cliff Border 2\t882\t1944631\nCartographer Siege Border West\t1093\t3\nCartographer Siege Border East\t1094\t2049\n";
	const std::string types12 = "Name\tId\tFile 1\tFile 2\tFile 3\tFile 12\nAct 5 - Siege\t30\ta.dt1\tb.dt1\t0\tcliff.dt1\n";
	ReadSiegeBorders(slots, prest, types12);
	CHECK(slots[0].borderWest == 1093);
	CHECK(slots[0].borderEast == 1094);
	CHECK(slots[1].borderWest == 0);  // only the Siege slot
	// File 12 (bit 11) not set: the game's own row 30, which has 11 files, would draw nothing for the east border.
	ReadSiegeBorders(slots, prest, "Name\tId\tFile 1\tFile 2\nAct 5 - Siege\t30\ta.dt1\tb.dt1\n");
	CHECK(slots[0].borderWest == 0);
	CHECK(slots[0].borderEast == 0);
	ReadSiegeBorders(slots, prest, "");  // no lvltypes.txt in the mod
	CHECK(slots[0].borderWest == 0);
	ReadSiegeBorders(slots, "Name\tDef\tDt1Mask\nCartographer Siege Border West\t1093\t3\n", types12);  // one row only
	CHECK(slots[0].borderWest == 0);
}

TEST_CASE("the Preset tileset is refused: every map is generated") {
	Report report;
	CHECK(Load("Old\tPreset\tLoop\t\t\tt20\n", report).empty());
	const std::string text = Joined(report);
	CHECK(text.find("Preset maps are gone: use Cave or Crypt.") != std::string::npos);
	CHECK(text.find("is not known") == std::string::npos);
}

namespace {
const char* const SlotLevels =
    "Name\tId\tLevelType\nTown\t109\t1\nCave\t45\t3\nCartographer Maze\t138\t3\nCartographer Maze\t139\t4\n";
}

TEST_CASE("a Maze slot on a level the installer did not write is dropped") {
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nMaze\t140\n", report);
	ValidateSlots(slots, "Name\tId\tLevelType\nCartographer Maze\t138\t3\nSomeone's Level\t140\t3\n", report);
	CHECK(slots.empty());
	CHECK(SlotLevel(slots, MazeSlot) == -1);
	CHECK(Joined(report).find("not the level the installer wrote") != std::string::npos);
	CHECK(report.Errors() == 1);
	Report nameless;
	auto noName = LoadSlots("Slot\tLevel\nMaze\t138\n", nameless);
	ValidateSlots(noName, "Id\tLevelType\n138\t3\n", nameless);  // no Name column: it cannot be told, so the slot stays off
	CHECK(noName.empty());
}

TEST_CASE("a slot on a good installed level is kept") {
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nMaze\t138\n", report);
	ValidateSlots(slots, SlotLevels, report);
	REQUIRE(slots.size() == 1);
	CHECK(SlotLevel(slots, MazeSlot) == 138);
	CHECK(report.Errors() == 0);
}

TEST_CASE("a slot naming a vanilla level or a town is dropped and reported") {
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nMaze\t45\nTown\t109\nLow\t1\nEdge\t137\n", report);
	ValidateSlots(slots, SlotLevels, report);
	CHECK(slots.empty());
	CHECK(SlotLevel(slots, MazeSlot) == -1);
	const std::string text = Joined(report);
	CHECK(text.find("slot 'Maze' names level 45, a level of the original game") != std::string::npos);
	CHECK(text.find("slot 'Town' names level 109, a town") != std::string::npos);
	CHECK(report.Errors() == 4);
}

TEST_CASE("a slot whose level has no levels.txt row is dropped") {
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nMaze\t500\n", report);
	ValidateSlots(slots, SlotLevels, report);
	CHECK(slots.empty());
	CHECK(Joined(report).find("no row in levels.txt") != std::string::npos);
	Report unreadable;
	auto again = LoadSlots("Slot\tLevel\nMaze\t138\n", unreadable);
	ValidateSlots(again, "", unreadable);  // levels.txt could not be read: nothing can be checked, so the slot stays off
	CHECK(again.empty());
	CHECK(unreadable.Errors() == 1);
}

TEST_CASE("an old Preset slot row is dropped with a note") {
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nPreset\t139\nMaze\t138\n", report);
	ValidateSlots(slots, SlotLevels, report);
	REQUIRE(slots.size() == 1);
	CHECK(SlotLevel(slots, "Preset") == -1);
	CHECK(report.Errors() == 0);
	CHECK(Joined(report).find("can be deleted") != std::string::npos);
}

TEST_CASE("a second slot on the same level or with the same name is dropped") {
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nMaze\t138\nOther\t138\nmaze\t139\nThird\t139\n", report);
	ValidateSlots(slots, SlotLevels, report);
	REQUIRE(slots.size() == 2);
	CHECK(SlotLevel(slots, "Maze") == 138);
	CHECK(SlotLevel(slots, "Third") == 139);
	CHECK(report.Errors() == 2);
}

TEST_CASE("the Outdoor slot is refused unless it is a new level that levels.txt puts in Act 5") {
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nOutdoor\t140\nTown\t109\nLow\t137\n", report);
	ReadSlotLevelTypes(slots, "Id\tAct\n140\t4\n109\t4\n137\t4\n");
	CHECK(slots[0].act == 4);
	CHECK(OutdoorSlotRefusal(slots[0]).empty());
	CHECK(OutdoorSlotRefusal(slots[1]).find("vanilla") != std::string::npos);  // a town is a vanilla level
	CHECK(OutdoorSlotRefusal(slots[2]).find("vanilla") != std::string::npos);  // 137 is the last vanilla id

	ReadSlotLevelTypes(slots, "Id\tAct\n140\t2\n");  // another act: the game's own builder for that act would run on the slot
	CHECK(slots[0].act == 2);
	CHECK(OutdoorSlotRefusal(slots[0]).find("not read as Act 5") != std::string::npos);

	auto unread = LoadSlots("Slot\tLevel\nOutdoor\t140\n", report);
	CHECK(unread[0].act == -1);
	CHECK(OutdoorSlotRefusal(unread[0]).find("unknown") != std::string::npos);  // no Act column: refused, not guessed
	ReadSlotLevelTypes(unread, "Id\tDrlgType\n140\t3\n");
	CHECK(!OutdoorSlotRefusal(unread[0]).empty());
}

TEST_CASE("OutdoorProbe defaults to off and takes 0 or 1") {
	Report report;
	CHECK(LoadSettings("", report).outdoorProbe == 0);
	CHECK(LoadSettings("Setting\tValue\nOutdoorProbe\t1\n", report).outdoorProbe == 1);
	CHECK(report.Errors() == 0);
	CHECK(LoadSettings("Setting\tValue\nOutdoorProbe\t2\n", report).outdoorProbe == 0);  // out of range: the default is kept, with an error
	CHECK(report.Errors() == 1);
}

TEST_CASE("an old OutdoorBuild line is ignored with one note, not an error, and the other settings still load") {
	Report report;
	const Settings settings = LoadSettings("Setting\tValue\nOutdoorBuild\t0\noutdoorbuild\t1\nEventChance\t7\n", report);
	CHECK(report.Errors() == 0);
	CHECK(settings.eventChance == 7);
	REQUIRE(report.problems.size() == 1);
	CHECK(report.problems[0].text.find("no longer used") != std::string::npos);
	// Outdoor maps do not depend on any setting (Settings has no switch for them), so a 0 here cannot turn them off.
}

TEST_CASE("slot geometry (origin and declared size) is read from levels.txt only when all four columns parse") {
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nOutdoor\t140\nMaze\t139\n", report);
	ReadSlotLevelTypes(slots, "Id\tSizeX\tSizeY\tOffsetX\tOffsetY\tDrlgType\n140\t384\t320\t6000\t3000\t3\n139\t360\t360\t\t3000\t1\n");
	CHECK(slots[0].haveGeometry);
	CHECK(slots[0].sizeX == 384);
	CHECK(slots[0].sizeY == 320);
	CHECK(slots[0].offsetX == 6000);
	CHECK(slots[0].offsetY == 3000);
	CHECK(slots[0].drlgType == 3);
	CHECK(!slots[1].haveGeometry);  // a blank OffsetX: unknown, not 0
	CHECK(slots[1].drlgType == 1);
	auto noGeometry = LoadSlots("Slot\tLevel\nOutdoor\t140\n", report);
	ReadSlotLevelTypes(noGeometry, "Id\tSizeX\tSizeY\tDrlgType\n140\t384\t320\t3\n");  // no Offset columns
	CHECK(!noGeometry[0].haveGeometry);
	CHECK(noGeometry[0].drlgType == 3);
}

TEST_CASE("slot DrlgType is read from levels.txt too, and the Outdoor slot is checked against the tileset") {
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nPreset\t138\nOutdoor\t140\nMaze\t139\n", report);
	CHECK(slots[1].name == "Outdoor");
	ReadSlotLevelTypes(slots, "Name\tId\tDrlgType\tLevelType\nA\t138\t2\t2\nB\t139\t1\t3\nC\t140\t3\t21\n");
	CHECK(slots[0].drlgType == 2);
	CHECK(slots[1].drlgType == 3);
	CHECK(slots[1].levelType == 21);
	CHECK(slots[2].drlgType == 1);
	ReadSlotLevelTypes(slots, "Name\tId\tDrlgType\nC\t140\t1\n");  // only the DrlgType column: LevelType stays
	CHECK(slots[1].drlgType == 1);
	CHECK(slots[1].levelType == 21);

	CHECK(OutdoorLevelType("jungle") == 21);
	CHECK(OutdoorLevelType("Snow") == 31);
	CHECK(OutdoorLevelType("Cave") == -1);

	MapDef jungle;
	jungle.name = "Shorelines";
	jungle.tileset = "Jungle";
	CHECK(OutdoorSlotProblem(jungle, slots).find("DrlgType 1") != std::string::npos);
	ReadSlotLevelTypes(slots, "Name\tId\tDrlgType\tLevelType\nC\t140\t3\t21\n");
	CHECK(OutdoorSlotProblem(jungle, slots).empty());
	MapDef snow = jungle;
	snow.tileset = "Snow";
	CHECK(OutdoorSlotProblem(snow, slots).empty());  // a Snow map is checked against the OutdoorSnow slot, which this table does not have
	slots.push_back(slots[1]);                       // an OutdoorSnow slot on a level that has the Jungle LevelType
	slots.back().name = "OutdoorSnow";
	const std::string wrong = OutdoorSlotProblem(snow, slots);
	CHECK(wrong.find("OutdoorSnow") != std::string::npos);
	CHECK(wrong.find("LevelType 21") != std::string::npos);
	CHECK(wrong.find("needs 31") != std::string::npos);
	CHECK(wrong.find("Shorelines") != std::string::npos);
	slots.back().levelType = 31;
	CHECK(OutdoorSlotProblem(snow, slots).empty());
	CHECK(OutdoorSlotProblem(jungle, slots).empty());  // the Jungle map still looks at the Outdoor slot only

	MapDef cave = jungle;
	cave.tileset = "Cave";
	CHECK(OutdoorSlotProblem(cave, slots).empty());       // not an outdoor map
	CHECK(OutdoorSlotProblem(jungle, {}).empty());        // no Outdoor slot: the 'not installed' message says so
	auto unread = LoadSlots("Slot\tLevel\nOutdoor\t140\n", report);
	CHECK(OutdoorSlotProblem(jungle, unread).empty());    // levels.txt not read: never refuses on what it does not know
}

TEST_CASE("every map needs an Item: a blank cell is refused") {
	Report report;
	const auto maps = Load("Has\tCave\tLoop\t\t\tt20\nNone\tCave\tLoop\n", report);
	REQUIRE(maps.size() == 1);
	CHECK(maps[0].name == "Has");
	CHECK(report.Errors() == 1);
	CHECK(Joined(report).find("maps.txt row 3: the Item cell is empty") != std::string::npos);
	CHECK(Joined(report).find("This map is skipped.") != std::string::npos);
}

TEST_CASE("two maps may not share an item: the second is refused and names the first") {
	Report report;
	const auto maps = Load("A\tCave\tLoop\t\t\tt20\nB\tCave\tLoop\t\t\tt20\nC\tCave\tLoop\t\t\tt21\n", report);
	REQUIRE(maps.size() == 2);
	CHECK(maps[0].name == "A");
	CHECK(maps[1].name == "C");
	CHECK(report.Errors() == 1);
	CHECK(Joined(report).find("item 't20' already opens the map 'A' (row 2)") != std::string::npos);
}

TEST_CASE("a map's item needs item spell 16 when misc.txt could be read") {
	GameNames names = Names();
	names.haveItemSpells = true;
	names.itemSpells = {{"t20", MapItemSpell}, {"t21", 0}, {"t22", 29}};
	Report report;
	const auto maps = LoadMaps(std::string(Header) + "Ok\tCave\tLoop\t\t\tt20\nBlank\tCave\tLoop\t\t\tt21\nOther\tCave\tLoop\t\t\tt22\nWeapon\tCave\tLoop\t\t\tshm1\n", names, report);
	REQUIRE(maps.size() == 1);
	CHECK(maps[0].name == "Ok");
	const std::string text = Joined(report);
	CHECK(text.find("Item 't21' cannot open a map: it needs item spell 16 (pSpell in misc.txt), and it has 0.") != std::string::npos);
	CHECK(text.find("it has 29.") != std::string::npos);
	CHECK(text.find("Item 'shm1' cannot open a map") != std::string::npos);
	CHECK(text.find("it is not a misc.txt item.") != std::string::npos);
}

TEST_CASE("a map item with compactsave 1 gets a note, one with compactsave 0 does not") {
	GameNames names = Names();
	names.haveItemSpells = true;
	names.itemSpells = {{"t20", MapItemSpell}, {"t21", MapItemSpell}};
	names.compactItems = {"t21"};
	Report report;
	const auto maps = LoadMaps(std::string(Header) + "A\tCave\tLoop\t\t\tt20\nB\tCave\tLoop\t\t\tt21\n", names, report);
	CHECK(maps.size() == 2);
	const std::string text = Joined(report);
	CHECK(text.find("Item 't21' has compactsave 1") != std::string::npos);
	CHECK(text.find("Item 't20' has compactsave") == std::string::npos);
}

TEST_CASE("a map item with a blank spellicon or one of 0 to 9 gets a note, one with -1 does not") {
	GameNames names = Names();
	names.haveItemSpells = true;
	names.itemSpells = {{"t20", MapItemSpell}, {"t21", MapItemSpell}};
	names.cursorItems = {"t21"};
	Report report;
	const auto maps = LoadMaps(std::string(Header) + "A\tCave\tLoop\t\t\tt20\nB\tCave\tLoop\t\t\tt21\n", names, report);
	CHECK(maps.size() == 2);
	const std::string text = Joined(report);
	CHECK(text.find("Item 't21' has a blank spellicon or one of 0 to 9") != std::string::npos);
	CHECK(text.find("Item 't20' has a spellicon") == std::string::npos);
}

TEST_CASE("item codes are matched ignoring case in the item tables and the spell check") {
	GameNames names = Names();
	names.haveItemSpells = true;
	names.itemSpells = {{"t20", MapItemSpell}, {"t21", 0}};
	names.itemCodes.push_back("t20");
	names.itemCodes.push_back("t21");
	Report report;
	const auto maps = LoadMaps(std::string(Header) + "Up\tCave\tLoop\t\t\tT20\nBlank\tCave\tLoop\t\t\tT21\n", names, report);
	REQUIRE(maps.size() == 1);
	CHECK(maps[0].name == "Up");
	CHECK(report.Errors() == 1);  // only T21's spell
}

TEST_CASE("an item opens exactly the map that names it, and any other item opens none") {
	Report report;
	const auto maps = Load("Hat\tCave\tLoop\t\t\tshm1\nShore\tCave\tLoop\t\t\tt20\n", report);
	REQUIRE(maps.size() == 2);
	CHECK(FindMapByItem(maps, "shm1")->name == "Hat");
	CHECK(FindMapByItem(maps, "t20")->name == "Shore");
	CHECK(FindMapByItem(maps, "T20")->name == "Shore");
	CHECK(FindMapByItem(maps, "tsc") == nullptr);
	CHECK(FindMapByItem(maps, "") == nullptr);
	CHECK(FindMapByItem({}, "t20") == nullptr);
	// a map is still found by name for "cartographer open"
	CHECK(FindMap(maps, "shore")->item == "t20");
}

TEST_CASE("gates: Hell, Harrogath, level, one map per game, a free spot") {
	const MapDef map = TestMap();
	GateState ok;
	ok.difficulty = Hell;
	ok.charLevel = 90;
	ok.areaId = ok.townId = 109;
	CHECK(CheckGates(map, ok) == Gate::Open);

	GateState s = ok;
	s.difficulty = Nightmare;
	CHECK(CheckGates(map, s) == Gate::Difficulty);
	s.difficulty = Normal;
	CHECK(CheckGates(map, s) == Gate::Difficulty);
	CHECK(RefusalText(Gate::Difficulty, map, s) == "Cartographer: Test can only be opened in Hell.");
	s = ok;
	s.areaId = 40;
	CHECK(CheckGates(map, s) == Gate::NotInTown);
	s = ok;
	s.openings = 1;
	CHECK(CheckGates(map, s) == Gate::AlreadyOpen);
	s = ok;
	s.spotFree = false;
	CHECK(CheckGates(map, s) == Gate::NoSpot);

	MapDef high = map;
	high.minCharLevel = 80;
	s = ok;
	s.charLevel = 70;
	CHECK(CheckGates(high, s) == Gate::CharLevel);
	CHECK(RefusalText(Gate::CharLevel, high, s).find("needs character level 80 (you are 70)") != std::string::npos);
	CHECK(RefusalText(Gate::AlreadyOpen, map, s).find("already been opened in this game") != std::string::npos);
}

TEST_CASE("the UseConsume patch keeps the guard clear and also skips the removal on al 0 (#592)") {
	// The 19 bytes at 0x4f5923 of the 0x6ab3782c dump: mov rax,[rsp+0x78]; mov [rbp-0x60],r12b; cmp [rax+1],r12b; je +0xED.
	const uint8_t live[UseConsumePatchSize] = {0x48, 0x8B, 0x44, 0x24, 0x78, 0x44, 0x88, 0x65, 0xA0, 0x44, 0x38, 0x60, 0x01, 0x0F, 0x84, 0xED, 0x00, 0x00, 0x00};
	uint8_t out[UseConsumePatchSize] = {};
	REQUIRE(MakeUseConsumePatch(live, out));
	// mov [rbp-0x60],r12b; mov rcx,[rsp+0x78]; and al,[rcx+1]; je to the same target (0x4f5a23 = site + 0x100 = site + 18 + 0xEE); nop
	const uint8_t want[UseConsumePatchSize] = {0x44, 0x88, 0x65, 0xA0, 0x48, 0x8B, 0x4C, 0x24, 0x78, 0x22, 0x41, 0x01, 0x0F, 0x84, 0xEE, 0x00, 0x00, 0x00, 0x90};
	CHECK(std::memcmp(out, want, sizeof(want)) == 0);
	CHECK(0x13 + 0xED == 12 + 6 + 0xEE);  // both jumps land on the same byte
	// The hook's two answers: 0xFF AND a set flag is nonzero (removed), 0 AND anything is zero (kept).
	CHECK((UseConsumeRemove & 1) != 0);
	CHECK(UseConsumeKeep == 0);
	uint8_t other[UseConsumePatchSize];
	std::memcpy(other, live, sizeof(other));
	other[10] = 0x39;  // another instruction than recorded: left off
	CHECK_FALSE(MakeUseConsumePatch(other, out));
	Pattern p{};
	CHECK(ParsePattern(UseConsumeSignature, &p));
	CHECK(p.size == 24);
}

TEST_CASE("a portal is open only when the native call succeeded and counted it (#589)") {
	CHECK(PortalOpened(1, 0, 1));
	CHECK_FALSE(PortalOpened(0, 0, 0));  // refused: "can't do that"
	CHECK_FALSE(PortalOpened(1, 0, 0));  // returned 1 with no portal object: nothing was made, so the map must not count as open
	CHECK_FALSE(PortalOpened(0, 0, 1));
}

TEST_CASE("an old Difficulty column is ignored with a note, not an error") {
	Report report;
	const auto maps = LoadMaps("Name\tTileset\tShape\tItem\tDifficulty\nOld\tCave\tCorridor\tt20\tNormal\nBad\tCave\tLoop\tt21\tSoon\n", Names(), report);
	CHECK(maps.size() == 2);
	CHECK(report.Errors() == 0);
	REQUIRE(report.problems.size() == 1);
	CHECK(report.problems[0].severity == Severity::Note);
	CHECK(Joined(report).find("the column 'Difficulty' is ignored: maps can only be opened in Hell.") != std::string::npos);
	GateState state;
	state.difficulty = Normal;
	state.charLevel = 90;
	state.areaId = state.townId = 109;
	CHECK(CheckGates(maps[0], state) == Gate::Difficulty);
	state.difficulty = Hell;
	CHECK(CheckGates(maps[0], state) == Gate::Open);
}

TEST_CASE("the second open is refused after the first counts") {
	const MapDef map = TestMap();
	GateState state;
	state.difficulty = Hell;
	state.charLevel = 99;
	state.areaId = state.townId = 109;
	CHECK(CheckGates(map, state) == Gate::Open);
	state.openings = 1;  // OpenRedPortal counted the first
	CHECK(CheckGates(map, state) == Gate::AlreadyOpen);
}

TEST_CASE("signatures: parse, wildcards, and a unique match") {
	Pattern p{};
	CHECK(ParsePattern("48 8B ?? 05", &p));
	CHECK(p.size == 4);
	CHECK_FALSE(ParsePattern("?? 8B", &p));
	CHECK_FALSE(ParsePattern("4", &p));
	CHECK_FALSE(ParsePattern("GG 11", &p));
	CHECK_FALSE(ParsePattern("", &p));
	REQUIRE(ParsePattern("48 8B ?? 05", &p));
	const uint8_t data[] = {0x00, 0x48, 0x8B, 0x11, 0x05, 0x48, 0x8B, 0x22, 0x06, 0x48, 0x8B, 0x33, 0x05};
	size_t at = 0;
	CHECK(FindPattern(data, sizeof(data), p, &at) == 2);  // two matches: a part with this signature stays off
	CHECK(at == 1);
	Pattern q{};
	REQUIRE(ParsePattern("48 8B 22 06", &q));
	CHECK(FindPattern(data, sizeof(data), q, &at) == 1);
	CHECK(at == 5);
	Pattern none{};
	REQUIRE(ParsePattern("DE AD", &none));
	CHECK(FindPattern(data, sizeof(data), none, &at) == 0);
}

TEST_CASE("call-site signatures: the return address is the match + 5, only for one match that starts at a call") {
	Pattern p{};
	REQUIRE(ParsePattern(sig::MainRollCall, &p));
	const uint8_t call[] = {0x90, 0xE8, 0x80, 0x13, 0x00, 0x00, 0x8B, 0xD0, 0xBF, 0x02, 0x00, 0x00, 0x00, 0x8B, 0x45, 0x40, 0x85, 0xC0, 0x0F, 0x45, 0xD0, 0x90};
	size_t at = 0;
	REQUIRE(FindPattern(call, sizeof(call), p, &at) == 1);
	CHECK(at == 1);
	CHECK(ReturnAfterCall(call + at) == call + 6);  // 0x442e7b -> 0x442e80 on build 93847
	uint8_t twice[2 * sizeof(call)];
	std::memcpy(twice, call, sizeof(call));
	std::memcpy(twice + sizeof(call), call, sizeof(call));
	CHECK(FindPattern(twice, sizeof(twice), p, &at) == 2);  // not unique: the part stays off
	uint8_t other[sizeof(call)];
	std::memcpy(other, call, sizeof(call));
	other[17] = 0xC1;  // a caller followed by other code
	CHECK(FindPattern(other, sizeof(other), p, &at) == 0);  // not found: the part stays off
	CHECK(ReturnAfterCall(call) == nullptr);  // an override that does not start at an E8
	CHECK(ReturnAfterCall(nullptr) == nullptr);
	Pattern lit{};
	REQUIRE(ParsePattern(sig::InstanceCall, &lit));
	CHECK(lit.bytes[0] == 0xE8);  // both built-in call-site signatures start at the call
	CHECK(p.bytes[0] == 0xE8);
}

TEST_CASE("signatures: every recorded part signature parses and has at least 24 bytes") {
	const char* const all[] = {sig::ItemSpellCheck, sig::ItemSpellUse, sig::ItemRecord, sig::UnitRoom, sig::RoomLevelId,
	                           sig::ClientMessage, sig::OpenRedPortal, sig::GameCounter, sig::UnitStat, sig::UnitCoords, sig::FindFreeSpot, sig::PlayerTick,
	                           sig::LevelBuild, sig::MazeWalk, sig::MazeEntranceExit, sig::MazeRingGrower, sig::MazeAddRoom, sig::MazeLinkRooms, sig::MazePiecePicker, sig::ArrivalFinder, sig::ArrivalRoomFinder, sig::DataTablesBase, sig::NameToRow,
	                           sig::OutdoorEntry, sig::OutdoorAct5Builder, sig::PieceStamp, sig::VoidCell, sig::UnitMove, sig::LightsGetterCall};
	for (const char* text : all) {
		Pattern p{};
		INFO(text);
		CHECK(ParsePattern(text, &p));
		CHECK(p.size >= 24);  // a lower bound only: uniqueness in the game is shown by tools/check_portal_signatures.py
	}
	// The flag test is a 9-byte function (`mov eax,[rcx+0x50]; and eax,0x30000; ret`); its signature stops at the `ret`, so it is short.
	Pattern flag{};
	CHECK(ParsePattern(sig::ArrivalFlagTest, &flag));
	CHECK(flag.size == 9);
}

TEST_CASE("signatures: every map stats part signature parses; the hooked one pins the 14 bytes it cuts") {
	const char* const all[] = {sig::NewStatList, sig::SetListStat, sig::AttachStatList, sig::DetachStatList, sig::FreeStatList, sig::MonsterSetup};
	for (const char* text : all) {
		Pattern p{};
		INFO(text);
		CHECK(ParsePattern(text, &p));
		CHECK(p.size >= 15);
	}
	Pattern hook{};
	REQUIRE(ParsePattern(sig::MonsterSetup, &hook));
	CHECK(hook.size == 21);
	for (size_t i = 0; i < 14; ++i) {
		CHECK_FALSE(hook.wild[i]);  // the guard is the exact entry bytes
	}
}

TEST_CASE("signatures: the hooked maze parts pin every byte their hook cuts") {
	const struct { const char* text; uint32_t cut; } hooked[] = {
		{sig::LevelBuild, 14}, {sig::MazeWalk, 18}, {sig::MazeEntranceExit, 17}, {sig::MazeRingGrower, 14}};
	for (const auto& h : hooked) {
		Pattern p{};
		INFO(h.text);
		REQUIRE(ParsePattern(h.text, &p));
		REQUIRE(p.size >= h.cut);
		for (uint32_t i = 0; i < h.cut; ++i) {
			CHECK(!p.wild[i]);
		}
	}
}

TEST_CASE("an open request is served once, in time, and expires when the game never serves it") {
	OpenRequest request;
	CHECK(request.Take(0, 5000).state == OpenRequest::State::None);
	request.Post("Preset", 1000);
	CHECK(request.Pending());
	const OpenRequest::Taken ready = request.Take(2000, 5000);
	CHECK(ready.state == OpenRequest::State::Ready);
	CHECK(ready.map == "Preset");
	CHECK_FALSE(request.Pending());
	CHECK(request.Take(2001, 5000).state == OpenRequest::State::None);  // served once
	request.Post("Preset", 1000);
	CHECK(request.Take(6001, 5000).state == OpenRequest::State::Expired);
	request.Post("S", 100);
	CHECK_FALSE(request.Stale(5100, 5000));
	CHECK(request.Stale(5101, 5000));
	request.Clear();
	CHECK_FALSE(request.Stale(99999, 5000));
	request.Post("A", 0);
	request.Post("B", 10);  // a newer request replaces the older one
	CHECK(request.Take(20, 5000).map == "B");
	request.Post("C", 0);
	request.Clear();
	CHECK(request.Take(1, 5000).state == OpenRequest::State::None);
}

TEST_CASE("spelling suggestions") {
	CHECK(Suggest("Jungel", TilesetNames()) == "Jungle");
	CHECK(Suggest("zzzzzz", TilesetNames()).empty());
	CHECK(DidYouMean("lopp", {"Loop", "Winding"}) == " Did you mean 'Loop'?");
}

TEST_CASE("long words get no suggestion, and a report stops listing after 200 problems") {
	CHECK(Suggest(std::string(5000, 'a'), {"aaaa"}).empty());
	Report report;
	for (int i = 1; i <= 500; ++i) {
		report.Error("maps.txt", i, "bad");
	}
	CHECK(report.Errors() == 200);
	CHECK(report.problems.size() == 201);
	Report other;
	other.Error("cartographer.txt", 1, "bad");
	CHECK(other.Errors() == 1);
}

// --- The example pack (examples/first-map) is what docs/cartographer/tables.md and the README show. -------------------

namespace {

auto ExampleFile(const char* name) -> std::string {
	std::ifstream in(std::string(CARTOGRAPHER_EXAMPLE_DIR) + "/" + name, std::ios::binary);
	REQUIRE_MESSAGE(in.good(), name);
	std::ostringstream text;
	text << in.rdbuf();
	return text.str();
}

auto ExampleNames() -> GameNames {
	GameNames n = Names();
	n.monsters.push_back("quillrat1");
	n.superUniques.push_back("Bishibosh");
	n.haveItemSpells = true;
	n.itemSpells = {{"t20", 16}, {"t21", 16}, {"t22", 16}};
	return n;
}

}  // namespace

TEST_CASE("the example pack's maps.txt and cartographer.txt load with no problems") {
	Report report;
	const auto bosses = LoadBosses(ExampleFile("bosses.txt"), ExampleNames(), report);
	const auto maps = LoadMaps(ExampleFile("maps.txt"), ExampleNames(), report, nullptr, &bosses);
	CHECK_MESSAGE(report.problems.empty(), Joined(report));
	REQUIRE(bosses.size() == 1);
	REQUIRE(maps.size() == 3);
	CHECK(maps[0].boss == "Shoreline Warden");
	CHECK(maps[0].name == "Shorelines");
	CHECK(maps[0].item == "t20");
	CHECK(maps[0].size == "ExtraLarge");
	CHECK(maps[0].level == 90);
	CHECK(maps[0].monsters.size() == 2);
	CHECK(maps[0].minCharLevel == 80);
	CHECK(maps[1].shape == "Loop");
	CHECK(maps[1].level == 85);  // blank cells keep the defaults

	Report settingsReport;
	const Settings settings = LoadSettings(ExampleFile("cartographer.txt"), settingsReport);
	CHECK_MESSAGE(settingsReport.problems.empty(), Joined(settingsReport));
	CHECK(settings.eventChance == 20);
	CHECK(settings.town == "Harrogath");
}

TEST_CASE("MapNames is on unless cartographer.txt turns it off") {
	Report none;
	CHECK(LoadSettings("Setting\tValue\n", none).mapNames == 1);
	Report off;
	CHECK(LoadSettings("Setting\tValue\nMapNames\t0\n", off).mapNames == 0);
}

TEST_CASE("the example pack loads every file: maps, settings, shapes and mapevents") {
	Report report;
	const cartographer::layout::ShapeTable shapes = LoadShapes(ExampleFile("shapes.txt"), report);
	const auto events = LoadMapEvents(ExampleFile("mapevents.txt"), report);
	const auto bosses = LoadBosses(ExampleFile("bosses.txt"), ExampleNames(), report);
	const auto maps = LoadMaps(ExampleFile("maps.txt"), ExampleNames(), report, &shapes, &bosses);
	CHECK_MESSAGE(report.problems.empty(), Joined(report));
	REQUIRE(shapes.shapes.size() == 1);
	CHECK(shapes.shapes[0].name == "Snake");
	REQUIRE(events.size() == 3);
	CHECK(events[0].name == "The Drowned King");
	CHECK(events[0].kind == cartographer::events::Kind::Boss);
	CHECK(events[0].count == 6);
	CHECK(events[0].weight == 2);
	CHECK(events[1].drop.empty());
	CHECK(events[2].drop == "Act 5 (H) Super C");
	CHECK(maps.size() == 3);
}

TEST_CASE("shapes.txt: a good row loads, a bad row is reported with its line and skipped") {
	Report report;
	const auto shapes = LoadShapes("Name\tBase\tMinPath\tMaxPath\nSnake\tWinding\t12\t16\nBroken\tWinding\tmany\t16\nCorridor\n", report);
	REQUIRE(shapes.shapes.size() == 1);
	CHECK(shapes.shapes[0].name == "Snake");
	REQUIRE(report.problems.size() == 2);  // the built-in name Corridor is refused too
	CHECK(report.problems[0].file == "shapes.txt");
	CHECK(report.problems[0].line == 3);
	CHECK_MESSAGE(Report::Line(report.problems[0]).find("shapes.txt row 3: MinPath must be a whole number") == 0, Report::Line(report.problems[0]));
	Report empty;
	CHECK(LoadShapes("", empty).shapes.empty());
	REQUIRE(empty.problems.size() == 1);
	CHECK(empty.problems[0].severity == Severity::Note);
}

TEST_CASE("maps.txt Shape may name a shapes.txt row, ignoring case; an unknown name is an error") {
	Report report;
	const auto shapes = LoadShapes("Name\tBase\nSnake\tWinding\n", report);
	REQUIRE(report.problems.empty());
	const std::string text = std::string(Header) +
	                         "Eel\tCave\tsnake\t\t\tt20\n"
	                         "Worm\tCave\tSerpent\t\t\tt21\n"
	                         "Plain\tCave\tLoop\t\t\tt22\n";
	Report maps;
	const auto loaded = LoadMaps(text, Names(), maps, &shapes);
	REQUIRE(loaded.size() == 2);
	CHECK(loaded[0].shape == "Snake");
	CHECK(loaded[1].shape == "Loop");
	REQUIRE(maps.Errors() == 1);
	CHECK(maps.problems[0].line == 3);
	CHECK(maps.problems[0].text.find("shape 'Serpent' is not known.") == 0);
	CHECK(maps.problems[0].text.find("'Snake'") != std::string::npos);
	// Without a shapes.txt the same name is an error.
	Report without;
	CHECK(LoadMaps(text, Names(), without).size() == 1);
	CHECK(without.Errors() == 2);
}

TEST_CASE("retired: the Properties column of maps.txt and the Properties and ItemStats settings are noted and ignored") {
	Report maps;
	const auto loaded = LoadMaps("Name\tTileset\tShape\tItem\tProperties\nA\tCave\tLoop\tt20\t4\n", Names(), maps);
	CHECK(loaded.size() == 1);
	CHECK(maps.Errors() == 0);
	REQUIRE(maps.problems.size() == 1);
	CHECK(maps.problems[0].text.find("'Properties' is no longer used") != std::string::npos);
	Report settings;
	LoadSettings("Setting\tValue\nProperties\t8\nItemStats\t1\nEventChance\t30\n", settings);
	CHECK(settings.Errors() == 0);
	REQUIRE(settings.problems.size() == 2);
	CHECK(settings.problems[0].severity == Severity::Note);
	CHECK(settings.problems[0].text.find("'Properties' is no longer used") != std::string::npos);
	CHECK(settings.problems[1].text.find("'ItemStats' is no longer used") != std::string::npos);
}

TEST_CASE("a leftover mapstats.txt is noted as retired, not an error") {
	Report report;
	NoteRetiredMapStats(report);
	CHECK(report.Errors() == 0);
	REQUIRE(report.problems.size() == 1);
	CHECK(report.problems[0].severity == Severity::Note);
	CHECK(report.problems[0].file == "mapstats.txt");
	CHECK(report.problems[0].text.find("no longer used") != std::string::npos);
}

TEST_CASE("repeated header columns are reported in maps and mapevents") {
	Report events;
	CHECK(LoadMapEvents("Name\tKind\tSpawn\tName\nA\tBoss\tx\tB\n", events).size() == 1);
	CHECK(events.Errors() == 1);
	Report maps;
	LoadMaps(std::string("Name\tTileset\tShape\tItem\tItem\nA\tJungle\tLoop\tt20\tt21\n"), Names(), maps);
	bool seen = false;
	for (const Problem& p : maps.problems) {
		seen = seen || p.text.find("appears more than once") != std::string::npos;
	}
	CHECK(seen);
}

TEST_CASE("mapevents.txt: rows load; bad rows are skipped with the row's line") {
	Report report;
	const auto events = LoadMapEvents(
	    "Name\tKind\tSpawn\tCount\tWaves\tDrop\tMessage\tWeight\n"
	    "Ambush A\tAmbush\tzombie1\t5\t4\t\t\t1\n"
	    "Bad kind\tAmbsh\tzombie1\t\t\t\t\t\n"
	    "Bad count\tHorde\tzombie1\tlots\t\t\t\t\n"
	    "No spawn\tBoss\t\t\t\t\t\t\n"
	    "Hoard\tTreasure\tchest\t\t\t\t\t\n",
	    report);
	REQUIRE(events.size() == 2);
	CHECK(events[0].waves == 4);
	CHECK(events[1].name == "Hoard");
	CHECK(report.Errors() == 3);
	REQUIRE(report.problems.size() == 4);
	CHECK(report.problems[0].line == 3);
	CHECK_MESSAGE(report.problems[0].text.find("'Bad kind' has Kind 'Ambsh', which is not a Kind. Did you mean Ambush?") == 0, report.problems[0].text);
	CHECK(report.problems[1].line == 4);
	CHECK(report.problems[1].text.find("Count 'lots'") != std::string::npos);
	CHECK(report.problems[2].line == 5);
	CHECK(report.problems[3].severity == Severity::Note);  // a Treasure with no Drop
	CHECK(report.problems[3].line == 6);

	Report none;
	CHECK(LoadMapEvents("", none).empty());
	REQUIRE(none.problems.size() == 1);
	CHECK(none.problems[0].severity == Severity::Note);
}

TEST_CASE("mapevents.txt: Waves is only read on Ambush rows; a number beyond int32 gets the range message") {
	Report report;
	const auto events = LoadMapEvents(
	    "Name\tKind\tSpawn\tCount\tWaves\n"
	    "Boss row\tBoss\tDiablo\t\tabc\n"
	    "Ambush bad\tAmbush\tzombie1\t\tabc\n"
	    "Big\tHorde\tzombie1\t3000000000\t\n",
	    report);
	REQUIRE(events.size() == 1);
	CHECK(events[0].name == "Boss row");
	CHECK(!events[0].waves.has_value());
	REQUIRE(report.Errors() == 2);
	CHECK(report.problems[0].line == 3);
	CHECK(report.problems[0].text.find("Waves 'abc'") != std::string::npos);
	CHECK(report.problems[1].line == 4);
	CHECK(report.problems[1].text.find("not a whole number") == std::string::npos);
}

TEST_CASE("a value cut to int32 gets a suffix naming what was typed; the message is not changed") {
	Report events;
	LoadMapEvents("Name\tKind\tSpawn\tCount\nBig\tHorde\tzombie1\t3000000000\n", events);
	REQUIRE(events.Errors() == 1);
	CHECK_MESSAGE(events.problems[0].text.find("has Count 2147483647.") != std::string::npos, events.problems[0].text);
	CHECK_MESSAGE(events.problems[0].text.find("(you typed 3000000000)") != std::string::npos, events.problems[0].text);
}

TEST_CASE("no suffix for a value that was not cut, or an empty Weight") {
	Report events;
	LoadMapEvents("Name\tKind\tSpawn\tCount\nCount 0\tHorde\tzombie1\t+0\n", events);
	REQUIRE(events.Errors() == 1);
	CHECK_MESSAGE(events.problems[0].text.find("you typed") == std::string::npos, events.problems[0].text);
	CHECK_MESSAGE(events.problems[0].text.find("'Count 0'") != std::string::npos, events.problems[0].text);
}

TEST_CASE("the suffix names only the label the message is about; a Name is kept as typed") {
	Report a;
	LoadMapEvents("Name\tKind\tSpawn\tCount\tWeight\nWeight 2147483647\tHorde\tzombie1\t0\t99999999999\n", a);
	REQUIRE(a.Errors() == 1);
	CHECK_MESSAGE(a.problems[0].text.find("'Weight 2147483647' has Count 0.") != std::string::npos, a.problems[0].text);
	CHECK_MESSAGE(a.problems[0].text.find("you typed") == std::string::npos, a.problems[0].text);

	Report b;
	LoadMapEvents("Name\tKind\tSpawn\tCount\nCount 2147483647\tBogus\tzombie1\t3000000000\n", b);
	REQUIRE(b.Errors() == 1);
	CHECK_MESSAGE(b.problems[0].text.find("'Count 2147483647' has Kind 'Bogus'") != std::string::npos, b.problems[0].text);
	CHECK_MESSAGE(b.problems[0].text.find("you typed") == std::string::npos, b.problems[0].text);
}

TEST_CASE("a Kind that holds \"' has Count\" does not get the Count suffix") {
	Report report;
	LoadMapEvents("Name\tKind\tSpawn\tCount\nx\tBogus' has Count x\tzombie1\t3000000000\n", report);
	REQUIRE(report.Errors() == 1);
	CHECK_MESSAGE(report.problems[0].text.find("'x' has Kind 'Bogus' has Count x'") != std::string::npos, report.problems[0].text);
	CHECK_MESSAGE(report.problems[0].text.find("you typed") == std::string::npos, report.problems[0].text);
}

TEST_CASE("a repeated unknown column is reported once") {
	const GameNames names;
	Report report;
	LoadMaps("Name\tTileset\tShape\tItem\tColour\tcolour\nA\tCave\tCorridor\tt20\t\t\n", names, report, nullptr);
	int unused = 0;
	for (const Problem& p : report.problems) {
		unused += p.text.find("is not used") != std::string::npos ? 1 : 0;
	}
	CHECK(unused == 1);
}

TEST_CASE("no notice when core-maps is not loaded") {
	CHECK(carto::CoreMapsNotice(false).empty());
}

TEST_CASE("the notice names core-maps and says to use one") {
	const std::string text = carto::CoreMapsNotice(true);
	CHECK(text.find("core-maps") != std::string::npos);
	CHECK(text.find("Remove one") != std::string::npos);
}

TEST_CASE("Jungle and Snow are ready tilesets and open through the Outdoor and OutdoorSnow slots; Cave, Crypt and Lava through their own maze slots") {
	Report report;
	const auto maps = Load("Wild\tJungle\tWinding\t\t\tt20\nDeep\tCave\tLoop\t\t\tt21\n", report);
	REQUIRE(maps.size() == 2);
	CHECK(report.Errors() == 0);
	CHECK(MapIsOutdoor(maps[0]));
	CHECK(std::string(MapSlotName(maps[0])) == "Outdoor");
	CHECK(!MapIsOutdoor(maps[1]));
	CHECK(std::string(MapSlotName(maps[1])) == MazeSlot);
	const auto ready = ReadyTilesetNames();
	CHECK(std::find(ready.begin(), ready.end(), "Jungle") != ready.end());
	CHECK(std::find(ready.begin(), ready.end(), "Snow") != ready.end());
	Report snowReport;
	const auto snowMaps = Load("Frost\tSnow\tWinding\t\t\tt22\n", snowReport);
	REQUIRE(snowMaps.size() == 1);
	CHECK(snowReport.Errors() == 0);
	CHECK(MapIsOutdoor(snowMaps[0]));
	CHECK(std::string(MapSlotName(snowMaps[0])) == "OutdoorSnow");
}

TEST_CASE("a maze open is refused while a map of another maze tileset is open and unbuilt") {
	Report report;
	const auto maps = Load("Deep\tCave\tLoop\t\t\tt21\nTomb\tCrypt\tLoop\t\t\tt23\nWild\tJungle\tWinding\t\t\tt20\nBurn\tLava\tLoop\t\t\tt24\n", report);
	REQUIRE(maps.size() == 4);
	const MapDef& cave = maps[0];
	const MapDef& crypt = maps[1];
	const MapDef& jungle = maps[2];
	CHECK(MazeOpenConflict(maps[3], "Crypt").find("Crypt map is already open") != std::string::npos);
	CHECK(MazeOpenConflict(cave, "Cave").empty());
	CHECK(MazeOpenConflict(cave, "").empty());          // nothing pending
	CHECK(MazeOpenConflict(cave, "Cave").empty());      // the same tileset replaces its own job
	CHECK(MazeOpenConflict(cave, "cave").empty());
	CHECK(MazeOpenConflict(crypt, "Cave").find("Cave map is already open") != std::string::npos);  // Cave pending, then Crypt
	CHECK(MazeOpenConflict(cave, "Crypt").find("Crypt map is already open") != std::string::npos);  // and the reverse
	CHECK(MazeOpenConflict(crypt, "Cave").find("Leave the game and start a new one") != std::string::npos);
	CHECK(MazeOpenConflict(jungle, "Cave").empty());    // an outdoor map has its own job
}

TEST_CASE("an outdoor open is refused while a map of the other outdoor tileset is open and unbuilt") {
	Report report;
	const auto maps = Load("Wild\tJungle\tWinding\t\t\tt20\nFrost\tSnow\tWinding\t\t\tt22\nDeep\tCave\tLoop\t\t\tt21\n", report);
	REQUIRE(maps.size() == 3);
	const MapDef& jungle = maps[0];
	const MapDef& snow = maps[1];
	const MapDef& cave = maps[2];
	CHECK(OutdoorOpenConflict(jungle, "").empty());        // nothing pending
	CHECK(OutdoorOpenConflict(snow, "").empty());
	CHECK(OutdoorOpenConflict(jungle, "Jungle").empty());  // the same slot replaces its own job
	CHECK(OutdoorOpenConflict(snow, "Snow").empty());
	CHECK(OutdoorOpenConflict(snow, "Jungle").find("Jungle map is already open") != std::string::npos);  // Jungle pending, then Snow
	CHECK(OutdoorOpenConflict(jungle, "Snow").find("Snow map is already open") != std::string::npos);    // and the reverse
	CHECK(OutdoorOpenConflict(jungle, "Snow").find("Leave the game and start a new one") != std::string::npos);
	CHECK(OutdoorOpenConflict(jungle, "Snow").find("Enter that portal") == std::string::npos);
	CHECK(OutdoorOpenConflict(cave, "Jungle").empty());    // a maze map has its own job
}

TEST_CASE("an Outdoor slot on a level the installer did not write is dropped; the installer's level is kept") {
	const std::string levels = "Name\tId\tLevelType\nCartographer Maze\t138\t3\nCartographer Outdoor\t139\t21\nSomeone's Level\t140\t21\n";
	Report bad;
	auto other = LoadSlots("Slot\tLevel\nOutdoor\t140\n", bad);
	ValidateSlots(other, levels, bad);
	CHECK(other.empty());
	CHECK(Joined(bad).find("Cartographer Outdoor") != std::string::npos);
	CHECK(bad.Errors() == 1);
	Report good;
	auto both = LoadSlots("Slot\tLevel\nMaze\t138\nOutdoor\t139\n", good);
	ValidateSlots(both, levels, good);
	CHECK(good.Errors() == 0);
	CHECK(SlotLevel(both, "Outdoor") == 139);
	CHECK(SlotLevel(both, MazeSlot) == 138);
	Report swapped;
	auto crossed = LoadSlots("Slot\tLevel\nMaze\t139\n", swapped);  // the Outdoor level under the Maze name: refused by the Maze name rule
	ValidateSlots(crossed, levels, swapped);
	CHECK(crossed.empty());
}

TEST_CASE("the Outdoor level the installer writes passes the slot checks for a Jungle map") {
	// The row tools\install.ps1 writes: id 139, Act 5 (4), DrlgType 3, LevelType 21, 384 x 384 at (6000, 3000).
	const std::string levels =
	    "Name\tId\tAct\tDrlgType\tLevelType\tSizeX\tSizeY\tOffsetX\tOffsetY\n"
	    "Cartographer Outdoor\t139\t4\t3\t21\t384\t384\t6000\t3000\n";
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nOutdoor\t139\n", report);
	ValidateSlots(slots, levels, report);
	ReadSlotLevelTypes(slots, levels);
	REQUIRE(slots.size() == 1);
	CHECK(report.Errors() == 0);
	CHECK(OutdoorSlotRefusal(slots[0]).empty());
	CHECK(slots[0].haveGeometry);
	CHECK(slots[0].sizeX == 384);
	CHECK(slots[0].offsetX == 6000);
	CHECK(slots[0].offsetY == 3000);
	MapDef jungle;
	jungle.name = "Wild";
	jungle.tileset = "Jungle";
	CHECK(OutdoorSlotProblem(jungle, slots).empty());
	jungle.tileset = "Snow";  // a Snow map needs the OutdoorSnow slot, not this one
	CHECK(OutdoorSlotProblem(jungle, slots).empty());
	CHECK(std::string(MapSlotName(jungle)) == "OutdoorSnow");
	jungle.tileset = "Jungle";
	slots[0].levelType = 31;  // the Outdoor slot on a Snow LevelType: refused for a Jungle map
	CHECK(!OutdoorSlotProblem(jungle, slots).empty());
}

TEST_CASE("the OutdoorSnow slot must be the level the installer wrote, and the installer's Snow level passes the slot checks") {
	// The rows tools\install.ps1 writes: Jungle 139 (LevelType 21, 384) and Snow 140 (LevelType 31, 192 x 192 at (6000, 3600)).
	const std::string levels =
	    "Name\tId\tAct\tDrlgType\tLevelType\tSizeX\tSizeY\tOffsetX\tOffsetY\n"
	    "Cartographer Maze\t138\t4\t1\t3\t360\t360\t6000\t0\n"
	    "Cartographer Outdoor\t139\t4\t3\t21\t384\t384\t6000\t3000\n"
	    "Cartographer Snow\t140\t4\t3\t31\t192\t192\t6000\t3600\n";
	Report report;
	auto slots = LoadSlots("Slot\tLevel\nMaze\t138\nOutdoor\t139\nOutdoorSnow\t140\n", report);
	ValidateSlots(slots, levels, report);
	ReadSlotLevelTypes(slots, levels);
	REQUIRE(slots.size() == 3);
	CHECK(report.Errors() == 0);
	CHECK(SlotLevel(slots, "OutdoorSnow") == 140);
	CHECK(OutdoorSlotRefusal(slots[2]).empty());
	CHECK(slots[2].levelType == 31);
	CHECK(slots[2].sizeX == 192);
	CHECK(slots[2].offsetY == 3600);
	MapDef snow;
	snow.name = "Frost";
	snow.tileset = "Snow";
	CHECK(OutdoorSlotProblem(snow, slots).empty());
	snow.tileset = "Jungle";
	CHECK(OutdoorSlotProblem(snow, slots).empty());

	// The Snow slot on the Jungle level, or the Outdoor slot on the Snow level, is dropped with the name the slot needs.
	Report swapped;
	auto crossed = LoadSlots("Slot\tLevel\nOutdoorSnow\t139\nOutdoor\t140\n", swapped);
	ValidateSlots(crossed, levels, swapped);
	CHECK(crossed.empty());
	CHECK(swapped.Errors() == 2);
	CHECK(Joined(swapped).find("Cartographer Snow") != std::string::npos);
	CHECK(Joined(swapped).find("Cartographer Outdoor") != std::string::npos);

	// A vanilla level or a non-Act 5 level under the Snow name is refused by the same rule as the Outdoor slot, naming the slot.
	auto other = LoadSlots("Slot\tLevel\nOutdoorSnow\t117\n", report);
	ReadSlotLevelTypes(other, "Id\tAct\n117\t4\n");
	CHECK(OutdoorSlotRefusal(other[0]).find("OutdoorSnow") != std::string::npos);
	CHECK(OutdoorSlotRefusal(other[0]).find("vanilla") != std::string::npos);
	CHECK(IsOutdoorSlotName("outdoorsnow"));
	CHECK(OutdoorSlotLevelName("Maze").empty());
}

TEST_CASE("the tileset names, the ready list and the outdoor slot helpers follow the outdoor tileset table")
{
	const auto all = TilesetNames();
	REQUIRE(all.size() == 25);
	CHECK(all[17] == "Temple");
	CHECK(all[18] == "Jungle");  // the outdoor rows come last, in table order
	CHECK(all[19] == "Snow");
	CHECK(all[20] == "Siege");
	CHECK(all[21] == "Mesa");
	CHECK(all[22] == "Desert");
	CHECK(all[23] == "Wilderness");
	CHECK(all[24] == "Kurast");
	const auto ready = ReadyTilesetNames();
	const std::vector<std::string> want = {"Cave", "Crypt", "Lava", "Ice", "Durance", "Arcane", "Dungeon", "Jail", "Lair", "KurastSewer", "Barracks", "Harem", "Basement", "Sewer", "Catacombs", "Tombs", "Spider", "Temple", "Jungle", "Snow", "Siege", "Mesa", "Desert", "Wilderness", "Kurast"};

	CHECK(ready == want);
	CHECK(OutdoorLevelType("Jungle") == 21);
	CHECK(OutdoorLevelType("snow") == 31);
	CHECK(OutdoorLevelType("Siege") == 30);
	CHECK(OutdoorLevelType("Mesa") == 27);
	CHECK(OutdoorLevelType("desert") == 16);
	CHECK(OutdoorLevelType("Wilderness") == 2);
	CHECK(OutdoorLevelType("Kurast") == 22);
	CHECK(OutdoorSlotLevelName("outdoorkurast") == "Cartographer Kurast");
	CHECK(OutdoorSlotLevelName("outdoorwilderness") == "Cartographer Wilderness");
	CHECK(OutdoorSlotLevelName("outdoorsiege") == "Cartographer Siege");
	CHECK(OutdoorSlotLevelName("outdoormesa") == "Cartographer Mesa");
	CHECK(OutdoorSlotLevelName("outdoordesert") == "Cartographer Desert");
	CHECK(OutdoorSlotLevelName("Outdoor") == "Cartographer Outdoor");
	CHECK(OutdoorSlotLevelName("outdoorsnow") == "Cartographer Snow");
	CHECK(IsOutdoorSlotName("Outdoor"));
	CHECK_FALSE(IsOutdoorSlotName("Maze"));
	CHECK_FALSE(HasOutdoorSlot({}));
	Slot maze;
	maze.name = "Maze";
	maze.level = 138;
	Slot snow;
	snow.name = "OutdoorSnow";
	snow.level = 140;
	CHECK_FALSE(HasOutdoorSlot({maze}));
	CHECK(HasOutdoorSlot({maze, snow}));
}

TEST_CASE("the retired size name ExtraSmall is refused with a note about the rename") {
	Report report;
	const auto maps = Load("a\tCave\tcorridor\tExtraSmall\t\tt20\t\t\n", report);
	CHECK(maps.empty());
	CHECK(Joined(report).find("ExtraSmall was renamed Small") != std::string::npos);
}

TEST_CASE("Size accepts Small, and Density, Champions and Uniques have no 1000 cap") {
	Report report;
	const auto maps = LoadMaps(
		"Name\tTileset\tShape\tSize\tItem\tDensity\tChampions\tUniques\n"
		"A\tCave\tCorridor\tSmall\tt20\t5000\t2000\t1000000\n"
		"B\tCave\tCorridor\tsmall\tt21\t2147483647\t\t\n"
		"C\tCave\tCorridor\t\tt22\t-1\t\t\n"
		"D\tCave\tCorridor\t\tt23\t2147483648\t\t\n"
		"E\tCave\tCorridor\t\tt24\t99999999999999999999\t\t\n",
		Names(), report);
	REQUIRE(maps.size() == 2);
	CHECK(maps[0].size == "Small");
	CHECK(maps[0].density == 5000);
	CHECK(maps[0].champions == 2000);
	CHECK(maps[0].uniques == 1000000);
	CHECK(maps[1].size == "Small");
	CHECK(maps[1].density == 2147483647);
	CHECK(Joined(report).find("Density '-1' must be a whole number, 0 or more") != std::string::npos);
	CHECK(Joined(report).find("Density '2147483648' must be") != std::string::npos);
	CHECK(Joined(report).find("Density '99999999999999999999' must be") != std::string::npos);
}

TEST_CASE("a shapes.txt shape that does not fit Small is refused at load for a Small row only") {
	Report shapeReport;
	const auto shapes = LoadShapes("Name\tBase\tMinPath\tMaxPath\nSnake\tWinding\t20\t24\n", shapeReport);
	REQUIRE(shapes.shapes.size() == 1);  // fine at Medium, Large and ExtraLarge
	Report report;
	const auto maps = LoadMaps(
		"Name\tTileset\tShape\tSize\tItem\n"
		"Tiny\tCave\tSnake\tSmall\tt20\n"
		"Roomy\tCave\tSnake\tMedium\tt21\n"
		"Plain\tCave\tWinding\tSmall\tt22\n",
		Names(), report, &shapes);
	REQUIRE(maps.size() == 2);
	CHECK(maps[0].name == "Roomy");
	CHECK(maps[1].name == "Plain");
	CHECK(Joined(report).find("Snake") != std::string::npos);
	CHECK(Joined(report).find("does not fit Size Small") != std::string::npos);
}

TEST_CASE("Cave, Crypt and Lava open through the Maze, MazeCrypt and MazeLava slots, each on the level the installer wrote") {
	Report report;
	const auto maps = Load("Deep\tCave\tLoop\t\t\tt21\nTomb\tCrypt\tLoop\t\t\tt23\n", report);
	REQUIRE(maps.size() == 2);
	CHECK(report.Errors() == 0);
	CHECK(std::string(MapSlotName(maps[0])) == "Maze");
	CHECK(std::string(MapSlotName(maps[1])) == "MazeCrypt");
	CHECK_FALSE(MapIsOutdoor(maps[1]));
	CHECK(IsMazeSlotName("MazeCrypt"));
	CHECK(IsMazeSlotName("maze"));
	CHECK_FALSE(IsMazeSlotName("Outdoor"));
	CHECK(MazeSlotLevelName("MazeCrypt") == "Cartographer Crypt");
	CHECK(IsMazeSlotName("MazeIce"));
	CHECK(MazeSlotLevelName("MazeIce") == "Cartographer Ice Caves");
	CHECK(IsMazeSlotName("MazeDurance"));
	CHECK(MazeSlotLevelName("MazeDurance") == "Cartographer Durance");
	CHECK(IsMazeSlotName("MazeArcane"));
	CHECK(MazeSlotLevelName("MazeArcane") == "Cartographer Arcane Sanctuary");
	CHECK(IsMazeSlotName("MazeDungeon"));
	CHECK(MazeSlotLevelName("MazeDungeon") == "Cartographer Dungeon");
	CHECK(IsMazeSlotName("MazeJail"));
	CHECK(MazeSlotLevelName("MazeJail") == "Cartographer Jail");
	CHECK(IsMazeSlotName("MazeLair"));
	CHECK(MazeSlotLevelName("MazeLair") == "Cartographer Lair");
	CHECK(IsMazeSlotName("MazeKurastSewer"));
	CHECK(MazeSlotLevelName("MazeKurastSewer") == "Cartographer Kurast Sewer");
	CHECK(IsMazeSlotName("MazeSewer"));
	CHECK(MazeSlotLevelName("MazeSewer") == "Cartographer Sewer");
	CHECK(IsMazeSlotName("MazeBarracks"));
	CHECK(MazeSlotLevelName("MazeBarracks") == "Cartographer Barracks");
	CHECK(IsMazeSlotName("MazeHarem"));
	CHECK(MazeSlotLevelName("MazeBasement") == "Cartographer Palace Cellar");
	CHECK(IsMazeSlotName("MazeCatacombs"));
	CHECK(MazeSlotLevelName("MazeCatacombs") == "Cartographer Catacombs");
	CHECK(MazeSlotLevelName("MazeSpider") == "Cartographer Spider");
	CHECK(MazeSlotLevelName("MazeTombs") == "Cartographer Tombs");
	CHECK(MazeSlotLevelName("Maze") == "Cartographer Maze");
	CHECK(MazeSlotLevelName("Outdoor").empty());

	const std::string levels = "Name\tId\tLevelType\nCartographer Maze\t138\t3\nCartographer Crypt\t141\t4\nSomeone's Level\t150\t4\n";
	Report good;
	auto both = LoadSlots("Slot\tLevel\nMaze\t138\nMazeCrypt\t141\n", good);
	ValidateSlots(both, levels, good);
	CHECK(good.Errors() == 0);
	CHECK(SlotLevel(both, "Maze") == 138);
	CHECK(SlotLevel(both, "MazeCrypt") == 141);
	CHECK(HasMazeSlot(both));
	CHECK_FALSE(HasMazeSlot({}));

	Report crossed;  // the Crypt level under the Maze name, and a level of someone else under the Crypt name: both refused
	auto wrong = LoadSlots("Slot\tLevel\nMaze\t141\nMazeCrypt\t150\n", crossed);
	ValidateSlots(wrong, levels, crossed);
	CHECK(wrong.empty());
	CHECK(crossed.Errors() == 2);
	CHECK(Joined(crossed).find("Cartographer Crypt") != std::string::npos);
}

TEST_CASE("each maze slot reads the LevelType of its own level") {
	const std::string levels = "Name\tId\tLevelType\nCartographer Maze\t138\t3\nCartographer Crypt\t141\t4\n";
	Report r;
	auto slots = LoadSlots("Slot\tLevel\nMaze\t138\nMazeCrypt\t141\n", r);
	ValidateSlots(slots, levels, r);
	ReadSlotLevelTypes(slots, levels);
	REQUIRE(slots.size() == 2);
	CHECK(slots[0].levelType == 3);
	CHECK(slots[1].levelType == 4);
}

TEST_CASE("ParseItemSpells lists a blank spellicon and 0 to 9, not -1") {
	std::vector<std::pair<std::string, int>> spells;
	std::vector<std::string> compact, cursor;
	const std::string misc = "code\tpSpell\tcompactsave\tspellicon\r\nt20\t16\t0\t-1\r\nt21\t16\t0\t\r\nt22\t16\t0\t0\r\nt23\t16\t0\t9\r\nt24\t16\t0\t12\r\nt25\t16\t0\t \r\nt26\t16\r\n";
	REQUIRE(ParseItemSpells(misc, &spells, &compact, &cursor));
	REQUIRE(cursor.size() == 5);
	CHECK(cursor[0] == "t21");
	CHECK(cursor[1] == "t22");
	CHECK(cursor[2] == "t23");
	CHECK(cursor[3] == "t25");  // whitespace only is blank
	CHECK(cursor[4] == "t26");  // a row that ends before the spellicon column is blank
}

TEST_CASE("ParseItemSpells reads code, pSpell and compactsave from misc.txt text, the way the plugin does") {
	std::vector<std::pair<std::string, int>> spells;
	std::vector<std::string> compact;
	const std::string misc = "name\tcode\tpSpell\tcompactsave\r\nMap A\tt20\t16\t0\r\nMap B\tt21\t16\t1\r\nBlank\tt22\t\t\r\nNo code\t\t5\t1\r\n";
	REQUIRE(ParseItemSpells(misc, &spells, &compact));
	REQUIRE(spells.size() == 3);
	CHECK(spells[0] == std::make_pair(std::string("t20"), 16));
	CHECK(spells[1] == std::make_pair(std::string("t21"), 16));
	CHECK(spells[2] == std::make_pair(std::string("t22"), 0));
	REQUIRE(compact.size() == 1);
	CHECK(compact[0] == "t21");
	// A table without a compactsave column is read, with nothing compact; without pSpell it is not read.
	spells.clear();
	compact.clear();
	CHECK(ParseItemSpells("code\tpSpell\r\nt20\t16\r\n", &spells, &compact));
	CHECK(spells.size() == 1);
	CHECK(compact.empty());
	CHECK_FALSE(ParseItemSpells("code\tcompactsave\r\nt20\t1\r\n", &spells, &compact));
	// And the result drives the note LoadMaps prints.
	GameNames names = Names();
	REQUIRE(ParseItemSpells(misc, &names.itemSpells, &names.compactItems));
	names.haveItemSpells = true;
	names.itemCodes.push_back("t20");
	names.itemCodes.push_back("t21");
	Report report;
	const auto maps = LoadMaps(std::string(Header) + "A\tCave\tLoop\t\t\tt20\nB\tCave\tLoop\t\t\tt21\n", names, report);
	CHECK(maps.size() == 2);
	const std::string text = Joined(report);
	CHECK(text.find("Item 't21' has compactsave 1") != std::string::npos);
	CHECK(text.find("Item 't20' has compactsave") == std::string::npos);
}

TEST_CASE("a skipped row is kept by its item, with the first reason") {
	Report report;
	std::vector<SkippedMap> skipped;
	const auto maps = LoadMaps(std::string(Header) + "Good\tCave\tLoop\t\t\tt20\nBad\tNowhere\tLoop\t\t\tt21\n", Names(), report, nullptr, nullptr, &skipped);
	REQUIRE(maps.size() == 1);
	REQUIRE(skipped.size() == 1);
	CHECK(skipped[0].item == "t21");
	CHECK(skipped[0].name == "Bad");
	CHECK(skipped[0].line == 3);
	CHECK(skipped[0].reason.find("Nowhere") != std::string::npos);
	CHECK(FindSkippedByItem(skipped, "T21") == &skipped[0]);
	CHECK(FindSkippedByItem(skipped, "t20") == nullptr);
	CHECK(SkippedMapText(skipped[0]) == "Map Bad is not set up: maps.txt row 3 was skipped (see cartographer-report.txt).");
	CHECK(SkippedMapLog(skipped[0]).find("row 3") != std::string::npos);
}

TEST_CASE("a skipped row with an empty Name is named by its item") {
	Report report;
	std::vector<SkippedMap> skipped;
	LoadMaps(std::string(Header) + "\tCave\tLoop\t\t\tt22\n\tNowhere\tLoop\t\t\tt23\n", Names(), report, nullptr, nullptr, &skipped);
	for (const SkippedMap& s : skipped) {
		CHECK(s.name.empty());
	}
	const SkippedMap* bad = FindSkippedByItem(skipped, "t23");
	REQUIRE(bad != nullptr);
	CHECK(SkippedMapText(*bad) == "Map t23 is not set up: maps.txt row " + std::to_string(bad->line) + " was skipped (see cartographer-report.txt).");
	CHECK(SkippedMapLog(*bad).find("('") == std::string::npos);
}

TEST_CASE("a row skipped for a duplicate Item leaves the loaded map owning the code") {
	Report report;
	std::vector<SkippedMap> skipped;
	const auto maps = LoadMaps(std::string(Header) + "First\tCave\tLoop\t\t\tt24\nSecond\tCave\tLoop\t\t\tt24\n", Names(), report, nullptr, nullptr, &skipped);
	REQUIRE(maps.size() == 1);
	CHECK(FindMapByItem(maps, "t24") != nullptr);
	CHECK(FindMapByItem(maps, "t24")->name == "First");
	// The use hook tries FindMapByItem first, so the skipped duplicate never hides the working map.
	REQUIRE(skipped.size() == 1);
	for (const SkippedMap& s : skipped) {
		CHECK(s.name == "Second");
		CHECK(s.reason.find("t24") != std::string::npos);
	}
}

TEST_CASE("the look columns load, blank keeps the tileset's own look and a bad cell is ignored with a message") {
	Report report;
	const auto maps = LoadMaps(
		"Name\tTileset\tShape\tItem\tBrightness\tWarmth\n"
		"A\tCave\tCorridor\tt20\t150\t200\n"
		"B\tCave\tCorridor\tt21\t\t\n"
		"C\tCave\tCorridor\tt22\t5\t401\n",
		Names(), report);
	REQUIRE(maps.size() == 3);
	CHECK(maps[0].look.brightness == 150);
	CHECK(maps[0].look.warmth == 200);
	CHECK_FALSE(maps[1].look.any());
	CHECK_FALSE(maps[2].look.any());
	CHECK(Joined(report).find("Brightness '5' is not a whole number") != std::string::npos);
	CHECK(Joined(report).find("Warmth '401'") != std::string::npos);
}

TEST_CASE("the tint columns load: blank keeps the tileset's colours, 0 and 100 are kept, out of range is ignored with a message") {
	Report report;
	const auto maps = LoadMaps(
		"Name\tTileset\tShape\tItem\tTintR\tTintG\tTintB\n"
		"A\tCave\tCorridor\tt20\t\t\t\n"
		"B\tCave\tCorridor\tt21\t0\t100\t200\n"
		"C\tCave\tCorridor\tt22\t201\t-1\tred\n"
		"D\tCave\tCorridor\tt23\t100\t100\t100\n",
		Names(), report);
	REQUIRE(maps.size() == 4);
	CHECK_FALSE(maps[0].look.any());
	CHECK(maps[1].look.any());
	CHECK(maps[1].look.tintR == 0);
	CHECK(maps[1].look.tintG == 100);
	CHECK(maps[1].look.tintB == 200);
	CHECK_FALSE(maps[2].look.any());
	CHECK_FALSE(maps[3].look.any());
	CHECK(Joined(report).find("TintR '201' is not a whole number") != std::string::npos);
	CHECK(Joined(report).find("TintG '-1'") != std::string::npos);
	CHECK(Joined(report).find("TintB 'red'") != std::string::npos);
}

TEST_CASE("the Hue and Saturation columns load: blank and neutral are no look, out of range is ignored with a message") {
	Report report;
	const auto maps = LoadMaps(
		"Name\tTileset\tShape\tItem\tHue\tSaturation\n"
		"A\tCave\tCorridor\tt20\t\t\n"
		"B\tCave\tCorridor\tt21\t120\t\n"
		"C\tCave\tCorridor\tt22\t\t0\n"
		"D\tCave\tCorridor\tt23\t0\t100\n"
		"E\tCave\tCorridor\tt24\t361\t301\n"
		"F\tCave\tCorridor\tshm1\t-90\t250\n",
		Names(), report);
	REQUIRE(maps.size() == 6);
	CHECK_FALSE(maps[0].look.any());
	CHECK(maps[1].look.any());
	CHECK(maps[1].look.hue == 120);
	CHECK(maps[1].look.saturation == 100);
	CHECK(maps[2].look.any());
	CHECK(maps[2].look.saturation == 0);
	CHECK_FALSE(maps[3].look.any());
	CHECK_FALSE(maps[4].look.any());
	CHECK(maps[5].look.grade().hue == -90);
	CHECK(maps[5].look.saturation == 250);
	CHECK(Joined(report).find("Hue '361' is not a whole number") != std::string::npos);
	CHECK(Joined(report).find("Saturation '301'") != std::string::npos);
}

namespace {
// levels.txt rows for the arena tests: 200 is a Mesa Act 5 outdoor level, 201 the same with a small SizeX, 202 a Jungle level, 203 an Act 4 level, 204 not outdoor.
const char* const ArenaLevels =
    "Name\tId\tAct\tDrlgType\tLevelType\tOffsetX\tOffsetY\tSizeX\tSizeY\n"
    "Arena A\t200\t4\t3\t27\t6000\t4000\t128\t112\n"
    "Arena B\t201\t4\t3\t27\t0\t0\t32\t112\n"
    "Arena C\t202\t4\t3\t21\t0\t0\t128\t112\n"
    "Arena D\t203\t3\t3\t27\t0\t0\t128\t112\n"
    "Arena E\t204\t4\t1\t27\t0\t0\t128\t112\n"
    "Slot\t205\t4\t3\t27\t0\t0\t128\t112\n";
const char* const ArenaHeader = "Name\tLevel\tTileset\tWidth\tHeight\tFill\tEntry\n";

auto Arenas(const std::string& rows, Report& report) -> std::vector<ArenaDef> {
	Report slotReport;
	auto slots = LoadSlots("Slot\tLevel\nOutdoor\t205\n", slotReport);
	return LoadArenas(std::string(ArenaHeader) + rows, ArenaLevels, slots, report);
}
}  // namespace

TEST_CASE("arenas.txt: an offset that puts the arena past 6553 tiles is refused (HD draws no floor there, issue #491)") {
	Report report;
	const std::string levels =
	    "Name\tId\tAct\tDrlgType\tLevelType\tOffsetX\tOffsetY\tSizeX\tSizeY\n"
	    "Far\t210\t4\t3\t27\t6560\t6000\t64\t64\n"
	    "Near\t211\t4\t3\t27\t6000\t6530\t64\t64\n"
	    "Ok\t212\t4\t3\t27\t6400\t6400\t64\t64\n"
	    "Slot\t205\t4\t3\t27\t0\t0\t128\t112\n";
	Report slotReport;
	auto slots = LoadSlots("Slot\tLevel\nOutdoor\t205\n", slotReport);
	const auto arenas = LoadArenas(std::string(ArenaHeader) + "A\t210\t\t\t\t\t\nB\t211\t\t\t\t\t\nC\t212\t\t\t\t\t\n", levels, slots, report);
	REQUIRE(arenas.size() == 1);
	CHECK(arenas[0].level == 212);
}

TEST_CASE("arenas.txt: blank means a 2 x 2 Mesa3 arena entered at the bottom centre, geometry from levels.txt") {
	Report report;
	const auto arenas = Arenas("Lava\t200\t\t\t\t\t\n", report);
	REQUIRE(arenas.size() == 1);
	CHECK(report.Errors() == 0);
	CHECK(arenas[0].width == 2);
	CHECK(arenas[0].height == 2);
	CHECK(arenas[0].fill == 2);
	CHECK(arenas[0].entryX == 1);
	CHECK(arenas[0].entryY == 1);
	CHECK(arenas[0].offsetX == 6000);
	CHECK(arenas[0].offsetY == 4000);
	CHECK(arenas[0].sizeX == 128);
	CHECK(arenas[0].sizeY == 112);
}

TEST_CASE("arenas.txt: every cell is read ignoring case") {
	Report report;
	const auto arenas = Arenas("Big\t200\tmesa\t4\t3\tmesa1\t3,0\n", report);
	REQUIRE(arenas.size() == 1);
	CHECK(arenas[0].width == 4);
	CHECK(arenas[0].height == 3);
	CHECK(arenas[0].fill == 0);
	CHECK(arenas[0].entryX == 3);
	CHECK(arenas[0].entryY == 0);
	CHECK(report.Errors() == 0);
}

TEST_CASE("arenas.txt: a Kurast arena needs a LevelType 22 level and takes the Burbs fill") {
	const std::string levels =
	    "Name\tId\tAct\tDrlgType\tLevelType\tOffsetX\tOffsetY\tSizeX\tSizeY\n"
	    "K\t230\t4\t3\t22\t6000\t5000\t128\t112\n"
	    "M\t231\t4\t3\t27\t6000\t4000\t128\t112\n";
	Report report;
	const auto arenas = LoadArenas(
	    std::string(ArenaHeader) +
	    "Ok\t230\tkurast\t3\t3\tburbs\t1,2\n"
	    "Wrong\t231\tKurast\t\t\t\t\n"
	    "Set\t230\tKurast\t\t\tMesa1\t\n",
	    levels, {}, report);
	REQUIRE(arenas.size() == 1);
	CHECK(arenas[0].tileset == "Kurast");
	CHECK(arenas[0].fill == 0);
	CHECK(arenas[0].width == 3);
	CHECK(report.Errors() == 2);
}

TEST_CASE("arenas.txt: Brightness and Warmth load; blank keeps the tileset's look") {
	const std::string levels =
	    "Name\tId\tAct\tDrlgType\tLevelType\tOffsetX\tOffsetY\tSizeX\tSizeY\n"
	    "A\t220\t4\t3\t27\t0\t0\t128\t112\n"
	    "B\t221\t4\t3\t27\t0\t0\t128\t112\n"
	    "C\t222\t4\t3\t27\t0\t0\t128\t112\n"
	    "D\t223\t4\t3\t27\t0\t0\t128\t112\n";
	Report report;
	const auto arenas = LoadArenas(
	    "Name\tLevel\tTileset\tWidth\tHeight\tFill\tEntry\tBrightness\tWarmth\n"
	    "Lit\t220\t\t\t\t\t\t150\t60\n"
	    "Blank\t221\t\t\t\t\t\t\t\t\n"
	    "Low\t222\t\t\t\t\t\t10\t25\n"
	    "High\t223\t\t\t\t\t\t400\t400\n",
	    levels, {}, report);
	REQUIRE(arenas.size() == 4);
	CHECK(report.Errors() == 0);
	CHECK(arenas[0].look.brightness == 150);
	CHECK(arenas[0].look.warmth == 60);
	CHECK(arenas[1].look.brightness == 100);
	CHECK(arenas[1].look.warmth == 100);
	CHECK_FALSE(arenas[1].look.any());
	CHECK(arenas[2].look.brightness == 10);
	CHECK(arenas[2].look.warmth == 25);
	CHECK(arenas[3].look.brightness == 400);
	CHECK(arenas[3].look.warmth == 400);
}

TEST_CASE("arenas.txt: a bad Brightness or Warmth gives one line and the arena still loads") {
	const std::string levels =
	    "Name\tId\tAct\tDrlgType\tLevelType\tOffsetX\tOffsetY\tSizeX\tSizeY\n"
	    "A\t220\t4\t3\t27\t0\t0\t128\t112\n";
	const struct {
		const char* row;
		const char* text;
	} bad[] = {
	    {"A\t220\t\t\t\t\t\t9\t\n", "Brightness '9'"},
	    {"A\t220\t\t\t\t\t\t401\t\n", "Brightness '401'"},
	    {"A\t220\t\t\t\t\t\tabc\t\n", "Brightness 'abc'"},
	    {"A\t220\t\t\t\t\t\t1.5\t\n", "Brightness '1.5'"},
	    {"A\t220\t\t\t\t\t\t\t24\n", "Warmth '24'"},
	    {"A\t220\t\t\t\t\t\t\t401\n", "Warmth '401'"},
	};
	for (const auto& b : bad) {
		Report report;
		const auto arenas = LoadArenas("Name\tLevel\tTileset\tWidth\tHeight\tFill\tEntry\tBrightness\tWarmth\n" + std::string(b.row), levels, {}, report);
		INFO(b.row);
		REQUIRE(arenas.size() == 1);
		CHECK(report.Errors() == 1);
		CHECK(Joined(report).find(b.text) != std::string::npos);
		CHECK(arenas[0].look.brightness == 100);
		CHECK(arenas[0].look.warmth == 100);
	}
}

TEST_CASE("arenas.txt: each bad row gives one plain-English line and is skipped") {
	const struct {
		const char* row;
		const char* text;
	} bad[] = {
	    {"A\t999\t\t\t\t\t\n", "no row with that Id"},
	    {"A\tx\t\t\t\t\t\n", "not a levels.txt Id"},
	    {"A\t203\t\t\t\t\t\n", "Act 5"},
	    {"A\t204\t\t\t\t\t\n", "DrlgType 3"},
	    {"A\t202\t\t\t\t\t\n", "LevelType 27"},
	    {"A\t205\t\t\t\t\t\n", "also a map slot level"},
	    {"A\t200\t\t0\t2\t\t\n", "Width '0'"},
	    {"A\t200\t\t2\t15\t\t\n", "Height '15'"},
	    {"A\t200\t\t15\t2\t\t\n", "Width '15'"},
	    {"A\t200\tJungle\t\t\t\t\n", "Use Mesa, Desert, Wilderness or Kurast."},
	    {"A\t200\t\t\t\tMesa4\t\n", "Mesa1, Mesa2 or Mesa3"},
	    {"A\t200\t\t2\t2\t\t2,0\n", "outside the 2 x 2 interior"},
	    {"A\t200\t\t2\t2\t\t0\n", "two whole numbers"},
	    {"A\t201\t\t4\t2\t\t\n", "SizeX"},
	    {"\t200\t\t\t\t\t\n", "Name cell is empty"},
	};
	for (const auto& b : bad) {
		Report report;
		const auto arenas = Arenas(b.row, report);
		INFO(b.row);
		CHECK(arenas.empty());
		CHECK(report.Errors() == 1);
		CHECK(Joined(report).find(b.text) != std::string::npos);
	}
}

TEST_CASE("arenas.txt: two rows on one level keep the first; a missing column or empty file is refused") {
	Report report;
	const auto arenas = Arenas("A\t200\t\t\t\t\t\nB\t200\t\t\t\t\t\n", report);
	REQUIRE(arenas.size() == 1);
	CHECK(arenas[0].name == "A");
	CHECK(report.Errors() == 1);
	CHECK(Joined(report).find("another arena already uses the level") != std::string::npos);
	Report noColumn;
	CHECK(LoadArenas("Name\nA\n", ArenaLevels, {}, noColumn).empty());
	CHECK(noColumn.Errors() == 1);
	Report noLevels;
	CHECK(LoadArenas(std::string(ArenaHeader) + "A\t200\t\t\t\t\t\n", "", {}, noLevels).empty());
	CHECK(Joined(noLevels).find("levels.txt could not be read") != std::string::npos);
}

namespace {
const char* const SpotHeader = "Arena\tSpot\tX\tY\tMonster\tObject\n";

// Arena A is 2 x 2 cells (a 16 x 16 tile interior) at origin 6000,4000: the interior starts at tile 6008,4008.
auto Spots(const std::string& rows, Report& report, std::vector<ArenaDef>* arenasOut = nullptr) -> std::vector<ArenaDef> {
	Report arenaReport;
	auto arenas = Arenas("A\t200\t\t\t\t\t\n", arenaReport);
	GameNames names;
	names.haveMonsters = names.haveSuperUniques = true;
	names.monsters = {"andariel", "zombie1"};
	names.superUniques = {"Bonebreaker"};
	BossDef boss;
	boss.name = "Lucion";
	LoadArenaSpots(std::string(SpotHeader) + rows, arenas, {boss}, names, {"Chest3", "ShrineHealth", "Altar"}, report);
	if (arenasOut != nullptr) {
		*arenasOut = arenas;
	}
	return arenas;
}
}  // namespace

TEST_CASE("arenaspots.txt: golden absolute positions for a fixed arena row and origin") {
	Report report;
	const auto arenas = Spots("A\tcentre\t7\t7\t\t\nA\tboss\t8\t9\tLucion\t\nA\tchest\t0\t15\t\tChest3\n", report);
	REQUIRE(arenas.size() == 1);
	CHECK(report.Errors() == 0);
	REQUIRE(arenas[0].spots.size() == 3);
	const ArenaSpotDef& centre = arenas[0].spots[0];
	CHECK(centre.tileX == 6015);
	CHECK(centre.tileY == 4015);
	CHECK(centre.subX == 30077);  // 6015 * 5 + 2
	CHECK(centre.subY == 20077);
	CHECK(centre.roomX == 6008);
	CHECK(centre.roomY == 4008);
	CHECK(centre.roomW == 8);
	const ArenaSpotDef& boss = arenas[0].spots[1];
	CHECK(boss.subX == 30082);  // tile 6016
	CHECK(boss.subY == 20087);  // tile 4017
	CHECK(boss.roomX == 6016);
	CHECK(boss.roomY == 4016);
	CHECK(boss.monster == "Lucion");
	const ArenaSpotDef& chest = arenas[0].spots[2];
	CHECK(chest.subX == 30042);  // tile 6008
	CHECK(chest.subY == 20117);  // tile 4023
	CHECK(chest.roomY == 4016);
	CHECK(chest.object == "Chest3");
}

TEST_CASE("arenaspots.txt: a bad row gets one line and is skipped, the others load") {
	Report report;
	const auto arenas = Spots(
	    "Nowhere\ta\t1\t1\t\t\n"          // unknown arena
	    "A\tcentre\t7\t7\t\t\n"           // ok
	    "A\tCENTRE\t3\t3\t\t\n"           // duplicate name, ignoring case
	    "A\tout\t16\t0\t\t\n"             // X outside the 16 tile interior
	    "A\tneg\t0\t-1\t\t\n"             // Y below 0
	    "A\tword\tx\t0\t\t\n"             // not a number
	    "A\t\t1\t1\t\t\n"                 // no name
	    "A\tmob\t1\t1\tNoSuchMonster\t\n" // unknown monster
	    "A\tobj\t1\t1\t\tNoSuchObject\n"  // unknown object
	    "A\tboth\t1\t1\tzombie1\tChest3\n"  // both set
	    "A\tmonstats\t1\t2\tzombie1\t\n"
	    "A\tsuper\t2\t2\tBonebreaker\t\n"
	    "A\tboss\t3\t3\tLucion\t\n"
	    "A\trownum\t4\t4\t\t2\n",
	    report);
	REQUIRE(arenas.size() == 1);
	CHECK(report.Errors() == 9);
	std::vector<std::string> names;
	for (const ArenaSpotDef& s : arenas[0].spots) {
		names.push_back(s.name);
	}
	CHECK(names == std::vector<std::string>{"centre", "monstats", "super", "boss", "rownum"});
	const std::string text = Joined(report);
	CHECK(text.find("Arena 'Nowhere'") != std::string::npos);
	CHECK(text.find("another spot of this arena has that name") != std::string::npos);
	CHECK(text.find("NoSuchMonster") != std::string::npos);
	CHECK(text.find("NoSuchObject") != std::string::npos);
	CHECK(text.find("This spot is skipped.") != std::string::npos);
}

TEST_CASE("arenaspots.txt: unchecked names pass when the game's tables could not be read") {
	Report arenaReport;
	auto arenas = Arenas("A\t200\t\t\t\t\t\n", arenaReport);
	Report report;
	LoadArenaSpots(std::string(SpotHeader) + "A\tm\t1\t1\tAnything\t\nA\to\t2\t2\t\tAnything\n", arenas, {}, GameNames{}, {}, report);
	CHECK(report.Errors() == 0);
	CHECK(arenas[0].spots.size() == 2);
}

TEST_CASE("arenaspots.txt: an object row number is bounded by the row count, not the joined name lists") {
	Report arenaReport;
	auto arenas = Arenas("A\t200\t\t\t\t\t\n", arenaReport);
	Report report;
	LoadArenaSpots(std::string(SpotHeader) + "A\ta\t1\t1\t\t1\nA\tb\t2\t2\t\t2\n", arenas, {}, GameNames{}, {"X", "Y", "NameX", "NameY"}, report, 2);
	CHECK(report.Errors() == 1);
	CHECK(arenas[0].spots.size() == 1);
}

TEST_CASE("arenaspots.txt: missing columns are one error each and nothing loads") {
	Report arenaReport;
	auto arenas = Arenas("A\t200\t\t\t\t\t\n", arenaReport);
	Report report;
	LoadArenaSpots("Arena\tSpot\nA\tx\n", arenas, {}, GameNames{}, {}, report);
	CHECK(report.Errors() == 2);  // X and Y
	CHECK(arenas[0].spots.empty());
}

TEST_CASE("findSpot: by level and name, ignoring case; unknown level or name gives nothing") {
	Report report;
	const auto arenas = Spots("A\tcentre\t7\t7\t\t\n", report);
	const ArenaDef* arena = nullptr;
	const ArenaSpotDef* spot = FindArenaSpot(arenas, 200, "Centre", &arena);
	REQUIRE(spot != nullptr);
	CHECK(spot->subX == 30077);
	CHECK(arena == &arenas[0]);
	CHECK(FindArenaSpot(arenas, 201, "centre") == nullptr);
	CHECK(FindArenaSpot(arenas, 200, "portal1") == nullptr);
}

// --- statroutes.txt (issue #537) ----------------------------------------------------------------------------------

namespace {

cartographer::statplan::StatIds RouteTestIds() {
	// 0 strength, 1 fireresist, 2 item_maxhp_percent, 3 cartographer_mon_life, 4 mon_thorns, 5 cartographer_my_stat, 18 item_goldbonus (Op 13)
	std::string text = "Stat\tOp\nstrength\t\nfireresist\t\nitem_maxhp_percent\t\ncartographer_mon_life\t\nmon_thorns\t\ncartographer_my_stat\t\n";
	for (int i = 0; i < 12; ++i) {
		text += "filler" + std::to_string(i) + "\t\n";  // keeps the next row clear of the ids buildPlan refuses (4-15)
	}
	return cartographer::statplan::parseItemStatCost(text + "item_goldbonus\t13\n");
}

bool SayCloseTo(const Report& r, const char* part) {
	for (const auto& p : r.problems) {
		if (p.text.find(part) != std::string::npos) {
			return true;
		}
	}
	return false;
}

}  // namespace

TEST_CASE("statroutes.txt: a good file gives its routes, with no problems") {
	using cartographer::statplan::RouteTarget;
	Report report;
	const auto routes = LoadStatRoutes("Stat\tTarget\tApply\tValue\tParam\n"
	                                   "cartographer_my_stat\tMonster\tmon_thorns\t50\t\n"
	                                   "cartographer_mon_life\tplayer\t\t\t\n"
	                                   "item_goldbonus\tnone\t\t\t\n"
	                                   "strength\tarea\tdensity\t\t\n"
	                                   "fireresist\tbehaviour\tmap_x\t\t7\n",
	                                   RouteTestIds(), report);
	REQUIRE(routes.size() == 5);
	CHECK(report.Errors() == 0);
	CHECK(routes[0].target == RouteTarget::Monster);
	CHECK(routes[0].apply == "mon_thorns");
	CHECK(routes[0].value == 50);
	CHECK(routes[1].target == RouteTarget::Player);
	CHECK(routes[2].target == RouteTarget::None);
	CHECK(routes[3].target == RouteTarget::Area);
	CHECK(routes[3].apply == "Density");
	CHECK(routes[4].target == RouteTarget::Behaviour);
	CHECK(routes[4].param == "7");
	CHECK(SayCloseTo(report, "no handler"));  // a Note, not an error
}

TEST_CASE("statroutes.txt: a monster route's Param is the stat's layer") {
	auto ids = RouteTestIds();
	ids.byName.emplace_back("item_skillonhit", 198);
	Report report;
	const auto routes = LoadStatRoutes("Stat\tTarget\tApply\tValue\tParam\n"
	                                   "cartographer_my_stat\tMonster\titem_skillonhit\t\t27521\n"
	                                   "cartographer_mon_life\tMonster\titem_skillonhit\t\t\n"
	                                   "strength\tMonster\tmon_thorns\t\tx\n"
	                                   "fireresist\tMonster\titem_skillonhit\t\t70000\n",
	                                   ids, report);
	REQUIRE(routes.size() == 1);
	CHECK(routes[0].param == "27521");
	CHECK(report.Errors() == 3); // no layer for a skill stat, a Param that is not a number, a layer above 65535
}

TEST_CASE("statroutes.txt: bad rows are errors that skip the row") {
	const auto ids = RouteTestIds();
	const auto bad = [&](const char* row, const char* expect) {
		Report report;
		const auto routes = LoadStatRoutes(std::string("Stat\tTarget\tApply\tValue\n") + row + "\n", ids, report);
		CHECK_MESSAGE(routes.empty(), row);
		CHECK_MESSAGE(report.Errors() == 1, row);
		CHECK_MESSAGE(SayCloseTo(report, expect), row);
	};
	bad("cartographer_my_stat\tmonstr\tmon_thorns\t", "Did you mean 'monster'");
	bad("cartographer_my_stat\tmonster\tmon_thorsn\t", "Did you mean 'mon_thorns'");
	bad("cartographer_my_stats\tmonster\tmon_thorns\t", "Did you mean 'cartographer_my_stat'");
	bad("cartographer_map_level\tnone\t\t", "cannot be routed");
	bad("cartographer_my_stat\tmonster\tcartographer_mon_life\t", "do not chain");
	bad("cartographer_my_stat\tmonster\t\t", "Apply cell is empty");
	bad("cartographer_my_stat\tmonster\tmon_thorns\t0", "not a whole number");
	bad("cartographer_my_stat\tmonster\tmon_thorns\tabc", "not a whole number");
	bad("cartographer_my_stat\tarea\tdensty\t", "Did you mean 'Density'");
	bad("cartographer_my_stat\tbehaviour\t\t", "behaviour key");
}

TEST_CASE("statroutes.txt: a repeated Stat is an error, an Op 13 Apply is a warning note") {
	Report dup;
	const auto two = LoadStatRoutes("Stat\tTarget\tApply\ncartographer_my_stat\tnone\t\ncartographer_my_stat\tplayer\t\n", RouteTestIds(), dup);
	CHECK(two.size() == 1);
	CHECK(dup.Errors() == 1);
	CHECK(SayCloseTo(dup, "already has a route"));
	Report op13;
	const auto one = LoadStatRoutes("Stat\tTarget\tApply\ncartographer_my_stat\tplayer\titem_goldbonus\n", RouteTestIds(), op13);
	CHECK(one.size() == 1);
	CHECK(op13.Errors() == 0);
	REQUIRE(op13.problems.size() == 1);
	CHECK(op13.problems[0].severity == Severity::Note);
	CHECK(op13.problems[0].text.find("warning:") == 0);
}

TEST_CASE("statroutes.txt: missing columns are an error and an empty file is a note") {
	Report missing;
	CHECK(LoadStatRoutes("Stat\tApply\nx\ty\n", RouteTestIds(), missing).empty());
	CHECK(missing.Errors() >= 1);
	Report empty;
	CHECK(LoadStatRoutes("", RouteTestIds(), empty).empty());
	CHECK(empty.Errors() == 0);
}

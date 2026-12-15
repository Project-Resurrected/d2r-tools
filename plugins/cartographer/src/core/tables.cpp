#include "tables.h"

#include "maze_tilesets.h"
#include "frame_fill_plan.h"
#include "outdoor_plan.h"
#include "outdoor_tilesets.h"
#include "text.h"
#include "tsv.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <optional>

namespace carto {

namespace {

struct Tileset {
	const char* name;
	bool ready;
};

// Plan section 3.5. The maze tilesets (the table in maze/maze_tilesets.h, listed before these: Cave, Crypt, Lava, Ice, Durance, Arcane, Dungeon, Jail, Lair, KurastSewer, Barracks, Harem, Basement, Sewer, Catacombs, Spider and Temple) are buildable through the maze
// steering hooks, which need the tileset's slot; the outdoor tilesets (the table in
// outdoor/outdoor_tilesets.h, listed after these) are buildable through the outdoor build hook, which needs the tileset's slot
// (each is checked when the map opens); the others are accepted names that the loader refuses with a message that says so, until their builders ship.
constexpr std::array<Tileset, 0> Tilesets{};  // every planned tileset now has a builder; a new planned name goes here with ready false

const std::vector<std::string> Shapes = {"Corridor", "Winding", "Branching", "Loop", "Sprawl", "Open"};
const std::vector<std::string> Sizes = {"Small", "Medium", "Large", "ExtraLarge"};
const std::vector<std::string> MapColumns = {"Name",   "Tileset",      "Shape",       "Size",      "Level",   "Item",
                                             "Boss",   "Monsters",     "MinCharLevel", "EventChance",
                                             "Density", "Champions",   "Uniques",
                                             "Brightness", "Warmth", "TintR", "TintG", "TintB", "Hue", "Saturation"};

auto Canonical(const std::vector<std::string>& names, std::string_view word) -> const std::string* {
	for (const std::string& n : names) {
		if (EqualsNoCase(n, word)) {
			return &n;
		}
	}
	return nullptr;
}

auto Contains(const std::vector<std::string>& names, std::string_view word) -> bool {
	return std::find(names.begin(), names.end(), word) != names.end();
}

// Item codes are matched ignoring case, like FindMapByItem.
auto ContainsNoCase(const std::vector<std::string>& names, std::string_view word) -> bool {
	return std::any_of(names.begin(), names.end(), [&](const std::string& n) { return EqualsNoCase(n, word); });
}

// A whole number in [lo, hi].
auto ParseInt(const std::string& cell, int lo, int hi, int* out) -> bool {
	if (cell.empty()) {
		return false;
	}
	char* end = nullptr;
	errno = 0;
	const long long v = std::strtoll(cell.c_str(), &end, 10);
	if (end == cell.c_str() || *end != '\0' || errno == ERANGE || v < lo || v > hi) {
		return false;
	}
	*out = static_cast<int>(v);
	return true;
}

// A whole number of any size: one beyond int32 is cut to INT32_MIN/INT32_MAX so the range checks that follow can say
// "too large" or cut it with a warning, instead of calling it "not a whole number".
auto ParseWhole(const std::string& cell, int* out) -> bool {
	size_t i = (cell.size() > 1 && (cell[0] == '-' || cell[0] == '+')) ? 1 : 0;
	if (i >= cell.size()) {
		return false;
	}
	for (size_t k = i; k < cell.size(); ++k) {
		if (cell[k] < '0' || cell[k] > '9') {
			return false;
		}
	}
	const bool negative = cell[0] == '-';
	long long v = 0;
	for (; i < cell.size(); ++i) {
		v = v * 10 + (cell[i] - '0');
		if (v > 4000000000LL) {
			v = 4000000000LL;  // far past int32; more digits cannot change the cut result
		}
	}
	v = negative ? -v : v;
	*out = static_cast<int>(v < INT32_MIN ? INT32_MIN : (v > INT32_MAX ? INT32_MAX : v));
	return true;
}

// True when the typed whole number was cut to fit int32, so the value a message shows is not what was typed.
auto WasCut(int value, const std::string& typed) -> bool {
	const std::string shown = std::to_string(value);
	size_t digits = (!typed.empty() && (typed[0] == '-' || typed[0] == '+')) ? 1 : 0;
	while (digits + 1 < typed.size() && typed[digits] == '0') {
		++digits;
	}
	const std::string plain = std::string(!typed.empty() && typed[0] == '-' ? "-" : "") + typed.substr(digits);
	return !typed.empty() && plain != shown && !(shown == "0" && plain == "-0");
}

// A cut number is shown in the message as the cut value; this names what was typed. The message itself is never changed.
auto TypedSuffix(const std::string& typed) -> std::string {
	return " (you typed " + typed + ")";
}

// The header cell is the first of its name (ignoring case): a repeated name is reported once, as a repeat, not again as unused.
auto FirstOfName(const std::vector<std::string>& header, size_t i) -> bool {
	for (size_t j = 0; j < i; ++j) {
		if (EqualsNoCase(header[j], header[i])) {
			return false;
		}
	}
	return true;
}

auto Range(int lo, int hi) -> std::string {
	return "between " + std::to_string(lo) + " and " + std::to_string(hi);
}

// "monster 'x' is not in monstats.txt. Did you mean 'y'?" -- D2's names must match exactly, case included.
auto NotInTable(const char* what, const std::string& word, const char* table, const std::vector<std::string>& names) -> std::string {
	return std::string(what) + " '" + word + "' is not in " + table + "." + DidYouMean(word, names) +
	       " Names from the game's tables must match exactly, including capital letters.";
}

}  // namespace

auto TilesetNames() -> std::vector<std::string> {
	std::vector<std::string> out;
	for (const cartographer::maze::MazeTileset& t : cartographer::maze::MazeTilesets) {
		out.emplace_back(t.name);
	}
	for (const Tileset& t : Tilesets) {
		out.emplace_back(t.name);
	}
	for (const cartographer::outdoor::OutdoorTileset& t : cartographer::outdoor::OutdoorTilesets) {
		out.emplace_back(t.name);
	}
	return out;
}

auto ReadyTilesetNames() -> std::vector<std::string> {
	std::vector<std::string> out;
	for (const cartographer::maze::MazeTileset& t : cartographer::maze::MazeTilesets) {
		out.emplace_back(t.name);
	}
	for (const Tileset& t : Tilesets) {
		if (t.ready) {
			out.emplace_back(t.name);
		}
	}
	for (const cartographer::outdoor::OutdoorTileset& t : cartographer::outdoor::OutdoorTilesets) {
		out.emplace_back(t.name);
	}
	return out;
}

namespace {

// A header that names a column twice: only the first is read. An error, like shapes.txt, so nobody edits the wrong one.
void ReportRepeatedColumns(const char* file, const Tsv& table, Report& report) {
	for (size_t i = 0; i < table.header.size(); ++i) {
		if (table.header[i].empty()) {
			continue;
		}
		for (size_t j = 0; j < i; ++j) {
			if (EqualsNoCase(table.header[j], table.header[i])) {
				report.Error(file, 1, "the column '" + table.header[i] + "' appears more than once (columns " + std::to_string(j + 1) + " and " + std::to_string(i + 1) +
				                          "). Only the first is used.");
				break;
			}
		}
	}
}

}  // namespace

auto LoadMaps(std::string_view text, const GameNames& names, Report& report, const cartographer::layout::ShapeTable* shapes, const std::vector<BossDef>* bosses, std::vector<SkippedMap>* skipped) -> std::vector<MapDef> {
	std::vector<MapDef> maps;
	const Tsv table = ParseTsv(text);
	if (table.header.empty()) {
		report.Error(MapsFile, 0, "the file is empty. It needs a header row with Name, Tileset, Shape and Item, then one row per map.");
		return maps;
	}
	bool missing = false;
	for (const char* required : {"Name", "Tileset", "Shape", "Item"}) {
		if (table.Column(required) < 0) {
			report.Error(MapsFile, 1, std::string("there is no '") + required + "' column in the header row. Every map needs Name, Tileset, Shape and Item.");
			missing = true;
		}
	}
	if (missing) {
		return maps;
	}
	ReportRepeatedColumns(MapsFile, table, report);
	for (size_t i = 0; i < table.header.size(); ++i) {
		const std::string& column = table.header[i];
		if (EqualsNoCase(column, "Difficulty") && FirstOfName(table.header, i)) {
			report.Note(MapsFile, 1, "the column 'Difficulty' is ignored: maps can only be opened in Hell.");
		} else if (EqualsNoCase(column, "Properties") && FirstOfName(table.header, i)) {
			report.Note(MapsFile, 1, "the column 'Properties' is no longer used: a map's properties are stats on its item (rare and unique maps). The column is ignored.");
		} else if (Canonical(MapColumns, column) == nullptr && FirstOfName(table.header, i)) {
			report.Note(MapsFile, 1, "the column '" + column + "' is not used and is ignored." + DidYouMean(column, MapColumns));
		}
	}
	const int cName = table.Column("Name"), cTileset = table.Column("Tileset"), cShape = table.Column("Shape");
	const int cSize = table.Column("Size"), cLevel = table.Column("Level"), cItem = table.Column("Item");
	const int cBoss = table.Column("Boss"), cMonsters = table.Column("Monsters");
	const int cMinChar = table.Column("MinCharLevel"), cEvent = table.Column("EventChance");
	const int cDensity = table.Column("Density"), cChampions = table.Column("Champions"), cUniques = table.Column("Uniques");
	const int cBrightness = table.Column("Brightness"), cWarmth = table.Column("Warmth");
	const int cTintR = table.Column("TintR"), cTintG = table.Column("TintG"), cTintB = table.Column("TintB");
	const int cHue = table.Column("Hue"), cSaturation = table.Column("Saturation");

	std::vector<std::string> customShapes;
	if (shapes != nullptr) {
		for (const cartographer::layout::ShapeDef& def : shapes->shapes) {
			customShapes.push_back(def.name);
		}
	}

	for (const TsvRow& row : table.rows) {
		MapDef map;
		map.line = row.line;
		bool ok = true;
		std::string firstProblem;
		const auto fail = [&](const std::string& message) {
			report.Error(MapsFile, row.line, message + " This map is skipped.");
			if (firstProblem.empty()) {
				firstProblem = message;
			}
			ok = false;
		};
		// An optional whole-number column: blank keeps the default.
		const auto number = [&](int column, const char* label, int lo, int hi, int* out) {
			const std::string cell = table.Cell(row, column);
			if (!cell.empty() && !ParseInt(cell, lo, hi, out)) {
				fail(std::string(label) + " '" + cell + "' is not a whole number " + Range(lo, hi) + ".");
			}
		};

		// A percent column: 0 or more, any whole number up to int32.
		const auto percent = [&](int column, const char* label, int* out) {
			const std::string cell = table.Cell(row, column);
			if (!cell.empty() && !ParseInt(cell, 0, INT32_MAX, out)) {
				fail(std::string(label) + " '" + cell + "' must be a whole number, 0 or more, up to " + std::to_string(INT32_MAX) + ".");
			}
		};

		map.name = table.Cell(row, cName);
		if (map.name.empty()) {
			fail("the Name cell is empty.");
		} else {
			for (const MapDef& other : maps) {
				if (EqualsNoCase(other.name, map.name)) {
					fail("a map called '" + map.name + "' is already on row " + std::to_string(other.line) + ".");
					break;
				}
			}
		}

		const std::string tileset = table.Cell(row, cTileset);
		if (tileset.empty()) {
			fail("the Tileset cell is empty. Use " + OneOf(ReadyTilesetNames()) + ".");
		} else if (EqualsNoCase(tileset, "Preset")) {
			fail("Preset maps are gone: use Cave or Crypt.");
		} else {
			const std::vector<std::string> all = TilesetNames();
			const std::string* known = Canonical(all, tileset);
			if (known == nullptr) {
				fail("tileset '" + tileset + "' is not known." + DidYouMean(tileset, all) + " Known tilesets: " + OneOf(all) + ".");
			} else if (!Contains(ReadyTilesetNames(), *known)) {
				fail("tileset '" + *known + "' is planned but Cartographer cannot build it yet. Use " + OneOf(ReadyTilesetNames()) + " for now.");
			} else {
				map.tileset = *known;
			}
		}

		const std::string shape = table.Cell(row, cShape);
		const cartographer::maze::MazeTileset* ringRow = map.tileset.empty() ? nullptr : cartographer::maze::findMazeTileset(map.tileset);
		const bool fixedRing = ringRow != nullptr && ringRow->ringPieces[0] != 0;
		// Snow, Siege and Mesa build without a Shape, so a blank cell is fine there (map.shape stays empty); a Shape that is set is still checked.
		const cartographer::outdoor::OutdoorTileset* shapeRow = map.tileset.empty() ? nullptr : cartographer::outdoor::findOutdoorTileset(map.tileset);
		const bool ignoresShape = shapeRow != nullptr && (shapeRow->planner == cartographer::outdoor::Planner::Snow || shapeRow->planner == cartographer::outdoor::Planner::Siege || shapeRow->planner == cartographer::outdoor::Planner::FrameFill);
		if (fixedRing) {
			// One shape (#277, #278, #284, #290): Harem, Palace Cellar, Spider and Temple maps are always the same ring of four rooms, so Shape and Size are not checked and are not used.
			map.shape.clear();
			if (!shape.empty() || !table.Cell(row, cSize).empty()) {
				report.Note(MapsFile, row.line, "the " + map.tileset + " tileset is always one ring of four rooms, so its Shape and Size are ignored.");
			}
		} else if (shape.empty() && ignoresShape) {
			map.shape.clear();
		} else if (shape.empty()) {
			// A refused tileset already has its own error; a second one about the blank Shape would only add noise.
			if (!map.tileset.empty()) {
				std::vector<std::string> all = Shapes;
				all.insert(all.end(), customShapes.begin(), customShapes.end());
				fail("the Shape cell is empty: the " + map.tileset + " tileset needs one. Use " + OneOf(all) + (customShapes.empty() ? "" : " (the last ones are from shapes.txt)") + ".");
			}
		} else if (const std::string* known = Canonical(Shapes, shape)) {
			map.shape = *known;
		} else if (const std::string* custom = Canonical(customShapes, shape)) {
			map.shape = *custom;
		} else {
			std::vector<std::string> all = Shapes;
			all.insert(all.end(), customShapes.begin(), customShapes.end());
			fail("shape '" + shape + "' is not known." + DidYouMean(shape, all) + " Use " + OneOf(all) + (customShapes.empty() ? "" : " (the last ones are from shapes.txt)") + ".");
		}

		const std::string size = table.Cell(row, cSize);
		if (!size.empty() && !fixedRing) {
			if (const std::string* known = Canonical(Sizes, size)) {
				map.size = *known;
			} else {
				fail("size '" + size + "' is not known." + DidYouMean(size, Sizes) + " Use " + OneOf(Sizes) + ", or leave it blank for Large." + cartographer::layout::sizeRenameNote(size));
			}
		}

		// An Open map needs rooms joined on all four sides. Snow is lines of fence pieces and takes no Shape, so it cannot build one.
		if (ok && !map.shape.empty() && !map.tileset.empty()) {
			const cartographer::outdoor::OutdoorTileset* outdoorRow = cartographer::outdoor::findOutdoorTileset(map.tileset);
			if (outdoorRow != nullptr && outdoorRow->planner == cartographer::outdoor::Planner::Snow) {
				cartographer::layout::Rules rules;
				std::string ignored;
				const cartographer::layout::ShapeTable none;
				if (cartographer::layout::resolveRules(shapes != nullptr ? *shapes : none, map.shape, cartographer::layout::parseSizeName(map.size).value_or(cartographer::layout::Size::Large), rules, ignored) && rules.open) {
					fail("the tileset '" + map.tileset + "' cannot build the Open shape: " + map.tileset + " is lines of fence with no rooms to join, so it takes no Shape. Use Jungle, Cave or Crypt for an Open map.");
				}
			}
		}

		// The Jungle planner caps an Open map's grid, and then its rules must still hold and build (a MinPath the capped grid cannot reach does not).
		if (ok && !map.shape.empty() && !map.tileset.empty()) {
			const cartographer::outdoor::OutdoorTileset* outdoorRow = cartographer::outdoor::findOutdoorTileset(map.tileset);
			if (outdoorRow != nullptr && outdoorRow->planner == cartographer::outdoor::Planner::Jungle) {
				cartographer::layout::Rules rules;
				std::string ignored;
				const cartographer::layout::ShapeTable none;
				if (cartographer::layout::resolveRules(shapes != nullptr ? *shapes : none, map.shape, cartographer::layout::parseSizeName(map.size).value_or(cartographer::layout::Size::Large), rules, ignored)) {
					if (const std::string problem = cartographer::outdoor::capJungleOpenRules(rules); !problem.empty()) {
						fail("the shape '" + map.shape + "' cannot be built for the " + map.tileset + " tileset: " + problem + " Lower MinPath in shapes.txt.");
					}
				}
			}
		}

		// Small is not checked when shapes.txt loads (an older shape would be refused for a size it never asked for), so a
		// row that asks for it checks its shapes.txt shape here.
		if (ok && map.size == "Small" && shapes != nullptr && !map.shape.empty() && !cartographer::layout::parseShapeName(map.shape)) {
			if (const std::string problem = cartographer::layout::checkShapeAtSize(*shapes, map.shape, cartographer::layout::Size::Small); !problem.empty()) {
				fail(problem + " The shape does not fit Size Small (a 4 x 4 grid): use a larger Size or change the shape in shapes.txt.");
			}
		}

		number(cLevel, "Level", 1, 255, &map.level);
		number(cMinChar, "MinCharLevel", 1, 99, &map.minCharLevel);
		number(cEvent, "EventChance", 0, 100, &map.eventChance);
		percent(cDensity, "Density", &map.density);
		percent(cChampions, "Champions", &map.champions);
		percent(cUniques, "Uniques", &map.uniques);
		// The look columns are cosmetic: a bad cell keeps the tileset's own look for that column and the map still loads.
		const auto look = [&](int column, const char* label, int lo, int hi, int* out) {
			const std::string cell = table.Cell(row, column);
			if (!cell.empty() && !ParseInt(cell, lo, hi, out)) {
				report.Error(MapsFile, row.line, std::string(label) + " '" + cell + "' is not a whole number " + Range(lo, hi) + ". The tileset's own look is kept for this column.");
			}
		};
		namespace ml = cartographer::maplight;
		look(cBrightness, "Brightness", ml::MinBrightness, ml::MaxBrightness, &map.look.brightness);
		look(cWarmth, "Warmth", ml::MinWarmth, ml::MaxWarmth, &map.look.warmth);
		look(cTintR, "TintR", ml::MinTint, ml::MaxTint, &map.look.tintR);
		look(cTintG, "TintG", ml::MinTint, ml::MaxTint, &map.look.tintG);
		look(cTintB, "TintB", ml::MinTint, ml::MaxTint, &map.look.tintB);
		look(cHue, "Hue", ml::MinHue, ml::MaxHue, &map.look.hue);
		look(cSaturation, "Saturation", ml::MinSaturation, ml::MaxSaturation, &map.look.saturation);

		map.item = table.Cell(row, cItem);
		if (map.item.empty()) {
			fail("the Item cell is empty. A map is opened by its own item: put an item code here, like 't20'.");
		} else if (map.item.size() > 4) {
			fail("Item '" + map.item + "' is too long: an item code has up to 4 letters, like 'shm1'.");
		} else if (names.haveItems && !ContainsNoCase(names.itemCodes, map.item)) {
			fail(NotInTable("item code", map.item, "the item tables (misc.txt, weapons.txt, armor.txt)", names.itemCodes));
		} else {
			bool spellOk = true;
			if (names.haveItemSpells) {
				int spell = -1;
				for (const auto& entry : names.itemSpells) {
					if (EqualsNoCase(entry.first, map.item)) {
						spell = entry.second;
					}
				}
				if (spell != MapItemSpell) {
					spellOk = false;
					fail("Item '" + map.item + "' cannot open a map: it needs item spell " + std::to_string(MapItemSpell) +
					     " (pSpell in misc.txt), and " + (spell < 0 ? std::string("it is not a misc.txt item.") : "it has " + std::to_string(spell) + "."));
				}
			}
			if (spellOk && ContainsNoCase(names.compactItems, map.item)) {
				report.Note(MapsFile, row.line, "Item '" + map.item + "' has compactsave 1 in misc.txt, so it carries no quality, no modifiers and no map level. Set compactsave to 0 on its row.");
			}
			if (spellOk && ContainsNoCase(names.cursorItems, map.item)) {
				report.Note(MapsFile, row.line, "Item '" + map.item + "' has a blank spellicon or one of 0 to 9 in misc.txt, so a second map used while one is open shows an item cursor. Set spellicon to -1 on its row.");
			}
			for (const MapDef& other : maps) {
				if (spellOk && EqualsNoCase(other.item, map.item)) {  // a row already refused for its spell is not reported twice
					fail("item '" + map.item + "' already opens the map '" + other.name + "' (row " + std::to_string(other.line) +
					     "). Each map needs an item of its own.");
					break;
				}
			}
		}

		// A Boss names a bosses.txt entry. Anything else is refused with a message, and the map still opens without a Boss.
		if (const std::string boss = table.Cell(row, cBoss); !boss.empty()) {
			static const std::vector<BossDef> none;
			std::string problem;
			if (const BossDef* entry = ResolveBoss(bosses != nullptr ? *bosses : none, boss, names, &problem)) {
				map.boss = entry->name;
			} else {
				report.Error(MapsFile, row.line, problem + " The map opens without a Boss.");
			}
		}

		const std::string monsters = table.Cell(row, cMonsters);
		if (!monsters.empty()) {
			for (const std::string& id : Split(monsters, ',')) {
				if (id.empty()) {
					fail("the Monsters list has an empty entry (two commas in a row?).");
				} else if (names.haveMonsters && !Contains(names.monsters, id)) {
					fail(NotInTable("monster", id, "monstats.txt", names.monsters));
				} else {
					map.monsters.push_back(id);
				}
			}
			if (static_cast<int>(map.monsters.size()) > MaxMonsters) {
				fail("the Monsters list has " + std::to_string(map.monsters.size()) + " entries; the limit is " + std::to_string(MaxMonsters) + ".");
			}
		}

		if (ok) {
			maps.push_back(std::move(map));
		} else if (skipped != nullptr && !map.item.empty() && map.item.size() <= 4) {
			skipped->push_back({row.line, map.name, map.item, firstProblem});
		}
	}
	return maps;
}

auto BossKey(std::string_view name) -> std::string {
	return std::string(BossKeyPrefix) + EscapeKeyBytes(name);
}

auto PickBossPath(bool rowFound, bool baseFound) -> BossPath {
	return rowFound ? BossPath::Superunique : (baseFound ? BossPath::PlainMonster : BossPath::None);
}

auto ParseItemSpells(std::string_view text, std::vector<std::pair<std::string, int>>* spells, std::vector<std::string>* compact, std::vector<std::string>* cursor) -> bool {
	const Tsv table = ParseTsv(text);
	const int cCode = table.Column("code"), cSpell = table.Column("pSpell"), cCompact = table.Column("compactsave"), cIcon = table.Column("spellicon");
	if (cCode < 0 || cSpell < 0) {
		return false;
	}
	for (const TsvRow& row : table.rows) {
		const std::string code = table.Cell(row, cCode);
		if (!code.empty()) {
			spells->emplace_back(code, std::atoi(table.Cell(row, cSpell).c_str()));
			if (cCompact >= 0 && table.Cell(row, cCompact) == "1") {
				compact->push_back(code);
			}
			if (cursor != nullptr && cIcon >= 0) {
				const std::string icon = table.Cell(row, cIcon);
				if (icon.empty() || (icon.size() == 1 && icon[0] >= '0' && icon[0] <= '9')) {  // a blank cell compiles to 0 (RE note 27)
					cursor->push_back(code);
				}
			}
		}
	}
	return true;
}

void NoteRetiredMapStats(Report& report) {
	report.Note(MapStatsFile, 0, "the file is no longer used: a map's properties are stats on its item (rare and unique maps). It is ignored.");
}

auto ResolveBoss(const std::vector<BossDef>& bosses, std::string_view value, const GameNames& names, std::string* problem) -> const BossDef* {
	for (const BossDef& def : bosses) {
		if (EqualsNoCase(def.name, value)) {
			return &def;
		}
	}
	const std::string word(value);
	if (word.size() >= std::string_view(BossKeyPrefix).size() && EqualsNoCase(word.substr(0, std::string_view(BossKeyPrefix).size()), BossKeyPrefix)) {
		*problem = "Boss '" + word + "' is a superuniques.txt key the installer writes, not a name. Put the Name of the bosses.txt entry here.";
		return nullptr;
	}
	const bool vanillaBoss = ContainsNoCase(names.superUniques, word);
	if (vanillaBoss || ContainsNoCase(names.monsters, word)) {
		*problem = "Boss '" + word + "' is a vanilla " + (vanillaBoss ? "boss (superuniques.txt)" : "monster (monstats.txt)") +
		           ". A map's Boss must be an entry of its own in bosses.txt; vanilla bosses are never used.";
	} else {
		std::vector<std::string> own;
		for (const BossDef& def : bosses) {
			own.push_back(def.name);
		}
		*problem = "Boss '" + word + "' is not an entry in bosses.txt" + (bosses.empty() ? " (there are none)." : "." + DidYouMean(word, own));
	}
	return nullptr;
}

namespace {

// Notes for header cells no column uses, with a spelling suggestion.
void NoteUnusedColumns(const char* file, const Tsv& table, const std::vector<std::string>& used, Report& report) {
	for (size_t i = 0; i < table.header.size(); ++i) {
		const std::string& column = table.header[i];
		if (!column.empty() && Canonical(used, column) == nullptr && FirstOfName(table.header, i)) {
			report.Note(file, 1, "the column '" + column + "' is not used and is ignored." + DidYouMean(column, used));
		}
	}
}

// An optional file with nothing in it is the same as no file: a note, and the defaults are used.
auto NoteIfEmpty(const char* file, const Tsv& table, Report& report) -> bool {
	if (!table.header.empty()) {
		return false;
	}
	report.Note(file, 0, "the file is empty, so it is not used.");
	return true;
}

// A required column that is missing makes the whole file unusable.
auto RequireColumns(const char* file, const Tsv& table, const std::vector<std::string>& required, Report& report) -> bool {
	if (table.header.empty()) {
		report.Error(file, 0, "the file is empty. It needs a header row with " + OneOf(required) + ", then one row per entry.");
		return false;
	}
	bool ok = true;
	for (const std::string& column : required) {
		if (table.Column(column) < 0) {
			report.Error(file, 1, "there is no '" + column + "' column in the header row. The file is not used.");
			ok = false;
		}
	}
	return ok;
}

// "shapes.txt line 3: text" or "shapes.txt: text" from a core's message, split into row and text for the report.
void ReportCoreMessage(Report& report, bool error, const char* file, const std::string& message) {
	std::string rest = message;
	int line = 0;
	const std::string prefix = file;
	if (rest.rfind(prefix, 0) == 0) {
		rest.erase(0, prefix.size());
		if (rest.rfind(" line ", 0) == 0) {
			line = std::atoi(rest.c_str() + 6);
			const size_t colon = rest.find(": ");
			rest.erase(0, colon == std::string::npos ? 0 : colon);
		}
		if (rest.rfind(": ", 0) == 0) {
			rest.erase(0, 2);
		}
	}
	if (error) {
		report.Error(file, line, rest);
	} else {
		report.Note(file, line, rest);
	}
}

}  // namespace

auto LoadShapes(std::string_view text, Report& report) -> cartographer::layout::ShapeTable {
	if (NoteIfEmpty(ShapesFile, ParseTsv(text), report)) {
		return {};
	}
	cartographer::layout::ParseResult parsed = cartographer::layout::parseShapesTxt(text, ShapesFile);
	for (const std::string& error : parsed.errors) {
		ReportCoreMessage(report, true, ShapesFile, error);
	}
	return std::move(parsed.table);
}

auto LoadBosses(std::string_view text, const GameNames& names, Report& report) -> std::vector<BossDef> {
	std::vector<BossDef> out;
	const Tsv table = ParseTsv(text);
	if (NoteIfEmpty(BossesFile, table, report) || !RequireColumns(BossesFile, table, {"Name", "Base"}, report)) {
		return out;
	}
	ReportRepeatedColumns(BossesFile, table, report);
	NoteUnusedColumns(BossesFile, table, {"Name", "Base", "Mods", "Minions"}, report);
	const int cName = table.Column("Name"), cBase = table.Column("Base"), cMods = table.Column("Mods"), cMinions = table.Column("Minions");
	for (const TsvRow& r : table.rows) {
		BossDef def;
		def.line = r.line;
		bool ok = true;
		const auto fail = [&](const std::string& message) {
			report.Error(BossesFile, r.line, message + " This row is skipped.");
			ok = false;
		};
		def.name = table.Cell(r, cName);
		def.base = table.Cell(r, cBase);
		if (def.name.empty()) {
			fail("the Name cell is empty.");
		} else if (ContainsNoCase(names.superUniques, def.name) || ContainsNoCase(names.monsters, def.name)) {
			fail("'" + def.name + "' is the name of a vanilla boss or monster. A boss entry needs a name of its own.");
		} else {
			for (const BossDef& other : out) {
				if (EqualsNoCase(other.name, def.name)) {
					fail("a boss called '" + def.name + "' is already on row " + std::to_string(other.line) + ".");
					break;
				}
			}
		}
		if (def.base.empty()) {
			fail("the Base cell is empty. Put a monstats.txt Id here.");
		} else if (names.haveMonsters && !Contains(names.monsters, def.base)) {
			fail(NotInTable("Base monster", def.base, "monstats.txt", names.monsters));
		} else if (std::find(VanillaBossIds.begin(), VanillaBossIds.end(), def.base) != VanillaBossIds.end()) {
			fail("Base '" + def.base + "' is a vanilla boss. A boss entry needs an ordinary monster, or a boss of the mod's own, as its Base.");
		}
		const std::string mods = table.Cell(r, cMods);
		if (!mods.empty()) {
			for (const std::string& part : Split(mods, ',')) {
				int v = 0;
				if (!ParseInt(part, 1, 255, &v)) {
					fail("Mods entry '" + part + "' is not a whole number " + Range(1, 255) + ".");
					break;
				}
				if (names.haveMods && std::find(names.monsterMods.begin(), names.monsterMods.end(), v) == names.monsterMods.end()) {
					fail("Mods entry '" + part + "' is not an id in monumod.txt.");
					break;
				}
				def.mods.push_back(v);
			}
			if (ok && def.mods.size() > 3) {
				fail("Mods has " + std::to_string(def.mods.size()) + " entries; the limit is 3.");
			}
		}
		const std::string minions = table.Cell(r, cMinions);
		if (!minions.empty() && !ParseInt(minions, 0, 10, &def.minions)) {
			fail("Minions '" + minions + "' is not a whole number " + Range(0, 10) + ".");
		}
		if (ok) {
			out.push_back(std::move(def));
		}
	}
	return out;
}

auto LoadStatRoutes(std::string_view text, const cartographer::statplan::StatIds& ids, Report& report) -> std::vector<cartographer::statplan::Route> {
	namespace sp = cartographer::statplan;
	std::vector<sp::Route> out;
	const Tsv table = ParseTsv(text);
	if (NoteIfEmpty(StatRoutesFile, table, report) || !RequireColumns(StatRoutesFile, table, {"Stat", "Target", "Apply"}, report)) {
		return out;
	}
	ReportRepeatedColumns(StatRoutesFile, table, report);
	NoteUnusedColumns(StatRoutesFile, table, {"Stat", "Target", "Apply", "Value", "Param"}, report);
	const int cStat = table.Column("Stat"), cTarget = table.Column("Target"), cApply = table.Column("Apply"), cValue = table.Column("Value"), cParam = table.Column("Param");
	const std::vector<std::string> targets = {"monster", "player", "area", "behaviour", "none"};
	std::vector<int> lines;  // the file line of each row kept in `out`, for the chain check at the end
	for (const TsvRow& r : table.rows) {
		sp::Route route;
		bool ok = true;
		const auto fail = [&](const std::string& message) {
			report.Error(StatRoutesFile, r.line, message + " This row is skipped.");
			ok = false;
		};
		const auto statCheck = [&](const char* what, const std::string& name) {
			if (ids.loaded && ids.find(name) < 0) {
				const std::string near = ids.suggest(name);
				fail(std::string(what) + " '" + name + "' is not a Stat in itemstatcost.txt." + (near.empty() ? std::string() : " Did you mean '" + near + "'?"));
			}
		};
		const auto paramIgnored = [&]() {
			if (ok && !route.param.empty()) {
				report.Note(StatRoutesFile, r.line, "the Param cell is only used by Behaviour and Monster routes and is ignored here.");
				route.param.clear();
			}
		};
		route.stat = table.Cell(r, cStat);
		const std::string targetWord = table.Cell(r, cTarget);
		route.apply = table.Cell(r, cApply);
		route.param = table.Cell(r, cParam);
		if (route.stat.empty()) {
			fail("the Stat cell is empty.");
		} else if (route.stat == sp::kMapLevelStat) {
			fail("'" + route.stat + "' cannot be routed: the plugin uses it for the map's level.");
		} else {
			statCheck("Stat", route.stat);
		}
		for (const sp::Route& other : out) {
			if (ok && other.stat == route.stat) {
				fail("'" + route.stat + "' already has a route in this file.");
			}
		}
		const std::string* target = Canonical(targets, targetWord);
		if (target == nullptr) {
			fail("Target '" + targetWord + "' is not known." + DidYouMean(targetWord, targets) + " Use " + OneOf(targets) + ".");
		} else if (*target == "monster" || *target == "player") {
			route.target = *target == "monster" ? sp::RouteTarget::Monster : sp::RouteTarget::Player;
			if (route.apply.empty() && route.target == sp::RouteTarget::Monster) {
				fail("the Apply cell is empty. Put the itemstatcost.txt stat that monsters get.");
			} else if (!route.apply.empty()) {
				statCheck("Apply", route.apply);
				if (ok && ids.loaded) {
					const std::string refused = sp::refusedReason(route.target == sp::RouteTarget::Monster ? sp::Target::Monsters : sp::Target::Players, route.apply, ids.find(route.apply),
					                                                 route.target == sp::RouteTarget::Monster ? std::atoi(route.param.c_str()) : 0);
					if (!refused.empty()) {
						fail(refused);
					}
				}
				if (ok && ids.opOf(route.apply) == 13) {
					report.Note(StatRoutesFile, r.line, "warning: Apply '" + route.apply + "' has Op 13 in itemstatcost.txt; the game may not add its value the way the item shows it, so check it in game.");
				}
			}
			if (route.target == sp::RouteTarget::Player) {
				paramIgnored();
			} else if (!route.param.empty()) {
				int layer = 0;
				const char* end = route.param.data() + route.param.size();
				if (std::from_chars(route.param.data(), end, layer).ptr != end || layer <= 0 || layer > 65535) {
					fail("the Param cell '" + route.param + "' is not a whole number from 1 to 65535. A monster route's Param is the stat's layer.");
				}
			}
		} else if (*target == "area") {
			route.target = sp::RouteTarget::Area;
			const std::string canonical = sp::canonicalAreaParam(route.apply);
			if (canonical.empty()) {
				fail("area param '" + route.apply + "' is not known." + DidYouMean(route.apply, sp::knownAreaParams()) + " Use " + OneOf(sp::knownAreaParams()) + ".");
			} else {
				route.apply = canonical;
			}
			paramIgnored();
		} else if (*target == "behaviour") {
			route.target = sp::RouteTarget::Behaviour;
			if (route.apply.empty()) {
				fail("the Apply cell is empty. Put the behaviour key here.");
			} else if (!sp::behaviourHandled(route.apply)) {
				report.Note(StatRoutesFile, r.line, "behaviour '" + route.apply + "' has no handler in this version of Cartographer, so the stat will do nothing.");
			}
		} else {
			route.target = sp::RouteTarget::None;
			route.apply.clear();
			paramIgnored();
		}
		const std::string value = table.Cell(r, cValue);
		if (ok && !value.empty()) {
			int v = 0;
			if (!ParseInt(value, -2147483647, 2147483647, &v) || v == 0) {
				fail("Value '" + value + "' is not a whole number other than 0. Leave it blank to use the item's own value.");
			} else {
				route.value = v;
			}
		}
		if (ok) {
			out.push_back(std::move(route));
			lines.push_back(r.line);
		}
	}
	// No chains: an Apply must not be a stat that has a route, in the built-ins or among the rows accepted above (a rejected row routes nothing).
	std::vector<sp::Route> kept;
	for (size_t i = 0; i < out.size(); ++i) {
		const sp::Route& route = out[i];
		bool chained = false;
		if ((route.target == sp::RouteTarget::Monster || route.target == sp::RouteTarget::Player) && !route.apply.empty() && route.apply != route.stat) {
			chained = sp::findRoute(sp::builtInRoutes(), route.apply) != nullptr || sp::findRoute(out, route.apply) != nullptr;
		}
		if (chained) {
			report.Error(StatRoutesFile, lines[i], "Apply '" + route.apply + "' is itself a routed stat, and routes do not chain. Name the game's stat it should end up as. This row is skipped.");
		} else {
			kept.push_back(route);
		}
	}
	return kept;
}

auto LoadMapEvents(std::string_view text, Report& report) -> std::vector<cartographer::events::Row> {
	using cartographer::events::Row;
	std::vector<Row> rows;
	const Tsv table = ParseTsv(text);
	if (NoteIfEmpty(MapEventsFile, table, report) || !RequireColumns(MapEventsFile, table, {"Name", "Kind", "Spawn"}, report)) {
		return rows;
	}
	ReportRepeatedColumns(MapEventsFile, table, report);
	NoteUnusedColumns(MapEventsFile, table, {"Name", "Kind", "Spawn", "Count", "Waves", "Drop", "Message", "Weight"}, report);
	const int cName = table.Column("Name"), cKind = table.Column("Kind"), cSpawn = table.Column("Spawn");
	const int cCount = table.Column("Count"), cWaves = table.Column("Waves"), cDrop = table.Column("Drop");
	const int cMessage = table.Column("Message"), cWeight = table.Column("Weight");
	for (const TsvRow& r : table.rows) {
		Row row;
		bool ok = true;
		struct Typed {
			const char* name;
			int value;
			std::string text;
		};
		std::vector<Typed> typed;  // what was typed, for messages after the int32 cut
		row.line = r.line;
		row.name = table.Cell(r, cName);
		row.kindText = table.Cell(r, cKind);
		if (const auto kind = cartographer::events::parseKindName(row.kindText)) {
			row.kind = *kind;
		}
		row.spawn = table.Cell(r, cSpawn);
		row.drop = table.Cell(r, cDrop);
		row.message = table.Cell(r, cMessage);
		const struct {
			int column;
			const char* name;
			std::optional<int>* value;
		} numbers[] = {{cCount, "Count", &row.count}, {cWaves, "Waves", &row.waves}, {cWeight, "Weight", &row.weight}};
		for (const auto& n : numbers) {
			const std::string cell = table.Cell(r, n.column);
			int v = 0;
			if (cell.empty() || (n.column == cWaves && row.kind != cartographer::events::Kind::Ambush)) {
				continue;  // blank, or Waves on a row that is not an Ambush: not looked at
			}
			if (ParseWhole(cell, &v)) {
				*n.value = v;
				typed.push_back({n.name, v, cell});
			} else {
				report.Error(MapEventsFile, r.line, "'" + (row.name.empty() ? std::string("this event") : row.name) + "' has " + n.name + " '" + cell + "', which is not a whole number. This row is skipped.");
				ok = false;
			}
		}
		if (!ok) {
			continue;
		}
		// Name the typed number only for the label the message is about: the text after the quoted name's "' has " (user text can hold "' has " too).
		const auto echo = [&](std::string message, bool skipped) {
			if (message.empty()) {
				return message;
			}
			const std::string quoted = "'" + row.name + "' has ";
			const size_t found = message.find(quoted);
			if (found != std::string::npos) {
				const size_t has = found + quoted.size();
				for (const Typed& t : typed) {
					if (message.compare(has, std::strlen(t.name) + 1, std::string(t.name) + " ") == 0 && WasCut(t.value, t.text)) {
						if (skipped) {
							message += " This row is skipped.";
						}
						return message + TypedSuffix(t.text);
					}
				}
			}
			return skipped ? message + " This row is skipped." : message;
		};
		const std::string error = echo(cartographer::events::validateRow(row, r.line), true);
		if (!error.empty()) {
			ReportCoreMessage(report, true, MapEventsFile, error);
			continue;
		}
		const std::string warning = echo(cartographer::events::warnRow(row, r.line), false);
		if (!warning.empty()) {
			ReportCoreMessage(report, false, MapEventsFile, warning);
		}
		rows.push_back(std::move(row));
	}
	return rows;
}

auto LoadSettings(std::string_view text, Report& report) -> Settings {
	Settings settings;
	const Tsv table = ParseTsv(text);
	if (NoteIfEmpty(SettingsFile, table, report)) {
		return settings;
	}
	const int cSetting = table.Column("Setting"), cValue = table.Column("Value");
	if (cSetting < 0 || cValue < 0) {
		report.Error(SettingsFile, 1, "the header row needs the columns 'Setting' and 'Value'. The defaults are used.");
		return settings;
	}
	const std::vector<std::string> known = {"EventChance", "PlayerStats", "MapNames", "Town", "MazeProbe", "WovenProbe", "OutdoorProbe", "AutoCheck", "AutoCheckMap"};
	bool retiredNoted = false;
	for (const TsvRow& row : table.rows) {
		const std::string key = table.Cell(row, cSetting), value = table.Cell(row, cValue);
		if (EqualsNoCase(key, "OutdoorBuild")) {  // retired: outdoor maps are always built
			if (!retiredNoted) {
				report.Note(SettingsFile, row.line, "setting 'OutdoorBuild' is no longer used: outdoor maps are always built. The line is ignored.");
				retiredNoted = true;
			}
			continue;
		}
		if (EqualsNoCase(key, "Properties") || EqualsNoCase(key, "ItemStats")) {  // retired: a map's properties are the stats on its item
			report.Note(SettingsFile, row.line, "setting '" + key + "' is no longer used: a map's properties are stats on its item (rare and unique maps). The line is ignored.");
			continue;
		}
		const std::string* name = Canonical(known, key);
		const auto fail = [&](const std::string& message) { report.Error(SettingsFile, row.line, message + " The default is kept."); };
		if (name == nullptr) {
			fail("setting '" + key + "' is not known." + DidYouMean(key, known) + " Use " + OneOf(known) + ".");
			continue;
		}
		if (value.empty()) {
			continue;  // blank means default
		}
		if (*name == "Town") {
			// Slot levels are in Act 5 and a portal only reaches its own act.
			if (EqualsNoCase(value, "Harrogath")) {
				settings.town = "Harrogath";
			} else {
				fail("town '" + value + "' is not supported: maps are in Act 5, and a portal only reaches its own act. Use 'Harrogath'.");
			}
			continue;
		}
		if (*name == "AutoCheckMap") {
			settings.autoCheckMap = value;  // checked against maps.txt by the engine (autocheck::resolveConfig), which says why a name is unusable
			continue;
		}
		int lo = 0, hi = 100, *target = &settings.eventChance;
		if (*name == "EventChance") {
		} else if (*name == "PlayerStats") {
			hi = 1;
			target = &settings.playerStats;
		} else if (*name == "MapNames") {
			hi = 1;
			target = &settings.mapNames;
		} else if (*name == "MazeProbe") {
			hi = 1;
			target = &settings.mazeProbe;
		} else if (*name == "WovenProbe") {
			hi = 65535;
			target = &settings.wovenProbe;
		} else if (*name == "OutdoorProbe") {
			hi = 1;
			target = &settings.outdoorProbe;
		} else if (*name == "AutoCheck") {
			hi = 1;
			target = &settings.autoCheck;
		}
		if (!ParseInt(value, lo, hi, target)) {
			fail(*name + " '" + value + "' is not a whole number " + Range(lo, hi) + ".");
		}
	}
	return settings;
}

auto LoadSlots(std::string_view text, Report& report) -> std::vector<Slot> {
	std::vector<Slot> slots;
	const Tsv table = ParseTsv(text);
	const int cSlot = table.Column("Slot"), cLevel = table.Column("Level");
	if (cSlot < 0 || cLevel < 0) {
		report.Error(SlotsFile, 1, "the header row needs the columns 'Slot' and 'Level'. Run the installer again (tools\\install.ps1).");
		return slots;
	}
	for (const TsvRow& row : table.rows) {
		Slot slot;
		slot.name = table.Cell(row, cSlot);
		slot.line = row.line;
		if (slot.name.empty() || !ParseInt(table.Cell(row, cLevel), 1, 65535, &slot.level)) {
			report.Error(SlotsFile, row.line, "the slot needs a name and a level number. Run the installer again (tools\\install.ps1). This slot is skipped.");
			continue;
		}
		slots.push_back(std::move(slot));
	}
	return slots;
}

void ValidateSlots(std::vector<Slot>& slots, std::string_view levelsText, Report& report) {
	constexpr int Towns[] = {1, 40, 75, 103, 109};
	const Tsv levels = ParseTsv(levelsText);
	const int cId = levels.Column("Id"), cName = levels.Column("Name");
	std::vector<int> ids;
	std::vector<std::string> names;  // the levels.txt Name of each id above
	if (cId >= 0) {
		for (const TsvRow& row : levels.rows) {
			int id = 0;
			if (ParseInt(levels.Cell(row, cId), 0, 65535, &id)) {
				ids.push_back(id);
				names.push_back(cName >= 0 ? std::string(levels.Cell(row, cName)) : std::string());
			}
		}
	}
	std::vector<Slot> kept;
	for (Slot& slot : slots) {
		const std::string who = "slot '" + slot.name + "' names level " + std::to_string(slot.level);
		const auto drop = [&](const std::string& why) {
			report.Error(SlotsFile, slot.line, who + ", " + why + ". The slot is not used, so no map opens through it.");
		};
		if (EqualsNoCase(slot.name, "Preset")) {
			report.Note(SlotsFile, slot.line, "the Preset slot is not used any more (every map is generated). The row, and its level in levels.txt and lvlprest.txt, can be deleted.");
		} else if (std::find(std::begin(Towns), std::end(Towns), slot.level) != std::end(Towns)) {
			drop("a town");
		} else if (slot.level <= LastOriginalLevel) {
			drop("a level of the original game. Run the installer again (tools\\install.ps1)");
		} else if (std::find(ids.begin(), ids.end(), slot.level) == ids.end()) {
			drop(cId < 0 ? "but levels.txt could not be read" : "which has no row in levels.txt. Run the installer again (tools\\install.ps1)");
		} else if (IsMazeSlotName(slot.name) &&
		           !EqualsNoCase(names[static_cast<size_t>(std::find(ids.begin(), ids.end(), slot.level) - ids.begin())], MazeSlotLevelName(slot.name))) {
			drop("which is not the level the installer wrote (its levels.txt Name must be '" + MazeSlotLevelName(slot.name) + "'). Run the installer again (tools\\install.ps1)");
		} else if (IsOutdoorSlotName(slot.name) &&
		           !EqualsNoCase(names[static_cast<size_t>(std::find(ids.begin(), ids.end(), slot.level) - ids.begin())], OutdoorSlotLevelName(slot.name))) {
			drop("which is not the level the installer wrote (its levels.txt Name must be '" + OutdoorSlotLevelName(slot.name) + "'). Run the installer again (tools\\install.ps1)");
		} else if (std::any_of(kept.begin(), kept.end(), [&](const Slot& k) { return k.level == slot.level; })) {
			drop("which another slot already uses");
		} else if (std::any_of(kept.begin(), kept.end(), [&](const Slot& k) { return EqualsNoCase(k.name, slot.name); })) {
			drop("but a slot of that name is already above");
		} else {
			kept.push_back(std::move(slot));
		}
	}
	slots = std::move(kept);
}

void ReadSlotLevelTypes(std::vector<Slot>& slots, std::string_view levelsText) {
	const Tsv table = ParseTsv(levelsText);
	const int cId = table.Column("Id"), cType = table.Column("LevelType"), cDrlg = table.Column("DrlgType"), cAct = table.Column("Act");
	const int cOffX = table.Column("OffsetX"), cOffY = table.Column("OffsetY"), cSizeX = table.Column("SizeX"), cSizeY = table.Column("SizeY");
	const bool geometryColumns = cOffX >= 0 && cOffY >= 0 && cSizeX >= 0 && cSizeY >= 0;
	if (cId < 0 || (cType < 0 && cDrlg < 0 && cAct < 0 && !geometryColumns)) {
		return;
	}
	for (const TsvRow& row : table.rows) {
		int id = 0, type = 0, drlg = 0;
		if (!ParseInt(table.Cell(row, cId), 0, 65535, &id)) {
			continue;
		}
		const bool haveType = cType >= 0 && ParseInt(table.Cell(row, cType), 0, 255, &type);
		const bool haveDrlg = cDrlg >= 0 && ParseInt(table.Cell(row, cDrlg), 0, 255, &drlg);
		int act = 0;
		const bool haveAct = cAct >= 0 && ParseInt(table.Cell(row, cAct), 0, 255, &act);
		int offX = 0, offY = 0, sizeX = 0, sizeY = 0;
		const bool haveGeometry = geometryColumns && ParseInt(table.Cell(row, cOffX), -1000000, 1000000, &offX) &&
		                          ParseInt(table.Cell(row, cOffY), -1000000, 1000000, &offY) && ParseInt(table.Cell(row, cSizeX), 0, 1000000, &sizeX) &&
		                          ParseInt(table.Cell(row, cSizeY), 0, 1000000, &sizeY);
		for (Slot& slot : slots) {
			if (slot.level == id) {
				if (haveGeometry) {
					slot.haveGeometry = true;
					slot.offsetX = offX;
					slot.offsetY = offY;
					slot.sizeX = sizeX;
					slot.sizeY = sizeY;
				}
				if (haveType) {
					slot.levelType = type;
				}
				if (haveDrlg) {
					slot.drlgType = drlg;
				}
				if (haveAct) {
					slot.act = act;
				}
			}
		}
	}
}

void ReadSiegeBorders(std::vector<Slot>& slots, std::string_view lvlprestText, std::string_view lvltypesText) {
	Slot* siege = nullptr;
	for (Slot& slot : slots) {
		if (EqualsNoCase(slot.name, "OutdoorSiege")) {
			siege = &slot;
			slot.borderWest = slot.borderEast = 0;
		}
	}
	if (siege == nullptr) {
		return;
	}
	// The files of lvltypes.txt row 30: bit n of a Dt1Mask selects File n+1 (an unset file is blank or "0").
	const Tsv types = ParseTsv(lvltypesText);
	const int tId = types.Column("Id");
	std::vector<bool> fileSet;
	for (const TsvRow& row : types.rows) {
		int id = 0;
		if (!ParseInt(types.Cell(row, tId), 0, 255, &id) || id != 30) {  // Act 5 - Siege
			continue;
		}
		for (int n = 1; n <= 32; ++n) {
			const std::string file = types.Cell(row, types.Column("File " + std::to_string(n)));
			fileSet.push_back(!file.empty() && file != "0");
		}
	}
	const Tsv prest = ParseTsv(lvlprestText);
	const int pName = prest.Column("Name"), pDef = prest.Column("Def"), pMask = prest.Column("Dt1Mask");
	const auto defOf = [&](const char* name) {
		for (const TsvRow& row : prest.rows) {
			int def = 0, mask = 0;
			if (!EqualsNoCase(prest.Cell(row, pName), name) || !ParseInt(prest.Cell(row, pDef), 1, 65535, &def) || !ParseInt(prest.Cell(row, pMask), 1, 0x7fffffff, &mask)) {
				continue;
			}
			for (int bit = 0; bit < 31; ++bit) {
				if ((mask >> bit & 1) != 0 && (static_cast<size_t>(bit) >= fileSet.size() || !fileSet[static_cast<size_t>(bit)])) {
					return 0;
				}
			}
			return def;
		}
		return 0;
	};
	const int west = defOf(SiegeBorderWestName), east = defOf(SiegeBorderEastName);
	if (west > 0 && east > 0) {
		siege->borderWest = west;
		siege->borderEast = east;
	}
}

auto LoadArenas(std::string_view text, std::string_view levelsText, const std::vector<Slot>& slots, Report& report) -> std::vector<ArenaDef> {
	namespace ff = cartographer::outdoor::framefill;
	std::vector<ArenaDef> out;
	const Tsv table = ParseTsv(text);
	if (NoteIfEmpty(ArenasFile, table, report) || !RequireColumns(ArenasFile, table, {"Name", "Level"}, report)) {
		return out;
	}
	ReportRepeatedColumns(ArenasFile, table, report);
	NoteUnusedColumns(ArenasFile, table, {"Name", "Level", "Tileset", "Width", "Height", "Fill", "Entry", "Brightness", "Warmth"}, report);
	const Tsv levels = ParseTsv(levelsText);
	const int lId = levels.Column("Id"), lAct = levels.Column("Act"), lDrlg = levels.Column("DrlgType"), lType = levels.Column("LevelType");
	const int lOffX = levels.Column("OffsetX"), lOffY = levels.Column("OffsetY"), lSizeX = levels.Column("SizeX"), lSizeY = levels.Column("SizeY");
	const int cName = table.Column("Name"), cLevel = table.Column("Level"), cTileset = table.Column("Tileset"), cWidth = table.Column("Width"), cHeight = table.Column("Height");
	const int cFill = table.Column("Fill"), cEntry = table.Column("Entry");
	const int cBrightness = table.Column("Brightness"), cWarmth = table.Column("Warmth");
	for (const TsvRow& row : table.rows) {
		ArenaDef def;
		def.line = row.line;
		def.name = table.Cell(row, cName);
		const auto fail = [&](const std::string& why) { report.Error(ArenasFile, row.line, why + " This arena is skipped, so the game builds that level itself."); };
		if (def.name.empty()) {
			fail("the Name cell is empty.");
			continue;
		}
		if (!ParseInt(table.Cell(row, cLevel), 1, 65535, &def.level)) {
			fail("arena '" + def.name + "': Level '" + table.Cell(row, cLevel) + "' is not a levels.txt Id.");
			continue;
		}
		const std::string who = "arena '" + def.name + "' (level " + std::to_string(def.level) + "): ";
		const TsvRow* levelRow = nullptr;
		if (lId >= 0) {
			for (const TsvRow& r : levels.rows) {
				int id = 0;
				if (ParseInt(levels.Cell(r, lId), 0, 65535, &id) && id == def.level) {
					levelRow = &r;
					break;
				}
			}
		}
		if (levelRow == nullptr) {
			fail(who + (lId < 0 ? "levels.txt could not be read." : "levels.txt has no row with that Id."));
			continue;
		}
		const auto cellOf = [&](int column) {
			int v = -1;
			return column >= 0 && ParseInt(levels.Cell(*levelRow, column), -1000000, 1000000, &v) ? v : -1;
		};
		const std::string tileset = table.Cell(row, cTileset);
		const ff::FrameFillTileset* ts = tileset.empty() ? &ff::kMesa : ff::findFrameFillTileset(tileset);  // blank: Mesa
		if (ts == nullptr) {
			fail(who + "the tileset '" + tileset + "' is not supported for arenas. Use " + ff::frameFillTilesetNames() + ".");
			continue;
		}
		def.tileset = ts->name;
		def.fill = ts->setCount - 1;  // blank: the last fill set
		if (cellOf(lAct) != 4 || cellOf(lDrlg) != OutdoorDrlgType || cellOf(lType) != ts->levelType) {
			fail(who + "the level must be Act 5 (Act 4), DrlgType " + std::to_string(OutdoorDrlgType) + " and LevelType " + std::to_string(ts->levelType) + " (" + ts->name + ") in levels.txt; it has Act " +
			     std::to_string(cellOf(lAct)) + ", DrlgType " + std::to_string(cellOf(lDrlg)) + ", LevelType " + std::to_string(cellOf(lType)) + ".");
			continue;
		}
		if (std::any_of(slots.begin(), slots.end(), [&](const Slot& s) { return s.level == def.level; })) {
			fail(who + "the level is also a map slot level.");
			continue;
		}
		if (std::any_of(out.begin(), out.end(), [&](const ArenaDef& o) { return o.level == def.level; })) {
			fail(who + "another arena already uses the level.");
			continue;
		}
		bool ok = true;
		const auto whole = [&](int column, const char* label, int hi, int* v) {
			const std::string cell = table.Cell(row, column);
			if (cell.empty() || !ok) {
				return;
			}
			if (!ParseInt(cell, 1, hi, v)) {
				fail(who + std::string(label) + " '" + cell + "' is not a whole number " + Range(1, hi) + " (grid cells of 8 tiles).");
				ok = false;
			}
		};
		whole(cWidth, "Width", ts->maxCellsW, &def.width);
		whole(cHeight, "Height", ts->maxCellsH, &def.height);
		if (!ok) {
			continue;
		}
		const std::string fill = table.Cell(row, cFill);
		if (!fill.empty()) {
			const int set = ff::findFillSet(*ts, fill);
			if (set < 0) {
				fail(who + "the fill set '" + fill + "' is not " + ff::fillSetNames(*ts) + ".");
				continue;
			}
			def.fill = set;
		}
		def.entryX = def.width / 2;  // blank: the bottom-centre cell
		def.entryY = def.height - 1;
		const std::string entry = table.Cell(row, cEntry);
		if (!entry.empty()) {
			const size_t comma = entry.find(',');
			int x = 0, y = 0;
			if (comma == std::string::npos || !ParseInt(entry.substr(0, comma), 0, 1000, &x) || !ParseInt(entry.substr(comma + 1), 0, 1000, &y)) {
				fail(who + "Entry '" + entry + "' is not two whole numbers like 1,1.");
				continue;
			}
			if (x >= def.width || y >= def.height) {
				fail(who + "Entry " + entry + " is outside the " + std::to_string(def.width) + " x " + std::to_string(def.height) + " interior (cells count from 0).");
				continue;
			}
			def.entryX = x;
			def.entryY = y;
		}
		// The look columns are cosmetic, as in maps.txt: a bad cell keeps the tileset's own look for that column and the arena still loads.
		namespace ml = cartographer::maplight;
		const auto look = [&](int column, const char* label, int lo, int hi, int* out) {
			const std::string cell = table.Cell(row, column);
			if (!cell.empty() && !ParseInt(cell, lo, hi, out)) {
				report.Error(ArenasFile, row.line, who + std::string(label) + " '" + cell + "' is not a whole number " + Range(lo, hi) + ". The tileset's own look is kept for this column.");
			}
		};
		look(cBrightness, "Brightness", ml::MinBrightness, ml::MaxBrightness, &def.look.brightness);
		look(cWarmth, "Warmth", ml::MinWarmth, ml::MaxWarmth, &def.look.warmth);
		def.offsetX = cellOf(lOffX);
		def.offsetY = cellOf(lOffY);
		def.sizeX = cellOf(lSizeX);
		def.sizeY = cellOf(lSizeY);
		const int tilesW = (def.width + 2 * ff::kRingCells) * ff::kGridTiles, tilesH = (def.height + 2 * ff::kRingCells) * ff::kGridTiles;
		if ((def.sizeX > 0 && tilesW > def.sizeX) || (def.sizeY > 0 && tilesH > def.sizeY)) {
			fail(who + "the arena needs " + std::to_string(tilesW) + " x " + std::to_string(tilesH) + " tiles with its ring, more than the level's SizeX x SizeY in levels.txt (" +
			     std::to_string(def.sizeX) + " x " + std::to_string(def.sizeY) + ").");
			continue;
		}
		// HD scene coordinates are signed 16-bit in subtiles (5 per tile): a level whose world position passes 32767 / 5 = 6553 tiles draws no floor in HD
		// (game check, issue #491: origin 6520 drew, 6560 did not; X the same). The far edge is held under it so the margin is safe.
		constexpr int kHdWorldTiles = 6553;
		if (def.offsetX + tilesW > kHdWorldTiles || def.offsetY + tilesH > kHdWorldTiles) {
			fail(who + "the level's OffsetX / OffsetY plus the arena's " + std::to_string(tilesW) + " x " + std::to_string(tilesH) + " tiles pass " + std::to_string(kHdWorldTiles) +
			     " in levels.txt (" + std::to_string(def.offsetX) + ", " + std::to_string(def.offsetY) + "); HD draws no floor past it. Lower the offset.");
			continue;
		}
		out.push_back(std::move(def));
	}
	return out;
}

void LoadArenaSpots(std::string_view text, std::vector<ArenaDef>& arenas, const std::vector<BossDef>& bosses, const GameNames& names, const std::vector<std::string>& objects, Report& report, int objectRows) {
	namespace ff = cartographer::outdoor::framefill;
	const Tsv table = ParseTsv(text);
	if (NoteIfEmpty(ArenaSpotsFile, table, report) || !RequireColumns(ArenaSpotsFile, table, {"Arena", "Spot", "X", "Y"}, report)) {
		return;
	}
	ReportRepeatedColumns(ArenaSpotsFile, table, report);
	NoteUnusedColumns(ArenaSpotsFile, table, {"Arena", "Spot", "X", "Y", "Monster", "Object"}, report);
	const int cArena = table.Column("Arena"), cSpot = table.Column("Spot"), cX = table.Column("X"), cY = table.Column("Y"), cMonster = table.Column("Monster"), cObject = table.Column("Object");
	for (const TsvRow& row : table.rows) {
		ArenaSpotDef spot;
		spot.line = row.line;
		spot.name = table.Cell(row, cSpot);
		const std::string arenaName = table.Cell(row, cArena);
		const auto fail = [&](const std::string& why) { report.Error(ArenaSpotsFile, row.line, why + " This spot is skipped."); };
		ArenaDef* arena = nullptr;
		for (ArenaDef& a : arenas) {
			if (EqualsNoCase(a.name, arenaName)) {
				arena = &a;
				break;
			}
		}
		if (arena == nullptr) {
			fail("Arena '" + arenaName + "' is not a Name in " + ArenasFile + " (or that row was skipped).");
			continue;
		}
		const std::string who = "arena '" + arena->name + "', spot '" + spot.name + "': ";
		if (spot.name.empty()) {
			fail("arena '" + arena->name + "': the Spot cell is empty.");
			continue;
		}
		if (std::any_of(arena->spots.begin(), arena->spots.end(), [&](const ArenaSpotDef& o) { return EqualsNoCase(o.name, spot.name); })) {
			fail(who + "another spot of this arena has that name.");
			continue;
		}
		const int tilesW = arena->width * ff::kGridTiles, tilesH = arena->height * ff::kGridTiles;
		if (!ParseInt(table.Cell(row, cX), 0, tilesW - 1, &spot.x) || !ParseInt(table.Cell(row, cY), 0, tilesH - 1, &spot.y)) {
			fail(who + "X '" + table.Cell(row, cX) + "' and Y '" + table.Cell(row, cY) + "' must be whole tiles inside the " + std::to_string(tilesW) + " x " + std::to_string(tilesH) +
			     " interior (0 to " + std::to_string(tilesW - 1) + " and 0 to " + std::to_string(tilesH - 1) + ", counted from its top-left corner, the ring not counted).");
			continue;
		}
		if (arena->offsetX < 0 || arena->offsetY < 0) {
			fail(who + "levels.txt gives no OffsetX / OffsetY for the arena's level, so the spot has no position.");
			continue;
		}
		spot.monster = table.Cell(row, cMonster);
		spot.object = table.Cell(row, cObject);
		if (!spot.monster.empty() && !spot.object.empty()) {
			fail(who + "Monster and Object are both set; a spot holds one of them.");
			continue;
		}
		if (!spot.monster.empty()) {
			const bool known = std::any_of(bosses.begin(), bosses.end(), [&](const BossDef& b) { return b.name == spot.monster; }) ||
			                   (names.haveSuperUniques && ContainsNoCase(names.superUniques, spot.monster)) || (names.haveMonsters && ContainsNoCase(names.monsters, spot.monster));
			const bool unchecked = !names.haveSuperUniques && !names.haveMonsters;
			if (!known && !unchecked) {
				fail(who + "Monster '" + spot.monster + "' is not an entry in bosses.txt, a superuniques.txt row or a monstats.txt Id.");
				continue;
			}
		}
		if (!spot.object.empty() && !objects.empty()) {
			int rowNumber = 0;
			if (!ContainsNoCase(objects, spot.object) && !(ParseInt(spot.object, 0, 100000, &rowNumber) && rowNumber < (objectRows >= 0 ? objectRows : static_cast<int>(objects.size())))) {
				fail(who + "Object '" + spot.object + "' is not a Class or Name in objects.txt, nor a row number.");
				continue;
			}
		}
		const int interiorX = arena->offsetX + ff::kRingCells * ff::kGridTiles, interiorY = arena->offsetY + ff::kRingCells * ff::kGridTiles;
		spot.tileX = interiorX + spot.x;
		spot.tileY = interiorY + spot.y;
		spot.subX = spot.tileX * 5 + 2;
		spot.subY = spot.tileY * 5 + 2;
		spot.roomX = interiorX + spot.x / ff::kGridTiles * ff::kGridTiles;
		spot.roomY = interiorY + spot.y / ff::kGridTiles * ff::kGridTiles;
		spot.roomW = spot.roomH = ff::kGridTiles;
		arena->spots.push_back(std::move(spot));
	}
}

auto FindArenaSpot(const std::vector<ArenaDef>& arenas, int level, std::string_view name, const ArenaDef** arena) -> const ArenaSpotDef* {
	for (const ArenaDef& a : arenas) {
		if (a.level != level) {
			continue;
		}
		for (const ArenaSpotDef& s : a.spots) {
			if (EqualsNoCase(s.name, name)) {
				if (arena != nullptr) {
					*arena = &a;
				}
				return &s;
			}
		}
	}
	return nullptr;
}

auto IsMazeSlotName(std::string_view slot) -> bool {
	return cartographer::maze::findMazeTilesetBySlot(slot) != nullptr;
}

auto HasMazeSlot(const std::vector<Slot>& slots) -> bool {
	for (const cartographer::maze::MazeTileset& t : cartographer::maze::MazeTilesets) {
		if (SlotLevel(slots, t.slot) > 0) {
			return true;
		}
	}
	return false;
}

auto MazeSlotLevelName(std::string_view slot) -> std::string {
	const cartographer::maze::MazeTileset* row = cartographer::maze::findMazeTilesetBySlot(slot);
	return row != nullptr ? std::string(row->levelName) : std::string();
}

auto IsOutdoorSlotName(std::string_view slot) -> bool {
	return cartographer::outdoor::findOutdoorTilesetBySlot(slot) != nullptr;
}

auto HasOutdoorSlot(const std::vector<Slot>& slots) -> bool {
	for (const cartographer::outdoor::OutdoorTileset& t : cartographer::outdoor::OutdoorTilesets) {
		if (SlotLevel(slots, t.slot) > 0) {
			return true;
		}
	}
	return false;
}

auto OutdoorSlotLevelName(std::string_view slot) -> std::string {
	const cartographer::outdoor::OutdoorTileset* row = cartographer::outdoor::findOutdoorTilesetBySlot(slot);
	return row != nullptr ? std::string(row->levelName) : std::string();
}

auto OutdoorSlotRefusal(const Slot& slot) -> std::string {
	const std::string id = std::to_string(slot.level);
	if (slot.level <= LastOriginalLevel) {
		return "the " + slot.name + " slot level " + id + " is a vanilla level (the slot must be a level the installer added, above " + std::to_string(LastOriginalLevel) + ")";
	}
	if (slot.act != 4) {
		return "the " + slot.name + " slot level " + id + " is not read as Act 5 in levels.txt (Act is " + (slot.act < 0 ? std::string("unknown") : std::to_string(slot.act)) +
		       ", Act 5 is 4)";
	}
	return {};
}

auto OutdoorLevelType(std::string_view tileset) -> int {
	const cartographer::outdoor::OutdoorTileset* row = cartographer::outdoor::findOutdoorTileset(tileset);
	return row != nullptr ? row->levelType : -1;
}

auto OutdoorSlotProblem(const MapDef& map, const std::vector<Slot>& slots) -> std::string {
	const int want = OutdoorLevelType(map.tileset);
	if (want < 0) {
		return {};
	}
	const std::string slotName = MapSlotName(map);
	for (const Slot& slot : slots) {
		if (!EqualsNoCase(slot.name, slotName)) {
			continue;
		}
		if (slot.drlgType >= 0 && slot.drlgType != OutdoorDrlgType) {
			return "the " + slotName + " slot level " + std::to_string(slot.level) + " has DrlgType " + std::to_string(slot.drlgType) +
			       " in levels.txt, but an outdoor map needs " + std::to_string(OutdoorDrlgType) + ", so the map '" + map.name + "' is refused.";
		}
		if (slot.levelType >= 0 && slot.levelType != want) {
			return "the " + slotName + " slot level " + std::to_string(slot.level) + " has LevelType " + std::to_string(slot.levelType) +
			       " in levels.txt, but a " + map.tileset + " map needs " + std::to_string(want) + ", so the map '" + map.name +
			       "' is refused. One outdoor slot serves one tileset.";
		}
		return {};
	}
	return {};
}

auto MapIsOutdoor(const MapDef& map) -> bool {
	return OutdoorLevelType(map.tileset) >= 0;
}

auto MapSlotName(const MapDef& map) -> const char* {
	if (const cartographer::maze::MazeTileset* maze = cartographer::maze::findMazeTileset(map.tileset)) {
		return maze->slot;
	}
	const cartographer::outdoor::OutdoorTileset* row = cartographer::outdoor::findOutdoorTileset(map.tileset);
	return row != nullptr ? row->slot : MazeSlot;
}

auto OutdoorOpenConflict(const MapDef& map, std::string_view pendingTileset) -> std::string {
	if (!MapIsOutdoor(map) || pendingTileset.empty() || EqualsNoCase(pendingTileset, map.tileset)) {
		return {};
	}
	return "Cartographer: a " + std::string(pendingTileset) + " map is already open and not entered yet, so " + map.name + " (" + map.tileset +
	       ") cannot be opened in this game. Leave the game and start a new one to open it.";
}

auto MazeOpenConflict(const MapDef& map, std::string_view pendingTileset) -> std::string {
	if (MapIsOutdoor(map) || pendingTileset.empty() || EqualsNoCase(pendingTileset, map.tileset)) {
		return {};
	}
	return "Cartographer: a " + std::string(pendingTileset) + " map is already open and not entered yet, so " + map.name + " (" + map.tileset +
	       ") cannot be opened in this game. Leave the game and start a new one to open it.";
}

auto SlotLevel(const std::vector<Slot>& slots, std::string_view slot) -> int {
	for (const Slot& s : slots) {
		if (EqualsNoCase(s.name, slot)) {
			return s.level;
		}
	}
	return -1;
}

auto FindMap(const std::vector<MapDef>& maps, std::string_view name) -> const MapDef* {
	for (const MapDef& m : maps) {
		if (EqualsNoCase(m.name, name)) {
			return &m;
		}
	}
	return nullptr;
}

auto FindMapByItem(const std::vector<MapDef>& maps, std::string_view itemCode) -> const MapDef* {
	for (const MapDef& m : maps) {
		if (!m.item.empty() && EqualsNoCase(m.item, itemCode)) {
			return &m;
		}
	}
	return nullptr;
}

auto FindSkippedByItem(const std::vector<SkippedMap>& skipped, std::string_view itemCode) -> const SkippedMap* {
	for (const SkippedMap& s : skipped) {
		if (!s.item.empty() && EqualsNoCase(s.item, itemCode)) {
			return &s;
		}
	}
	return nullptr;
}

auto SkippedMapText(const SkippedMap& skipped) -> std::string {
	return "Map " + (skipped.name.empty() ? skipped.item : skipped.name) + " is not set up: maps.txt row " + std::to_string(skipped.line) + " was skipped (see cartographer-report.txt).";
}

auto SkippedMapLog(const SkippedMap& skipped) -> std::string {
	return "the item '" + skipped.item + "' opens nothing: its maps.txt row " + std::to_string(skipped.line) + (skipped.name.empty() ? std::string() : " ('" + skipped.name + "')") +
	       " was skipped at load: " + skipped.reason;
}

auto PortalOpened(int32_t nativeResult, int32_t countBefore, int32_t countAfter) -> bool {
	return nativeResult != 0 && countAfter > countBefore;
}

auto CheckGates(const MapDef& map, const GateState& state) -> Gate {
	if (state.areaId != state.townId) {
		return Gate::NotInTown;
	}
	if (state.difficulty != Hell) {
		return Gate::Difficulty;
	}
	if (state.charLevel < map.minCharLevel) {
		return Gate::CharLevel;
	}
	if (state.openings > 0) {
		return Gate::AlreadyOpen;
	}
	return state.spotFree ? Gate::Open : Gate::NoSpot;
}

auto RefusalText(Gate gate, const MapDef& map, const GateState& state) -> std::string {
	const std::string who = "Cartographer: " + map.name + " ";
	switch (gate) {
	case Gate::NotInTown: return who + "can only be opened in town (Harrogath).";
	case Gate::Difficulty: return who + "can only be opened in Hell.";
	case Gate::CharLevel: return who + "needs character level " + std::to_string(map.minCharLevel) + " (you are " + std::to_string(state.charLevel) + ").";
	case Gate::AlreadyOpen: return who + "cannot be opened: a map has already been opened in this game.";
	case Gate::NoSpot: return who + "needs a free spot for the portal: step aside and try again.";
	case Gate::Open: break;
	}
	return who + "is open.";
}

}  // namespace carto

// SPDX-License-Identifier: GPL-3.0-or-later
// Shared production map study operations and legacy argument adapter.
#define SDL_MAIN_HANDLED
#include "PowerOfTwo.h"
#include "Map.h"
#include "TerrainGroupTable.h"
#include "TerrainBuiltins.h"
#include <SDL3/SDL_main.h>
#include "MapReport.h"
#include "Material.h"
#include <array>
#include "TerrainPresentation.h"
#include "Game.h"
#include "GenerationService.h"
#include "GenerationWorld.h"
#include "StartDiagnostics.h"
#include "FairnessModel.h"
#include "GeneratorRegistry.h"
#include "GlobalContainer.h"
#include "FileManager.h"
#include "BuildingArtwork.h"
#include "IntBuildingType.h"
#include "MapGenerator.h"
#include "Race.h"
#include "Unit.h"
#include "Contact.h"
#include "FertilityField.h"
#include "Grid.h"
#include "Room.h"
#include "StartQuality.h"
#include "Utilities.h"
#include <BinaryStream.h>
#include <GzipUtil.h>
#include <StreamBackend.h>
#include <TextStream.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <queue>
#include <string>
#include <vector>

#include "Headless.h"
#include "Team.h"
#include "Building.h"

namespace
{
// Every candidate roll the lobby's best-of-N would have tried, in order, so an
// offline study can read the best-of-k curve for any k without regenerating.
std::string candidateRollsJson(const std::vector<GenerationService::CandidateRoll> &rolls)
{
	std::ostringstream out;
	out << '[';
	for (std::size_t i = 0; i < rolls.size(); ++i)
	{
		if (i) out << ',';
		out << "{\"seed\":" << rolls[i].seed << ",\"generated\":"
			<< (rolls[i].generated ? "true" : "false") << ",\"score\":" << rolls[i].score
			<< ",\"seconds\":" << rolls[i].seconds << '}';
	}
	out << ']';
	return out.str();
}
// What each layer of map measurement costs, for `--report timing`: every stage is run several
// times on the same finished map and the median kept, so one slow scheduling hiccup does not
// become the answer. Generation is timed from an empty Game, as a lobby candidate roll pays it.
std::string metricTimingJson(Game &game, const GenerationRequest &descriptor,
							 const GenerationResult &result)
{
	using Clock = std::chrono::steady_clock;
	constexpr int kRepeats = 5;
	const auto median = [](std::vector<double> values)
	{
		std::sort(values.begin(), values.end());
		return values[values.size() / 2];
	};
	const auto milliseconds = [](Clock::time_point since)
	{ return std::chrono::duration<double, std::milli>(Clock::now() - since).count(); };
	const auto timed = [&](const std::function<void()> &work)
	{
		std::vector<double> samples;
		for (int i = 0; i < kRepeats; ++i)
		{
			const auto start = Clock::now();
			work();
			samples.push_back(milliseconds(start));
		}
		return median(samples);
	};
	const int teams = descriptor.nbTeams;
	const double generation = timed([&] { Game fresh(nullptr); GenerationService().generate(fresh, descriptor, false); });
	// The same roll with the clock around generate() alone, as GenerationService::bestSeed times
	// a candidate: the difference is building and tearing down the Game it fills.
	std::vector<double> generateOnly;
	timed([&]
	{
		Game fresh(nullptr);
		const auto start = Clock::now();
		GenerationService().generate(fresh, descriptor, false);
		generateOnly.push_back(milliseconds(start));
	});
	const double withTelemetry = timed([&] { Game fresh(nullptr); GenerationService().generate(fresh, descriptor, true); });
	GenerationWorld world(game);
	const double score = timed([&] { MapGeneration::scoreStarts(world, teams); });
	// The fitted model alone takes microseconds; evaluate it many times and divide.
	const auto quality = MapGeneration::scoreStarts(world, teams);
	constexpr int kModelLoops = 2000;
	const double model = timed([&]
	{
		std::vector<double> fitness(quality.colonies.size());
		for (int loop = 0; loop < kModelLoops; ++loop)
		{
			for (std::size_t i = 0; i < fitness.size(); ++i)
				fitness[i] = MapGeneration::startFitness(quality.colonies, i);
			MapGeneration::mapFairness(MapGeneration::winProbabilities(fitness));
		}
	}) / kModelLoops;
	const double diagnostics = timed([&] { MapGeneration::diagnoseStarts(world, teams); });
	std::vector<MapReportTimings> reports(kRepeats);
	std::vector<double> totals;
	for (auto &report : reports)
	{
		const auto start = Clock::now();
		describeMap(game, &descriptor, &result, &report);
		totals.push_back(milliseconds(start));
	}
	const auto stage = [&](double MapReportTimings::*field)
	{
		std::vector<double> values;
		for (const auto &report : reports)
			values.push_back(report.*field * 1000.0);
		return median(values);
	};
	std::ostringstream out;
	out << "\"timing\":{\"repetitions\":" << kRepeats << ",\"tiles\":" << game.map.getW() * game.map.getH()
		<< ",\"generation_ms\":" << generation << ",\"generate_call_ms\":" << median(generateOnly)
		<< ",\"generation_with_telemetry_ms\":" << withTelemetry
		<< ",\"score_starts_ms\":" << score << ",\"fairness_model_ms\":" << model
		<< ",\"diagnostics_ms\":" << diagnostics << ",\"report_ms\":" << median(totals)
		<< ",\"report_stages_ms\":{\"tile_scan\":" << stage(&MapReportTimings::tileScan)
		<< ",\"resource_patches\":" << stage(&MapReportTimings::resourcePatches)
		<< ",\"space\":" << stage(&MapReportTimings::space)
		<< ",\"start_quality\":" << stage(&MapReportTimings::startQuality)
		<< ",\"movement_walking\":" << stage(&MapReportTimings::walking)
		<< ",\"movement_swimming\":" << stage(&MapReportTimings::swimming)
		<< ",\"movement_clearing\":" << stage(&MapReportTimings::clearing)
		<< ",\"serialise\":" << stage(&MapReportTimings::serialise) << "}},";
	return out.str();
}
// Start diagnostics, emitted only for `--report diagnostics`: measurements of each colony's
// start that the fairness model does not use, for diagnosing play (StartDiagnostics.h).
std::string diagnosticsJson(Game &game, int nbTeams, bool wanted)
{
	if (!wanted)
		return "";
	GenerationWorld world(game);
	const auto report = MapGeneration::diagnoseStarts(world, nbTeams);
	std::ostringstream out;
	out << "\"start_diagnostics\":{\"measured\":" << (report.measured ? "true" : "false")
		<< ",\"colonies\":[";
	for (std::size_t i = 0; i < report.colonies.size(); ++i)
	{
		const auto &c = report.colonies[i];
		if (i) out << ',';
		out << "{\"start\":" << i << ",\"renewable_wheat\":" << c.renewableFood
			<< ",\"wheat_throughput\":" << c.wheatThroughput
			<< ",\"wood_throughput\":" << c.woodThroughput
			<< ",\"stone_throughput\":" << c.stoneThroughput
			<< ",\"fruit_throughput\":" << c.fruitThroughput
			<< ",\"inn_next_to_wheat_distance\":" << c.innNextToWheatDistance
			<< ",\"inn_next_to_wheat_sites\":" << c.innNextToWheatSites
			<< ",\"second_swarm_sites\":" << c.secondSwarmSites
			<< ",\"encroaching_wood\":" << c.encroachingWood
			<< ",\"threatened_build_sites\":" << c.threatenedBuildSites
			<< ",\"contested_wheat_distance\":" << c.contestedWheatDistance
			<< ",\"choke_width\":" << c.chokeWidth << '}';
	}
	out << "]},";
	return out.str();
}
constexpr std::uint64_t kFnvOffset = 14695981039346656037ULL;
std::uint64_t fnv(std::uint64_t hash, std::uint64_t value)
{
	hash ^= value;
	return hash * 1099511628211ULL;
}
std::uint64_t fnvBytes(const std::string &bytes)
{
	std::uint64_t hash = kFnvOffset;
	for (unsigned char c : bytes)
		hash = fnv(hash, c);
	return hash;
}

// A playable map file's bytes, saved the way CustomGameScreen::generateMap() saves the lobby's
// generated map.
std::string saveMapBytes(Game &game, const std::string &name)
{
	auto *backend = new GAGCore::MemoryStreamBackend();
	GAGCore::BinaryOutputStream stream(backend); // owns the backend
	game.save(&stream, true, name);
	stream.flush();
	backend->seekFromEnd(0);
	return std::string(backend->getBuffer(), backend->getPosition());
}

// The same save as named text fields, for diffing two saves of one map. A text stream cannot
// seek, so the header Game::save rewrites once the map offset is known is appended a second time.
std::string saveMapText(Game &game, const std::string &name)
{
	auto *backend = new GAGCore::MemoryStreamBackend();
	GAGCore::TextOutputStream stream(backend); // owns the backend
	game.save(&stream, true, name);
	stream.flush();
	backend->seekFromEnd(0);
	return std::string(backend->getBuffer(), backend->getPosition());
}

bool loadMapBytes(Game &game, const std::string &bytes)
{
	// The backend's constructor copies the bytes in by writing them, which leaves it at the end.
	auto *backend = new GAGCore::MemoryStreamBackend(bytes.data(), bytes.size());
	backend->seekFromStart(0);
	GAGCore::BinaryInputStream stream(backend); // owns the backend
	return game.load(&stream);
}

// Everything on the map that belongs to no colony.
std::uint64_t worldHash(const Game &game)
{
	std::uint64_t hash = kFnvOffset;
	for (std::size_t index=0; index<game.map.cellCount(); ++index)
	{
        const auto tile=game.map.getTile(index);
		hash = fnv(hash, game.map.vertexTerrainAt(index));
		hash = fnv(hash, tile.resource.getUint64());
		for (const auto stock : game.map.materialStocksAt(index))
			hash = fnv(hash, stock);
		hash = fnv(hash, tile.fertility);
		hash = fnv(hash, tile.canResourcesGrow);
	}
	return hash;
}

// One colony described without its team number: its start and every object it owns, with that
// object's state. Equal signatures mean the same colony, whichever team it plays as.
std::uint64_t colonySignature(const Game &game, int team)
{
	const Team *colony = game.teams[team];
	std::uint64_t hash = kFnvOffset;
	for (std::int64_t v : {std::int64_t(colony->startPosX), std::int64_t(colony->startPosY),
						   std::int64_t(colony->startPosSet)})
		hash = fnv(hash, std::uint64_t(v));
	for (const Unit *u : colony->liveUnits.entries())
			for (std::int64_t v :
				 {std::int64_t(Unit::GIDtoID(u->gid)), std::int64_t(Unit::GIDtoID(u->gid)), std::int64_t(u->typeNum),
				  std::int64_t(u->posX), std::int64_t(u->posY), std::int64_t(u->hp),
				  std::int64_t(u->hungry), std::int64_t(u->direction)})
				hash = fnv(hash, std::uint64_t(v));
	for (const Building *b : colony->liveBuildings.entries())
			for (std::int64_t v : {std::int64_t(Building::GIDtoID(b->gid)), std::int64_t(Building::GIDtoID(b->gid)),
								   std::int64_t(b->typeNum), std::int64_t(b->posX),
								   std::int64_t(b->posY), std::int64_t(b->hp)})
				hash = fnv(hash, std::uint64_t(v));
	for (unsigned r = 0; r < MaterialSlotCount; ++r)
		hash = fnv(hash, colony->teamMaterials[r]);
	return hash;
}

// Every unit or building a tile names must be the one that team keeps under that id, and every
// team must answer to its own index.
bool mapReferencesConsistent(const Game &game)
{
	const auto &map = game.map;
	const int teams = game.mapHeader.getNumberOfTeams();
	for (int y = 0; y < map.getH(); ++y)
		for (int x = 0; x < map.getW(); ++x)
		{
			for (Uint16 gid : {map.getGroundUnit(x, y), map.getAirUnit(x, y)})
			{
				if (gid == NOGUID)
					continue;
				const int t = Unit::GIDtoTeam(gid);
				const Unit *u = t < teams ? game.teams[t]->myUnits[Unit::GIDtoID(gid)] : nullptr;
				if (!u || u->gid != gid || u->posX != x || u->posY != y)
					return false;
			}
			const Uint16 gbid = map.getBuilding(x, y);
			if (gbid == NOGBID)
				continue;
			const int t = Building::GIDtoTeam(gbid);
			const Building *b =
				t < teams ? game.teams[t]->myBuildings[Building::GIDtoID(gbid)] : nullptr;
			if (!b || b->gid != gbid)
				return false;
		}
	for (int t = 0; t < teams; ++t)
		if (game.teams[t]->teamNumber != t || game.teams[t]->me != Team::teamNumberToMask(t))
			return false;
	return true;
}

// Relabels colonies so the colony that was team t becomes team (t + shift) mod N, without
// touching terrain or any colony object's state: only the team number each one answers to
// changes. That lets a fairness tournament rotate colony-to-start assignments on one generated
// map, separating the start position from the team index the engine processes it under.
//
// A team slot keeps what belongs to the seat rather than the colony (colour, controller
// bookkeeping), so a rotated map looks like any other. This only runs on a map freshly loaded at
// tick 0 that is saved straight afterwards; runtime caches a map file does not carry (gradients,
// explored areas, clearing claims) are never simulated from and are left alone.
void shiftTeams(Game &game, int shift)
{
	const int n = game.mapHeader.getNumberOfTeams();
	assert(n > 0 && n < 32 && game.stepCounter == 0 && game.gameHeader.getNumberOfPlayers() == 0);
	shift = ((shift % n) + n) % n;
	auto to = [n, shift](int t) { return (t + shift) % n; };
	const Uint32 low = (Uint32(1) << n) - 1;
	auto mask = [&](Uint32 bits)
	{
		Uint32 out = bits & ~low;
		for (int t = 0; t < n; ++t)
			if (bits & (Uint32(1) << t))
				out |= Uint32(1) << to(t);
		return out;
	};
	auto unitGid = [&](Uint16 gid)
	{
		return gid == NOGUID ? gid
							 : Uint16(Unit::GIDfrom(Unit::GIDtoID(gid), to(Unit::GIDtoTeam(gid))));
	};
	auto buildingGid = [&](Uint16 gid)
	{
		return gid == NOGBID ? gid
							 : Uint16(Building::GIDfrom(Building::GIDtoID(gid),
														to(Building::GIDtoTeam(gid))));
	};
	struct Seat
	{
		BaseTeam::TeamType type;
		Sint32 numberOfPlayer;
		GAGCore::Color color;
		Uint32 playersMask;
	};
	std::vector<Seat> seats;
	const std::vector<Team *> colonies(game.teams, game.teams + n);
	for (const Team *team : colonies)
		seats.push_back({team->type, team->numberOfPlayer, team->color, team->playersMask});
	for (int t = 0; t < n; ++t)
		game.teams[to(t)] = colonies[t];
	for (int t = 0; t < n; ++t)
	{
		Team &team = *game.teams[t];
		team.teamNumber = t;
		team.type = seats[t].type;
		team.numberOfPlayer = seats[t].numberOfPlayer;
		team.color = seats[t].color;
		team.playersMask = seats[t].playersMask;
		for (Uint32 *bits : {&team.me, &team.allies, &team.enemies, &team.sharedVisionExchange,
							 &team.sharedVisionFood, &team.sharedVisionOther})
			*bits = mask(*bits);
		for (Unit *unit : team.liveUnits.entries())
				unit->gid = unitGid(unit->gid);
		for (Building *building : team.liveBuildings.entries())
			{
				building->gid = buildingGid(building->gid);
				building->seenByMask = mask(building->seenByMask);
			}
	}
	for (size_t index = 0; index < game.map.cellCount(); ++index)
	{
		auto tile = game.map.getTile(index);
		tile.building = buildingGid(tile.building);
		tile.groundUnit = unitGid(tile.groundUnit);
		tile.airUnit = unitGid(tile.airUnit);
		tile.forbidden = mask(tile.forbidden);
		tile.guardArea = mask(tile.guardArea);
		tile.clearArea = mask(tile.clearArea);
		tile.farmArea = mask(tile.farmArea);
		game.map.replaceTile(index, tile);
	}
	for (auto &bits : game.map.mapDiscovered)
		bits = mask(bits);
	game.map.markDiscoveryChanged();
}

// Writes <prefix>-r<k>.map for k = 0..rotations-1, where colony t (the generator's team t, which
// the START and COLONY lines describe) plays as team (t + k) mod N. Each rotation is checked from
// its saved bytes, and going all the way round must reproduce rotation 0 byte for byte.
int saveRotatedMaps(Game &game, const GenerationResult &result, const GenerationRequest &request,
					const std::string &prefix, const std::string &name, int rotations)
{
	if (!result)
		return 4;
	const int n = game.mapHeader.getNumberOfTeams();
	if (n < 1 || n >= 32 || rotations < 1 || rotations > n)
		return 2;
	std::printf("REQUEST,%s,%u,%u,%d,%d,%d,%d\n", result.generatorId.c_str(), result.revision,
				result.seed, request.wDec, request.hDec, request.nbTeams, request.nbWorkers);
	for (const auto &option : request.options)
		std::printf("OPTION,%s,%d\n", option.first.c_str(), option.second);
	for (int t = 0; t < n; ++t)
		std::printf("START,%d,%d,%d\n", t, game.teams[t]->startPosX, game.teams[t]->startPosY);

	// No players: a headless driver assigns every colony's controller when it launches the map.
	GameHeader header;
	header.setRandomSeed(result.seed);
	game.setGameHeader(header);
	auto label = [&](int k) { return name + "-r" + std::to_string(k); };
	const std::string generated = saveMapBytes(game, label(0));

	Game canonical(nullptr);
	if (!loadMapBytes(canonical, generated))
		return 5;
	const auto loadedOffset = canonical.mapHeader.getMapOffset();
	std::string first = saveMapBytes(canonical, label(0));
	// Loading a fresh map can initialize building call lists, changing the size of
	// the team data before the map. Game::save hashes the old header offset before
	// patching it, so prime the new offset before checking canonical saved bytes.
	// Do not reload here: the following check must still detect loader mutations.
	if (canonical.mapHeader.getMapOffset() != loadedOffset)
		first = saveMapBytes(canonical, label(0));
	// Fresh generation may differ from its loaded form in initialized building
	// call lists and in the header SHA1 (the first save hashes map offset 0).
	// Games start from the file, so rotations use the loaded form; subsequent
	// reloads must preserve its canonical bytes without any further normalization.
	const bool stable = first == generated;
	bool idempotent = false;
	{
		Game again(nullptr);
		idempotent = loadMapBytes(again, first) && saveMapBytes(again, label(0)) == first;
	}
	// GLOB2_STUDY_EXPLAIN=<prefix> writes both saves as named fields, to see where they differ.
	if (const char *explain = std::getenv("GLOB2_STUDY_EXPLAIN"))
	{
		std::ofstream(std::string(explain) + "-generated.map", std::ios::binary) << generated;
		std::ofstream(std::string(explain) + "-reloaded.map", std::ios::binary) << first;
		std::ofstream(std::string(explain) + "-generated.txt") << saveMapText(game, label(0));
		std::ofstream(std::string(explain) + "-reloaded.txt") << saveMapText(canonical, label(0));
	}
	const std::uint64_t world = worldHash(canonical);
	std::vector<std::uint64_t> colonies;
	for (int t = 0; t < n; ++t)
		colonies.push_back(colonySignature(canonical, t));
	bool consistent = mapReferencesConsistent(canonical), placed = true, roundTrip = false;

	auto write = [&](int k, const std::string &bytes)
	{
		const std::string path = glob2GzipWritePath(prefix + "-r" + std::to_string(k) + ".map");
		if (!GAGCore::writeGzipAtomicToPath(path, bytes))
			return false;
		std::printf("MAPFILE,%d,%s,%zu,%llu\n", k, path.c_str(), bytes.size(),
					(unsigned long long)fnvBytes(bytes));
		return true;
	};
	if (!write(0, first))
		return 3;
	std::string previous = first;
	for (int k = 1; k <= n; ++k)
	{
		Game shifted(nullptr);
		if (!loadMapBytes(shifted, previous))
			return 5;
		shiftTeams(shifted, 1);
		const std::string rotationName = label(k % n);
		// Crossing r9/r10 (or returning from r10/r11 to r0) changes the header
		// length. Game::save hashes its initial header before patching the new map
		// offset, just as on the first generated save above. Prime that offset
		// when the label length changes, then compare canonical saved bytes.
		// This is study-artifact normalization; no game state or save format changes.
		if (rotationName.size() != label((k - 1) % n).size())
			(void)saveMapBytes(shifted, rotationName);
		const std::string bytes = saveMapBytes(shifted, rotationName);
		Game check(nullptr);
		if (!loadMapBytes(check, bytes))
			return 5;
		consistent = consistent && mapReferencesConsistent(check);
		placed = placed && worldHash(check) == world;
		for (int t = 0; t < n; ++t)
			placed = placed && colonySignature(check, (t + k) % n) == colonies[t];
		if (k == n)
			roundTrip = bytes == first;
		else if (k < rotations && !write(k, bytes))
			return 3;
		previous = bytes;
	}
	std::printf("ROTATIONS,%d,%d,%d,%d,%d,%d,%d\n", n, rotations, int(stable), int(consistent),
				int(placed), int(roundTrip), int(idempotent));
	return consistent && placed && roundTrip && idempotent ? 0 : 6;
}
} // namespace
// Writes one of the study's overlays (see the dump option) as "w h" then a row of integers per line.
static bool writeOverlay(Game &game, int teams, const std::string &kind, const std::string &path)
{
	using namespace MapGeneration;
	const Map &map = game.map;
	const Torus t(map);
	std::vector<int> value(size_t(t.size()), 0);
	if (kind == "growth")
	{
		const Fertility::Field field = Fertility::forMap(map, false);
		for (int i = 0; i < t.size(); ++i)
			value[i] = int(std::min<std::uint32_t>(255, field.at(t.remainderX(i), i / t.w) * 255 / 8000));
	}
	else if (kind == "sites")
	{
		const std::vector<unsigned char> anchors = buildAnchors(t, buildableTiles(map));
		for (int i = 0; i < t.size(); ++i)
			value[i] = anchors[i];
	}
	else if (kind == "chop" || kind == "owner")
	{
		const auto units = unitTilesByTeam(map, teams);
		std::vector<int> best(size_t(t.size()), -1), owner(size_t(t.size()), -1);
		for (int team = 0; team < teams; ++team)
		{
			const std::vector<int> cost = costsFrom(map, t, units[team], StepCosts::chopping(4));
			for (int i = 0; i < t.size(); ++i)
				if (cost[i] >= 0 && (best[i] < 0 || cost[i] < best[i]))
				{
					best[i] = cost[i];
					owner[i] = team;
				}
		}
		value = kind == "chop" ? best : owner;
	}
	else
		return false;
	FILE *f = std::fopen(path.c_str(), "w");
	if (!f)
		return false;
	std::fprintf(f, "%d %d\n", t.w, t.h);
	for (int y = 0; y < t.h; ++y)
	{
		for (int x = 0; x < t.w; ++x)
			std::fprintf(f, "%d ", value[size_t(y) * t.w + x]);
		std::fprintf(f, "\n");
	}
	std::fclose(f);
	return true;
}

int runMapStudy(int argc, char **argv)
{
	if (argc == 2 && std::string(argv[1]) == "--catalog")
	{
		using D = GenerationRequest;
		std::puts("[");
		const auto methods = GeneratorRegistry::active().methods();
		for (int m : methods)
		{
			const int method = m;
			std::printf("{\"method\":%d,\"id\":\"%s\",\"revision\":%u,\"editorOnly\":%s,"
						"\"nameKey\":%s,\"api_version\":%u,\"package_hash\":%s,\"controls\":[",
						m, GeneratorRegistry::active().at(m).id,
						GeneratorRegistry::active().at(m).revision,
						GeneratorRegistry::active().at(m).editorOnly ? "true" : "false",
						Headless::quote(D::methodName(method)).c_str(), GeneratorRegistry::active().at(m).apiVersion, Headless::quote(GeneratorRegistry::active().at(m).packageHash).c_str());
			auto controls = D::sharedControls();
			const auto &specific = D::controls(method);
			controls.insert(controls.end(), specific.begin(), specific.end());
			for (size_t i = 0; i < controls.size(); ++i)
			{
				const auto &c = controls[i];
				std::printf(
					"%s{\"id\":\"%s\",\"label\":%s,\"kind\":\"%s\",\"min\":%d,\"max\":%d,"
					"\"step\":%d,\"default\":%d,"
					"\"group\":%d,\"powerOfTwo\":%s,\"values\":[",
					i ? "," : "", c.id.c_str(), Headless::quote(c.label).c_str(),
					c.isToggle() ? "toggle" : c.isChoice() ? "choice" : "range",
					c.minimum, c.maximum, c.step, c.defaultValue, int(c.group),
					c.powerOfTwo ? "true" : "false");
				const auto domain = c.values();
				for (size_t j = 0; j < domain.size(); ++j)
					std::printf("%s%d", j ? "," : "", domain[j]);
				std::printf("]");
				std::printf(",\"searchValues\":[");
				const auto search = c.searchValues();
				for (size_t j = 0; j < search.size(); ++j)
					std::printf("%s%d", j ? "," : "", search[j]);
				std::printf("]");
				if (c.isChoice())
				{
					std::printf(",\"labels\":[");
					for (size_t j = 0; j < domain.size(); ++j)
						std::printf("%s%s", j ? "," : "", Headless::quote(c.valueLabel(domain[j])).c_str());
					std::printf("]");
				}
				std::printf("}");
			}
			std::printf("],\"tags\":[");
			const auto &tags = GeneratorRegistry::active().at(m).tags;
			for (size_t i = 0; i < tags.size(); ++i)
				std::printf("%s%s", i ? "," : "", Headless::quote(tags[i]).c_str());
			std::printf("]}%s\n", m == methods.back() ? "" : ",");
		}
		std::puts("]");
		return 0;
	}
	if (argc < 4)
		return 2; // method, seed, disposable profile, [displayed]
	const int method = std::atoi(argv[1]);
	const unsigned seed = std::strtoul(argv[2], nullptr, 10);

	SDL_SetMainReady();
	std::string buildingCatalog, buildingArtwork;
	for (int i=4; i<argc; ++i)
		{
        const std::string arg=argv[i];
        if(arg.starts_with("building-catalog=")) buildingCatalog=arg.substr(17);
        if(arg.starts_with("building-artwork=")) buildingArtwork=arg.substr(17);
    }
	GlobalContainer globals(argv[3], buildingCatalog);
	globalContainer = &globals;
	globals.runNoX = true;
    for(int i=4;i<argc;++i)if(std::string(argv[i]).starts_with("data-dir="))globals.fileManager->addDir(std::string(argv[i]).substr(9));
	globals.settings.rememberUnit = false;

	IntBuildingType::init();
	Race::loadDefault();
	Game game(nullptr);
	GenerationRequest descriptor;
	if (!GeneratorRegistry::active().find(method))
		return 2;
	descriptor.setMethodDefaults(method);
	descriptor.seed = seed;
	bool tuning = false;
	bool headroom = false, diagnostics = false, timing = false;
	bool quality = false;
	std::string dump, savePrefix, mapName, overlay, resultPath, resultJson;
	std::ostringstream measurements;
	int candidates = 0, rotations = 1;
	std::vector<std::string> perturbations; // KIND:TEAM:RADIUS, applied before the map is saved
	std::map<std::string, std::string> aliases = {{"smooth", "smoothing"},
												  {"craters", "lake-density"},
												  {"extra", "extra-islands"},
												  {"island", "island-size"},
												  {"beach", "beach-size"},
												  {"w", "width"},
												  {"h", "height"}};
	for (const auto &c : GenerationRequest::controls(method))
		if (c.id == "lake-size" || c.id == "channel-width" || c.id == "bridge-width" ||
			c.id == "river-width")
			aliases["river"] = c.id;
	for (int i = 4; i < argc; ++i)
	{
		std::string arg = argv[i];
		if (arg == "tuning")
			tuning = true;
		else if (arg == "headroom")
			headroom = true;
		else if (arg == "diagnostics")
			diagnostics = true;
		else if (arg == "timing")
			timing = true;
		else if (arg.rfind("perturb=", 0) == 0)
			perturbations.push_back(arg.substr(8));
		else if (arg == "quality")
			quality = true;
		else if (arg == "preset")
		{
		} // All new requests start at registered defaults.
		else
		{
			auto eq = arg.find('=');
			if (eq == std::string::npos)
				return 2;
			std::string id = arg.substr(0, eq);
			// Consumed before GlobalContainer construction, not a numeric generator control.
			if (id == "building-catalog" || id == "building-artwork" || id == "data-dir") continue;
			if (id == "dump" || id == "save" || id == "name" || id == "overlay" || id == "result")
			{
				(id == "dump"   ? dump
				 : id == "save" ? savePrefix
				 : id == "name" ? mapName
								: id == "overlay" ? overlay : resultPath) = arg.substr(eq + 1);
				continue;
			}
			if (id == "candidates" || id == "rotations")
			{
				(id == "candidates" ? candidates : rotations) = std::stoi(arg.substr(eq + 1));
				continue;
			}
			if (aliases.count(id))
				id = aliases[id];
			int value = std::stoi(arg.substr(eq + 1));
			if (id == "width")
				descriptor.wDec = value;
			else if (id == "height")
				descriptor.hDec = value;
			else if (id == "teams")
				descriptor.nbTeams = value;
			else if (id == "workers")
				descriptor.nbWorkers = value;
			else
				descriptor.options[id] = value; // Service validates; never silently clamp studies.
		}
	}
	std::vector<GenerationService::CandidateRoll> candidateRolls;
	if (candidates > 0)
	{
		// The lobby's roll: the best-scoring of `candidates` seeds derived from the root seed
		// (CustomGameScreen::generateMap), so studied maps are the maps players actually get.
		// Every attempt is retained so a sampling study can read what each extra roll bought.
		descriptor.seed = GenerationService().bestSeed(descriptor, seed, candidates, &candidateRolls);
		std::printf("SAMPLED,%u,%u,%d\n", seed, descriptor.seed, candidates);
		for (std::size_t i = 0; i < candidateRolls.size(); ++i)
			std::printf("ROLL,%zu,%u,%d,%.6f,%.6f\n", i, candidateRolls[i].seed,
						candidateRolls[i].generated ? 1 : 0, candidateRolls[i].score,
						candidateRolls[i].seconds);
	}
	const auto start = std::chrono::steady_clock::now();
	const auto result = GenerationService().generate(game, descriptor, !resultPath.empty());
	const bool success = bool(result);
    if(success && !buildingArtwork.empty()) {
        std::ifstream input(buildingArtwork,std::ios::binary|std::ios::ate);
        if(!input || input.tellg()<0 || static_cast<std::size_t>(input.tellg())>BuildingArtwork::MaxBytes) throw std::runtime_error("Cannot read bounded building artwork bundle");
        std::string bytes(static_cast<std::size_t>(input.tellg()),'\0'); input.seekg(0);
        if(!input.read(bytes.data(),bytes.size())) throw std::runtime_error("Cannot read building artwork bundle");
        game.gameHeader.setBuildingArtwork(bytes);
    }
	if (!success)
		std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
	const double seconds =
		std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	// Never analyze a failed/partially generated world. Preserve its full service trace.
	if (!success && !resultPath.empty())
	{
		Headless::writeJson(resultPath,
			"{\"schema_version\":1,\"job_type\":\"generate_map\",\"status\":" +
			Headless::quote(result.error == GenerationError::InvalidRequest ? "invalid_request" : "generation_failed") +
			",\"generator\":" + Headless::quote(result.generatorId) +
			",\"map_seed\":" + std::to_string(seed) + ",\"chosen_seed\":" + std::to_string(result.seed) +
			",\"seconds\":" + std::to_string(seconds) + ",\"diagnostic\":" + Headless::quote(result.diagnostic()) +
			",\"map_report\":" + describeGenerationFailure(descriptor, result) + "}");
		return result.error == GenerationError::InvalidRequest ? 2 : 4;
	}
	// Capture before study scorers, save/reload verification or team rotations mutate caches.
	const std::string mapReport = resultPath.empty() ? "" : describeMap(game, &descriptor, &result);
	const std::string timingJson = timing ? metricTimingJson(game, descriptor, result) : "";
	auto &map = game.map;
	int grass = 0, sand = 0, water = 0, shore = 0, free = 0, fit4 = 0;
	int vertexGrass = 0, vertexSand = 0, vertexWater = 0;
	std::vector<int> materialCounts(map.terrainRegistry().size());
	std::uint64_t hash = 14695981039346656037ULL;
	std::vector<int> footprint(map.getW() * map.getH(), 0);
	std::array<int, MaterialCount> materialSources{};
	for (int y = 0; y < map.getH(); ++y)
		for (int x = 0; x < map.getW(); ++x)
		{
			const auto material = map.terrainTypeAt(x,y);
            // Terrain counts are per vertex; the buckets below are per cell, with
            // mixed cells (shores among them) counted as shore.
            ++materialCounts[map.vertexTerrainAt(x,y)];
            // Classic buckets by group: catalogue types report through materialCounts.
            const auto group = unsigned(material) < TERRAIN_COUNT ? std::optional(terrainGroup(material)) : std::nullopt;
            if (group == TerrainGroup::Grass)
				++grass;
			else if (group == TerrainGroup::Sand)
				++sand;
			else if (group == TerrainGroup::Water)
				++water;
			else if (material == MIXED_TERRAIN)
				++shore;
			if (map.isFreeForBuilding(x, y))
				++free;
			if (map.isFreeForBuilding(x, y, 4, 4))
			{
				++fit4;
				footprint[y * map.getW() + x] = 1;
			}
			const auto sources = map.materialMaskAt(y * map.getW() + x);
			for (unsigned material = 0; material < MaterialCount; ++material)
				if (sources & (MaterialMask(1) << material)) ++materialSources[material];
			switch (map.vertexTerrainAt(x, y))
			{
			case GRASS:
				++vertexGrass;
				break;
			case SAND:
				++vertexSand;
				break;
			case WATER:
				++vertexWater;
				break;
			default:
				break;
			}
			hash ^= map.vertexTerrainAt(x, y);
			hash *= 1099511628211ULL;
			hash ^= map.getResource(x, y).getUint64();
			hash *= 1099511628211ULL;
		}
	std::printf("STUDY,%d,%u,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%.6f,%llu\n", method, seed, success,
				map.getW() * map.getH(), grass, sand, water, shore, free, fit4, vertexGrass, vertexSand,
				vertexWater, seconds, (unsigned long long)hash);
	for (int type = 0; type < int(materialCounts.size()); ++type)
		if (type != GRASS && type != SAND && type != WATER && materialCounts[type])
			std::printf("STUDY_TERRAIN,%s,%d\n", map.terrainPresentation(TerrainType(type)).name,
						materialCounts[type]);
	if (tuning)
	{
		int minLocal = map.getW() * map.getH(), minWheat = 100000, minWood = 100000,
			bestWheat = 100000, bestWood = 100000, viableTeams = 0;
		if (success && method != 0)
			for (int t = 0; t < game.teamsCount(); ++t)
			{
				std::vector<int> dist(map.getW() * map.getH(), -1);
				std::queue<int> q;
				// Seed the flood from actual starting workers, not a guessed base edge.
				for (int y = 0; y < map.getH(); ++y)
					for (int x = 0; x < map.getW(); ++x)
					{
						auto gid = map.getGroundUnit(x, y);
						if (gid != NOGUID && Unit::GIDtoTeam(gid) == t)
						{
							int p = y * map.getW() + x;
							dist[p] = 0;
							q.push(p);
						}
					}
				int local = 0, wheat = 100000, wood = 100000;
				while (!q.empty())
				{
					int p = q.front();
					q.pop();
					int x = powerOfTwoRemainder(p, map.getW()), y = p / map.getW();
					// Expansion space within 24 walking steps of a starting worker.
					if (dist[p] <= 24 && footprint[p])
						++local;
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
						{
							if (dx == 0 && dy == 0)
								continue;
							int nx = map.normalizeX(x + dx), ny = map.normalizeY(y + dy),
								np = ny * map.getW() + nx;
							const auto sources = map.materialMaskAt(np);
							if (sources & materialBit(MaterialId::Food))
								wheat = std::min(wheat, dist[p] + 1);
							if (sources & materialBit(MaterialId::Wood))
								wood = std::min(wood, dist[p] + 1);
							if (dist[np] < 0 && map.isHardSpaceForGroundUnit(nx, ny, false, 0))
							{
								dist[np] = dist[p] + 1;
								q.push(np);
							}
						}
				}
				minLocal = std::min(minLocal, local);
				// minWheat/minWood keep the worst (largest) distance across teams, i.e. the
				// least-served team; bestWheat/bestWood keep the smallest, i.e. the
				// best-served team. worst-minus-best is the per-map fairness spread between
				// colonies that a single aggregate (like the worst case alone) can't show: a
				// map can have a great worst case and still hand one team everything while
				// another gets comparatively little.
				if (t == 0)
				{
					minWheat = bestWheat = wheat;
					minWood = bestWood = wood;
				}
				else
				{
					minWheat = std::max(minWheat, wheat);
					minWood = std::max(minWood, wood);
					bestWheat = std::min(bestWheat, wheat);
					bestWood = std::min(bestWood, wood);
				}
				if (local >= 16 && wheat <= 24 && wood <= 32)
					++viableTeams;
			}
		measurements << ",\"min_local_fit4\":" << minLocal << ",\"worst_wheat_distance\":" << minWheat
			<< ",\"worst_wood_distance\":" << minWood << ",\"viable_teams\":" << viableTeams
			<< ",\"best_wheat_distance\":" << bestWheat << ",\"best_wood_distance\":" << bestWood;
		std::printf("TUNE,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n", minLocal, minWheat, minWood,
					viableTeams, materialSources[materialIndex(MaterialId::Food)], materialSources[materialIndex(MaterialId::Wood)], materialSources[materialIndex(MaterialId::Stone)],
					materialSources[materialIndex(MaterialId::Algae)], bestWheat, bestWood);
	}
	if (headroom)
	{
		// How much of the fairness gap is recoverable by *placement alone*, on this exact
		// finished map? Nothing here changes the map; it asks what the colony sites could have
		// been. One multi-source flood per material gives every tile its walking distance to
		// the nearest deposit, so scoring a candidate site is a lookup rather than its own
		// search, and the whole map's candidates cost two floods total.
		const int mw = map.getW(), mh = map.getH();
		auto distanceField = [&](MaterialId material)
		{
			std::vector<int> d(size_t(mw) * mh, -1);
			std::queue<int> q;
			// A worker stands beside a deposit rather than on it, so the walkable tiles
			// touching one are the sources at distance 0.
			for (int y = 0; y < mh; ++y)
				for (int x = 0; x < mw; ++x)
				{
					if (!(map.materialMaskAt(y * mw + x) & materialBit(material)))
						continue;
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
						{
							int nx = map.normalizeX(x + dx), ny = map.normalizeY(y + dy);
							int np = ny * mw + nx;
							if (d[np] < 0 && map.isHardSpaceForGroundUnit(nx, ny, false, 0))
							{
								d[np] = 0;
								q.push(np);
							}
						}
				}
			while (!q.empty())
			{
				int p = q.front();
				q.pop();
				int x = p % mw, y = p / mw;
				for (int dy = -1; dy <= 1; ++dy)
					for (int dx = -1; dx <= 1; ++dx)
					{
						if (dx == 0 && dy == 0)
							continue;
						int nx = map.normalizeX(x + dx), ny = map.normalizeY(y + dy);
						int np = ny * mw + nx;
						if (d[np] < 0 && map.isHardSpaceForGroundUnit(nx, ny, false, 0))
						{
							d[np] = d[p] + 1;
							q.push(np);
						}
					}
			}
			return d;
		};
		const std::vector<int> woodField = distanceField(MaterialId::Wood), wheatField = distanceField(MaterialId::Food);
		// A site's score is its binding constraint: the further of its two primary materials.
		auto siteScore = [&](int x, int y) -> int
		{
			int p = map.normalizeY(y) * mw + map.normalizeX(x);
			int a = woodField[p], b = wheatField[p];
			if (a < 0 || b < 0)
				return -1;
			return std::max(a, b);
		};

		// What the generator's own placement actually achieved, by this same measure.
		int actualLo = 1 << 28, actualHi = -1;
		bool actualValid = success && method != 0;
		for (int t = 0; actualValid && t < game.teamsCount(); ++t)
		{
			int s = -1;
			for (int y = 0; y < mh && s < 0; ++y)
				for (int x = 0; x < mw; ++x)
				{
					auto gid = map.getGroundUnit(x, y);
					if (gid != NOGUID && Unit::GIDtoTeam(gid) == t)
					{
						s = siteScore(x, y);
						break;
					}
				}
			if (s < 0)
				actualValid = false;
			else
			{
				actualLo = std::min(actualLo, s);
				actualHi = std::max(actualHi, s);
			}
		}

		// Every site a colony could legally have occupied, scored and sorted.
		std::vector<std::pair<int, int>> candidates; // (score, tile index)
		for (int y = 0; y < mh; ++y)
			for (int x = 0; x < mw; ++x)
			{
				if (!map.isFreeForBuilding(x, y, 4, 4))
					continue;
				int s = siteScore(x, y);
				if (s >= 0)
					candidates.push_back({s, y * mw + x});
			}
		std::sort(candidates.begin(), candidates.end());
		// Keep the search bounded on large maps; a stride keeps the sample spread over the
		// whole score range rather than clustering at one end.
		const size_t cap = 700;
		if (candidates.size() > cap)
		{
			std::vector<std::pair<int, int>> thinned;
			for (size_t i = 0; i < cap; ++i)
				thinned.push_back(candidates[i * candidates.size() / cap]);
			candidates.swap(thinned);
		}

		// Narrowest score window that still holds nbTeams mutually distant sites. Greedy
		// selection inside a window understates what a full search would find, so this is a
		// conservative floor on the achievable spread, not an optimistic one.
		const int nbTeams = descriptor.nbTeams;
		const int minDistSquare = int((double)mw * mh / (double)nbTeams / 5);
		int bestSpread = -1, bestLo = -1, bestHi = -1;
		for (size_t i = 0; i < candidates.size(); ++i)
		{
			std::vector<int> picked;
			for (size_t j = i; j < candidates.size(); ++j)
			{
				int px = candidates[j].second % mw, py = candidates[j].second / mw;
				bool farEnough = true;
				for (int q : picked)
					if (map.warpDistSquare(px, py, q % mw, q / mw) < minDistSquare)
					{
						farEnough = false;
						break;
					}
				if (!farEnough)
					continue;
				picked.push_back(candidates[j].second);
				if ((int)picked.size() == nbTeams)
				{
					int spread = candidates[j].first - candidates[i].first;
					if (bestSpread < 0 || spread < bestSpread)
					{
						bestSpread = spread;
						bestLo = candidates[i].first;
						bestHi = candidates[j].first;
					}
					break;
				}
			}
			if (bestSpread == 0)
				break;
		}
		std::printf("HEADROOM,%d,%d,%d,%d,%d,%d,%d,%d\n", (int)candidates.size(),
					actualValid ? actualHi - actualLo : -1, actualValid ? actualLo : -1,
					actualValid ? actualHi : -1, bestSpread, bestLo, bestHi, nbTeams);
	}
	if (quality)
	{
		const auto &q = result.quality;
		// The service already scored this map. Scoring it again times what that costs, which
		// is what a sampling caller pays per candidate on top of generating it.
		const auto scoreStart = std::chrono::steady_clock::now();
		GenerationWorld world(game);
		MapGeneration::scoreStarts(world, descriptor.nbTeams);
		const double scoreSeconds =
			std::chrono::duration<double>(std::chrono::steady_clock::now() - scoreStart).count();
		std::printf("QUALITY,%d,%.6f,%.6f,%.6f,%.6f,%.6f,%d,%.6f\n", q.measured, q.score,
					q.fairness, q.worstFitness, q.bestFitness, q.meanFitness,
					(int)q.colonies.size(), scoreSeconds);
		for (size_t t = 0; t < q.colonies.size(); ++t)
		{
			const auto &c = q.colonies[t];
			std::printf("COLONY,%d,%d,%d,%d,%d,%d,%d,%d,%.1f,%.6f,%.6f\n",
						(int)t, c.wheatDistance, c.woodDistance, c.catchmentTiles, c.buildSites,
						c.resourceAmount, c.rivalDistance, c.rivalsWithinThreat, c.meanFertility,
						c.fitness, c.winProbability);
		}
	}
	if (!dump.empty())
	{
		FILE *f = std::fopen(dump.c_str(), "w");
		if (!f)
			return 3;
		std::fprintf(f, "%d %d\n", map.getW(), map.getH());
		for (int y = 0; y < map.getH(); ++y)
		{
			for (int x = 0; x < map.getW(); ++x)
			{
				auto type = map.terrainTypeAt(x,y);
				auto group = unsigned(type) < TERRAIN_COUNT ? std::optional(terrainGroup(type)) : std::nullopt;
				if (type == MIXED_TERRAIN)
				{
					// Corners of different looks inside one rule group (grass beside lush grass, water
					// beside deep water) play as that group: record the group, not a mixed tile, or
					// analysis tools lose every boundary between two looks.
					std::optional<TerrainGroup> shared;
					bool same = true;
					for (const auto [dx, dy] : {std::pair{0, 0}, std::pair{1, 0}, std::pair{0, 1}, std::pair{1, 1}})
					{
						const auto corner = map.vertexTerrainAt((x + dx) % map.getW(), (y + dy) % map.getH());
						if (unsigned(corner) >= TERRAIN_COUNT)
						{
							same = false;
							break;
						}
						auto g = terrainGroup(corner);
						if (g == TerrainGroup::DeepWater)
							g = TerrainGroup::Water; // both water the land fully; deep only bars algae
						if (shared && *shared != g)
							same = false;
						shared = g;
					}
					if (same && shared && (*shared == TerrainGroup::Grass || *shared == TerrainGroup::Sand ||
										   *shared == TerrainGroup::Water))
					{
						group = shared;
						type = TerrainType(0);
					}
				}
				int c = group == TerrainGroup::Grass ? 0
						: group == TerrainGroup::Sand  ? 1
						: group == TerrainGroup::Water ? 2
						: type == MIXED_TERRAIN ? 3
													   : 10 + int(type);
				if (map.materialMaskAt(y * map.getW() + x) & materialBit(MaterialId::Food))
					c = 4;
				if (map.materialMaskAt(y * map.getW() + x) & materialBit(MaterialId::Wood))
					c = 5;
				if (map.materialMaskAt(y * map.getW() + x) & materialBit(MaterialId::Stone))
					c = 6;
				if (map.materialMaskAt(y * map.getW() + x) &
					(materialBit(MaterialId::Cherries) | materialBit(MaterialId::Oranges) | materialBit(MaterialId::Prunes)))
					c = 8;
				if (map.materialMaskAt(y * map.getW() + x) & materialBit(MaterialId::Algae))
					c = 9;
				if (map.getBuilding(x, y) != NOGBID)
					c = 7;
				std::fprintf(f, "%d ", c);
			}
			std::fprintf(f, "\n");
		}
		std::fclose(f);
		// An overlay beside the dump, one integer per tile, for analysis tools to tint the map
		// by: growth (the crop growth chance, 0-255), sites (1 where a 4x4 building fits today),
		// chop (every tile's cheapest cost from the nearest colony, clearing wheat and wood as it
		// goes; -1 unreachable) or owner (which colony that is; -1 unreachable).
		if (!overlay.empty() && !writeOverlay(game, descriptor.nbTeams, overlay, dump + ".overlay"))
			return 3;
	}
	if (!resultPath.empty())
	{
		std::ostringstream out;
		out << "{\"schema_version\":1,\"job_type\":\"generate_map\",\"status\":"
			<< Headless::quote(success ? "completed" : result.error == GenerationError::InvalidRequest ? "invalid_request" : "generation_failed")
			<< ",\"generator\":" << Headless::quote(result.generatorId)
			<< ",\"revision\":" << result.revision << ",\"map_seed\":" << seed
			<< ",\"chosen_seed\":" << result.seed << ",\"candidates\":" << candidates
			<< ",\"candidate_rolls\":" << candidateRollsJson(candidateRolls)
			<< ",\"seconds\":" << seconds << ",\"diagnostic\":" << Headless::quote(result.diagnostic())
			<< ",\"request\":{\"method\":" << method << ",\"width\":" << descriptor.wDec
			<< ",\"height\":" << descriptor.hDec << ",\"teams\":" << descriptor.nbTeams
			<< ",\"workers\":" << descriptor.nbWorkers << ",\"options\":{";
		bool comma = false;
		for (const auto &option : descriptor.options)
		{
			if (comma) out << ',';
			comma = true;
			out << Headless::quote(option.first) << ':' << option.second;
		}
		out << "}},\"statistics\":{\"tiles\":" << map.getW()*map.getH()
			<< ",\"grass_tiles\":" << grass << ",\"sand_tiles\":" << sand << ",\"water_tiles\":" << water
			<< ",\"shore\":" << shore << ",\"free\":" << free << ",\"fit4\":" << fit4
			<< ",\"wheat_tiles\":" << materialSources[materialIndex(MaterialId::Food)] << ",\"wood_tiles\":" << materialSources[materialIndex(MaterialId::Wood)]
			<< ",\"stone_tiles\":" << materialSources[materialIndex(MaterialId::Stone)] << ",\"algae_tiles\":" << materialSources[materialIndex(MaterialId::Algae)]
            << ",\"material_source_tiles\":{";
        for(unsigned material=0;material<MaterialCount;++material)
        {
            if(material) out << ',';
            out << Headless::quote(std::string(materialKey(static_cast<MaterialId>(material))))
                << ':' << materialSources[material];
        }
        // Legacy wheat/wood/stone/algae keys above remain for old analysis consumers.
        out << '}' << measurements.str() << "}," << diagnosticsJson(game, descriptor.nbTeams, diagnostics)
			<< timingJson
			<< "\"quality\":{\"score\":" << result.quality.score
			<< ",\"fairness\":" << result.quality.fairness
			<< ",\"worst_fitness\":" << result.quality.worstFitness
			<< ",\"best_fitness\":" << result.quality.bestFitness
			<< ",\"mean_fitness\":" << result.quality.meanFitness << ",\"colonies\":[";
		for (size_t t=0; t<result.quality.colonies.size(); ++t)
		{
			const auto &c=result.quality.colonies[t];
			if(t) out << ',';
			out << "{\"start\":" << t << ",\"wheat_distance\":" << c.wheatDistance
				<< ",\"food_distance\":" << c.wheatDistance
				<< ",\"wood_distance\":" << c.woodDistance << ",\"catchment_tiles\":" << c.catchmentTiles
				<< ",\"build_sites\":" << c.buildSites << ",\"resource_amount\":" << c.resourceAmount
                << ",\"material_amount\":" << c.resourceAmount
				<< ",\"rival_distance\":" << c.rivalDistance << ",\"rivals_within_threat\":" << c.rivalsWithinThreat
				<< ",\"mean_fertility\":" << c.meanFertility << ",\"fitness\":" << c.fitness
				<< ",\"win_probability\":" << c.winProbability << '}';
		}
		out << "]},\"map_report\":" << mapReport << "}";
		resultJson = out.str();
	}
	// Counterfactual edits, after every measurement above has seen the unedited world and before
	// the map is saved: the saved map is the perturbed one, and the result records what changed.
	std::string perturbed;
	for (const auto &spec : perturbations)
	{
		const auto first = spec.find(':'), second = spec.find(':', first + 1);
		if (first == std::string::npos || second == std::string::npos)
			return 2;
		const std::string kind = spec.substr(0, first);
		const int team = std::atoi(spec.substr(first + 1, second - first - 1).c_str());
		const int radius = std::atoi(spec.substr(second + 1).c_str());
		const char* resourceKey = kind == "remove-wheat" ? "wheat" : kind == "remove-wood" ? "trees"
							 : kind == "remove-stone" ? "rocks" : nullptr;
		if (!resourceKey) return 2;
        const auto resource = game.map.resourceRegistry().find(resourceKey);
        if (!resource)
        {
            std::fprintf(stderr,"Cannot apply %s: resource key '%s' is absent from this map's catalog.\n",
                         kind.c_str(),resourceKey);
            return 2;
        }
		GenerationWorld world(game);
		const int removed = MapGeneration::removeResourceNear(world, team, resourceIndex(*resource), radius);
		std::printf("PERTURB,%s,%d,%d,%d\n", kind.c_str(), team, radius, removed);
		perturbed += std::string(perturbed.empty() ? "" : ",") + "{\"kind\":" + Headless::quote(kind) +
					 ",\"team\":" + std::to_string(team) + ",\"radius\":" + std::to_string(radius) +
					 ",\"removed\":" + std::to_string(removed) + "}";
	}
	if (!perturbations.empty() && !resultJson.empty() && resultJson.back() == '}')
		resultJson.insert(resultJson.size() - 1, ",\"perturbations\":[" + perturbed + "]");
	int code = 0;
	if (!success && !resultPath.empty())
		code = result.error == GenerationError::InvalidRequest ? 2 : 4;
	else if (!savePrefix.empty())
		code = saveRotatedMaps(game, result, descriptor, savePrefix,
			mapName.empty() ? "study-" + std::to_string(method) + "-" + std::to_string(seed) : mapName,
			rotations);
	if (!resultPath.empty())
	{
		resultJson.pop_back();
		resultJson += ",\"rotations\":" + std::to_string(rotations)
			+ ",\"rotations_verified\":" + ((!savePrefix.empty() && code == 0) ? "true" : "false") + "}";
		if (success && code != 0)
		{
			const auto status = resultJson.find("\"status\":\"completed\"");
			if (status != std::string::npos) resultJson.replace(status, 20, "\"status\":\"artifact_failure\"");
		}
        if(!resultJson.empty()&&resultJson.back()=='}') {
            resultJson.pop_back();
            resultJson+=",\"package_hash\":"+Headless::quote(result.packageHash)+",\"api_version\":"+std::to_string(result.apiVersion)+",\"toolkit_version\":"+std::to_string(result.apiVersion?1:0)+"}";
        }
		Headless::writeJson(resultPath, resultJson);
	}
	return code;
}

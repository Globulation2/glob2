// SPDX-License-Identifier: GPL-3.0-or-later
#include "MapAssetBundle.h"
#include "Building.h"
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include "BuildingGradientSearch.h"
#include "Map.h"
#include "gradient/MapRouting.h"
#include "gradient/GradientRuntime.h"
#include "FileFormatVersions.h"
#include "LegacyResourceGradientState.h" // Read-only compatibility parser for formats <=177.
#include "Version.h"
#include "MapInternal.h"
#include "MapSaveLayout.h"
#include "Game.h"
#include "Utilities.h"
#include "Unit.h"

#include "render/GameAnimations.h"

#include <algorithm>
#include <bit>
#include <Stream.h>
#include <BinaryStream.h>
#include <TextStream.h>
#include <PackedArray.h>
#include <limits>
#include <memory>
#include <stdexcept>


namespace
{
// Format 136 stores bounded raw chunks, avoiding the binary stream string limit
// and text-stream quoting differences. Keep these wire sizes stable.
constexpr std::size_t RegistryChunkBytes = 64 * 1024;
constexpr std::size_t MaximumRegistryChunks =
	TerrainRegistry::MaximumDefinitionBytes / RegistryChunkBytes;

// Released formats 144/145 begin this region with an artwork byte count. The earlier
// growth prototype instead begins with the packed Uint8 undermap. Its first block
// is unambiguous: maps have at least 256 cells, raw lengths are powers of two,
// constant blocks have length 1, and delta tags exceed the 16 MiB artwork limit.
// Peek only the bounded header; the ordinary readers still validate the payload.
bool legacyGrowthMapLayout(GAGCore::InputStream *stream, size_t cells)
{
	static_assert(MapAssetBundle::MaximumBytes == 16 * 1024 * 1024);
	if (auto *text = dynamic_cast<GAGCore::TextInputStream *>(stream))
	{
		if (text->hasField("customAssets.length")) return false;
		if (text->hasField("resourceIncarnations.0.incarnation") || text->hasField("undermap")) return true;
		throw std::ios_base::failure("Missing format-144/145 map layout fields");
	}
	if (!GAGCore::PackedArray::binary(stream) || !stream->canSeek())
		throw std::ios_base::failure("Cannot identify format-144/145 map layout");
	const auto position = stream->getPosition();
	const auto tag = stream->readUint8("encoding");
	const auto bytes = stream->readUint32("bytes");
	stream->seekFromStart(position);
	static_assert(GAGCore::PackedArray::blockSize == 4096);
	return MapSaveLayout::legacyGrowthMapHeader(tag, bytes, cells);
}
}

bool Map::load(GAGCore::InputStream *stream, MapHeader& header, Game *game)
{
    return loadTask(stream, header, game).run();
}

GAGCore::CooperativeTask Map::loadTask(GAGCore::InputStream *stream, MapHeader& header, Game *game)
try
{
	GAGCore::BinaryInputStream::CheckedReads checked(stream);
	assert(header.getVersionMinor()>=16);

	header.resolveGrowthLayout(stream);
	Sint32 versionMinor = header.loadingVersion();
    const bool packed=versionMinor>=FILE_FORMAT_VERSION_COMPACT_STATE && GAGCore::PackedArray::binary(stream);

    assetBundleValue = MapAssetBundle::empty();
	clear();
	loadedHistoricalGrowthVersion = header.historicalGrowthLayout ? header.getVersionMinor() : 0;
	terrainRegistryValue = TerrainRegistry::builtins();
    resourceRegistryValue = versionMinor >= FILE_FORMAT_VERSION_RUNTIME_RESOURCES
        ? ResourceRegistry::empty() : ResourceRegistry::legacy();
	co_await GAGCore::CooperativeTask::checkpoint("[Loading terrain]");

	stream->readEnterSection("Map");

	char signature[4];
	stream->read(signature, 4, "signatureStart");
	if (memcmp(signature, "MapB", 4)!=0)
	{
		fprintf(stderr, "Map:: Failed to find signature at the beginning of Map.\n");
		co_return false;
	}

	// We load and compute size:
	wDec = stream->readSint32("wDec");
	hDec = stream->readSint32("hDec");
	if (!supportedDimensions(wDec, hDec))
		co_return false;
	w = 1<<wDec;
	h = 1<<hDec;
	wMask = w-1;
	hMask = h-1;
	size = w*h;

	// Older files numbered their built-ins differently (TerrainRegistry::currentTerrainId);
	// their custom definitions and terrain IDs move behind the current built-ins.
	const unsigned savedBuiltins = TerrainRegistry::savedBuiltinCount(versionMinor);
	const bool vertexTerrainFormat = versionMinor >= FILE_FORMAT_VERSION_VERTEX_TERRAIN;
	if (versionMinor >= FILE_FORMAT_VERSION_RUNTIME_TERRAIN)
	{
		stream->readEnterSection("terrainRegistry");
		const auto chunks = stream->readUint32("chunks");
		if (!chunks || chunks > MaximumRegistryChunks)
			throw std::ios_base::failure("Invalid terrain registry size");
		std::string definitions;
		for (unsigned i = 0; i < chunks; ++i)
		{
			stream->readEnterSection(i);
			const auto length = stream->readUint32("length");
			if (length > RegistryChunkBytes)
				throw std::ios_base::failure("Invalid terrain registry chunk");
			const auto offset = definitions.size();
			definitions.resize(offset + length);
			stream->read(definitions.data() + offset, length, "definitions");
			stream->readLeaveSection();
		}
		stream->readLeaveSection();
		try
		{
			terrainRegistryValue = TerrainRegistry::deserialize(definitions, savedBuiltins);
		}
		catch (const std::exception &error)
		{
			throw std::ios_base::failure(std::string("Invalid terrain registry: ") + error.what());
		}
	}
	terrainSeedValue = versionMinor >= FILE_FORMAT_VERSION_TERRAIN_SEED
						   ? stream->readUint32("terrainSeed")
						   : 0;
    if (versionMinor >= FILE_FORMAT_VERSION_RUNTIME_RESOURCES)
    {
        stream->readEnterSection("resourceRegistry");
        const auto chunks=stream->readUint32("chunks");
        if (!chunks || chunks>ResourceRegistry::MaximumDefinitionBytes/RegistryChunkBytes) throw std::ios_base::failure("Invalid resource registry size");
        std::string definitions;
        for (unsigned i=0;i<chunks;++i)
        {
            stream->readEnterSection(i);
            const auto length=stream->readUint32("length");
            if (length>RegistryChunkBytes) throw std::ios_base::failure("Invalid resource registry chunk");
            const auto offset=definitions.size(); definitions.resize(offset+length);
            stream->read(definitions.data()+offset,length,"definitions");
            stream->readLeaveSection();
        }
        stream->readLeaveSection();
        try { resourceRegistryValue=ResourceRegistry::deserialize(definitions); }
        catch (const std::exception& error)
        {
            throw std::ios_base::failure(std::string("Invalid resource registry: ")+error.what());
        }
    }
    loadedLegacyGrowth144 = versionMinor == FILE_FORMAT_VERSION_RESOURCE_GROWTH && legacyGrowthMapLayout(stream, size);
    loadedLegacyGrowth145 = !loadedHistoricalGrowthVersion && versionMinor == FILE_FORMAT_VERSION_SIMPLE_RESOURCE_GROWTH && legacyGrowthMapLayout(stream, size);
    if (versionMinor >= FILE_FORMAT_VERSION_ASSETS_AND_RESOURCE_GROWTH ||
        (versionMinor == FILE_FORMAT_VERSION_MAP_ASSETS && !loadedLegacyGrowth144) ||
        (versionMinor == FILE_FORMAT_VERSION_BUILDING_ARTWORK && !loadedLegacyGrowth145)) {
        stream->readEnterSection("customAssets");
        const auto length = stream->readUint32("length");
        if (length > MapAssetBundle::MaximumBytes) throw std::ios_base::failure("Custom artwork exceeds 16 MiB");
        if (length) {
            std::string assets(length, '\0');
            stream->read(assets.data(), length, "bytes");
            try { assetBundleValue = MapAssetBundle::deserialize(assets); }
            catch (const std::exception& error) { throw std::ios_base::failure(error.what()); }
        }
        stream->readLeaveSection();
        try { assetBundleValue->validate(terrainRegistry(), resourceRegistry()); }
        catch (const std::exception& error) { throw std::ios_base::failure(error.what()); }
    }
	terrainCounts.assign(terrainRegistry().size(), 0);

	// We allocate memory:
	mapDiscovered.resize(size);
	fogOfWarA.assign(size, 0);
	fogOfWarB.assign(size, 0);
	fogOfWar = &fogOfWarA[0];
	displayedForbiddenView.resize(size, false);
	displayedGuardAreaView.resize(size, false);
	displayedClearAreaView.resize(size, false);
	displayedFarmAreaView.resize(size, false);
	resourceCells.assign(size, {});
	occupancyCells.resize(size);
	areaCells.resize(size);
	scriptAreaCells.resize(size);
	for (auto &cell : resourceCells) cell.mayGrow = 1;
	for (auto &cell : occupancyCells) cell.immobileUnit = 255;
	vertexTerrain.assign(size, GRASS);
	resetChangeTracking();
	refreshLiveView();
	listedAddr = new Uint8*[size];

	// Before format 146 a cell kept its own terrain ID (from format 134) besides
	// the classic corners; these are the converted IDs, MIXED_TERRAIN where the
	// cell was drawn by its classic corners.
	std::vector<TerrainType> legacyCellTerrain;
	if (!vertexTerrainFormat && versionMinor >= FILE_FORMAT_VERSION_TERRAIN_PROPERTIES)
		legacyCellTerrain.assign(size, MIXED_TERRAIN);
	auto readLegacyCellTerrain = [&](size_t i, Uint16 saved)
	{
		const auto id = TerrainRegistry::currentTerrainId(savedBuiltins, saved);
		if (id && !validTerrainType(*id)) throw std::ios_base::failure("Unknown terrain identity");
		if (!id) return; // a shore: drawn from its corners
		const auto type = static_cast<TerrainType>(*id);
		if (type != WATER && type != SAND && type != GRASS)
		{
			legacyCellTerrain[i] = type;
			return;
		}
		// A classic ID normally matches its corners: uniform corners, or grass
		// beside water, which drew grass. One set directly on the cell (an older
		// whole-cell edit) disagrees, and the game ruled it by the ID.
		const int x = int(i & wMask), y = int(i >> wDec);
		const TerrainType corners[4] = {vertexTerrain[coordToIndex(x, y)], vertexTerrain[coordToIndex(x + 1, y)],
										vertexTerrain[coordToIndex(x, y + 1)], vertexTerrain[coordToIndex(x + 1, y + 1)]};
		const bool uniform = corners[0] == corners[1] && corners[0] == corners[2] && corners[0] == corners[3];
		const bool grassWater = std::find(std::begin(corners), std::end(corners), GRASS) != std::end(corners) &&
								std::find(std::begin(corners), std::end(corners), WATER) != std::end(corners);
		const bool drawn = uniform ? corners[0] == type : grassWater && type == GRASS;
		if (!drawn) legacyCellTerrain[i] = type;
	};

	// Vertex IDs written before the latest built-ins number custom terrain from the writer's
	// built-in count (TerrainRegistry::savedBuiltinCount).
	auto savedVertexTerrain = [&](Uint16 saved) -> std::optional<TerrainType>
	{
		const auto id = TerrainRegistry::currentTerrainId(savedBuiltins, saved);
		if (!id || !validTerrainType(*id)) return std::nullopt;
		return static_cast<TerrainType>(*id);
	};

	// We read what's inside the map: the terrain of every vertex, then the cells.
	if (vertexTerrainFormat)
	{
		if (packed)
			GAGCore::PackedArray::read<Uint16>(stream,size,[&](size_t i,Uint16 v){ const auto type=savedVertexTerrain(v); if (!type) throw std::ios_base::failure("Unknown terrain identity"); vertexTerrain[i]=*type; });
	}
	else
	{
		// The classic corners: water, sand or grass.
		std::vector<Uint8> undermap(size);
		if (packed) GAGCore::PackedArray::read<Uint8>(stream,size,[&](size_t i,Uint8 v){undermap[i]=v;});
		else stream->read(undermap.data(), size, "undermap");
		for (size_t i = 0; i < size; ++i)
		{
			if (undermap[i] > GRASS) co_return false;
			vertexTerrain[i] = static_cast<TerrainType>(undermap[i]);
		}
	}
	stream->readEnterSection("cases");
    if(packed)
    {
        GAGCore::PackedArray::read<Uint32>(stream,size,[&](size_t i,Uint32 v){mapDiscovered[i]=v;});
        if (!vertexTerrainFormat)
        {
            // Classic sprite frames, derived from the corners: no longer read.
            GAGCore::PackedArray::read<Uint16>(stream,size,[&](size_t,Uint16){});
            if (versionMinor >= FILE_FORMAT_VERSION_TERRAIN_PROPERTIES)
                GAGCore::PackedArray::read<Uint16>(stream,size,readLegacyCellTerrain);
        }
        GAGCore::PackedArray::read<Uint16>(stream,size,[&](size_t i,Uint16 v){occupancyCells[i].building=v;});
        if (versionMinor>=FILE_FORMAT_VERSION_RUNTIME_RESOURCES)
            GAGCore::PackedArray::read<Uint16>(stream,size,[&](size_t i,Uint16 v){resourceCells[i].resource.type=v;});
        else GAGCore::PackedArray::read<Uint8>(stream,size,[&](size_t i,Uint8 v){resourceCells[i].resource.type=v==255 ? NO_RES_TYPE : v;});
        GAGCore::PackedArray::read<Uint8>(stream,size,[&](size_t i,Uint8 v){resourceCells[i].resource.variety=v;});
        if (versionMinor>=FILE_FORMAT_VERSION_RUNTIME_RESOURCES)
            GAGCore::PackedArray::read<Uint32>(stream,size,[&](size_t i,Uint32 v){resourceCells[i].resource.amount=v;});
        else GAGCore::PackedArray::read<Uint8>(stream,size,[&](size_t i,Uint8 v){resourceCells[i].resource.amount=v;});
        GAGCore::PackedArray::read<Uint8>(stream,size,[&](size_t i,Uint8 v){resourceCells[i].resource.animation=v;});
        GAGCore::PackedArray::read<Uint16>(stream,size,[&](size_t i,Uint16 v){occupancyCells[i].groundUnit=v;});
        GAGCore::PackedArray::read<Uint16>(stream,size,[&](size_t i,Uint16 v){occupancyCells[i].airUnit=v;});
        GAGCore::PackedArray::read<Uint32>(stream,size,[&](size_t i,Uint32 v){areaCells[i].forbidden=v;});
        GAGCore::PackedArray::read<Uint32>(stream,size,[&](size_t i,Uint32 v){areaCells[i].guard=v;});
        GAGCore::PackedArray::read<Uint32>(stream,size,[&](size_t i,Uint32 v){areaCells[i].clear=v;});
        if (versionMinor >= FILE_FORMAT_VERSION_FARM_AREA)
            GAGCore::PackedArray::read<Uint32>(stream,size,[&](size_t i,Uint32 v){areaCells[i].farm=v;});
        GAGCore::PackedArray::read<Uint16>(stream,size,[&](size_t i,Uint16 v){scriptAreaCells[i]=v;});
        GAGCore::PackedArray::read<Uint8>(stream,size,[&](size_t i,Uint8 v){resourceCells[i].mayGrow=v;});
        GAGCore::PackedArray::read<Uint16>(stream,size,[&](size_t i,Uint16 v){resourceCells[i].fertility=v;});
    }
	for (size_t i=0; i<size; i++)
	{
        if (i % 512 == 0) co_await GAGCore::CooperativeTask::checkpoint();
		stream->readEnterSection(i);
		if (!packed) mapDiscovered[i] = stream->readUint32("mapDiscovered");

		if (!packed && vertexTerrainFormat)
		{
			const auto type = savedVertexTerrain(stream->readUint16("vertexTerrain"));
			if (!type) co_return false;
			vertexTerrain[i] = *type;
		}
		else if (!packed)
		{
			stream->readUint16("terrain");
			if (versionMinor >= FILE_FORMAT_VERSION_TERRAIN_PROPERTIES)
				readLegacyCellTerrain(i, stream->readUint16("terrainType"));
		}
		if (!packed) occupancyCells[i].building = stream->readUint16("building");
		if (occupancyCells[i].building != NOGBID && occupancyCells[i].building >= Building::MAX_COUNT * header.getNumberOfTeams())
			co_return false;

        if (!packed)
        {
            auto& r=resourceCells[i].resource;
            if (versionMinor>=FILE_FORMAT_VERSION_RUNTIME_RESOURCES)
            {
                r.type=stream->readUint16("resourceType");
                r.variety=stream->readUint8("resourceVariety");
                r.amount=stream->readUint32("resourceStock");
                r.animation=stream->readUint8("resourceAnimation");
            }
            else
            {
                Uint8 legacy[4]; stream->read(legacy,4,"ressource");
                r.type=legacy[0]==255 ? NO_RES_TYPE : legacy[0];
                r.variety=legacy[1]; r.amount=legacy[2]; r.animation=legacy[3];
            }
        }
        if (resourceCells[i].resource.type==NO_RES_TYPE)
        {
            auto& r=resourceCells[i].resource;
            // Historical clearing only changed the type byte. Unused stock and
            // animation bytes in supported saves are not a surviving deposit.
            if (versionMinor<FILE_FORMAT_VERSION_RUNTIME_RESOURCES) r.clear();
            else if (r.amount || r.variety || r.animation) throw std::ios_base::failure("Invalid empty resource state");
        }
        else
        {
            const auto& r=resourceCells[i].resource;
            if (!resourceRegistry().valid(r.type)) throw std::ios_base::failure("Unknown saved resource");
            Uint32 maximum=0;
            for (const auto& y:resourceRegistry().yields(static_cast<ResourceId>(r.type))) maximum+=y.capacity;
            if (r.amount>maximum || (!r.amount && !resourcePropertiesByIndex(r.type).persistsWhenEmpty)) throw std::ios_base::failure("Invalid saved resource stock");
        }
		if (!packed) occupancyCells[i].groundUnit = stream->readUint16("groundUnit");
		if (!packed) occupancyCells[i].airUnit = stream->readUint16("airUnit");
		if ((occupancyCells[i].groundUnit != NOGUID && occupancyCells[i].groundUnit >= Unit::MAX_COUNT * header.getNumberOfTeams()) ||
			(occupancyCells[i].airUnit != NOGUID && occupancyCells[i].airUnit >= Unit::MAX_COUNT * header.getNumberOfTeams()))
			co_return false;
		if (!packed) areaCells[i].forbidden = stream->readUint32("forbidden");
		if(!packed && versionMinor < 62)
			stream->readUint32("hiddenForbidden");
		if (!packed) areaCells[i].guard = stream->readUint32("guardArea");
		if (!packed) areaCells[i].clear = stream->readUint32("clearArea");
		if (!packed && versionMinor >= FILE_FORMAT_VERSION_FARM_AREA)
			areaCells[i].farm = stream->readUint32("farmArea");
		if (!packed) scriptAreaCells[i] = stream->readUint16("scriptAreas");
		if (!packed) resourceCells[i].mayGrow = stream->readUint8("canRessourcesGrow");
		if(!packed && versionMinor >= 63)
			resourceCells[i].fertility = stream->readUint16("fertility");
		fertilityMaximum = std::max(fertilityMaximum, resourceCells[i].fertility);

		stream->readLeaveSection();
	}
	stream->readLeaveSection();
	if (!legacyCellTerrain.empty()) convertLegacyCellTerrain(legacyCellTerrain);
	rebuildPaintedAreaCounts();

    std::vector<Uint32> savedMultiTotals;
    if (versionMinor>=FILE_FORMAT_VERSION_RUNTIME_RESOURCES)
        for (const auto& cell:resourceCells)
            if (cell.resource.type!=NO_RES_TYPE && !std::has_single_bit(resourcePropertiesByIndex(cell.resource.type).materialMask)) savedMultiTotals.push_back(cell.resource.amount);
    rebuildTerrainCounts();
    rebuildResourceState();
    if (versionMinor>=FILE_FORMAT_VERSION_RUNTIME_RESOURCES)
    {
        stream->readEnterSection("resourceStocks");
        const auto count=stream->readUint32("count");
        if (count>size) throw std::ios_base::failure("Too many multi-material deposits");
        std::vector<bool> seen(size,false);
        size_t expected=0; for (auto slot:resourceStockIndices) if (slot) ++expected;
        if (count!=expected) throw std::ios_base::failure("Missing multi-material stocks");
        for (unsigned n=0;n<count;++n)
        {
            stream->readEnterSection(n);
            const auto i=stream->readUint32("tile");
            if (i>=size || seen[i] || resourceStockIndices.empty() || !resourceStockIndices[i]) throw std::ios_base::failure("Invalid material stock tile");
            seen[i]=true;
            const auto before=resourceMaterialMaskAt(i);
            const auto beforeAvailable=materialMaskAt(i);
            auto& stocks=resourceStocks[resourceStockIndices[i]-1];
            const auto& yields=resourceRegistry().yields(static_cast<ResourceId>(resourceCells[i].resource.type));
            for (unsigned m=0;m<MaterialCount;++m)
            {
                stream->readEnterSection(m); stocks[m]=stream->readUint16("stock"); stream->readLeaveSection();
                if (stocks[m]>yields[m].capacity) throw std::ios_base::failure("Material stock exceeds capacity");
            }
            refreshResourceTotal(i);
            if (resourceCells[i].resource.amount!=savedMultiTotals[resourceStockIndices[i]-1]) throw std::ios_base::failure("Inconsistent resource total stock");
            materialStockChanged(i,before,beforeAvailable);
            if (!resourceCells[i].resource.amount && !resourcePropertiesByIndex(resourceCells[i].resource.type).persistsWhenEmpty) throw std::ios_base::failure("Empty finite resource");
            stream->readLeaveSection();
        }
        stream->readLeaveSection();
    }

    if(loadedLegacyGrowth144) {
        stream->readEnterSection("resourceIncarnations");
        if(packed) GAGCore::PackedArray::read<Uint32>(stream,size,[&](size_t i,Uint32 value){(void)i; (void)value;});
        else for(size_t i=0;i<size;++i) { stream->readEnterSection(i); stream->readUint32("incarnation"); stream->readLeaveSection(); }
        stream->readLeaveSection();
    }
	for(int n=0; n<9; ++n)
	{
		stream->readEnterSection(n);
		setAreaName(n, stream->readText("areaname"));
		stream->readLeaveSection();
	}

	const bool restoreExploredArea = header.getIsSavedGame() && versionMinor >= EXPLORED_AREA_SAVED_VERSION_MINOR;
	if (restoreExploredArea)
		loadExploredArea(stream, header.getNumberOfTeams(), game != NULL, versionMinor);

	this->game = game;

	// We load sectors:
	wSector = stream->readSint32("wSector");
	hSector = stream->readSint32("hSector");
	if (wSector != (w >> Sector::SECTOR_SHIFT) || hSector != (h >> Sector::SECTOR_SHIFT))
		co_return false;
	sizeSector = wSector*hSector;
	assert(sectors == NULL);
	sectors = new Sector[sizeSector];

	// Map::setGame is bypassed on the loaded-game path (Game::load uses
	// Map::load directly and the game pointer is set inline above), so
	// the per-sector render buckets must be sized here too.
	if (game)
		game->animations->resize(sizeSector);

	arraysBuilt = true;

	stream->readEnterSection("sectors");
	for (int i=0; i<sizeSector; i++)
	{
        if (i % 512 == 0) co_await GAGCore::CooperativeTask::checkpoint();
		stream->readEnterSection(i);
		if (!sectors[i].load(stream, this->game, versionMinor))
		{
			stream->readLeaveSection(3);
			co_return false;
		}
		stream->readLeaveSection();
	}
	stream->readLeaveSection();

	stream->read(signature, 4, "signatureEnd");
	stream->readLeaveSection();

	if (memcmp(signature, "MapE", 4)!=0)
	{
		fprintf(stderr, "Map:: Failed to find signature at the end of Map.\n");
		co_return false;
	}

	if (game)
	{
                /* Must set game field before following action as they
                   may need it (in particular
                   makeDiscoveredAreasExplored uses it). */
		this->game=game;

		// This is a game; the gradients are built when a unit first asks for them.
		for (int t=0; t<header.getNumberOfTeams(); t++)
		{
			if (!restoreExploredArea)
			{
				assert(exploredArea[t] == NULL);
				exploredArea[t] = new Uint8[size];
				initExploredArea(t);
				makeDiscoveredAreasExplored(t);
			}
			assert(exploredArea[t]);

			clearingAreaClaims[t] = new Uint16[size];
			memset(clearingAreaClaims[t], NOGUID, size*sizeof(Uint16));
		}
	}

	co_return true;
}
catch (const std::ios_base::failure& error)
{
	std::cerr << "Map::load: " << error.what() << std::endl;
	clear();
	co_return false;
}


void Map::save(GAGCore::OutputStream *stream)
{
	stream->writeEnterSection("Map");
	stream->write("MapB", 4, "signatureStart");
	
	// We save size:
	stream->writeSint32(wDec, "wDec");
	stream->writeSint32(hDec, "hDec");

	{
		const auto definitions = terrainRegistry().serialize();
		stream->writeEnterSection("terrainRegistry");
		stream->writeUint32((definitions.size() + RegistryChunkBytes - 1) / RegistryChunkBytes, "chunks");
		for (std::size_t i = 0; i < definitions.size(); i += RegistryChunkBytes)
		{
			stream->writeEnterSection(i / RegistryChunkBytes);
			const auto length = std::min(RegistryChunkBytes, definitions.size() - i);
			stream->writeUint32(length, "length");
			stream->write(definitions.data() + i, length, "definitions");
			stream->writeLeaveSection();
		}
		stream->writeLeaveSection();
	}
	stream->writeUint32(terrainSeedValue, "terrainSeed");

    {
        const auto definitions=resourceRegistry().serialize();
        stream->writeEnterSection("resourceRegistry");
        stream->writeUint32((definitions.size()+RegistryChunkBytes-1)/RegistryChunkBytes,"chunks");
        for (size_t i=0;i<definitions.size();i+=RegistryChunkBytes)
        {
            stream->writeEnterSection(i/RegistryChunkBytes);
            const auto length=std::min(RegistryChunkBytes,definitions.size()-i);
            stream->writeUint32(length,"length"); stream->write(definitions.data()+i,length,"definitions");
            stream->writeLeaveSection();
        }
        stream->writeLeaveSection();
    }

    stream->writeEnterSection("customAssets");
    const auto assets = assetBundleValue->isEmpty() ? std::string{} : assetBundleValue->serialize();
    stream->writeUint32(assets.size(), "length");
    if (!assets.empty()) stream->write(assets.data(), assets.size(), "bytes");
    stream->writeLeaveSection();

	// We write what's inside the map: the terrain of every vertex, then the cells.
	if(GAGCore::PackedArray::binary(stream)) GAGCore::PackedArray::write<Uint16>(stream,size,[&](size_t i){return static_cast<Uint16>(vertexTerrain[i]);});
	stream->writeEnterSection("cases");
    if(GAGCore::PackedArray::binary(stream))
    {
        GAGCore::PackedArray::write<Uint32>(stream,size,[&](size_t i){return mapDiscovered[i];});
        GAGCore::PackedArray::write<Uint16>(stream,size,[&](size_t i){return occupancyCells[i].building;});
        GAGCore::PackedArray::write<Uint16>(stream,size,[&](size_t i){return resourceCells[i].resource.type;});
        GAGCore::PackedArray::write<Uint8>(stream,size,[&](size_t i){return resourceCells[i].resource.variety;});
        GAGCore::PackedArray::write<Uint32>(stream,size,[&](size_t i){return resourceCells[i].resource.amount;});
        GAGCore::PackedArray::write<Uint8>(stream,size,[&](size_t i){return resourceCells[i].resource.animation;});
        GAGCore::PackedArray::write<Uint16>(stream,size,[&](size_t i){return occupancyCells[i].groundUnit;});
        GAGCore::PackedArray::write<Uint16>(stream,size,[&](size_t i){return occupancyCells[i].airUnit;});
        GAGCore::PackedArray::write<Uint32>(stream,size,[&](size_t i){return areaCells[i].forbidden;});
        GAGCore::PackedArray::write<Uint32>(stream,size,[&](size_t i){return areaCells[i].guard;});
        GAGCore::PackedArray::write<Uint32>(stream,size,[&](size_t i){return areaCells[i].clear;});
        GAGCore::PackedArray::write<Uint32>(stream,size,[&](size_t i){return areaCells[i].farm;});
        GAGCore::PackedArray::write<Uint16>(stream,size,[&](size_t i){return scriptAreaCells[i];});
        GAGCore::PackedArray::write<Uint8>(stream,size,[&](size_t i){return resourceCells[i].mayGrow;});
        GAGCore::PackedArray::write<Uint16>(stream,size,[&](size_t i){return resourceCells[i].fertility;});
    }
    else for (size_t i=0; i<size ;i++)
	{
		stream->writeEnterSection(i);
		stream->writeUint32(mapDiscovered[i], "mapDiscovered");

		stream->writeUint16(static_cast<Uint16>(vertexTerrain[i]), "vertexTerrain");
		stream->writeUint16(occupancyCells[i].building, "building");
		
		stream->writeUint16(resourceCells[i].resource.type,"resourceType");
        stream->writeUint8(resourceCells[i].resource.variety,"resourceVariety");
        stream->writeUint32(resourceCells[i].resource.amount,"resourceStock");
        stream->writeUint8(resourceCells[i].resource.animation,"resourceAnimation");
		
		stream->writeUint16(occupancyCells[i].groundUnit, "groundUnit");
		stream->writeUint16(occupancyCells[i].airUnit, "airUnit");
		stream->writeUint32(areaCells[i].forbidden, "forbidden");
		stream->writeUint32(areaCells[i].guard, "guardArea");
		stream->writeUint32(areaCells[i].clear, "clearArea");
		stream->writeUint32(areaCells[i].farm, "farmArea");
		stream->writeUint16(scriptAreaCells[i], "scriptAreas");
		stream->writeUint8(resourceCells[i].mayGrow, "canRessourcesGrow");
		stream->writeUint16(resourceCells[i].fertility, "fertility");
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();

    stream->writeEnterSection("resourceStocks");
    size_t multiCount=0; for (auto slot:resourceStockIndices) if (slot) ++multiCount;
    stream->writeUint32(multiCount,"count");
    unsigned entry=0;
    for (size_t i=0;i<resourceStockIndices.size();++i)
        if (resourceStockIndices[i])
        {
            stream->writeEnterSection(entry++); stream->writeUint32(i,"tile");
            const auto& stocks=resourceStocks[resourceStockIndices[i]-1];
            for (unsigned m=0;m<MaterialCount;++m)
            { stream->writeEnterSection(m); stream->writeUint16(stocks[m],"stock"); stream->writeLeaveSection(); }
            stream->writeLeaveSection();
        }
    stream->writeLeaveSection();

	//Save area names
	for(int n=0; n<9; ++n)
	{
		stream->writeEnterSection(n);
		stream->writeText(getAreaName(n), "areaname");
		stream->writeLeaveSection();
	}

	assert(game);
	if (game->mapHeader.getIsSavedGame())
		saveExploredArea(stream, game->mapHeader.getNumberOfTeams());

	// We save sectors:
	stream->writeSint32(wSector, "wSector");
	stream->writeSint32(hSector, "hSector");
	stream->writeEnterSection("sectors");
	for (int i=0; i<sizeSector; i++)
	{
		stream->writeEnterSection(i);
		sectors[i].save(stream);
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();

	stream->write("MapE", 4, "signatureEnd");
	stream->writeLeaveSection();
}


void Map::addTeam(void)
{
    addTeamTask().run();
}

GAGCore::CooperativeTask Map::addTeamTask(void)
{
	int numberOfTeam=game->mapHeader.getNumberOfTeams();
	int oldNumberOfTeam=numberOfTeam-1;
	assert(numberOfTeam>0);
	
	int t=oldNumberOfTeam;
	for (int r=0; r<MaterialCount; r++)
		for (int s=0; s<MOVEMENT_CLASS_COUNT; s++)
		{
			assert(routing().materialGradients[t][r][s]==NULL);
			assert(routing().marketMaterialGradients[t][r][s]==NULL);
		}
	
	assert(exploredArea[t] == NULL);
	exploredArea[t] = new Uint8[size];
	initExploredArea(t);
	
	assert(clearingAreaClaims[t] == NULL);
	clearingAreaClaims[t] = new Uint16[size];
	memset(clearingAreaClaims[t], NOGUID, size*sizeof(Uint16));
    co_return true;
}

void Map::removeTeam(void)
{
	routing().gradientRuntime->preparations.clear();
    routing().gradientRuntime->fieldRequests.clear();
	routing().gradientRuntime->pipeline.reset();
	int numberOfTeam=game->mapHeader.getNumberOfTeams();
	assert(numberOfTeam<Team::MAX_COUNT);
	
	int t=numberOfTeam;
    routing().gradientRuntime->adaptive.clearAssociations();
    routing().gradientRuntime->adaptive.eraseTeam(t);
    routing().gradientRuntime->marketTargets.eraseTeam(t);
    if (auto& probe=routing().gradientRuntime->qualityProbe) {
        auto& fields=probe->fields;std::erase_if(fields,[&](const auto& item){return GradientFieldKey::unpack(std::uint32_t(item.first)).team==t;});
    }
	for (auto it=routing().gradientRuntime->materialFields.begin(); it!=routing().gradientRuntime->materialFields.end();) {
		if (it->second.team==t) {
            routing().recordFieldCost(it->second.published, -1);
            routing().gradientRuntime->materialLru.erase(it->second.lru);
            it=routing().gradientRuntime->materialFields.erase(it);
        }
		else ++it;
	}
	routing().gradientRuntime->stockRevision[t]={};
	for (int s=0; s<MOVEMENT_CLASS_COUNT; s++)
	{
		for (int r=0; r<MaterialCount; r++)
		{
			routing().recordFieldCost(routing().materialGradients[t][r][s], -1);
			routing().freePlane(routing().materialGradients[t][r][s]);
			routing().materialGradientStale[t][r][s]=false;
			routing().recordFieldCost(routing().marketMaterialGradients[t][r][s], -1);
			routing().freePlane(routing().marketMaterialGradients[t][r][s]);
			routing().marketMaterialGradientStale[t][r][s]=false;
		}
		routing().recordFieldCost(routing().forbiddenGradient[t][s], -1);
		delete[] routing().forbiddenGradient[t][s];
		routing().forbiddenGradientStale[t][s]=false;
		routing().forbiddenGradient[t][s]=NULL;
		routing().recordFieldCost(routing().guardAreasGradient[t][s], -1);
		delete[] routing().guardAreasGradient[t][s];
		routing().guardGradientStale[t][s]=false;
		routing().guardAreasGradient[t][s]=NULL;
		routing().recordFieldCost(routing().clearAreasGradient[t][s], -1);
		delete[] routing().clearAreasGradient[t][s];
		routing().clearGradientStale[t][s]=false;
		routing().clearAreasGradient[t][s]=NULL;
	}
	routing().rebuildPlaneRegistry();

	assert(exploredArea[t] != NULL);
	delete[] exploredArea[t];
	exploredArea[t]=NULL;
	
	assert(clearingAreaClaims[t] != NULL);
	delete[] clearingAreaClaims[t];
	clearingAreaClaims[t]=NULL;
}

// TODO: completely recreate:



namespace
{
bool loadFlag(GAGCore::InputStream *stream, const char *name)
{
	const auto value=stream->readUint8(name);
	if (value>1) throw std::runtime_error("Invalid saved routing flag");
	return value != 0;
}
void saveGradientCells(GAGCore::OutputStream *stream, const Uint16 *field, size_t size)
{
    stream->writeUint8(field != nullptr, "present");
    if(field) {
        if(GAGCore::PackedArray::binary(stream)) GAGCore::PackedArray::write<Uint16>(stream,size,[&](size_t i){return field[i];});
        else stream->writeUint16Sections(field,size,"value");
    }
}
std::unique_ptr<Uint16[]> loadGradientCells(GAGCore::InputStream *stream, size_t size, bool packed)
{
	const bool present=loadFlag(stream,"present");
	std::unique_ptr<Uint16[]> restored;
	if (present)
	{
		restored=std::make_unique<Uint16[]>(size);
        if(packed) GAGCore::PackedArray::read<Uint16>(stream,size,[&](size_t i,Uint16 v){restored[i]=v;});
        else for (size_t i=0; i<size; ++i)
		{
			stream->readEnterSection(i);
			restored[i]=stream->readUint16("value");
			stream->readLeaveSection();
		}
	}
	return restored;
}

void saveDestinations(GAGCore::OutputStream* stream, const gradient_kernel::OwnedDestinations* planes, size_t cells)
{
    stream->writeEnterSection("destinations");
    stream->writeUint8(planes!=nullptr,"present");
    if (planes) {
        stream->writeEnterSection("x"); saveGradientCells(stream,planes->x.get(),cells); stream->writeLeaveSection();
        stream->writeEnterSection("y"); saveGradientCells(stream,planes->y.get(),cells); stream->writeLeaveSection();
    }
    stream->writeLeaveSection();
}
std::shared_ptr<gradient_kernel::OwnedDestinations> loadDestinations(GAGCore::InputStream* stream,
    const Uint16* costs, size_t cells, unsigned width, unsigned height, bool packed)
{
    stream->readEnterSection("destinations");
    std::shared_ptr<gradient_kernel::OwnedDestinations> planes;
    if (loadFlag(stream,"present")) {
        if (!costs) throw std::runtime_error("Saved destinations without costs");
        planes=std::make_shared<gradient_kernel::OwnedDestinations>(cells);
        stream->readEnterSection("x"); planes->x.reset(loadGradientCells(stream,cells,packed).release()); stream->readLeaveSection();
        stream->readEnterSection("y"); planes->y.reset(loadGradientCells(stream,cells,packed).release()); stream->readLeaveSection();
        if (!planes->x || !planes->y) throw std::runtime_error("Missing saved destination plane");
        for (size_t i=0;i<cells;++i) {
            const unsigned x=planes->x[i],y=planes->y[i];
            if (costs[i]<=1 ? (x!=65535 || y!=65535) : (x>=width || y>=height || costs[y*width+x]<=1))
                throw std::runtime_error("Invalid saved gradient destination");
        }
    }
    stream->readLeaveSection();
    return planes;
}
void saveDestinationSequence(GAGCore::OutputStream* stream, Uint64 value)
{
    stream->writeUint32(value>>32,"high"); stream->writeUint32(value,"low");
}
Uint64 loadDestinationSequence(GAGCore::InputStream* stream)
{
    const Uint64 high=stream->readUint32("high"); return (high<<32)|stream->readUint32("low");
}

}

// Scheduled building gradients: FIFO metadata and pending jobs in publication
// order. Saving finishes private work without publishing it; restored jobs are
// complete with their remaining publication advances. Supersession is resolved
// here into a flag, since slot epochs are owner-only. Saves before 148 carry
// none of this; format 167 also permits destinations without a published field.
void MapRouting::saveGradient(GAGCore::OutputStream* stream,const Uint16* field,size_t cells,int cost) const
{
    saveGradientCells(stream,field,cells);
    if (field) stream->writeUint8(cost, "preparationCost");
}
void MapRouting::loadGradient(GAGCore::InputStream* stream,Uint16*& field,size_t cells,bool packed,int legacyCost)
{
    if(legacyCost<0) {
        const auto key=gradientFieldKey(&field);
        legacyCost=key?int(key->swim):Map::SWIM_CLASS_EVEN;
    }
    auto restored=loadGradientCells(stream,cells,packed);
    if(restored) {
        const int cost=gradientRuntime->loadingGradientVersion>=FILE_FORMAT_VERSION_ROUTING_RATIO_POLICY ? stream->readUint8("preparationCost") : legacyCost;
        if(cost<0 || cost>=MOVEMENT_CLASS_COUNT || movementAccessFromLegacy(cost)!=movementAccessFromLegacy(legacyCost))throw std::runtime_error("Invalid field preparation cost");
        recordFieldCost(restored.get(),cost);
    }
    recordFieldCost(field,-1);
    delete[] field;
    field=restored.release();
}

void MapRouting::saveBuildingGradientPipeline(GAGCore::OutputStream *stream) const
{
	static_assert(BuildingGradientJobPipeline::MaxDelay *
		BuildingGradientJobPipeline::MaxJobsPerTeamPerTick * TEAM_MAX_COUNT <= 65535);
	auto &rt=*gradientRuntime;
	stream->writeEnterSection("buildingGradientPipeline");
	stream->writeUint8(rt.buildings.delayTicks(), "delay");
	stream->writeEnterSection("queue");
	stream->writeUint32(rt.buildingRequests.size(), "count");
	unsigned index=0;
	for (const auto &request : rt.buildingRequests)
	{
		const Building *b=buildingGradientDestination(request.team, request.building, request.identity);
		const bool stale=request.stale || !b || b->refreshEpoch[request.slot]!=request.epoch;
		stream->writeEnterSection(index++);
		stream->writeUint8(request.team, "team");
		stream->writeUint16(request.building, "building");
		stream->writeUint32(request.identity, "identity");
		stream->writeUint8(request.slot, "slot");
		stream->writeUint8(stale, "stale");
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();
	stream->writeEnterSection("pending");
	stream->writeUint16(rt.buildings.pendingCount(), "count");
	index=0;
	rt.buildings.visitPending([&](BuildingGradientJobPipeline::Job &job, unsigned remaining) {
		auto &p=job.payload;
		const Building *b=buildingGradientDestination(p.team, p.buildingId, p.scriptIdentity);
		const bool superseded=job.superseded || !b || b->refreshEpoch[p.slot]!=p.epoch;
		if (!superseded && p.search && !p.locked) p.search->finish();
		stream->writeEnterSection(index++);
		stream->writeUint8(p.team, "team");
		stream->writeUint16(p.buildingId, "building");
		stream->writeUint32(p.scriptIdentity, "identity");
		stream->writeUint8(p.slot, "slot");
		stream->writeUint32(p.captureTick, "captured");
		stream->writeUint32(p.generation, "generation");
		stream->writeUint8(remaining, "remaining");
		stream->writeUint8(superseded, "superseded");
		stream->writeUint8(p.locked, "locked");
		stream->writeUint8(p.resourceState, "resourceState");
		saveGradient(stream, superseded ? nullptr : p.data.get(), map.size,p.swim);
		stream->writeLeaveSection();
	});
	stream->writeLeaveSection();
	stream->writeLeaveSection();
}

void MapRouting::loadBuildingGradientPipeline(GAGCore::InputStream *stream, bool packed, int versionMinor)
{
    gradientRuntime->loadingGradientVersion=versionMinor;
	auto &rt=*gradientRuntime;
	stream->readEnterSection("buildingGradientPipeline");
	const unsigned delay=stream->readUint8("delay");
	stream->readEnterSection("queue");
	const unsigned requests=hasInitialBuildingGradient(versionMinor) ? stream->readUint32("count") : stream->readUint16("count");
	if (requests>GradientRuntime::BuildingRequestLimit) throw std::runtime_error("Too many saved building gradient requests");
	ensureBuildingGradientPipeline();
	// An empty pipeline carries no deadlines, so it follows the header even when
	// the saved delay predates a fork or a header change; saved work must match.
	const bool otherDelay=delay!=rt.buildings.delayTicks();
	if (otherDelay && requests)
		throw std::runtime_error("Saved building gradient delay does not match the match rules");
	if (requests && !buildingGradientPipelineActive())
		throw std::runtime_error("Saved building gradient requests require the pipeline");
	const auto validDestination=[&](unsigned team, unsigned building, unsigned slot) {
		if (team>=unsigned(map.game->teamsCount()) || building>=unsigned(Building::MAX_COUNT) || slot>=unsigned(BUILDING_GRADIENT_COUNT))
			throw std::runtime_error("Invalid saved building gradient destination");
	};
	for (unsigned i=0; i<requests; ++i)
	{
		stream->readEnterSection(i);
		GradientRuntime::BuildingRequest request;
		request.team=stream->readUint8("team");
		request.building=stream->readUint16("building");
		request.identity=stream->readUint32("identity");
		request.slot=stream->readUint8("slot");
		if (!hasUnifiedMovement(versionMinor)) {
            const unsigned savedClasses=versionMinor>=FILE_FORMAT_VERSION_UNIT_CATALOG ? SWIM_CLASS_COUNT : LEGACY_SWIM_CLASS_COUNT;
			if (request.slot>=BUILDING_ROUTE_COUNT*savedClasses) throw std::runtime_error("Invalid saved building gradient destination");
			request.slot=(request.slot/savedClasses)*MOVEMENT_CLASS_COUNT+request.slot%savedClasses;
		}
		request.stale=loadFlag(stream, "stale");
		stream->readLeaveSection();
		validDestination(request.team, request.building, request.slot);
		Building *b=buildingGradientDestination(request.team, request.building, request.identity);
		if (!b) request.stale=true;
		if (!request.stale)
		{
			if (b->refreshRequested.test(request.slot)) throw std::runtime_error("Duplicate saved building gradient request");
			request.epoch=b->refreshEpoch[request.slot];
			b->refreshRequested.set(request.slot);
		}
		rt.buildingRequests.push_back(request);
	}
	stream->readLeaveSection();
	stream->readEnterSection("pending");
	const unsigned count=versionMinor >= FILE_FORMAT_VERSION_TEAM_BUILDING_GRADIENT_QUOTA
		? stream->readUint16("count") : stream->readUint8("count");
	if (count > rt.buildings.delayTicks()*BuildingGradientJobPipeline::MaxJobsPerTeamPerTick*TEAM_MAX_COUNT)
		throw std::runtime_error("Invalid saved building gradient pending count");
	if (otherDelay && count)
		throw std::runtime_error("Saved building gradient delay does not match the match rules");
	for (unsigned i=0; i<count; ++i)
	{
		stream->readEnterSection(i);
		building_gradient::Job p;
		p.team=stream->readUint8("team");
		p.buildingId=stream->readUint16("building");
		p.scriptIdentity=stream->readUint32("identity");
		p.slot=stream->readUint8("slot");
		if (!hasUnifiedMovement(versionMinor)) {
            const unsigned savedClasses=versionMinor>=FILE_FORMAT_VERSION_UNIT_CATALOG ? SWIM_CLASS_COUNT : LEGACY_SWIM_CLASS_COUNT;
			if (p.slot>=BUILDING_ROUTE_COUNT*savedClasses) throw std::runtime_error("Invalid saved building gradient destination");
			p.slot=(p.slot/savedClasses)*MOVEMENT_CLASS_COUNT+p.slot%savedClasses;
		}
		validDestination(p.team, p.buildingId, p.slot);
		p.swim=p.slot%MOVEMENT_CLASS_COUNT;
		p.route=BuildingRoute(p.slot/MOVEMENT_CLASS_COUNT);
		p.captureTick=stream->readUint32("captured");
		p.generation=stream->readUint32("generation");
		const unsigned remaining=stream->readUint8("remaining");
		bool superseded=loadFlag(stream, "superseded");
		p.locked=loadFlag(stream, "locked");
		p.resourceState=stream->readUint8("resourceState");
		if (p.resourceState>2) throw std::runtime_error("Invalid saved resource state");
		Uint16 *field=nullptr;
		loadGradient(stream, field, map.size, packed,p.swim);
        p.swim=publishedCostClass(field,p.swim);
        recordFieldCost(field,-1);
		p.data.reset(field);
		stream->readLeaveSection();
		if (!superseded && !p.data) throw std::runtime_error("Missing saved building gradient result");
		Building *b=buildingGradientDestination(p.team, p.buildingId, p.scriptIdentity);
		if (!b) superseded=true;
		if (!superseded)
		{
			if (b->refreshRequested.test(p.slot)) throw std::runtime_error("Duplicate saved building gradient job");
			p.epoch=b->refreshEpoch[p.slot];
			b->refreshRequested.set(p.slot);
		}
		rt.buildings.restoreCompleted(remaining, superseded, std::move(p));
	}
	stream->readLeaveSection();
	stream->readLeaveSection();
}

// Cached routing fields deliberately lag map edits. Recomputing them on load
// changes decisions before their scheduled refresh, even with an identical RNG.
void Map::saveRuntimeState(GAGCore::OutputStream *stream) const
{
	// A header changed since the last tick (a fork) reconfigures an empty pipeline first.
	const_cast<Map*>(this)->routing().ensureBuildingGradientPipeline();
	stream->writeEnterSection("mapRuntime");
	stream->writeUint8(fogOfWar == fogOfWarA.data(), "fogIsA");
	stream->writeUint32(topologyGeneration, "topologyGeneration");
	stream->writeEnterSection("cells");
    if(GAGCore::PackedArray::binary(stream))
    {
        GAGCore::PackedArray::write<Uint8>(stream,size,[&](size_t i){return occupancyCells[i].immobileUnit;});
        GAGCore::PackedArray::write<Uint32>(stream,size,[&](size_t i){return fogOfWarA[i];});
        GAGCore::PackedArray::write<Uint32>(stream,size,[&](size_t i){return fogOfWarB[i];});
    }
    else for (size_t i=0; i<size; ++i)
	{
		stream->writeEnterSection(i);
		stream->writeUint8(occupancyCells[i].immobileUnit, "immobileUnit");
		stream->writeUint32(fogOfWarA[i], "fogA");
		stream->writeUint32(fogOfWarB[i], "fogB");
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();
	stream->writeEnterSection("teams");
	for (int t=0; t<game->teamsCount(); ++t)
	{
		stream->writeEnterSection(t);
		stream->writeEnterSection("claims");
        if(GAGCore::PackedArray::binary(stream)) GAGCore::PackedArray::write<Uint16>(stream,size,[&](size_t i){return clearingAreaClaims[t][i];});
        else for (size_t i=0; i<size; ++i)
		{
			stream->writeEnterSection(i);
			stream->writeUint16(clearingAreaClaims[t][i], "claim");
			stream->writeLeaveSection();
		}
		stream->writeLeaveSection();
		stream->writeEnterSection("swimClasses");
		for (int sw=0; sw<MOVEMENT_CLASS_COUNT; ++sw)
		{
			stream->writeEnterSection(sw);
			stream->writeEnterSection("resources");
			for (int r=0; r<MaterialSlotCount; ++r)
			{
				stream->writeEnterSection(r);
				routing().saveGradient(stream, routing().materialGradients[t][r][sw], size, routing().publishedCostClass(routing().materialGradients[t][r][sw], sw));
				stream->writeUint8(routing().materialGradientStale[t][r][sw], "suspendedStale");
				// Format178 has no round-visitation state for any family.
				// The "with markets" twin is runtime state like its plain gradient:
				// a resumed game must walk the same field it left. Its own section:
				// the text format keys tiles by section name, and the plain
				// gradient's tiles live in this one.
				stream->writeEnterSection("markets");
				routing().saveGradient(stream, routing().marketMaterialGradients[t][r][sw], size, routing().publishedCostClass(routing().marketMaterialGradients[t][r][sw], sw));
				stream->writeUint8(routing().marketMaterialGradientStale[t][r][sw], "suspendedStale");
				stream->writeLeaveSection();
				stream->writeLeaveSection();
			}
			stream->writeLeaveSection();
			stream->writeEnterSection("forbidden");
			routing().saveGradient(stream, routing().forbiddenGradient[t][sw], size, routing().publishedCostClass(routing().forbiddenGradient[t][sw], sw));
			stream->writeUint8(routing().forbiddenGradientStale[t][sw], "suspendedStale");
			stream->writeLeaveSection();
			stream->writeEnterSection("guard");
			routing().saveGradient(stream, routing().guardAreasGradient[t][sw], size, routing().publishedCostClass(routing().guardAreasGradient[t][sw], sw));
			stream->writeUint8(routing().guardGradientStale[t][sw], "suspendedStale");

			stream->writeLeaveSection();
			stream->writeEnterSection("clear");
			routing().saveGradient(stream, routing().clearAreasGradient[t][sw], size, routing().publishedCostClass(routing().clearAreasGradient[t][sw], sw));
			stream->writeUint8(routing().clearGradientStale[t][sw], "suspendedStale");

			stream->writeLeaveSection();
			stream->writeLeaveSection();
		}
		stream->writeLeaveSection();
		stream->writeEnterSection("buildings");
		for (auto *building : game->teams[t]->liveBuildings.entries())
		{
			stream->writeEnterSection(Building::GIDtoID(building->gid));
			for (int sw=0; sw<MOVEMENT_CLASS_COUNT; ++sw)
			{
				stream->writeEnterSection(sw);
				// Materialize the old full-field representation from its frozen inputs.
				// This changes no routing answers, timestamps, RNG or save bytes.
                // Obsolete wire slots are empty placeholders, not aliases of
                // the live amphibious search. Finish each live field once.
                const auto access=movementAccessFromLegacy(sw);
                if(accessClass(access)==sw)
                    routing().finishBuildingGradient(building, access, BuildingRoute::Footprint);
				routing().saveGradient(stream, building->globalGradient[sw], size, routing().publishedCostClass(building->globalGradient[sw], sw));
				stream->writeUint8(building->dirtyGradient[sw], "dirty");
				stream->writeUint32(building->lastGlobalGradientUpdateStepCounter[sw], "lastUpdate");
				stream->writeUint32(building->gradientGeneration[sw], "generation");
				stream->writeLeaveSection();
			}
			stream->writeEnterSection("gradientUse");
			for (int sw=0; sw<MOVEMENT_CLASS_COUNT; ++sw)
			{
				stream->writeEnterSection(sw);
				stream->writeUint32(building->globalGradientUsedStep[sw], "usedStep");
				stream->writeLeaveSection();
			}
			stream->writeLeaveSection();
			stream->writeEnterSection("access");
			for (int sw=0; sw<SWIM_VARIANT_COUNT; ++sw)
			{
				stream->writeEnterSection(sw);
				stream->writeUint8(building->isLocked(sw), "locked");
				stream->writeUint8(building->anyResourceToClear[sw], "resourceState");
				stream->writeLeaveSection();
			}
			stream->writeLeaveSection();
			stream->writeEnterSection("routes");
			for (int profile=1; profile<BUILDING_ROUTE_COUNT; ++profile)
			{
				stream->writeEnterSection(profile);
				for (int sw=0; sw<MOVEMENT_CLASS_COUNT; ++sw)
				{
					stream->writeEnterSection(sw);
					const int slot=profile*MOVEMENT_CLASS_COUNT+sw;
                    const auto access=movementAccessFromLegacy(sw);
                    if(accessClass(access)==sw)
                        routing().finishBuildingGradient(building, access, BuildingRoute(profile));
					routing().saveGradient(stream, building->globalGradient[slot], size, routing().publishedCostClass(building->globalGradient[slot], sw));
					stream->writeUint8(building->dirtyGradient[slot], "dirty");
					stream->writeUint32(building->lastGlobalGradientUpdateStepCounter[slot], "lastUpdate");
					stream->writeUint32(building->gradientGeneration[slot], "generation");
					stream->writeUint32(building->globalGradientUsedStep[slot], "usedStep");
					stream->writeLeaveSection();
				}
				for (int sw=0; sw<SWIM_VARIANT_COUNT; ++sw)
					stream->writeUint8(building->isLocked(profile*SWIM_VARIANT_COUNT+sw), sw==3?"airLocked":sw==2?"waterOnlyLocked":sw ? "swimLocked" : "walkLocked");
				stream->writeLeaveSection();
			}
			stream->writeLeaveSection();
			stream->writeLeaveSection();
		}
		stream->writeLeaveSection();
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();
	routing().saveMaterialRoutingCache(stream);
	stream->writeEnterSection("gradientPipeline");
	stream->writeUint8(routing().gradientRuntime->pipeline.enabled() ? routing().gradientRuntime->pipeline.delayTicks() : 8, "delay");
	stream->writeUint32(routing().gradientRuntime->pipeline.pendingCount(), "count");
	unsigned index=0;
	routing().gradientRuntime->pipeline.visitPendingSnapshots([&](const GradientPipeline::PendingSnapshot &snapshot) {
		const unsigned destination=routing().gradientDestination(snapshot.slot);

		stream->writeEnterSection(index++);
		stream->writeUint32(destination, "destination");
		stream->writeUint8(snapshot.remaining, "remaining");
		stream->writeUint8(snapshot.superseded, "superseded");
        stream->writeUint8(snapshot.adaptiveKey.has_value(),"hasAdaptiveKey");
        if(snapshot.adaptiveKey) {
            stream->writeUint32(snapshot.adaptiveKey->packed(),"adaptiveKey");
            snapshot.adaptiveCapture.save(stream);
            stream->writeUint32(snapshot.preparedGoalCount,"preparedGoalCount");
            stream->writeUint8(snapshot.legacyAssociation,"legacyAssociation");
        }
		routing().saveGradient(stream, snapshot.data, size,snapshot.swim);
        saveDestinations(stream,snapshot.destinations.get(),size);
		stream->writeLeaveSection();
	});
    stream->writeUint32(routing().gradientRuntime->fieldRequests.size(),"requests");
    // Pending jobs above also use numeric sections. Keep demand entries in a
    // distinct namespace: text streams address fields by their complete path.
    stream->writeEnterSection("queuedRequests");
    unsigned queuedIndex=0;
    for (const auto& queued:routing().gradientRuntime->fieldRequests) {
        stream->writeEnterSection(queuedIndex++);
        stream->writeUint32(routing().gradientDestination(queued.slot),"destination");
        stream->writeUint8(unsigned(queued.request.kind),"kind");
        stream->writeUint8(queued.request.team,"team"); stream->writeUint8(queued.request.material,"material");
        stream->writeUint8(queued.request.swim,"swim"); stream->writeSint32(queued.request.consumer,"consumer");
        stream->writeUint8(queued.request.modes,"modes"); stream->writeUint8(queued.request.excludesShared,"excludesShared");
        stream->writeUint8(queued.request.destinations,"destinations");
        stream->writeLeaveSection();
    }
	stream->writeLeaveSection();
	stream->writeLeaveSection();
	// New family inventories are written above; continuation fields follow.

	routing().saveBuildingGradientPipeline(stream);
    routing().gradientRuntime->growth.save(stream,game->stepCounter);
    // Added in format 167, after all map-job state. Format 166 already carries
    // intrusive population order but has no observation phase markers.
    stream->writeUint8(routing().gradientRuntime->worldResultsPublishedTick.has_value(), "worldResultsPublished");
    stream->writeUint32(routing().gradientRuntime->worldResultsPublishedTick.value_or(0), "worldResultsPublishedTick");
    stream->writeUint8(routing().gradientRuntime->worldWorkSubmittedTick.has_value(), "worldWorkSubmitted");
    stream->writeUint32(routing().gradientRuntime->worldWorkSubmittedTick.value_or(0), "worldWorkSubmittedTick");
    routing().gradientRuntime->adaptive.save(stream);
    stream->writeEnterSection("materialDestinations");
    stream->writeUint8(routing().gradientRuntime->materialDestinationsEnabled,"enabled");
    saveDestinationSequence(stream,routing().gradientRuntime->pipeline.destinationPublicationSequence());
    struct Saved { unsigned id; std::shared_ptr<const gradient_kernel::OwnedDestinations> planes; Uint64 generation; };
    std::vector<Saved> fields;
    routing().gradientRuntime->pipeline.visitPublishedDestinations([&](auto* slot,auto planes,auto generation) {
        fields.push_back({routing().gradientDestination(slot),std::move(planes),generation});
    });
    std::sort(fields.begin(),fields.end(),[](const auto& a,const auto& b){return a.id<b.id;});
    stream->writeUint32(fields.size(),"count");
    for (unsigned i=0;i<fields.size();++i) {
        stream->writeEnterSection(i); stream->writeUint32(fields[i].id,"destination");
        saveDestinationSequence(stream,fields[i].generation); saveDestinations(stream,fields[i].planes.get(),size);
        stream->writeLeaveSection();
    }
    stream->writeLeaveSection();
    saveActiveClaimRoutes(stream);
	stream->writeLeaveSection();
}

void Map::loadRuntimeState(GAGCore::InputStream *stream, Sint32 versionMinor)
{
    GAGCore::BinaryInputStream::CheckedReads checked(stream);
    routing().gradientRuntime->loadingGradientVersion=versionMinor;
	const unsigned savedSwimClasses=hasUnifiedMovement(versionMinor)?MOVEMENT_CLASS_COUNT:versionMinor>=FILE_FORMAT_VERSION_UNIT_CATALOG?SWIM_CLASS_COUNT:LEGACY_SWIM_CLASS_COUNT;
	const unsigned savedAccessVariants=hasUnifiedMovement(versionMinor)?SWIM_VARIANT_COUNT:versionMinor>=FILE_FORMAT_VERSION_UNIT_CATALOG?3:2;
	invalidateResourceSeeds();
    const bool packed=versionMinor>=FILE_FORMAT_VERSION_COMPACT_STATE && GAGCore::PackedArray::binary(stream);
    std::vector<std::pair<GradientFieldKey,LegacyResourceGradientState::Capture>> legacyPendingCaptures;
    bool hasPendingDestinations=false;
	routing().gradientRuntime->preparations.clear();
    routing().gradientRuntime->fieldRequests.clear();
    routing().gradientRuntime->adaptive={};
    routing().gradientRuntime->marketTargets={};
    routing().gradientRuntime->pipeline.reset();
    routing().gradientRuntime->materialDestinationsEnabled=false;
    routing().resetBuildingGradientPipeline();
	for (int t=0; t<game->teamsCount(); ++t)
		for (auto *building : game->teams[t]->liveBuildings.entries()) building->refreshRequested.reset();
	stream->readEnterSection("mapRuntime");
	const bool fogIsA=loadFlag(stream,"fogIsA");
	if (versionMinor>=FILE_FORMAT_VERSION_TOPOLOGY_GENERATION)
		topologyGeneration=stream->readUint32("topologyGeneration");
	fogOfWar=fogIsA ? fogOfWarA.data() : fogOfWarB.data();
	stream->readEnterSection("cells");
    if(packed)
    {
        GAGCore::PackedArray::read<Uint8>(stream,size,[&](size_t i,Uint8 v){occupancyCells[i].immobileUnit=v;});
        GAGCore::PackedArray::read<Uint32>(stream,size,[&](size_t i,Uint32 v){fogOfWarA[i]=v;});
        GAGCore::PackedArray::read<Uint32>(stream,size,[&](size_t i,Uint32 v){fogOfWarB[i]=v;});
    }
    else for (size_t i=0; i<size; ++i)
	{
		stream->readEnterSection(i);
		occupancyCells[i].immobileUnit=stream->readUint8("immobileUnit");
		fogOfWarA[i]=stream->readUint32("fogA");
		fogOfWarB[i]=stream->readUint32("fogB");
		stream->readLeaveSection();
	}
	stream->readLeaveSection();
	// Immobile occupancy and both fog planes were replaced wholesale.
	occupancyChanges.markAll(); visibilityChanges.markAll();
	stream->readEnterSection("teams");
	for (int t=0; t<game->teamsCount(); ++t)
	{
		stream->readEnterSection(t);
		stream->readEnterSection("claims");
		const auto storeClaim = [&](size_t i, Uint16 gid) {
			// A legacy claim may refer to a formerly occupied slot, but its
			// encoded team must match the plane that indexes local units.
			if (gid != NOGUID && gid / Unit::MAX_COUNT != t)
				throw std::runtime_error("Invalid saved clearing claim owner");
			clearingAreaClaims[t][i] = gid;
		};
        if(packed) GAGCore::PackedArray::read<Uint16>(stream,size,storeClaim);
        else for (size_t i=0; i<size; ++i)
		{
			stream->readEnterSection(i);
			storeClaim(i, stream->readUint16("claim"));
			stream->readLeaveSection();
		}
		stream->readLeaveSection();
		stream->readEnterSection("swimClasses");
		for (int sw=0; sw<savedSwimClasses; ++sw)
		{
			stream->readEnterSection(sw);
			stream->readEnterSection("resources");
			for (int r=0; r<MaterialSlotCount; ++r)
			{
				stream->readEnterSection(r);
				routing().loadGradient(stream, routing().materialGradients[t][r][sw], size, packed);
				routing().materialGradientStale[t][r][sw]=hasAdaptiveGradientState(versionMinor,game->mapHeader.privateAdaptive174) && loadFlag(stream,"suspendedStale");
                if(versionMinor<FILE_FORMAT_VERSION_UNIFIED_GRADIENTS) (void)loadFlag(stream,"updated");
				if (versionMinor >= FILE_FORMAT_VERSION_MARKET_GRADIENTS)
				{
					stream->readEnterSection("markets");
					routing().loadGradient(stream, routing().marketMaterialGradients[t][r][sw], size, packed);
					routing().marketMaterialGradientStale[t][r][sw]=hasAdaptiveGradientState(versionMinor,game->mapHeader.privateAdaptive174) && loadFlag(stream,"suspendedStale");
                    bool legacyDirty=false;
                    if(versionMinor<FILE_FORMAT_VERSION_UNIFIED_GRADIENTS) {legacyDirty=loadFlag(stream,"dirty");(void)loadFlag(stream,"updated");}
                    if(legacyDirty) {
                        const GradientFieldKey key{GradientFieldFamily::Markets,Uint8(t),Uint8(sw),Uint8(r)};
                        if(r<MaterialCount) routing().gradientRuntime->adaptive.enroll(key).reactive=true;
                    }
					stream->readLeaveSection();
					if (!routing().marketsV2Enabled() && (routing().marketMaterialGradients[t][r][sw] || legacyDirty))
						throw std::runtime_error("Market routing state requires Markets V2");
				}
				stream->readLeaveSection();
			}
			stream->readLeaveSection();
			stream->readEnterSection("forbidden");
			routing().loadGradient(stream, routing().forbiddenGradient[t][sw], size, packed);
			routing().forbiddenGradientStale[t][sw]=hasAdaptiveGradientState(versionMinor,game->mapHeader.privateAdaptive174) && loadFlag(stream,"suspendedStale");
			stream->readLeaveSection();
			stream->readEnterSection("guard");
			routing().loadGradient(stream, routing().guardAreasGradient[t][sw], size, packed);
			routing().guardGradientStale[t][sw]=hasAdaptiveGradientState(versionMinor,game->mapHeader.privateAdaptive174) && loadFlag(stream,"suspendedStale");
            if(versionMinor<FILE_FORMAT_VERSION_UNIFIED_GRADIENTS) (void)loadFlag(stream,"updated");
			stream->readLeaveSection();
			stream->readEnterSection("clear");
			routing().loadGradient(stream, routing().clearAreasGradient[t][sw], size, packed);
			routing().clearGradientStale[t][sw]=hasAdaptiveGradientState(versionMinor,game->mapHeader.privateAdaptive174) && loadFlag(stream,"suspendedStale");
            if(versionMinor<FILE_FORMAT_VERSION_UNIFIED_GRADIENTS) (void)loadFlag(stream,"updated");
			stream->readLeaveSection();
			stream->readLeaveSection();
		}
		stream->readLeaveSection();
		stream->readEnterSection("buildings");
		for (auto *building : game->teams[t]->liveBuildings.entries())
		{
			stream->readEnterSection(Building::GIDtoID(building->gid));
			const BuildingRoute savedRoute = versionMinor >= FILE_FORMAT_VERSION_BUILDING_CATALOG ? BuildingRoute::Footprint : BuildingRoute::Automatic;
			for (int sw=0; sw<savedSwimClasses; ++sw)
			{
				stream->readEnterSection(sw);
				// Existing saves contain complete fields; discard any previous queue
				// before replacing its buffer, including when reusing a loaded object.
				building->globalGradientSearch[building->routeSlot(sw, savedRoute)].reset();
				routing().loadGradient(stream, building->globalGradient[building->routeSlot(sw, savedRoute)], size, packed,sw);
				building->dirtyGradient[building->routeSlot(sw, savedRoute)]=loadFlag(stream,"dirty");
				building->lastGlobalGradientUpdateStepCounter[building->routeSlot(sw, savedRoute)]=stream->readUint32("lastUpdate");
				// An older save restored its fields as current; keep them so.
				building->gradientGeneration[building->routeSlot(sw, savedRoute)]=versionMinor>=FILE_FORMAT_VERSION_TOPOLOGY_GENERATION
					? stream->readUint32("generation") : topologyGeneration;
				stream->readLeaveSection();
			}
			if (versionMinor >= FILE_FORMAT_VERSION_GREEDY_FETCHING)
			{
				stream->readEnterSection("gradientUse");
				for (int sw=0; sw<savedSwimClasses; ++sw)
				{
					stream->readEnterSection(sw);
					building->globalGradientUsedStep[building->routeSlot(sw, savedRoute)]=stream->readUint32("usedStep");
					stream->readLeaveSection();
				}
				stream->readLeaveSection();
			}
			else if (versionMinor >= FILE_FORMAT_VERSION_ROUND_TRIP_FIELDS)
			{
				// Formats 95-146 also carry the retired round-trip fields beside each
				// walking field's last-use step. Read and discard them; resource
				// fetching never consults one now.
				stream->readEnterSection("roundTrip");
				for (int sw=0; sw<savedSwimClasses; ++sw)
				{
					stream->readEnterSection(sw);
					building->globalGradientUsedStep[building->routeSlot(sw, savedRoute)]=stream->readUint32("usedStep");
					for (int r=0; r<MaterialSlotCount; ++r)
					{
						stream->readEnterSection(r);
						Uint16 *retired=nullptr;
						routing().loadGradient(stream, retired, size, packed);
						delete[] retired;
						stream->readUint32("step");
						stream->readUint32("usedStep");
						stream->readLeaveSection();
					}
					stream->readLeaveSection();
				}
				stream->readLeaveSection();
			}
			stream->readEnterSection("access");
			// Older records store access for the building's automatic route;
			// resolve that sentinel before indexing the concrete route rows.
			const int savedAccessBase=int(building->resolveRoute(savedRoute))*SWIM_VARIANT_COUNT;
			for (int sw=0; sw<savedAccessVariants; ++sw)
			{
				stream->readEnterSection(sw);
				building->setLocked(savedAccessBase+sw,loadFlag(stream,"locked"));
				building->anyResourceToClear[sw]=stream->readUint8("resourceState");
				if (building->anyResourceToClear[sw]>2) throw std::runtime_error("Invalid saved resource state");
				stream->readLeaveSection();
			}
			stream->readLeaveSection();
			if (versionMinor >= FILE_FORMAT_VERSION_BUILDING_CATALOG)
			{
				stream->readEnterSection("routes");
				for (int profile=1; profile<BUILDING_ROUTE_COUNT; ++profile)
				{
					stream->readEnterSection(profile);
					for (int sw=0; sw<savedSwimClasses; ++sw)
					{
						stream->readEnterSection(sw);
						const int slot=profile*MOVEMENT_CLASS_COUNT+sw;
						building->globalGradientSearch[slot].reset();
						routing().loadGradient(stream, building->globalGradient[slot], size, packed,slot%MOVEMENT_CLASS_COUNT);
						building->dirtyGradient[slot]=loadFlag(stream,"dirty");
						building->lastGlobalGradientUpdateStepCounter[slot]=stream->readUint32("lastUpdate");
						building->gradientGeneration[slot]=stream->readUint32("generation");
						building->globalGradientUsedStep[slot]=stream->readUint32("usedStep");
						stream->readLeaveSection();
					}
					for (int sw=0; sw<savedAccessVariants; ++sw)
						building->setLocked(profile*SWIM_VARIANT_COUNT+sw,loadFlag(stream, sw==3?"airLocked":sw==2?"waterOnlyLocked":sw ? "swimLocked" : "walkLocked"));
					stream->readLeaveSection();
				}
				stream->readLeaveSection();
			}
			stream->readLeaveSection();
		}
		stream->readLeaveSection();
		stream->readLeaveSection();
	}
	stream->readLeaveSection();
	if (hasDelayedGradientState(versionMinor)) {
        routing().loadMaterialRoutingCache(stream,packed,versionMinor);
    }
	if (versionMinor>=FILE_FORMAT_VERSION_GRADIENT_PIPELINE) {
		stream->readEnterSection("gradientPipeline");
		const unsigned delay=stream->readUint8("delay"), count=versionMinor>=FILE_FORMAT_VERSION_UNIFIED_GRADIENTS ? stream->readUint32("count") : hasAdaptiveGradientState(versionMinor,game->mapHeader.privateAdaptive174) ? stream->readUint16("count") : stream->readUint8("count");
		if (delay<1 || delay>16 || count>delay*(hasAdaptiveGradientState(versionMinor,game->mapHeader.privateAdaptive174) ? GradientPipeline::MaxJobsPerTick : 1)) throw std::runtime_error("Invalid saved gradient queue size");
		routing().configureGradientPipeline(2, delay);
		for (unsigned index=0; index<count; ++index) {
			stream->readEnterSection(index);
            Uint16** slot=nullptr;
            unsigned sw=0;
            if (hasDelayedGradientState(versionMinor)) {
                // New saves address fixed fields and stable cache entries in
                // one namespace. Restored outputs are already complete: their
                // swim class is not used to seed or propagate work again.
                slot=routing().gradientDestination(stream->readUint32("destination"),savedSwimClasses);
            } else {
                // Keep the historical packed destination layout and validation
                // separate; old saves precede forbidden and consumer tickets.
                const unsigned destination=stream->readUint16("destination");
                sw=destination%savedSwimClasses;
                const unsigned marketBase=Team::MAX_COUNT*(MaterialSlotCount+2)*savedSwimClasses;
                const bool market=destination>=marketBase;
                if (market && (versionMinor<FILE_FORMAT_VERSION_MARKET_GRADIENTS || !routing().marketsV2Enabled()))
                    throw std::runtime_error("Invalid saved gradient destination");
                const unsigned encoded=market ? destination-marketBase : destination;
                const unsigned kinds=market ? MaterialSlotCount : MaterialSlotCount+2;
                const unsigned kind=(encoded/savedSwimClasses)%kinds;
                const unsigned team=encoded/(savedSwimClasses*kinds);
                if (team>=static_cast<unsigned>(game->teamsCount()))
                    throw std::runtime_error("Invalid saved gradient team");
                slot=market ? &routing().marketMaterialGradients[team][kind][sw]
                    : kind<MaterialSlotCount ? &routing().materialGradients[team][kind][sw]
                    : kind==MaterialSlotCount ? &routing().guardAreasGradient[team][sw] : &routing().clearAreasGradient[team][sw];
            }
			const unsigned remaining=stream->readUint8("remaining");
			const bool superseded=loadFlag(stream,"superseded");
            std::optional<GradientFieldKey> adaptiveKey;
            AdaptiveGradientState::Capture adaptiveCapture;
            Uint32 preparedGoalCount=0;bool legacyAssociation=false;
            if(versionMinor>=FILE_FORMAT_VERSION_UNIFIED_GRADIENTS) {
                if(loadFlag(stream,"hasAdaptiveKey")) {
                    adaptiveKey=GradientFieldKey::unpack(stream->readUint32("adaptiveKey"));
                    if(!adaptiveKey->valid(game->teamsCount(),MOVEMENT_CLASS_COUNT,MaterialCount) || routing().gradientFieldDestination(*adaptiveKey)!=slot)
                        throw std::runtime_error("Invalid adaptive gradient pending identity");
                    adaptiveCapture=AdaptiveGradientState::Capture::load(stream);
                    preparedGoalCount=stream->readUint32("preparedGoalCount");
                    legacyAssociation=loadFlag(stream,"legacyAssociation");
                    if(legacyAssociation && adaptiveCapture.known)throw std::runtime_error("Invalid known legacy gradient association");
                    if(preparedGoalCount>size || adaptiveCapture.goalCount>size)throw std::runtime_error("Invalid adaptive goal count");
                }
                if(adaptiveKey!=routing().gradientFieldKey(slot))throw std::runtime_error("Missing adaptive gradient pending identity");
            } else if (hasAdaptiveGradientState(versionMinor,game->mapHeader.privateAdaptive174)) {
                const auto capture=LegacyResourceGradientState::Capture::load(stream,versionMinor);
                if (capture.sources.count>size) throw std::runtime_error("Invalid saved gradient source count");
                const auto key=routing().gradientFieldKey(slot);
                if(!superseded && capture.contradictionKnown && key && key->family==GradientFieldFamily::Materials && key->swim<SWIM_CLASS_COUNT)
                    legacyPendingCaptures.emplace_back(*key,capture);
            }
			Uint16 *field=nullptr;
			routing().loadGradient(stream, field, size, packed,routing().gradientFieldKey(slot)?int(routing().gradientFieldKey(slot)->swim):int(sw));
			const int capturedCost=routing().publishedCostClass(field,int(sw));
            routing().recordFieldCost(field,-1);
            std::unique_ptr<Uint16[]> restoredCosts(field);
            auto destinations=versionMinor>=FILE_FORMAT_VERSION_RESOURCE_CLAIMS ? loadDestinations(stream,field,size,w,h,packed) : nullptr;
            hasPendingDestinations=hasPendingDestinations || bool(destinations);
            if (destinations && ((!adaptiveKey && std::none_of(routing().gradientRuntime->materialFields.begin(),routing().gradientRuntime->materialFields.end(),[&](const auto& entry){return &entry.second.published==slot;})) || (adaptiveKey && adaptiveKey->family!=GradientFieldFamily::Materials && adaptiveKey->family!=GradientFieldFamily::Markets)))
                throw std::runtime_error("Destinations on non-material pending field");
			routing().gradientRuntime->pipeline.restoreCompleted({slot, capturedCost, remaining,
				superseded, std::move(restoredCosts),adaptiveKey,adaptiveCapture,preparedGoalCount,legacyAssociation,std::move(destinations)});
			stream->readLeaveSection();
		}
        if (hasDelayedGradientState(versionMinor)) {
            const auto count=stream->readUint32("requests");
            if (count>Team::MAX_COUNT*(2*MaterialSlotCount+3)*MOVEMENT_CLASS_COUNT+routing().gradientRuntime->materialFields.size()) throw std::runtime_error("Invalid gradient request count");
            stream->readEnterSection("queuedRequests");
            for (unsigned i=0;i<count;++i) {
                stream->readEnterSection(i);
                auto* slot=routing().gradientDestination(stream->readUint32("destination"),savedSwimClasses);
                gradient_preparation::Request request;
                const auto kind=stream->readUint8("kind"); request.kind=static_cast<gradient_preparation::Kind>(kind);
                request.team=stream->readUint8("team"); request.material=stream->readUint8("material"); request.swim=stream->readUint8("swim");
                request.consumer=stream->readSint32("consumer"); request.modes=stream->readUint8("modes"); request.excludesShared=loadFlag(stream,"excludesShared");
                if (versionMinor>=FILE_FORMAT_VERSION_RESOURCE_CLAIMS) request.destinations=loadFlag(stream,"destinations");
                if (kind>unsigned(gradient_preparation::Kind::Forbidden) || request.team>=game->teamsCount() || request.material>=MaterialCount || request.swim>=savedSwimClasses || request.modes>3)
                    throw std::runtime_error("Invalid gradient request");
                if (request.destinations && request.kind!=gradient_preparation::Kind::Materials && request.kind!=gradient_preparation::Kind::Markets) throw std::runtime_error("Destinations on non-material request");
                Uint16** expected=nullptr;
                using Kind=gradient_preparation::Kind;
                if (request.kind==Kind::Materials) expected=&routing().materialGradients[request.team][request.material][request.swim];
                else if (request.kind==Kind::Forbidden) expected=&routing().forbiddenGradient[request.team][request.swim];
                else if (request.kind==Kind::Guard) expected=&routing().guardAreasGradient[request.team][request.swim];
                else if (request.kind==Kind::Clear) expected=&routing().clearAreasGradient[request.team][request.swim];
                else {
                    expected=&routing().marketMaterialGradients[request.team][request.material][request.swim];
                    for (auto& [key,entry]:routing().gradientRuntime->materialFields)
                        if (&entry.published==slot && entry.team==request.team && entry.resource==request.material
                            && entry.swim==request.swim && entry.consumer==request.consumer && entry.modes==request.modes) expected=slot;
                }
                if (expected!=slot || (request.kind!=Kind::Markets && (request.consumer!=-1 || request.modes!=1 || request.excludesShared)))
                    throw std::runtime_error("Saved gradient request does not match its destination");
                for (const auto& existing:routing().gradientRuntime->fieldRequests) if (existing.slot==slot) throw std::runtime_error("Duplicate gradient request");
                routing().gradientRuntime->fieldRequests.push_back({slot,request}); stream->readLeaveSection();
            }
            stream->readLeaveSection();
        }
		stream->readLeaveSection();
	}
	if (!hasDelayedGradientState(versionMinor) && versionMinor>=FILE_FORMAT_VERSION_BUILDING_CATALOG) routing().loadMaterialRoutingCache(stream,packed,versionMinor);
	// Older saves restore no scheduled building work.
	if (versionMinor>=FILE_FORMAT_VERSION_BUILDING_GRADIENT_PIPELINE) routing().loadBuildingGradientPipeline(stream,packed,versionMinor);
    if(versionMinor>=FILE_FORMAT_VERSION_INTEGRATED_RESOURCE_GROWTH || loadedHistoricalGrowthVersion || loadedLegacyGrowth144 || loadedLegacyGrowth145)
        routing().gradientRuntime->growth.load(stream,*this,game->stepCounter,loadedHistoricalGrowthVersion ? loadedHistoricalGrowthVersion : versionMinor);
    // Legacy saves were written before the old start-of-step publication. Their
    // pending outputs retain their remaining advances and publish once on entry.
    // New saves can already represent this tick's observation: do not advance
    // their local gradient clocks a second time when restoring it.
    routing().gradientRuntime->worldResultsPublishedTick.reset();
    routing().gradientRuntime->worldWorkSubmittedTick.reset();
    if (versionMinor >= FILE_FORMAT_VERSION_SINGLE_OBSERVATION) {
        const bool published = loadFlag(stream, "worldResultsPublished");
        const auto tick = stream->readUint32("worldResultsPublishedTick");
        if (published) {
            if (tick > game->stepCounter) throw std::runtime_error("Invalid saved world publication boundary");
            routing().gradientRuntime->worldResultsPublishedTick = tick;
        }
        const bool submitted = loadFlag(stream, "worldWorkSubmitted");
        const auto submittedTick = stream->readUint32("worldWorkSubmittedTick");
        if (submitted) {
            if (submittedTick > game->stepCounter || (published && submittedTick > tick))
                throw std::runtime_error("Invalid saved world submission boundary");
            routing().gradientRuntime->worldWorkSubmittedTick = submittedTick;
        }
    } else if (game->stepCounter != 0 || routing().gradientRuntime->growth.hasObservation(game->stepCounter)
        || routing().gradientRuntime->pipeline.pendingCount() || routing().gradientRuntime->buildings.pendingCount()) {
        // Old advancing steps admitted map jobs after incrementing to T. Their
        // saved outputs already belong to T, even though publication at T is
        // still due. Never replace those inputs with the newly captured world.
        // Initial legacy saves without admitted work still bootstrap normally.
        routing().gradientRuntime->worldWorkSubmittedTick = game->stepCounter;
    }
    if(versionMinor>=FILE_FORMAT_VERSION_UNIFIED_GRADIENTS) {
        routing().gradientRuntime->adaptive.load(stream,game->teamsCount(),MOVEMENT_CLASS_COUNT,MaterialCount);
        if (versionMinor>=FILE_FORMAT_VERSION_RESOURCE_CLAIMS) {
            stream->readEnterSection("materialDestinations");
            routing().gradientRuntime->materialDestinationsEnabled=loadFlag(stream,"enabled");
            routing().gradientRuntime->pipeline.restoreDestinationSequence(loadDestinationSequence(stream));
            const auto count=stream->readUint32("count");
            if (!routing().gradientRuntime->materialDestinationsEnabled && (count || hasPendingDestinations ||
                std::any_of(routing().gradientRuntime->fieldRequests.begin(),routing().gradientRuntime->fieldRequests.end(),[](const auto& queued){return queued.request.destinations;})))
                throw std::runtime_error("Destination metadata on disabled material policy");
            if (count>Team::MAX_COUNT*2*MaterialSlotCount*MOVEMENT_CLASS_COUNT+routing().gradientRuntime->materialFields.size()) throw std::runtime_error("Invalid destination field count");
            unsigned previous=0;
            for (unsigned i=0;i<count;++i) {
                stream->readEnterSection(i);
                const unsigned id=stream->readUint32("destination");
                if (i && id<=previous) throw std::runtime_error("Duplicate or unordered destination field");
                previous=id;
                auto* slot=routing().gradientDestination(id,savedSwimClasses);
                const auto key=routing().gradientFieldKey(slot);
                if ((!key && std::none_of(routing().gradientRuntime->materialFields.begin(),routing().gradientRuntime->materialFields.end(),[&](const auto& entry){return &entry.second.published==slot;})) || (key && key->family!=GradientFieldFamily::Materials && key->family!=GradientFieldFamily::Markets)) throw std::runtime_error("Destinations on non-material published field");
                const auto generation=loadDestinationSequence(stream);
                auto planes=loadDestinations(stream,*slot,size,w,h,packed);
                routing().gradientRuntime->pipeline.restorePublishedDestinations(slot,std::move(planes),generation);
                stream->readLeaveSection();
            }
            stream->readLeaveSection();
        }
    } else {
    if (hasAdaptiveGradientState(versionMinor,game->mapHeader.privateAdaptive174)) {
        LegacyResourceGradientState legacyState;
        legacyState.load(stream,game->teamsCount(),versionMinor);
        if (legacyState.initialized) {
            // A corrupted positive-stock count would underflow on the next
            // harvest. Verify once at load, preserving the saved epochs rather
            // than silently replacing simulation state with a fresh estimate.
            std::array<Uint64,MaterialCount> actual{};
            for (size_t i=0;i<size;++i)
                for (unsigned bits=materialMaskAt(i);bits;bits&=bits-1)
                    ++actual[std::countr_zero(bits)];
            for (unsigned m=0;m<MaterialCount;++m)
                if (actual[m]!=legacyState.sources[m].count) throw std::runtime_error("Invalid saved adaptive source count");
            for (const auto& [key,field]:legacyState.fields)
                if (field.serving.sources.count>size) throw std::runtime_error("Invalid saved adaptive capture count");
        }
        for(const auto& [key,capture]:legacyPendingCaptures) {
            const int legacyKey=(key.team*MaterialCount+key.material)*SWIM_CLASS_COUNT+key.swim;
            const auto field=legacyState.fields.find(legacyKey);
            if(field==legacyState.fields.end() || !field->second.validMovementCapture(capture))throw std::runtime_error("Invalid legacy pending contradiction baseline");
        }
    }

        // Legacy resource-only epochs measured a different seed population.
        // Preserve field cells/deadlines, explicitly mark new histories unknown.
        for(unsigned team=0;team<unsigned(game->teamsCount());++team)
            for(unsigned swim=0;swim<MOVEMENT_CLASS_COUNT;++swim) {
                for(unsigned material=0;material<MaterialCount;++material) {
                    if(routing().materialGradients[team][material][swim]) routing().gradientRuntime->adaptive.enroll({GradientFieldFamily::Materials,Uint8(team),Uint8(swim),Uint8(material)});
                    if(routing().marketMaterialGradients[team][material][swim]) routing().gradientRuntime->adaptive.enroll({GradientFieldFamily::Markets,Uint8(team),Uint8(swim),Uint8(material)});
                }
                for(auto family:{GradientFieldFamily::Guard,GradientFieldFamily::Clear,GradientFieldFamily::Forbidden}) {
                    const GradientFieldKey key{family,Uint8(team),Uint8(swim),GradientFieldKey::NoMaterial};
                    if(*routing().gradientFieldDestination(key)) routing().gradientRuntime->adaptive.enroll(key);
                }
            }
        routing().gradientRuntime->pipeline.associateLegacy([&](auto* slot){return routing().gradientFieldKey(slot);});
    }
    for(const auto& [key,field]:routing().gradientRuntime->adaptive.fields)
        if(key.family==GradientFieldFamily::Markets)routing().ensureGradientMarketTargets(key.team,key.material);
    // Queue associations are checked against stable identities after both field
    // state and restored outputs have been read; no pointer enters the wire.
    std::map<GradientFieldKey,unsigned> pendingKeys,queuedKeys;
    std::map<GradientFieldKey,bool> legacyOnly;
    routing().gradientRuntime->pipeline.visitAdaptiveCaptures([&](auto key,bool superseded,const auto& capture,bool legacy) {
        if(superseded)return;
        auto found=routing().gradientRuntime->adaptive.fields.find(key);
        if(versionMinor<FILE_FORMAT_VERSION_UNIFIED_GRADIENTS) {routing().gradientRuntime->adaptive.enroll(key);found=routing().gradientRuntime->adaptive.fields.find(key);}
        const auto now=routing().gradientRuntime->adaptive.currentTargets(key);
        if(capture.known && (capture.targets.added>now.added || capture.targets.removed>now.removed || capture.targets.routeEpoch>now.routeEpoch || capture.targets.seedCostEpoch>now.seedCostEpoch))
            throw std::runtime_error("Invalid pending adaptive target epoch");
        if(found==routing().gradientRuntime->adaptive.fields.end() || !found->second.validCapture(capture)
            || (pendingKeys.contains(key) && (!legacy || !legacyOnly.at(key))))
            throw std::runtime_error("Invalid adaptive pending association");
        ++pendingKeys[key];legacyOnly[key]=legacy;
        if(versionMinor<FILE_FORMAT_VERSION_UNIFIED_GRADIENTS) found->second.inflight=true;
    });
    for(const auto& request:routing().gradientRuntime->fieldRequests) if(const auto key=routing().gradientFieldKey(request.slot)) {
        if(++queuedKeys[*key]!=1 || pendingKeys.contains(*key))throw std::runtime_error("Duplicate adaptive queued association");
        if(versionMinor<FILE_FORMAT_VERSION_UNIFIED_GRADIENTS) routing().gradientRuntime->adaptive.enroll(*key).queued=true;
    }
    for(auto& [key,field]:routing().gradientRuntime->adaptive.fields) {
        // Old families did not share admission clocks. Do not invent an age:
        // start one conservative minimum interval at load; cold still bypasses.
        if(versionMinor<FILE_FORMAT_VERSION_UNIFIED_GRADIENTS)field.submitted=game->stepCounter;
        if(field.inflight!=pendingKeys.contains(key) || field.queued!=queuedKeys.contains(key) || field.serving.goalCount>size)
            throw std::runtime_error("Invalid adaptive field association");
    }
    loadActiveClaimRoutes(stream, versionMinor);
	stream->readLeaveSection();
    if (versionMinor < FILE_FORMAT_VERSION_HAZARD_ROUTING && hasTerrainHealthEffects()) {
        // Consume the complete old state first, then discard only route caches.
        // Unit health, claims, fog and scheduling unrelated to routing survive.
    routing().gradientRuntime->preparations.clear();
        const unsigned delay = routing().gradientRuntime->pipeline.delayTicks();
        routing().gradientRuntime->pipeline.reset();
        routing().gradientRuntime->fieldRequests.clear();
        routing().gradientRuntime->adaptive={};
        routing().gradientRuntime->marketTargets={};
        if (delay) routing().configureGradientPipeline(2,delay);
        // This migration discards every published routing cache below; its
        // address-keyed cost metadata must not outlive those buffers.
        routing().gradientRuntime->fieldCosts.clear();
        routing().gradientRuntime->materialFields.clear();
        routing().gradientRuntime->materialLru.clear();
        for (int t=0; t<game->teamsCount(); ++t) {
            for (int sw=0; sw<savedSwimClasses; ++sw) {
                for (int r=0; r<MaterialSlotCount; ++r) {
                    routing().freePlane(routing().materialGradients[t][r][sw]); routing().materialGradientStale[t][r][sw]=false;
                    routing().freePlane(routing().marketMaterialGradients[t][r][sw]); routing().marketMaterialGradientStale[t][r][sw]=false;

                }
                delete[] routing().forbiddenGradient[t][sw]; routing().forbiddenGradientStale[t][sw]=false; routing().forbiddenGradient[t][sw]=nullptr;
                delete[] routing().guardAreasGradient[t][sw]; routing().guardGradientStale[t][sw]=false; routing().guardAreasGradient[t][sw]=nullptr;
                delete[] routing().clearAreasGradient[t][sw]; routing().clearGradientStale[t][sw]=false; routing().clearAreasGradient[t][sw]=nullptr;
            }
            for (auto* building : game->teams[t]->liveBuildings.entries()) building->freeGradients();
        }
    }
    if(versionMinor<FILE_FORMAT_VERSION_ROUTING_RATIO_POLICY)routing().consolidateLegacyRoutingFields();
    // Loaded and discarded slots bypassed publishPlane.
    routing().rebuildPlaneRegistry();
}


// Older saves may have one published plane per ratio. Keep a usable plane in
// the stable amphibious slot and its original costs; future preparation uses
// the current team mode. Only old-format scheduling is rebuilt during migration.
void MapRouting::consolidateLegacyRoutingFields()
{
    auto& rt=*gradientRuntime;
    const auto obsolete=[](int access) {return access>0 && access<LEGACY_SWIM_CLASS_COUNT && access!=int(MovementAccess::Amphibious);};
    bool needsMigration=false;
    for(int team=0;team<map.game->teamsCount();++team) {
        for(int access=1;access<LEGACY_SWIM_CLASS_COUNT;++access)if(obsolete(access)) {
            needsMigration|=forbiddenGradient[team][access] || guardAreasGradient[team][access] || clearAreasGradient[team][access];
            for(int material=0;material<MaterialSlotCount;++material)
                needsMigration|=materialGradients[team][material][access] || marketMaterialGradients[team][material][access];
        }
        for(const auto* building:map.game->teams[team]->liveBuildings.entries())
            for(int slot=0;slot<BUILDING_GRADIENT_COUNT;++slot)if(obsolete(slot%MOVEMENT_CLASS_COUNT))
                needsMigration|=building->globalGradient[slot] || building->refreshRequested.test(slot);
    }
    for(const auto& [key,field]:rt.materialFields)needsMigration|=obsolete(field.swim);
    for(const auto& [key,field]:rt.adaptive.fields)needsMigration|=obsolete(key.swim);
    for(const auto& request:rt.fieldRequests)needsMigration|=obsolete(request.request.swim);
    rt.pipeline.visitLogical([&](auto* slot,unsigned,bool) {if(const auto key=gradientFieldKey(slot))needsMigration|=obsolete(key->swim);});
    for(const auto& request:rt.buildingRequests)needsMigration|=obsolete(request.slot%MOVEMENT_CLASS_COUNT);
    rt.buildings.visitLogical([&](const auto& job,unsigned,bool) {needsMigration|=obsolete(job.slot%MOVEMENT_CLASS_COUNT);});
    // Unchanged access identities retain their exact queues, deadlines and
    // adaptive history. Only historical ratio-keyed state needs consolidation.
    if(!needsMigration)return;
    rt.pipeline.reset();rt.preparations.clear();rt.fieldRequests.clear();
    resetBuildingGradientPipeline();rt.adaptive={};
    const auto collapse=[&](auto& fields,auto& stale,int preferred) {
        constexpr int shared=int(MovementAccess::Amphibious);
        int source=shared;
        if(!fields[source]) {
            source=preferred;
            if(source<=0 || source>=LEGACY_SWIM_CLASS_COUNT || !fields[source])
                for(source=1;source<LEGACY_SWIM_CLASS_COUNT && !fields[source];++source){}
            if(source<LEGACY_SWIM_CLASS_COUNT && source!=shared) {
                std::swap(fields[shared],fields[source]);stale[shared]=stale[source];
            }
        }
        for(int c=1;c<LEGACY_SWIM_CLASS_COUNT;++c)if(c!=shared) {
            rt.fieldCosts.erase(fields[c]);freePlane(fields[c]);stale[c]=false;
        }
    };
    for(int team=0;team<map.game->teamsCount();++team) {
        const int preferred=int(map.game->teams[team]->routingRatio.selected);
        for(int material=0;material<MaterialSlotCount;++material) {
            collapse(materialGradients[team][material],materialGradientStale[team][material],preferred);
            collapse(marketMaterialGradients[team][material],marketMaterialGradientStale[team][material],preferred);
        }
        collapse(forbiddenGradient[team],forbiddenGradientStale[team],preferred);
        collapse(guardAreasGradient[team],guardGradientStale[team],preferred);
        collapse(clearAreasGradient[team],clearGradientStale[team],preferred);
        for(auto* b:map.game->teams[team]->liveBuildings.entries()) {
            b->refreshRequested.reset();
            for(int route=0;route<BUILDING_ROUTE_COUNT;++route) {
                const int base=route*MOVEMENT_CLASS_COUNT,shared=base+int(MovementAccess::Amphibious);
                int source=shared;
                if(!b->globalGradient[source]) {
                    source=base+preferred;
                    if(source<=base || source>=base+LEGACY_SWIM_CLASS_COUNT || !b->globalGradient[source])
                        for(source=base+1;source<base+LEGACY_SWIM_CLASS_COUNT && !b->globalGradient[source];++source){}
                    if(source<base+LEGACY_SWIM_CLASS_COUNT && source!=shared) {
                        std::swap(b->globalGradient[shared],b->globalGradient[source]);
                        std::swap(b->globalGradientSearch[shared],b->globalGradientSearch[source]);
                        b->dirtyGradient[shared]=b->dirtyGradient[source];
                        b->lastGlobalGradientUpdateStepCounter[shared]=b->lastGlobalGradientUpdateStepCounter[source];
                        b->gradientGeneration[shared]=b->gradientGeneration[source];
                    }
                }
                for(int c=1;c<LEGACY_SWIM_CLASS_COUNT;++c)if(c!=int(MovementAccess::Amphibious)) {
                    const int slot=base+c;rt.fieldCosts.erase(b->globalGradient[slot]);
                    b->retireSharedGradient(slot);recycleBuildingGradientBuffer(std::exchange(b->globalGradient[slot],nullptr));
                    recycleBuildingGradientSearch(std::move(b->globalGradientSearch[slot]));
                }
            }
        }
    }
    for(auto it=rt.materialFields.begin();it!=rt.materialFields.end();) {
        if(it->second.swim<=0 || it->second.swim>=LEGACY_SWIM_CLASS_COUNT || it->second.swim==int(MovementAccess::Amphibious)){++it;continue;}
        auto node=rt.materialFields.extract(it++);auto& field=node.mapped();
        const auto key=MapState::materialFieldKey(field.consumer,field.team,field.resource,int(MovementAccess::Amphibious),field.modes);
        if(rt.materialFields.contains(key)) {rt.materialLru.erase(field.lru);rt.fieldCosts.erase(field.published);rt.pipeline.forgetDestinations(&field.published);}
        else {node.key()=key;field.swim=int(MovementAccess::Amphibious);*field.lru=key;rt.materialFields.insert(std::move(node));}
    }
}

void MapRouting::saveMaterialRoutingCache(GAGCore::OutputStream* stream) const
{
    const auto& cache=*gradientRuntime;
    const auto write64=[&](Uint64 value,const char* name) {
        stream->writeEnterSection(name); stream->writeUint32(value>>32,"high"); stream->writeUint32(value,"low"); stream->writeLeaveSection();
    };
    stream->writeEnterSection("resourceRoutingCache");
    write64(std::max<Uint64>(cache.materialCacheBudget,Uint64(map.size)*sizeof(Uint16)),"budget"); write64(cache.materialCacheClock,"clock");
    stream->writeEnterSection("revisions");
    for (int team=0; team<Team::MAX_COUNT; ++team) {
        stream->writeEnterSection(team);
        for (int resource=0; resource<MaterialCount; ++resource) {
            stream->writeEnterSection(resource); write64(cache.stockRevision[team][resource],"revision"); stream->writeLeaveSection();
        }
        stream->writeLeaveSection();
    }
    stream->writeLeaveSection();
    stream->writeUint32(cache.materialFields.size(),"count");
    unsigned index=0;
    // Saving least-to-most recently used retains eviction and refresh behavior.
    for (const auto key : cache.materialLru) {
        const auto& entry=cache.materialFields.at(key);
        stream->writeEnterSection(index++);
        stream->writeSint32(entry.consumer,"consumer"); stream->writeSint32(entry.type,"type");
        stream->writeSint32(entry.x,"x"); stream->writeSint32(entry.y,"y");
        stream->writeUint32(entry.identity,"identity"); stream->writeUint32(entry.topology,"topology");
        stream->writeUint32(entry.builtStep,"builtStep"); write64(entry.sourceRevision,"sourceRevision"); write64(entry.recency,"recency");
        stream->writeUint8(entry.team,"team"); stream->writeUint8(entry.resource,"resource");
        stream->writeUint8(entry.swim,"swim"); stream->writeUint8(entry.modes,"modes");
        stream->writeUint8(entry.excludesShared,"excludesShared");
        stream->writeUint8(entry.awaitingFirstRead,"awaitingFirstRead");
        stream->writeUint32(entry.publishedStep,"publishedStep");
        saveGradient(stream,entry.published,map.size,publishedCostClass(entry.published,entry.swim));
        stream->writeLeaveSection();
    }
    stream->writeLeaveSection();
}

void MapRouting::loadMaterialRoutingCache(GAGCore::InputStream* stream, bool packed, int versionMinor)
{
    gradientRuntime->loadingGradientVersion=versionMinor;
    auto& cache=*gradientRuntime;
    const auto read64=[&](const char* name) {
        stream->readEnterSection(name); const Uint64 high=stream->readUint32("high"), low=stream->readUint32("low"); stream->readLeaveSection();
        return (high<<32)|low;
    };
    stream->readEnterSection("resourceRoutingCache");
    const Uint64 budget=read64("budget"), clock=read64("clock");
    const Uint64 fieldBytes=Uint64(map.size)*sizeof(Uint16), maxBudget=std::max<Uint64>(fieldBytes,64ull*1024*1024);
    if (budget<fieldBytes || budget>maxBudget || clock==std::numeric_limits<Uint64>::max()) throw std::runtime_error("Invalid resource routing cache budget or clock");
    cache.materialFields.clear(); cache.materialLru.clear(); cache.materialCacheBudget=budget; cache.materialCacheClock=clock;
    stream->readEnterSection("revisions");
    for (int team=0; team<Team::MAX_COUNT; ++team) {
        stream->readEnterSection(team);
        for (int resource=0; resource<(versionMinor>=FILE_FORMAT_VERSION_RUNTIME_RESOURCES ? int(MaterialCount) : 8); ++resource) {
            stream->readEnterSection(resource); cache.stockRevision[team][resource]=read64("revision"); stream->readLeaveSection();
        }
        stream->readLeaveSection();
    }
    stream->readLeaveSection();
    const Uint32 count=stream->readUint32("count");
    if (count>budget/fieldBytes) throw std::runtime_error("Resource routing cache exceeds budget");
    Uint64 prior=0;
    for (Uint32 index=0; index<count; ++index) {
        stream->readEnterSection(index);
        GradientRuntime::MaterialField entry;
        entry.consumer=stream->readSint32("consumer"); entry.type=stream->readSint32("type");
        entry.x=stream->readSint32("x"); entry.y=stream->readSint32("y");
        entry.identity=stream->readUint32("identity"); entry.topology=stream->readUint32("topology");
        entry.builtStep=stream->readUint32("builtStep"); entry.sourceRevision=read64("sourceRevision"); entry.recency=read64("recency");
        entry.team=stream->readUint8("team"); entry.resource=stream->readUint8("resource");
        entry.swim=stream->readUint8("swim"); entry.modes=stream->readUint8("modes");
        if (entry.modes<1 || entry.modes>3 || entry.team>=map.game->teamsCount() || entry.resource>=MaterialCount || entry.swim>=(hasUnifiedMovement(versionMinor)?MOVEMENT_CLASS_COUNT:SWIM_CLASS_COUNT)
            || entry.consumer < -1 || entry.consumer>=Team::MAX_COUNT*Building::MAX_COUNT
            || (entry.consumer>=0 && Building::GIDtoTeam(entry.consumer)!=entry.team)
            || entry.type < -1 || entry.type>=int(map.game->buildingsTypes.size())
            || !entry.recency || entry.recency<=prior || entry.recency>clock)
            throw std::runtime_error("Invalid resource routing cache entry");
        prior=entry.recency;
        const Uint64 key=MapState::materialFieldKey(entry.consumer,entry.team,entry.resource,entry.swim,entry.modes);
        if (cache.materialFields.contains(key)) throw std::runtime_error("Duplicate resource routing cache entry");
        if (hasDelayedGradientState(versionMinor)) entry.excludesShared=loadFlag(stream,"excludesShared");
        else if (entry.consumer>=0) {
            // Old synchronous entries describe the loaded consumer configuration.
            const auto* consumer=map.game->teams[entry.team]->myBuildings[Building::GIDtoID(entry.consumer)];
            entry.excludesShared=consumer && consumer->usesTeamMaterials();
        }
        if (entry.consumer<0 && entry.excludesShared) throw std::runtime_error("Shared resource routing field excludes a consumer pool");
        entry.awaitingFirstRead=hasDelayedGradientState(versionMinor) ? loadFlag(stream,"awaitingFirstRead") : false;
        entry.publishedStep=hasDelayedGradientState(versionMinor) ? stream->readUint32("publishedStep") : 0;
        Uint16* field=nullptr; loadGradient(stream,field,map.size,packed,entry.swim); entry.cells.reset(field);
        if (!field && (!hasDelayedGradientState(versionMinor) || entry.awaitingFirstRead)) throw std::runtime_error("Missing resource routing cache field");
        entry.published=field;
        cache.materialLru.push_back(key); entry.lru=std::prev(cache.materialLru.end());
        cache.materialFields.emplace(key,std::move(entry));
        stream->readLeaveSection();
    }
    stream->readLeaveSection();
}

void Map::convertLegacyCellTerrain(const std::vector<TerrainType> &cells)
{
	// A vertex takes the terrain of a touching cell that had a whole-cell terrain,
	// so such a cell keeps it at all four corners. Where several touch, prefer the
	// cell the vertex is the top-left corner of, then the cells to its top-left,
	// top and left.
	std::vector<TerrainType> vertices(vertexTerrain);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
			for (const auto& [dx, dy] : {std::pair{0, 0}, {-1, -1}, {0, -1}, {-1, 0}})
			{
				const auto cell = cells[coordToIndex(x + dx, y + dy)];
				if (cell == MIXED_TERRAIN) continue;
				vertices[coordToIndex(x, y)] = cell;
				break;
			}
	vertexTerrain = std::move(vertices);
}

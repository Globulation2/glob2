// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2007-2026 Bradley Arsenault

#include "Team.h"
#include "Version.h"
#include "FileFormatVersions.h"
#include "MapHeader.h"
#include "Map.h"
#include "TerrainRegistry.h"
#include "ResourceRegistry.h"
#include <algorithm>
#include <array>
#include <map>
#include <cassert>
#include <cstring>
#include <limits>
#include "FileManager.h"
#include <BinaryStream.h>
#include <TextStream.h>
#include <TextShape.h>
#include <PackedArray.h>

MapHeader::MapHeader()
{
	reset();
}



void MapHeader::reset()
{
    privateAdaptive174=false;
	historicalGrowthLayout = false;
	versionMajor = VERSION_MAJOR;
	versionMinor = VERSION_MINOR;
	numberOfTeams = 0;
	mapName = "";
	mapOffset = 0;
	isSavedGame=false;
	fileNameOverride = "";
	requiredResourceExperiments.clear();
	resourceExperimentDefinitions.clear();
	resetGameSHA1();
}



bool MapHeader::load(GAGCore::InputStream *stream)
{
    privateAdaptive174=false;
	// The same header is read from local files, imports and network messages.
	// Do not expose partially read fields if validation fails.
	GAGCore::BinaryInputStream::CheckedReads checked(stream);
	MapHeader candidate;
	if (!candidate.loadFields(stream)) return false;
	*this = candidate;
	return true;
}

bool MapHeader::loadFields(GAGCore::InputStream *stream)
{
	// The obsolete binary prefix is a byte-stream probe, not a named text
	// field. Structured text maps begin directly with the MapHeader section.
	if (stream->canSeek())
	{
		const auto pos=stream->getPosition();
		char signature[4];
		stream->read(signature,4,"signature");
		if (memcmp(signature,"SEGb",4)==0) return false;
		stream->seekFromStart(pos);
	}

	stream->readEnterSection("MapHeader");
	mapName = stream->readText("mapName");
	versionMajor = stream->readSint32("versionMajor");
	versionMinor = stream->readSint32("versionMinor");
	if (versionMajor != VERSION_MAJOR || versionMinor < MINIMUM_VERSION_MINOR || versionMinor > VERSION_MINOR || versionMinor==170)
		return false;

	numberOfTeams = stream->readSint32("numberOfTeams");
	mapOffset = stream->readUint32("mapOffset");
	const Uint8 saved = stream->readUint8("isSavedGame");
	if (saved > 1) return false;
	isSavedGame = saved != 0;

	if(numberOfTeams < 0 || numberOfTeams > Team::MAX_COUNT)
	{
		return false;
	}

	if(versionMinor==67)
		stream->readUint32("checksum");
	
	if(versionMinor>=68)
	{
		stream->read(SHA1, 20, "SHA1");
	}
	
	// Consume the retired requirement list only in historical maps and saves.
	ExperimentSet retiredTerrainRequirements;
	if (versionMinor >= FILE_FORMAT_VERSION_TERRAIN_PROPERTIES &&
		versionMinor < FILE_FORMAT_VERSION_MAINLINE_TERRAINS &&
		(!retiredTerrainRequirements.load(stream, versionMinor, true) || !retiredTerrainRequirements.empty())) return false;
	if (versionMinor >= FILE_FORMAT_VERSION_RUNTIME_RESOURCES)
	{
		resourceExperimentDefinitions = loadCatalogExperimentDefinitions(stream);
		if (!requiredResourceExperiments.load(stream, versionMinor, true, resourceExperimentKeys(), "resourceExperiments")) return false;
	}
	stream->readEnterSection("teams");
	for(int i=0; i<numberOfTeams; ++i)
	{
		stream->readEnterSection(i);
		if (!teams[i].load(stream, versionMinor) || teams[i].teamNumber != i) return false;
		stream->readLeaveSection();
	}
	stream->readLeaveSection();
	stream->readLeaveSection();
	return true;
}


	
void MapHeader::save(GAGCore::OutputStream *stream, size_t *sha1Position) const
{
	stream->writeEnterSection("MapHeader");
	stream->writeText(mapName, "mapName");
	stream->writeSint32(VERSION_MAJOR, "versionMajor");
	stream->writeSint32(VERSION_MINOR, "versionMinor");
	stream->writeSint32(numberOfTeams, "numberOfTeams");
	stream->writeOffset32(mapOffset, "mapOffset");
	stream->writeUint8(isSavedGame, "isSavedGame");
	if (sha1Position)
		*sha1Position = stream->getPosition();
	stream->write(SHA1, 20, "SHA1");
	saveCatalogExperimentDefinitions(stream, resourceExperimentDefinitions);
	requiredResourceExperiments.save(stream, "resourceExperiments");
	stream->writeEnterSection("teams");
	for(int i=0; i<numberOfTeams; ++i)
	{
		stream->writeEnterSection(i);
		teams[i].save(stream);
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();
	stream->writeLeaveSection();
}



Sint32 MapHeader::getVersionMajor() const
{
	return versionMajor;
}



Sint32 MapHeader::getVersionMinor() const
{
	return versionMinor;
}



Sint32 MapHeader::getNumberOfTeams() const
{
	return numberOfTeams;
}



void MapHeader::setNumberOfTeams(Sint32 teamNum)
{
	numberOfTeams = teamNum;
}



const std::string& MapHeader::getMapName() const
{
	return mapName;
}



std::string MapHeader::getFileName(bool isCampaignMap, bool isReplay) const
{
	if (!fileNameOverride.empty())
		return fileNameOverride;
	if(isReplay)
		return glob2NameToFilename("replays", mapName, "replay");
	else if(isCampaignMap)
		return glob2NameToFilename("campaigns", mapName, "map");
	else if (!isSavedGame)
		return glob2NameToFilename("maps", mapName, "map");
	else
		return glob2NameToFilename("games", mapName, "game");
}



void MapHeader::setMapName(const std::string& newMapName)
{
	mapName = newMapName;
}



void MapHeader::setFileNameOverride(const std::string& fileName)
{
	fileNameOverride = fileName;
}



Uint32 MapHeader::getMapOffset() const
{
	return mapOffset;
}

bool MapHeader::seekToMap(GAGCore::InputStream *stream) const
{
	if (!stream->canSeek() || !mapOffset || mapOffset > std::numeric_limits<int>::max())
		return false;
	const auto position = stream->getPosition();
	if (mapOffset < position)
		return false;
	stream->seekFromStart(static_cast<int>(mapOffset));
	if (stream->getPosition() == mapOffset)
		return true;
	stream->seekFromStart(static_cast<int>(position));
	return false;
}



void MapHeader::setMapOffset(Uint32 newMapOffset)
{
	mapOffset = newMapOffset;
}



BaseTeam& MapHeader::getBaseTeam(const int n)
{
	assert(n>=0 && n<Team::MAX_COUNT);
	return teams[n];
}



const BaseTeam& MapHeader::getBaseTeam(const int n) const
{
	assert(n>=0 && n<Team::MAX_COUNT);
	return teams[n];
}



bool MapHeader::getIsSavedGame() const
{
	return isSavedGame;
}



void MapHeader::setIsSavedGame(bool newIsSavedGame)
{
	isSavedGame = newIsSavedGame;
}



void MapHeader::setGameSHA1(Uint8 SHA1sum[20])
{
	for(int i=0; i<20; ++i)
		SHA1[i] = SHA1sum[i];
}



Uint8* MapHeader::getGameSHA1()
{
	return SHA1;
}



void MapHeader::resetGameSHA1()
{
	for(int i=0; i<20; ++i)
		SHA1[i] = 0;
}



Uint32 MapHeader::checkSum(ChecksumScheme scheme) const
{
	// `cs` is signed `Sint32` so the open-coded `(cs<<31)|(cs>>1)` rotate
	// uses arithmetic right-shift (sign-extending). See the matching note
	// in Building::checkSum — do NOT replace with the unsigned `rotr1`
	// helper or the network checksum diverges.
	Sint32 cs = 0;
	// The file format version is not simulation state: a loaded save carries the
	// version it was written with, and every save-format bump would otherwise move
	// every checksum. Only the frozen historical layout still mixes it in.
	if (scheme == ChecksumScheme::Legacy152)
	{
		cs^=versionMajor;
		cs^=versionMinor;
	}
	cs^=numberOfTeams;
	for (const auto& key : requiredResourceExperiments.keys())
		for (unsigned char c : key) cs = Sint32((Uint32(cs) ^ c) * 16777619u);
	// Keep the historical arithmetic right shift, but shift unsigned bits
	// on the left so experiment hashes cannot trigger signed-shift overflow.
	return (Uint32(cs)<<31)|Uint32(cs>>1);
}



bool MapHeader::operator!=(const MapHeader& rhs) const
{
	if( rhs.numberOfTeams != numberOfTeams ||
		rhs.mapOffset != mapOffset ||
		rhs.isSavedGame != isSavedGame ||
		rhs.mapName != mapName ||
		rhs.requiredResourceExperiments != requiredResourceExperiments ||
		rhs.resourceExperimentDefinitions != resourceExperimentDefinitions ||
		!std::equal(SHA1, SHA1+20, rhs.SHA1))
		return true;
	return false;
}



bool MapHeader::operator==(const MapHeader& rhs) const
{
	if( rhs.numberOfTeams == numberOfTeams &&
		rhs.mapOffset == mapOffset &&
		rhs.isSavedGame == isSavedGame &&
		rhs.mapName == mapName &&
		rhs.requiredResourceExperiments == requiredResourceExperiments &&
		rhs.resourceExperimentDefinitions == resourceExperimentDefinitions &&
		std::equal(SHA1, SHA1+20, rhs.SHA1))
		return true;
	return false;
}


std::string glob2FilenameToName(const std::string& filename)
{
	// Strip a ".gz" container suffix first so "Foo.map.gz"/"Foo.game.gz" resolve
	// their display name exactly like the uncompressed "Foo.map"/"Foo.game" did.
	std::string trimmed = filename;
	static const std::string gzSuffix = ".gz";
	if (trimmed.size() >= gzSuffix.size() && trimmed.compare(trimmed.size()-gzSuffix.size(), gzSuffix.size(), gzSuffix) == 0)
		trimmed.resize(trimmed.size() - gzSuffix.size());

	std::string mapName;
	if(trimmed.find(".game")!=std::string::npos)
		mapName=trimmed.substr(trimmed.find("/")+1, trimmed.size()-6-trimmed.find("/"));
	else if(trimmed.find(".replay")!=std::string::npos)
		mapName=trimmed.substr(trimmed.find("/")+1, trimmed.size()-8-trimmed.find("/"));
	else
		mapName=trimmed.substr(trimmed.find("/")+1, trimmed.size()-5-trimmed.find("/"));
	size_t pos = mapName.find("_");
	while(pos != std::string::npos)
	{
		mapName.replace(pos, 1, " ");
		pos = mapName.find("_");
	}
	return mapName;
}

template<typename It, typename T>
class contains
{
public:
	contains(const It from, const It to) : from(from), to(to) {}
	bool operator()(T d) { return (std::find(from, to, d) != to); }
private:
	const It from;
	const It to;
};

std::string glob2NameToFilename(const std::string& dir, const std::string& name, const std::string& extension)
{
	// Names arrive in downloaded map headers as well as local save dialogs.
	// Keep them a single portable filename component (including for C-string
	// filesystem APIs, which would otherwise truncate at an embedded NUL).
	std::string fileName = name;
	for (char& c : fileName)
		if (static_cast<unsigned char>(c) <= 32 || c == '/' || c == '\\' ||
			c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
	if (fileName.empty()) fileName = "unnamed";
	if (GAGCore::TextShape::windowsDeviceComponent(fileName))
		fileName.insert(fileName.begin(), '_');
	std::string fullFileName = dir;
	fullFileName += DIR_SEPARATOR + fileName;
	if (extension != "" && extension != "\0")
	{
		fullFileName += '.';
		fullFileName += extension;
	}
	return fullFileName;
}

namespace
{
	bool endsWithGz(const std::string& path)
	{
		static const std::string suffix = ".gz";
		return path.size() >= suffix.size() && path.compare(path.size()-suffix.size(), suffix.size(), suffix) == 0;
	}
}

std::string glob2GzipWritePath(const std::string& path)
{
	return endsWithGz(path) ? path : path + ".gz";
}

bool glob2IsGzipPath(const std::string& path)
{
	return endsWithGz(path);
}

std::string glob2PreferGzipReadPath(GAGCore::FileManager& files, const std::string& path)
{
	if (endsWithGz(path))
		return path;
	const std::string gzipped = path + ".gz";
	return files.exists(gzipped) ? gzipped : path;
}

GAGCore::StreamBackend *glob2OpenMapOrSaveInputStreamBackend(GAGCore::FileManager& files, const std::string& path)
{
	return files.openInflatingInputStreamBackend(glob2PreferGzipReadPath(files, path));
}

std::vector<std::string> glob2ListMapOrSaveFiles(GAGCore::FileManager& files, const std::string& dir, const std::string& baseExtension)
{
	std::vector<std::string> result;
	std::map<std::string, size_t> indexByName;
	auto scan = [&](const std::string& extension, bool isGzip)
	{
		if (!files.initDirectoryListing(dir.c_str(), extension, false))
			return;
		std::string fileName;
		while (!(fileName = files.getNextDirectoryEntry()).empty())
		{
			std::string name = isGzip ? fileName.substr(0, fileName.size()-3) : fileName;
			std::string fullFileName = dir + DIR_SEPARATOR + fileName;
			auto it = indexByName.find(name);
			if (it != indexByName.end())
				result[it->second] = fullFileName; // the later (".gz") scan wins
			else
			{
				indexByName[name] = result.size();
				result.push_back(fullFileName);
			}
		}
	};
	scan(baseExtension, false);
	scan(baseExtension + ".gz", true);
	return result;
}

// Inspect only bounded catalog chunks and one packed terrain block. In an empty
// catalog, old classic Uint8 corners and current Uint16 vertices have disjoint
// valid encodings (including delta blocks); require exactly one valid decoding.
void MapHeader::resolveGrowthLayout(GAGCore::InputStream *stream)
{
	GAGCore::BinaryInputStream::CheckedReads checked(stream);
	historicalGrowthLayout = false;
	if (versionMinor < 146 || versionMinor > 148) return;
	if (auto *text = dynamic_cast<GAGCore::TextInputStream *>(stream))
	{
		historicalGrowthLayout = text->hasField("Map.undermap");
		return;
	}
	const auto saved = stream->getPosition();
	if (!seekToMap(stream))
		throw std::runtime_error("Invalid map offset for historical layout resolution");
	struct Restore
	{
		GAGCore::InputStream *stream;
		int position;
		~Restore() { stream->seekFromStart(position); }
	} restore{stream, static_cast<int>(saved)};
	char magic[4];
	stream->read(magic, 4, "signatureStart");
	if (std::memcmp(magic, "MapB", 4))
		throw std::runtime_error("Invalid map layout signature");
	const auto wd = stream->readSint32("wDec"), hd = stream->readSint32("hDec");
	if (!Map::supportedDimensions(wd, hd))
		throw std::runtime_error("Invalid map dimensions in layout probe");
	const auto chunks = [&](size_t maximum)
	{
		auto count = stream->readUint32("chunks");
		if (!count || count > maximum / 65536)
			throw std::runtime_error("Invalid layout catalog chunks");
		std::string data;
		while (count--)
		{
			const auto bytes = stream->readUint32("length");
			if (bytes > 65536) throw std::runtime_error("Invalid layout catalog size");
			const auto at = data.size();
			data.resize(at + bytes);
			stream->read(data.data() + at, bytes, "definitions");
		}
		return data;
	};
	const auto first = TerrainRegistry::firstSavedCustomId(chunks(TerrainRegistry::MaximumDefinitionBytes));
	stream->readUint32("terrainSeed");
	chunks(ResourceRegistry::MaximumDefinitionBytes);
	if (first)
	{
		// Vertex terrain removed two built-in shore types. Custom IDs therefore
		// start at 29 in released saves and at 31 in the historical growth branch.
		if (*first != 29 && *first != 31)
			throw std::runtime_error("Unknown historical terrain catalog");
		historicalGrowthLayout = *first == 31;
		return;
	}
	const auto artwork = stream->readUint32("length");
	if (artwork > 16 * 1024 * 1024)
		throw std::runtime_error("Invalid layout artwork size");
	// Read rather than unchecked seek so truncated artwork is rejected.
	std::array<char, 4096> buffer{};
	for (size_t left = artwork; left;)
	{
		const auto n = std::min(left, buffer.size());
		stream->read(buffer.data(), n, "bytes");
		left -= n;
	}
	const auto terrainStart = stream->getPosition();
	const auto count = std::min(size_t(1) << (wd + hd), GAGCore::PackedArray::blockSize);
	const auto valid = [&]<class U>(U limit)
	{
		stream->seekFromStart(terrainStart);
		try
		{
			GAGCore::PackedArray::read<U>(stream, count, [&](size_t, U value)
			{
				if (value > limit) throw std::runtime_error("Terrain outside layout range");
			});
			return true;
		}
		catch (const std::exception&)
		{
			return false;
		}
	};
	const bool old = valid(Uint8(2)), modern = valid(Uint16(28));
	if (old == modern) throw std::runtime_error("Ambiguous or corrupt historical terrain layout");
	historicalGrowthLayout = old;
}

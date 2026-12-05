// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2007-2026 Bradley Arsenault

#pragma once

#include "BaseTeam.h"
#include "SaveLoadProfile.h"
#include <stdexcept>
#include "TeamCapacity.h"
#include "ExperimentalFeatures.h"
#include "ChecksumScheme.h"
#include <vector>

namespace GAGCore
{
	class InputStream;
	class OutputStream;
	class FileManager;
	class StreamBackend;
}

///This is the map header. It is static with the map, and does not change from game to game if
///the user is playing on the same map. It holds small details about a map that aren't placed
///elsewhere.
class MapHeader
{
public:
	ExperimentSet requiredResourceExperiments;
	std::vector<CatalogExperimentDefinition> resourceExperimentDefinitions;
	std::vector<std::string> resourceExperimentKeys() const
	{
		std::vector<std::string> result;
		for (const auto& definition : resourceExperimentDefinitions) result.push_back(definition.key);
		return result;
	}
	/// Gives default values to all entries
	MapHeader();
		
	/// Resets the MapHeader to a "blank" state with default values
	void reset();	

	/// Loads map header information from the stream
	[[nodiscard]] bool load(GAGCore::InputStream *stream);
	
	/// Saves map header information to the stream. sha1Position, when given,
	/// receives the stream position the game SHA1 is written at.
	void save(GAGCore::OutputStream *stream, size_t *sha1Position = nullptr) const;

	/// Returns the version major
	Sint32 getVersionMajor() const;
	
	/// Returns the version minor
	Sint32 getVersionMinor() const;
	// Draft growth saves reused 146–148 before those numbers shipped on master.
	// Resolve the terrain layout before reading any version-dependent game state.
	void resolveGrowthLayout(GAGCore::InputStream *stream);
	bool historicalGrowthLayout = false;
	bool privateAdaptive174=false;
    void applyLoadProfile(SaveLoadProfile profile) {
        const bool selected=profile==SaveLoadProfile::PrivateAdaptive174;
        if (selected && versionMinor!=174)
            throw std::runtime_error("Private adaptive174 migration requires a format174 input");
        privateAdaptive174=selected;
    }
    Sint32 loadingVersion() const { return historicalGrowthLayout ? 145 : privateAdaptive174 ? 173 : versionMinor; }
	
	/// Returns the number of teams
	Sint32 getNumberOfTeams() const;

	/// Sets the number of teams in the map
	void setNumberOfTeams(Sint32 teamNum);

	/// Returns the user-friendly name of the map	
	const std::string& getMapName() const;
	
	/// Returns the file name of the map. isCampaignMap is a special override when the game is loading campaign maps.
	/// If a file name override is set, it is returned as-is and isCampaignMap/isReplay are ignored.
	std::string getFileName(bool isCampaignMap=false, bool isReplay=false) const;

	/// Sets the user-friendly name of the map
	void setMapName(const std::string& newMapName);

	/// Makes getFileName() return `fileName` verbatim instead of deriving it from mapName.
	/// For maps generated to a location outside the usual maps/games/replays/campaigns
	/// directories (e.g. MapTiling's temporary files) so every later reload of this same
	/// MapHeader finds the file without listing it among the user's own maps.
	void setFileNameOverride(const std::string& fileName);

	/// Returns the offset of the Map info in the game save.
	/// This is used to quickly gain access to Map data, for
	/// the generation of map previews
	Uint32 getMapOffset() const;

	/// Locate the map body after reading its header.
	[[nodiscard]] bool seekToMap(GAGCore::InputStream *stream) const;

	/// Sets the map offset. Should only be done during saving
	/// the game or map.
	/// Note that technically the MapHeader is the first thing
	/// written to the file. This means that it has to be 
	/// *overwritten* after the offset has been found.
	void setMapOffset(Uint32 mapOffset);

	/// Returns the base team for team n. n must be between 0 and 31
	BaseTeam& getBaseTeam(const int n);
	const  BaseTeam& getBaseTeam(const int n) const;

	/// Returns true if this header represents a saved game, otherwise it
	/// is a map
	bool getIsSavedGame() const;
	
	/// Sets whether or no this header represents a saved game
	void setIsSavedGame(bool isSavedGame);

	/// Sets the complete game checksum
	void setGameSHA1(Uint8 SHA1sum[20]);
	
	/// Returns the complete game checksum
	Uint8* getGameSHA1();
	
	/// Returns the complete game checksum
	void resetGameSHA1();

	/// Returns a checksum of the map header information. Only Legacy152 mixes in
	/// the file format version, which saving rewrites without changing the game.
	Uint32 checkSum(ChecksumScheme scheme = ChecksumScheme::Current) const;
	
	///Comparison does *not* count file version numbers
	bool operator!=(const MapHeader& rhs) const;
	bool operator==(const MapHeader& rhs) const;
private:
	bool loadFields(GAGCore::InputStream *stream);
	/// Major map version. Changes only with structural modification
	Sint32 versionMajor;
	/// Minor map version. Changes each time something has been changed in serializations
	Sint32 versionMinor;
	/// The number of teams on the map
	Sint32 numberOfTeams;
	/// The offset of Map in the save. This is set during saving,
	/// and is used to generate Map previews without loading
	/// the complete file.
	Uint32 mapOffset;
	
	/// The teams in the map. BaseTeam is used to allow access to information like team numbers and
	/// team colors without loading the entire game.
	BaseTeam teams[TEAM_MAX_COUNT];
	
	/// If this is true, this map header represents a saved game, rather than a new map
	bool isSavedGame;
	
	/// Set to the complete files SHA1
	Uint8 SHA1[20];

	std::string mapName;

	/// See setFileNameOverride(). Empty unless explicitly set; never serialized.
	std::string fileNameOverride;
};


//! extract the user-visible name from a glob2 map filename, return empty string if filename is an invalid glob2 map
std::string glob2FilenameToName(const std::string& filename);
//! create the filename from the directory, end user-visible name and extension. directory and extension must be given without the / and the .
std::string glob2NameToFilename(const std::string& dir, const std::string& name, const std::string& extension="");

//! Appends ".gz" to path unless it already ends with it: the on-disk name a newly
//! written map or save should actually use. Never applied to replays.
std::string glob2GzipWritePath(const std::string& path);

//! True if path already ends in ".gz".
bool glob2IsGzipPath(const std::string& path);

//! Resolves path to what should actually be opened for reading: path + ".gz" when
//! that exists, otherwise path unchanged (whether or not it exists).
std::string glob2PreferGzipReadPath(GAGCore::FileManager& files, const std::string& path);

//! Opens path (see glob2PreferGzipReadPath) for reading, transparently gzip-decompressing
//! a ".gz" file into a seekable in-memory backend. Never returns nullptr; an invalid
//! backend means the file is missing, unreadable, or its gzip data is corrupt or truncated.
GAGCore::StreamBackend *glob2OpenMapOrSaveInputStreamBackend(GAGCore::FileManager& files, const std::string& path);

//! Lists the files under dir (searched across the FileManager's directories, without
//! recursion) named "<name>.baseExtension" or "<name>.baseExtension.gz" as full paths,
//! one entry per distinct name and preferring the ".gz" file when both exist.
std::vector<std::string> glob2ListMapOrSaveFiles(GAGCore::FileManager& files, const std::string& dir, const std::string& baseExtension);

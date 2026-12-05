// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2007-2026 Bradley Arsenault
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include "GameGUIDefaultAssignManager.h"
#include "BuildingType.h"
#include "Game.h"
#include "render/scene/Scene.h"
#include "Unit.h"
#include <algorithm>
#include "FileFormatVersions.h"
#include "GlobalContainer.h"
#include <BinaryStream.h>
#include <stdexcept>

GameGUIDefaultAssignManager::GameGUIDefaultAssignManager(Game& game) : game(game) {}

int GameGUIDefaultAssignManager::getDefaultAssignedUnits(int typenum)
{
	if (typenum < 0 || static_cast<std::size_t>(typenum) >= game.buildingsTypes.size()) return 0;
	const auto* type = game.buildingsTypes.get(typenum);
	return defaultFor(*type, game.buildingsTypes.fingerprint());
}

int GameGUIDefaultAssignManager::getDefaultAssignedUnits(const PresentationFrame& scene, int typenum)
{
	if (!scene.buildingTypes || typenum < 0 || size_t(typenum) >= scene.buildingTypes->size()) return 0;
	return defaultFor(scene.buildingTypes->at(typenum), scene.world.catalogs->buildingFingerprint);
}

int GameGUIDefaultAssignManager::defaultFor(const BuildingType& type, const std::string& fingerprint) const
{
	if (const auto saved = unitCount.find(type.key); saved != unitCount.end())
		return std::clamp(saved->second, 0, type.semantics.assignmentLimit);
	return globalContainer->settings.buildingAssignment(fingerprint, type);
}

void GameGUIDefaultAssignManager::setDefaultAssignedUnits(int typenum, int value)
{
    if(typenum<0 || std::size_t(typenum)>=game.buildingsTypes.size()) return;
    const auto& type=*game.buildingsTypes.get(typenum);
	remember(type, game.buildingsTypes.fingerprint(), value);
}

void GameGUIDefaultAssignManager::setDefaultAssignedUnits(const PresentationFrame& scene, int typenum, int value)
{
	if (!scene.buildingTypes || typenum < 0 || size_t(typenum) >= scene.buildingTypes->size()) return;
	remember(scene.buildingTypes->at(typenum), scene.world.catalogs->buildingFingerprint, value);
}

void GameGUIDefaultAssignManager::remember(const BuildingType& type, const std::string& fingerprint, int value)
{
    value=std::clamp(value,0,type.semantics.assignmentLimit);
    unitCount[type.key]=value;
    if(globalContainer->settings.rememberUnit)
        globalContainer->settings.setBuildingAssignment(fingerprint,type,value);
}



void GameGUIDefaultAssignManager::save(GAGCore::OutputStream* stream) const
{
	stream->writeEnterSection("GameGUIDefaultAssignManager");
	stream->writeEnterSection("unitCount");
	stream->writeUint32(unitCount.size(), "size");
	Uint32 n = 0;
	for(auto i = unitCount.begin(); i != unitCount.end(); ++i)
	{
		stream->writeEnterSection(n);
		stream->writeText(i->first, "building_key");
		stream->writeSint32(i->second, "default_assigned");
		stream->writeLeaveSection();
		n+=1;
	}
	stream->writeLeaveSection();
	stream->writeLeaveSection();
}



void GameGUIDefaultAssignManager::load(GAGCore::InputStream* stream, Sint32 versionMinor)
{
	GAGCore::BinaryInputStream::CheckedReads checked(stream);
	stream->readEnterSection("GameGUIDefaultAssignManager");
	stream->readEnterSection("unitCount");
	const Uint32 size = stream->readUint32("size");
	if (size > game.buildingsTypes.size())
		throw std::runtime_error("Invalid default assignment count");
	decltype(unitCount) restored;
	for (Uint32 i = 0; i < size; ++i)
	{
		stream->readEnterSection(i);
		const int type = versionMinor >= FILE_FORMAT_VERSION_BUILDING_CATALOG
			? game.buildingsTypes.findByKey(stream->readText("building_key"))
			: stream->readSint32("building_type");
		const int count = stream->readSint32("default_assigned");
		if (type < 0 || static_cast<std::size_t>(type) >= game.buildingsTypes.size() ||
			count < 0 || count > Unit::MAX_COUNT)
			throw std::runtime_error("Invalid saved building assignment");
		if (!restored.emplace(game.buildingsTypes.get(type)->key, count).second)
			throw std::runtime_error("Duplicate saved building assignment");
		stream->readLeaveSection();
	}
	stream->readLeaveSection();
	stream->readLeaveSection();
	unitCount.swap(restored);
}

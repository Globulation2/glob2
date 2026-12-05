// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2006-2026 Bradley Arsenault

#include "shared_runtime/Runtime.h"
#include "Map.h"
#include "Building.h"
#include "Game.h"
#include "BuildingType.h"
#include "shared_runtime/BuildingDemands.h"
#include <tuple>
#include "FileFormatVersions.h"
#include "Team.h"

using namespace AISharedRuntime;
using namespace AISharedRuntime::Construction;
using namespace AISharedRuntime::SearchTools;


FlagMap::FlagMap(Runtime& runtime) : flagmap(runtime.player->map->getW()*runtime.player->map->getH(), NOGBID), width(runtime.player->map->getW()), runtime(runtime)
{
}



int FlagMap::cell(int x, int y) const
{
	const Map* map = runtime.player ? runtime.player->map : nullptr;
	if (!map || width <= 0 || flagmap.empty())
		return -1;
	// An upgrade beside the edge stores a negative corner. The map folds that
	// onto the opposite edge; this table has to use the same cell.
	x = map->normalizeX(x);
	y = map->normalizeY(y);
	if (x >= width)
		return -1;
	const int index = y * width + x;
	return size_t(index) < flagmap.size() ? index : -1;
}



int FlagMap::get_flag(int x, int y)
{
	const int index = cell(x, y);
	return index < 0 ? NOGBID : flagmap[index];
}



void FlagMap::set_flag(int x, int y, int gid)
{
	const int index = cell(x, y);
	if (index >= 0)
		flagmap[index] = gid;
}



bool FlagMap::load(GAGCore::InputStream *stream, Player *player, Sint32 versionMinor)
{
	stream->readEnterSection("FlagMap");
	stream->readEnterSection("flagmap");
	Uint32 size=stream->readCount("size");
	if (size != static_cast<Uint32>(runtime.observation().width*runtime.observation().height)) return false;
	flagmap.resize(size);
	for (Uint32 flagmap_index = 0; flagmap_index < size; flagmap_index++)
	{
		stream->readEnterSection(flagmap_index);
		const Uint32 gid=stream->readUint32("gid");
		if (!isSavedEntityGid(gid)) return false;
		flagmap[flagmap_index]=gid;
		stream->readLeaveSection();
	}
	stream->readLeaveSection();
	width=stream->readUint32("width");
	if (width != runtime.observation().width) return false;
	stream->readLeaveSection();
	return true;
}



void FlagMap::save(GAGCore::OutputStream *stream)
{
	stream->writeEnterSection("FlagMap");
	stream->writeEnterSection("flagmap");
	stream->writeUint32(flagmap.size(), "size");
	for (Uint32 flagmap_index = 0; flagmap_index < flagmap.size(); flagmap_index++)
	{
		stream->writeEnterSection(flagmap_index);
		stream->writeUint32(flagmap[flagmap_index], "gid");
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();
	stream->writeUint32(width, "width");
	stream->writeLeaveSection();
}



BuildingRegister::BuildingRegister(Player* player, Runtime& runtime) : building_id(0), player(player), runtime(runtime)
{

}



void BuildingRegister::initiate()
{
    Runtime::OwnerObservationScope observation(runtime);
    runtime.refreshOwnerObservation();
	for (auto* b : runtime.observation().buildingsForTeam(runtime.teamNumber()))
	{
		if(b!=NULL)
		{
			const auto id=building_id++;
            found_buildings[id]=std::make_tuple(b->posX, b->posY, b->typeNum, b->gid, false);
            found_generations[id]=b->scriptIdentity;
		}
	}
}



unsigned int BuildingRegister::register_building()
{
	pending_buildings[building_id]=std::make_tuple(-1, -1, -1, AI_SHARED_RUNTIME_PENDING_NOT_ISSUED);
	return building_id++;
}



void BuildingRegister::issue_order(int id, int x, int y, int building_type)
{
	pending_buildings[id]=std::make_tuple(x, y, building_type, 0);
}



void BuildingRegister::remove_building(int id)
{
	pending_buildings.erase(id);
}



bool BuildingRegister::load(GAGCore::InputStream *stream, Player *player, Sint32 versionMinor)
{
	pending_buildings.clear();
	found_buildings.clear();found_generations.clear();
	awaiting_upgrade_execution.clear();
	stream->readEnterSection("BuildingRegister");

	stream->readEnterSection("pending_buildings");
	Uint32 pending_size=stream->readCount("size");
	for(Uint32 pending_index=0; pending_index<pending_size; ++pending_index)
	{
		stream->readEnterSection(pending_index);
		Uint32 id=stream->readSint32("echo_building_id");
		const Sint32 x=stream->readSint32("xpos");
		const Sint32 y=stream->readSint32("ypos");
		Uint32 type=stream->readSint32("building_type");
		Uint32 ticks=stream->readSint32("ticks_since_registered");
		const bool unset = x == -1 && y == -1;
		if (!player->map || (!unset && (!player->map->containsX(x) || !player->map->containsY(y)))) return false;
  if(versionMinor<FILE_FORMAT_VERSION_BUILDING_CATALOG && int(type)>=0) type=importLegacyBuildingId(*player->game,type,0,true);
		pending_buildings[id]=std::make_tuple(x, y, type, ticks);
		stream->readLeaveSection();
	}
	stream->readLeaveSection();

	stream->readEnterSection("found_buildings");
	Uint32 found_size=stream->readCount("size");
	for(Uint32 found_index=0; found_index<found_size; ++found_index)
	{
		stream->readEnterSection(found_index);
		Uint32 id=stream->readUint32("echo_building_id");
		Uint32 xpos=stream->readUint32("xpos");
		Uint32 ypos=stream->readUint32("ypos");
		Uint32 building_type=stream->readUint32("building_type");
		Uint32 gid=stream->readUint32("gid");
		if (!player->map || xpos >= Uint32(player->map->getW()) || ypos >= Uint32(player->map->getH())) return false;
		if (gid >= ::Building::MAX_COUNT * Team::MAX_COUNT || ::Building::GIDtoTeam(gid) != player->team->teamNumber) return false;
		if(versionMinor<FILE_FORMAT_VERSION_BUILDING_CATALOG) {
   auto* building=player->team->myBuildings[::Building::GIDtoID(gid)];
   building_type=building ? building->typeNum : importLegacyBuildingId(*player->game,building_type);
  }
  Uint8 upgrade_status=stream->readUint8("upgrade_status");
		tribool t;
		if(upgrade_status==AI_SHARED_RUNTIME_TRIBOOL_FALSE)
			t=false;
		else if(upgrade_status==AI_SHARED_RUNTIME_TRIBOOL_TRUE)
			t=true;
		else
			t=indeterminate;
		found_buildings[id]=std::make_tuple(xpos, ypos, building_type, gid, t);
		if(versionMinor>=FILE_FORMAT_VERSION_AI_PIPELINE && stream->readUint8("awaiting_upgrade_execution"))
			awaiting_upgrade_execution.insert(id);
        if(versionMinor>=FILE_FORMAT_VERSION_AI_PIPELINE)
            found_generations[id]=stream->readUint32("targetGeneration");
        else {
            const auto* building=player->team->myBuildings[::Building::GIDtoID(gid)];
            found_generations[id]=building ? building->scriptIdentity : 0;
        }
		stream->readLeaveSection();
	}
	stream->readLeaveSection();

	building_id=stream->readUint32("building_id");
	stream->readLeaveSection();
	return true;
}



void BuildingRegister::save(GAGCore::OutputStream *stream)
{
	stream->writeEnterSection("BuildingRegister");

	stream->writeEnterSection("pending_buildings");
	unsigned int pending_size=0;
	stream->writeUint32(pending_buildings.size(), "size");
	for(pending_iterator i=pending_buildings.begin(); i!=pending_buildings.end(); ++i)
	{
		stream->writeEnterSection(pending_size);
		stream->writeSint32(i->first, "echo_building_id");
		stream->writeSint32(std::get<0>(i->second), "xpos");
		stream->writeSint32(std::get<1>(i->second), "ypos");
		stream->writeSint32(std::get<2>(i->second), "building_type");
		stream->writeSint32(std::get<3>(i->second), "ticks_since_registered");
		stream->writeLeaveSection();
		pending_size++;
	}
	stream->writeLeaveSection();

	stream->writeEnterSection("found_buildings");
	unsigned int found_size=0;
	stream->writeUint32(found_buildings.size(), "size");
	for(found_iterator i=found_buildings.begin(); i!=found_buildings.end(); ++i)
	{
		stream->writeEnterSection(found_size);
		stream->writeUint32(i->first, "echo_building_id");
		stream->writeUint32(std::get<0>(i->second), "xpos");
		stream->writeUint32(std::get<1>(i->second), "ypos");
		stream->writeUint32(std::get<2>(i->second), "building_type");
		stream->writeUint32(std::get<3>(i->second), "gid");
		if(std::get<4>(i->second))
			stream->writeUint8(AI_SHARED_RUNTIME_TRIBOOL_TRUE, "upgrade_status");
		else if(!std::get<4>(i->second))
			stream->writeUint8(AI_SHARED_RUNTIME_TRIBOOL_FALSE, "upgrade_status");
		else
			stream->writeUint8(AI_SHARED_RUNTIME_TRIBOOL_INDETERMINATE, "upgrade_status");
		stream->writeUint8(awaiting_upgrade_execution.count(i->first)!=0,"awaiting_upgrade_execution");
        stream->writeUint32(found_generations.at(i->first),"targetGeneration");
		stream->writeLeaveSection();
		found_size++;
	}
	stream->writeLeaveSection();

	stream->writeUint32(building_id, "building_id");
	stream->writeLeaveSection();
}



void BuildingRegister::set_upgrading(unsigned int id, bool awaitingExecution)
{
    const auto found=found_buildings.find(id);
    if(found==found_buildings.end()) return;
    std::get<4>(found->second)=indeterminate;
    if(awaitingExecution) awaiting_upgrade_execution.insert(id);
}

void BuildingRegister::order_execution_completed(int gid, bool accepted, std::optional<Uint32> generation)
{
    for(auto& [id,record]:found_buildings)
        if(std::get<3>(record)==gid && (!generation || found_generations.at(id)==*generation)
            && awaiting_upgrade_execution.erase(id)) {
            if(!accepted) std::get<4>(record)=false;
            break;
        }
}




void BuildingRegister::placement_rejected(int x, int y, int building_type)
{
    for(auto i=pending_buildings.begin();i!=pending_buildings.end();++i) {
        const auto& [px,py,type,ticks]=i->second;
        if(ticks!=AI_SHARED_RUNTIME_PENDING_NOT_ISSUED && px==x && py==y && type==building_type) {
            pending_buildings.erase(i);
            return;
        }
    }
}



void BuildingRegister::tick()
{
 Runtime::OwnerObservationScope observation(runtime);
 runtime.refreshOwnerObservation();
 for(auto i=pending_buildings.begin();i!=pending_buildings.end();) {
  auto& pending=i->second;
  auto& ticks=std::get<3>(pending);
  if(ticks==AI_SHARED_RUNTIME_PENDING_NOT_ISSUED) { ++i; continue; }
  const int type=std::get<2>(pending);
  if(++ticks>AI_SHARED_RUNTIME_PENDING_BUILDING_TIMEOUT_TICKS || type<0 || size_t(type)>=runtime.observation().catalog->size()) { i=pending_buildings.erase(i); continue; }
  const auto* definition=&runtime.observation().catalog->at(type).resolvedType;
  const int x=std::get<0>(pending),y=std::get<1>(pending);
  const int gid=definition->semantics.occupiesGround ? runtime.observation().occupancyAt(runtime.observation().tileIndex(x,y)).building : is_flag(runtime,x,y);
  auto* building=gid!=NOGBID && ::Building::GIDtoTeam(gid)==runtime.teamNumber() ? runtime.observation().buildingAtSlot(gid) : nullptr;
  if(building && (building->typeNum==type || (definition->isBuildingSite && building->typeNum==definition->nextLevel))) {
   if(!AIEngine::ObservationQueries::buildingType(runtime.observation(),*building).semantics.occupiesGround) runtime.get_flag_map().set_flag(x,y,gid);
   found_buildings[i->first]=std::make_tuple(x,y,building->typeNum,gid,false);
   found_generations[i->first]=building->scriptIdentity;
   i=pending_buildings.erase(i); continue;
  }
  ++i;
 }
 for(auto i=found_buildings.begin();i!=found_buildings.end();) {
  auto& found=i->second;
  const int gid=std::get<3>(found);
  auto* building=runtime.observation().buildingAtSlot(gid);
  const int oldX=std::get<0>(found),oldY=std::get<1>(found);
  if(runtime.get_flag_map().get_flag(oldX,oldY)==gid) runtime.get_flag_map().set_flag(oldX,oldY,NOGBID);
  if(!building || building->scriptIdentity!=found_generations.at(i->first)) {
   awaiting_upgrade_execution.erase(i->first);found_generations.erase(i->first);
   i=found_buildings.erase(i);continue;
  }
  std::get<0>(found)=building->posX; std::get<1>(found)=building->posY; std::get<2>(found)=building->typeNum;
  if(!AIEngine::ObservationQueries::buildingType(runtime.observation(),*building).semantics.occupiesGround) runtime.get_flag_map().set_flag(building->posX,building->posY,gid);
  auto& upgrading=std::get<4>(found);
  if(building->constructionResultState!=::Building::NO_CONSTRUCTION) { upgrading=true; awaiting_upgrade_execution.erase(i->first); }
  // An unchanged world cannot distinguish a queued command from an instant
  // repair. Wait for its execution receipt before observing completion.
  else if(!awaiting_upgrade_execution.count(i->first)) upgrading=false;
  ++i;
 }
}

bool BuildingRegister::is_building_pending(unsigned int id) const
{
	if(pending_buildings.find(id)!=pending_buildings.end())
	{
		return true;
	}
	return false;
}



bool BuildingRegister::is_building_found(unsigned int id) const
{
	if(found_buildings.find(id)!=found_buildings.end())
	{
		return true;
	}
	return false;
}




bool BuildingRegister::is_building_upgrading(unsigned int id)
{
	if(found_buildings.find(id)==found_buildings.end())
	{
		return false;
	}

	tribool v=std::get<4>(found_buildings[id]);
	if(v)
		return true;
	else if(!v)
		return false;
	return true;
}



const AIEngine::BuildingView* BuildingRegister::get_building(unsigned int id)
{
    const auto found=found_buildings.find(id);
    if(found==found_buildings.end()) return nullptr;
    const auto* building=runtime.observation().buildingAtSlot(std::get<3>(found->second));
    const auto generation=found_generations.find(id);
    return building && generation!=found_generations.end() && building->scriptIdentity==generation->second ? building : nullptr;
}



const BuildingType* BuildingRegister::get_building_type(unsigned int id)
{
	if(found_buildings.find(id)==found_buildings.end())
	{
		return NULL;
	}
    const auto* building=get_building(id);
    return building ? &AIEngine::ObservationQueries::buildingType(runtime.observation(),*building) : nullptr;
}



int BuildingRegister::get_type(unsigned int id)
{
	if(found_buildings.find(id)==found_buildings.end())
	{
		return -1;
	}
	auto* building=get_building(id);
 return building ? building->typeNum : -1;
}



int BuildingRegister::get_level(unsigned int id)
{
	if(found_buildings.find(id)==found_buildings.end())
	{
		return 0;
	}
    const auto* building=get_building(id);
    return building ? runtime.observation().catalog->at(building->typeNum).lineagePosition : 0;
}



int BuildingRegister::get_assigned(unsigned int id)
{
	if(found_buildings.find(id)==found_buildings.end())
	{
		return 0;
	}
    const auto* building=get_building(id);
    return building ? building->maxUnitWorking : 0;
}

bool BuildingRegister::provides(unsigned int id,int demand)
{
    if(demand<0 || demand>=BuildingDemand::Count) return false;
    const auto* building=get_building(id);
    if(!building) return false;
    return AIEngine::ObservationQueries::buildingProvides(runtime.observation(),building->typeNum,buildingIntent(demand));
}

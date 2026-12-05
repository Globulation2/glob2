// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2008 Stephane Magnenat
// Copyright (C) 2001-2008 Luc-Olivier de Charrière
// Copyright (C) 2001-2008 Martin S. Nyffenegger

/*!	\file StoryExecute.cpp
	\brief SGSL story stepping: runs the statements of one Story against the game
*/

#include <algorithm>
#include "Map.h"
#include <iostream>
#include <optional>
#include <string>

#include "Building.h"
#include "sim/EntityRefOf.h"
#include "Game.h"
#include "UnitConsts.h"
#include "sim/ClientCommandSink.h"
#include "GlobalContainer.h"
#include "SGSL.h"
#include "Utilities.h"
#include "Team.h"

Story::Story(MapScriptSGSL *mapscript)
{
	lineSelector = 0;
	internTimer=0;
	receivedSpace=false;
	this->mapscript=mapscript;
}

Story::~Story()
{

}

const SGSLToken& Story::at(int index) const
{
	static const SGSLToken missing(SGSLToken::NIL);
	if (index < 0 || static_cast<size_t>(index) >= line.size())
		return missing;
	return line[static_cast<size_t>(index)];
}

void Story::setAlliance(Game *game)
{
	int team1 = at(++lineSelector).value;
	int team2 = at(++lineSelector).value;
	int level = at(++lineSelector).value;
	if (level < 0 || level > 3)
		return;
	const int teamCount = game->mapHeader.getNumberOfTeams();
	if (team1 < 0 || team2 < 0 || team1 >= teamCount || team2 >= teamCount || !game->teams[team1])
		return;

	// Who do I thrust and don't fire on.
	Uint32 allies[4] = { 0, 0, 0, 1};
	// Who I don't thrust and fire on.
	Uint32 enemies[4] = { 1, 0, 0, 0};
	// Who does I share the vision of Exchange building to.
	Uint32 sharedVisionExchange[4] = { 0, 1, 1, 1};
	// Who does I share the vision of Food building to.
	Uint32 sharedVisionFood[4] = { 0, 0, 1, 1};
	// Who does I share the vision to.
	Uint32 sharedVisionOther[4] = { 0, 0, 0, 1};

	if (allies[level])
		game->teams[team1]->allies |= Team::teamNumberToMask(team2);
	else
		game->teams[team1]->allies &= ~(Team::teamNumberToMask(team2));

	if (enemies[level])
		game->teams[team1]->enemies |= Team::teamNumberToMask(team2);
	else
		game->teams[team1]->enemies &= ~(Team::teamNumberToMask(team2));

	if (sharedVisionExchange[level])
		game->teams[team1]->sharedVisionExchange |= Team::teamNumberToMask(team2);
	else
		game->teams[team1]->sharedVisionExchange &= ~(Team::teamNumberToMask(team2));

	if (sharedVisionFood[level])
		game->teams[team1]->sharedVisionFood |= Team::teamNumberToMask(team2);
	else
		game->teams[team1]->sharedVisionFood &= ~(Team::teamNumberToMask(team2));

	if (sharedVisionOther[level])
		game->teams[team1]->sharedVisionOther |= Team::teamNumberToMask(team2);
	else
		game->teams[team1]->sharedVisionOther &= ~(Team::teamNumberToMask(team2));
}

void Story::summonUnits(Game *game)
{
	const std::string& areaName = at(++lineSelector).msg;
	int globulesAmount = at(++lineSelector).value;
	int type = at(++lineSelector).type - SGSLToken::S_WORKER;
	int level = at(++lineSelector).value;
	int team = at(++lineSelector).value;
	if (type < 0 || type >= NB_UNIT_TYPE || level < 0 || level >= NB_UNIT_LEVELS)
		return;
	if (team < 0 || team >= game->mapHeader.getNumberOfTeams() || !game->teams[team])
		return;

	const std::optional<int> areaN = mapAreaNumber(game, areaName);
	//There isn't a map script area with the same name, try the old map scripts
	if(!areaN)
	{
		AreaMap::const_iterator fi;
		if ((fi = mapscript->areas.find(areaName)) != mapscript->areas.end())
		{
			int number = globulesAmount;
			int maxTest = number * 3;

			while ((number>0) && (maxTest>0))
			{
				int x = fi->second.x;
				int y = fi->second.y;
				int r = fi->second.r;
				int dx=(random.nextU32()%(2*r))+1;
				int dy=(random.nextU32()%(2*r))+1;
				dx-=r;
				dy-=r;

				if (dx*dx+dy*dy<r*r)
				{
					if (game->addUnit(x+dx, y+dy, team, type, level, 0, 0, 0))
					{
						number --;
					}
				}

				maxTest--;
			}
		}
	}
	else
	{
		int number = globulesAmount;
		for(int x=0; x<game->map.getW() && number; ++x)
		{
			for(int y=0; y<game->map.getH() && number; ++y)
			{
				if(game->map.isPointSet(*areaN, x, y))
				{
					if (game->addUnit(x, y, team, type, level, 0, 0, 0))
					{
						number --;
					}
				}
			}
		}
	}
}

void Story::summonFlag(Game *game)
{
	const std::string& flagName = at(++lineSelector).msg;
	int x = at(++lineSelector).value;
	int y = at(++lineSelector).value;
	int r = at(++lineSelector).value;
	int unitCount = at(++lineSelector).value;
	int team = at(++lineSelector).value;
	if (team < 0 || team >= game->mapHeader.getNumberOfTeams() || !game->teams[team])
		return;

	// summonFlag is an authored SGSL alias, resolved against this game's IDs.
	const int typeNum = game->buildingsTypes.getTypeNum("warflag", 0, false);
	if (typeNum < 0 || !game->buildingsTypes.get(typeNum)->runtimeAvailable)
	{
		std::cerr << "SGSL : Could not summon flag " << flagName << " : catalog has no available warflag alias !" << std::endl;
		return;
	}
	Building *b = game->addBuilding(x, y, typeNum, team);

	// addBuilding returns NULL when the team already holds
	// Building::MAX_COUNT buildings (no free slot). Skip the flag
	// rather than dereferencing NULL; report it like destroyFlag
	// does for its own error case.
	if (b)
	{
		b->unitStayRange = std::clamp(r, 0, int(b->type->maxUnitStayRange));
		b->maxUnitWorking = std::clamp(unitCount, 0, b->type->semantics.assignmentLimit);
		b->maxUnitWorkingPreferred = b->maxUnitWorking;
		b->owner->addToStaticAbilitiesLists(b);
		b->update();

		mapscript->flags[flagName] = refOf(b);
	}
	else
	{
		std::cerr << "SGSL : Could not summon flag " << flagName << " : team " << team << " building limit reached !" << std::endl;
	}
}

void Story::destroyFlag(Game *game)
{
	const std::string& flagName = at(++lineSelector).msg;
	const auto binding = mapscript->flags.find(flagName);
	if (binding != mapscript->flags.end())
	{
		auto* building = game->resolveBuilding(binding->second);
		mapscript->flags.erase(binding);
		if (building)
		{
			building->launchDelete();
			return;
		}
	}
	std::cerr << "SGSL : Unexistant flag " << flagName << " destroyed !" << std::endl;
}

//main step-by-step machine
bool Story::testCondition(StoryContext *gui)
{
	Game *game = gui->game;

	if (line.size())
		switch (at(lineSelector).type)
		{
			case (SGSLToken::S_STORY):
			{
				return false;
			}
			
			case (SGSLToken::FUNC_CALL):
			{
				Functions::const_iterator fIt = mapscript->functions.find(at(lineSelector).msg);
				// Release builds strip assert. Calling through end() is a wild
				// member-function pointer, which a hostile script token can reach.
				if (fIt == mapscript->functions.end())
					return false;
				(this->*(fIt->second.second))(gui);
				return true;
			}
			
			case (SGSLToken::S_SHOW):
			{
				unsigned lsInc=0;
				if (at(lineSelector+2).type == SGSLToken::LANG)
				{
					if (at(lineSelector+2).msg != globalContainer->settings.language)
					{
						lineSelector += 2;
						return true;
					}
					lsInc = 1;
				}
				mapscript->isTextShown = true;
				mapscript->textShown = at(++lineSelector).msg;
				lineSelector += lsInc;
				return true;
			}

			case (SGSLToken::S_WIN):
			{
				const int team = at(++lineSelector).value;
				if (team < 0 || static_cast<size_t>(team) >= mapscript->hasWon.size())
					return false;
				mapscript->hasWon[static_cast<size_t>(team)] = true;
				return true;
			}

			case (SGSLToken::S_LOSE):
			{
				const int team = at(++lineSelector).value;
				if (team < 0 || static_cast<size_t>(team) >= mapscript->hasLost.size())
					return false;
				mapscript->hasLost[static_cast<size_t>(team)] = true;
				return true;
			}

			case (SGSLToken::S_TIMER):
			{
				mapscript->mainTimer=at(++lineSelector).value;
				return true;
			}

			case (SGSLToken::S_ALLIANCE):
			{
				setAlliance(game);
				return true;
			}

			case (SGSLToken::S_LABEL):
			{
				lineSelector++;
				return true;
			}

			case (SGSLToken::S_JUMP):
			{
				const auto found = labels.find(at(lineSelector + 1).msg);
				if (found == labels.end())
					return false;
				lineSelector = found->second;
				return true;
			}

			case (SGSLToken::INT):
			{
				internTimer--;
				if (internTimer==0)
					return true;
				else
					return false;
			}

			case (SGSLToken::S_GUIENABLE):
			{
				SGSLToken::TokenType object = at(++lineSelector).type;
				setGUIChoice(gui, object, true);
				return true;
			}

			case (SGSLToken::S_GUIDISABLE):
			{
				SGSLToken::TokenType object = at(++lineSelector).type;
				setGUIChoice(gui, object, false);
				return true;
			}

			case (SGSLToken::S_SUMMONUNITS):
			{
				summonUnits(game);
				return true;
			}

			case SGSLToken::S_SUMMONFLAG:
			{
				summonFlag(game);
				return true;
			}

			case SGSLToken::S_DESTROYFLAG:
			{
				destroyFlag(game);
				return true;
			}

			case (SGSLToken::S_SETAREA):
			{
				Area flag;

				std::string name = at(++lineSelector).msg;
				flag.x = at(++lineSelector).value;
				flag.y = at(++lineSelector).value;
				flag.r = at(++lineSelector).value;

				mapscript->areas[name] = flag;

				return true;
			}

			case (SGSLToken::S_HIDE):
			{
				mapscript->isTextShown = false;
				return true;
			}

			case (SGSLToken::S_SPACE):
			{
				if (receivedSpace)
				{
					return true;
				}
				else
				{
					gui->client->setSwallowSpaceKey(true);
					return false;
				}
			}

			case (SGSLToken::S_WAIT):
			{
				return waitConditionMet(game);
			}

			default:
				return false;
		}
	return false;
}

void Story::syncStep(StoryContext *gui)
{
	int cycleLeft = 256;

	if (verbose)
		std::cout << "Story::syncStep : SGSL thread " << this << " PC : " << lineSelector << " (" << SGSLToken::getNameByType(at(lineSelector).type) << ")" << std::endl;
	while (testCondition(gui) && cycleLeft)
	{
		lineSelector++;
		cycleLeft--;
		if (verbose)
			std::cout << "Story::syncStep : SGSL thread " << this << " PC : " << lineSelector << " (" << SGSLToken::getNameByType(at(lineSelector).type) << ")" << std::endl;
		receivedSpace=false;
	}

	if (!cycleLeft)
		std::cout << "Story::syncStep : SGSL : Warning, story step took more than 256 cycles, perhaps you have infinite loop in your script" << std::endl;
}

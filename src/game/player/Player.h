// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#pragma once

#include "TeamCapacity.h"
#include <assert.h>
#include <vector>

#include <SDL3_net/SDL_net.h>

#include "AI.h"

#include <string>

#include "BasePlayer.h"

class Game;
class Map;
class Team;
namespace GAGCore
{
	class InputStream;
}

/**
 * Player extends BasePlayer by an associated AI, a Game, a Map, a Team and a starting position.
 */
class Player:public BasePlayer
{
public:
	Player();
	Player(GAGCore::InputStream *stream, Team *teams[TEAM_MAX_COUNT], Sint32 versionMinor);
	Player(Sint32 number, const std::string& name, Team *team, PlayerType type);
	virtual ~Player(void);

	void setTeam(Team *team);
	void setBasePlayer(const BasePlayer *initial, Team *teams[TEAM_MAX_COUNT]);

	bool load(GAGCore::InputStream *stream, Team *teams[TEAM_MAX_COUNT], Sint32 versionMinor, int expectedSlot = -1);
	void save(GAGCore::OutputStream  *stream);

	void makeItAI(AI::ImplementationID aiType);
public:
	Sint32 startPositionX, startPositionY;

	// team is the basic (structural) pointer. The others are directs access.
	Team *team;
	Game *game;
	Map *map;

	AI *ai;

public:
	Uint32 checkSum(std::vector<Uint32> *checkSumsVector);
};


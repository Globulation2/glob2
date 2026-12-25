// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include "Unit.h"
#include "Team.h"
#include "Map.h"
#include "gradient/MapRouting.h"

#include "Building.h"

#include "Utilities.h"
#include "UnitTiming.h"

namespace
{
	// In MOV_RANDOM_FLY, we resample (dx,dy) up to this many times trying to find a
	// step that doesn't cross into an enemy guard tower's range. If all attempts
	// land inside tower range, the last sampled (dx,dy) is used as a fallback —
	// the unit takes the hit rather than stalling.
	constexpr int RANDOM_FLY_TOWER_AVOIDANCE_ATTEMPTS = 5;

	// GOING_TARGET_MAX_PATH_LENGTH lives in UnitConsts.h so UnitMovement.cpp's
	// tryAcquireAttackTarget can share the same path-budget value.
}

void Unit::wrapPosition()
{
	if (!performance[FLY] && !performance[WALK] && (dx || dy) && (!performance[SWIM] || !owner->map->terrainPropertiesAt(posX+dx,posY+dy).swimmable)) {
		dx=dy=0; direction=UNIT_DIRECTION_NONE;
	}
    const int oldX=posX,oldY=posY;
	posX=(posX+dx)&(owner->map->getMaskW());
	posY=(posY+dy)&(owner->map->getMaskH());
    if((posX!=oldX || posY!=oldY) && !isDead && displacement!=DIS_INSIDE && hasCapability(UnitRuntimeTraits::GuardIdle))
        owner->map->routing().gradientGuardCostsChanged(owner->teamNumber);
}

void Unit::clearOccupiedMapSlot()
{
	if (performance[FLY])
		owner->map->setAirUnit(posX, posY, NOGUID);
	else
		owner->map->setGroundUnit(posX, posY, NOGUID);
}

void Unit::claimOccupiedMapSlot()
{
	if (performance[FLY])
	{
		assert(owner->map->getAirUnit(posX, posY)==NOGUID);
		owner->map->setAirUnit(posX, posY, gid);
	}
	else
	{
		assert(owner->map->getGroundUnit(posX, posY)==NOGUID);
		owner->map->setGroundUnit(posX, posY, gid);
	}
}

void Unit::handleActionRandomGround()
{
	assert(!performance[FLY]);
	if (!performance[WALK] && !performance[SWIM]) {
		dx=dy=0; direction=UNIT_DIRECTION_NONE; action=STOP_WALK;
		speed=std::max(1,int(performance[STOP_WALK])); return;
	}
	clearOccupiedMapSlot();
	owner->map->routing().pathfindRandom(this);
	wrapPosition();
	selectPreferredGroundMovement();
	speed=unitTerrainMovementSpeed(performance[action], action == FLY
        ? owner->map->terrainPropertiesAt(posX,posY).airSpeedQ8
        : owner->map->terrainPropertiesAt(posX,posY).groundSpeedQ8, dx != 0 || dy != 0);
	claimOccupiedMapSlot();
}

void Unit::handleActionRandomFly()
{
	assert(performance[FLY]);
	clearOccupiedMapSlot();
	if (owner->map->terrainPropertiesAt(posX,posY).airHealthQ8 < 0)
		owner->map->routing().pathfindTerrainSafety(this);
	else
	{
		for(int q = 0; q < RANDOM_FLY_TOWER_AVOIDANCE_ATTEMPTS; ++q)
		{
			dx=-1+entityRandom.nextU32()%3;
			dy=-1+entityRandom.nextU32()%3;
			if(!locationIsInEnemyGuardTowerRange(posX + dx, posY + dy))
				break;
		}
		directionFromDxDy();
		setNewValidDirectionAir();
		// Direction repair can rotate onto a hazard, so check the final step.
		if (owner->map->terrainPropertiesAt(posX+dx,posY+dy).airHealthQ8 < 0) {
			dx=dy=0;
			directionFromDxDy();
		}
	}

	wrapPosition();
	action=FLY;
	speed=unitTerrainMovementSpeed(performance[FLY], owner->map->terrainPropertiesAt(posX,posY).airSpeedQ8, dx != 0 || dy != 0);
	claimOccupiedMapSlot();
}

void Unit::handleActionGoingTarget()
{
	clearOccupiedMapSlot();
	// An explorer on patrol, on its way to one, or heading for an exploration goal.
	const bool exploring = performance[FLY] && owner->map->hasAirRoutingConstraints() && (displacement == DIS_REMOVING_BLACK_AROUND
		|| (displacement == DIS_GOING_TO_FLAG && jobPurpose == UnitJobPurpose::Explore));
    if (performance[FLY] && !owner->map->hasAirRoutingConstraints())
        flyToTarget();
    else
        findDisplacement([&](int* pathDx, int* pathDy) { return owner->map->routing().pathfindPointToPoint(posX, posY, targetX, targetY, pathDx, pathDy, movementAccess(), owner->me, performance[FLY] ? Map::GRADIENT_COST_LIMIT/GRADIENT_STEP : GOING_TARGET_MAX_PATH_LENGTH, exploring); });
	directionFromDxDy();
	// An explorer that cannot advance on its goal chooses again next time.
	if (dx == 0 && dy == 0 && exploring)
		setValidTarget(false);
	wrapPosition();

	if(dx == 0 && dy == 0)
		if (!performance[FLY]) owner->map->markImmobileUnit(posX, posY, owner->teamNumber);

	selectPreferredMovement();
	speed=unitTerrainMovementSpeed(performance[action], action == FLY
        ? owner->map->terrainPropertiesAt(posX,posY).airSpeedQ8
        : owner->map->terrainPropertiesAt(posX,posY).groundSpeedQ8, dx != 0 || dy != 0);
	claimOccupiedMapSlot();
}

void Unit::handleActionFlyingTarget()
{
    // Durable save action value; choose direct steering or the shared router.
    handleActionGoingTarget();
}

void Unit::handleActionGoingDxDy()
{
	clearOccupiedMapSlot();

	directionFromDxDy();

	wrapPosition();

	if(dx == 0 && dy == 0)
		if (!performance[FLY]) owner->map->markImmobileUnit(posX, posY, owner->teamNumber);

	selectPreferredMovement();
	speed=unitTerrainMovementSpeed(performance[action], action == FLY
        ? owner->map->terrainPropertiesAt(posX,posY).airSpeedQ8
        : owner->map->terrainPropertiesAt(posX,posY).groundSpeedQ8, dx != 0 || dy != 0);

	claimOccupiedMapSlot();

	if (verbose)
		printf("guid=(%d) MOV_GOING_DX_DY d=(%d, %d; %d).\n", gid, direction, dx, dy);
}

void Unit::handleActionEnteringBuilding()
{
	// NOTE : this is a hack : We don't delete the unit on the map
	// because we have to draw it while it is entering.
	wrapPosition();
	directionFromDxDy();
	selectPreferredMovement();
	speed=unitTerrainMovementSpeed(performance[action], action == FLY
        ? owner->map->terrainPropertiesAt(posX,posY).airSpeedQ8
        : owner->map->terrainPropertiesAt(posX,posY).groundSpeedQ8, dx != 0 || dy != 0);
}

void Unit::handleActionExitingBuilding()
{
	directionFromDxDy();
	selectPreferredMovement();
	speed=unitTerrainMovementSpeed(performance[action], action == FLY
        ? owner->map->terrainPropertiesAt(posX,posY).airSpeedQ8
        : owner->map->terrainPropertiesAt(posX,posY).groundSpeedQ8, dx != 0 || dy != 0);
	claimOccupiedMapSlot();
}

void Unit::handleActionFilling()
{
	if (!performance[FLY]) owner->map->markImmobileUnit(posX, posY, owner->teamNumber);
	directionFromDxDy();
	action=BUILD;
	speed=performance[action];
}

void Unit::handleActionAttackingTarget()
{
	if (!performance[FLY]) owner->map->markImmobileUnit(posX, posY, owner->teamNumber);
	directionFromDxDy();
	action=ATTACK_SPEED;
	speed=performance[action];
}

void Unit::handleActionHarvesting()
{
	if (!performance[FLY]) owner->map->markImmobileUnit(posX, posY, owner->teamNumber);
	directionFromDxDy();
	action=HARVEST;
	speed=performance[action];
	assert(speed!=0);
}

void Unit::handleAction(void)
{
	owner->map->clearImmobileUnit(posX, posY);
	switch (movement)
	{
		case MOV_RANDOM_GROUND:     handleActionRandomGround();     break;
		case MOV_RANDOM_FLY:        handleActionRandomFly();        break;
		case MOV_GOING_TARGET:      handleActionGoingTarget();      break;
		case MOV_FLYING_TARGET:     handleActionFlyingTarget();     break;
		case MOV_GOING_DX_DY:       handleActionGoingDxDy();        break;
		case MOV_ENTERING_BUILDING: handleActionEnteringBuilding(); break;
		case MOV_EXITING_BUILDING:  handleActionExitingBuilding();  break;
		case MOV_INSIDE:                                            break;
		case MOV_FILLING:           handleActionFilling();          break;
		case MOV_ATTACKING_TARGET:  handleActionAttackingTarget();  break;
		case MOV_HARVESTING:        handleActionHarvesting();       break;
		default:                    assert(false);                  break;
	}
}

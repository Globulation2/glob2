// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include "Unit.h"
#include "Race.h"
#include "Team.h"
#include "Map.h"
#include "gradient/MapRouting.h"
#include "GameHeader.h"

#include "Building.h"

#include "FixedPoint.h"
#include "MapInternal.h"
#include "Utilities.h"
#include "GlobalContainer.h"
#include "render/GameAnimations.h"
#include "render/UnitEffects.h"
#include <climits>

void Unit::waitForGradient()
{
	gradientDecisionPending=true;
	dx=dy=0;
	direction=UNIT_DIRECTION_NONE;
	movement=MOV_GOING_DX_DY;
}

void Unit::followPendingBuildingRoute(Building &building, BuildingRoute route)
{
	waitForGradient();
	assert(!performance[FLY]);
	if (!performance[WALK] && !performance[SWIM])
		return;
	const bool footprint = building.resolveRoute(route) == BuildingRoute::Footprint;
	int headingX, headingY;
	simplifyDirection((footprint ? building.getMidX() : building.posX) - posX,
					  (footprint ? building.getMidY() : building.posY) - posY, &headingX,
					  &headingY);
	if (!headingX && !headingY)
		return;
	const int preferred = Unit::directionFromDxDy(headingX, headingY);
	const int access = accessClass(movementAccess());
	// Match flyToTarget's preference order, but respect ground occupancy and terrain.
	for (const int offset : {0, 1, 7, 2, 6, 3, 5, 4})
	{
		const int candidate = (preferred + offset) & UNIT_DIRECTION_MASK;
		int stepX, stepY;
		Unit::dxDyFromDirection(candidate, &stepX, &stepY);
		if ((access == WATER_ONLY_CLASS &&
			 !owner->map->terrainPropertiesAt(posX + stepX, posY + stepY).swimmable) ||
			!owner->map->isFreeForGroundUnit(posX + stepX, posY + stepY, performance[SWIM] > 0,
											 owner->me))
			continue;
		dx = Sint8(stepX);
		dy = Sint8(stepY);
		direction = candidate;
		return;
	}
}

void Unit::handleMovement(void)
{
	gradientDecisionPending=false;
    directGradientDecision.reset();
	const auto priorClaim=previousClearingArea;
	// Release any clearing-area claim from a prior tick before this unit decides
	// what to do this tick. Note: distance is intentionally NOT reset here — it
	// must survive the per-tick reset (see Unit.h declaration comment).
	if (previousClearingArea)
	{
		owner->map->setClearingAreaUnclaimed(previousClearingArea->x, previousClearingArea->y, owner->teamNumber);
		previousClearingArea.reset();
	}

	if (tryClaimClearingAreaForHarvesting())
		return;

	switch (displacement)
	{
		case DIS_REMOVING_BLACK_AROUND:
			handleMovementRemovingBlackAround();
			break;
		case DIS_ATTACKING_AROUND:
			handleMovementAttackingAround();
			break;
		case DIS_CLEARING_RESOURCES:
			handleMovementClearingResources();
			break;
		case DIS_RANDOM:
			handleMovementRandom();
			break;
		case DIS_GOING_TO_FLAG:
		case DIS_GOING_TO_BUILDING:
			handleMovementGoingToFlagOrBuilding();
			break;
		case DIS_ENTERING_BUILDING:
			handleMovementEnteringBuilding();
			break;
		case DIS_INSIDE:
			handleMovementInside();
			break;
		case DIS_EXITING_BUILDING:
			handleMovementExitingBuilding();
			break;
		case DIS_GOING_TO_RESOURCE:
			handleMovementGoingToResource();
			break;
		case DIS_HARVESTING:
			handleMovementHarvesting();
			break;
		case DIS_FILLING_BUILDING:
			handleMovementFillingBuilding();
			break;
		default:
			assert(false);
			break;
	}
	// A temporary absence of guidance must not release a clearing reservation.
	// Local interactions and accepted new choices above still replace it normally.
	if (gradientDecisionPending && priorClaim && !previousClearingArea
		&& owner->map->isClearingAreaClaimed(priorClaim->x,priorClaim->y,owner->teamNumber)==NOGUID) {
		previousClearingArea=priorClaim;
		owner->map->setClearingAreaClaimed(priorClaim->x,priorClaim->y,owner->teamNumber,gid);
	}
}

bool Unit::tryClaimClearingAreaForHarvesting()
{
	// Idle painted-area clearing completes the same harvest action as a local
	// interruption, but does not require permission to interrupt another job.
	if ((hasCapability(UnitRuntimeTraits::AdjacentClearInterrupt)
		|| (displacement==DIS_RANDOM && hasCapability(UnitRuntimeTraits::ClearIdle)))
		&& hasCapability(UnitRuntimeTraits::Clear) && performance[HARVEST] &&
		medical == MED_FREE &&
		(displacement == DIS_RANDOM
		|| displacement == DIS_GOING_TO_FLAG
		|| displacement == DIS_GOING_TO_RESOURCE
		|| displacement == DIS_GOING_TO_BUILDING))
	{
		Map *map = owner->map;
		// The preceding harvest action has finished; settle its resource removal
		// and self-damage before claiming the next adjacent painted target.
		if (movement == MOV_HARVESTING)
		{
			const Resource clearedBefore = map->getResource(posX + dx, posY + dy);
			recordLethalDamage(race->getUnitType(typeNum, level[HARVEST])->harvestDamage,
							   GameplayMeasurements::CLEARING);
			map->decResource(posX + dx, posY + dy);
			if (clearedBefore != map->getResource(posX + dx, posY + dy))
				++owner->stats.events().cleared[materialIndex(
					map->resourcePropertiesByIndex(clearedBefore.type).primaryMaterial)];
			hp=int(std::max<Sint64>(INT_MIN,Sint64(hp)-race->getUnitType(typeNum, level[HARVEST])->harvestDamage));
		}
		const bool farmAreas = map->farmAreasEnabled();
		for (int tdx = -1; tdx <= 1; tdx++)
			for (int tdy = -1; tdy <= 1; tdy++)
			{
				int x = (posX + tdx) & map->wMask;
				int y = (posY + tdy) & map->hMask;
				const size_t index = (y << map->wDec) + x;
				if (map->isClearingTarget(index, owner->me, farmAreas)
					&& (performance[FLY] || !(map->areaState()[index].forbidden & owner->me)))
				{
					owner->map->setClearingAreaClaimed(posX+tdx, posY+tdy, owner->teamNumber, gid);
					previousClearingArea = ClearingAreaClaim{
						static_cast<Uint32>((posX+tdx) & map->wMask),
						static_cast<Uint32>((posY+tdy) & map->hMask)
					};
					dx = tdx;
					dy = tdy;
					movement = MOV_HARVESTING;
					return true;
				}
			}
	}
	return false;
}

// Free exploration steers by the explored map alone. When its step would enter
// terrain that hurts or stops fliers, commit to a goal around it (UnitExploration.cpp).
// With nowhere to go, take the nearest safe heading; leaving a hazard is always
// allowed. With no safe heading, random flight's terrain-safety search takes over.
void Unit::steerExplorerAroundAirHazards()
{
	const Map& map=*owner->map;
	const auto hurts=[&](int x,int y){ return map.terrainPropertiesAt(x,y).airHealthQ8<0; };
	const auto walled=[&](int x,int y){ return !map.terrainPropertiesAt(x,y).flyable || map.resourceBlocksAir(map.coordToIndex(x,y)); };
	if (!map.hasAirRoutingConstraints() || (!hurts(posX+dx,posY+dy) && !walled(posX+dx,posY+dy)))
		return;
	if (!attachedBuilding && chooseExplorationGoal())
		return;
	const int preferred=directionFromDxDy(dx,dy);
	if (preferred==UNIT_DIRECTION_NONE)
		return;
	for (const int offset : {1, -1, 2, -2, 3, -3, 4})
	{
		const int candidate=(preferred+offset)&UNIT_DIRECTION_MASK;
		int cx, cy;
		dxDyFromDirection(candidate, &cx, &cy);
		if (hurts(posX+cx,posY+cy) || !map.isFreeForMovement(posX+cx,posY+cy,AIR_MOVEMENT_CLASS,owner->me))
			continue;
		dx=cx;
		dy=cy;
		direction=candidate;
		return;
	}
	movement=MOV_RANDOM_FLY;
}

void Unit::handleMovementRemovingBlackAround()
{
	if (attachedBuilding)
	{
		if (patrolRoutedFlag()) return;
		setValidTarget(false);
		movement=MOV_GOING_DX_DY;
		int bposX=attachedBuilding->posX;
		int bposY=attachedBuilding->posY;

		int ldx=bposX-posX;
		int ldy=bposY-posY;
		int cdx, cdy;
		simplifyDirection(ldx, ldy, &cdx, &cdy);

		dx=-cdy;
		dy=cdx;
		if (!owner->map->isMapDiscovered(posX+4*cdx, posY+4*cdy, owner->sharedVisionOther))
		{
			dx=cdx;
			dy=cdy;
		}
	}
	else if (keepExplorationGoal())
	{
		movement=MOV_FLYING_TARGET;
		return;
	}
	else if ((movement!=MOV_GOING_DX_DY)||((entityRandom.nextU32()&0xFF)<0xEF))
	{
		// "c" is the center of the unit, "x" are the sample spots:
		// oxoooxo
		//ooooooooo
		//xooooooox
		//ooooooooo
		//oooocoooo
		//ooooooooo
		//xooooooox
		//ooooooooo
		// oxoooxo
		bool found = false;
		const int dxTab[8] = {-4, -2, +2, +4, +4, +2, -2, -4};
		const int dyTab[8] = {-2, -4, -4, -2, +2, +4, +4, +2};
		int tab[8];
		for (int i = 0; i < 8; i++)
		{
			tab[i] = owner->map->getExplored(posX + dxTab[i], posY + dyTab[i], owner->teamNumber);
			//also move around enemy towers:
			if(locationIsInEnemyGuardTowerRange(posX + dxTab[i], posY + dyTab[i]))tab[i]=1;
		}
		for (int di = 0; di < 8; di++)
		{
			int d = (di + direction + 4) % 8;
			//Move in a direction in which you circle counter-clockwise
			//about explored area, while exploring.
			if ((tab[d] > 0) && (tab[(d + 1) % 8] == 0) && (tab[(d + 2) % 8] == 0))
			{
				direction = (d + 1) % 8;
				dxDyFromDirection();
				movement = MOV_GOING_DX_DY;
				found = true;
				break;
			}
		}
		if (!found)
		{
			int scoreX = 0;
			int scoreY = 0;
                                        /* The next line should really be calculated only once per game.  How to do this?  The point is to avoid wrapping around the torus in considering what area is closer to us. */
                                        int maxRange = (std::min(owner->map->getW(), owner->map->getH())) / 2;
                                        /* We sample cells at various
                                           distances to decide in what
                                           direction there is more
                                           unexplored territory. */
                                        for (int range = 1; range <= maxRange; range *= 2)
                                          {
                                            for (int delta = -3; delta <= 3; delta++)
                                              {
					scoreX += owner->map->getExplored(posX - (4*range), posY + (delta*range), owner->teamNumber);
					scoreX -= owner->map->getExplored(posX + (4*range), posY + (delta*range), owner->teamNumber);
					scoreY += owner->map->getExplored(posX + (delta*range), posY - (4*range), owner->teamNumber);
					scoreY -= owner->map->getExplored(posX + (delta*range), posY + (4*range), owner->teamNumber);
                                              }
                                          }
			int cdx, cdy;
			simplifyDirection(scoreX, scoreY, &cdx, &cdy);

			if (cdx == 0 && cdy == 0)
				movement = MOV_RANDOM_FLY;
			else
			{
				dx = cdx;
				dy = cdy;
				directionFromDxDy();
				movement = MOV_GOING_DX_DY;
			}
		}
	}
	const bool flying=performance[FLY]!=0;
	const bool canWalk=performance[WALK]>0;
	const bool canSwim=performance[SWIM]>0;
	if (flying) {
		setValidTarget(false);
		if (movement==MOV_GOING_DX_DY) steerExplorerAroundAirHazards();
		if (movement==MOV_FLYING_TARGET) return;
		if (movement!=MOV_GOING_DX_DY || !owner->map->isFreeForMovement(posX+dx,posY+dy,AIR_MOVEMENT_CLASS,owner->me)) movement=MOV_RANDOM_FLY;
	} else if (movement!=MOV_GOING_DX_DY
		|| (!canWalk && (!canSwim || !owner->map->terrainPropertiesAt(posX+dx,posY+dy).swimmable))
		|| !owner->map->isFreeForGroundUnit(posX+dx,posY+dy,canSwim,owner->me)) movement=performance[FLY]?MOV_RANDOM_FLY:MOV_RANDOM_GROUND;
}

namespace
{
struct AttackCandidate { int x, y, quality; };
// Scan scratch for the simulation thread; nothing survives the call.
thread_local std::vector<AttackCandidate> attackCandidates;
thread_local std::vector<MapRouting::PointTarget> attackTargetCells;
thread_local std::vector<MapRouting::PointTargetResult> attackTargetResults;
}

void Unit::handleMovementAttackingAround()
{
	int quality=INT_MAX; // Smaller is better.
	movement=MOV_RANDOM_GROUND;

	if (hasCapability(UnitRuntimeTraits::Melee) && performance[ATTACK_SPEED]) {
	///Don't change targets if we still have a valid target
	if (auto off = owner->map->doesUnitTouchEnemy(this))
	{
		dx = off->dx;
		dy = off->dy;
		targetX = posX+dx;
		targetY = posY+dy;
		movement=MOV_ATTACKING_TARGET;
	}
	else
	{
		// we look for the best target to attack around us
		const int radius=runtimeTraits().attackSearchRadius;
		attackCandidates.clear();
		for (int x=-radius; x<=radius; x++)
		{
			for (int y=-radius; y<=radius; y++)
			{
				if (owner->map->isFOWDiscovered(posX+x, posY+y, owner->sharedVisionOther))
				{
					if (attachedBuilding &&
						owner->map->warpDistSquare(posX+x, posY+y, attachedBuilding->posX, attachedBuilding->posY)
							>((int)attachedBuilding->unitStayRange*(int)attachedBuilding->unitStayRange))
						continue;
					Uint16 gid;
					gid=owner->map->getBuilding(posX+x, posY+y);
					if (gid!=NOGBID)
					{
						int team=Building::GIDtoTeam(gid);
						if (owner->attackableTeams() & (Team::teamNumberToMask(team)))
						{
							int id=Building::GIDtoID(gid);
							int newQuality=((x*x+y*y)<<Q8_FIXED_POINT_SHIFT);
							Building *b=owner->ctx.teams[team]->myBuildings[id];
							int shootDamage=b->runtime->damage(typeNum);
							newQuality/=(1+shootDamage);
							attackCandidates.push_back({x, y, newQuality});
						}
					}
					gid=owner->map->getGroundUnit(posX+x, posY+y);
					if (gid!=NOGUID)
					{
						int team=Unit::GIDtoTeam(gid);
						Uint32 tm=(Team::teamNumberToMask(team));
						if (owner->attackableTeams() & tm)
						{
							int id=Building::GIDtoID(gid);
							Unit *u=owner->ctx.teams[team]->myUnits[id];
							if (((owner->sharedVisionExchange & tm)==0))
							{
								int attackStrength=u->getRealAttackStrength();
								int newQuality=Uint32((x*x+y*y)<<Q8_FIXED_POINT_SHIFT)/(Uint32(attackStrength)+1u);
								attackCandidates.push_back({x, y, newQuality});
							}
						}
					}
				}
			}
		}
		acquireBestAttackTarget(quality);
	}

	}

	// if we haven't found anything satisfactory, follow guard area gradients
	const bool hasGuardArea=owner->map->paintedAreaTileCount(GuardArea,owner->teamNumber)!=0;
	if (movement==MOV_RANDOM_GROUND && !attachedBuilding && !hasGuardArea) setValidTarget(false);
	if (movement == MOV_RANDOM_GROUND && (attachedBuilding ||
		hasGuardArea))
	{

		// Under guard-area balancing a crowded area's tiles sit below the goal
		// value, so "inside" is the painted bit there.
		const Uint16* guardGradient = performance[FLY] || attachedBuilding ? nullptr
			: owner->map->routing().getGuardAreasGradient(owner->teamNumber, movementAccess());
		if (!performance[FLY] && !attachedBuilding && !guardGradient) { waitForGradient(); return; }
		const bool balancing = owner->ctx.gameHeader->hasExperiment(ExperimentId::GuardAreaBalancing);
		auto insideGuardArea = [&](int x, int y)
		{
			if (balancing || performance[FLY])
				return owner->map->isGuardArea(x, y, owner->me);
			return guardGradient[owner->map->coordToIndex(x, y)] == GRADIENT_AT_GOAL;
		};
		if (!attachedBuilding && performance[FLY] && !owner->map->hasAirRoutingConstraints()
            && !balancing && !insideGuardArea(posX,posY)) {
            const auto* field=owner->map->routing().getGuardAreasGradient(owner->teamNumber,MovementAccess::Air);
            if(!field){owner->map->routing().gradientMovementDemand({GradientFieldFamily::Guard,Uint8(owner->teamNumber),AIR_MOVEMENT_CLASS});waitForGradient();return;}
            Sint32 goalX=0,goalY=0;
            setValidTarget(owner->map->routing().getGlobalGradientDestination(field,posX,posY,&goalX,&goalY));
            const GradientFieldKey key{GradientFieldFamily::Guard,Uint8(owner->teamNumber),AIR_MOVEMENT_CLASS};
            if(validTarget()){directGradientDecision=key;owner->map->routing().gradientMovementDemand(key);}
            else owner->map->routing().directGradientMovement(key,posX,posY,entityRandom,field,false,false);
            if (validTarget()) { targetX=goalX; targetY=goalY; }
            movement=validTarget()?MOV_FLYING_TARGET:MOV_RANDOM_FLY;
            return;
        }
		if (!attachedBuilding && findDisplacement([&](int* pathDx, int* pathDy) { return owner->map->routing().pathfindArea(entityRandom, MapRouting::AreaKind::Guard, owner->teamNumber, movementAccess(), posX, posY, pathDx, pathDy); }))

		{
			directionFromDxDy();
			movement = MOV_GOING_DX_DY;
			// get the target position of guard area for display
			owner->map->routing().getGlobalGradientDestination(owner->map->routing().getGuardAreasGradient(owner->teamNumber, movementAccess()), posX, posY, &targetX, &targetY);
			setValidTarget(true);
		}
		else if (attachedBuilding || insideGuardArea(posX, posY))
		{
			// are we into the guard area or war flag, and we have to go to the least known area.
			int bestExplored = 3*EXPLORED_FRESH;
			int bestDirection = -1;
			const bool flying=performance[FLY]!=0;
			const bool canWalk=performance[WALK]>0;
			const bool canSwim=performance[SWIM]>0;
			for (int di = 0; di < 8; di++)
			{
				int d = (direction + di) & UNIT_DIRECTION_MASK;
				int cdx, cdy;
				dxDyFromDirection(d, &cdx, &cdy);
				if (flying ? !owner->map->isFreeForMovement(posX+cdx,posY+cdy,AIR_MOVEMENT_CLASS,owner->me)
					: ((!canWalk && (!canSwim || !owner->map->terrainPropertiesAt(posX+cdx,posY+cdy).swimmable))
						|| !owner->map->isFreeForGroundUnit(posX+cdx,posY+cdy,canSwim,owner->me)))
					continue;
				if (attachedBuilding)
				{
					if (owner->map->warpDistSquare(posX + cdx, posY + cdy, attachedBuilding->posX, attachedBuilding->posY)
						> ((int)attachedBuilding->unitStayRange * (int)attachedBuilding->unitStayRange))
						continue;
				}
				else
				{
					if (!insideGuardArea(posX + cdx, posY + cdy))
						continue;
				}
				int explored = owner->map->getExplored(posX + 2*cdx, posY + 2*cdy, owner->teamNumber);
				explored += owner->map->getExplored(posX + 2*cdx - cdy, posY + 2*cdy + cdx, owner->teamNumber);
				explored += owner->map->getExplored(posX + 2*cdx + cdy, posY + 2*cdy - cdx, owner->teamNumber);
				if (bestExplored > explored)
				{
					bestExplored = explored;
					bestDirection = d;
				}
			}
			if (bestDirection >= 0)
			{
				direction = bestDirection;
				dxDyFromDirection();
				movement = MOV_GOING_DX_DY;
				setValidTarget(false);
			}
			else
			{
				movement = MOV_RANDOM_GROUND;
				setValidTarget(false);
			}
		}
		else
		{
			// this case happens when no movement could be found because of busy places or because we are in a guard area or because there is no guard area
			movement = MOV_RANDOM_GROUND;
			setValidTarget(false);
		}
	}
	if (performance[FLY] && movement==MOV_RANDOM_GROUND) movement=MOV_RANDOM_FLY;
}

// Candidates are considered in scan order: each one better than the target held
// so far is searched for, and the step of that search is kept even when it
// fails. Ground units resolve every candidate with one bounded search, which
// answers exactly what the separate searches would.
void Unit::acquireBestAttackTarget(int& quality)
{
	if (attackCandidates.empty())
		return;
	if (performance[FLY])
	{
		for (const auto& c : attackCandidates)
			tryAcquireAttackTarget(c.x, c.y, c.quality, quality);
		return;
	}
	auto& targets = attackTargetCells;
	targets.clear();
	for (const auto& c : attackCandidates)
		targets.push_back({posX + c.x, posY + c.y});
	owner->map->routing().pathfindPointTargets(posX, posY, targets, movementAccess(), owner->me,
		GOING_TARGET_MAX_PATH_LENGTH, attackTargetResults);
	for (std::size_t i = 0; i < attackCandidates.size(); ++i)
	{
		const auto& c = attackCandidates[i];
		if (c.quality >= quality)
			continue;
		const auto& r = attackTargetResults[i];
		dx = r.reached ? r.dx : 0;
		dy = r.reached ? r.dy : 0;
		if (r.reached)
			acceptAttackTarget(c.x, c.y, c.quality, quality);
	}
}

void Unit::tryAcquireAttackTarget(int x, int y, int newQuality, int& quality)
{
	if (newQuality >= quality)
		return;
    bool pathfind = findDisplacement([&](int* pathDx,int* pathDy) {
        return owner->map->routing().pathfindPointToPoint(posX,posY,posX+x,posY+y,pathDx,pathDy,
            movementAccess(),owner->me,performance[FLY] ? Map::GRADIENT_COST_LIMIT/GRADIENT_STEP : GOING_TARGET_MAX_PATH_LENGTH);
    });
	if (!pathfind)
		return;
	acceptAttackTarget(x, y, newQuality, quality);
}

void Unit::acceptAttackTarget(int x, int y, int newQuality, int& quality)
{
	if (abs(x)<=1 && abs(y)<=1)
	{
		movement=MOV_ATTACKING_TARGET;
		dx=x;
		dy=y;
	}
	else
	{
		movement=performance[FLY]?MOV_FLYING_TARGET:MOV_GOING_TARGET;
	}
	targetX=posX+x;
	targetY=posY+y;
	setValidTarget(true);
	quality=newQuality;
}

void Unit::handleMovementClearingResources()
{
	if (!hasCapability(UnitRuntimeTraits::Clear) || !performance[HARVEST]) {
		stopAttachedForBuilding(false); movement=performance[FLY]?MOV_RANDOM_FLY:MOV_RANDOM_GROUND; return;
	}
	Map *map=owner->map;
	if (movement==MOV_HARVESTING)
	{
		const Resource clearedBefore = map->getResource(posX + dx, posY + dy);
		recordLethalDamage(race->getUnitType(typeNum, level[HARVEST])->harvestDamage,
						   GameplayMeasurements::CLEARING);
		map->decResource(posX + dx, posY + dy);
		if (clearedBefore != map->getResource(posX + dx, posY + dy))
			++owner->stats.events().cleared[materialIndex(
				map->resourcePropertiesByIndex(clearedBefore.type).primaryMaterial)];
		hp=int(std::max<Sint64>(INT_MIN,Sint64(hp)-race->getUnitType(typeNum, level[HARVEST])->harvestDamage));
	}

	int bx=attachedBuilding->posX;
	int by=attachedBuilding->posY;
	int usr=attachedBuilding->unitStayRange;
	int usr2=usr*usr;
	for (int tdx=-1; tdx<=1; tdx++)
		for (int tdy=-1; tdy<=1; tdy++)
		{
			int x=posX+tdx;
			int y=posY+tdy;
			if (map->warpDistSquare(x, y, bx, by)<=usr2 && map->isClearableResourceForMaterials(x, y, attachedBuilding->clearingMaterialMask) && (performance[FLY] || !map->isForbidden(x, y, owner->me)))
			{
				dx=tdx;
				dy=tdy;
				movement=MOV_HARVESTING;
				return;
			}
		}

	assert(attachedBuilding);
    if (performance[FLY] && !map->hasAirRoutingConstraints()) {
        bool source=validTarget() && map->warpDistSquare(targetX,targetY,bx,by)<=usr2
            && map->isClearableResourceForMaterials(targetX,targetY,attachedBuilding->clearingMaterialMask);
        if (!source) {
            if (map->routing().requestBuildingField(attachedBuilding,MovementAccess::Air,BuildingRoute::Clearing)==FieldReadiness::Pending) {
                waitForGradient();
                return;
            }
            const auto* field=map->routing().buildingGradient(attachedBuilding,MovementAccess::Air,BuildingRoute::Clearing);
            source=field && map->routing().getGlobalGradientDestination(field,posX,posY,&targetX,&targetY);
        }
        setValidTarget(source);
        if (source) movement=MOV_FLYING_TARGET;
        else { stopAttachedForBuilding(false); movement=MOV_RANDOM_FLY; }
        return;
    }
	const auto route = findGradientDisplacement(
		[&](int *pathDx, int *pathDy)
		{
			return map->routing().queryBuildingStep(entityRandom, attachedBuilding, movementAccess(), posX, posY,
										  pathDx, pathDy, BuildingRoute::Clearing);
		});
	if (route == StepResult::Pending)
	{
        if (performance[FLY]) waitForGradient();
        else followPendingBuildingRoute(*attachedBuilding, BuildingRoute::Clearing);
		return;
	}
	if (route==StepResult::Step)
	{
		directionFromDxDy();
		movement=MOV_GOING_DX_DY;
	}
	else if (attachedBuilding->anyResourceToClear[swimAccessVariant(accessClass(movementAccess()))]==2)
	{
		stopAttachedForBuilding(false);
		movement=performance[FLY]?MOV_RANDOM_FLY:MOV_RANDOM_GROUND;
	}
	else
		movement=performance[FLY]?MOV_RANDOM_FLY:MOV_RANDOM_GROUND;
}

void Unit::handleMovementRandom()
{
	Map *map=owner->map;
	std::optional<Offset> enemyOff;
	if ((hasCapability(UnitRuntimeTraits::LegacyPerformancePolicies) || (hasCapability(UnitRuntimeTraits::Melee) && hasCapability(UnitRuntimeTraits::CombatInterrupt))) && performance[ATTACK_SPEED] && medical==MED_FREE)
		enemyOff = map->doesUnitTouchEnemy(this);
	if (enemyOff)
	{
		dx = enemyOff->dx;
		dy = enemyOff->dy;
		movement=MOV_ATTACKING_TARGET;
	}
	else if (!performance[FLY] && map->getForbidden(posX, posY)&owner->me)
	{
		const auto escape = findGradientDisplacement([&](int* pathDx, int* pathDy) { return map->routing().queryForbiddenStep(nullptr, owner->teamNumber, movementAccess(), posX, posY, pathDx, pathDy); });
		if (escape == StepResult::Pending) { waitForGradient(); return; }
		if (escape == StepResult::Step)

			directionFromDxDy();
		else
		{
			dx=0;
			dy=0;
			direction=UNIT_DIRECTION_NONE;
		}
		movement=MOV_GOING_DX_DY;
	}
	else if(hasCapability(UnitRuntimeTraits::ClearIdle) && hasCapability(UnitRuntimeTraits::Clear) && performance[HARVEST]
		&& map->hasClearingArea(owner->teamNumber))
	{
		// g==0: on obstacle. g==1: no clearing area reachable from this cell.
		// Both cases mean "nothing found".
		const Uint16 *clearAreasGradient = owner->map->routing().getClearAreasGradient(owner->teamNumber, movementAccess());
        if(!clearAreasGradient) {
            if(medical==MED_FREE && foodStepsLeft(trigHungry)>0)
                map->routing().gradientMovementDemand({GradientFieldFamily::Clear,Uint8(owner->teamNumber),Uint8(movementAccess())});
            waitForGradient();return;
        }

		Uint16 g = clearAreasGradient[owner->map->coordToIndex(posX, posY)];
		int distance = gradientTiles(g);
        if(g<=GRADIENT_UNREACHABLE && medical==MED_FREE && foodStepsLeft(trigHungry)>0) {
            const GradientFieldKey key{GradientFieldFamily::Clear,Uint8(owner->teamNumber),Uint8(movementAccess())};
            map->routing().gradientMovementDemand(key);
            map->routing().gradientMovementOutcome({key,posX,posY,entityRandom},clearAreasGradient,{});
        }
		if(g > GRADIENT_UNREACHABLE && distance < foodStepsLeft(trigHungry) && medical == MED_FREE)
		{
			int tempTargetX, tempTargetY;
			bool path = owner->map->routing().getGlobalGradientDestination(clearAreasGradient, posX, posY, &tempTargetX, &tempTargetY);
			int guid = owner->map->isClearingAreaClaimed(tempTargetX, tempTargetY, owner->teamNumber);
			int other_distance = INT_MAX;
			if(guid != NOGUID)
			{
				Unit* unit = owner->myUnits[GIDtoID(guid)];
				if(unit)
					other_distance = unit->previousClearingAreaDistance;
			}
			if(path && distance < other_distance)
			{
				dx=0;
				dy=0;
                const bool direct=performance[FLY] && !map->hasAirRoutingConstraints();
                if(direct) {
                    directGradientDecision=GradientFieldKey{GradientFieldFamily::Clear,Uint8(owner->teamNumber),Uint8(movementAccess())};
                    map->routing().gradientMovementDemand(*directGradientDecision);
                }
                if (!direct)
                    findDisplacement([&](int* pathDx, int* pathDy) { return owner->map->routing().queryAreaStep(entityRandom, MapRouting::AreaKind::Clear, owner->teamNumber, movementAccess(), posX, posY, pathDx, pathDy)==StepResult::Step; });


				targetX = tempTargetX;
				targetY = tempTargetY;
				previousClearingArea = ClearingAreaClaim{
					static_cast<Uint32>(tempTargetX),
					static_cast<Uint32>(tempTargetY)
				};
				previousClearingAreaDistance = distance;

				if(guid != NOGUID)
				{
					Unit* unit = owner->myUnits[GIDtoID(guid)];
					if(unit)
					{
						unit->previousClearingArea.reset();
						unit->previousClearingAreaDistance=UNIT_CLEAR_AREA_DISTANCE_NONE;
					}
				}

				//Find clearing resource
				directionFromDxDy();
				movement = MOV_GOING_DX_DY;
				owner->map->setClearingAreaClaimed(targetX, targetY, owner->teamNumber, gid);
				setValidTarget(true);
                if (direct) movement=MOV_FLYING_TARGET;
			}
			else
				movement=performance[FLY]?MOV_RANDOM_FLY:MOV_RANDOM_GROUND;
		}
		else
			movement=performance[FLY]?MOV_RANDOM_FLY:MOV_RANDOM_GROUND;
	}
	else
		movement=performance[FLY]?MOV_RANDOM_FLY:MOV_RANDOM_GROUND;
}

void Unit::handleMovementGoingToFlagOrBuilding()
{
	Map *map=owner->map;

	std::optional<Offset> enemyOff;
	if ((hasCapability(UnitRuntimeTraits::LegacyPerformancePolicies) || (hasCapability(UnitRuntimeTraits::Melee) && hasCapability(UnitRuntimeTraits::CombatInterrupt))) && performance[ATTACK_SPEED] && medical==MED_FREE)
		enemyOff = map->doesUnitTouchEnemy(this);
	if (enemyOff)
	{
		dx = enemyOff->dx;
		dy = enemyOff->dy;
		movement=MOV_ATTACKING_TARGET;
	}
	else if (performance[FLY] && !map->hasAirRoutingConstraints())
	{
		movement=MOV_FLYING_TARGET;
	}
	else if (performance[FLY] && activity==ACT_FLAG && jobPurpose==UnitJobPurpose::Explore && approachRoutedFlag(false))
		return;
	else
	{
		const auto route = activity == ACT_FLAG
							   ? (jobPurpose == UnitJobPurpose::Clear ? BuildingRoute::Clearing
																	  : BuildingRoute::Combat)
							   : BuildingRoute::Footprint;
		const auto result = findGradientDisplacement(
			[&](int *pathDx, int *pathDy)
			{
				return map->routing().queryBuildingStep(entityRandom, targetBuilding, movementAccess(), posX, posY,
											  pathDx, pathDy, route);
			});
		if (result == StepResult::Pending) {
            if (performance[FLY]) waitForGradient();
            else followPendingBuildingRoute(*targetBuilding, route);
        }
		else if (result == StepResult::Step)
			movement = MOV_GOING_DX_DY;
		else
		{
			stopAttachedForBuilding(true);
			movement = performance[FLY] ? MOV_RANDOM_FLY : MOV_RANDOM_GROUND;
		}
	}
}

void Unit::handleMovementEnteringBuilding()
{
	movement=MOV_ENTERING_BUILDING;
}

void Unit::handleMovementInside()
{
	movement=MOV_INSIDE;
}

void Unit::handleMovementExitingBuilding()
{
	bool exitFound;
	if (performance[FLY])
		exitFound=findDisplacement([&](int* pathDx, int* pathDy) { return attachedBuilding->findAirExit(&posX, &posY, pathDx, pathDy); });
	else
		exitFound=findDisplacement([&](int* pathDx, int* pathDy) { return attachedBuilding->findGroundExit(&posX, &posY, pathDx, pathDy, performance[SWIM],performance[WALK]>0); });
	if (exitFound)
	{
		jobPurpose=UnitJobPurpose::None;
		activity=ACT_RANDOM;
		movement=MOV_EXITING_BUILDING;
		owner->ctx.animations->onUnitLeftBuilding(*owner->map, gid, posX, posY, dx, dy, owner, UnitEffect::emergeTicks(speed));
		attachedBuilding->removeUnitFromInside(this);
		attachedBuilding->updateConstructionState();
		attachedBuilding=NULL;
		setTargetBuilding(NULL);
		assert(ownExchangeBuilding==NULL);
		assert(needToRecheckMedical());
	}
	else
	{
		movement=MOV_INSIDE;
	}
}

void Unit::handleMovementGoingToResource()
{
    if(owner->map->activeClaimsEnabled() && materialClaimDecision()) {
        if(activeMaterialClaim || !attachedBuilding || !projectsSupplierFetch(*attachedBuilding,destinationPurpose)) {
            handleActiveMaterialMovement();return;
        }
    }
    handleClassicMaterialMovement();
}

void Unit::handleClassicMaterialMovement()
{
    const MaterialClaimObservation claimObservation{*this};
	Map *map=owner->map;

	if (performance[FLY] && !map->hasAirRoutingConstraints()) {
        // Reuse the shared destination query only when the old source expires;
        // ordinary travel neither follows nor refreshes a movement field.
        const auto sourceAvailable=[&] {
            return map->routing().materialDestinationValidSlot(owner->teamNumber,destinationPurpose,MovementAccess::Air,
                targetX,targetY,attachedBuilding && attachedBuilding->fetchesFromMarkets(),attachedBuilding);
        };
        const bool needsDestination=!validTarget() || !sourceAvailable();
        const Uint16* demandField=nullptr;
        std::optional<GradientFieldKey> demandKey;
        if(needsDestination) {
            setValidTarget(false);
            const bool sharedMarkets=attachedBuilding && attachedBuilding->fetchesFromMarkets();
            demandField=map->routing().getMaterialGradientSlot(owner->teamNumber,destinationPurpose,MovementAccess::Air,sharedMarkets,attachedBuilding,&demandKey);
            if(!demandField){if(demandKey)map->routing().gradientMovementDemand(*demandKey);waitForGradient();return;}
        }
        const auto observeFlight=[&](bool moved,bool valid) {
            if(!demandKey)return;
            if(moved && valid){directGradientDecision=*demandKey;map->routing().gradientMovementDemand(*demandKey);}
            else map->routing().directGradientMovement(*demandKey,posX,posY,entityRandom,demandField,moved,valid);
        };
        if (needsDestination && !findMaterialDestination(destinationPurpose,&targetX,&targetY,nullptr,
                attachedBuilding && attachedBuilding->fetchesFromMarkets(),attachedBuilding)) {
            observeFlight(false,false);
            // A reachable but stale field can resolve to an expired source.
            // Keep the assignment while the normal demand recovery refreshes it.
            if (map->routing().queryMaterialDistance(owner->teamNumber,destinationPurpose,MovementAccess::Air,
                    posX,posY,nullptr,attachedBuilding && attachedBuilding->fetchesFromMarkets(),attachedBuilding)!=RouteResult::Reachable)
                stopAttachedForBuilding(false);
            movement=MOV_RANDOM_FLY;
            return;
        }
        // A published field may still point to a depleted source. Wait for its
        // requested recovery rather than repeatedly steering toward a dead goal.
        if (!sourceAvailable()) {
            observeFlight(false,false);
            setValidTarget(false);
            movement=MOV_RANDOM_FLY;
            return;
        }
        observeFlight(true,true);
        setValidTarget(true);
        movement=MOV_FLYING_TARGET;
        return;
    }

	int teamNumber=owner->teamNumber;
	const auto access=movementAccess();
	bool stopWork;
	const bool withMarkets=attachedBuilding && attachedBuilding->fetchesFromMarkets();
    bool projectedValid=false;
	const auto result = findGradientDisplacement([&](int* pathDx, int* pathDy) { return map->routing().queryMaterialStep(entityRandom, teamNumber, destinationPurpose, access, posX, posY, pathDx, pathDy, &stopWork, attachedBuilding, withMarkets,&targetX,&targetY,&projectedValid); });
    setValidTarget(projectedValid);
	if (result == StepResult::Pending || result == StepResult::AtGoal) { waitForGradient(); return; }
	if (result == StepResult::Step)
	{
		directionFromDxDy();
		movement=MOV_GOING_DX_DY;
        // The projection came from the actual first step and the same field.
        // It describes this decision, not a commitment across future rebuilds.
	}
	else
	{
		if (stopWork)
			stopAttachedForBuilding(false);
		movement=performance[FLY]?MOV_RANDOM_FLY:MOV_RANDOM_GROUND;
	}
}

void Unit::handleMovementHarvesting()
{
	movement=MOV_HARVESTING;
}

void Unit::handleMovementFillingBuilding()
{
	movement=MOV_FILLING;
}

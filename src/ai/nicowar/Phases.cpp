// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2006-2026 Bradley Arsenault

#include "AITelemetryFields.h"
#include "AINicowar.h"
#include "Utilities.h"
#include "Unit.h"

using namespace AISharedRuntime;
using namespace AISharedRuntime::Gradients;
using namespace AISharedRuntime::Construction;
using namespace AISharedRuntime::Management;
using namespace AISharedRuntime::Conditions;
using namespace AISharedRuntime::SearchTools;



void NewNicowar::check_phases(Runtime& runtime)
{
	telemetry.count(AITrace::AI5::NewNicowar_check_phases_calls);
	const TeamStat* stat=&runtime.observedTeam().statistics;
	const auto& rules=*runtime.observation().configuration;

	///Qualifications for the growth phase:
	///1) Less than strategy.growth_phase_unit_max units
	if(stat->totalUnit<strategy.growth_phase_unit_max)
	{
		growth_phase=true;
	}
	else
	{
		growth_phase=false;
	}

	///Qualifications for the skilled work phase:
	///1) More than strategy.skilled_work_phase_unit_min units
	if(stat->totalUnit>=strategy.skilled_work_phase_unit_min)
	{
		skilled_work_phase=true;
	}
	else
	{
		skilled_work_phase=false;
	}

	///Qualifications for the upgrading phase 1:
	///1) At least strategy.upgrading_phase_1_school_min schools
	///2) At least strategy.upgrading_phase_1_unit_min units
	///3) At least strategy.upgrading_phase_1_trained_worker_min of them are trained for upgrading to level 2
	BuildingSearch schools(runtime);
	schools.add_condition(new ProvidesBuildingCapability(BuildingDemand::TrainConstruction));
	schools.add_condition(new NotUnderConstruction);
	const int school_counts=schools.count_buildings();
	const int trained_count=stat->workersByConstructionLevel[1] + stat->workersByConstructionLevel[2] + stat->workersByConstructionLevel[3];

	if(!rules.isUnitUpgradesDisabled() && stat->totalUnit>=strategy.upgrading_phase_1_unit_min && school_counts>=strategy.upgrading_phase_1_school_min && trained_count>strategy.upgrading_phase_1_trained_worker_min)
	{
		upgrading_phase_1=true;
	}
	else
	{
		upgrading_phase_1=false;
	}

	///Qualifications for the upgrading phase 2:
	///1) At least strategy.upgrading_phase_2_school_min level 2 or level 3 schools
	///2) At least strategy.upgrading_phase_2_unit_min units
	///3) At least strategy.upgrading_phase_2_trained_worker_min of them are trained for upgrading to level 3
	BuildingSearch schools_2(runtime);
	schools_2.add_condition(new ProvidesBuildingCapability(BuildingDemand::TrainConstruction));
	schools_2.add_condition(new NotUnderConstruction);
	schools_2.add_condition(new BuildingLevel(2));
	BuildingSearch schools_3(runtime);
	schools_3.add_condition(new ProvidesBuildingCapability(BuildingDemand::TrainConstruction));
	schools_3.add_condition(new NotUnderConstruction);
	schools_3.add_condition(new BuildingLevel(3));
	const int school_counts_2=schools_2.count_buildings() + schools_3.count_buildings();
	const int trained_count_2=runtime.get_team_stats().workersByConstructionLevel[2] + stat->workersByConstructionLevel[3];

	if(!rules.isUnitUpgradesDisabled() && stat->totalUnit>=strategy.upgrading_phase_2_unit_min && school_counts_2>=strategy.upgrading_phase_2_school_min && trained_count_2>strategy.upgrading_phase_2_trained_worker_min)
	{
		upgrading_phase_2=true;
	}
	else
	{
		upgrading_phase_2=false;
	}

	///Qualifications for the war preparation phase:
	///1) At least strategy.war_preparation_phase_unit_min units
	///2) Less than strategy.war_preparation_phase_barracks_max barracks OR
	///3) Less than strategy.war_preparation_phase_trained_warrior_max trained warriors
	BuildingSearch barracks(runtime);
	barracks.add_condition(new ProvidesBuildingCapability(BuildingDemand::TrainAttackStrength));
	int barracks_count=barracks.count_buildings();

	// Standard phases wait for trained warriors and sufficient barracks. With
	// training disabled neither requirement can become true through investment,
	// so progress uses the standing army and omits the barracks prerequisite.
	int warrior_count=rules.isUnitUpgradesDisabled() ? stat->meleeUnits : 0;
	for(int i=rules.isUnitUpgradesDisabled() ? AI_NICOWAR_MAX_UPGRADE_LEVEL+1 : strategy.minimum_warrior_level_for_trained; i<=AI_NICOWAR_MAX_UPGRADE_LEVEL; ++i)
	{
		warrior_count += stat->upgradeState[ATTACK_SPEED][i];
	}

	if(!rules.isPeacefulModeEnabled() && stat->totalUnit>=strategy.war_preparation_phase_unit_min && (warrior_count < strategy.war_preparation_phase_trained_warrior_max || (!rules.isUnitUpgradesDisabled() && barracks_count<strategy.war_preparation_phase_barracks_max)))
	{
		war_preparation=true;
	}
	else
	{
		war_preparation=false;
	}

	///Qualifications for the war phase:
	///At least strategy.war_phase_trained_warrior_min trained warriors
	if(!rules.isPeacefulModeEnabled() && warrior_count >= strategy.war_phase_trained_warrior_min)
	{
		war=true;
	}
	else
	{
		war=false;
	}

	///Qualifications for the fruit phase:
	///At least strategy.fruit_phase_unit_min units, and fruits on the map
	if(runtime.is_fruit_on_map() && stat->totalUnit >= strategy.fruit_phase_unit_min)
	{
		fruit_phase=true;
	}
	else
	{
		fruit_phase=false;
	}
	
	///Qualifications for the starving recovery phase:
	///1) More than strategy.starvation_recovery_phase_starving_no_inn_min_percent % units hungry but not able to eat
	///2) At least one unit (because of division by 0)
	if(!rules.isHungerDisabled() && stat->totalUnit > AI_NICOWAR_STARVATION_MIN_UNITS)
	{
		const auto total_starving_percent = static_cast<Sint64>(stat->needFoodNoInns) * 100 / stat->totalUnit;
		if(total_starving_percent >= strategy.starvation_recovery_phase_starving_no_inn_min_percent)
		{
			starving_recovery=true;
		}
		else
		{
			starving_recovery=false;
		}
	}
	else
	{
		starving_recovery=false;
	}
	
	///Qualifications for the no worker phase:
	///1) More than strategy.no_workers_phase_free_worker_minimum_percen % workers free
	///2) No needed jobs
	///3) At least one worker (because of division by 0)
	if(stat->carriers > 0)
	{
		const auto workers_free = (static_cast<Sint64>(stat->idleCarriers) - stat->totalNeeded) * 100 / stat->carriers;
		if(workers_free > strategy.no_workers_phase_free_worker_minimum_percent)
		{
			no_workers_phase=true;
		}
		else
		{
			no_workers_phase=false;
		}
	}
	else
	{
		no_workers_phase=false;
	}
	
	///Qualifications for the can swim phase:
	///1) At least one worker that can swim
	int total_can_swim=0;
	for(int i=0; i<AI_NICOWAR_LEVEL_COUNT; ++i)
		total_can_swim += runtime.observation().capabilityUpgradeCount(*stat,UnitRuntimeTraits::Transport,SWIM,i);
	if(total_can_swim>0)
	{
		can_swim=true;
	}
	else
	{
		can_swim=false;
	}
	
	///Qualifications for the defend explorers phase
	///1) Prestige, not counting this teams prestige, is more than 0, indicating that ground attacking explorers are being created
	if(!rules.isPeacefulModeEnabled() && runtime.observation().totalPrestige - runtime.observedTeam().prestige > 0)
	{
		defend_explorers=true;
	}
	else
	{
		defend_explorers=false;
	}
	
	///Qualifications for the explorer attack preparation phase
	//1) This teams prestige greater than 0
	if(!rules.isPeacefulModeEnabled() && !rules.isUnitUpgradesDisabled() && runtime.observedTeam().prestige > 0)
	{
		explorer_attack_preparation_phase = true;
	}
	else
	{
		explorer_attack_preparation_phase = false;
	}
	
	///Qualifications for the explorer attack phase
	//1) The minimum number of trained explorers is greater than offense_explorer_minimum
	if(!rules.isPeacefulModeEnabled() && runtime.observation().capabilityUpgradeCount(*stat,UnitRuntimeTraits::MagicGround,MAGIC_ATTACK_GROUND,AI_NICOWAR_EXPLORER_MAX_LEVEL) > strategy.offense_explorer_minimum)
	{
		explorer_attack_phase = true;
	}
	else
	{
		explorer_attack_phase = false;
	}
}


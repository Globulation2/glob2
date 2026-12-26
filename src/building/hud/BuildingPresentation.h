// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "BuildingStock.h"
#include "Material.h"
#include "BuildingType.h"
#include <Toolkit.h>
#include <GraphicContext.h> // GAGCore::Sprite
#include <StringTable.h>
#include <cassert>

// Both ground and overlay buildings use the concrete variant's sprite frames.
// Healthless stock flags keep their base frame; connections take precedence.
inline int buildingSpriteFrame(const BuildingType& type, int hp, int effectiveMaxHp, Uint8 connectionMask)
{
    if (type.crossConnectMultiImage) return type.gameSpriteImage + connectionMask;
    if (type.gameSpriteCount == 1 || effectiveMaxHp <= 0) return type.gameSpriteImage;
    assert(hp >= 0 && hp <= effectiveMaxHp);
    const int damage = type.gameSpriteCount
        - (Sint64(hp) * type.gameSpriteCount) / (Sint64(effectiveMaxHp) + 1) - 1;
    assert(damage >= 0);
    return type.gameSpriteImage + damage;
}

// Where a building's game sprite frame is drawn, from the top-left corner of its
// footprint: anchored at the footprint's bottom-right corner, so a frame taller
// than the footprint rises above it. Its shadow layer shares the frame's corner.
struct BuildingSpriteOffset { int dx, dy; };
inline BuildingSpriteOffset buildingSpriteOffset(const BuildingType& type, GAGCore::Sprite& sprite, int frame)
{
    return {(type.width << 5) - sprite.getW(frame), (type.height << 5) - sprite.getH(frame)};
}

// Sites and completed levels share the family explanation.
inline std::string buildingHelpTopic(const std::string &variant)
{
    return "building " + variant.substr(0, variant.find('.'));
}

inline std::string buildingDisplayName(const BuildingType& type)
{
    const auto& name=type.presentation.displayName;
    const std::string key="["+name+"]";
    const auto* strings=GAGCore::Toolkit::getStringTable();
    return strings->doesStringExist(key) ? strings->getString(key) : name;
}

// A mixed physical attractor needs its own counts below the HP/inside header.
// Ordinary buildings and flags retain their established header positions.
inline bool buildingHasSeparateAttractionHeader(const BuildingType& type)
{
    return (type.zonable[WORKER] || type.zonable[EXPLORER] || type.zonable[WARRIOR])
        && (type.hpMax>0 || type.maxUnitInside>0);
}

// Shared horizon for the existing inside-service row must cover every visit.
inline int buildingServiceProgressTimeout(const BuildingType& type)
{
    int duration=std::max(type.timeToFeedUnit,type.timeToHealUnit);
    for (int ability=0;ability<NB_ABILITY;++ability)
        duration=std::max(duration,type.upgradeTime[ability]);
    return duration;
}

// Uniform damage retains the compact stock display. Mixed damage gets one row
// per unit class, shared by drawing and hit testing so later controls stay aligned.
inline int buildingProjectileDamageRows(const BuildingType& type)
{
    if (type.shootRhythm <= 0 || type.shootingRange <= 0) return 0;
    const auto& damage=type.semantics.projectileDamage;
    return damage[0]==damage[1] && damage[0]==damage[2] ? 1 : NB_UNIT_TYPE;
}

inline int buildingProjectileStatsHeight(const BuildingType& type)
{
    const int rows=buildingProjectileDamageRows(type);
    return rows ? (rows+1)*11 : 0;
}

// Map status uses the actual recipes. A free meal is never resource-starved;
// optional fruit is deliberately excluded from the readiness indication.
inline bool buildingFeedingUnfunded(const BuildingType& type, BuildingStockView stock)
{
    if (!type.semantics.feeding.enabled) return false;
    for (int resource=0; resource<MaterialCount; ++resource)
        if (stock[resource] < type.semantics.feeding.cost[resource]) return true;
    return false;
}

// The existing single stock bar shows the scarcest configured input, measured
// in recipe batches. Stock definitions have one wheat input, retaining that bar.
inline int buildingResourceBarResource(const BuildingType& type, BuildingStockView stock)
{
    int selected=-1, selectedCost=1;
    const auto consider=[&](const BuildingMaterialCost& cost) {
        for (int resource=0; resource<MaterialCount; ++resource)
            if (cost[resource]>0 && type.maxMaterial[resource]>0 &&
                (selected<0 || Sint64(stock[resource])*selectedCost < Sint64(stock[selected])*cost[resource]))
            { selected=resource; selectedCost=cost[resource]; }
    };
    if (type.semantics.feeding.enabled) consider(type.semantics.feeding.cost);
    for (const auto& recipe : type.semantics.production.recipes)
        if (recipe.enabled) consider(recipe.cost);
    return selected;
}

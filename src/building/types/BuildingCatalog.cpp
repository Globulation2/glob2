// SPDX-License-Identifier: GPL-3.0-or-later
#include "Material.h"
#include "BuildingType.h"
#include "ExperimentalFeatures.h"
#include "Sha256.h"
#include "UnitUtils.h"
#include "UnitCatalog.h"
#include <FileManager.h>
#include <Toolkit.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdio>
#include <limits>
#include <memory>
#include <stdexcept>
#include <unordered_set>
#include <type_traits>
#include <tuple>
#include <TextShape.h>
#include "Unit.h"
#include "Building.h"

namespace
{
using Json = nlohmann::json;
constexpr std::size_t MAX_CATALOG_BYTES = 8 * 1024 * 1024;
constexpr std::size_t MAX_CATALOG_VARIANTS = 4096;
constexpr const char* ABILITY_NAMES[NB_ABILITY] = {
    "stopWalk", "stopSwim", "stopFly", "walk", "swim", "fly", "build", "harvest",
    "attackSpeed", "attackStrength", "magicAttackAir", "magicAttackGround", "magicCreateWood", "magicCreateWheat", "magicCreateAlgae", "armor", "hp"};
constexpr const char* UNIT_NAMES[NB_UNIT_TYPE] = {"worker", "explorer", "warrior"};
constexpr const char* MATERIAL_NAMES[MaterialCount] = {
    "wood", "food", "paper", "stone", "algae", "cherries", "oranges", "prunes", "gold", "metal", "glass", "fabric"};
int authoredMaterial(const std::string& key)
{
    for (unsigned m=0; m<MaterialCount; ++m) if (key==MATERIAL_NAMES[m]) return m;
    // Old catalogs and embedded snapshots used deposit names for inventories.
    if (key=="wheat") return materialIndex(MaterialId::Food);
    if (key=="papyrus") return materialIndex(MaterialId::Paper);
    if (key=="cherry") return materialIndex(MaterialId::Cherries);
    if (key=="orange") return materialIndex(MaterialId::Oranges);
    if (key=="prune") return materialIndex(MaterialId::Prunes);
    return -1;
}

#define BUILDING_STRING_FIELDS(X) X(type) X(gameSprite) X(miniSprite)
#define BUILDING_INT_FIELDS(X) \
    X(gameSpriteImage) X(gameSpriteCount) X(miniSpriteImage) X(hueImage) X(flagImage) \
    X(crossConnectMultiImage) X(foodable) X(fillable) \
    X(zonableForbidden) \
    X(insideSpeed) X(width) X(height) X(decLeft) X(decTop) \
    X(isCloaked) X(shootingRange) X(shootDamage) X(shootSpeed) X(shootRhythm) \
    X(maxBullets) X(multiplierStoneToBullets) \
    X(maxUnitInside) X(hpInit) X(hpMax) X(hpInc) X(armor) X(level) \
    X(shortTypeNum) X(isBuildingSite) X(defaultUnitStayRange) X(maxUnitStayRange) \
    X(viewingRange) X(regenerationSpeed) X(prestige)
#define BUILDING_ARRAY_FIELDS(X) X(zonable) X(maxMaterial) X(materialMultiplier)

[[noreturn]] void fail(const std::string& context, const std::string& message)
{
    throw std::runtime_error("Building catalog " + context + ": " + message);
}
// Add the authoring location at loader boundaries, where a field-only error
// would otherwise lose the file or concrete variant that needs correcting.
[[noreturn]] void failWithContext(const std::string& context, const std::exception& error)
{
    std::string message = error.what();
    const std::string prefix = "Building catalog ";
    if (message.compare(0, prefix.size(), prefix) == 0) message.erase(0, prefix.size());
    fail(context, message);
}
template<class Read> auto withContext(const std::string& context, Read read)
{
    try { return read(); }
    catch (const Json::exception& error) { failWithContext(context, error); }
    catch (const std::runtime_error& error) { failWithContext(context, error); }
}
void object(const Json& value, const std::string& context)
{
    if (!value.is_object()) fail(context, "expected an object");
}
void keys(const Json& j, std::initializer_list<const char*> allowed, const std::string& context)
{
    object(j, context);
    for (auto it = j.begin(); it != j.end(); ++it)
        if (std::find(allowed.begin(), allowed.end(), it.key()) == allowed.end())
            fail(context, "unknown field '" + it.key() + "'");
}
Sint32 integer(const Json& j, const std::string& context)
{
    if (!j.is_number_integer()) fail(context, "expected an integer");
    if (j.is_number_unsigned())
    {
        const auto value = j.get<std::uint64_t>();
        if (value > std::uint64_t(std::numeric_limits<Sint32>::max())) fail(context, "integer out of range");
        return static_cast<Sint32>(value);
    }
    const auto value = j.get<std::int64_t>();
    if (value < std::numeric_limits<Sint32>::min() || value > std::numeric_limits<Sint32>::max())
        fail(context, "integer out of range");
    return static_cast<Sint32>(value);
}
std::string string(const Json& j, const std::string& context)
{
    if (!j.is_string()) fail(context, "expected a string");
    auto s = j.get<std::string>();
    if (s.size() > 1024 || s.find('\0') != std::string::npos) fail(context, "invalid string length or NUL byte");
    return s;
}
void stableKey(const std::string& key, const std::string& context)
{
    if (key.empty() || key.size() > 128) fail(context, "stable key must contain 1..128 characters");
    for (unsigned char c : key)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.'))
            fail(context, "invalid stable key '" + key + "'");
}
void unitStableKey(const std::string& key,const std::string& context)
{
    if(key.empty() || key.size()>128)fail(context,"unit key must contain 1..128 characters");
    for(unsigned char c:key)
        if(!((c>='a' && c<='z') || (c>='0' && c<='9') || c=='-' || c=='_' || c=='.' || c==':'))fail(context,"invalid unit key '"+key+"'");
}
void range(Sint32 v, Sint32 lo, Sint32 hi, const std::string& context)
{
    if (v < lo || v > hi) fail(context, "value outside " + std::to_string(lo) + ".." + std::to_string(hi));
}
template<class T> void optional(const Json& j, const char* key, T& target)
{
    auto i = j.find(key);
    if (i == j.end()) return;
    if constexpr (std::is_same_v<T, bool>)
    {
        if (!i->is_boolean()) fail(key, "expected a boolean");
        target = i->get<bool>();
    }
    else if constexpr (std::is_same_v<T, std::string>) target = string(*i, key);
    else
    {
        const Sint32 value = integer(*i, key);
        if constexpr (std::is_unsigned_v<T>) if (value < 0) fail(key, "expected nonnegative value");
        target = static_cast<T>(value);
    }
}
template<class A> void array(const Json& j, A& target, const std::string& context)
{
    if (!j.is_array() || j.size() != std::size(target)) fail(context, "incorrect array length");
    for (std::size_t i = 0; i < j.size(); ++i) target[i] = integer(j[i], context);
}
BuildingMaterialCost cost(const Json& j)
{
    BuildingMaterialCost out{};
    object(j, "cost");
    MaterialMask seen=0;
    for (auto i = j.begin(); i != j.end(); ++i)
    {
        int resource = authoredMaterial(i.key());
        if (resource < 0) fail("cost", "unknown material '" + i.key() + "'");
        if (seen & (1u<<resource)) fail("cost", "duplicate material alias");
        seen |= 1u<<resource;
        out[resource] = integer(i.value(), i.key());
        range(out[resource], 0, 1000000, i.key());
    }
    return out;
}
Json costJson(const BuildingMaterialCost& values)
{
    Json j = Json::object();
    for (int r = 0; r < MaterialCount; ++r) if (values[r]) j[MATERIAL_NAMES[r]] = values[r];
    return j;
}
BuildingUnitSelection unitSelection(const Json& j,const std::string& context)
{
    BuildingUnitSelection out; out.specified=true;
    if (!j.is_array()) fail(context,"expected stable unit keys");
    std::unordered_set<std::string> seen;
    for (const auto& entry:j) {
        auto key=string(entry,context); unitStableKey(key,context);
        if (!seen.insert(key).second) fail(context,"duplicate unit key");
        out.keys.push_back(std::move(key));
    }
    return out;
}
BuildingServiceSpec service(const Json& j)
{
    keys(j, {"enabled", "unitMask", "units", "duration", "cost", "partial", "holdAdmissionUntilExit", "optionalFruitMask", "convertsUnits"}, "service");
    BuildingServiceSpec s;
    optional(j, "enabled", s.enabled); optional(j, "unitMask", s.unitMask);
    if (j.contains("units")) s.units=unitSelection(j.at("units"),"service.units");
    optional(j, "duration", s.duration); optional(j, "holdAdmissionUntilExit", s.holdAdmissionUntilExit);
    optional(j, "optionalFruitMask", s.optionalFruitMask); optional(j, "convertsUnits", s.convertsUnits);
    if (j.contains("cost")) s.cost = cost(j.at("cost"));
    const std::string p = j.value("partial", "none");
    if (p == "proportional_full_cost") s.partial = BuildingPartialService::ProportionalFullCost;
    else if (p != "none") fail("service.partial", "unknown policy");
    return s;
}
Json serviceJson(const BuildingServiceSpec& s)
{
    Json j={{"enabled", s.enabled}, {"unitMask", s.unitMask}, {"duration", s.duration},
        {"cost", costJson(s.cost)}, {"partial", s.partial == BuildingPartialService::None ? "none" : "proportional_full_cost"},
        {"holdAdmissionUntilExit", s.holdAdmissionUntilExit}, {"optionalFruitMask", s.optionalFruitMask}, {"convertsUnits", s.convertsUnits}};
    if (s.units.specified) j["units"]=s.units.keys;
    return j;
}
MaterialMask resourceMask(const Json& j, const std::string& context)
{
    if (!j.is_array()) fail(context, "expected an array of material names");
    MaterialMask mask=0;
    for (const auto& item : j)
    {
        const auto name=string(item,context);
        int resource=authoredMaterial(name);
        if (resource<0) fail(context,"unknown material '"+name+"'");
        if (mask&(1u<<resource)) fail(context,"duplicate material '"+name+"'");
        mask|=1u<<resource;
    }
    return mask;
}
Json resourceMaskJson(MaterialMask mask)
{
    auto j=Json::array();
    for (int r=0; r<MaterialCount; ++r) if (mask&(1u<<r)) j.push_back(MATERIAL_NAMES[r]);
    return j;
}
BuildingSemantics semantics(const Json& j)
{
    keys(j, {"replenishMaterials", "ammunitionMaterial", "replenishResources", "requiredWorkerLevel", "assignmentLimit", "regenerationPerTick", "repairable", "constructionCost", "repairCost", "placeable", "instantPlacement", "relocatable", "occupiesGround",
        "admittedUnitMask", "admittedUnits", "attractionUnits", "workPriorityBias", "sightSharing", "feeding", "healing", "training", "trainingInParallel",
        "production", "market", "projectileDamage", "projectileBuildingDamage", "ammunitionResource", "ammunitionCost", "areaEffects"}, "semantics");
    BuildingSemantics s;
    if (j.contains("replenishMaterials") && j.contains("replenishResources")) fail("semantics", "conflicting replenishment aliases");
    if (j.contains("ammunitionMaterial") && j.contains("ammunitionResource")) fail("semantics", "conflicting ammunition aliases");
    if (j.contains("replenishMaterials")) s.replenishMaterialMask=resourceMask(j.at("replenishMaterials"),"replenishMaterials");
    if (j.contains("replenishResources")) s.replenishMaterialMask=resourceMask(j.at("replenishResources"),"replenishResources");
#define READ(n) optional(j, #n, s.n)
    READ(requiredWorkerLevel); READ(assignmentLimit); READ(regenerationPerTick); READ(repairable); READ(placeable); READ(instantPlacement); READ(relocatable);
    READ(occupiesGround); READ(admittedUnitMask); READ(workPriorityBias); READ(trainingInParallel);
    READ(projectileBuildingDamage); READ(ammunitionMaterial); READ(ammunitionCost);
    optional(j, "ammunitionResource", s.ammunitionMaterial);
#undef READ
    if (j.contains("constructionCost")) s.constructionCost = cost(j.at("constructionCost"));
    if (j.contains("repairCost")) s.repairCost = cost(j.at("repairCost"));
    const auto sight = j.value("sightSharing", "other");
    if (sight == "food") s.sightSharing = BuildingSightSharing::Food;
    else if (sight == "exchange") s.sightSharing = BuildingSightSharing::Exchange;
    else if (sight != "other") fail("sightSharing", "unknown category");
    if (j.contains("areaEffects"))
    {
        const auto& a = j.at("areaEffects"); auto& out = s.areaEffects;
        keys(a, {"radius", "cost", "healingQ8", "damageQ8", "feedingQ8", "attackBuffBps",
            "attackWeaknessBps", "armorBuffBps", "armorWeaknessBps", "fertilityBuffBps", "fertilityWeaknessBps"}, "areaEffects");
#define READ_AREA(n) optional(a, #n, out.n)
        READ_AREA(radius); READ_AREA(healingQ8); READ_AREA(damageQ8); READ_AREA(feedingQ8);
        READ_AREA(attackBuffBps); READ_AREA(attackWeaknessBps); READ_AREA(armorBuffBps); READ_AREA(armorWeaknessBps);
        READ_AREA(fertilityBuffBps); READ_AREA(fertilityWeaknessBps);
#undef READ_AREA
        if (a.contains("cost")) out.cost = cost(a.at("cost"));
    }
    if (j.contains("feeding")) s.feeding = service(j.at("feeding"));
    if (j.contains("healing")) s.healing = service(j.at("healing"));
    if (j.contains("admittedUnits")) s.admittedUnits=unitSelection(j.at("admittedUnits"),"admittedUnits");
    if (j.contains("attractionUnits")) {
        const auto& attraction=j.at("attractionUnits"); keys(attraction,{"clear","explore","defend"},"attractionUnits");
        constexpr const char* jobs[]={"clear","explore","defend"};
        for (unsigned role=0;role<3;++role) if (attraction.contains(jobs[role]))
            s.attractionUnits[role]=unitSelection(attraction.at(jobs[role]),jobs[role]);
    }
    if (j.contains("projectileDamage")) {
        const auto& damage=j.at("projectileDamage");
        if (damage.is_array()) array(damage,s.projectileDamage,"projectileDamage");
        else {
            object(damage,"projectileDamage");
            for (auto it=damage.begin();it!=damage.end();++it) {
                unitStableKey(it.key(),"projectileDamage"); const auto value=integer(it.value(),"projectileDamage");
                range(value,0,1000000,"projectileDamage"); s.additionalProjectileDamage[it.key()]=value;
            }
        }
    }
    if (j.contains("training"))
    {
        const auto& list = j.at("training");
        if (!list.is_object()) fail("training", "expected ability-name object");
        for (auto it = list.begin(); it != list.end(); ++it)
        {
            int a = -1;
            for (int i = 0; i < NB_ABILITY; ++i) if (it.key() == ABILITY_NAMES[i]) a = i;
            if (a < 0) fail("training", "unknown ability '" + it.key() + "'");
            const auto& t = it.value(); auto& out = s.training[a];
            keys(t, {"enabled", "unitMask", "units", "targetLevel", "duration", "cost", "constructionLevel"}, "training");
            optional(t, "enabled", out.enabled); optional(t, "unitMask", out.unitMask);
            if (t.contains("units")) out.units=unitSelection(t.at("units"),"training.units");
            optional(t, "targetLevel", out.targetLevel); optional(t, "duration", out.duration);
            optional(t, "constructionLevel", out.constructionLevel);
            if (t.contains("cost")) out.cost = cost(t.at("cost"));
        }
    }
    if (j.contains("production"))
    {
        const auto& p = j.at("production");
        keys(p, {"scheduling", "recipes", "fallbackUnit", "initialRatios"}, "production");
        auto policy = p.value("scheduling", "weighted_committed_job");
        if (policy == "weighted_late_choice") s.production.scheduling = BuildingProductionScheduling::WeightedLateChoice;
        else if (policy != "weighted_committed_job") fail("production.scheduling", "unknown policy");
        optional(p, "fallbackUnit", s.production.fallbackUnit);
        if (p.contains("initialRatios")) {
            const auto& ratios=p.at("initialRatios");
            if (ratios.is_array()) array(ratios,s.production.initialRatios,"initialRatios");
            else {
                object(ratios,"initialRatios");
                for (auto it=ratios.begin();it!=ratios.end();++it) {
                    unitStableKey(it.key(),"initialRatios"); const auto value=integer(it.value(),"initialRatios");
                    range(value,0,32767,"initialRatios"); s.production.additionalInitialRatios[it.key()]=value;
                }
            }
        }
        if (p.contains("recipes"))
        {
            const auto& recipes = p.at("recipes");
            if (!recipes.is_object()) fail("recipes", "expected unit-name object");
            for (auto it = recipes.begin(); it != recipes.end(); ++it)
            {
                int u = -1;
                for (int i = 0; i < NB_UNIT_TYPE; ++i) if (it.key() == UNIT_NAMES[i]) u = i;
                unitStableKey(it.key(),"recipes");
                const auto& r = it.value(); auto& out = u<0 ? s.production.additionalRecipes[it.key()] : s.production.recipes[u];
                keys(r, {"enabled", "duration", "cost"}, "recipe");
                optional(r, "enabled", out.enabled); optional(r, "duration", out.duration);
                out.costExplicit=r.contains("cost");
                if (out.costExplicit) out.cost = cost(r.at("cost"));
                else if(u>=0) out.cost=UnitCatalog::legacyMigration()->definition(u).cost;
            }
        }
    }
    if (j.contains("market"))
    {
        const auto& m = j.at("market");
        keys(m, {"suppliesStockResources", "suppliesDirectStockResources", "fetchesStockResources", "fetchesDirectStockResources", "sharedStock", "interTeamFruitExchange", "suppliesStock", "suppliesStockExperiment",
            "fetchesStock", "fetchesStockExperiment", "pickupPenalty", "suppliesDirectStock", "fetchesDirectStock", "suppliesStockMaterials", "suppliesDirectStockMaterials", "fetchesStockMaterials", "fetchesDirectStockMaterials"}, "market");
#define READ(n) optional(m, #n, s.market.n)
        READ(sharedStock); READ(interTeamFruitExchange); READ(suppliesStock); READ(suppliesStockExperiment);
        READ(fetchesStock); READ(fetchesStockExperiment); READ(pickupPenalty); READ(suppliesDirectStock); READ(fetchesDirectStock);
        for (auto [name, mask] : {std::pair{"suppliesStockMaterials", &s.market.suppliesStockMask},
            {"suppliesDirectStockMaterials", &s.market.suppliesDirectStockMask},
            {"fetchesStockMaterials", &s.market.fetchesStockMask}, {"fetchesDirectStockMaterials", &s.market.fetchesDirectStockMask}})
        {
            const std::string modern=name;
            const std::string legacy=modern.substr(0,modern.size()-9)+"Resources";
            if (m.contains(modern) && m.contains(legacy)) fail("market", "conflicting material aliases");
            if (m.contains(modern)) *mask=resourceMask(m.at(modern),modern);
            else if (m.contains(legacy)) *mask=resourceMask(m.at(legacy),legacy);
        }
#undef READ
    }
    return s;
}
Json semanticsJson(const BuildingSemantics& s)
{
    Json j;
    j["replenishMaterials"]=resourceMaskJson(s.replenishMaterialMask);
#define WRITE(n) j[#n] = s.n
    WRITE(requiredWorkerLevel); WRITE(assignmentLimit); WRITE(regenerationPerTick); WRITE(repairable); WRITE(placeable); WRITE(instantPlacement); WRITE(relocatable);
    WRITE(occupiesGround); WRITE(admittedUnitMask); WRITE(workPriorityBias); WRITE(trainingInParallel);
    WRITE(projectileDamage); WRITE(projectileBuildingDamage); WRITE(ammunitionMaterial); WRITE(ammunitionCost);
#undef WRITE
    if (s.admittedUnits.specified) j["admittedUnits"]=s.admittedUnits.keys;
    constexpr const char* jobs[]={"clear","explore","defend"};
    for (unsigned role=0;role<3;++role) if (s.attractionUnits[role].specified) j["attractionUnits"][jobs[role]]=s.attractionUnits[role].keys;
    if (!s.additionalProjectileDamage.empty()) {
        j["projectileDamage"]=s.additionalProjectileDamage;
        for (unsigned unit=0;unit<NB_UNIT_TYPE;++unit) if (!j["projectileDamage"].contains(UNIT_NAMES[unit])) j["projectileDamage"][UNIT_NAMES[unit]]=s.projectileDamage[unit];
    }
    j["constructionCost"] = costJson(s.constructionCost);
    j["repairCost"] = costJson(s.repairCost);
    j["sightSharing"] = s.sightSharing == BuildingSightSharing::Food ? "food" : s.sightSharing == BuildingSightSharing::Exchange ? "exchange" : "other";
    j["feeding"] = serviceJson(s.feeding); j["healing"] = serviceJson(s.healing);
    // Omit default data to preserve canonical bytes and hashes of existing catalogs.
    if (s.areaEffects != BuildingAreaEffectsSpec{})
    {
        const auto& a = s.areaEffects;
        j["areaEffects"] = {{"radius", a.radius}, {"cost", costJson(a.cost)},
            {"healingQ8", a.healingQ8}, {"damageQ8", a.damageQ8}, {"feedingQ8", a.feedingQ8},
            {"attackBuffBps", a.attackBuffBps}, {"attackWeaknessBps", a.attackWeaknessBps},
            {"armorBuffBps", a.armorBuffBps}, {"armorWeaknessBps", a.armorWeaknessBps},
            {"fertilityBuffBps", a.fertilityBuffBps}, {"fertilityWeaknessBps", a.fertilityWeaknessBps}};
    }
    auto& training = j["training"] = Json::object();
    for (int a = 0; a < NB_ABILITY; ++a)
    {
        const auto& t = s.training[a];
        if (t.enabled || t.unitMask != BUILDING_ALL_UNIT_TYPES || t.targetLevel || t.duration || t.constructionLevel >= 0 || t.cost != BuildingMaterialCost{})
            training[ABILITY_NAMES[a]] = {{"enabled", t.enabled}, {"unitMask", t.unitMask},
                {"targetLevel", t.targetLevel}, {"duration", t.duration}, {"cost", costJson(t.cost)}};
        if (t.units.specified) training[ABILITY_NAMES[a]]["units"]=t.units.keys;
        if (t.constructionLevel >= 0) training[ABILITY_NAMES[a]]["constructionLevel"] = t.constructionLevel;
    }
    auto& p = j["production"];
    p["scheduling"] = s.production.scheduling == BuildingProductionScheduling::WeightedLateChoice ? "weighted_late_choice" : "weighted_committed_job";
    p["fallbackUnit"] = s.production.fallbackUnit; p["initialRatios"] = std::vector<Sint32>(s.production.initialRatios.begin(),s.production.initialRatios.begin()+NB_UNIT_TYPE);
    if (!s.production.additionalInitialRatios.empty()) {
        p["initialRatios"]=s.production.additionalInitialRatios;
        for (unsigned unit=0;unit<NB_UNIT_TYPE;++unit) if (!p["initialRatios"].contains(UNIT_NAMES[unit])) p["initialRatios"][UNIT_NAMES[unit]]=s.production.initialRatios[unit];
    }
    p["recipes"] = Json::object();
    for (int u = 0; u < NB_UNIT_TYPE; ++u)
    {
        const auto& r = s.production.recipes[u];
        if (r.enabled || r.duration || r.cost != BuildingMaterialCost{})
        {
            p["recipes"][UNIT_NAMES[u]] = {{"enabled", r.enabled}, {"duration", r.duration}};
            if (r.costExplicit) p["recipes"][UNIT_NAMES[u]]["cost"]=costJson(r.cost);
        }
    }
    for (const auto& [key,r]:s.production.additionalRecipes) {
        p["recipes"][key]={{"enabled",r.enabled},{"duration",r.duration}};
        if (r.costExplicit) p["recipes"][key]["cost"]=costJson(r.cost);
    }
    auto& m = j["market"];
    m["suppliesStockMaterials"]=resourceMaskJson(s.market.suppliesStockMask);
    m["suppliesDirectStockMaterials"]=resourceMaskJson(s.market.suppliesDirectStockMask);
    m["fetchesStockMaterials"]=resourceMaskJson(s.market.fetchesStockMask);
    m["fetchesDirectStockMaterials"]=resourceMaskJson(s.market.fetchesDirectStockMask);
#define WRITE(n) m[#n] = s.market.n
    WRITE(sharedStock); WRITE(interTeamFruitExchange); WRITE(suppliesStock); WRITE(suppliesStockExperiment);
    WRITE(fetchesStock); WRITE(fetchesStockExperiment); WRITE(pickupPenalty); WRITE(suppliesDirectStock); WRITE(fetchesDirectStock);
#undef WRITE
    return j;
}
Json presentationJson(const BuildingPresentationSpec& p)
{
    return {{"displayName", p.displayName}, {"iconFrame", p.iconFrame}, {"iconTile", p.iconTile},
        {"iconPriority", p.iconPriority}, {"skinSlot", p.skinSlot}, {"showLevel", p.showLevel},
        {"connectionGroup", p.connectionGroup}, {"connectsAcrossTeams", p.connectsAcrossTeams}, {"defaultAssigned",p.defaultAssigned}};
}
void presentation(const Json& j, BuildingPresentationSpec& p)
{
    keys(j, {"displayName", "iconFrame", "iconTile", "iconPriority", "skinSlot", "showLevel", "connectionGroup", "connectsAcrossTeams", "defaultAssigned"}, "presentation");
#define READ(n) optional(j, #n, p.n)
    READ(displayName); READ(iconFrame); READ(iconTile); READ(iconPriority); READ(skinSlot);
    READ(showLevel); READ(connectionGroup); READ(connectsAcrossTeams); READ(defaultAssigned);
#undef READ
}

Json propertiesJson(const BuildingType& b)
{
    Json j;
#define WRITE(n) j[#n] = b.n;
    BUILDING_STRING_FIELDS(WRITE) BUILDING_INT_FIELDS(WRITE) BUILDING_ARRAY_FIELDS(WRITE)
#undef WRITE
    return j;
}
// A save embeds resolved sprite names, bypassing the package composer.
bool validSavedSpritePath(std::string_view path)
{
    constexpr std::string_view community = "community/buildings/";
    constexpr std::string_view suffix = "/sprite";
    if (path.starts_with(community))
        return path.size() == community.size() + 64 + suffix.size() && path.ends_with(suffix) &&
            GAGCore::TextShape::lowerHex(path.substr(community.size(), 64), 64);

    if (!path.starts_with("data/") || path.find_first_of("\\:<>\"|?*") != path.npos ||
        std::any_of(path.begin(), path.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        return false;
    path.remove_prefix(5);
    for (;;)
    {
        const auto separator = path.find('/');
        const auto component = path.substr(0, separator);
        if (component.empty() || component.ends_with('.') || component.ends_with(' ') ||
            GAGCore::TextShape::windowsDeviceComponent(component))
            return false;
        if (separator == path.npos)
            return true;
        path.remove_prefix(separator + 1);
    }
}

void properties(const Json& j, BuildingType& b)
{
#define NAME(n) #n,
    keys(j, { BUILDING_STRING_FIELDS(NAME) BUILDING_INT_FIELDS(NAME) BUILDING_ARRAY_FIELDS(NAME) "maxResource", "multiplierResource" }, "properties");
#undef NAME
#define READ(n) optional(j, #n, b.n);
    BUILDING_STRING_FIELDS(READ) BUILDING_INT_FIELDS(READ)
#undef READ
#define READ(n) if (j.contains(#n)) array(j.at(#n), b.n, #n);
    BUILDING_ARRAY_FIELDS(READ)
#undef READ
    for (const auto& names : {std::pair{"maxResource", "maxMaterial"}, std::pair{"multiplierResource", "materialMultiplier"}})
        if (j.contains(names.first) && j.contains(names.second)) fail("properties", "conflicting material aliases");
    if (j.contains("maxResource")) array(j.at("maxResource"), b.maxMaterial, "maxResource");
    if (j.contains("multiplierResource")) array(j.at("multiplierResource"), b.materialMultiplier, "multiplierResource");
    if (!j.contains("shortTypeNum")) b.shortTypeNum = -1;
    if (!j.contains("type")) b.type.clear();
    if (b.gameSprite != "ERROR_NO_GAME_SPRITE_DEFINED" && !validSavedSpritePath(b.gameSprite))
        fail("gameSprite", "expected a data-relative or verified community sprite");
    if (b.miniSprite != "ERROR_NO_MINI_SPRITE_DEFINED" && !validSavedSpritePath(b.miniSprite))
        fail("miniSprite", "expected a data-relative or verified community sprite");
}
std::string readFile(const std::string& path)
{
    auto* fm = GAGCore::Toolkit::getFileManager();
    struct CloseFile { void operator()(FILE* file) const { std::fclose(file); } };
    std::unique_ptr<FILE, CloseFile> file(fm ? fm->openFP(path, "rb") : std::fopen(path.c_str(), "rb"));
    if (!file) fail(path, "cannot open file");
    std::string data;
    char chunk[8192];
    for (;;)
    {
        const auto count = std::fread(chunk, 1, sizeof(chunk), file.get());
        data.append(chunk, count);
        if (data.size() > MAX_CATALOG_BYTES) fail(path, "file is too large");
        if (count < sizeof(chunk))
        {
            if (std::ferror(file.get())) fail(path, "read failed");
            break;
        }
    }
    return data;
}
Json parse(const std::string& text)
{
    if (text.size() > MAX_CATALOG_BYTES) fail("JSON", "snapshot is too large");
    // Reject duplicate keys rather than silently accepting a misspelled override.
    std::vector<std::unordered_set<std::string>> objects;
    return Json::parse(text, [&objects](int depth, Json::parse_event_t event, Json& value) {
        if (depth > 64) fail("JSON", "nesting limit exceeded");
        if (event == Json::parse_event_t::object_start) objects.emplace_back();
        else if (event == Json::parse_event_t::key)
        {
            if (!objects.back().insert(value.get<std::string>()).second) fail("JSON", "duplicate key");
        }
        else if (event == Json::parse_event_t::object_end) objects.pop_back();
        return true;
    });
}
Json parseFile(const std::string& path)
{
    const auto text = readFile(path);
    return withContext(path, [&] { return parse(text); });
}
}

void BuildingsTypes::loadManifest(const std::string& path)
{
    Json manifest = parseFile(path);
    if (manifest.contains("variants"))
    {
        loadSnapshotJson(manifest.dump());
        return;
    }
    keys(manifest, {"schemaVersion", "catalogKey", "startingBuilding", "experiments", "files"}, "manifest");
    Json snapshot = manifest;
    snapshot.erase("files"); snapshot["variants"] = Json::array();
    if (!manifest.contains("files") || !manifest.at("files").is_array() || manifest.at("files").size() > MAX_CATALOG_VARIANTS) fail(path, "missing files array");
    const auto slash = path.find_last_of("/\\");
    const std::string directory = slash == std::string::npos ? "" : path.substr(0, slash + 1);
    std::set<std::string> seen;
    std::vector<std::string> variantSources;
    for (const auto& f : manifest.at("files"))
    {
        const std::string filename = string(f, "filename");
        // Definition files are local siblings; snapshots never perform file I/O.
        if (filename.empty() || filename.find_first_of("/\\:") != std::string::npos || filename == "." || filename == "..")
            fail(path, "definition filename must be a basename");
        if (!seen.insert(filename).second) fail(path, "duplicate definition filename");
        const Json definitions = parseFile(directory + filename);
        keys(definitions, {"variants"}, filename);
        if (!definitions.contains("variants") || !definitions.at("variants").is_array()) fail(filename, "missing variants array");
        for (auto v : definitions.at("variants"))
        {
            // Authored files identify variants by stable key. Dense IDs belong
            // to this compiled snapshot, so deleting a file never requires renumbering others.
            v["id"] = snapshot["variants"].size();
            snapshot["variants"].push_back(std::move(v));
            variantSources.push_back(directory + filename);
        }
        if (snapshot["variants"].size() > MAX_CATALOG_VARIANTS) fail(path, "too many variants");
    }
    withContext(path, [&] { loadSnapshotJson(snapshot.dump(), variantSources); });
}

void BuildingsTypes::composePackages(const std::vector<std::string>& packages)
{
    if (packages.empty()) return;
    if (packages.size() > MAX_CATALOG_VARIANTS) fail("packages", "too many packages");
    std::map<std::string, Json> ordered;
    using namespace GAGCore::TextShape;
    // [a-z0-9][a-z0-9._-]{0,63}
    const auto localKey = [](std::string_view key) {
        const auto keyChar = [](char c) { return asciiDigit(c) || asciiLower(c) || c == '.' || c == '_' || c == '-'; };
        return !key.empty() && key.size() <= 64 && (asciiDigit(key[0]) || asciiLower(key[0])) && all(key, keyChar);
    };
    // data/gfx/[a-zA-Z0-9_-]+
    const auto installed = [](std::string_view ref) {
        constexpr std::string_view prefix = "data/gfx/";
        if (ref.size() <= prefix.size() || ref.substr(0, prefix.size()) != prefix) return false;
        return all(ref.substr(prefix.size()), [](char c) { return asciiAlnum(c) || c == '_' || c == '-'; });
    };
    std::size_t decodedBytes = 0, inputBytes = 0;
    for (const auto& text : packages)
    {
        inputBytes += text.size();
        if (inputBytes > MAX_CATALOG_BYTES) fail("packages", "combined manifests exceed 8 MiB");
        auto package = parse(text);
        keys(package, {"schemaVersion", "namespace", "variants", "experiments", "sprites"}, "package");
        if (integer(package.at("schemaVersion"), "package.schemaVersion") != 1)
            fail("package", "unsupported schemaVersion");
        const auto name = string(package.at("namespace"), "package.namespace");
        if (!lowerUuid(name)) fail("package.namespace", "must be a lowercase UUID");
        if (!ordered.emplace(name, std::move(package)).second) fail("packages", "duplicate namespace");
    }
    Json snapshot = Json::parse(snapshotJson());
    Json identity = {{"base", fingerprint()}, {"packages", Json::array()}};
    for (const auto& [name, package] : ordered)
    {
        const auto prefix = "b-" + name + "-";
        for (const auto& existing : *entries_)
            if (existing.key.starts_with(prefix)) fail("packages", "namespace is already present in the base catalog");
        const auto scoped = [&](const std::string& key) {
            stableKey(key, "package.key");
            if (!key.starts_with(prefix)) fail("package.key", "must use namespace " + prefix);
        };
        const auto& variants = package.at("variants");
        const auto& experiments = package.at("experiments");
        const auto& sprites = package.at("sprites");
        if (!variants.is_array() || variants.empty() || variants.size() > MAX_CATALOG_VARIANTS)
            fail("package.variants", "invalid variant count");
        if (!experiments.is_array() || experiments.size() > 64) fail("package.experiments", "invalid count");
        if (!sprites.is_array() || sprites.size() > 256) fail("package.sprites", "invalid count");
        std::set<std::string> variantKeys, experimentKeys;
        std::map<std::string, std::pair<std::string, std::size_t>> spritePaths;
        for (const auto& v : variants)
        {
            const auto key = string(v.at("key"), "package.variant.key");
            scoped(key);
            if (!variantKeys.insert(key).second) fail("package.variants", "duplicate key");
        }
        for (const auto& e : experiments)
        {
            keys(e, {"key", "label", "help"}, "package.experiment");
            const auto key = string(e.at("key"), "package.experiment.key");
            scoped(key);
            if (!experimentKeys.insert(key).second) fail("package.experiments", "duplicate key");
            snapshot["experiments"].push_back(e);
        }
        std::size_t images = 0;
        for (const auto& sprite : sprites)
        {
            keys(sprite, {"key", "frames"}, "package.sprite");
            const auto key = string(sprite.at("key"), "package.sprite.key");
            if (!localKey(key)) fail("package.sprite.key", "invalid local key");
            const auto& frames = sprite.at("frames");
            if (!frames.is_array() || frames.empty() || frames.size() > 256) fail("package.sprite.frames", "invalid count");
            for (const auto& frame : frames)
            {
                keys(frame, {"imageHash", "width", "height", "teamColorHash"}, "package.frame");
                if (!lowerHex(string(frame.at("imageHash"), "imageHash"), 64)) fail("imageHash", "invalid hash");
                const auto w = integer(frame.at("width"), "width"), h = integer(frame.at("height"), "height");
                if (w < 1 || h < 1 || w > 512 || h > 512) fail("package.frame", "dimensions outside 1..512");
                std::size_t layers = 1;
                if (frame.contains("teamColorHash"))
                {
                    if (!lowerHex(string(frame.at("teamColorHash"), "teamColorHash"), 64)) fail("teamColorHash", "invalid hash");
                    layers = 2;
                }
                images += layers;
                decodedBytes += std::size_t(w) * h * 4 * layers;
                if (images > 256) fail("package.frames", "too many images");
                if (decodedBytes > 64u * 1024u * 1024u) fail("packages", "artwork exceeds 64 MiB decoded");
            }
            const auto path = "community/buildings/" + Online::Sha256::hex(sprite.dump()) + "/sprite";
            if (!spritePaths.emplace(key, std::pair{path, frames.size()}).second) fail("package.sprites", "duplicate key");
        }
        for (auto v : variants)
        {
            keys(v, {"key", "previous", "next", "requiredExperiment", "properties", "semantics", "presentation"}, "package.variant");
            for (const auto* field : {"previous", "next"}) if (v.contains(field))
            {
                const auto key = string(v.at(field), field);
                if (!key.empty() && !variantKeys.contains(key)) fail(field, "unresolved package building reference");
            }
            if (v.contains("requiredExperiment"))
            {
                const auto key = string(v.at("requiredExperiment"), "requiredExperiment");
                if (!key.empty() && !experimentKeys.contains(key)) fail("requiredExperiment", "unresolved package experiment");
            }
            const auto& semantics = v.at("semantics");
            if (semantics.contains("market") && semantics["market"].is_object())
                for (const auto* field : {"suppliesStockExperiment", "fetchesStockExperiment"})
                    if (semantics["market"].contains(field))
                    {
                        const auto key = string(semantics["market"][field], field);
                        if (key.starts_with("b-") && !experimentKeys.contains(key))
                            fail(field, "unresolved package experiment");
                    }
            if (v.contains("presentation") && v["presentation"].contains("connectionGroup"))
            {
                const auto group = string(v["presentation"]["connectionGroup"], "connectionGroup");
                if (!group.empty()) scoped(group);
            }
            // Resolved catalog defaults deliberately support headless authoring;
            // a published package must instead have artwork that can be rendered.
            if (!v.at("properties").contains("gameSprite")) fail("gameSprite", "a building package requires game artwork");
            if (v.at("properties").value("miniSpriteImage", 0) >= 0 && !v.at("properties").contains("miniSprite"))
                fail("miniSprite", "provide mini artwork or disable it with miniSpriteImage=-1");
            for (const auto* field : {"gameSprite", "miniSprite"}) if (v.at("properties").contains(field))
            {
                const auto ref = string(v["properties"][field], field);
                if (ref.starts_with("package:"))
                {
                    const auto found = spritePaths.find(ref.substr(8));
                    if (found == spritePaths.end()) fail(field, "unresolved package sprite");
                    const auto& [path, count] = found->second;
                    if (std::string(field) == "gameSprite")
                    {
                        const auto first = v["properties"].value("gameSpriteImage", 0);
                        const auto needed = v["properties"].value("crossConnectMultiImage", 0) ? 16 : v["properties"].value("gameSpriteCount", 1);
                        if (first < 0 || needed < 1 || std::size_t(first) + needed > count) fail(field, "sprite frame range is unavailable");
                    }
                    else
                    {
                        const auto frame = v["properties"].value("miniSpriteImage", 0);
                        if (frame >= 0 && std::size_t(frame) >= count) fail(field, "sprite frame is unavailable");
                    }
                    v["properties"][field] = path;
                }
                else if (!installed(ref)) fail(field, "use installed artwork or a package sprite");
            }
            v["id"] = snapshot["variants"].size();
            snapshot["variants"].push_back(std::move(v));
        }
        identity["packages"].push_back(package);
    }
    snapshot["catalogKey"] = "composed-" + Online::Sha256::hex(identity.dump());
    loadSnapshotJson(snapshot.dump()); // Atomic validation and installation.
}

void BuildingsTypes::loadSnapshotJson(const std::string& text)
{
    loadSnapshotJson(text, {});
}

void BuildingsTypes::loadSnapshotJson(const std::string& text, const std::vector<std::string>& variantSources)
{
    const Json root = parse(text);
    keys(root, {"schemaVersion", "catalogKey", "startingBuilding", "experiments", "variants"}, "snapshot");
    if (!root.contains("schemaVersion") || integer(root.at("schemaVersion"), "schemaVersion") != 1)
        fail("snapshot", "unsupported schemaVersion");
    BuildingsTypes parsed;
    parsed.catalogKey_ = string(root.at("catalogKey"), "catalogKey");
    optional(root, "startingBuilding", parsed.startingBuildingKey_);
    stableKey(parsed.catalogKey_, "catalogKey");
    if (root.contains("experiments"))
    {
        if (!root.at("experiments").is_array() || root.at("experiments").size() > ExperimentSet::MAX_STORED) fail("experiments", "invalid metadata array");
        for (const auto& e : root.at("experiments"))
        {
            keys(e, {"key", "label", "help"}, "experiment");
            parsed.experiments_.push_back({string(e.at("key"), "experiment.key"),
                string(e.at("label"), "experiment.label"), string(e.at("help"), "experiment.help")});
        }
    }
    const auto& variants = root.at("variants");
    if (!variants.is_array() || variants.empty() || variants.size() > MAX_CATALOG_VARIANTS) fail("variants", "invalid variant count");
    parsed.entries_->resize(variants.size());
    std::vector<bool> seen(variants.size());
    for (std::size_t index = 0; index < variants.size(); ++index)
    {
        const auto& v = variants[index];
        std::string context = "variants[" + std::to_string(index) + "]";
        if (!variantSources.empty()) context = variantSources.at(index) + ": " + context;
        // The array position remains useful even when the key itself is absent
        // or malformed. Bound the optional key in diagnostics before validation.
        if (v.is_object() && v.contains("key") && v.at("key").is_string()
            && v.at("key").get_ref<const std::string&>().size() <= 128)
            context += " (key " + v.at("key").dump() + ")";
        withContext(context, [&] {
            keys(v, {"id", "key", "previous", "next", "requiredExperiment", "properties", "semantics", "presentation"}, "variant");
            const Sint32 id = integer(v.at("id"), "id");
            if (id < 0 || std::size_t(id) >= variants.size() || seen[id]) fail("id", "IDs must be unique and dense from zero");
            seen[id] = true;
            auto& b = (*parsed.entries_)[id];
            b.key = string(v.at("key"), "key");
            optional(v, "previous", b.previousKey); optional(v, "next", b.nextKey);
            optional(v, "requiredExperiment", b.requiredExperiment);
            properties(v.at("properties"), b);
            b.semantics = semantics(v.at("semantics"));
            if (v.contains("presentation")) presentation(v.at("presentation"), b.presentation);
        });
    }
    parsed.resolveAndValidate();
    if (parsed.snapshotJson().size() > MAX_CATALOG_BYTES)
        fail("JSON", "resolved catalog exceeds the 8 MiB snapshot limit");
    *this = std::move(parsed); // Atomic: invalid input cannot damage the active catalog.
}

std::string BuildingsTypes::snapshotJson() const
{
    Json j = {{"schemaVersion", 1}, {"catalogKey", catalogKey_}, {"startingBuilding", startingBuildingKey_}, {"experiments", Json::array()}, {"variants", Json::array()}};
    for (const auto& e : experiments_) j["experiments"].push_back({{"key", e.key}, {"label", e.label}, {"help", e.help}});
    for (std::size_t id = 0; id < entries_->size(); ++id)
    {
        const auto& b = (*entries_)[id];
        j["variants"].push_back({{"id", id}, {"key", b.key}, {"previous", b.previousKey}, {"next", b.nextKey},
            {"requiredExperiment", b.requiredExperiment}, {"properties", propertiesJson(b)}, {"semantics", semanticsJson(b.semantics)}, {"presentation", presentationJson(b.presentation)}});
    }
    return j.dump();
}

std::string BuildingsTypes::fingerprint() const
{
    return Online::Sha256::hex(snapshotJson());
}

void BuildingsTypes::resolveAndValidate()
{
    std::set<std::string> variantKeys, experimentKeys;
    std::map<std::string, Sint32> connectionGroups;
    std::set<std::tuple<std::string, int, bool>> oldNames;
    std::vector<CatalogExperimentDefinition> definitions;
    for (const auto& e : experiments_) definitions.push_back({e.key,e.label,e.help});
    validateCatalogExperiments(definitions);
    std::sort(experiments_.begin(), experiments_.end(), [](const auto& a, const auto& b) { return a.key < b.key; });
    for (const auto& e : experiments_)
    {
        stableKey(e.key, "experiment.key");
        if (!experimentKeys.insert(e.key).second) fail(e.key, "duplicate experiment");
    }
    const auto gate = [&](const std::string& key) {
        if (!key.empty() && !experimentKeys.count(key)) fail(key, "experiment metadata is missing");
    };
    for (const auto& b : *entries_)
    {
        stableKey(b.key, "variant.key");
        if (!variantKeys.insert(b.key).second) fail(b.key, "duplicate stable key");
        if (!b.type.empty() && !oldNames.emplace(b.type, b.level, b.isBuildingSite != 0).second) fail(b.key, "duplicate family/level/site variant");
    }
    for (auto& b : *entries_)
    {
        if (b.presentation.displayName.empty()) b.presentation.displayName = b.type.empty() ? b.key : b.type;
        if (b.crossConnectMultiImage && b.presentation.connectionGroup.empty()) b.presentation.connectionGroup = b.key;
        if (!b.presentation.connectionGroup.empty())
        {
            stableKey(b.presentation.connectionGroup, "presentation.connectionGroup");
            b.presentation.connectionGroupId = connectionGroups.emplace(b.presentation.connectionGroup, connectionGroups.size()).first->second;
        }
        range(b.presentation.iconFrame, 0, 1000000, "presentation.iconFrame");
        range(b.presentation.iconPriority, 0, 1000000, "presentation.iconPriority");
        gate(b.requiredExperiment); gate(b.semantics.market.suppliesStockExperiment); gate(b.semantics.market.fetchesStockExperiment);
        // During migration the legacy execution fields are projections, not an
        // independent source of behavior. Authors change semantic descriptors.
        const auto& semantic = b.semantics;
        b.canFeedUnit = semantic.feeding.enabled; b.timeToFeedUnit = semantic.feeding.duration;
        b.canHealUnit = semantic.healing.enabled; b.timeToHealUnit = semantic.healing.duration;
        b.upgradeInParallel = semantic.trainingInParallel;
        b.useTeamMaterials = semantic.market.sharedStock;
        b.isVirtual = !semantic.occupiesGround;
        b.maxUnitWorking = semantic.assignmentLimit > 0;
        if (b.presentation.defaultAssigned < 0) b.presentation.defaultAssigned = std::min(2,semantic.assignmentLimit);
        range(b.presentation.defaultAssigned, 0, semantic.assignmentLimit, b.key + ".presentation.defaultAssigned");
        b.canExchange = semantic.market.interTeamFruitExchange;
        for (int a = 0; a < NB_ABILITY; ++a)
        {
            b.upgrade[a] = semantic.training[a].enabled;
            b.upgradeTime[a] = semantic.training[a].duration;
        }
        b.semantics.production.enabledUnitMask = 0;
        b.unitProductionTime = b.foodPerUnit = 0;
        for (int u = NB_UNIT_TYPE - 1; u >= 0; --u)
            if (semantic.production.recipes[u].enabled)
            {
                b.semantics.production.enabledUnitMask |= 1u << u;
                b.unitProductionTime = semantic.production.recipes[u].duration;
                b.foodPerUnit = semantic.production.recipes[u].cost[materialIndex(MaterialId::Food)];
            }

        b.prevLevel = b.previousKey.empty() ? -1 : findByKey(b.previousKey);
        b.nextLevel = b.nextKey.empty() ? -1 : findByKey(b.nextKey);
        if ((!b.previousKey.empty() && b.prevLevel < 0) || (!b.nextKey.empty() && b.nextLevel < 0)) fail(b.key, "unresolved transition");
        for (const auto value : {b.hueImage, b.crossConnectMultiImage, b.upgradeInParallel, b.foodable, b.fillable,
            b.zonableForbidden, b.canFeedUnit, b.canHealUnit, b.canExchange, b.useTeamMaterials, b.isVirtual, b.isCloaked, b.isBuildingSite})
            range(value, 0, 1, b.key + ".boolean property");
        for (const auto value : {b.gameSpriteImage, b.gameSpriteCount, b.flagImage, b.timeToFeedUnit, b.timeToHealUnit,
            b.shootDamage, b.shootSpeed, b.shootRhythm, b.maxBullets, b.multiplierStoneToBullets,
            b.unitProductionTime, b.foodPerUnit, b.viewingRange, b.regenerationSpeed, b.prestige})
            range(value, 0, 1000000, b.key + ".nonnegative property");
        range(b.gameSpriteCount, 1, 65535, b.key + ".gameSpriteCount");
        range(b.miniSpriteImage, -1, 1000000, b.key + ".miniSpriteImage");
        range(b.decLeft, -64, 64, b.key + ".decLeft"); range(b.decTop, -64, 64, b.key + ".decTop");
        for (int a = 0; a < NB_ABILITY; ++a)
        {
            range(b.upgrade[a], 0, 1, b.key + ".upgrade");
            range(b.upgradeTime[a], 0, 1000000, b.key + ".upgradeTime");
        }
        for (const auto value : b.zonable) range(value, 0, 1, b.key + ".zonable");
        range(b.width, 1, 64, b.key + ".width"); range(b.height, 1, 64, b.key + ".height");
        range(b.level, 0, 3, b.key + ".level"); range(b.shortTypeNum, -1, 4095, b.key + ".shortTypeNum");
        range(b.hpInit, 0, 1000000, b.key + ".hpInit"); range(b.hpMax, 0, 1000000, b.key + ".hpMax");
        if (b.hpInit > b.hpMax) fail(b.key, "initial health exceeds maximum health");
        if (b.semantics.repairable && b.hpMax == 0) fail(b.key, "repairable buildings require positive maximum health");
        range(b.hpInc, 0, 1000000, b.key + ".hpInc"); range(b.armor, 0, 1000000, b.key + ".armor");
        range(b.maxUnitInside, 0, 32767, b.key + ".maxUnitInside"); range(b.maxUnitWorking, 0, 32767, b.key + ".maxUnitWorking");
        range(b.defaultUnitStayRange, 0, 1024, b.key + ".defaultUnitStayRange");
        range(b.maxUnitStayRange, b.defaultUnitStayRange, 1024, b.key + ".maxUnitStayRange");
        range(b.insideSpeed, 1, 256, b.key + ".insideSpeed");
        for (int r = 0; r < MaterialSlotCount; ++r)
        {
            range(b.maxMaterial[r], 0, r < MaterialCount ? 1000000 : 0, b.key + ".maxMaterial");
            range(b.materialMultiplier[r], 1, 1000000, b.key + ".materialMultiplier");
        }
        auto& s = b.semantics;
        const auto compileCost = [&](auto& recipe) {
            recipe.costMask = 0;
            for (int r = 0; r < MaterialSlotCount; ++r)
            {
                range(recipe.cost[r], 0, r < MaterialCount ? 1000000 : 0, b.key + ".cost");
                if (recipe.cost[r]) recipe.costMask |= std::uint16_t(1u << r);
            }
        };
        for (int r=0; r<MaterialSlotCount; ++r)
        {
            range(s.constructionCost[r], 0, r<MaterialCount ? 1000000 : 0, b.key + ".constructionCost");
            range(s.repairCost[r], 0, r<MaterialCount ? 1000000 : 0, b.key + ".repairCost");
            if (!b.isBuildingSite && s.constructionCost[r]) fail(b.key, "constructionCost belongs to a construction site");
        }
        compileCost(s.feeding); compileCost(s.healing);
        compileCost(s.areaEffects);
        const auto& a = s.areaEffects;
        range(a.radius, 0, 65535, b.key + ".areaEffects.radius");
        for (auto value : {a.healingQ8, a.damageQ8, a.feedingQ8}) range(value, 0, 65535, b.key + ".areaEffects.serviceQ8");
        for (auto value : {a.attackBuffBps, a.armorBuffBps, a.fertilityBuffBps}) range(value, 0, 30000, b.key + ".areaEffects.buffBps");
        for (auto value : {a.attackWeaknessBps, a.armorWeaknessBps, a.fertilityWeaknessBps}) range(value, 0, 10000, b.key + ".areaEffects.weaknessBps");
        if (a.enabled() && (b.isBuildingSite || b.isVirtual)) fail(b.key, "areaEffects require a completed physical building");

        for (int ability=0; ability<WALK; ++ability)
            if (s.training[ability].enabled) fail(b.key, "idle movement primitives cannot be trained; configure walk, swim, or fly instead");
        s.trainingCostMask = 0;
        for (auto& recipe : s.training)
        {
            compileCost(recipe);
            if (recipe.enabled) s.trainingCostMask |= recipe.costMask;
        }
        for (auto& recipe : s.production.recipes) compileCost(recipe);
        range(s.requiredWorkerLevel, 0, 3, b.key + ".requiredWorkerLevel");
        range(s.assignmentLimit, 0, UnitUtils::MAX_COUNT, b.key + ".assignmentLimit");
        range(s.regenerationPerTick, 0, 1000000, b.key + ".regenerationPerTick");
        range(s.admittedUnitMask, 0, BUILDING_ALL_UNIT_TYPES, b.key + ".admittedUnitMask");
        range(s.workPriorityBias, 0, 1000000, b.key + ".workPriorityBias");
        for (const auto* service : {&s.feeding, &s.healing})
        {
            range(service->unitMask, 0, BUILDING_ALL_UNIT_TYPES, b.key + ".service.unitMask");
            range(service->duration, 0, 1000000, b.key + ".service.duration");
            range(service->optionalFruitMask, 0, (1 << HAPPINESS_COUNT) - 1, b.key + ".optionalFruitMask");
            if (service->enabled && ((!service->units.specified && !s.admittedUnits.specified && !(service->unitMask & s.admittedUnitMask)) || b.maxUnitInside == 0)) fail(b.key, "service has no admitted occupants");
        }
        for (const auto& t : s.training)
        {
            range(t.unitMask, 0, BUILDING_ALL_UNIT_TYPES, b.key + ".training.unitMask");
            range(t.duration, 0, 1000000, b.key + ".training.duration");
            range(t.targetLevel, 0, 3, b.key + ".training.targetLevel");
            range(t.constructionLevel, -1, 3, b.key + ".training.constructionLevel");
            if (t.enabled && ((!t.targetLevel && t.constructionLevel < 0) || (!t.units.specified && !s.admittedUnits.specified && !(t.unitMask & s.admittedUnitMask)) || b.maxUnitInside == 0)) fail(b.key, "training has no valid target or occupants");
        }
        range(s.production.fallbackUnit, 0, 1023, b.key + ".fallbackUnit");
        const BuildingProductionRecipe* first = nullptr;
        const BuildingProductionRecipe* firstExplicit = nullptr;
        for (int u = 0; u < NB_UNIT_TYPE; ++u)
        {
            const auto& recipe = s.production.recipes[u];
            range(recipe.duration, 0, 1000000, b.key + ".recipe.duration");
            range(s.production.initialRatios[u], 0, 32767, b.key + ".initialRatios");
            if (!recipe.enabled) continue;
            if (first && s.production.scheduling == BuildingProductionScheduling::WeightedLateChoice &&
                recipe.duration != first->duration) fail(b.key, "late-choice production requires equal recipes");
            // Inherited costs belong to the unit catalog and are checked when
            // configureUnits resolves it. Only explicit costs are known here.
            if(recipe.costExplicit) {
                if(firstExplicit && s.production.scheduling==BuildingProductionScheduling::WeightedLateChoice && recipe.cost!=firstExplicit->cost)
                    fail(b.key,"late-choice production requires equal recipes");
                firstExplicit=&recipe;
            }
            first = &recipe;
        }
        if (first && s.production.scheduling == BuildingProductionScheduling::WeightedLateChoice &&
            s.production.fallbackUnit<NB_UNIT_TYPE && !s.production.recipes[s.production.fallbackUnit].enabled) fail(b.key, "late-choice fallback recipe is disabled");
        if (s.repairable && (b.prevLevel < 0 || !(*entries_)[b.prevLevel].isBuildingSite))
            fail(b.key, "repair requires a construction variant");
        if (!b.isBuildingSite && b.nextLevel >= 0 && !(*entries_)[b.nextLevel].isBuildingSite)
            fail(b.key, "upgrade must target a construction variant; use a zero-cost site for instant upgrades");
        if (b.isBuildingSite && (b.nextLevel < 0 || (*entries_)[b.nextLevel].isBuildingSite))
            fail(b.key, "construction requires a completed result variant");
        if (s.placeable && !b.isBuildingSite && !s.instantPlacement)
            fail(b.key, "placeable completed variant requires instant placement");
        range(s.market.pickupPenalty, 0, 1000000, b.key + ".pickupPenalty");
        range(s.ammunitionMaterial, 0, MaterialCount - 1, b.key + ".ammunitionMaterial");
        range(s.ammunitionCost, 0, 1000000, b.key + ".ammunitionCost");
        for (const auto damage : s.projectileDamage) range(damage, 0, 1000000, b.key + ".projectileDamage");
        range(s.projectileBuildingDamage, 0, 1000000, b.key + ".projectileBuildingDamage");
        range(b.shootingRange, 0, 1024, b.key + ".shootingRange");
        if (b.shootingRange)
        {
            range(b.shootSpeed, 256, 65535, b.key + ".shootSpeed");
            range(b.shootRhythm, 1, 65535, b.key + ".shootRhythm");
            range(b.multiplierStoneToBullets, 1, 1000000, b.key + ".multiplierStoneToBullets");
            range(b.maxBullets, b.multiplierStoneToBullets, 1000000, b.key + ".maxBullets");
        }
    }
    startingBuildingId_ = startingBuildingKey_.empty() ? -1 : findByKey(startingBuildingKey_);
    if (!startingBuildingKey_.empty() && startingBuildingId_ < 0) fail("startingBuilding", "unresolved stable key");
    for (auto& b : *entries_) b.terminalTypeNum = -1;
    // Forward progression must terminate. Previous links deliberately include
    // the repair edge and therefore are not part of cycle detection.
    std::vector<unsigned char> visited(entries_->size());
    for (std::size_t start = 0; start < entries_->size(); ++start)
    {
        int at = static_cast<int>(start);
        while (at >= 0 && visited[at] == 0) { visited[at] = 1; at = (*entries_)[at].nextLevel; }
        if (at >= 0 && visited[at] == 1) fail((*entries_)[at].key, "cyclic forward transitions");
        at = static_cast<int>(start);
        while (at >= 0 && visited[at] == 1) { visited[at] = 2; at = (*entries_)[at].nextLevel; }
    }
    // Resolve each chain once. Entity extraction reads one cached integer.
    std::vector<Sint32> path;
    for (std::size_t start=0; start<entries_->size(); ++start)
    {
        Sint32 at=static_cast<Sint32>(start);
        path.clear();
        while ((*entries_)[at].terminalTypeNum < 0)
        {
            path.push_back(at);
            if ((*entries_)[at].nextLevel < 0) break;
            at=(*entries_)[at].nextLevel;
        }
        const Sint32 terminal=(*entries_)[at].terminalTypeNum >= 0 ? (*entries_)[at].terminalTypeNum : at;
        for (Sint32 id : path) (*entries_)[id].terminalTypeNum=terminal;
    }

    compileRuntimeTraits();

}

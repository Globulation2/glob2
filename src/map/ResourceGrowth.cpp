// SPDX-License-Identifier: GPL-3.0-or-later
#include "PowerOfTwo.h"
#include "ResourceGrowth.h"
#include "Utilities.h"
#include "gradient/GradientRuntime.h"
#include "Map.h"
#include "gradient/MapRouting.h"
#include "Game.h"
#include "Team.h"
#include <BinaryStream.h>
#include <algorithm>
#include <bit>
#include <limits>
#include "FileFormatVersions.h"

namespace ResourceGrowth
{
static_assert(ComputeExecutor::GrowthHorizon >= 16);
namespace
{
bool emptyAllowed(const MapState::OccupancyCell &o, const ResourceProperties &p)
{
	return (!p.blocksBuilding || o.building == 0xffff) &&
		   (!p.blocksGround || o.groundUnit == 0xffff) && (!p.blocksAir || o.airUnit == 0xffff);
}
// Publication already knows the one changed material and its exact delta.
// Avoid constructing and comparing all material stocks for each unit operation.
// Records published deltas in each team's measurements. Every team receives the
// same global counts, so those are summed once and added when apply finishes;
// coverage counts go straight to the teams whose bit is set. All counters are
// integer sums, so the totals match recording each delta for every team.
class DeltaRecorder
{
  public:
	explicit DeltaRecorder(Map &map) : map(map) {}
	DeltaRecorder(const DeltaRecorder &) = delete;
	DeltaRecorder &operator=(const DeltaRecorder &) = delete;
	~DeltaRecorder()
	{
		if (!materials)
			return;
		bind();
		for (int t = 0; t < teams; ++t)
			if (auto *m = sinks[t])
				for (unsigned mask = materials; mask; mask &= mask - 1)
				{
					const auto material = std::countr_zero(mask);
					for (int kind = 0; kind < 3; ++kind)
						m->growthGlobal[kind][material] += global[kind][material];
				}
	}
	void operator()(const Proposal &p, bool newTile, int delta)
	{
		bind();
		const int x = powerOfTwoRemainder(p.tile, map.getW()), y = p.tile / map.getW();
		const Uint64 added = Uint64(std::max(0, delta)), reduced = Uint64(std::max(0, -delta));
		global[0][p.material] += newTile;
		global[1][p.material] += added;
		global[2][p.material] += reduced;
		materials |= 1u << p.material;
		for (int band = 0; band < GROWTH_COVERAGE_BANDS; ++band)
			for (Uint32 mask = map.teamsWithBuildingsNear(x, y, band); mask; mask &= mask - 1)
			{
				const int t = std::countr_zero(mask);
				auto *m = t < teams ? sinks[t] : nullptr;
				if (!m)
					continue;
				m->growthTiles[band][p.material] += newTile;
				m->growthAmount[band][p.material] += added;
				m->growthReduction[band][p.material] += reduced;
			}
	}

  private:
	void bind()
	{
		if (teams >= 0)
			return;
		teams = map.game->mapHeader.getNumberOfTeams();
		for (int t = 0; t < teams; ++t)
			sinks[t] = map.game->teams[t] ? &map.game->teams[t]->stats.events() : nullptr;
	}
	Map &map;
	int teams = -1;
	std::array<GameplayMeasurements *, Team::MAX_COUNT> sinks{};
	Uint64 global[3][MaterialSlotCount]{};
	Uint32 materials = 0;
	static_assert(MaterialSlotCount <= 32);
};
} // namespace
void calculate(const MapState::View &v, MersenneTwister &rng, Batch &out)
{
	out.proposals.clear();
	out.sampled = 0;
	out.capacityGrew = false;
	const auto initialCapacity = out.proposals.capacity();
	if (v.resourceGrowthDisabled)
		return;
	const unsigned scarcity = 1u << v.resourceScarcityLevel;
	const Uint32 decisionSeed = rng();
	EntityRandom decisions;
	size_t lastSource = std::numeric_limits<size_t>::max();
	auto opportunities = [&](Uint32 rate)
	{ return Fertility::growthOpportunities(rate, [&] { return decisions.nextU32(); }); };
	auto propose = [&](size_t i, const Resource &source)
	{
		if (!MapState::resourcesMayGrow(v, i) ||
			!MapState::terrainSupportsResource(v, i, static_cast<ResourceId>(source.type)))
			return;
		const auto &target = v.resources[i];
		const auto &p = v.resourceProperties(source.type);
		if (target.resource.type != NO_RES_TYPE && target.resource.type != source.type)
			return;
		if (target.resource.type == NO_RES_TYPE && !emptyAllowed(v.occupancy[i], p))
			return;
		const auto &yields = v.resourceRegistry->yields(static_cast<ResourceId>(source.type));
		if (target.resource.type == NO_RES_TYPE)
		{
			Proposal seed{Uint32(i), source.type, 0, 1, source.variety, Proposal::Kind::Seed};
			// Delayed publication may find a matching deposit here. Freeze the usual
			// per-material replenishment choices now; initial stocks apply only if empty.
			for (unsigned mask = p.materialMask; mask; mask &= mask - 1)
			{
				const auto m = std::countr_zero(mask);
				if (opportunities(yields[m].growthRate)) seed.incrementMask |= 1u << m;
			}
			out.proposals.push_back(seed);
			return;
		}
		for (unsigned mask = p.materialMask; mask; mask &= mask - 1)
		{
			const auto m = std::countr_zero(mask);
			if (opportunities(yields[m].growthRate))
				out.proposals.push_back({Uint32(i), source.type, Uint8(m), 1, source.variety});
		}
	};
	constexpr int directions[8][2] = {{-1, -1}, {0, -1}, {1, -1}, {1, 0},
									  {1, 1},   {0, 1},  {-1, 1}, {-1, 0}};
	for (int y = int(rng() & 3); y < v.height; y += 4)
		for (int x = int(rng() & 15); x < v.width; x += int(rng() & 31))
		{
			++out.sampled;
			const auto i = v.index(x, y);
			// A repeated scan of the same tile continues that tile's stream.
			// Draws from a source never change another source or the scan schedule.
			if (i != lastSource)
			{
				decisions.initializeOwner(decisionSeed, unsigned(RandomDomain::GrowthSource), Uint32(i));
				lastSource = i;
			}
			const auto &r = v.resources[i].resource;
			if (r.type == NO_RES_TYPE)
				continue;
			const auto &p = v.resourceProperties(r.type);
			const auto attempts = opportunities(MapState::resourceGrowthRate(v, i, r.type));
			for (unsigned attempt = 0; attempt < attempts; ++attempt)
			{
				if (scarcity != 1 && decisions.nextU32() % scarcity)
					continue;
				const bool local =
					!p.stockDependentGrowth || r.amount <= decisions.nextU32() % p.stockBranchDivisor;
				if (local)
					propose(i, r);
				if (p.spreadRate && (!p.stockDependentGrowth || !local))
				{
					const auto spreads = opportunities(p.spreadRate);
					for (unsigned n = 0; n < spreads; ++n)
					{
						const auto &d = directions[decisions.nextU32() & 7];
						propose(v.index(x + d[0], y + d[1]), r);
					}
				}
			}
		}
	out.capacityGrew = out.proposals.capacity() != initialCapacity;
}

void apply(Map &map, const Batch &batch, Metrics &metrics)
{
	metrics.publishedProposals += batch.proposals.size();
	if (map.game->gameHeader.isResourceGrowthDisabled())
	{
		metrics.rejected += batch.proposals.size();
		return;
	}
	if (batch.proposals.empty()) return;
	map.rebuildGrowthCoverage();
	const auto view = map.cellView();
	DeltaRecorder recordDelta(map);
	for (const auto &op : batch.proposals)
	{
		assert(op.tile < view.resources.size());
		const auto oldType = map.getResource(op.tile).type;
		const bool legacy = op.kind == Proposal::Kind::LegacyIncrement;
		const auto &properties = map.resourcePropertiesByIndex(op.type);
		const int x = powerOfTwoRemainder(op.tile, map.getW()), y = op.tile / map.getW();
		if ((oldType != op.type && (oldType != NO_RES_TYPE || op.delta < 0)) ||
			(!legacy && op.delta > 0 &&
			 (!map.canResourcesGrow(x, y) || !map.terrainSupportsResourceAtByIndex(x, y, op.type) ||
			  (oldType == NO_RES_TYPE && !emptyAllowed(view.occupancy[op.tile], properties)))))
		{
			++metrics.rejected;
			continue;
		}
		const auto &yields = map.resourceRegistry().yields(static_cast<ResourceId>(op.type));
		if (oldType == NO_RES_TYPE)
		{
			// A newly created deposit uses the same configured stocks as incResource.
			// Preserve old saved unit proposals until their existing deadlines expire.
			std::array<Uint16, MaterialCount> stocks{};
			if (legacy) stocks[op.material] = 1;
			else for (unsigned mask = properties.materialMask; mask; mask &= mask - 1)
			{
				const auto material = std::countr_zero(mask);
				stocks[material] = yields[material].initial;
			}
			map.replaceResource(op.tile, Resource{op.type, op.variety, 0, 0}, &stocks);
			if (map.getResource(op.tile).type == NO_RES_TYPE)
			{
				++metrics.rejected;
				continue;
			}
			for (unsigned mask = properties.materialMask; mask; mask &= mask - 1)
			{
				const auto material = std::countr_zero(mask);
				const auto added = map.materialAmountAtSlot(op.tile, material);
				if (!added) continue;
				auto unit = op;
				unit.material = material;
				recordDelta(unit, true, added);
				metrics.stockAdded += added;
			}
			++metrics.accepted;
			++metrics.tilesAdded;
			continue;
		}
		// Seed collisions use worker-calculated replenishment decisions. Publication
		// never draws randomness or substitutes initial stocks into existing deposits.
		unsigned mask = op.kind == Proposal::Kind::Seed ? op.incrementMask : (1u << op.material);
		const bool attempted = mask != 0;
		bool changed = false;
		for (; mask; mask &= mask - 1)
		{
			const auto material = std::countr_zero(mask);
			const auto amount = map.materialAmountAtSlot(op.tile, material);
			// Decide against live stock so intervening harvests replenish rather
			// than receive a stale shrink. Legacy saved increments retain their cap.
			const bool oscillates = !legacy && properties.growthRate &&
				properties.ecology != ResourceEcology::None && yields[material].growthRate &&
				yields[material].capacity > 1;
			const int delta = oscillates && op.delta > 0 && amount >= yields[material].capacity
				? -1 : op.delta;
			if ((delta > 0 && amount >= yields[material].capacity) ||
			    (delta < 0 && amount == 0)) continue;
			map.setMaterialAmountSlot(op.tile, material, amount + delta);
			auto unit = op;
			unit.material = material;
			recordDelta(unit, false, delta);
			metrics.stockAdded += delta > 0;
			changed = true;
		}
		if (changed) ++metrics.accepted;
		else
		{
			++metrics.rejected;
			metrics.clamped += attempted && op.delta > 0;
		}
	}
}

void Pipeline::stage(Uint32 tick, Uint32 seed)
{
	if (reservation)
		throw std::logic_error("Unprepared resource growth reservation");
	if (!pending.empty() && Sint32(tick - pending.back()->output.sourceTick) <= 0)
		throw std::logic_error("Resource growth tick did not advance");
	reservation = std::pair{tick, seed};
}
void Pipeline::run(void *context, std::size_t)
{
	auto &j = *static_cast<Job *>(context);
	try
	{
		MersenneTwister rng(j.seed);
		calculate(j.snapshot->view(), rng, j.output);
	}
	catch (...)
	{
		j.error = std::current_exception();
	}
	j.snapshot.reset();
}
void Pipeline::prepare(const SimulationSnapshot::Handle &snapshot, ComputeExecutor &target)
{
	if (!reservation)
		return;
	if (snapshot.tick != reservation->first)
		throw std::logic_error("Stale growth observation");
	if (pending.size() > delay)
		throw std::logic_error("Growth publication did not advance");
	executor = &target;
	// Roughly four proposals per expected sampled cell (sampling averages 1/62
	// of the map). This is a headroom heuristic, not a proven percentile bound.
	// Warm every slot once; observed high-water demand then raises the reservation.
	if (!proposalReserve)
	{
		proposalReserve = std::max<std::size_t>(128, snapshot.view().resources.size() / 16);
		spare.reserve(17);
	}
	while (spare.size() + pending.size() < delay + 1)
	{
		auto job = std::make_unique<Job>();
		job->output.proposals.reserve(proposalReserve);
		job->reservedCapacity = job->output.proposals.capacity();
		spare.push_back(std::move(job));
	}
	auto j = spare.empty() ? std::make_unique<Job>() : std::move(spare.back());
	if (!spare.empty())
		spare.pop_back();
	j->output.proposals.reserve(proposalReserve);
	j->reservedCapacity = j->output.proposals.capacity();
	j->output.sourceTick = snapshot.tick;
	j->output.dueTick = snapshot.tick + delay;
	j->seed = reservation->second;
	j->catalog = snapshot.catalogs->resources->checksum();
	j->world = snapshot.worldIdentity;
	j->snapshot = snapshot.growthView();
	j->error = {};
	j->collected = false;
	j->work = {};
	auto *job = j.get();
	pending.push_back(std::move(j));
	Uint64 bytes = 0;
	for (const auto &p : pending)
		bytes += p->reservedCapacity * sizeof(Proposal);
	for (const auto &p : spare)
		bytes += p->reservedCapacity * sizeof(Proposal);
	metrics.maxProposalBytes = std::max(metrics.maxProposalBytes, bytes);
	reservation.reset();
	const auto callback = &run;
	const ComputeExecutor::Group group{1, {callback, job}, ComputeExecutor::NoLane};
	try
	{
		job->work = executor->submit(std::span(&group, 1),
			ComputeExecutor::advanceDue(job->output.dueTick), {ComputeProducer::ResourceGrowth, job->output.sourceTick, job->output.dueTick});
	}
	catch (...)
	{
		job->snapshot.reset();
		job->error = std::current_exception();
		throw;
	}
	++metrics.submitted;
	metrics.maxPending = std::max<Uint64>(metrics.maxPending, pending.size());
}
void Pipeline::join(Job &j, JoinContext context)
{
	if (!j.work.empty())
	{
		executor->join(j.work, context);
		j.work = {};
	}
	if (j.error)
		std::rethrow_exception(j.error);
	if (!j.collected)
	{
		metrics.sampled += j.output.sampled;
		metrics.capacityGrowthBatches += j.output.capacityGrew;
		metrics.maxProposals = std::max<Uint64>(metrics.maxProposals, j.output.proposals.size());
		proposalReserve =
			std::max(proposalReserve, j.output.proposals.size() + j.output.proposals.size() / 4);
		metrics.proposals += j.output.proposals.size();
		j.collected = true;
		j.reservedCapacity = j.output.proposals.capacity();
		Uint64 bytes = 0;
		for (const auto &p : pending)
			bytes += p->reservedCapacity * sizeof(Proposal);
		for (const auto &p : spare)
			bytes += p->reservedCapacity * sizeof(Proposal);
		metrics.maxProposalBytes = std::max(metrics.maxProposalBytes, bytes);
	}
}
void Pipeline::publish(Map &map, Uint32 tick)
{
	while (!pending.empty() && Sint32(tick - pending.front()->output.dueTick) >= 0)
	{
		auto &j = *pending.front();
		join(j, {JoinReason::TickDeadline, tick});
		if (j.world == map.identity() && j.catalog == map.resourceRegistry().checksum())
			apply(map, j.output, metrics);
		else
		{
			metrics.publishedProposals += j.output.proposals.size();
			metrics.rejected += j.output.proposals.size();
		}
		++metrics.published;
		spare.push_back(std::move(pending.front()));
		pending.pop_front();
	}
}
void Pipeline::finish(JoinContext context)
{
	for (auto &j : pending)
		join(*j, context);
}
void Pipeline::reset() noexcept
{
	for (auto &j : pending)
		if (executor && !j->work.empty())
		{
			try
			{
				executor->join(j->work, {JoinReason::Teardown, ComputeTelemetry::NoTick});
			}
			catch (...)
			{
			}
		}
	pending.clear();
	spare.clear();
	reservation.reset();
	executor = nullptr;
	proposalReserve = 0;
	metrics = {};
	delay = 8;
}
void Pipeline::setDelay(unsigned ticks)
{
	if (ticks < 1 || ticks > 16 || (ticks != delay && (!pending.empty() || reservation)))
		throw std::invalid_argument("Cannot change pending resource growth delay");
	delay = ticks;
}
void Pipeline::save(GAGCore::OutputStream *s, Uint32 tick)
{
	if (reservation)
		throw std::logic_error("Saving unprepared growth");
	finish({JoinReason::Save, ComputeTelemetry::NoTick});
	s->writeEnterSection("resourceGrowth");
	s->writeUint8(delay, "delay");
	s->writeUint8(pending.size(), "count");
	for (unsigned n = 0; n < pending.size(); ++n)
	{
		const auto &b = pending[n]->output;
		s->writeEnterSection(n);
		s->writeUint32(b.sourceTick, "sourceTick");
		s->writeUint32(pending[n]->seed, "seed");
		s->writeUint32(pending[n]->catalog, "catalog");
		s->writeUint8(b.dueTick - tick, "remaining");
		s->writeUint32(b.proposals.size(), "proposals");
		for (unsigned k = 0; k < b.proposals.size(); ++k)
		{
			const auto &p = b.proposals[k];
			s->writeEnterSection(k);
			s->writeUint32(p.tile, "tile");
			s->writeUint16(p.type, "type");
			s->writeUint8(p.material, "material");
			s->writeSint8(p.delta, "delta");
			s->writeUint8(p.variety, "variety");
			s->writeUint8(Uint8(p.kind), "kind");
			s->writeUint16(p.incrementMask, "incrementMask");
			s->writeLeaveSection();
		}
		s->writeLeaveSection();
	}
	s->writeLeaveSection();
}
void Pipeline::load(GAGCore::InputStream *s, Map &map, Uint32 tick, int versionMinor)
{
	GAGCore::BinaryInputStream::CheckedReads checked(s);
	std::deque<std::unique_ptr<Job>> restored;
	s->readEnterSection("resourceGrowth");
	const auto savedDelay = s->readUint8("delay");
	const auto count = s->readUint8("count");
	if (savedDelay < 1 || savedDelay > 16 || count > savedDelay + 1)
		throw std::runtime_error("Invalid growth queue");
	unsigned previous = 0;
	for (unsigned n = 0; n < count; ++n)
	{
		s->readEnterSection(n);
		auto j = std::make_unique<Job>();
		auto &b = j->output;
		b.sourceTick = s->readUint32("sourceTick");
		j->seed = s->readUint32("seed");
		j->catalog = s->readUint32("catalog");
		if (j->catalog != map.resourceRegistry().checksum())
			throw std::runtime_error("Growth catalog mismatch");
		const auto remaining = s->readUint8("remaining");
		if (remaining > savedDelay || (n && remaining <= previous) ||
			b.sourceTick + savedDelay != tick + remaining)
			throw std::runtime_error("Invalid growth deadline");
		previous = remaining;
		b.dueTick = tick + remaining;
		j->world = map.identity();
		j->collected = true;
		const auto proposals = s->readUint32("proposals");
		if (proposals > Uint64(map.getW()) * map.getH() * 64)
			throw std::runtime_error("Excessive growth proposals");
		// Use the normal capture estimate for initial storage. Large batches
		// must produce proportionate input before allocating more.
		b.proposals.reserve(std::min<size_t>(proposals, std::max<size_t>(128, map.cellCount() / 16)));
		for (unsigned k = 0; k < proposals; ++k)
		{
			s->readEnterSection(k);
			Proposal p;
			p.kind = Proposal::Kind::LegacyIncrement;
			p.tile = s->readUint32("tile");
			if (versionMinor < FILE_FORMAT_VERSION_SIMPLE_RESOURCE_GROWTH)
			{
				s->readUint32("incarnation");
				p.type = s->readUint16("type");
				s->readUint8("variety");
				const auto spread = s->readUint8("spread");
				auto mask = s->readUint16("incrementMask");
				if (p.tile >= map.cellCount() || !map.resourceRegistry().valid(p.type) ||
					spread > 1 || (mask & ~map.resourcePropertiesByIndex(p.type).materialMask))
					throw std::runtime_error("Invalid legacy growth proposal");
				// A legacy empty-destination seed can have no yield increment bits.
				if (!mask)
					mask = materialBit(map.resourcePropertiesByIndex(p.type).primaryMaterial);
				for (; mask; mask &= mask - 1)
				{
					p.material = std::countr_zero(mask);
					b.proposals.push_back(p);
				}
			}
			else
			{
				p.type = s->readUint16("type");
				p.material = s->readUint8("material");
				p.delta = s->readSint8("delta");
				if (versionMinor >= FILE_FORMAT_VERSION_CONFIGURED_GROWTH_SEEDS)
				{
					p.variety = s->readUint8("variety");
					p.kind = Proposal::Kind(s->readUint8("kind"));
					p.incrementMask = s->readUint16("incrementMask");
				}
				if (p.tile >= map.cellCount() || !map.resourceRegistry().valid(p.type) ||
					Uint8(p.kind) > Uint8(Proposal::Kind::LegacyIncrement) ||
					(p.delta != 1 && p.delta != -1))
					throw std::runtime_error("Invalid growth proposal");
				const auto mask = map.resourcePropertiesByIndex(p.type).materialMask;
				if (p.kind == Proposal::Kind::Seed ?
					(p.delta != 1 || p.material != 0 || (p.incrementMask & ~mask)) :
					(!validMaterial(p.material) || !(mask & (1u << p.material)) || p.incrementMask != 0))
					throw std::runtime_error("Invalid growth proposal material");
				b.proposals.push_back(p);
			}
			s->readLeaveSection();
		}
		s->readLeaveSection();
		j->reservedCapacity = b.proposals.capacity();
		restored.push_back(std::move(j));
	}
	s->readLeaveSection();
	reset();
	delay = savedDelay;
	pending.swap(restored);
}
Uint32 Pipeline::checksum(bool heavy)
{
	if (heavy)
		finish();
	Uint32 hash = 2166136261u;
	auto mix = [&](Uint64 v)
	{
		hash = (hash ^ Uint32(v)) * 16777619u;
		hash = (hash ^ Uint32(v >> 32)) * 16777619u;
	};
	mix(delay);
	mix(pending.size());
	mix(reservation.has_value());
	if (reservation)
	{
		mix(reservation->first);
		mix(reservation->second);
	}
	for (const auto &j : pending)
	{
		mix(j->output.sourceTick);
		mix(j->output.dueTick);
		mix(j->seed);
		mix(j->catalog);
		if (!heavy)
			continue;
		mix(j->output.proposals.size());
		for (const auto &p : j->output.proposals)
		{
			mix(p.tile);
			mix(p.type);
			mix(p.material);
			mix(p.delta);
			mix(p.variety);
			mix(Uint8(p.kind));
			mix(p.incrementMask);
		}
	}
	return hash;
}
} // namespace ResourceGrowth


void Map::publishWorldResultsDue()
{
    const auto tick = game->stepCounter;
    if (routing().gradientRuntime->worldResultsPublishedTick == tick) return;
    checkActiveClaimRules();
    publishClaimRoutes();
    if (!routing().gradientPipelineEnabled()) routing().configureGradientPipeline(2, 8);
    routing().advanceGradientPipeline();
    routing().gradientRuntime->growth.publish(*this, tick);
    routing().gradientRuntime->worldResultsPublishedTick = tick;
}
void Map::submitWorldWork(const SimulationSnapshot::Handle &snapshot)
{
    if (snapshot.tick != game->stepCounter || snapshot.worldIdentity != identity())
        throw std::invalid_argument("World work requires the current observation");
    if (routing().gradientRuntime->worldWorkSubmittedTick == snapshot.tick) return;
    routing().stagePeriodicGradientPreparation();
    stageResourceGrowth();
    routing().preparePendingGradient(snapshot);
    routing().gradientRuntime->growth.prepare(snapshot, compute);
    routing().gradientRuntime->worldWorkSubmittedTick = snapshot.tick;
}
void Map::stageResourceGrowth()
{
	if (!game->gameHeader.isResourceGrowthDisabled())
		routing().gradientRuntime->growth.stage(game->stepCounter, privateRandom(RandomDomain::GrowthJobs).nextU32());
}
void Map::finishResourceGrowth() { finishResourceGrowth({JoinReason::Verification, ComputeTelemetry::NoTick}); }

void Map::finishResourceGrowth(JoinContext context)
{
	routing().gradientRuntime->growth.finish(context);
}
void Map::setResourceGrowthDelay(unsigned delay)
{
	routing().gradientRuntime->growth.setDelay(delay);
}
unsigned Map::resourceGrowthDelay() const
{
	return routing().gradientRuntime->growth.delay;
}
const ResourceGrowth::Metrics &Map::resourceGrowthMetrics() const
{
	return routing().gradientRuntime->growth.metrics;
}

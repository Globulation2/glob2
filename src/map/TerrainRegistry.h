// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "TerrainPropertiesLayout.h"
#include "TerrainPresentationLayout.h"
#include "TerrainType.h"
#include "field/EntrySteps.h"
#include "MovementClass.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <variant>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Immutable, map-owned definitions. Names and authoring metadata never enter a
// tile query. A scene/search retains ownership once, then borrows these arrays.
#include <cstddef>
namespace gradient_kernel { template <std::size_t N> struct PreparedTerrainCosts; }

// The built-in profile of `type` (TerrainProperties.h), for code that must not
// include the compile-time tables; cold fallbacks only.
const TerrainProperties& builtinTerrainProperties(TerrainType type);

class TerrainRegistry
{
  public:
	static constexpr unsigned Capacity = 16384;
	static constexpr std::size_t MaximumDefinitionBytes = 32 * 1024 * 1024;
	static constexpr std::size_t MaximumTextBytes = 128;

	struct Movement
	{
		std::vector<gradient_kernel::EntrySteps> entries;
		std::vector<gradient_kernel::EntrySteps> profiles;
		std::vector<std::uint8_t> profileIds;
		std::vector<unsigned> steps;
		using Prepared = std::variant<gradient_kernel::PreparedTerrainCosts<8>,
									  gradient_kernel::PreparedTerrainCosts<256>>;
		// Shared and immutable once built: copies of a registry or checkpoint share
		// it, and prepare() replaces it rather than editing it. Use
		// field/PreparedTerrainCosts.h to read it.
		std::shared_ptr<const Prepared> prepared;
		void prepare();
		unsigned minimum = GRADIENT_STEP;
	};
	// Factories publish only fully validated, compiled registries. Import creates
	// a replacement snapshot; readers may retain the previous one indefinitely.
	static std::shared_ptr<const TerrainRegistry> builtins();
	std::shared_ptr<const TerrainRegistry> importJson(std::string_view source) const;
	// The TERRAIN_COUNT a file of the given format version was written with: its
	// custom IDs start there and are renumbered to follow the current built-ins.
	static unsigned savedBuiltinCount(int versionMinor);
	// The current ID of a terrain ID a file with that built-in count wrote, or
	// nullopt for the retired shore profiles (5 and 6 before format 146). The
	// result still needs validating against the loaded registry.
	static std::optional<unsigned> currentTerrainId(unsigned savedBuiltinCount, unsigned saved);
	// Historical map layouts distinguish the saved built-in count by this ID.
	static std::optional<unsigned> firstSavedCustomId(std::string_view source);
	static std::shared_ptr<const TerrainRegistry> deserialize(std::string_view source,
																	  unsigned savedBuiltinCount);
	// A file written with the current built-ins (savedBuiltinCount TERRAIN_COUNT).
	static std::shared_ptr<const TerrainRegistry> deserialize(std::string_view source);
	// Saved definitions are resolved and authoritative: no authoring inheritance
	// or local files are consulted during deserialization.
	std::string serialize() const;
	std::optional<TerrainType> find(std::string_view key) const;
	std::size_t size() const { return properties_.size(); }
	bool valid(unsigned id) const { return id < size(); }
	const TerrainProperties &properties(TerrainType id) const
	{
		assert(valid(id));
		return properties_[id];
	}
	// Simulation cells cache this compact index; canonical terrain IDs remain
	// unchanged for authoring, serialization and presentation.
	std::uint16_t propertyIndex(TerrainType id) const { return propertyIndices_[id]; }
	const std::vector<TerrainProperties> &propertyProfiles() const { return propertyProfiles_; }
	const TerrainPresentation &presentation(TerrainType id) const
	{
		assert(valid(id));
		return presentations_[id];
	}
	const std::string &key(TerrainType id) const { return keys_[id]; }
	// Absent means capability-based habitats. An engaged empty list permits no
	// deposits. Legacy numeric authoring masks are resolved to stable keys on load.
	const std::optional<std::vector<std::string>>& resourceKeys(TerrainType id) const
	{
		assert(valid(id));
		return resourceKeys_[id];
	}
	TerrainType appearance(TerrainType id) const { return appearances_[id]; }
	// Damage-weighted route profiles; do not use for travel-only influence fields.
	const Movement &movement(unsigned swim) const { return movement_[swim]; }
	unsigned airCost(TerrainType id) const { return airCosts_[id]; }
	// Travel-only cardinal cost at the standard ground speed (no damage penalty).
	unsigned groundTravelCost(TerrainType id) const { return groundTravelCosts_[id]; }
	unsigned airRouteCost(TerrainType id) const { return airRouteCosts_[id]; }
	unsigned minimumAirCost() const { return minimumAirCost_; }
	bool swimming(TerrainType id) const { return properties_[id].swimmable; }
	std::uint32_t checksum() const { return checksum_; }
	const std::string &digest() const { return digest_; }

  private:
	TerrainRegistry();
	// Presentation strings borrow keys_/names_; only import may copy a registry,
	// and compile() repairs every borrowed pointer before the copy is published.
	TerrainRegistry(const TerrainRegistry &) = default;
	TerrainRegistry &operator=(const TerrainRegistry &) = delete;
	void compile();
	std::vector<TerrainProperties> properties_, propertyProfiles_;
	std::vector<std::uint16_t> propertyIndices_;
	std::vector<TerrainPresentation> presentations_;
	std::vector<std::string> keys_, names_;
	std::vector<std::optional<std::vector<std::string>>> resourceKeys_;
	std::vector<TerrainType> appearances_;
	std::array<Movement, MOVEMENT_CLASS_COUNT> movement_;
	std::vector<unsigned> airCosts_, airRouteCosts_, groundTravelCosts_;
	unsigned minimumAirCost_ = GRADIENT_STEP;
	std::uint32_t checksum_ = 0;
	std::string digest_;
};

// Cached with a map's terrain snapshot. Compact only the profiles actually used
// by its cells, so unused definitions cannot increase per-cost-layer setup.
struct TerrainMovementSnapshot
{
	TerrainRegistry::Movement movement;
	std::vector<std::uint8_t> cells;
	const std::uint8_t *data() const { return cells.data(); }
};

# Allotments

Grow a village among working gardens. Country tracks follow the uneven edges of the parcels.
They make the trip to a rich garden or a rival village fast in both directions. Muddy paths
between the beds slow walkers but let workers harvest from the sides even at full growth.
A commons offers building space beside a pond, a woodlot offers timber, and the little
stone sheds on unused plots can supply the first upgrades.

## Villages

Revision 4 draws one village design and one facing per map, then copies them at every
colony's lattice site. The Green has a working yard beside the entrance. The Farmstead
extends the two ends of the garden around a dirt yard. The Orchard adds a pond and
a fruit bed. All three keep an open building green and a block of nine-wide plots fed
by a four-corner irrigation ditch. Home plots stay wide even at the narrowest Plot width
so the colony can find a compact food supply. The usual swarm and workers start here.

A spur joins the ring to the nearest track when a large parcel surrounds a village.
Village sites need at least 58 tiles of spacing, including across the wrap. The
surrounding parcels vary by seed. The lobby's start scoring can balance those differences,
but only the villages themselves are repeated by construction.

## Growing the countryside

- **Site size** sets the pitch of the warped tiling (28–48, default 36). **Commons**
  selects 12%, 25% or 40% meadow parcels. Another 15% are woodlots. Remnants with
  fewer than 150 interior tiles always become commons.
- **Cultivation** sets the share of garden parcels devoted to market gardens.
  Traditional has none, Mixed (default) has 30% and Intensive has 60%. In each case
  20% are orchard gardens and the remainder are traditional strips. These are draw
  probabilities, so small maps can have very different proportions.
- **Plot width** sets the usual strip width (3–5, default 4), varied by one in either
  direction. Traditional beds are 5–8 tiles long. Market beds are two tiles shorter
  and their wheat grows on loam. Orchard beds are two tiles wider and have a 55%
  chance to take fruit before **Plot mix** chooses the remaining crops.
- **Plot mix** chooses wheat, timber, fruit or bare ground. Tended uses 58/14/8%
  wheat/wood/fruit, Mixed uses 46/24/7% and Overgrown uses 30/44/5%. The rest are bare.
  Each bed is an eight-connected patch of crop ground after laying the lanes and water.
  Slivers under six tiles are bare. At the default Stone amount a bare bed has a 45% chance of a stone shed.
  Stone scales that probability up to 100% and scales the five-tile quarry budget.
- **Amounts** scale the outer plots, woodlots, commons deposits and algae. Village
  planting stays fixed. Each village gets the same deposits, including the same
  algae draw in its irrigation water, even where the garden crosses a map edge. Wheat and timber normally cover 75% of a bed, fruit occupies
  up to six tiles, and woodlots start at 60% cover with a harvesting aisle. Commons
  have a grove or quarry where space permits. Sand borders ponds, leaving irrigation
  ditches in direct contact with the beds.

## Verification

Run the Allotments and shared rebuilt landscape contracts with
`GLOB2_CONTRACTS=allotments,rebuilt-landscapes` and the catalog generation test.
Check the finished track network, growth containment, building room, and walking access
to food within 24 steps and wood within 32. Render the maps to inspect the lanes and
garden transitions, then compare populated games across village designs and seat rotations.
See [verification](verification.md) and the [generator source](../../src/map/generator/generators/AllotmentsGenerator.cpp).

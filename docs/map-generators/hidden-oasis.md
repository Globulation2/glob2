# Hidden Oasis

**Hidden Oasis** (`hidden-oasis`, legacy ID 57, generator revision 4) is a siege in sandstone
country. A winding slot canyon leads into a green basin containing the world's only algae.
Every colony has a defensive position over one crossing. The players themselves keep the oasis
closed.

## How it plays

- **Provision the siege.** Each colony starts near farmland, wood and a two-tile stone outcrop.
  The caravan trail leads to the front. It doubles movement speed on pure trail tiles, so it
  helps attackers as well as the workers carrying supplies. A rival can intercept the route.
- **Choose a front.** Each tower stands at the head of a separate box canyon opening near the
  gorge mouth. March up a rival's canyon to destroy its tower, defend your own resupply route
  or establish an inn on the terraces outside the mouth. The forecourt has room for two
  separated 4×4 camps. The ground inside the slot is sand and cannot be built on.
- **Keep the tower firing.** A starting level-1 tower holds twelve shots and stone for twelve
  more. A three-tile quarry beside the ledge supplies ammunition. Starting workers can service
  this tower even with schools off. There is a spare pad for a second tower.
- **Expand across the desert.** Springs on the far side of the plateau, fertile pockets in
  the steppe and stone at the foot of smaller mesas offer alternatives to an early assault.
  Rough hardpan slows ground units. Laterite is buildable and checks the spread of crops.
- **Hold the pond.** The basin has a sheltered wheat and wood garden and room for a forward
  settlement. Algae is harvested away and regrows slowly near a shore. A first school costs
  two algae and its upgrades cost twelve and ten. With a starting school, losing access to
  the pond still limits further schools, upgrades, advanced swimming pools and top towers.

A guarded crossing is a firing opportunity. Units can run past a tower whose ammunition runs
out or whose fire is drawn elsewhere. The geometry forces passage through its line of fire.
It does not guarantee a kill.

## How it is built

The [generator](../../src/map/generator/generators/HiddenOasisGenerator.cpp) uses a cached,
reconstructible design. Named seed streams set the plateau's orientation and lobes, bend
strength, off-centre pond shape, prevailing wind and drainage.

1. Fit the basin, cliff back, alternating ledges and service lanes before drawing the outline.
   Carve a spline through a pinch per colony, blind ravines into the rim and separate winding
   supply canyons. Draw branching washes out of the mouths.
2. Place springs preferentially near washes and behind the plateau. Warp periodic dune
   crests with noise, keep the desert away from homes and water, and place outlying mesas.
3. Find roomy starts in a band of equal walking distance to the mouth. Prefer comparable
   farmland and good separation, deal sites to team indices, then assign ledges by reducing
   the sum of squared service walks. Water dry starts away from the routes.
4. Convert solid tiles to rock vertices. At bends, reinforce thin corners while keeping the
   footprints of towers, pads and quarry faces free. Sandstone benches block projectiles.
   Hoodoos let the towers shoot across the slot. Only actual quarry faces carry stone.
5. Set aside service routes, forecourt space and home outcrops. Dress spring margins and
   home fields with loam, using extra loam if a dry start still lacks fertility. Paint the
   arid climate after the mechanical layout. Settle colonies, furnish resources, reserve
   worker access to the quarries, plant starter kits and recheck routes after crop repairs.
6. Validate the finished terrain and buildings. Blocking any single crossing must disconnect
   the basin even for swimmers. Each starting tower must have a clear shot to the whole
   crossing using the game's projectile test. Without entering the gorge, workers must reach
   the tower edge, spare pad and quarry faces. With crossings open they must reach the pond
   shore. The basin must retain at least 24 free 3×3 building origins, which can overlap.

Every home must have at least 30 wheat tiles within 12 tiles of its first worker and mean
growth potential of at least 3,500 on the 65,536 scale within ten tiles of the site.
The generator bounds the service walk and checks the spread of walks to the mouth.
The search does not promise exact symmetry. The `mouth.route-cost` and `ledge.route-cost`
telemetry under `hidden-oasis` estimate the planned corridors in normal-speed tiles using
the final terrain speeds. Actual workers may take different routes.

## Controls

| Control | Range | Default | Effect |
|---|---|---|---|
| Pond size | 5–12 | 8 | Nominal radius. Capped at 5 on a 128-tile short side and scaled by 1.4 on 512×512. |
| Pond algae | 8–48 | 24 | Exact initial algae tile count in the basin. |
| Starting towers | Off/on | On | Grant stocked towers or leave their ledges open. |
| Starting school | Off/on | On | Grant a finished basic school. Off gates even the first school behind the siege. |
| Caravan trails | Off/on | On | Pave fast approaches. Off keeps walking access with ordinary ground speeds. |
| Desert | 0–80 | 40 | Target percentage of eligible country covered by dunes. Natural washes and the slot remain at zero. |
| Mesas | 0–10 | 5 | Density of outlying sandstone formations, independent of stone amount. |
| Springs | 0–10 | 6 | Additional watering sites. Home irrigation remains available at zero. |
| Wheat, wood, stone and fruit amounts | 0–300% | 100% | Scale ambient resources and mesa quarry deposits. Home kits, home and tower quarries, and the basin garden remain guaranteed. |

## Limits and verification

Two to eight colonies fit on maps with both dimensions at least 256. A 128-tile short side
supports two or three. Smaller maps cannot accommodate the siege. The design can redraw up
to sixteen attempts before refusing an unsuitable seed. Revision 4 changes the maps drawn
from old seeds. Existing saved maps retain their own terrain.

Deep posts have longer supply lines. Tower spacing protects the opening positions, but
upgraded towers may threaten other ledges. An AI can exhaust its only school by ordering
an upgrade it cannot supply. Inspect delivered algae as well as harvests and shots beyond
initial stock. A human siege playtest is needed to judge whether taking and holding the
basin feels worthwhile.

See [generator verification](verification.md) for the contract suites, fingerprints and
rotation checks. Compare identical seeds with starting towers and caravan trails switched
independently, including cases with no ambient stone.

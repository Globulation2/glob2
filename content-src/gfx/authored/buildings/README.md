# Hand-made building models

One 3D model per building frame: `<frame>.glb`, with `<frame>.py`, the script that
builds it, as the editable source. `tools/artwork/mesh_shadows.py` casts a
building's ground shadow from its model here in preference to a TRELLIS mesh. The
game does not load these files.

| Model | Building | Notes |
| --- | --- | --- |
| `school0b0` | School level 1 | A clay ring under a tent, with an arch (`ARCH`) over the doorway |
| `school1b0` | School level 2 | A cloth dome between ribs, with a telescope |
| `school2b0` | School level 3 |  |
| `inn0b0` | Inn level 1 | Mud walls, arch and chimney as one surface; the arch's height (`GATE`) is a guess |
| `inn1b0` | Inn level 2 | A muddy sprite: windsocks and doorways are readings |
| `inn2b0` | Inn level 3 | The thin chimney's height (`THIN`) is a guess |
| `hosp0b0` | Hospital level 1 |  |
| `hosp1b0` | Hospital level 2 | The simplest-looking model; its small stonework is blocky |
| `hosp2b0` | Hospital level 3 |  |
| `pool0b0` | Swimming pool level 1 |  |
| `pool1b0` | Swimming pool level 2 |  |
| `pool2b0` | Swimming pool level 3 |  |
| `racetrack0b0` | Racetrack level 1 | The hoop on the infield is a reading |
| `racetrack1b0` | Racetrack level 2 | The upper track is read as a ramp up to the tower |
| `racetrack2b0` | Racetrack level 3 | The raised tube's slope is a guess |
| `barracks0b0` | Barracks level 1 | `cast_shadows.py` adds its tower's shadow on the sand |
| `barracks1b0` | Barracks level 2 | A pit; uses `barracks0b0.py`'s helpers. Its depth (`SINK`) and how far the blade leans are guesses |
| `barracks2b0` | Barracks level 3 | A pit; reuses `barracks0b0.py`'s rock tower. Its depth (`PIT`) is a guess |
| `defencetower0b0` | Defence tower level 1 |  |
| `defencetower1b0` | Defence tower level 2 | Banners held up on the rim |
| `defencetower2b0` | Defence tower level 3 |  |
| `market0b0` | Market |  |
| `swarm0b0` | Swarm | No shadow is cast from it: the art has its own |

All are traced from the HD sprites; what a sprite does not show, such as the back, is
invented. Damaged variants (`inn0b1`) share the intact frame's model, and
construction frames have none.

One unit is one map tile, Y is up, +Z faces the viewer, and the base stands at
y = 0. A building in a hole (`Model.pit`) keeps the grass at y = 0 and goes below it;
only what rises above the grass casts a shadow. The `team` material marks the team-coloured parts.

## Changing a model

Set up the environment once (`tools/artwork/ai/requirements-mesh.txt`):

    uv venv --python 3.13 .venv-mesh
    uv pip install --python .venv-mesh/bin/python -r tools/artwork/ai/requirements-mesh.txt

Edit the script, rebuild the GLB and look at it beside the sprite (after changing
`barracks0b0.py` or `tools/artwork/building_mesh.py`, rebuild every model that
uses it):

    .venv-mesh/bin/python content-src/gfx/authored/buildings/school2b0.py
    .venv-mesh/bin/python tools/artwork/building_mesh.py content-src/gfx/authored/buildings/school2b0.glb \
        artifacts/school2b0.png --sprite content/data/highres/v1/school2b0.png content/data/highres/v1/school2b0r.png

Then recast and register the shadow (without `--frames`, every building's):

    .venv-mesh/bin/python tools/artwork/mesh_shadows.py --frames school2b0 \
        --out content-src/gfx/shadows/mesh --review artifacts/mesh-review --lengths artifacts/lengths
    python3 tools/artwork/cast_shadows.py

Name a building's damaged variants too (`--frames school0b0 school0b1`). The shadow's length is `length` in `content-src/gfx/shadows/specs.json`, not the
model. A GLB edited in Blender works too: export it over `<frame>.glb` (Y up) and
delete the script, which would otherwise overwrite it.

To model another building, add `<frame>.py` and `<frame>.glb` here.

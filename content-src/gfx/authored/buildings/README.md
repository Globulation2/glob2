# Hand-made building models

One 3D model per building frame: `<frame>.glb`, with `<frame>.py`, the script that
builds it, as the editable source. `tools/artwork/mesh_shadows.py` casts a
building's ground shadow from its model here in preference to a TRELLIS mesh. The
game does not load these files.

| Model | Building | Notes |
| --- | --- | --- |
| `school2b0` | School level 3 | Traced from the HD sprite; the back is invented |

One unit is one map tile, Y is up, +Z faces the viewer, and the base stands at
y = 0. The `team` material marks the team-coloured parts.

## Changing a model

Set up the environment once (`tools/artwork/ai/requirements-mesh.txt`):

    uv venv --python 3.13 .venv-mesh
    uv pip install --python .venv-mesh/bin/python -r tools/artwork/ai/requirements-mesh.txt

Edit the script, rebuild the GLB and look at it beside the sprite:

    .venv-mesh/bin/python content-src/gfx/authored/buildings/school2b0.py
    .venv-mesh/bin/python tools/artwork/building_mesh.py content-src/gfx/authored/buildings/school2b0.glb \
        artifacts/school2b0.png --sprite content/data/highres/v1/school2b0.png content/data/highres/v1/school2b0r.png

Then recast and register the shadow:

    .venv-mesh/bin/python tools/artwork/mesh_shadows.py --frames school2b0 \
        --out content-src/gfx/shadows/mesh --review artifacts/mesh-review --lengths artifacts/lengths
    python3 tools/artwork/cast_shadows.py

The shadow's length is `length` in `content-src/gfx/shadows/specs.json`, not the
model. A GLB edited in Blender works too: export it over `<frame>.glb` (Y up) and
delete the script, which would otherwise overwrite it.

To model another building, add `<frame>.py` and `<frame>.glb` here.

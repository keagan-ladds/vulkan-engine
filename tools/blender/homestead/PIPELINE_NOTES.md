# Homestead render pipeline notes

How to use `common.py` (the shared Blender 5.3 / Cycles library), what was proven to work in this
headless build, what does not, and what it costs. Read this instead of the 160 KB source. The recipes of
2.1 to 2.8 are the blocks of `t62_recipes.py`, line for line, and that script was run after the last
change to them; every number was measured on the look-dev machine. Three of the recipes were wrong in
their first version and were corrected after looking at the renders (grain direction of the post, the
edge-wear mask, the AO mask): the notes say where.

Tested with: `bpy` 5.3.1 (pip module), headless, Cycles CPU only, Intel Xeon 2.3 GHz, 4 cores, 15 GB RAM.

Contents: 1 Ground rules, 2 How to (recipes), 3 Reference tables, 4 What works and what does not,
5 Blender 5.3 API gotchas, 6 Timings, memory, recommended settings, 7 The tests.

---

## 1. Ground rules

```python
import sys
sys.path.insert(0, "/home/user/vulkan-engine/tools/blender/homestead")
import common as hs            # import-safe: does nothing until you call it
```

- Run a scene script with plain `python3 script.py`. Every start prints
  `cycles | WARNING CUEW initialization failed: Error opening the library` (no CUDA here): harmless.
- Units are metres, Z up. The house front faces -Y, +X is to the right when looking at the front.
- **Azimuth** of a direction is `atan2(y, x)` in degrees: 0 = +X, 90 = +Y, 180 = -X, -90 = -Y. Sun
  directions point from the scene *towards* the sun. The project sun (ART_DIRECTION.md 5.1) is
  `hs.SUN_AZIMUTH_DEG = -60`, `hs.SUN_ELEVATION_DEG = 28`, i.e. the vector (0.441, -0.765, 0.469).
- Threads: every render uses `$HOMESTEAD_THREADS` CPU threads, default **2** (the machine is shared).
  Set `HOMESTEAD_THREADS=4` only when you were told you run alone.
- Textures: `HOMESTEAD_TEXTURE_RES=2k` forces 2k maps everywhere (default: the best on disk, which is
  4k for the six hero sets in `assets.json` "fetch_4k" and 2k for the rest).
- Assets are named by manifest role (`"walls.earth_render"`), by Poly Haven id (`"clay_plaster"`) or by
  the last part of a role when unambiguous (`"earth_render"`). An unknown name raises
  `KeyError: "no asset 'x' in assets.json or the cache"`.
- Randomness is seeded: same seed, same result.
- One render at a time. Look at what you rendered.

---

## 2. How to

### 2.1 Set up a render

```python
scene = hs.reset_scene()                                   # empty scene, metres
hs.setup_cycles(scene, "preview", resolution=(960, 540))   # "draft" | "preview" | "final" | "hero"
light = hs.setup_world_hdri(scene, "late_afternoon_clear", sun_lamp=True,
                            sun_azimuth_deg=hs.SUN_AZIMUTH_DEG, sun_elevation_deg=hs.SUN_ELEVATION_DEG,
                            sun_angle_deg=0.8)
hs.setup_color(scene, exposure=light["exposure_ev"] + hs.EXPOSURE_BIAS_EV, white_balance_k=hs.WHITE_BALANCE_K)
```

Signatures:

```python
reset_scene()
setup_cycles(scene=None, quality="preview", samples=None, resolution=None, threads=None, denoise=True,
             guiding=False, persistent_data=False, clamp_indirect=10.0, caustics=False, seed=0,
             dicing_rate=1.0, texture_limit=None)          # -> dict of the settings applied
setup_world_hdri(scene=None, hdri="late_afternoon_clear", rotation_deg=0.0, strength=1.0,
                 sun_azimuth_deg=None, sun_lamp=False, sun_strength=1.0, sun_angle_deg=0.533,
                 sun_clamp=50.0, background_strength=None, res=None, sun_elevation_deg=None)
                 # -> {world, sun, rotation_deg, sun_azimuth_deg, sun_elevation_deg, sun_direction,
                 #     hdri_path, exposure_ev, analysis}
setup_world_sky(scene=None, sun_azimuth_deg=-60.0, sun_elevation_deg=28.0, strength=0.1,
                sky_type="MULTIPLE_SCATTERING", sun_disc=True, sun_size_deg=0.533, sun_intensity=1.0,
                altitude_m=1200.0, air=1.0, aerosol=1.0, ozone=1.0)    # same dict, sun = None
add_sun(scene=None, azimuth_deg=-60.0, elevation_deg=28.0, strength=10.0, color=(1.0, 0.95, 0.88),
        angle_deg=0.533, name="Sun", collection=None)     # strength in W/m2
aim_sun(sun_obj, azimuth_deg, elevation_deg)
setup_color(scene=None, view="AgX", look="AgX - Medium High Contrast", exposure=0.0, gamma=1.0,
            white_balance_k=None)                          # -> (view, look) actually set
```

What you need to know:

- `sun_lamp=True` is the mode to use. The HDRI pixels brighter than radiance 50 (only the sun) are
  clamped out of the environment and a sun lamp carrying exactly that energy is added in the same
  direction (for `late_afternoon_clear`: 15.3 W/m2, colour (1.0, 0.87, 0.54)). Measured in scene-linear
  EXRs: sunlit ground 0.3164 with the HDRI alone, 0.3165 with the lamp; a tilted white card 0.4316 and
  0.4311. The light is the same, the lamp's shadows are crisper, and `sun_strength` / `sun_angle_deg` /
  `aim_sun` can then grade the sun without touching the sky.
- `sun_azimuth_deg` rotates the HDRI so its sun stands there. `sun_elevation_deg` moves only the lamp:
  the primary HDRI's sun was photographed at 18.4 degrees, the art bible wants 28. The sky keeps a
  clamped bright spot (radiance 50) where the sun was photographed; with the sun behind the hero camera
  it matters only in reflections.
- `light["exposure_ev"]` is the exposure (stops) at which a level 18 % grey card renders as 18 %
  scene-linear under this light, lamp included (-1.13 for the project light). That is a meter reading,
  not the grade: through AgX "Medium High Contrast" it comes out 1 to 1.5 stops darker than the art
  bible's patches (ART_DIRECTION.md 5.2). Measured on the recipe frame by regrading the same render:

  | Exposure | Sunlit earth render (target #d49a62) | Sunlit ground (#b77c4c) | Sky, top of frame (#6c8fb5) |
  |---|---|---|---|
  | `exposure_ev - 0.5` | #875725 | #67401f | #22415f |
  | `exposure_ev` | #a06c36 | #80512a | #2e5376 |
  | `exposure_ev + 0.5` | #b5824e | #99653b | #3e678e |
  | `exposure_ev + 1.0` | #c6976a | #af7b52 | #547da4 |
  | `exposure_ev + 1.5` | #d4aa84 | #c1916c | #6f93b7 |

  Nothing clips at any of them (0.00 % of pixels at 1.0). **Use `exposure_ev + 1.0`**: the ground is
  on target, the wall a quarter of a stop under, and the highlights keep their shoulder. That bias and
  the art bible's white balance are the constants `hs.EXPOSURE_BIAS_EV = 1.0` and
  `hs.WHITE_BALANCE_K = 5600.0`; `lookdev_stage` applies the same two, so a look-dev frame is as bright
  as the scene. The lighting artist owns them. The sky only reaches its target at +1.5: lift it with
  `background_strength` (about 1.4, not rendered here) rather than exposing the frame for it.
- `background_strength` multiplies what the camera sees of the sky without changing the light. The
  clear-sky HDRI is deep blue overhead and darker than the art bible's hazy sky.
- `white_balance_k` is the colour temperature that should come out neutral; below 6500 it cools the frame.
- Physical sky fallback: `setup_world_sky()` needs no file. Blender 5.3 sky models are
  `MULTIPLE_SCATTERING` (default, best at low sun), `SINGLE_SCATTERING` (4.x "Nishita"), and the legacy
  `PREETHAM` / `HOSEK_WILKIE`, which have no sun disc and cast no shadows: do not use them. The sun is
  part of the sky texture; `strength=0.1` brings its physical radiance to the exposure of a Poly Haven
  HDRI at strength 1 (at strength 1 the frame is pure white). `aerosol=2..4` gives the hazy dry-season
  horizon.

### 2.2 Make a PBR material from a manifest role

```python
brick = hs.pbr_material("mud_brick", "walls.mud_brick")                      # world-space box projection, bump
post_wood = hs.pbr_material("post_wood", "timber.structural_posts_beams",    # glued to each piece, varied per piece
                            projection="box", space="object", rotation_deg=90, tile_scale=2.0,
                            random_offset=1.0, random_flip=True, random_tint=(0.01, 0.12, 0.2))
obj.data.materials.append(brick)
```

```python
pbr_material(name, source, displacement="bump", ao_strength=0.5, bump_strength=0.0, **layer_options)
# layer_options are those of pbr_layer:
pbr_layer(g, source, projection="box", space="world", tile_m=None, tile_scale=1.0, rotation_deg=0.0,
          random_offset=0.0, random_rotation_deg=0.0, random_flip=False, per_island=False, seed=0.0,
          blend=0.0, uv_map="UVMap", res=None, displaced=False, normal_strength=1.0,
          displacement_scale=1.0, tint=None, hsv=None, random_tint=None, roughness_scale=1.0,
          roughness_offset=0.0, metallic=None, use_ao=True, use_height=True)      # -> Layer
simple_material(name, color=(0.5, 0.5, 0.5), roughness=0.6, metallic=0.0, emission=None, emission_strength=1.0)
texture_set(role_or_id, res=None)   # -> TextureSet(id, maps, tile_size_m, displacement_scale_m,
                                    #    displacement_mid, displacement_reliable, relief_m, resolution, entry)
```

No UVs are needed. Pick the projection by what the piece is:

| Piece | Use | Why |
|---|---|---|
| Walls, ground, roofs, anything modular that must line up | `projection="box", space="world"` (default) | texture continues across coplanar pieces however they are split, turned or instanced |
| Boards, posts, props, anything that moves or repeats | `projection="box", space="object"` + `random_offset=1.0` | texture is glued to the piece; every instance is cut from a different place |
| Many boards joined into one mesh | `projection="uv", per_island=True` | `make_box` / `make_board` / `box_unwrap` write UVs in metres; per-island random replaces per-object random |
| Rounded things (stones, daub, logs) | add `blend=0.2` | blended triplanar, three lookups per map instead of one |

- Texel scale is physical by default: `tile_m=None` takes `tile_size_m` (a `[width, height]` list in
  metres) from the manifest. Override with `tile_m=1.14` or scale with `tile_scale=1.3`.
- **Grain direction.** Box-projection frames (u, v), seen from outside: +X face (y, z), -X (-y, z),
  +Y (-x, z), -Y (x, z), +Z (x, y), -Z (-x, y). So on a piece that is long **along local X**, U runs along
  the piece on all four long faces; on a piece long along Z it is V; on a wall V is up; on a flat roof V
  runs along Y. Looked at, the scans run like this:

  | Runs along V (image up) | Runs along U |
  |---|---|
  | `rough_wood` (structural_posts_beams), `old_planks_02` (deck_planks_old), `weathered_peeling_timber`, `bark_willow_02`, all four corrugated-iron sets | `brown_planks_09` (boards_rough_sawn) |

  A V-scan therefore needs `rotation_deg=90` on anything built along X (`make_board`, and UV projection,
  whose U is the board's length) and `rotation_deg=0` on walls and on pieces built along Z. Build every
  long timber along X and rotate the object into place, as the recipe in 2.5 does with its post; a post
  built along Z with the board material gets its grain across (the first version of the recipe frame
  had that mistake: the post looked like a stack of slices).
- Plank-floor scans (`old_planks_02`: seven planks per 2 m; `brown_planks_09`: four or five per metre) contain
  the joints between planks. They are for whole decks, doors and cladding as one surface. On a single
  board the joints land wherever the tile puts them: with the grain wrong they cut grooves across every
  board, and with true displacement the grooves are real. For individual boards use `rough_wood`.
- `rough_wood` is a 0.5 m scan: along a 2.2 m board the same knot comes back four times. `tile_scale=2.0`
  (above) halves that; `random_offset` already makes each board differ from its neighbours.
- `random_tint=(hue, saturation, value)` amplitudes per object, `random_flip` turns half the pieces by
  180 degrees, `random_rotation_deg` swings them. All read Object Info > Random, so linked duplicates
  (`instance_object`) differ too. Joined meshes lose it: use `per_island=True`.
- `tint=(r, g, b)` multiplies the diffuse, `hsv=(hue_shift, sat, val)` grades it,
  `roughness_scale` / `roughness_offset` remap roughness. `ground.dirt_red` (red_dirt_mud_01) is a
  damp-mud scan: seen against the sun it shines like wet clay, give it `roughness_offset=0.15` for dry soil.
- Metalness comes from the ARM map only when the manifest lists a metalness map for the set
  (galvanised and weathered iron); every other set is a dielectric.

### 2.3 Displace it (true geometry, not bump)

```python
ground = hs.make_ground("ground", (60.0, 60.0), cell_m=0.5)
ground.data.materials.append(hs.pbr_material("dirt", "ground.dirt_red", displacement="both",
                                             roughness_offset=0.15))
hs.add_adaptive_subdivision(ground, pixel_size=2.0)        # screen-space dicing: fine near the camera

wall.data.materials.append(hs.pbr_material("plaster", "walls.plaster_cracked_flaking", displacement="both"))
hs.add_adaptive_subdivision(wall, edge_length_m=0.006)     # fixed 6 mm micro-polygons
```

```python
add_adaptive_subdivision(obj, edge_length_m=0.01, pixel_size=None, simple=True)   # -> the modifier
finish_material(mat, g, layer, displacement="bump", ao_strength=0.5, bump_strength=0.0, specular=0.5,
                alpha=None, backface_culling=False)
```

- `displacement="bump"`: no geometry change, the normal map shades the relief. Use it for everything
  that is not seen close or in silhouette.
- `displacement="both"`: vertices really move and Cycles shades what the mesh is too coarse to hold.
  The object needs micro-geometry: `add_adaptive_subdivision`. This is the mode for hero surfaces.
- `displacement="true"`: displacement only; needs much finer dicing to look as sharp. Rarely worth it.
- **Heights are calibrated.** `assets.json` holds, per set, `displacement_scale_m` (fitted by
  `verify_assets.py` so the height map reproduces the slopes of the set's normal map; Poly Haven publishes
  no physical scale) and `displacement.mean`. The material computes
  `height_m = (map - displacement.mean) * displacement_scale_m * displacement_scale`, so the default is
  the real relief (clay_plaster 7.8 mm, corrugated_iron 18.2 mm peak to valley) and the surface stays,
  on average, where it was modelled. `displacement_scale` is a multiplier for art direction.
  `hs.texture_set(role).relief_m` tells you the relief; `displacement_reliable` is False for the seven sets
  whose fit was poor (`yellow_plaster`, `worn_plaster_wall`, `plank_flooring_03`, `rusty_metal_02`,
  `green_metal_rust`, `sparse_grass`, `reed_roof_03`) or missing (`concrete_floor_worn_001`, which falls
  back to 10 mm per unit): tune those by eye.
- Dicing: `edge_length_m` is in metres on the object, camera independent, memory predictable
  (about `2 * area / edge^2` triangles). `pixel_size` dices to pixels on screen: right for the ground
  and anything large. The modifier must stay **last** on the stack. `setup_cycles(dicing_rate=2)` halves
  the density of everything for a quick look. Costs are in section 6.
- With box projection and true displacement the normal map is deliberately not used (Cycles derives the
  shading normal from the height itself, which cannot double up). With `projection="uv"` the normal map
  is applied relative to the undisplaced surface (Normal Map node `base = "ORIGINAL"`).
- Give displaced pieces `max_edge_m=0.25..0.5` in `make_box` so the base mesh is not one huge quad.
- Displacement does **not** tear a box open at its edges: `make_box` shares its vertices, Cycles moves
  each once along the vertex normal, and a cube stays closed even with `bevel=0` at three times the
  relief (`claims_cracks.png`). The bevel is still what you want: it gives the relief room to turn the
  corner, and a razor edge shows as a knife line with no highlight.

### 2.4 Layer two materials by a mask

```python
wall = hs.make_box("wall", (4.0, 0.3, 2.5), anchor=(0, 0, -1), bevel=0.015, max_edge_m=0.25, warp=0.006, seed=5)
wall.location = (0.0, 1.0, 0.0)
mat, g = hs.new_material("render_over_brick")
base = hs.pbr_layer(g, "walls.mud_brick", displaced=True)
coat = hs.detiled_layer(g, "walls.earth_render", displaced=True, tint=(1.0, 0.78, 0.55), macro_value=0.06)
edges = hs.mask_combine(g, hs.mask_attribute(g, hs.bake_edge_mask(wall)),         # worn corners, baked on the base mesh
                        hs.mask_noise(g, scale_m=0.3, threshold=0.4, softness=0.3, seed=7), "MULTIPLY")
lost = hs.mask_combine(g, hs.mask_noise(g, scale_m=1.1, threshold=0.55, softness=0.03, distortion=0.6, seed=2),
                       edges, "MAXIMUM")                                          # blotches + worn edges
surface = hs.mix_layers(g, base, coat, hs.mask_levels(g, lost, invert=True), height_blend=0.6, top_offset_m=0.012)
dirt = hs.pbr_layer(g, "ground.dirt_red", displaced=True, use_ao=False)
splash = hs.mask_height(g, 0.0, 0.5, noise_scale_m=0.35, noise_amount=0.5)        # splash-back zone near the ground
surface = hs.mix_layers(g, surface, dirt, hs.mask_levels(g, splash, 0.15, 1.2), height_blend=0.3)
contact = hs.mask_levels(g, hs.mask_ao(g, distance_m=0.4, samples=6), 0.3, 0.8)  # where things touch the wall
surface = hs.mix_layers(g, surface, dirt, contact, blend_height=False)            # stain only: AO must not move the height
hs.finish_material(mat, g, surface, displacement="both")
wall.data.materials.append(mat)
hs.add_adaptive_subdivision(wall, edge_length_m=0.006)     # fixed 6 mm micro-polygons
```

```python
new_material(name)                                   # -> (material, Graph)
mix_layers(g, base, top, mask, height_blend=0.0, height_range_m=0.01, softness=0.15, top_offset_m=0.0,
           blend_height=True)
detiled_layer(g, source, patch_m=None, second_scale=1.31, second_rotation_deg=180.0, softness=0.1,
              height_blend=0.5, macro_value=0.0, macro_scale_m=None, seed=0.0, **layer_options)
mask_noise(g, scale_m=1.0, threshold=0.5, softness=0.1, detail=5.0, roughness=0.6, distortion=0.0,
           space="world", seed=0.0, per_object=False)
mask_vertex_color(g, attribute="Col", channel="R")   # painted / generated with set_color_attribute
mask_attribute(g, name)                              # float attribute from set_float_attribute
mask_pointiness(g, mode="edges", start=0.02, end=0.12)        # "edges" | "cavities"; NOT with adaptive subdivision
bake_edge_mask(obj, name="edge", mode="edges", start=0.02, end=0.09)   # -> attribute name, for mask_attribute
mask_ao(g, distance_m=0.25, samples=8, power=1.0, inside=False, only_local=False)
mask_height(g, z_min=0.0, z_max=0.5, noise_scale_m=0.4, noise_amount=0.35, seed=0.0)   # world Z
mask_slope(g, flat_deg=20.0, steep_deg=60.0)         # 1 on upward faces
mask_combine(g, a, b, op="MULTIPLY")                 # MULTIPLY | MAXIMUM | MINIMUM | ADD | SUBTRACT | SCREEN
mask_levels(g, mask, low=0.0, high=1.0, invert=False)
```

- A `Layer` is a bundle of sockets (`color`, `roughness`, `metallic`, `ao`, `height` in metres, `normal`).
  Layers are blended channel by channel and wired into **one** Principled BSDF: cheaper than mixing two
  BSDFs, and true displacement follows the blend. Plain-colour layers work too:
  `hs.Layer(color=(0.5, 0.05, 0.02, 1.0), roughness=0.5)`.
- Mask 0 shows `base`, 1 shows `top`. `height_blend` makes the border follow the relief (plaster breaks
  along its own cracks, dirt settles in the low spots). `top_offset_m=0.012` makes a coat stand 12 mm
  proud of what it covers: with true displacement the broken edge is a real step.
- Pass `displaced=True` to every `pbr_layer` of a material that will be finished with
  `displacement="both"`.
- **Edge wear: `bake_edge_mask`, not `mask_pointiness`, on anything with `add_adaptive_subdivision`.**
  Cycles' Pointiness is garbage on a mesh it dices itself, with or without displacement: on a flat wall
  the "edges" mask came out 1 on 97-100 % of the interior instead of only along the rim
  (`pointiness_sheet.png`: panels 1 and 6 without the modifier, 2 to 5 with it), in a pattern that
  changes with the mesh. With it the render coat of this very recipe vanished from the whole wall in two
  of three test scenes (`layerdisp_sheet.png`: last panel with Pointiness, the three before it with the
  baked mask, the first the baked mask itself on the displaced wall).
  `bake_edge_mask(obj)` computes the same idea once on the base mesh and stores it as a float attribute,
  which survives dicing and displacement. Both are per vertex: they reach as far from an edge as the
  next vertex ring (`max_edge_m=0.1..0.25`) and need a bevel to find. `mask_pointiness` remains fine on
  objects without the adaptive modifier (bump-only props).
- **`mask_ao` must only stain, never move the height of a displaced material**: mix its layer with
  `blend_height=False`, as above. The AO node traces random rays (the "dirt where things touch" mask: it
  sees other objects). Fed into the height, its noise goes through the displacement and through the
  shading normal Cycles derives from it: the whole wall turned to grit and lost its cracks in the first
  version of this recipe. `aomask_sheet.png` shows it: top row, no AO / AO in the height / the same
  after `mask_levels` (still grit) / AO as a stain with `blend_height=False` (clean). On a displaced
  surface the raw mask also fires in the relief's own crevices and along the step of a proud coat
  (bottom row of the sheet: raw mask, mask after levels, raw mask on a bump-mapped wall), so cut it
  with `mask_levels(g, ao, 0.3, 0.8)` to keep the real contacts.
- What the layers cost. Same 4 x 2.5 m wall, 640 x 360, 32 samples, 8 mm dicing: one displaced set 16.5 s, the three-layer material without `mask_ao` 31.1 s, with the AO stain 35.7 s (and 50.1 s when the AO still fed the height).
  Keep `mask_ao` at 6 to 8 samples and a small `distance_m`.
- Shaders do not see vertex groups. Use `set_float_attribute` + `mask_attribute`, or
  `set_color_attribute` + `mask_vertex_color`.
- `detiled_layer` samples the set twice (second lookup 1.31x larger and turned 180 degrees) and mixes the
  two through a noise mask along the relief, plus an optional large-scale brightness drift
  (`macro_value`). It removes the wallpaper look of a 1.5 m scan on a 7 m wall but not every repeat:
  identical features can still be found. Real variety comes from layering a second set on top.
  Use `second_rotation_deg=73` or similar only for isotropic sets (dirt); 180 keeps drips and courses upright.

### 2.5 Build a bevelled box or board

```python
boards = []
for i in range(5):
    b = hs.make_board("board%d" % i, length=2.2, width=0.15, thickness=0.025, defects=1.0, seed=10 + i)
    b.location = (-1.4 + 0.17 * i, 0.25, 0.02)             # origin = middle of the board's -X end
    b.rotation_euler = (0.0, math.radians(-76 + 1.5 * math.sin(i * 2.1)), math.radians(90))  # leaning on the wall
    b.data.materials.append(post_wood)
    boards.append(b)
post = hs.make_box("post", (2.3, 0.12, 0.12), anchor=(-1, 0, 0), bevel=0.006, max_edge_m=0.2, warp=0.004, seed=2)
post.location = (1.6, 0.6, 0.0)                            # built along X like a board, then stood up:
post.rotation_euler = (0.0, math.radians(-90), 0.0)        # the grain of post_wood follows local X
post.data.materials.append(post_wood)
```

```python
make_box(name, size=(1.0, 1.0, 1.0), anchor=(0, 0, 0), bevel=0.004, bevel_segments=2, max_edge_m=None,
         jitter=0.0, warp=0.0, warp_scale_m=0.6, seed=0, uv=True, smooth_angle_deg=60.0, collection=None)
make_board(name, length, width, thickness, bevel=0.003, bow=0.0, crook=0.0, twist_deg=0.0, defects=0.0,
           jitter=0.0008, seed=0, anchor=(-1, 0, 0), collection=None)
make_ground(name="ground", size=(40.0, 40.0), cell_m=0.5, height_fn=None, collection=None)
object_from_bmesh(name, bm, collection=None, smooth_angle_deg=None)     # your own bmesh -> object
shade_smooth_by_angle(obj, angle_deg=35.0, weighted=False)
box_unwrap(obj, uv_name="UVMap")                                        # UVs in metres
apply_modifiers(obj, keep_adaptive_subdivision=True)                    # headless, no operator
apply_transform(obj, location=True, rotation=True, scale=True)
join_objects(objects, name=None)
instance_object(obj, name=None, location=(0, 0, 0), rotation_deg=(0, 0, 0), scale=(1, 1, 1), collection=None)
instance_collection(collection, name=None, location=(0, 0, 0), rotation_deg=(0, 0, 0), scale=(1, 1, 1),
                    parent_collection=None)
get_collection(name, parent=None, scene=None)
link_object(obj, collection=None, scene=None)
hide_collection(collection, scene=None, hide=True)
set_color_attribute(obj, name="Col", value=(1.0, 1.0, 1.0, 1.0), domain="POINT")
set_float_attribute(obj, name, value=1.0, domain="POINT")
set_vertex_weights(obj, group_name, value=1.0)
world_bounds(objects)                                                   # -> (min Vector, max Vector)
```

- `anchor` is where the origin sits on the box, -1/0/+1 per axis: `(0, 0, -1)` bottom centre,
  `(-1, 0, 0)` middle of the -X end (a board that starts at its origin), `(-1, -1, -1)` minimum corner.
- `bevel` is in metres, clamped to 45 % of the thinnest side: 2-6 mm sawn timber, 10-30 mm plastered
  masonry. `bevel=0` gives the razor edge the owner rejected.
- `warp` (smooth low-frequency bend, metres) and `jitter` (per-vertex roughness) need `max_edge_m` to have
  vertices to move. `make_board(defects=1.0)` picks seeded bow, crook and twist of old air-dried timber
  (up to about 6 mm bow and 2.5 degrees twist per metre).
- Bevelled boxes get face-area-weighted normals: the flats stay flat and the whole normal turn happens
  in the bevel, which is what makes an edge catch a highlight. Call
  `shade_smooth_by_angle(obj, 60, weighted=True)` again after you edit such a mesh.
- The attribute setters take a constant or a function `f(position, normal)` of the local vertex
  position and normal, e.g. `hs.set_color_attribute(o, "Col", lambda p, n: (p.z, 0, 0, 1))`.
- `apply_modifiers` evaluates through the depsgraph with viewport settings (a Subdivision modifier uses
  `levels`, not `render_levels`); adaptive-subdivision modifiers are kept on the stack.
- `instance_object` shares the mesh (Cycles stores it once) and still gets its own per-object random.
  `instance_collection` places a whole collection as one empty; hide the source with `hide_collection`.

### 2.6 Scatter grass (or stones) on a surface

```python
grass = hs.import_model("ground_cover.grass_clumps_tall", collection="src_grass", variant="dry", translucency=0.4)
hs.hide_collection(bpy.data.collections["src_grass"])     # sources are not rendered themselves
hs.set_vertex_weights(ground, "grass", lambda p, n: min(1.0, max(0.0, (math.hypot(p.x, p.y + 1.0) - 1.5) / 3.0))
                      + (1.0 if 0.6 < p.y < 0.9 and abs(p.x) < 2.2 else 0.0))   # none in the yard, a strip along the wall
tufts = hs.scatter_on_surface(ground, bpy.data.collections["src_grass"], density=12.0, density_attribute="grass",
                              seed=1, scale=(1.0, 2.2), tilt_deg=6.0, sink_m=0.01, name="grass")
print("grass instances:", hs.count_instances(tufts))        # 42895
```

```python
scatter_on_surface(surface, instances, density=10.0, density_attribute=None, seed=0, scale=(0.8, 1.2),
                   yaw_deg=360.0, tilt_deg=5.0, align_to_normal=0.0, min_distance=0.0, sink_m=0.0,
                   name="scatter", collection=None)          # -> the scatter host object
count_instances(obj)
set_modifier_input(modifier, name, value)                    # change a scatter afterwards
scatter_python(surface, sources, count, weight_fn=None, seed=0, scale=(0.8, 1.2), yaw_deg=360.0,
               tilt_deg=5.0, align_to_normal=0.0, sink_m=0.0, name="scatter", collection=None)
```

- Geometry Nodes built from Python work headless. The scatter is its own object that reads the surface
  through an Object Info node, so the surface keeps adaptive subdivision last on its own stack.
- `instances` is a Collection (one direct child object is picked at random per point), one object, or a
  list. Poly Haven grass and rock sets lay their pieces out in a row with every object's origin at its
  own base (checked), so they scatter correctly as imported.
- `density` is instances per m2 where the density attribute is 1. `density_attribute` is the name of a
  vertex group (`set_vertex_weights`) or float attribute on the surface; its resolution is the surface
  mesh (`make_ground(cell_m=...)`).
- `min_distance > 0` switches to Poisson-disk sampling (stones that must not overlap; measured minimum
  pair distance 0.601 m for 0.6 asked). `align_to_normal=1` stands instances along the surface normal
  (stones), 0 keeps them upright (plants).
- Points are placed on the surface *before* render-time displacement: give plants a `sink_m` of about the
  displacement amplitude or they float.
- Change a scatter later with `hs.set_modifier_input(tufts.modifiers[0], "Density", 20.0)`. Input names:
  Surface, Instances, Density, Density Attribute, Use Attribute, Min Distance, Seed, Scale Min, Scale Max,
  Yaw, Tilt, Align To Normal, Sink.
- `scatter_python` is the fallback without Geometry Nodes: ordinary linked duplicates you can move by
  hand. Use it for a few dozen hero stones, not for grass.
- Instances are cheap. The recipe frame with its 42 895 tufts (plus the layered displaced wall and the
  displaced ground) renders in 98 s with a 2.0 GB peak at 960 x 540 preview; 4 427 tufts and 421
  rocks on a displaced ground with depth of field in 35.9 s and 1.25 GB (section 6).

### 2.7 Import a model

```python
drum = hs.import_model("Barrel_01", collection="props", variant="oxide_grey", name="drum_a")
root = next(o for o in drum if o.parent is None)
root.location = (1.0, 0.25, 0.0)
root.rotation_euler = (0.0, 0.0, math.radians(35))
```

```python
import_model(role_or_id, collection=None, name=None, variant=None, translucency=0.0)   # -> [objects]
model_entry(role_or_id)          # -> (manifest entry, cache root)
model_file(role_or_id)           # -> path of the pinned .gltf
cutout_materials(objects)        # materials with a linked Alpha (leaf / grass / twig cards)
add_leaf_translucency(objects, amount=0.4, tint=(1.0, 1.0, 0.85))
```

- `import_model` goes through `verify_assets.import_model`, never a bare `bpy.ops.import_scene.gltf`.
  The glTF package's base-colour textures are jpg without alpha; the cut-out ships as a separate file.
  A bare import renders every grass blade and leaf as an opaque card (see
  `assets_grass_import.png`: left bare import, middle `import_model`, right `variant="dry",
  translucency=0.45`).
- `variant` is a key of the entry's `"variants"` (`"dry"` for the grass sets, `"oxide_grey"` for
  Barrel_01 ...). Unknown: `KeyError: "grass_medium_01 has no variant 'purple' (has: dry)"`, raised before
  anything is imported.
- `translucency` (0.3-0.5 for grass and leaves) mixes a Translucent BSDF into the cut-out materials.
  Without it backlit foliage is nearly black.
- Models arrive in metres, Z up, origin at the base, deselected. Import once into a source collection,
  hide it, then place copies with `instance_collection` / `instance_object` / `scatter_on_surface`: a
  second `import_model` of the same asset duplicates its meshes (the tree is 1.07 M triangles).
- A model that is not in the manifest but lies in a cache root as `models/<id>/*.gltf` imports too; its
  `textures/*_alpha_*` / `*_opacity_*` files are found by name. It has no variants.

### 2.8 Add a camera

```python
cam = hs.add_camera(scene, location=(-3.4, -4.6, 1.5), target=(0.1, 0.8, 1.1), focal_mm=35.0, fstop=8.0)
```

```python
add_camera(scene=None, location=(6.0, -9.0, 1.7), target=(0.0, 0.0, 1.3), focal_mm=35.0, sensor_mm=36.0,
           fstop=None, focus_distance=None, name="Camera", make_active=True, clip=(0.05, 5000.0),
           shift=(0.0, 0.0), collection=None)
look_at(obj, target, roll_deg=0.0)
```

`fstop=None` means everything sharp; with an f-stop the focus is on `target` unless `focus_distance`
(metres) is given. `shift=(0, 0.1)` keeps verticals vertical while looking up. The hero camera S1 of the
art bible is `add_camera(scene, (-13.5, -15.0, 2.10), (0, 0, 2.63), focal_mm=50, fstop=8, focus_distance=16)`;
it belongs to `layout.py`, do not re-invent it.

### 2.9 Render a preview

```python
hs.setup_post(scene)                                       # faint bloom, 0.15-stop vignette, fine grain
stats = hs.render(scene, "/tmp/.../preview.png")
print(stats["seconds"], stats["peak_memory_mb"])
```

or, to look at one thing you built without setting up anything:

```python
res = hs.lookdev_stage(planks, out_dir="/tmp/.../lookdev", name="deck_boards", resolution=(640, 480))
# -> res["images"] {"three_quarter": path, "front": path, "detail": path}, res["sheet"] contact sheet
```

```python
render(scene=None, path=None, camera=None, exr_path=None, bit_depth=8, quiet=True)
       # -> {path, exr_path, seconds, peak_memory_mb, resolution, samples, threads}
setup_post(scene=None, bloom=0.04, bloom_threshold=1.5, bloom_size=0.35, vignette=0.1, grain=0.025,
           distortion=0.0, dispersion=0.0, sharpen=0.0, seed=0)
clear_post(scene=None)
lookdev_stage(objects=None, out_dir=None, name="lookdev", hdri="late_afternoon_clear", sun_azimuth_deg=-60.0,
              ground="neutral", quality="preview", resolution=(960, 720),
              views=("three_quarter", "front", "detail"), turntable=0, post=True, scene=None,
              render_views=True, keep_stage=True, hdri_res="2k", exposure=None, sun_elevation_deg=28.0)
contact_sheet(paths, out_path, columns=3, gap_px=6, background=(0.1, 0.1, 0.1))
save_blend(path, compress=True)
```

- `render` writes an sRGB PNG with the view transform applied (8 or 16 bit) and, with `exr_path`, the
  same frame as a scene-linear half-float EXR for regrading without re-rendering. It returns what the
  frame cost.
- `lookdev_stage` adds an 18 % grey ground under the subject, the project HDRI with the project sun, AgX
  at the project grade (`exposure_ev + EXPOSURE_BIAS_EV`, 5600 K), three cameras fitted to the subject's
  bounds, renders one PNG per view plus a contact sheet, and returns the paths (four displaced planks
  at 640 x 480: 8 to 14 s per view). Build the subject as it stands in the scene (front towards -Y): the three-quarter view then
  looks from the hero camera's side with the sun raking from camera-right. `turntable=6` adds views on a
  circle; `keep_stage=False` removes the stage again; `render_views=False` only builds it.
- Post happens in scene-linear before the view transform. The defaults obey the art bible (vignette at
  most 0.15 stop, bloom only on glints: `bloom_threshold=1.5` keeps sunlit plaster from hazing).
  `distortion`, `dispersion` and `sharpen` are off by default; lens distortion costs a resample and
  is off unless asked for.
- `save_blend` stores texture paths relative to the .blend (`//../..`), so the file opens in the Blender
  UI as long as it keeps its position relative to the cache.

### 2.10 Render a final

```python
hs.setup_cycles(scene, "final", resolution=(1920, 1080))
stats = hs.render(scene, "/path/final.png", exr_path="/path/final.exr", bit_depth=16)
```

Nothing else changes: the scene, materials and dicing are the same as in the preview. Use `"hero"` only
for the one frame that matters. Timings and what to expect are in section 6.

---

## 3. Reference tables

### 3.1 Quality presets (`hs.QUALITY_PRESETS`)

| Preset | Max samples | Adaptive threshold | Min samples | Denoise (OIDN) | Bounces total / diffuse / glossy / transmission / transparent |
|---|---|---|---|---|---|
| `draft` | 24 | 0.1 | 8 | FAST quality, FAST prefilter | 6 / 3 / 3 / 4 / 12 |
| `preview` | 64 | 0.05 | 16 | HIGH, ACCURATE | 8 / 4 / 4 / 6 / 16 |
| `final` | 256 | 0.015 | 32 | HIGH, ACCURATE | 10 / 5 / 4 / 8 / 24 |
| `hero` | 512 | 0.008 | 64 | HIGH, ACCURATE | 12 / 6 / 6 / 8 / 32 |

Always on: adaptive sampling, OpenImageDenoise with albedo + normal guides, light tree, indirect clamp
10 (direct light is never clamped), caustics off, Blackman-Harris 1.5 px filter, CPU compositor.
`samples=` overrides the maximum; a dict with the same keys can be passed instead of a preset name.
Transparent bounces are higher than the art bible's 12 on purpose: stacked grass and leaf cards go black
when the path runs out of transparent bounces.

### 3.2 Environment variables

| Variable | Meaning | Default |
|---|---|---|
| `HOMESTEAD_THREADS` | CPU threads per render | 2 |
| `HOMESTEAD_TEXTURE_RES` | `2k`, `4k` ... or `best` | `best` (4k where fetched, else 2k) |
| `HOMESTEAD_CACHE` | extra cache roots, `:` separated, searched before the repo cache | none |

### 3.3 Asset lookup

```python
find_asset(role_or_id, kind=None, manifest=None)    # -> (kind, role, entry); kind in textures/hdris/models
iter_assets(manifest=None, alternates=True)         # yields (kind, role, entry); alternates as "<role>~alt"
texture_set(role_or_id, res=None)                   # files of a PBR set, tolerant of Poly Haven names
hdri_file(role_or_id, res=None)                     # path of the .exr / .hdr
add_cache_root(path)                                # search this directory first
cache_roots()                                       # directories in search order
load_manifest(path=None, reload=False)              # assets.json as a dict (cached)
model_entry(role_or_id); model_file(role_or_id)     # see 2.7
```

Cache layout `{textures,hdris,models}/<id>/`; texture files `<id>_<map>_<res>.<ext>` with map tokens
`diff`/`col`, `nor_gl`, `nor_dx`, `rough`, `disp`/`height`, `ao`, `arm`, `metal`, `mask`. Float maps
(normal, displacement) prefer `.exr`, colour-like maps `.jpg`. A set dropped into a cache directory by
hand resolves without a manifest entry (2 m tile, 10 mm displacement assumed). The repo cache holds
HDRIs at 4k only, so `res="2k"` silently uses the 4k file.

### 3.4 Node-graph helper

`hs.Graph(tree)` builds shader, world, compositor and geometry trees tersely: `g.node(type, **props)`,
`g.link(out, in)`, `g.set(input, value_or_socket)`, `g.math(op, a, b)`, `g.vmath(op, a, b, scale=)`,
`g.mix(factor, a, b, "RGBA"|"FLOAT"|"VECTOR", blend=)`, `g.map_range(...)`, `g.separate_xyz(v)`,
`g.combine_xyz(x, y, z)`, `g.group(tree, **inputs)`, `g.value(v)`. `hs.new_group(name, tree_type, inputs,
outputs)` makes a node group with an interface; `hs.socket(sockets, key)` finds a socket by identifier,
then by name. Use these when a helper does not cover what you need; the mask helpers are ten lines each
and good templates.

### 3.5 Small helpers

```python
direction_from_angles(azimuth_deg, elevation_deg)   # -> unit Vector towards that direction
angles_from_direction(direction)                    # -> (azimuth_deg, elevation_deg)
analyse_hdri(path, clamp=50.0)                      # sun direction, irradiance, exposure_ev of an HDRI (numpy, about 1 s)
hdri_rotation_for_azimuth(sun_azimuth_unrotated_deg, wanted_azimuth_deg)
set_resolution(scene=None, width=1920, height=1080, percentage=100)
thread_count()                                      # $HOMESTEAD_THREADS or 2
peak_memory_mb()                                    # peak resident memory of this process, MiB
quiet_output(stderr=False)                          # context manager: silences C++ output at the file descriptors
load_image(path, colorspace="sRGB")                 # reuses the datablock when the file is already loaded
new_group(name, tree_type, inputs=(), outputs=())
socket(sockets, key)
make_projection(g, projection="box", space="world", tile_m=(2.0, 2.0), rotation_deg=0.0, random_offset=0.0,
                random_rotation_deg=0.0, random_flip=False, per_island=False, seed=0.0, blend=0.0, uv_map="UVMap")
sample_map(g, proj, path, colorspace="Non-Color", label=None)             # image through a projection -> colour socket
sample_normal(g, proj, path, strength=1.0, displaced=False, label=None)   # normal map -> world-space normal socket
```

`make_projection` + `sample_map` are what `pbr_layer` is made of: use them to project a single image
(a mask painted elsewhere, a decal) with the same box / UV logic and the same per-object randomness.

---

## 4. What works and what does not

Works (each exercised by a test, images looked at):

- Cycles CPU with fixed thread count, adaptive sampling, OpenImageDenoise (the only denoiser in this
  build) with albedo + normal prefiltering, path guiding (Open PGL is compiled in), persistent data.
- AgX (with its looks), Filmic, Khronos PBR Neutral and Standard view transforms rendered side by side
  (`views_sheet.png`); exposure, white balance; PNG 8/16 bit sRGB and half-float EXR output. On the test
  frame Standard clips 2.2 % of the pixels, AgX, Filmic and Khronos none. ACES 1.3 / 2.0 are offered by
  this build but were not rendered.
- HDRI world with rotation and strength, the sun split into an aligned lamp, a separate camera-visible
  background strength; physical sky (multiple and single scattering).
- Principled materials from Poly Haven sets by role: world/object box projection (hard and blended),
  metre UVs, per-object and per-island offset / rotation / flip / tint, bump and true displacement with
  manifest-calibrated heights, channel-wise layering with height blending, the mask helpers (with the
  one exception below), the baked edge mask, de-tiling.
- Normal-map reconstruction for box projection checked numerically against a Bump node on all six faces,
  for rotated objects and rotated textures (`t20_normals.py`: tilt directions agree with a cosine of
  0.70 to 0.87 in all ten cases; a flipped axis would score 0 or below).
- Adaptive subdivision by object-space edge length and by pixel size, without any experimental
  feature set.
- Bevelled boxes/boards with weighted normals, headless modifier apply, transform apply, join,
  smooth-by-angle, colour / float attributes, vertex groups, collections, linked and collection instances.
- Geometry-Nodes scatter built from Python with density by vertex group or attribute, Poisson spacing,
  alignment to the normal; the Python fallback.
- glTF import with cut-out alpha, texture variants and leaf translucency.
- Compositor post (bloom, vignette, grain, lens distortion / dispersion, sharpen) through the 5.3
  `compositor_effects` API on the CPU.
- `save_blend` with relative texture paths; the look-dev stage with three cameras, turntable and sheet.

Does not work, or is not worth it:

- **No GPU, no EEVEE, no viewport.** `scene.render.engine` only offers `BLENDER_EEVEE`,
  `BLENDER_WORKBENCH`, `CYCLES`, and the first two need a GPU context. Everything is Cycles on the CPU.
- **Only OpenImageDenoise.** `scene.cycles.denoiser = "OPTIX"` raises
  `TypeError: ... enum "OPTIX" not found in ('OPENIMAGEDENOISE')`.
- **Path guiding does not pay here.** Dark room seen through a door and a window at 640 x 360, 64
  samples, denoised: 18.6 s with guiding against 12.9 s without, and the same error against a
  1024-sample reference (RMSE 0.0046 both). Leave `guiding=False`. The `draft` preset's lower bounce
  counts do show in the interior (RMSE 0.0062).
- **Persistent data buys little.** Second and third camera of the same scene: about 10 s instead of
  12 s per 480 x 270 frame (it saves scene sync and re-dicing, not sampling), for 120 MB more memory.
  `lookdev_stage` turns it on; elsewhere it is off.
- **Interiors are black at exterior exposure.** A room lit only through its door and window renders
  as a void next to a sunlit wall (correct, and what a camera does). The art bible wants the doorway at
  #1c120c, not #000000: it needs bright things inside that catch the sun patch, or a weak fill, placed
  by the lighting artist. More bounces do not fix it.
- **`mask_pointiness` on an adaptively subdivided object** (so on everything with true displacement):
  the mask is 1 nearly everywhere (2.4). This cost the first version of the layering recipe its render
  coat; the recipe now uses `bake_edge_mask`. On other meshes it works but is per vertex: nothing to
  find without bevels and loops.
- **The metered exposure is not the grade**: it lands 1 to 1.5 stops under the art bible's patches (2.1).
- **De-tiling is partial** (2.4). **Legacy sky models** have no sun (2.1).
- **Plank-floor scans on single boards** put joints where they do not belong (2.2).
- **`ground.dirt_red` is a damp-mud scan**: glossy at grazing angles until `roughness_offset=0.15`.
- **Micro-polygons of 1.5 mm and below on a wall** do not fit the machine (section 6).
- **4-thread timings were not measured**, see section 6. The `hero` preset was never timed.
- Not tried: OSL (`scene.cycles.shading_system` is a boolean and `_cycles.with_osl` is True, but nothing
  here needs it), volumes (the art bible forbids a scene-wide volume), motion blur, light portals.

---

## 5. Blender 5.3 API gotchas

Names from 3.x / 4.x that are gone or moved, with what this build says and what to use. All probed with
`t70_gotchas.py`.

| You write (old habit) | Blender 5.3.1 answers | Use instead |
|---|---|---|
| `scene.cycles.feature_set = "EXPERIMENTAL"` | `AttributeError: 'CyclesRenderSettings' object has no attribute 'feature_set'` | nothing: adaptive subdivision needs no feature set |
| `mat.cycles.displacement_method` | `AttributeError: 'CyclesMaterialSettings' object has no attribute 'displacement_method'` | `mat.displacement_method` in `'BUMP'`, `'DISPLACEMENT'`, `'BOTH'` |
| `obj.cycles.use_adaptive_subdivision` | `AttributeError: 'CyclesObjectSettings' object has no attribute 'use_adaptive_subdivision'` | on the Subdivision modifier: `use_adaptive_subdivision`, `adaptive_space` (`'PIXEL'`/`'OBJECT'`), `adaptive_pixel_size`, `adaptive_object_edge_length`; modifier last in the stack |
| `scene.render.engine = "BLENDER_EEVEE_NEXT"` | `TypeError: ... enum "BLENDER_EEVEE_NEXT" not found in ('BLENDER_EEVEE', 'BLENDER_WORKBENCH', 'CYCLES')` | `"CYCLES"` |
| `scene.cycles.shading_system = "OSL"` | `TypeError: ... shading_system expected True/False or 0/1, not str` | a boolean |
| `mat.use_nodes = True` | works, with `DeprecationWarning: 'Material.use_nodes' is expected to be removed in Blender 6.0` | nothing: a new material already has a node tree (Principled BSDF + Material Output); same for worlds (Background + World Output) |
| `nodes.new("ShaderNodeSeparateRGB")` | `RuntimeError: Error: Node type ShaderNodeSeparateRGB undefined` | `ShaderNodeSeparateColor` (`mode="RGB"`) |
| `nodes.new("ShaderNodeTexMusgrave")` | `RuntimeError: Error: Node type ShaderNodeTexMusgrave undefined` | `ShaderNodeTexNoise` |
| `bsdf.inputs["Specular"]`, `["Emission"]`, `["Subsurface"]`, `["Transmission"]` | `KeyError: 'bpy_prop_collection[key]: key "Specular" not found'` | `"Specular IOR Level"`, `"Emission Color"` + `"Emission Strength"`, `"Subsurface Weight"`, `"Transmission Weight"`, `"Coat Weight"`, `"Sheen Weight"` |
| `sky.sky_type = "NISHITA"` | `TypeError: ... enum "NISHITA" not found in ('SINGLE_SCATTERING', 'MULTIPLE_SCATTERING', 'PREETHAM', 'HOSEK_WILKIE')` | `"MULTIPLE_SCATTERING"` (default) or `"SINGLE_SCATTERING"` |
| `sky.dust_density` | `AttributeError: 'ShaderNodeTexSky' object has no attribute 'dust_density'` | `sky.aerosol_density` |
| `mesh.use_auto_smooth`, `mesh.auto_smooth_angle`, `mesh.calc_normals()` | `AttributeError: 'Mesh' object has no attribute 'use_auto_smooth'` (and likewise) | `mesh.shade_smooth()` then `mesh.set_sharp_from_angle(angle=radians)`; `hs.shade_smooth_by_angle` |
| `tree.inputs.new(...)` on a node group | `AttributeError: 'GeometryNodeTree' object has no attribute 'inputs'` | `tree.interface.new_socket(name, in_out="INPUT", socket_type="NodeSocketFloat")`; `hs.new_group` |
| `modifier["Socket_2"] = 4.0` on a Geometry Nodes modifier | `AttributeError: bpy_struct: no __getitem__ support for this type` | `modifier.properties.inputs.Socket_2.value = 4.0`; `hs.set_modifier_input(mod, "Density", 4.0)` |
| `scene.node_tree` | `AttributeError: 'Scene' object has no attribute 'node_tree'` | a `CompositorNodeTree` node group attached with `effect = scene.compositor_effects.new(name=...)`, `effect.node_group = tree`, `effect.enable_for_render = True` (`scene.compositing_node_group` still works but warns it goes in 6.0) |
| `nodes.new("CompositorNodeComposite")` | `RuntimeError: Error: Node type CompositorNodeComposite undefined` | the group's own output socket (`NodeGroupOutput`) is the result |
| `nodes.new("CompositorNodeMath")`, `"CompositorNodeMixRGB"` | `RuntimeError: Error: Node type CompositorNodeMath undefined` | `ShaderNodeMath`, `ShaderNodeMix`, `ShaderNodeVectorMath` work inside compositor trees |
| `glare.glare_type = "BLOOM"` | `AttributeError: 'CompositorNodeGlare' object has no attribute 'glare_type'` | node options are input sockets: `glare.inputs["Type"].default_value = "Bloom"` (menu values are title case: `'Bloom', 'Ghosts', 'Streaks', 'Fog Glow', 'Simple Star', 'Sun Beams', 'Kernel'`; `"BLOOM"` raises `enum "BLOOM" not found`) |
| `blur.size_x = 2` | `AttributeError: 'CompositorNodeBlur' object has no attribute 'size_x'` | `blur.inputs["Size"].default_value = (2.0, 2.0)` |
| `bpy.ops.object.modifier_apply(modifier="x")` | `RuntimeError: Operator bpy.ops.object.modifier_apply.poll() failed, context is incorrect` | wrap in `with bpy.context.temp_override(object=o, active_object=o, selected_objects=[o]):`, or `hs.apply_modifiers(o)` (no operator at all) |
| `image_settings.file_format = "FFMPEG"` | `TypeError: ... enum "FFMPEG" not found in ('AVIF', 'JPEG', 'OPEN_EXR', 'PNG', ...)` | set `image_settings.media_type` (`'IMAGE'`, `'MULTI_LAYER_IMAGE'`, `'VIDEO'`) first; the format list depends on it |
| `vs.look = "Medium High Contrast"` while the view is AgX | `TypeError: ... enum ... not found in ('None', 'AgX - Punchy', ..., 'AgX - Medium High Contrast', ...)` | AgX looks are prefixed `"AgX - "`, Filmic / Standard / Khronos looks are not; `hs.setup_color` falls back for you |

Things that do not raise but bite:

- **Socket names repeat.** A Mix node has three sockets called "A" (`A_Float`, `A_Vector`, `A_Color`);
  `mix.inputs["A"]` returns the one that is enabled for the current `data_type`, so set `data_type`
  first or look sockets up by identifier (`hs.socket(node.inputs, "A_Color")`). Vector Math has three
  "Vector" inputs of which the unused ones are merely disabled. Noise and Attribute nodes call their
  float output "Factor" with identifier `Fac` (both spellings resolve).
- **Enum lists of colour management are dynamic.** `bl_rna.properties["view_transform"].enum_items` is
  just `['NONE']`. To see the real choices, assign a wrong value and read the error. View transforms:
  `'Standard', 'ACES 1.3', 'ACES 2.0', 'Khronos PBR Neutral', 'AgX', 'Filmic', 'Filmic Log',
  'False Color', 'Raw'`. A new scene starts at AgX with look `None`.
- **The compositor defaults to the GPU** (`scene.render.compositor_device == 'GPU'`). In this GPU-less
  build that still renders, and gives the same picture as `'CPU'` (frame mean 0.2983 against 0.2982, same
  vignette), so it falls back silently. `setup_cycles` and `setup_post` set `'CPU'` anyway so that
  nothing depends on the fallback.
- **Geometry > Pointiness is garbage on a mesh with an adaptive Subdivision modifier** (2.4): no error,
  just a mask that is 1 over most of the surface.
- **`scene.cycles.device = "GPU"` is accepted silently** although there is no device; leave it at CPU.
- **Texture size cap is a Simplify setting**: `cycles.texture_limit_render` does nothing unless
  `render.use_simplify` is on (`setup_cycles(texture_limit=2048)` does both).
- **Environment Texture orientation** (measured with pole-shadow renders): the image centre faces +X,
  u = 0.75 faces -Y; a Mapping node rotated about Z by +r turns the sky by -r. Sky Texture
  `sun_rotation = radians(90 - azimuth)`.
- **The sun in the primary HDRI peaks at radiance 242 000.** `setup_world_hdri` leaves world sampling
  on `AUTOMATIC` (importance map), which copes; splitting the sun into a lamp takes the peak out of the
  environment altogether.
- **Normal Map node** has two new options: `base` (`'ORIGINAL'` applies the map relative to the
  undisplaced surface, for use with true displacement; `'DISPLACED'` is the old behaviour) and
  `convention` (`'OPENGL'` / `'DIRECTX'`). Poly Haven `nor_gl` maps are OpenGL.
- **Principled BSDF** gained `Thin Wall` and `Diffuse Roughness` inputs; nothing here uses them.
- **Custom normals** written with `mesh.normals_split_custom_set` are stored as the `custom_normal`
  corner attribute and survive `join_objects`; editing the mesh afterwards invalidates them.
- **The glTF importer prints one line per node** and ignores its log-level option; `hs.import_model`
  silences it with `hs.quiet_output(stderr=True)`, which redirects the file descriptors (Cycles and the
  importers write from C++, `contextlib.redirect_stdout` does not catch them).
- **Operators without a window**: `bpy.ops.object.select_all` returns `{'CANCELLED'}` without an error.
  `object.join`, `object.modifier_apply` and `object.shade_smooth_by_angle` work under
  `temp_override`; `mesh.primitive_*_add`, `object.mode_set`, `wm.save_as_mainfile`,
  `import_scene.gltf` and `render.render` work as they are. Prefer bmesh and data API over operators.
- **Shaders cannot read vertex groups**; Geometry Nodes can (as a named float attribute).
- **Sun lamp strength is irradiance in W/m2**; a white card facing a sun of strength S has radiance
  S / pi. `light.angle` is the angular diameter in radians.

---

## 6. Timings, memory, recommended settings

Benchmark scene (`t40_bench.py`): a 6 x 2.5 x 0.3 m bevelled wall with the 2k `rough_plaster_broken`
set, true displacement (`"both"`, 2x relief, 5 mm micro-polygons, about 2.8 M triangles), an 80 x 80 m
ground with 2k `red_dirt_mud_01` displaced at 2 px, the 4k HDRI with its sun as a lamp, default post.
One render per process; time is wall clock for the whole `render()` call (sync, dicing, BVH, sampling,
denoise, compositing, PNG). Memory is the peak resident size of the process in binary gigabytes
(MiB / 1024, the unit in which the machine has 15).

All on 2 threads, 960 x 540 unless noted (`out/bench.jsonl`, one line per run):

| Run (tag) | What differs from the `preview` run | Time | Peak memory |
|---|---|---|---|
| `draft_t2` | preset `draft`: 24 samples at most, noise threshold 0.1 | 23.5 s | 1.65 GB |
| `preview_t2_rerun` | preset `preview`: 64 samples at most, threshold 0.05, post on | 40.5 s | 1.65 GB |
| `preview_t2` | the same while another agent was rendering | 45.5 s | 1.65 GB |
| `mode_both_nopost` | no compositor post | 42.7 s | 1.64 GB |
| `mode_bump` | wall and ground bump-mapped instead of displaced | 22.4 s | 0.89 GB |
| `proj_soft` | blended box projection (`blend=0.2`), no post | 47.2 s | 1.64 GB |
| `proj_uv` | UV projection (loads the normal maps as well), no post | 41.1 s | 2.15 GB |
| `tex_4k` | 4k instead of 2k maps, no post | 50.7 s | 1.88 GB |
| `final_t2` | preset `final` at 1920 x 1080: 256 samples at most, threshold 0.015 | 598.5 s (10 min) | 3.26 GB |
| `preview_t4` | `HOMESTEAD_THREADS=4` | 40.9 s, **not valid** | 1.66 GB |

- True displacement of the wall and the ground doubles the frame (22 s to about 41 s) and the memory
  (0.9 to 1.6 GB).
- Post costs nothing measurable: 40.5 s with it, 42.7 s without; repeated runs differ by about 2 s.
- Blended box projection: +10 %. 4k maps for the two sets: +8 s and +0.25 GB.
- `final` is 14.8 times `preview` (four times the pixels, up to four times the samples in each).
- **4 threads were not measured.** The one run on record (`preview_t4`) had only 2.03 cores busy because
  the machine was shared at that moment, and every later run was held to 2 threads by the brief. Do not
  read a speed-up out of it.

Micro-polygon size of the displaced wall (35 m2 of surface, 2x relief), 960 x 540, 16 fixed samples,
ground bump-mapped, so the differences are dicing, displacement and BVH only:

| `edge_length_m` | Micro-triangles (2 x area / edge^2) | Time | Peak memory |
|---|---|---|---|
| 20 mm | 0.2 M | 14.3 s | 0.91 GB |
| 10 mm | 0.7 M | 14.1 s | 1.00 GB |
| 5 mm | 2.8 M | 17.2 s | 1.37 GB |
| 3 mm | 7.8 M | 19.3 s | 2.19 GB |
| 2 mm | 18 M | 22.6 s | 3.45 GB |
| 1.5 mm | 31 M | 35.1 s | 6.23 GB |
| 1 mm | 70 M | stopped by hand after 35 s | 10.6 GB and growing by 250 MB/s |

Memory is the limit, not time: the peak is about **0.9 GB + 0.17 GB per million micro-triangles**. The
machine has 15 GB for two agents; stay under 6 GB per render, i.e. about 30 million micro-triangles in
the whole scene: 375 m2 of surface at 5 mm, 135 m2 at 3 mm, 60 m2 at 2 mm.

Screen-space dicing of the same wall (`pixel_size`), 1920 x 1080, 16 fixed samples:

| `pixel_size` | Time | Peak memory |
|---|---|---|
| 2 px | 49.5 s | 1.27 GB |
| 1 px | 54.5 s | 1.62 GB |
| 0.5 px | 58.4 s | 2.82 GB |

Pixel dicing is bounded by the frame instead of the object: however long the wall, a full-HD frame at
1 px asks for a few million micro-triangles (about 4 M by the memory rule above). It depends on the
camera, though: what is outside the view is diced more coarsely by design (Cycles' off-screen dicing
scale, left at its default and not tested here).

Other measured frames, all 2 threads:

| Frame | Size, preset | Time | Peak memory |
|---|---|---|---|
| Recipe scene of section 2 (`t62`): three-layer displaced wall at 6 mm with an AO stain, displaced ground at 2 px, 42 895 grass tufts with translucency, boards, post, drum | 960 x 540, `preview` | 98 s | 2.02 GB |
| Three-layer displaced wall at 8 mm with an AO stain, crate (`t21 layers`) | 960 x 540, 48 samples | 94.3 s | 1.01 GB |
| Three walls side by side: bump, displaced, displaced with UVs (`t21 modes`) | 960 x 540, 48 samples | 35.7 s | 1.00 GB |
| 4 427 grass tufts and 421 rocks on a displaced ground, depth of field (`t31`) | 960 x 540, 48 samples | 35.9 s | 1.25 GB |
| Two 7 m walls, plain tiling against `detiled_layer` (`t51`) | 1280 x 540, 48 samples | 56.1 s | 1.21 GB |
| Three grass imports side by side (`t60`) | 1200 x 420, 64 samples | 25.8 s | 1.10 GB |
| Boxes, boards, instances, two scatters (`t30`) | 960 x 540, 32 samples | 23.7 s | 0.78 GB |
| One look-dev view of four displaced planks at 3 mm (`t62`) | 640 x 480, `preview` | 8 to 14 s | - |
| Dark room through a door and a window (`t50`) | 640 x 360, 64 samples | 12.9 s (1024-sample reference: 260.8 s) | - |
| Card and pole under HDRI + sun lamp (`t10`) | 480 x 270, `preview` | about 4 s | - |

### Recommended settings

| Purpose | Settings | Expect on 2 threads |
|---|---|---|
| Building, checking placement | `setup_cycles(scene, "draft", resolution=(960, 540))`, `HOMESTEAD_TEXTURE_RES=2k`; add `dicing_rate=2` when displacement is not what you are judging | 25 s for a displaced wall and ground |
| Judging a material or a view | `"preview"`, 960 x 540 | 40 s (benchmark scene) to 2 min (recipe scene) |
| Looking at one asset | `lookdev_stage(..., resolution=(640, 480))` | 8 to 14 s per view |
| The frame | `"final"`, 1920 x 1080, `render(..., exr_path=..., bit_depth=16)` | 10 min for the benchmark scene, 3.3 GB. The recipe scene is 2.4 times the benchmark at `preview`; the same ratio puts its final near 24 min. The whole homestead was not rendered here: plan for half an hour or more per final frame |
| The one hero frame | `"hero"` (512 samples, threshold 0.008) | not timed |

- Dicing: `edge_length_m=0.005` for walls and anything within a few metres; 2 to 3 mm only for a hero
  piece close to the camera and small in area; `pixel_size=2.0` for the ground and long walls (1.0 for
  the final if the ground comes close). Never 1.5 mm or finer on a wall-sized surface.
- 2k maps unless the surface fills the frame (the two 4k sets of the benchmark cost 8 s and 0.25 GB).
- Leave adaptive sampling on, guiding off, `persistent_data` off (the look-dev stage turns it on for
  its three cameras).
- Keep `mask_ao` to the few materials that need contact dirt.
- Save the EXR with every final: the grade (exposure, white balance, look) can then change without
  rendering again. The exposure table of 2.1 was made the same way from one render (`save_render` of
  the Render Result at five exposures).

---

## 7. The tests

In `/tmp/claude-0/s/284326555021/scratchpad/homestead/pipeline_tests/` (scratch, not in the repository);
outputs in `out/`, logs in `out/logs/`. Run any of them with `HOMESTEAD_THREADS=2 python3 <file>`.

| File | What it proves |
|---|---|
| `t00`-`t05` | introspection probes: Cycles properties, node sockets, sky models, the HDRI / lamp / sky direction conventions (pole-shadow renders) |
| `t10_basic.py` | Cycles setup, colour, HDRI alone / HDRI + sun lamp / physical sky, PNG 8 and 16 bit, EXR, post |
| `t20_normals.py` | numerical check of box and UV normal-map reconstruction on six faces |
| `t21_materials.py` | bump / true displacement / UV, world continuity, per-object and per-island variation, layered wall |
| `t30_geometry.py` | boxes, boards, modifiers, join, smooth, attributes, collections, instances, both scatters, save_blend |
| `t31_scatter_lookdev.py` | Poly Haven grass and rocks scattered on a displaced ground with depth of field; look-dev stage |
| `t40_bench.py`, `run_bench.sh`, `run_rest.sh` | the benchmarks (`out/bench.jsonl`) |
| `t50_misc.py` | view transforms and looks, heavy post, persistent data, dark interior with and without guiding, attribute masks, `keep_stage=False` |
| `t51_detile.py` | `apply_transform`, `detiled_layer` against plain tiling, look-dev turntable |
| `t60_assets.py` | manifest displacement calibration in the node tree, `import_model` (alpha, variants, translucency), models outside the manifest |
| `t61_units.py` | direct checks of the small helpers (angles, lookup, HDRI analysis against `assets.json`, sun aim, node helpers) |
| `t62_recipes.py` | the recipes of section 2, verbatim, as one scene (`out/recipes_preview.png`, `out/recipes.blend`), the exposure table of 2.1, the look-dev recipe |
| `t63_claims.py` | displaced box with and without bevel (no cracks), cost of the layered material with and without `mask_ao`, compositor device GPU against CPU |
| `t64_layerdebug.py`, `t65_layerdisp.py`, `t67_pointiness.py` | why the layered wall lost its coat: masks and mixes with bump and with true displacement, Pointiness with and without adaptive subdivision (`layerdisp_sheet.png`, `pointiness_sheet.png`) |
| `t66_edgemask.py` | `bake_edge_mask`: values on a bevelled box, cavities mode, error on a wrong mode |
| `t68_ao.py` | `mask_ao` on a displaced layered wall: in the height (grit) against `mix_layers(..., blend_height=False)` (clean), the mask itself raw and after levels (`aomask_sheet.png`) |
| `t69_signatures.py` | every signature quoted in these notes equals the real one (80 of 80), every public function has a docstring, recipes 2.1 to 2.8 equal `t62_recipes.py` |
| `t70_gotchas.py` | the error messages of section 5 |

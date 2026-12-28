"""The man of the menu scene, first half: his body in its pose, with his shirt and trousers hung on it (Blender's cloth).

``dress()`` takes about two minutes; man.py keeps its result in the cache.
"""
import math

import bpy
import numpy as np

import human
from human import about, aim, spin

BUILD = {"macrodetails/caucasian-male-young": 1.0, "macrodetails/universal-male-young-maxmuscle-averageweight": 0.55,
         "macrodetails/universal-male-young-averagemuscle-averageweight": 0.45}
HEIGHT = 1.83                        # m, to the top of the head
MOVE, SETTLE = 36, 44                # frames of the simulation: from the resting pose into his, and hanging still


def fingers(plan, body, side, curls, thumb):
    """Curl a hand's four fingers (three joints each) and its thumb towards the palm, degrees; the axes are the resting hand's."""
    at = lambda name, end=1: body.bones[f"finger{name}.{side}"][end]
    across = at("5-1") - at("2-1")
    ahead = at("3-3", 2) - at("3-1")
    palm = np.cross(across, ahead)
    palm *= np.sign(palm @ (at("1-3", 2) - at("2-1")))                   # (the thumb is on the palm's side)
    sign = np.sign(np.cross(across, ahead) @ palm)
    for f, joints in zip((2, 3, 4, 5), curls):
        for j, angle in enumerate(joints):
            plan[f"finger{f}-{j + 1}.{side}"] = about(across, sign * angle)
    axis = np.cross(at("1-3", 2) - at("1-1"), palm + across)
    for j, angle in enumerate(thumb):
        plan[f"finger1-{j + 1}.{side}"] = about(axis, angle)


def pose(body):
    """He stands with his weight on the left leg, looks out over the valley to the right and holds the rifle low."""
    plan = {
        "spine05": spin((0, 0, 1), -3) + spin((1, 0, 0), -1.0), "spine03": spin((1, 0, 0), -2.0), "spine01": spin((1, 0, 0), -3.0) + spin((0, 0, 1), -2),
        "neck01": spin((0, 0, 1), -8) + spin((1, 0, 0), 2.0), "neck03": spin((0, 0, 1), -9), "head": spin((0, 0, 1), -13) + spin((1, 0, 0), -4),
        "clavicle.R": spin((0, 1, 0), 5), "clavicle.L": spin((0, 1, 0), -5),
        "upperarm01.R": aim(0.25, -0.10, -1.0, to="lowerarm01.R"), "lowerarm01.R": aim(0.09, 0.20, -1.0, to="wrist.R", twist=0.5), "wrist.R": aim(-0.02, 0.10, -1.0, twist=0.5),
        "upperarm01.L": aim(-0.25, -0.09, -1.0, to="lowerarm01.L"), "lowerarm01.L": aim(-0.05, 0.27, -1.0, to="wrist.L", twist=-0.5), "wrist.L": aim(0.05, 0.16, -1.0, twist=-0.45),
        "upperleg01.R": aim(0.17, 0.07, -1.0, to="lowerleg01.R", twist=-0.15), "lowerleg01.R": aim(0.09, -0.08, -1.0, to="foot.R"), "foot.R": aim(0.34, 0.90, -0.50),
        "upperleg01.L": aim(-0.11, 0.0, -1.0, to="lowerleg01.L", twist=0.12), "lowerleg01.L": aim(-0.05, -0.05, -1.0, to="foot.L"), "foot.L": aim(-0.28, 0.92, -0.50),
    }
    fingers(plan, body, "R", ((48, 62, 34), (54, 66, 36), (56, 68, 36), (58, 68, 36)), (12, 20, 24))
    fingers(plan, body, "L", ((14, 26, 16), (18, 30, 18), (22, 32, 18), (26, 32, 18)), (4, 10, 12))
    return plan


def islands(faces, count):
    """The connected pieces of a mesh: a number for every point."""
    label = np.arange(count)
    while True:
        low = label[faces].min(1)
        new = label.copy()
        np.minimum.at(new, faces.ravel(), np.repeat(low, faces.shape[1]))
        new = new[new]
        if (new == label).all():
            return label
        label = new


def mesh_object(name, points, faces, face_uvs=None, uvs=None):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata(np.asarray(points).tolist(), [], [[int(i) for i in f] for f in faces])
    if uvs is not None:
        mesh.uv_layers.new(name="UVMap").data.foreach_set("uv", uvs[np.asarray(face_uvs).ravel()].astype(np.float32).ravel())
    mesh.polygons.foreach_set("use_smooth", np.ones(len(faces), bool))
    mesh.update()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    return obj


def points_of(obj):
    """An object's points as it is evaluated now."""
    e = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    out = np.empty(len(e.data.vertices) * 3, np.float32)
    e.data.vertices.foreach_get("co", out)
    return out.reshape(-1, 3).astype(float)


def apply(obj, kind, **settings):
    m = obj.modifiers.new(kind, kind)
    for k, v in settings.items():
        setattr(m, k, v)
    for o in bpy.context.scene.objects:
        o.select_set(o is obj)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.modifier_apply(modifier=m.name)


def animate(obj, shapes):
    """Take the object's points through ``shapes`` over the first MOVE frames, evenly."""
    obj.shape_key_add(name="Basis")
    keys = []
    for i, p in enumerate(shapes[1:]):
        k = obj.shape_key_add(name=f"pose{i}")
        k.data.foreach_set("co", p.astype(np.float32).ravel())
        keys.append(k)
    n = len(keys)
    for i, k in enumerate(keys):
        for j in range(n + 1):                    # (one shape after the other: weights that add up to one)
            k.value = 1.0 if j == i + 1 else 0.0
            k.keyframe_insert("value", frame=2 + round(j * MOVE / n))
    def curves(a):
        if hasattr(a, "fcurves"):
            return a.fcurves
        return [c for layer in a.layers for strip in layer.strips for bag in strip.channelbags for c in bag.fcurves]
    for c in curves(obj.data.shape_keys.animation_data.action):
        for p in c.keyframe_points:
            p.interpolation = "LINEAR"


def garment(body, turns, points, weights, faces, face_uvs, uvs, name, pinned, looser, room, stiffness):
    """Hang a piece of clothing. pinned(points, normals): 0..1, how firmly each point keeps to the body.
    looser: extra cloth, as a share of its size. room: how far (m) it starts off the body's skin."""
    used = np.unique(faces)
    renumber = np.full(len(points), -1)
    renumber[used] = np.arange(len(used))
    points, weights, faces = points[used], weights[used], renumber[faces]
    obj = mesh_object(name, points, faces, face_uvs, uvs)
    # Subdivided twice; the bone weights go through the same rule.
    for bone in range(weights.shape[1]):
        if weights[:, bone].max() > 1e-4:
            g = obj.vertex_groups.new(name=str(bone))
            for v in np.nonzero(weights[:, bone] > 1e-4)[0]:
                g.add([int(v)], float(weights[v, bone]), "REPLACE")
    apply(obj, "SUBSURF", levels=2, render_levels=2)
    n = len(obj.data.vertices)
    fine = np.zeros((n, weights.shape[1]))
    ids = {g.index: int(g.name) for g in obj.vertex_groups}
    for v in obj.data.vertices:
        for g in v.groups:
            fine[v.index, ids[g.group]] = g.weight
    fine /= np.maximum(fine.sum(1, keepdims=True), 1e-9)
    obj.vertex_groups.clear()
    rest = np.empty(n * 3, np.float32)
    obj.data.vertices.foreach_get("co", rest)
    normals = np.empty(n * 3, np.float32)
    obj.data.vertices.foreach_get("normal", normals)
    rest, normals = rest.reshape(-1, 3).astype(float), normals.reshape(-1, 3).astype(float)
    hold = pinned(rest, normals)
    rest = rest + normals * (room * (1 - 0.6 * hold))[:, None]
    obj.data.vertices.foreach_set("co", rest.astype(np.float32).ravel())
    animate(obj, [body.skin(rest, fine, body.frames(turns, t)) for t in (0, 0.25, 0.5, 0.75, 1.0)])
    group = obj.vertex_groups.new(name="pin")
    for v in np.nonzero(hold > 0.01)[0]:
        group.add([int(v)], float(hold[v]), "REPLACE")
    m = obj.modifiers.new("Cloth", "CLOTH")
    s, c = m.settings, m.collision_settings
    s.quality, s.mass, s.air_damping = 8, 0.3, 2.0
    s.tension_stiffness = s.compression_stiffness = 22
    s.shear_stiffness, s.bending_stiffness, s.bending_damping = 4, stiffness, 0.4
    s.tension_damping = s.compression_damping = s.shear_damping = 8
    s.vertex_group_mass, s.pin_stiffness = "pin", 1.0
    s.shrink_min = -looser
    c.collision_quality, c.distance_min, c.use_self_collision = 3, 0.005, False
    m.point_cache.frame_start, m.point_cache.frame_end = 1, MOVE + SETTLE
    return obj


def settle(points, faces, body, body_faces, gap=0.006, rounds=2):
    """Iron out what the cloth crumpled below its own thickness and keep it ``gap`` (m) off the skin."""
    from mathutils import Vector
    from mathutils.bvhtree import BVHTree
    tree = BVHTree.FromPolygons([Vector(p) for p in body], [list(map(int, f)) for f in body_faces])
    edges = np.unique(np.sort(np.concatenate([faces[:, [k, (k + 1) % 4]] for k in range(4)]), axis=1), axis=0)
    count = np.bincount(edges.ravel(), minlength=len(points))[:, None]
    for _ in range(rounds):
        total = np.zeros_like(points)
        np.add.at(total, edges[:, 0], points[edges[:, 1]])
        np.add.at(total, edges[:, 1], points[edges[:, 0]])
        points = points + np.where(count > 2, 0.5 * (total / count - points), 0)
        for i, p in enumerate(points):
            hit, normal, _, distance = tree.find_nearest(Vector(p), 0.06)
            if hit is not None:
                d = (Vector(p) - hit).dot(normal)
                if d < gap:
                    points[i] = p + np.array(normal) * (gap - d)
    return points


def dress(log=print):
    """Returns the named pieces as (points, faces, face_uvs, uvs), and what else the kit needs: the posed bones."""
    body = human.Human(BUILD)
    size = HEIGHT / body.points[body.faces].reshape(-1, 3)[:, 2].max()
    for k in ("points", "base"):
        setattr(body, k, getattr(body, k) * size)
    body.floor *= size
    body.bones = {n: (p, h * size, t * size) for n, (p, h, t) in body.bones.items()}
    turns = body.solve(pose(body))
    final = body.frames(turns)
    scene = bpy.context.scene
    scene.frame_start, scene.frame_end = 1, MOVE + SETTLE
    skin_used = np.unique(body.faces)
    assert skin_used[-1] == len(skin_used) - 1
    count = len(skin_used)
    rest, weights = body.points[:count], body.weights[:count]
    collider = mesh_object("Body", rest, body.faces)
    animate(collider, [body.skin(rest, weights, body.frames(turns, t)) for t in (0, 0.25, 0.5, 0.75, 1.0)])
    collider.modifiers.new("Collision", "COLLISION")
    collider.collision.thickness_outer, collider.collision.cloth_friction = 0.003, 12

    points, faces, face_uvs, uvs, w = body.proxy("outfit_male_casualsuit03")
    label = islands(faces, len(points))
    heights = {l: points[label == l][:, 2].mean() for l in np.unique(label)}
    sizes = {l: int((label == l).sum()) for l in heights}
    log("pieces of the suit", sorted((sizes[l], round(heights[l], 2)) for l in heights))
    trousers = max((l for l in heights if heights[l] < 0.8), key=lambda l: sizes[l])
    elbow = {s: (body.bones[f"lowerarm01.{s}"][1], body.bones[f"wrist.{s}"][1]) for s in "LR"}

    def along_forearm(p):
        out = np.full(len(p), -1.0)
        for a, b in elbow.values():
            t = (p - a) @ (b - a) / ((b - a) @ (b - a))
            near = np.linalg.norm(p - (a + np.clip(t, -1, 1.2)[:, None] * (b - a)), axis=1) < 0.12
            out = np.where(near, np.maximum(out, t), out)
        return out
    middle = points[faces].mean(1)
    is_trousers = label[faces[:, 0]] == trousers
    shirt_faces = ~is_trousers & (along_forearm(middle) < 0.34)
    waist = points[label == trousers][:, 2].max()
    hem = points[label == trousers][:, 2].min()
    step = lambda x, a, b: np.clip((x - a) / (b - a), 0, 1)
    shirt_low = points[faces[shirt_faces]].reshape(-1, 3)[:, 2].min()
    collar = points[faces[shirt_faces]].reshape(-1, 3)[:, 2].max()
    log("waist %.2f, hem %.2f, shirt %.2f .. %.2f" % (waist, hem, shirt_low, collar))
    pieces = {
        "Trousers": garment(body, turns, points, w, faces[is_trousers], face_uvs[is_trousers], uvs, "Trousers",
                            lambda p, n: np.maximum(step(p[:, 2], waist - 0.07, waist - 0.02), 0.9 * step(-p[:, 2], -hem - 0.05, -hem - 0.015)), 0.17, 0.022, 0.5),
        "Shirt": garment(body, turns, points, w, faces[shirt_faces], face_uvs[shirt_faces], uvs, "Shirt",
                         lambda p, n: np.maximum.reduce([step(-p[:, 2], -waist - 0.02, -waist + 0.05), step(p[:, 2], collar - 0.05, collar - 0.02) * (np.abs(p[:, 0]) < 0.10),
                                                         step(along_forearm(p), 0.26, 0.31)]), 0.10, 0.018, 0.4)}
    for f in range(1, MOVE + SETTLE + 1):
        scene.frame_set(f)
        if f % 10 == 0:
            log("frame", f, flush=True)
    out = {"Body": (body.skin(rest, weights, final), body.faces, body.face_uvs, body.uvs)}
    for name, obj in pieces.items():
        data = obj.data
        corners = np.array([list(p.vertices) for p in data.polygons])
        uv = np.empty(len(data.loops) * 2, np.float32)
        data.uv_layers[0].data.foreach_get("uv", uv)
        out[name] = (settle(points_of(obj), corners, *out["Body"][:2]), corners, np.arange(corners.size).reshape(corners.shape), uv.reshape(-1, 2))
    for name in ("shoes_shoes01", "hair_short04"):
        p, f, fu, u, pw = body.proxy(name)
        out[name] = (body.skin(p, pw, final), f, fu, u)
    arms = [i for n, i in body.number.items() if n.startswith(("lowerarm", "wrist", "finger", "metacarpal"))]
    out["Arms"] = weights[:, arms].sum(1) > 0.5                  # (which of the body's points)
    bones = {n: (final[n][0] @ h + final[n][1], final[n][0] @ t + final[n][1]) for n, (_, h, t) in body.bones.items()}
    return out, bones

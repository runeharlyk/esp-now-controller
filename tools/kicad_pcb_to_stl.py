# /// script
# requires-python = ">=3.10,<3.13"
# dependencies = ["shapely>=2.0", "trimesh>=4.0", "numpy", "scipy", "networkx", "manifold3d", "mapbox-earcut", "cadquery>=2.4"]
# ///
"""
kicad_pcb_to_stl — turn a KiCad PCB into a 3D-printable STL with raised copper.

Replaces the manual KiCad-STEP -> Fusion360 -> STL workflow:
  * board outline (Edge.Cuts) extruded to the board thickness  = board body
  * copper (tracks + vias + pads, optionally zones) buffered to
    its real width and extruded `--trace-height` mm onto the top face
  * the two are unioned into one watertight solid and written to STL.

Usage:
  uv run kicad_pcb_to_stl.py board.kicad_pcb -o board.stl
  uv run kicad_pcb_to_stl.py board.kicad_pcb --trace-height 0.6 --layers B.Cu
  uv run kicad_pcb_to_stl.py board.kicad_pcb --no-pads --no-union
  uv run kicad_pcb_to_stl.py board.kicad_pcb --copper-side top   # old behaviour: copper on top
  uv run kicad_pcb_to_stl.py board.kicad_pcb --hole-margin 0.2   # +0.4mm per hole diameter

X/Y is always the raw KiCad (x,y) — no flip, no rotation, by default (opt in
with --flip-y / --rotate180 if you ever need them). Copper (tracks/vias/pads)
is attached to the BOTTOM of the slab by default (--copper-side bottom),
matching copper tape applied to the back of the board; this only changes
which Z-face the copper protrudes from, so holes always line up with the
copper regardless of --copper-side. Use --copper-side top to put it back on top.

Pad/via holes get +0.6mm diameter by default (--hole-margin 0.3) since FDM
printers reliably print holes undersized relative to the nominal drill, and
are floored to at least --min-hole (default 2.0mm, matching this design's
trace width) so a drilled hole clears the full width of the copper it cuts
through and leaves no sliver to trim. Pass --hole-margin 0 --min-hole 0 for
exact nominal drill sizes.
"""

import argparse, math, sys
import numpy as np
from shapely.geometry import LineString, Point, Polygon, MultiPolygon
from shapely.geometry.polygon import orient
from shapely.ops import unary_union
from shapely import affinity
import trimesh


# ----------------------------- S-expression parser -----------------------------
def tokenize(s):
    out, i, n = [], 0, len(s)
    while i < n:
        c = s[i]
        if c in "()":
            out.append(c)
            i += 1
        elif c == '"':
            j = i + 1
            buf = []
            while j < n and s[j] != '"':
                if s[j] == "\\" and j + 1 < n:
                    buf.append(s[j + 1])
                    j += 2
                else:
                    buf.append(s[j])
                    j += 1
            out.append(("str", "".join(buf)))
            i = j + 1
        elif c.isspace():
            i += 1
        else:
            j = i
            while j < n and not s[j].isspace() and s[j] not in '()"':
                j += 1
            out.append(("atom", s[i:j]))
            i = j
    return out


def parse(s):
    toks = tokenize(s)
    pos = 0

    def rd():
        nonlocal pos
        t = toks[pos]
        pos += 1
        if t == "(":
            lst = []
            while toks[pos] != ")":
                lst.append(rd())
            pos += 1
            return lst
        if t == ")":
            raise ValueError("unexpected )")
        return t[1]  # atom or string value

    return rd()


# node helpers: node is a list; node[0] is the tag (str)
def kids(node, tag):
    return [c for c in node[1:] if isinstance(c, list) and c and c[0] == tag]


def kid(node, tag):
    cs = kids(node, tag)
    return cs[0] if cs else None


def nums(node):
    return [float(x) for x in node[1:] if not isinstance(x, list)]


def layer_of(node):
    l = kid(node, "layer")
    return l[1] if l else None


def layers_of(node):
    l = kid(node, "layer") or kid(node, "layers")
    return [x for x in l[1:] if not isinstance(x, list)] if l else []


def width_of(node):
    w = kid(node, "width")
    if w:
        return float(w[1])
    st = kid(node, "stroke")
    if st:
        ww = kid(st, "width")
        if ww:
            return float(ww[1])
    return None


# ----------------------------- geometry helpers --------------------------------
def arc_pts(p0, pm, p1, max_len=0.3):
    (ax, ay), (bx, by), (cx, cy) = p0, pm, p1
    d = 2 * (ax * (by - cy) + bx * (cy - ay) + cx * (ay - by))
    if abs(d) < 1e-9:
        return [p0, p1]
    ux = (
        (ax * ax + ay * ay) * (by - cy)
        + (bx * bx + by * by) * (cy - ay)
        + (cx * cx + cy * cy) * (ay - by)
    ) / d
    uy = (
        (ax * ax + ay * ay) * (cx - bx)
        + (bx * bx + by * by) * (ax - cx)
        + (cx * cx + cy * cy) * (bx - ax)
    ) / d
    cen = (ux, uy)
    r = math.hypot(ax - ux, ay - uy)
    a0 = math.atan2(ay - uy, ax - ux)
    am = math.atan2(by - uy, bx - ux)
    a1 = math.atan2(cy - uy, cx - ux)

    def norm(a):
        while a < 0:
            a += 2 * math.pi
        return a

    # choose sweep direction that passes through mid
    ccw = norm(am - a0) <= norm(a1 - a0)
    sweep = norm(a1 - a0) if ccw else -norm(a0 - a1)
    steps = max(2, int(abs(sweep) * r / max_len))
    return [
        (
            ux + r * math.cos(a0 + sweep * t / steps),
            uy + r * math.sin(a0 + sweep * t / steps),
        )
        for t in range(steps + 1)
    ]


def chain_rings(segs, tol=1e-3):
    """segs: list of ((x1,y1),(x2,y2)). Returns list of closed point-rings."""
    key = lambda p: (round(p[0] / tol), round(p[1] / tol))
    from collections import defaultdict

    adj = defaultdict(list)
    for idx, (a, b) in enumerate(segs):
        adj[key(a)].append((idx, a, b))
        adj[key(b)].append((idx, b, a))
    used = set()
    rings = []
    for start in range(len(segs)):
        if start in used:
            continue
        a, b = segs[start]
        used.add(start)
        ring = [a, b]
        cur = b
        while True:
            nxt = None
            for idx, p, q in adj[key(cur)]:
                if idx not in used:
                    nxt = (idx, q)
                    break
            if nxt is None:
                break
            used.add(nxt[0])
            cur = nxt[1]
            ring.append(cur)
            if key(cur) == key(ring[0]):
                break
        if len(ring) >= 4:
            rings.append(ring)
    return rings


def build_board_polygon(edges):
    """edges: list of polylines (each a list of points)."""
    segs = []
    for pl in edges:
        for i in range(len(pl) - 1):
            segs.append((pl[i], pl[i + 1]))
    rings = chain_rings(segs)
    polys = []
    for r in rings:
        try:
            p = Polygon(r)
            if p.is_valid and p.area > 0.1:
                polys.append(p)
        except Exception:
            pass
    if not polys:
        raise SystemExit("No closed board outline found on Edge.Cuts.")
    polys.sort(key=lambda p: p.area, reverse=True)
    shell = polys[0]
    holes = [p for p in polys[1:] if shell.contains(p.representative_point())]
    return Polygon(shell.exterior.coords, [list(h.exterior.coords) for h in holes])


def pad_polygon(ptype, shape, cx, cy, sx, sy, rot):
    if shape == "circle":
        g = Point(cx, cy).buffer(sx / 2, 64)
    elif shape == "oval":
        if abs(sx - sy) < 1e-6:
            g = Point(cx, cy).buffer(sx / 2, 64)
        elif sx > sy:
            d = (sx - sy) / 2
            g = LineString([(cx - d, cy), (cx + d, cy)]).buffer(sy / 2, 32)
        else:
            d = (sy - sx) / 2
            g = LineString([(cx, cy - d), (cx, cy + d)]).buffer(sx / 2, 32)
    else:  # rect / roundrect / trapezoid / custom -> rectangle
        g = Polygon(
            [
                (cx - sx / 2, cy - sy / 2),
                (cx + sx / 2, cy - sy / 2),
                (cx + sx / 2, cy + sy / 2),
                (cx - sx / 2, cy + sy / 2),
            ]
        )
    if rot:
        g = affinity.rotate(g, rot, origin=(cx, cy))
    return g


def only_polygons(g):
    if g.is_empty:
        return []
    if g.geom_type == "Polygon":
        return [g]
    if g.geom_type in ("MultiPolygon", "GeometryCollection"):
        out = []
        for p in g.geoms:
            out += only_polygons(p)
        return out
    return []  # drop stray lines/points from clipping


def drill_poly(drillnode, cx, cy, rot, margin=0.0, min_dia=0.0):
    """Return a shapely polygon for a pad/via drill (round or oval/slot), or None.

    margin   adds this many mm to the radius of every hole (so the printed
             aperture is `2*margin` wider than the design drill).
    min_dia  floors the through dimension of each hole to this diameter before
             the margin is applied — tiny holes that FDM would bridge over and
             fill get opened up to something the printer can actually resolve.
    """
    vals = [v for v in drillnode[1:] if not isinstance(v, list)]
    off = kid(drillnode, "offset")
    if off:
        ox, oy = float(off[1]), float(off[2])
        a = math.radians(rot)
        cx += ox * math.cos(a) - oy * math.sin(a)
        cy += ox * math.sin(a) + oy * math.cos(a)
    if vals and vals[0] == "oval":
        w, h = float(vals[1]), float(vals[2])
        w = max(w, min_dia)
        h = max(h, min_dia)
        if w >= h:
            g = LineString([(cx - (w - h) / 2, cy), (cx + (w - h) / 2, cy)]).buffer(
                h / 2 + margin, 24
            )
        else:
            g = LineString([(cx, cy - (h - w) / 2), (cx, cy + (h - w) / 2)]).buffer(
                w / 2 + margin, 24
            )
        return affinity.rotate(g, rot, origin=(cx, cy)) if rot else g
    if vals:
        r = max(float(vals[0]), min_dia) / 2 + margin
        return Point(cx, cy).buffer(r, 48)
    return None


def _repair(m):
    import trimesh.repair as rep

    m.update_faces(m.nondegenerate_faces())
    m.update_faces(m.unique_faces())
    rep.fill_holes(m)
    rep.fix_normals(m)


def extrude_one(poly, height, z0=0.0, _retry=True):
    m = trimesh.creation.extrude_polygon(orient(poly), height)
    if z0:
        m.apply_translation((0, 0, z0))
    m.merge_vertices()
    m.fix_normals()
    if not m.is_volume:  # repair triangulation gaps on complex islands
        _repair(m)
    if not m.is_volume and _retry:
        # sub-micron duplicate/near-duplicate vertices from unioning touching
        # copper features (traces tangent to pads, etc.) can leave earcut
        # triangulation non-manifold even after the repair above. A tiny
        # morphological close (buffer out then in) snaps those together
        # without visibly changing the shape at print resolution.
        eps = 1e-4
        cleaned = poly.buffer(eps, join_style=2).buffer(-eps, join_style=2)
        if cleaned.geom_type == "Polygon" and cleaned.area > 0:
            m = extrude_one(cleaned, height, z0, _retry=False)
    return m


# ----------------------------------- main --------------------------------------
def main():
    ap = argparse.ArgumentParser(
        description="KiCad PCB -> 3D-printable STL with raised copper"
    )
    ap.add_argument("pcb")
    ap.add_argument(
        "-o", "--output", help="output path; format from extension (.stl/.step/.stp)"
    )
    ap.add_argument(
        "--step",
        help="also write a STEP (BREP solid) to this path — for CAD work like the grip",
    )
    ap.add_argument(
        "--trace-height", type=float, default=0.6, help="copper extrusion height (mm)"
    )
    ap.add_argument(
        "--thickness",
        type=float,
        default=None,
        help="board thickness (mm); default from file",
    )
    ap.add_argument(
        "--layers",
        default="all",
        help="copper layers to raise: 'all' or comma list e.g. B.Cu,F.Cu",
    )
    ap.add_argument("--no-tracks", action="store_true")
    ap.add_argument("--no-vias", action="store_true")
    ap.add_argument("--no-pads", action="store_true")
    ap.add_argument(
        "--zones", action="store_true", help="include copper pours (off by default)"
    )
    ap.add_argument(
        "--no-holes",
        action="store_true",
        help="don't drill pad/via holes through the board",
    )
    ap.add_argument(
        "--hole-margin",
        type=float,
        default=0.3,
        help="add this many mm to every hole's radius, i.e. +2x this to diameter (default 0.3 = +0.6mm dia; use 0 for exact nominal drill)",
    )
    ap.add_argument(
        "--min-hole",
        type=float,
        default=0.75,
        help="floor every hole's diameter to this (mm) before margin (default 2.0mm, matching this design's trace width so a drilled hole clears the copper it cuts through with no sliver to trim)",
    )
    ap.add_argument(
        "--copper-side",
        choices=["bottom", "top"],
        default="bottom",
        help="which face of the slab the copper is attached to (default: bottom, "
        "matching copper tape applied to the back). X/Y is never touched by this — "
        "only which side of the board the raised copper protrudes from.",
    )
    ap.add_argument(
        "--rotate180",
        action="store_true",
        help="spin the board 180 degrees in-plane (negate X and Y, Z untouched) — "
        "like turning it around on a table. Independent of --copper-side.",
    )
    ap.add_argument(
        "--no-union",
        action="store_true",
        help="skip boolean union (faster; emits overlapping solids)",
    )
    ap.add_argument(
        "--no-clip", action="store_true", help="don't clip copper to the board outline"
    )
    ap.add_argument(
        "--flip-y",
        action="store_true",
        help="negate Y (opt-in). Default is raw KiCad (x,y) untouched — no Y flip, no rotation.",
    )
    ap.add_argument("--debug", action="store_true")
    args = ap.parse_args()

    root = parse(open(args.pcb, encoding="utf-8").read())
    if root[0] != "kicad_pcb":
        raise SystemExit("Not a .kicad_pcb file.")

    gen = kid(root, "general")
    thickness = args.thickness or (
        float(kid(gen, "thickness")[1]) if gen and kid(gen, "thickness") else 1.6
    )
    copper_target = None if args.layers == "all" else set(args.layers.split(","))

    def on_copper(lyrs):
        cu = [l for l in lyrs if l.endswith(".Cu") or l == "*.Cu"]
        if not cu:
            return False
        if copper_target is None:
            return True
        return any(l in copper_target or l == "*.Cu" for l in cu)

    # ---- board outline ----
    edges = []
    for ln in kids(root, "gr_line"):
        if layer_of(ln) == "Edge.Cuts":
            s, e = nums(kid(ln, "start")), nums(kid(ln, "end"))
            edges.append([(s[0], s[1]), (e[0], e[1])])
    for ar in kids(root, "gr_arc"):
        if layer_of(ar) == "Edge.Cuts":
            s, m, e = nums(kid(ar, "start")), nums(kid(ar, "mid")), nums(kid(ar, "end"))
            edges.append(arc_pts((s[0], s[1]), (m[0], m[1]), (e[0], e[1])))
    for ci in kids(root, "gr_circle"):
        if layer_of(ci) == "Edge.Cuts":
            c, e = nums(kid(ci, "center")), nums(kid(ci, "end"))
            r = math.hypot(e[0] - c[0], e[1] - c[1])
            edges.append(
                [
                    (c[0] + r * math.cos(t), c[1] + r * math.sin(t))
                    for t in np.linspace(0, 2 * math.pi, 96)
                ]
            )
    board = build_board_polygon(edges)

    # ---- copper geometry ----
    copper = []
    drills = []
    n_tracks = n_vias = n_pads = n_holes = 0
    if not args.no_tracks:
        for seg in kids(root, "segment"):
            if on_copper(layers_of(seg) or [layer_of(seg)]):
                s, e, w = (
                    nums(kid(seg, "start")),
                    nums(kid(seg, "end")),
                    width_of(seg) or 0.25,
                )
                copper.append(
                    LineString([(s[0], s[1]), (e[0], e[1])]).buffer(w / 2, 16)
                )
                n_tracks += 1
        for ar in kids(root, "arc"):
            if on_copper(layers_of(ar) or [layer_of(ar)]):
                s, m, e = (
                    nums(kid(ar, "start")),
                    nums(kid(ar, "mid")),
                    nums(kid(ar, "end")),
                )
                w = width_of(ar) or 0.25
                copper.append(
                    LineString(
                        arc_pts((s[0], s[1]), (m[0], m[1]), (e[0], e[1]))
                    ).buffer(w / 2, 16)
                )
                n_tracks += 1

    for v in kids(root, "via"):
        at = nums(kid(v, "at"))
        if not args.no_vias and on_copper(layers_of(v)):
            sz = nums(kid(v, "size"))
            copper.append(Point(at[0], at[1]).buffer(sz[0] / 2, 32))
            n_vias += 1
        dn = kid(v, "drill")
        if dn is not None and not args.no_holes:
            g = drill_poly(dn, at[0], at[1], 0.0, args.hole_margin, args.min_hole)
            if g is not None:
                drills.append(g)
                n_holes += 1
    for fp in kids(root, "footprint"):
        fat = nums(kid(fp, "at"))
        fx, fy = fat[0], fat[1]
        frot = fat[2] if len(fat) > 2 else 0.0
        for pad in kids(fp, "pad"):
            ptype = pad[2]
            shape = pad[3]
            pat = nums(kid(pad, "at"))
            sz = nums(kid(pad, "size"))
            prot = pat[2] if len(pat) > 2 else 0.0
            a = math.radians(frot)  # transform pad local -> absolute
            ax = fx + pat[0] * math.cos(a) - pat[1] * math.sin(a)
            ay = fy + pat[0] * math.sin(a) + pat[1] * math.cos(a)
            if not args.no_pads and on_copper(layers_of(pad)):
                copper.append(
                    pad_polygon(
                        ptype,
                        shape,
                        ax,
                        ay,
                        sz[0],
                        sz[1] if len(sz) > 1 else sz[0],
                        frot + prot,
                    )
                )
                n_pads += 1
            dn = kid(pad, "drill")
            if dn is not None and not args.no_holes:
                g = drill_poly(dn, ax, ay, frot + prot, args.hole_margin, args.min_hole)
                if g is not None:
                    drills.append(g)
                    n_holes += 1
    if args.zones:
        for z in kids(root, "zone"):
            if not on_copper(layers_of(z)):
                continue
            for fp in kids(z, "filled_polygon"):
                pts = kid(fp, "pts")
                if pts:
                    ring = [
                        (float(p[1]), float(p[2]))
                        for p in pts[1:]
                        if isinstance(p, list) and p[0] == "xy"
                    ]
                    if len(ring) >= 3:
                        copper.append(Polygon(ring))

    # ---- merge copper & holes into clean polygon lists (shared by STL + STEP) ----
    def merged(geoms):
        if not geoms:
            return []
        g = unary_union(geoms)
        if not args.no_clip:
            g = g.intersection(board)
        return [p for p in only_polygons(g) if p.area > 1e-6]

    copper_polys = merged(copper)
    hole_polys = merged(drills)

    OVERLAP = 0.15  # copper embeds into the board so the bodies truly intersect
    th = args.trace_height
    flip = args.flip_y
    fy = (
        (lambda p: affinity.scale(p, yfact=-1, origin=(0, 0)))
        if flip
        else (lambda p: p)
    )

    # Copper is attached to one face of the slab only. X/Y is identical either
    # way — this only changes which side of the board (Z) the raised copper
    # protrudes from. Slab is always z=[0, thickness].
    if args.copper_side == "bottom":
        copper_h, copper_z0 = th + OVERLAP, -th  # spans [-th, OVERLAP]
        z_lo, z_hi = -th, thickness
    else:
        copper_h, copper_z0 = (
            th + OVERLAP,
            thickness - OVERLAP,
        )  # spans [thickness-OVERLAP, thickness+th]
        z_lo, z_hi = 0, thickness + th
    hole_h, hole_z0 = (z_hi - z_lo) + 0.4, z_lo - 0.2

    def build_stl(path):
        board_mesh = extrude_one(board, thickness, 0.0)
        cms = [extrude_one(p, copper_h, copper_z0) for p in copper_polys]
        copper_mesh = trimesh.util.concatenate(cms) if cms else None
        if copper_mesh is None:
            res = board_mesh
        elif args.no_union:
            res = trimesh.util.concatenate([board_mesh, copper_mesh])
        else:
            try:
                res = trimesh.boolean.union([board_mesh, copper_mesh])
            except Exception as ex:
                print(f"  union failed ({ex}); overlapping solids.", file=sys.stderr)
                res = trimesh.util.concatenate([board_mesh, copper_mesh])
        if hole_polys:
            hm = trimesh.util.concatenate(
                [extrude_one(p, hole_h, hole_z0) for p in hole_polys]
            )
            try:
                res = trimesh.boolean.difference([res, hm])
            except Exception as ex:
                print(f"  drilling failed ({ex}).", file=sys.stderr)
        if flip:
            res.apply_transform(
                np.array(
                    [[1, 0, 0, 0], [0, -1, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]], float
                )
            )
            res.fix_normals()
        if args.rotate180:
            # spin 180 in-plane: negate X and Y only, Z (and therefore --copper-side) untouched
            res.apply_transform(
                np.array(
                    [[-1, 0, 0, 0], [0, -1, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]], float
                )
            )
            res.fix_normals()
        res.apply_translation(
            -res.bounds[0]
        )  # keep bounds non-negative regardless of copper side
        res.export(path)
        print(
            f"  STL: watertight={res.is_watertight}  volume={res.volume / 1000:.2f} cm^3  -> {path}"
        )

    def build_step(path):
        import cadquery as cq

        def ring_pts(ring):
            pts = [(float(x), float(y)) for x, y in ring.coords]
            if len(pts) > 1 and pts[0] == pts[-1]:
                pts = pts[:-1]  # drop shapely's closing duplicate
            out = [pts[0]]
            for p in pts[1:]:  # drop coincident points (zero-length edges)
                if abs(p[0] - out[-1][0]) > 1e-7 or abs(p[1] - out[-1][1]) > 1e-7:
                    out.append(p)
            return out

        def solid(poly, height, z0):
            s = (
                cq.Workplane("XY")
                .polyline(ring_pts(poly.exterior))
                .close()
                .extrude(height)
            )
            for ring in poly.interiors:
                s = s.cut(
                    cq.Workplane("XY").polyline(ring_pts(ring)).close().extrude(height)
                )
            if z0:
                s = s.translate((0, 0, z0))
            return s.val()

        res = solid(fy(board), thickness, 0.0)
        if copper_polys:
            res = res.fuse(
                cq.Compound.makeCompound(
                    [solid(fy(p), copper_h, copper_z0) for p in copper_polys]
                )
            )
        if hole_polys:
            res = res.cut(
                cq.Compound.makeCompound(
                    [solid(fy(p), hole_h, hole_z0) for p in hole_polys]
                )
            )
        if args.rotate180:
            res = cq.Workplane(obj=res).rotate((0, 0, 0), (0, 0, 1), 180).val()
        bb = res.BoundingBox()
        res = res.translate(
            (-bb.xmin, -bb.ymin, -bb.zmin)
        )  # keep bounds non-negative regardless of copper side
        cq.exporters.export(res, path)
        print(f"  STEP -> {path}")

    bx0, by0, bx1, by1 = board.bounds
    print(
        f"board {bx1 - bx0:.1f} x {by1 - by0:.1f} mm, thickness {thickness} + traces {th} mm"
    )
    print(f"copper: {n_tracks} tracks, {n_vias} vias, {n_pads} pads | holes: {n_holes}")

    out = args.output
    if out is None and not args.step:
        out = args.pcb.rsplit(".", 1)[0] + ".stl"
    if out:
        ext = out.lower().rsplit(".", 1)[-1]
        (build_step if ext in ("step", "stp") else build_stl)(out)
    if args.step:
        build_step(args.step)


if __name__ == "__main__":
    main()

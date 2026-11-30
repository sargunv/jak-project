"""Routes over a Jak 1 level's collision mesh, for scripts that play by pad (training_course.py).

The mesh comes from the decompiler's rip_collision option, which writes
decompiler_out/jak1/collision/collide-<DGO>-3-collide.obj (with each run of faces of one surface
in a group, `g pat_<pat-surface>`):

    build/Release/bin/decompiler/decompiler decompiler/config/jak1/jak1_config.jsonc iso_data \
      decompiler_out --version ntsc_v1 \
      --config-override '{"decompile_code": false, "levels_extract": true, "rip_collision": true}'

A grid of 0.5 m cells holds, for each cell, the heights of the floors over it (faces facing up,
with 2 m of room above: walls stand in the cells they cross). A* walks between neighbouring
floors (a step up of 0.5 m a cell, down any amount), jumps up to 2.5 m over 1.5 to 3 m, keeps off
edges, leaps gaps of up to 4 m, and keeps away from deadly surfaces (a pat-surface event:
Geyser Rock's thorns throw Jak up and kill him) and from actors that stand in the way (crates,
training dummies; from decompiler_out/jak1/entities/<level>-actors.json). Waypoints are every
4 m and at each jump.

    uv run --with numpy python vita/scripts/level-nav.py grid <collide.obj> <grid.npz> [--no-walls]
    uv run --with numpy python vita/scripts/level-nav.py path <grid.npz> x y z x y z [--actors JSON]
    uv run --with numpy python vita/scripts/level-nav.py training <collide-TRA.obj> [--out JSON]
        [--no-cliff]

`training` writes training-route.json, the route training_course.py plays: the cell on the path,
the seven scout flies, the blue eco vent and the precursor door's cell, the cliff's cell, then the
warp gate's switch. The ways to the door and up the cliff are set by hand (DOOR_IN, CLIFF_IN and
the others: the mesh lacks the vent's bridge, and the cliff's ledges are too narrow for its grid)
and planned only from the last crate to the door's way and from the foot of the cliff to the
switch. --no-cliff leaves the cliff out and walks back from the door to the switch (DOOR_OUT).
"""

import heapq
import json
import math
import pathlib
import sys

import numpy as np

ROOT = pathlib.Path(__file__).resolve().parents[2]

HEAD = 2.0
JUMP_COST = 15.0  # meters of walking a jump is worth: jumps go wrong more often than steps
DEADLY_MARGIN = 1.5  # meters kept from a deadly surface (Jak is about 0.7 m wide)


def build(obj, res=0.5, maxl=6, no_walls=False):
    vs = []
    fs = []
    deadly = []
    pat = 0
    for line in pathlib.Path(obj).read_text().splitlines():
        if line.startswith("v "):
            vs.append([float(v) for v in line.split()[1:4]])
        elif line.startswith("g pat_"):
            pat = int(line.split()[1][4:], 16)
        elif line.startswith("f "):
            fs.append([int(t.split("/")[0]) - 1 for t in line.split()[1:4]])
            deadly.append(((pat >> 14) & 0x3F) != 0)  # pat-surface event: deadly, deadlyup...
    V = np.array(vs)
    F = np.array(fs)
    deadly = np.array(deadly)
    xmin, zmin = V[:, 0].min() - 1, V[:, 2].min() - 1
    W = int((V[:, 0].max() + 1 - xmin) / res) + 1
    H = int((V[:, 2].max() + 1 - zmin) / res) + 1
    A, B, C = V[F[:, 0]], V[F[:, 1]], V[F[:, 2]]
    N = np.cross(B - A, C - A)
    n = np.linalg.norm(N, axis=1) + 1e-12
    upness = np.abs(N[:, 1]) / n
    cells = []
    hs = []
    ups = []
    for a, b, c, u in zip(A, B, C, upness, strict=False):
        if u < 0.6 and no_walls:
            continue
        if u < 0.6:
            # walls: sample points over the triangle, so they block the cells they stand in
            n = (
                int(max(np.linalg.norm(b - a), np.linalg.norm(c - a), np.linalg.norm(c - b)) / 0.2)
                + 2
            )
            i, j = np.mgrid[0 : n + 1, 0 : n + 1]
            m = (i + j) <= n
            s = i[m] / n
            t2 = j[m] / n
            P = a + np.outer(s, b - a) + np.outer(t2, c - a)
            r = ((P[:, 2] - zmin) / res).astype(int)
            cc = ((P[:, 0] - xmin) / res).astype(int)
            ok = (r >= 0) & (r < H) & (cc >= 0) & (cc < W)
            cells.append(r[ok] * W + cc[ok])
            hs.append(P[ok, 1])
            ups.append(np.full(ok.sum(), u))
            continue
        xs = np.array([a[0], b[0], c[0]])
        zs = np.array([a[2], b[2], c[2]])
        i0 = max(0, int((zs.min() - zmin) / res))
        i1 = min(H - 1, int((zs.max() - zmin) / res) + 1)
        j0 = max(0, int((xs.min() - xmin) / res))
        j1 = min(W - 1, int((xs.max() - xmin) / res) + 1)
        gz, gx = np.mgrid[i0 : i1 + 1, j0 : j1 + 1]
        px = xmin + (gx + 0.5) * res
        pz = zmin + (gz + 0.5) * res
        d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2])
        if abs(d) < 1e-12:
            continue
        l1 = ((b[2] - c[2]) * (px - c[0]) + (c[0] - b[0]) * (pz - c[2])) / d
        l2 = ((c[2] - a[2]) * (px - c[0]) + (a[0] - c[0]) * (pz - c[2])) / d
        l3 = 1 - l1 - l2
        m = (l1 >= -0.05) & (l2 >= -0.05) & (l3 >= -0.05)
        if not m.any():
            continue
        h = (l1 * a[1] + l2 * b[1] + l3 * c[1])[m]
        cells.append(gz[m] * W + gx[m])
        hs.append(h)
        ups.append(np.full(h.shape, u))
    cells = np.concatenate(cells)
    hs = np.concatenate(hs)
    ups = np.concatenate(ups)
    order = np.lexsort((hs, cells))
    cells = cells[order]
    hs = hs[order]
    ups = ups[order]
    # cells around deadly surfaces, with the surface's height
    bad = []
    for a, b, c in zip(A[deadly], B[deadly], C[deadly], strict=False):
        cx, cy, cz = (a + b + c) / 3
        rad = (
            max(
                np.linalg.norm(a - [cx, cy, cz]),
                np.linalg.norm(b - [cx, cy, cz]),
                np.linalg.norm(c - [cx, cy, cz]),
            )
            + DEADLY_MARGIN
        )
        bad.append((cx, cy, cz, rad))
    layers = np.full((H * W, maxl), np.nan, np.float32)
    # walls (steep) only count as ceilings/obstacles; floors are upness >= 0.6
    starts = np.flatnonzero(np.r_[True, cells[1:] != cells[:-1]])
    ends = np.r_[starts[1:], len(cells)]
    for s, e in zip(starts, ends, strict=False):
        cell = cells[s]
        h = hs[s:e]
        u = ups[s:e]
        floors = []
        for k in range(len(h)):
            if u[k] < 0.6:
                continue
            if floors and h[k] - floors[-1] < 0.6:
                floors[-1] = max(floors[-1], h[k])
                continue
            floors.append(h[k])
        # headroom: any surface (wall or floor) between floor+0.6 and floor+HEAD blocks it
        ok = []
        for f in floors:
            above = h[(h > f + 0.6) & (h < f + HEAD)]
            if len(above) == 0:
                ok.append(f)
        ok = ok[-maxl:]
        layers[cell, : len(ok)] = ok
    L = layers.reshape(H, W, maxl)
    for cx, cy, cz, rad in bad:
        r0, c0 = int((cz - zmin) / res), int((cx - xmin) / res)
        n = int(rad / res) + 1
        for dr in range(-n, n + 1):
            for dc in range(-n, n + 1):
                if (dr * dr + dc * dc) * res * res > rad * rad:
                    continue
                rr, cc = r0 + dr, c0 + dc
                if 0 <= rr < H and 0 <= cc < W:
                    hs = L[rr, cc]
                    hs[np.abs(hs - cy) < 2.0] = np.nan
    return L, xmin, zmin, res


OBSTACLES = {
    "crate": 1.4,
    "scarecrow-a": 1.3,
    "scarecrow-b": 1.3,
    "warp-gate-switch": 2.0,
    "tra-pontoon": 0.0,
}


def block_actors(L, xmin, zmin, res, actors_json, extra=None):
    """Removes floor cells under actors that stand in the way (crates, dummies)."""
    L = L.copy()
    acts = json.loads(pathlib.Path(actors_json).read_text())
    for a in acts:
        r = (
            OBSTACLES.get(a["etype"], 0.0)
            if extra is None
            else extra.get(a["etype"], OBSTACLES.get(a["etype"], 0.0))
        )
        if r <= 0:
            continue
        x, y, z = a["trans"][:3]
        r0, c0 = int((z - zmin) / res), int((x - xmin) / res)
        n = int(r / res) + 1
        for dr in range(-n, n + 1):
            for dc in range(-n, n + 1):
                if (dr * res) ** 2 + (dc * res) ** 2 > r * r:
                    continue
                rr, cc = r0 + dr, c0 + dc
                if 0 <= rr < L.shape[0] and 0 <= cc < L.shape[1]:
                    hs = L[rr, cc]
                    hs[np.abs(hs - y) < 2.5] = np.nan
    return L


def avoid(L, xmin, zmin, res, xs, zs, below):
    """Removes the floors under `below` meters in a box (x and z ranges), in place."""
    r0, r1 = int((zs[0] - zmin) / res), int((zs[1] - zmin) / res)
    c0, c1 = int((xs[0] - xmin) / res), int((xs[1] - xmin) / res)
    box = L[r0 : r1 + 1, c0 : c1 + 1]
    box[box < below] = np.nan


def nearest_layer(L, r, c, y):
    hs = L[r, c]
    best = None
    for k, h in enumerate(hs):
        if np.isnan(h):
            continue
        if best is None or abs(h - y) < abs(hs[best] - y):
            best = k
    return best


def astar(L, xmin, zmin, res, start, goal, jump=2.5, floor=1.0, step=0.5, edge_pen=1.5, reach=1.0):
    """start/goal: (x, y, z). Returns [(x, y, z, kind)]."""
    H, W, ML = L.shape

    def rc(x, z):
        return int((z - zmin) / res), int((x - xmin) / res)

    sr, sc = rc(start[0], start[2])
    gr, gc = rc(goal[0], goal[2])
    s = None
    for rad in range(0, 5):
        for dr in range(-rad, rad + 1):
            for dc in range(-rad, rad + 1):
                if s is None and max(abs(dr), abs(dc)) == rad:
                    k = nearest_layer(L, sr + dr, sc + dc, start[1])
                    if k is not None and abs(L[sr + dr, sc + dc, k] - start[1]) < 2.5:
                        s = (sr + dr, sc + dc, k)
    if s is None:
        return [(start[0], start[1], start[2], "walk")]
    gy = goal[1]

    def hcost(n):
        return math.hypot(n[0] - gr, n[1] - gc) * res + abs(L[n] - gy) * 0.3

    nb8 = [(-1, 0), (1, 0), (0, -1), (0, 1), (-1, -1), (-1, 1), (1, -1), (1, 1)]
    edge_cache = {}

    def edgy(n):
        if n in edge_cache:
            return edge_cache[n]
        r, c, _l = n
        y = L[n]
        e = 0
        for dr in (-2, -1, 0, 1, 2):
            for dc in (-2, -1, 0, 1, 2):
                rr, cc = r + dr, c + dc
                if not (0 <= rr < H and 0 <= cc < W):
                    e += 1
                    continue
                hs = L[rr, cc]
                if not np.any(np.abs(hs - y) < 1.2):
                    e += 1
        edge_cache[n] = e
        return e

    dist = {s: 0.0}
    prev = {s: None}
    kind = {s: "walk"}
    pq = [(hcost(s), s)]
    best = s
    seen = 0
    while pq:
        f, n = heapq.heappop(pq)
        if f > dist[n] + hcost(n) + 1e-6:
            continue
        seen += 1
        if hcost(n) < hcost(best):
            best = n
        if math.hypot(n[0] - gr, n[1] - gc) * res <= reach and abs(L[n] - gy) < 2.5:
            best = n
            break
        r, c, _l = n
        y = L[n]
        for dr, dc in nb8:
            rr, cc = r + dr, c + dc
            if not (0 <= rr < H and 0 <= cc < W):
                continue
            dd = math.hypot(dr, dc) * res
            for k in range(ML):
                ny = L[rr, cc, k]
                if np.isnan(ny) or ny < floor:
                    continue
                dy = ny - y
                if -1.2 <= dy <= step * dd / res:
                    cost, kd = dd, "walk"
                elif dy < -1.2 and dy > -12:
                    cost, kd = dd + 1.0 - dy * 0.2, "drop"
                else:
                    continue
                m = (rr, cc, k)
                cost += edge_pen * edgy(m) / 10
                nd = dist[n] + cost
                if nd < dist.get(m, 1e18):
                    dist[m] = nd
                    prev[m] = n
                    kind[m] = kd
                    heapq.heappush(pq, (nd + hcost(m), m))
        for dr, dc in nb8:
            for rad in (3, 4, 5, 6):
                rr, cc = r + dr * rad, c + dc * rad
                if not (0 <= rr < H and 0 <= cc < W):
                    continue
                for k in range(ML):
                    ny = L[rr, cc, k]
                    if np.isnan(ny) or ny < floor:
                        continue
                    dy = ny - y
                    if dy <= step or dy > jump:
                        continue
                    m = (rr, cc, k)
                    nd = (
                        dist[n]
                        + math.hypot(dr, dc) * rad * res
                        + JUMP_COST
                        + edge_pen * edgy(m) / 10
                    )
                    if nd < dist.get(m, 1e18):
                        dist[m] = nd
                        prev[m] = n
                        kind[m] = "jump"
                        heapq.heappush(pq, (nd + hcost(m), m))
        # leaps over a gap (a drop, deadly ground) to a floor 2 to 4 m away, no higher than 1 m
        for dr, dc in nb8:
            for rad in (4, 5, 6, 7, 8):
                rr, cc = r + dr * rad, c + dc * rad
                if not (0 <= rr < H and 0 <= cc < W):
                    continue
                gap = any(
                    not np.any(np.abs(L[r + dr * s, c + dc * s] - y) < 1.2) for s in range(1, rad)
                )
                if not gap:
                    continue
                for k in range(ML):
                    ny = L[rr, cc, k]
                    if np.isnan(ny) or ny < floor or not -3.0 <= ny - y <= 1.0:
                        continue
                    m = (rr, cc, k)
                    nd = (
                        dist[n]
                        + math.hypot(dr, dc) * rad * res
                        + JUMP_COST
                        + edge_pen * edgy(m) / 10
                    )
                    if nd < dist.get(m, 1e18):
                        dist[m] = nd
                        prev[m] = n
                        kind[m] = "jump"
                        heapq.heappush(pq, (nd + hcost(m), m))
    path = []
    n = best
    while n is not None:
        path.append((xmin + (n[1] + 0.5) * res, float(L[n]), zmin + (n[0] + 0.5) * res, kind[n]))
        n = prev[n]
    return path[::-1]


def waypoints(path, spacing=4.0):
    out = [path[0]]
    last = path[0]
    for i, p in enumerate(path[1:], 1):
        if p[3] in ("jump", "drop"):
            if out[-1] is not path[i - 1]:
                out.append(path[i - 1])
            out.append(p)
            last = p
            continue
        if math.hypot(p[0] - last[0], p[2] - last[2]) >= spacing or abs(p[1] - last[1]) > 1.5:
            out.append(p)
            last = p
    if out[-1] is not path[-1]:
        out.append(path[-1])
    return out


# The way to the precursor door, set by hand from where Jak stood in Vita3K (teleported there and
# dropped, then walked): the mesh lacks the plank bridge to the blue eco vent, and its ways past
# the rocks north of the meadow are under overhangs Jak can't pass. [x, y, z, kind], as waypoints():
# "jump" jumps up to that one, "drop" walks off a ledge. Past the thorns north of the meadow
# (x -1188.6..-1179.3, z 890.7..897.5) Jak walks their east edge; on the ledge at y 21 the way
# crosses between two of the thorn band's triangles (x -1203.5..-1191.8, z 862.9..870.5), the
# only gap that isn't under a rock.
DOOR_IN = [
    [-1183.5, 15.1, 906.1, "walk"],
    [-1181.4, 15.0, 902.4, "walk"],
    [-1181.4, 15.0, 897.8, "walk"],
    [-1180.0, 15.3, 893.2, "walk"],
    [-1177.7, 15.0, 888.4, "walk"],
    [-1181.0, 17.2, 879.4, "jump"],
    [-1183.0, 17.0, 876.0, "walk"],
    [-1192.0, 19.9, 878.0, "jump"],
    [-1199.0, 21.3, 875.0, "jump"],
    [-1199.0, 21.3, 868.5, "walk"],
    [-1197.9, 21.5, 864.6, "walk"],
    [-1196.7, 22.1, 860.8, "walk"],
    [-1195.2, 22.2, 857.4, "walk"],
    [-1208.0, 25.5, 858.0, "jump"],
    [-1214.5, 25.1, 857.7, "walk"],
    [-1221.0, 27.2, 860.0, "jump"],
    [-1230.0, 27.5, 864.0, "walk"],
    [-1240.0, 27.1, 868.0, "walk"],
    [-1242.0, 27.3, 873.0, "walk"],
    [-1248.0, 27.2, 875.0, "walk"],
    [-1254.0, 27.1, 872.0, "walk"],
    [-1260.0, 27.1, 870.0, "walk"],
    [-1266.0, 27.3, 869.0, "walk"],
    [-1268.0, 27.5, 867.2, "walk"],
    [-1273.0, 29.2, 865.0, "jump"],  # onto the bridge
    [-1278.0, 29.9, 863.0, "walk"],
    [-1284.0, 29.9, 862.0, "walk"],
    [-1290.0, 29.9, 860.5, "walk"],
    [-1300.0, 29.9, 856.0, "walk"],
]
# from the vent back over the bridge, through the door (it opens within 8 m of Jak with blue eco
# and stays open), down to the cell
DOOR_CELL = [
    [-1300.0, 29.9, 856.0, "walk"],
    [-1290.0, 29.9, 860.5, "walk"],
    [-1284.0, 29.9, 862.0, "walk"],
    [-1278.0, 29.9, 863.0, "walk"],
    [-1272.0, 29.2, 865.0, "walk"],
    [-1266.0, 27.3, 869.0, "walk"],
    [-1260.0, 27.1, 870.0, "walk"],
    [-1254.0, 27.1, 872.0, "walk"],
    [-1248.0, 27.2, 875.0, "walk"],
    [-1246.0, 27.0, 877.6, "walk"],
    [-1246.0, 27.0, 882.5, "walk"],
    [-1246.0, 26.8, 887.6, "walk"],
    [-1246.0, 24.2, 894.6, "walk"],
]
# back the way he came to the meadow (the pit's drop leads into a pond Jak can't climb out of)
DOOR_OUT = [
    [-1246.0, 24.2, 894.6, "walk"],
    [-1246.0, 26.8, 887.6, "walk"],
    [-1246.0, 27.0, 882.5, "walk"],
    [-1246.0, 27.0, 877.6, "walk"],
    [-1240.0, 27.1, 870.0, "walk"],
    [-1230.0, 27.5, 864.0, "walk"],
    [-1221.0, 27.2, 860.0, "walk"],
    [-1210.0, 25.5, 858.0, "drop"],
    [-1201.0, 22.3, 857.5, "drop"],
    [-1195.2, 22.2, 857.4, "walk"],
    [-1196.7, 22.1, 860.8, "walk"],
    [-1197.9, 21.5, 864.6, "walk"],
    [-1199.0, 21.3, 868.5, "walk"],
    [-1199.0, 21.3, 872.0, "walk"],
    [-1198.4, 21.3, 875.2, "walk"],
    [-1192.0, 19.9, 878.0, "drop"],
    [-1186.0, 17.0, 876.0, "drop"],
    [-1181.0, 17.2, 879.4, "walk"],
    [-1177.7, 15.0, 888.4, "drop"],
    [-1180.0, 15.3, 893.2, "walk"],
    [-1181.4, 15.0, 897.8, "walk"],
    [-1181.4, 15.0, 902.4, "walk"],
    [-1183.5, 15.1, 906.1, "walk"],
]
# The cliff's way, set by hand from where Jak stood in Vita3K, mostly a player's route
# (vita/scripts/replays/jak-vita-route.txt's positions): from the door's cell down into the pond
# (the player jumped onto its floating pontoons, which Jak missed in 1 jump of 3), out onto the
# shore, up pillars to the ledge at 28 m and its ramp, over thorns onto a box, a duck jump (a
# crouch and x: up to 7 m, the double jump makes 6) from the step at 45 m to the ledge at 52 m,
# then two running jumps over gaps to the cell. Kinds as DOOR_IN's, and: "out" swims to that
# point and jumps out toward the next one (only if Jak is in the water); "high" is the duck jump;
# "leap" runs at it and jumps within `from` meters (a double jump); a "jump" with "double" tries
# double jumps first; "r" is how close a "walk" gets before it turns to the next one (1.6 m).
CLIFF_IN = [
    [-1245.6, 24.0, 904.5, "walk"],
    [-1249.0, 14.0, 912.0, "drop"],
    [-1259.0, 14.0, 919.5, "out"],
    [-1273.5, 17.3, 923.5, "walk"],
    [-1271.0, 22.1, 927.0, "jump"],
    [-1265.5, 24.9, 931.0, "jump"],
    [-1268.5, 27.9, 936.5, "jump", {"double": True}],
    [-1272.0, 28.3, 937.5, "walk"],
    [-1276.0, 29.3, 934.0, "walk"],
    [-1279.5, 30.6, 932.2, "walk"],
    [-1283.3, 32.4, 927.8, "walk"],
    [-1290.6, 33.4, 925.3, "walk"],
    [-1294.6, 33.0, 925.7, "walk"],
    [-1301.3, 35.9, 925.4, "jump"],
    [-1309.1, 36.2, 931.1, "walk"],
    [-1311.1, 38.8, 940.4, "walk"],
    [-1315.3, 40.5, 948.5, "walk"],
    # over the thorns on the ledge at 40 m (x -1324.3..-1311, z 951.4..957.7: they throw Jak up
    # and hurt him; a vita:play run died there) onto the box at 42.9 m, then to the step at 45 m
    [-1316.8, 40.4, 947.0, "walk", {"r": 0.8}],
    [-1317.0, 42.9, 959.0, "leap", {"from": 6.5}],
    [-1323.8, 44.9, 960.6, "jump"],
    [-1324.0, 52.3, 964.5, "high"],
    [-1321.3, 52.3, 966.0, "walk"],
    [-1320.0, 51.2, 980.7, "leap", {"from": 8.5}],
    [-1320.5, 51.2, 980.5, "walk"],
    [-1310.2, 52.7, 985.1, "leap", {"from": 6.0}],
    [-1306.4, 52.4, 988.7, "walk"],
]
# from the cliff's cell down on the blue eco platform (the fall from the top hurts or kills Jak):
# blue eco from the cluster next to it, then "ride" waits for the platform at the top, steps on
# and rides it down to the beach
CLIFF_DOWN = [
    [-1303.6, 52.3, 990.5, "walk"],
    [-1300.0, 52.3, 996.0, "walk"],
    [-1298.9, 52.3, 997.1, "walk"],
    [-1299.0, 52.3, 1009.0, "ride", {"on": "plat-eco-62", "to": 14.5}],
    [-1308.4, 7.0, 1048.8, "drop"],
]
# (kind, target, grid, hand-set waypoints, plan from the last of them to the target)
DOOR = [
    ("vent", "ecovent-245", "walls", DOOR_IN, False),
    ("cell", "fuel-cell-53", "walls", DOOR_CELL, False),
]
CLIFF = [
    ("cell", "fuel-cell-54", "walls", CLIFF_IN, False),
    ("walk", "the switch", "walls", CLIFF_DOWN, True),
]
# without the cliff: from the door's cell back the way Jak came
NO_CLIFF = [("walk", "the switch", "walls", DOOR_OUT, True)]


def training(obj: str, out: pathlib.Path, cliff: bool = True) -> None:
    """Geyser Rock's course: the cell on the path, the seven scout fly crates, the blue eco vent,
    the precursor door's cell, the cliff's cell (unless not cliff), then the warp gate's switch."""
    actors = ROOT / "decompiler_out/jak1/entities/training-actors.json"
    walls = build(obj)
    open_ = build(obj, no_walls=True)
    for g in (walls, open_):
        # the thorn trench by the blue eco on the way north: logs along it block the ways the
        # mesh shows through it (Jak stuck there, or thrown onto the thorns, in Vita3K), so the
        # route goes over the rocks east of it
        avoid(*g, (-1200.0, -1170.0), (885.0, 905.0), 16.5)
    grids = {
        k: (block_actors(g[0], g[1], g[2], g[3], actors), *g[1:])
        for k, g in (("walls", walls), ("open", open_))
    }
    acts = {a["lump"]["name"]: a["trans"][:3] for a in json.loads(actors.read_text())}
    start = (-1316.8, 6.85, 1057.7)  # the training-start continue point
    places = {"the beach": start, "the switch": (-1312.0, 6.7, 1059.1)}
    crates = [
        "crate-2955",
        "crate-2956",
        "crate-2960",
        "crate-2957",
        "crate-2959",
        "crate-2958",
        "crate-2961",
    ]
    stops = [("cell", "fuel-cell-55", "walls", None, True)]
    stops += [("crate", c, "walls", None, True) for c in crates]
    stops += DOOR + (CLIFF if cliff else NO_CLIFF)
    legs = []
    prev = start
    for kind, what, g, hand, plan_after in stops:
        L, xmin, zmin, res = grids[g]
        goal = places.get(what) or acts[what]
        if kind == "cell":  # the cell floats over the ground
            goal = (goal[0], goal[1] - 2.0, goal[2])
        # a crate stands on its spot: near it is enough
        reach = 2.2 if kind == "crate" else 1.0
        wps = []
        if hand:
            if math.dist(prev, hand[0][:3]) > 1.0:
                wps = waypoints(astar(L, xmin, zmin, res, prev, hand[0][:3]))[:-1]
            wps += [list(w) for w in hand]
            if plan_after:
                wps += waypoints(astar(L, xmin, zmin, res, hand[-1][:3], goal, reach=reach))[1:]
        else:
            wps = waypoints(astar(L, xmin, zmin, res, prev, goal, reach=reach))
        print(f"{kind} {what}: {len(wps)} waypoints, ends {[round(v, 1) for v in wps[-1][:3]]}")
        legs.append(
            {
                "kind": kind,
                "target": what,
                "goal": [round(v, 2) for v in goal],
                "wps": [[round(w[0], 1), round(w[1], 1), round(w[2], 1), *w[3:]] for w in wps],
            }
        )
        prev = wps[-1][:3]
    out.write_text(json.dumps(legs, separators=(",", ":")))


def main() -> None:
    args = sys.argv[1:]
    if args[:1] == ["grid"]:
        L, xmin, zmin, res = build(args[1], no_walls="--no-walls" in args)
        np.savez_compressed(args[2], L=L, xmin=xmin, zmin=zmin, res=res)
        print(L.shape, int(np.isfinite(L).sum()), "floors")
    elif args[:1] == ["path"]:
        d = np.load(args[1])
        a = [float(v) for v in args[2:8]]
        L = d["L"]
        xmin, zmin, res = float(d["xmin"]), float(d["zmin"]), float(d["res"])
        if "--actors" in args:
            L = block_actors(L, xmin, zmin, res, args[args.index("--actors") + 1])
        for w in waypoints(astar(L, xmin, zmin, res, a[0:3], a[3:6])):
            print(f"{w[0]:.1f} {w[1]:.1f} {w[2]:.1f} {w[3]}")
    elif args[:1] == ["training"]:
        out = (
            pathlib.Path(args[args.index("--out") + 1])
            if "--out" in args
            else (ROOT / "vita/scripts/training-route.json")
        )
        training(args[1], out, cliff="--no-cliff" not in args)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()

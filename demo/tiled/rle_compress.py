import sys
from argparse import ArgumentParser
from pathlib import Path
from json    import load
from xml.etree import ElementTree

base        : Path = Path(__file__).resolve().parent   # runs from any cwd (the build calls it)
tmx_path    : Path = base / "tilemaps"   # Tiled's own maps, read directly
input_path  : Path = base / "exports"    # .tmj exports, used only when no .tmx exists
output_path : Path = base / "include"


FLIP_MASK : int = 0x1FFFFFFF   # strips Tiled's H/V/D flip flags from a GID


def decode_gids(raw_data: list[int], firstgids: list[int]) -> list[int]:
    """Tiled stores 1-based *global* tile ids (GID = local id + tileset
    firstgid); an empty cell is GID 0.  Convert each to the engine's 0-based
    metatile id by subtracting the owning tileset's firstgid.  Empty cells map
    to metatile 0 (air)."""
    out : list[int] = []
    for gid in raw_data:
        gid &= FLIP_MASK
        if gid == 0:
            out.append(0)
            continue
        for fg in firstgids:          # firstgids sorted high->low
            if gid >= fg:
                out.append(gid - fg)
                break
        else:
            out.append(0)
    return out


def column_major(raw_data: list[int], height: int) -> list[int]:
    """Tiled stores rows; the engine reads columns top-to-bottom, so transpose
    the flat row-major buffer into column-major order."""
    width : int = len(raw_data) // height
    out   : list[int] = []
    for x in range(width):
        out.extend(raw_data[x::width])
    return out


def column_dictionary(tile_data: list[int], height: int) -> tuple[list[tuple[int, ...]], list[int]]:
    """Split a column-major plane into its distinct columns (first-seen order)
    and, per column, the index of its entry."""
    entries : dict[tuple[int, ...], int] = {}
    index   : list[int] = []
    for x in range(0, len(tile_data), height):
        col = tuple(tile_data[x:x + height])
        index.append(entries.setdefault(col, len(entries)))
    return list(entries), index


# Static column tokens, one byte PPPP LLLL:
#   P = 0:    a run of L + 1 (L = 15: the next byte is the length), then its tile.
#   P = 1-15: pattern P - 1 of the level's table, its stretch run L + 1 long.
# A pattern is up to 4 (tile, length) pairs, 8 bytes; length 0xFF marks the
# stretch run, 0 ends a short pattern.
PAT_MAX       = 15
PAT_PAIRS     = 4
PAT_STRETCH   = 0xFF
STRETCH_MAX   = 16


def runs_of(col: tuple[int, ...]) -> list[tuple[int, int]]:
    out : list[list[int]] = []
    for v in col:
        if out and out[-1][0] == v:
            out[-1][1] += 1
        else:
            out.append([v, 1])
    return [(t, n) for t, n in out]


Pattern = tuple[tuple[int, int | None], ...]   # (tile, length); None is the stretch


def pattern_fits(p: Pattern, rr: list[tuple[int, int]], i: int) -> bool:
    if i + len(p) > len(rr):
        return False
    for (pt, pn), (rt, rn) in zip(p, rr[i:i + len(p)]):
        if pt != rt or (rn > STRETCH_MAX if pn is None else pn != rn):
            return False
    return True


def tokenise(rr: list[tuple[int, int]], pats: list[Pattern]) -> list[int]:
    """Greedy: the longest pattern that fits, else a plain run."""
    out : list[int] = []
    i = 0
    while i < len(rr):
        best = max((k for k, p in enumerate(pats) if pattern_fits(p, rr, i)),
                   key=lambda k: len(pats[k]), default=None)
        if best is not None:
            p = pats[best]
            out.append((best + 1) << 4 | (rr[i + [n for _, n in p].index(None)][1] - 1))
            i += len(p)
            continue
        t, n = rr[i]
        out += [n - 1, t] if n <= 15 else [0x0F, n, t]
        i += 1
    return out


def pick_patterns(entries: list[list[tuple[int, int]]]) -> list[Pattern]:
    """Up to 15 patterns, each the one that saves the most bytes at the time."""
    seen : dict[Pattern, int] = {}
    for rr in entries:
        for k in range(2, PAT_PAIRS + 1):
            for i in range(len(rr) - k + 1):
                seq = rr[i:i + k]
                for s in range(k):
                    if seq[s][1] <= STRETCH_MAX and all(n < PAT_STRETCH for j, (_, n) in enumerate(seq) if j != s):
                        p = tuple((t, None if j == s else n) for j, (t, n) in enumerate(seq))
                        seen[p] = seen.get(p, 0) + 1
    cands = sorted((p for p, c in seen.items() if c > 1), key=lambda p: -seen[p])[:300]
    size  = lambda ps: sum(len(tokenise(rr, ps)) for rr in entries) + 8 * len(ps)
    pats : list[Pattern] = []
    cost = size(pats)
    while len(pats) < PAT_MAX:
        best, best_cost = None, cost
        for p in cands:
            if p not in pats and (c := size(pats + [p])) < best_cost:
                best, best_cost = p, c
        if best is None:
            break
        pats.append(best)
        cost = best_cost
    return pats


def detokenise(tok: list[int], pats: list[Pattern]) -> list[int]:
    """The engine's decode, to check the export round-trips."""
    out : list[int] = []
    i = 0
    while i < len(tok):
        b = tok[i]; i += 1
        if b >> 4:
            for t, n in pats[(b >> 4) - 1]:
                out += [t] * ((b & 15) + 1 if n is None else n)
        else:
            n = (b & 15) + 1
            if n == 16:
                n = tok[i]; i += 1
            out += [tok[i]] * n; i += 1
    return out


def rle(tile_data: list[int]) -> tuple[str, str]:
    """Run-length encode into parallel (tiles, lengths) streams.  A run is
    capped at 0xff so each length fits one byte; returns comma-joined hex."""
    out_c_list : list[str] = []
    out_s_list : list[str] = []

    ctx  : int = tile_data[0]
    size : int = 0

    for v in tile_data:
        if v != ctx or size == 0xff:
            out_c_list.append(f"0x{ctx:02x}")
            out_s_list.append(f"0x{size:02x}")
            ctx = v
            size = 0
        size += 1

    out_c_list.append(f"0x{ctx:02x}")
    out_s_list.append(f"0x{size:02x}")

    return ", ".join(out_c_list), ", ".join(out_s_list)


def rle_dynamic(tile_data: list[int]) -> tuple[str, str, int]:
    """RLE the dynamic plane, but ONLY merge air (0x00).  Every non-air tile is
    emitted as its own length-1 run.

    Why air-only: a dynamic tile is consumed by blanking the RUN that owns it
    (RemoveDynamic sets DynData[run]=0), so the run is the removal granularity.
    If adjacent coins shared one run, eating one would erase the whole run --
    every coin touching it.  Air is never consumed, so it compresses freely.

    The summed lengths still equal the cell count (one length-1 run per non-air
    cell, run-merged air otherwise), so a DynamicCursor stays in lockstep with
    the static Cursor cell-for-cell.  Returns (tiles, lengths, run_count)."""
    out_c_list : list[str] = []
    out_s_list : list[str] = []

    i : int = 0
    n : int = len(tile_data)
    while i < n:
        v = tile_data[i]
        if v == 0:                       # merge a run of air (cap at 0xff)
            size = 0
            while i < n and tile_data[i] == 0 and size < 0xff:
                size += 1
                i += 1
            out_c_list.append("0x00")
            out_s_list.append(f"0x{size:02x}")
        else:                            # one consumable tile -> one length-1 run
            out_c_list.append(f"0x{v:02x}")
            out_s_list.append("0x01")
            i += 1

    return ", ".join(out_c_list), ", ".join(out_s_list), len(out_c_list)


def pick_layers(layers: list[dict]) -> tuple[dict, dict]:
    """Return (static, dynamic) layers.  Prefer matching by Tiled layer name;
    if the layers are unnamed, presume first = static, second = dynamic."""
    by_name = {l.get("name", "").lower(): l for l in layers if l.get("name")}
    if "static" in by_name and "dynamic" in by_name:
        return by_name["static"], by_name["dynamic"]
    return layers[0], layers[1]


def load_tmx(path: Path) -> dict:
    """Read a .tmx into the same shape as a .tmj: width, height, tilesets
    (firstgid only) and layers (name + flat CSV data)."""
    root = ElementTree.parse(path).getroot()
    layers = []
    for layer in root.iter("layer"):
        data = layer.find("data")
        if data is None or data.get("encoding") != "csv":
            raise ValueError(f"{path.name}: layer '{layer.get('name')}' is not CSV-encoded")
        layers.append({"name": layer.get("name", ""),
                       "data": [int(v) for v in data.text.replace("\n", "").split(",") if v.strip()]})
    return {"width": int(root.get("width")), "height": int(root.get("height")),
            "tilesets": [{"firstgid": int(t.get("firstgid"))} for t in root.iter("tileset")],
            "layers": layers}


def tile_classes(tmx: Path) -> dict[int, tuple[str, dict[str, str]]]:
    """GID -> (class, properties) for every typed tile in the map's tilesets."""
    out : dict[int, tuple[str, dict[str, str]]] = {}
    root = ElementTree.parse(tmx).getroot()
    for ts in root.iter("tileset"):
        first = int(ts.get("firstgid"))
        node = ElementTree.parse(tmx.parent / ts.get("source")).getroot() if ts.get("source") else ts
        for tile in node.iter("tile"):
            props = {p.get("name"): p.get("value") for p in tile.iter("property")}
            out[first + int(tile.get("id"))] = (tile.get("type") or tile.get("class") or "", props)
    return out


SPAWN_FACE_LEFT = 1   # levels.hpp kSpawnFaceLeft
H_FLIP          = 0x80000000


def load_spawns(tmx: Path, players: int) -> list[tuple[int, int, int]]:
    """Sprite top-left (map px, HUD excluded) and load flags per player, from PlayerSpawn
    objects. Tile objects and points mark the feet: bottom-centre (actors.tsx objectalignment).
    A horizontally flipped tile object faces left."""
    classes = tile_classes(tmx)
    found : dict[int, tuple[int, int, int]] = {}
    for obj in ElementTree.parse(tmx).getroot().iter("object"):
        raw = int(obj.get("gid", "0"))
        gid = raw & FLIP_MASK
        cls, props = classes.get(gid, ("", {}))
        cls   = obj.get("type") or obj.get("class") or cls
        props = {**props, **{p.get("name"): p.get("value") for p in obj.iter("property")}}
        if cls != "PlayerSpawn":
            continue
        x, y = float(obj.get("x")), float(obj.get("y"))
        if gid == 0 and obj.find("point") is None:   # a rectangle: x, y is the sprite's top-left
            tl = (x, y)
        else:                                        # tile object or point: bottom-centre of a 16px sprite
            tl = (x - 8, y - 16)
        flags = SPAWN_FACE_LEFT if raw & H_FLIP else 0
        found[int(props.get("player", "1"))] = (round(tl[0]), round(tl[1]), flags)

    if 1 not in found:
        print(f"  WARNING: {tmx.stem} has no player 1 PlayerSpawn; spawning at 0,0")
        found[1] = (0, 0, 0)
    for n in range(2, players + 1):
        if n not in found:
            print(f"  WARNING: {tmx.stem} has no player {n} PlayerSpawn; using player 1's")
            found[n] = found[1]
    return [found[n] for n in range(1, players + 1)]


def __main__() -> None:
    args = ArgumentParser(description="Export Tiled levels to C initialiser lists.")
    args.add_argument("--multiplayer", type=Path, metavar="DIR",
                      help="also export player 2's spawn, to DIR/<level>_spawn (per build: "
                           "include/ keeps the one-player spawn every system can use)")
    args.add_argument("--dyn-capacity", type=int, required=True, metavar="RUNS",
                      help="dynamic-plane run cap (DYN_RUN_CAPACITY); a level over it fails the export")
    opts = args.parse_args()
    if opts.multiplayer:
        opts.multiplayer.mkdir(parents=True, exist_ok=True)

    maps : list[Path] = sorted(tmx_path.glob("*.tmx")) or sorted(input_path.glob("*.tmj"))

    if maps:
        print("found files: " + "".join(f"{m.name}\n" for m in maps))
    else:
        print("no tmx or tmj files found")
        return

    over_cap : list[str] = []
    for tmj in maps:
        if tmj.suffix == ".tmx":
            tmj_content = load_tmx(tmj)
        else:
            with open(tmj, "r") as f:
                tmj_content = load(f)

        height : int = tmj_content["height"]
        width  : int = tmj_content["width"]
        static, dynamic = pick_layers(tmj_content["layers"])

        # Tileset firstgids, sorted high->low so the first <= a GID owns it.
        firstgids = sorted((t["firstgid"] for t in tmj_content["tilesets"]),
                           reverse=True)

        st = column_major(decode_gids(static["data"], firstgids), height)
        dt = column_major(decode_gids(dynamic["data"], firstgids), height)

        # Static plane: a column dictionary.  Each distinct column is stored
        # once, as tokens, and the level is one u8 index per column.
        st_dict, st_cols = column_dictionary(st, height)
        if len(st_dict) > 256:
            print(f"error: {tmj.name}: {len(st_dict)} distinct columns, over the "
                  f"256 a u8 index can name", file=sys.stderr)
            over_cap.append(tmj.name)
            continue
        entry_runs = [runs_of(c) for c in st_dict]
        pats       = pick_patterns(entry_runs)
        st_tokens : list[int] = []
        st_offs   : list[int] = []
        for col, rr in zip(st_dict, entry_runs):
            tok = tokenise(rr, pats)
            assert detokenise(tok, pats) == list(col), f"{tmj.name}: static tokens do not round-trip"
            st_offs.append(len(st_tokens))
            st_tokens += tok
        pat_bytes : list[int] = []
        for p in pats:
            pairs = [(t, PAT_STRETCH if n is None else n) for t, n in p]
            pairs += [(0, 0)] * (PAT_PAIRS - len(pairs))
            pat_bytes += [v for pair in pairs for v in pair]
        st_flat = ", ".join(f"0x{v:02x}" for v in st_tokens)
        st_idx  = ", ".join(f"0x{i:02x}" for i in st_cols)
        st_off  = ", ".join(str(o) for o in st_offs)
        st_pat  = ", ".join(f"0x{v:02x}" for v in pat_bytes) or "0x00"   # no empty arrays

        # Dynamic plane: air-only RLE so each consumable tile is its own run.
        dt_c, dt_s, dyn_runs = rle_dynamic(dt)

        # DynData[] is a fixed RAM pool, one byte per run: over the cap is an
        # error, and that level's outputs are left unwritten.
        if dyn_runs > opts.dyn_capacity:
            print(f"error: {tmj.name}: dynamic plane has {dyn_runs} runs, over "
                  f"DYN_RUN_CAPACITY ({opts.dyn_capacity}); thin the layer or raise "
                  f"DYN_RUN_CAPACITY", file=sys.stderr)
            over_cap.append(tmj.name)
            continue
        st_bytes = len(st_tokens) + 2 * len(st_offs) + width + max(len(pat_bytes), 1)
        print(f"  {tmj.stem}: {dyn_runs} dynamic runs (cap {opts.dyn_capacity}), "
              f"static {len(st_dict)} distinct columns, {len(pats)} patterns: "
              f"{st_bytes} bytes of {width*height} flat")

        outputs = {
            f"{tmj.stem}_st": st_flat, # static: distinct columns, as tokens
            f"{tmj.stem}_so": st_off,  # static: each column's token offset
            f"{tmj.stem}_sc": st_idx,  # static: per level column, its dictionary index
            f"{tmj.stem}_sp": st_pat,  # static: pattern table, 8 bytes a pattern
            f"{tmj.stem}_dt": dt_c,    # dynamic tiles (air-only RLE)
            f"{tmj.stem}_dl": dt_s,    # dynamic lengths
            f"{tmj.stem}_h":  str(height),   # rows per column: the level's height
        }

        # Spawns: one "x, y, flags," row per player; x, y the sprite top-left in map px.
        spawns = load_spawns(tmj, 2 if opts.multiplayer else 1) if tmj.suffix == ".tmx" else [(0, 0, 0)]
        pairs  = [f"{x}, {y}, {f},\n" for x, y, f in spawns]
        files  = [(output_path / name, body) for name, body in outputs.items()]
        files.append((output_path / f"{tmj.stem}_spawn", pairs[0]))
        if opts.multiplayer:
            files.append((opts.multiplayer / f"{tmj.stem}_spawn", "".join(pairs)))

        for out, body in files:
            if out.exists() and out.read_text() == body:
                continue   # untouched, so levels.cpp isn't recompiled
            out.write_text(body)

    if over_cap:
        sys.exit(f"level export failed: {', '.join(over_cap)} over DYN_RUN_CAPACITY")


if __name__ == "__main__":
    __main__()

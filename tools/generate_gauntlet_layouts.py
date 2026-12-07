#!/usr/bin/env python3
"""Regenerates the room layout tables in sql/ (one hand-tuned shape per room).

The game itself only reads the CSV files. This tool is how they were authored and
is only needed to change them. It uses no randomness: the same script always writes
the same files, so every play-through has the same rooms.

    python3 tools/generate_gauntlet_layouts.py            # rewrite the tables
    python3 tools/generate_gauntlet_layouts.py --preview  # also print every room

Each of the ten zones has its own family of shapes, and each of its ten rooms a
variant of it. Exits, equipment, obstacles and hazards are then placed on the shape.
The script stops if a room breaks a rule the game relies on, if a restart would make a
room harder on either route (slot order or nearest piece first), or if a room could not
be finished by a Swift (80 health) player wandering a quarter more than needed.
"""
import csv
import heapq
import os
import re
import sys

SQL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "sql")
MAX_WIDTH, MAX_HEIGHT = 17, 9
MAX_HEALTHS = {"Swift": 80, "Balanced": 100, "Steadfast": 130}
HAZARD_DAMAGE = 3
REACH_BY_ROOM = [(91, (12, 22, 6, 7)), (81, (7, 14, 3, 4)), (71, (6, 13, 3, 3)), (61, (6, 12, 2, 3)), (51, (9, 14, 4, 4)), (1, (5, 11, 2, 3))]
DETOUR_LIMITS = (2, 4, 6, 8, 12, 99)  # Tightest first: obstacles should barely lengthen any walk near the door
DETOUR_SAMPLE_REACH = 8
WANDER_MARGIN = 0.25  # Every room must be winnable with this share of extra moves, on the lowest maximum health
ROUTE_ORDERS = ("slot", "nearest")  # Collecting in slot order, and always taking the nearest piece
HEAL_BASE, HEAL_PER_TYPE = 5, 2  # Keep in step with Gauntlet::kHealBase and kHealPerType
SIDES = {"north": (0, -1), "east": (1, 0), "south": (0, 1), "west": (-1, 0)}
OPPOSITE = {"north": "south", "south": "north", "east": "west", "west": "east"}
STEPS = [(dx, dy) for dy in (-1, 0, 1) for dx in (-1, 0, 1) if dx or dy]


def box(x0, y0, x1, y1):
    return {(x, y) for x in range(x0, x1 + 1) for y in range(y0, y1 + 1)}


def union(*boxes):
    floor = set()
    for corners in boxes:
        floor |= box(*corners)
    return floor


def mirrored(floor, flip_x=False, flip_y=False):
    width = max(x for x, _ in floor)
    height = max(y for _, y in floor)
    return {(width - x if flip_x else x, height - y if flip_y else y) for x, y in floor}


# The first room is laid out by hand as a gentle introduction: door ahead, entry behind.
FIRST_ROOM_ROWS = [
    "###.......###",
    "##.........##",
    ".............",
    ".............",
    ".............",
    "##.........##",
    "###.......###",
]
FIRST_ROOM_PLAN = {
    "door": (6, 0), "door_side": "north", "entry": (6, 6), "entry_side": "south", "obstacles": [],
    "ei": [(2, 2), (10, 2), (4, 3), (8, 3), (6, 3)],
    "r": [(2, 4), (10, 4), (4, 5), (8, 5), (6, 2)],
    "hazards": [(6, 5), (3, 3), (9, 3)],
}


def alcove_hall(i):
    """Hall of Echoes: a long hall with alcoves that grow along the zone."""
    if i == 0:
        return {(x, y) for y, row in enumerate(FIRST_ROOM_ROWS) for x, tile in enumerate(row) if tile == "."}
    width = 9 + i * 8 // 9
    floor = box(0, 2, width - 1, 4)
    spacing = 3 + i % 3
    for x in range(1 + i % 2, width - 1, spacing):
        floor |= box(x, 0 if i > 4 else 1, x + 1, 1)
    for x in range(1 + spacing // 2, width - 1, spacing):
        floor |= box(x, 5, x + 1, 6 if i > 2 else 5)
    return floor


def zigzag(i):
    """Ember Corridor: a thick band that bends like a crack in the floor."""
    width = 13 + i % 5
    period = 3 + i % 4
    amplitude = 2 + i % 4
    thickness = 3 + (i // 3) % 2
    floor = set()
    for x in range(width):
        phase = (x + i) % (2 * period)
        wave = phase if phase < period else 2 * period - phase
        top = wave * amplitude // period
        floor |= box(x, top, x, top + thickness - 1)
    return floor


def gallery(i):
    """Gallery of Masks: wings built from overlapping galleries."""
    shapes = [
        [(5, 0, 8, 8), (0, 3, 13, 5)],                                 # plus
        [(0, 0, 13, 2), (5, 0, 8, 8)],                                 # T
        [(0, 0, 3, 8), (10, 0, 13, 8), (0, 3, 13, 5)],                 # H
        [(0, 0, 3, 8), (11, 0, 14, 8), (0, 6, 14, 8)],                 # U
        [(0, 0, 3, 8), (0, 0, 12, 2), (0, 3, 8, 5), (0, 6, 12, 8)],    # E
        [(0, 0, 14, 2), (6, 0, 9, 5), (0, 5, 15, 7)],                  # I
        [(0, 0, 8, 2), (6, 0, 9, 8), (6, 6, 15, 8)],                   # S
        [(0, 3, 15, 5), (2, 0, 5, 8), (10, 0, 13, 8)],                 # double cross
        [(0, 0, 4, 8), (0, 0, 12, 3), (8, 0, 12, 6)],                  # hook
        [(0, 6, 15, 8), (0, 0, 3, 8), (6, 2, 9, 8), (12, 0, 15, 8)],   # comb
    ]
    return union(*shapes[i])


def wastes(i):
    """Grey Wastes: a ragged, eroded plain."""
    left = [3, 1, 0, 2, 0, 1, 3, 0, 2]
    right = [2, 0, 3, 1, 0, 2, 0, 3, 1]
    width = 13 + i % 4
    height = 7 + i % 3
    floor = set()
    for y in range(height):
        start = left[(y + i * 2) % len(left)]
        end = width - 1 - right[(y + i * 3) % len(right)]
        floor |= box(start, y, end, y)
    return floor


def council(i):
    """Council Chamber: round rooms, some around a central table."""
    radius_x = 6 + i % 3
    radius_y = 3 + (i + 1) % 2
    center_x, center_y = radius_x, radius_y
    floor = set()
    for y in range(2 * radius_y + 1):
        for x in range(2 * radius_x + 1):
            dx, dy = (x - center_x) / (radius_x + 0.5), (y - center_y) / (radius_y + 0.5)
            if dx * dx + dy * dy <= 1:
                floor.add((x, y))
    table_x = 1 + i % 4
    table_y = 0 if i == 3 else i % 2  # Room 44's ring holds seven obstacles, so it needs wider corridors
    if i >= 2:
        floor -= box(center_x - table_x, center_y - table_y, center_x + table_x, center_y + table_y)
    return floor


def stair(i):
    """Broken Stair: treads that climb diagonally across the room."""
    height = 7 + i % 3
    tread = 6 + i % 4
    rise = 1 + i % 2
    group = 1 + (i // 2) % 2
    floor = set()
    for y in range(height):
        offset = min((y // group) * rise, MAX_WIDTH - tread)
        floor |= box(offset, y, offset + tread - 1, y)
    return floor


def maze(i):
    """Shifting Maze: an open hall broken up by pinwheeling walls."""
    width, height = 15 + i % 3, 9
    floor = box(0, 0, width - 1, height - 1)
    arm = 2 + i % 3
    mid_x, mid_y = width // 2, height // 2
    turn = i % 4
    arms = [
        box(mid_x, mid_y - arm, mid_x, mid_y),
        box(mid_x, mid_y, mid_x + arm, mid_y),
        box(mid_x, mid_y, mid_x, mid_y + arm),
        box(mid_x - arm, mid_y, mid_x, mid_y),
    ]
    for offset in range(3):
        floor -= arms[(turn + offset) % 4]
    spacing = 4 + i % 2
    for x in range(2 + i % 2, width - 2, spacing):
        if abs(x - mid_x) > 2:
            floor -= box(x, 2, x, 2 + (x + i) % 2)
            floor -= box(x, height - 4 + (x + i) % 2, x, height - 3)
    return floor


def gates(i):
    """Gate of Trials: chambers joined by narrow gates."""
    gate = 2 + i % 2
    if i % 5 == 0:
        return union((0, 0, 5, 8), (11, 0, 16, 8), (5, 3, 11, 3 + gate))
    if i % 5 == 1:
        return union((0, 0, 4, 8), (6, 0, 10, 8), (12, 0, 16, 8), (4, 1, 6, gate), (10, 8 - gate, 12, 7))
    if i % 5 == 2:
        return union((0, 0, 16, 2), (0, 6, 16, 8), (7, 2, 6 + gate, 6))
    if i % 5 == 3:
        floor = set()  # An hourglass
        for y in range(9):
            half = min(8, max(gate, abs(y - 4) * 2 + 1))
            floor |= box(8 - half, y, 8 + half - 1, y)
        return floor
    return union((0, 0, 6, 4), (10, 4, 16, 8), (6, 2, 10, 1 + gate), (8, 2, 7 + gate, 6))


def archive(i):
    """Silent Archive: rows of shelves with gaps to slip through."""
    width, height = 15 + i % 3, 9
    floor = box(0, 0, width - 1, height - 1)
    if i % 2:
        for column, x in enumerate(range(2, width - 2, 3 + i % 2)):
            floor -= box(x, 1 if column % 2 else 0, x, height - 3 if column % 2 else height - 3 + (i % 3 == 0))
    else:
        for row, y in enumerate(range(2, height - 1, 3)):
            margin = 2 + (i // 2) % 2
            floor -= box(margin if row % 2 else 0, y, width - 1 if row % 2 else width - 1 - margin, y)
    return floor


def summit(i):
    """Summit of Embers: peaks that rise and narrow towards the top."""
    if i == 9:
        floor = set()  # The final summit: a great diamond
        for y in range(9):
            half = 8 - abs(y - 4) * 2
            floor |= box(8 - half, y, 8 + half, y)
        return floor
    width = 13 + i % 5
    height = 7 + i % 3
    peaks = 1 + i % 3
    floor = set()
    for peak in range(peaks):
        center = (2 * peak + 1) * (width - 1) // (2 * peaks)
        spread = (width - 1) // (2 * peaks)
        for y in range(height):
            half = max(1, spread * (y + 1) // height)
            floor |= box(max(0, center - half), y, min(width - 1, center + half), y)
    floor |= box(0, height - 2, width - 1, height - 1)
    return floor


FAMILIES = [
    ("Alcove Hall", alcove_hall),
    ("Ember Crack", zigzag),
    ("Masked Gallery", gallery),
    ("Eroded Plain", wastes),
    ("Council Ring", council),
    ("Broken Flight", stair),
    ("Pinwheel Maze", maze),
    ("Trial Gates", gates),
    ("Archive Stacks", archive),
    ("Ember Peak", summit),
]


def without_diagonal_gaps(floor):
    """Opens up any spot where two walls touch only at a corner, so no move squeezes between them."""
    changed = True
    while changed:
        changed = False
        for x, y in sorted(floor):
            for dx in (-1, 1):
                if (x + dx, y + 1) in floor and (x + dx, y) not in floor and (x, y + 1) not in floor:
                    floor.add((x, y + 1))
                    changed = True
    return floor


def largest_region(floor):
    """Walls off any pocket that the walls of a shape have sealed from the main floor."""
    remaining, best = set(floor), set()
    while remaining:
        start = min(remaining)
        region, queue = {start}, [start]
        for x, y in queue:
            for dx, dy in SIDES.values():
                tile = (x + dx, y + dy)
                if tile in remaining and tile not in region:
                    region.add(tile)
                    queue.append(tile)
        remaining -= region
        if len(region) > len(best):
            best = region
    return best


def shape_for(room):
    zone, variant = (room - 1) // 10, (room - 1) % 10
    floor = without_diagonal_gaps(largest_region(FAMILIES[zone][1](variant)))
    floor = mirrored(floor, flip_x=variant % 3 == 2, flip_y=variant % 4 == 3 and zone != 9)
    min_x = min(x for x, _ in floor)
    min_y = min(y for _, y in floor)
    floor = {(x - min_x, y - min_y) for x, y in floor}
    return f"{FAMILIES[zone][0]} {variant + 1}", floor


def distances(start, passable):
    """Tiles reachable by the game's eight-way moves, with the number of steps to each."""
    found = {start: 0}
    queue = [start]
    for x, y in queue:
        for dx, dy in STEPS:
            tile = (x + dx, y + dy)
            if tile in passable and tile not in found:
                found[tile] = found[(x, y)] + 1
                queue.append(tile)
    return found


def check_floor(room, floor):
    def fail(reason):
        sys.exit(f"Room {room}: {reason}")

    width = max(x for x, _ in floor) + 1
    height = max(y for _, y in floor) + 1
    if width > MAX_WIDTH or height > MAX_HEIGHT:
        fail(f"is {width}x{height}, over the {MAX_WIDTH}x{MAX_HEIGHT} that fits the screen")
    if len(floor) == width * height:
        fail("is a plain rectangle")
    seen, queue = {min(floor)}, [min(floor)]
    for x, y in queue:
        for dx, dy in SIDES.values():
            tile = (x + dx, y + dy)
            if tile in floor and tile not in seen:
                seen.add(tile)
                queue.append(tile)
    if seen != floor:
        fail("has floor that a straight walk cannot reach")
    for x, y in floor:
        for dx in (-1, 1):
            if (x + dx, y + 1) in floor and (x + dx, y) not in floor and (x, y + 1) not in floor:
                fail(f"has a diagonal gap between walls at ({x},{y})")
    return width, height


def exit_tiles(floor, side):
    """Tiles on the room's outer wall on one side: nothing but wall lies beyond them."""
    dx, dy = SIDES[side]

    def on_outer_wall(x, y):
        return all((x + dx * n, y + dy * n) not in floor for n in range(1, MAX_WIDTH + 1))

    return sorted(((x, y) for x, y in floor if on_outer_wall(x, y)), key=lambda t: (t[1], t[0]))


def choose_exits(room, floor, previous):
    """Puts the way on and the way back on walls that change from room to room."""
    cycle = ["north", "east", "north", "west", "south", "north", "west", "south", "east", "north", "west"]
    door_side = cycle[room % len(cycle)]
    best = None
    for entry_side in (OPPOSITE[door_side], *[s for s in SIDES if s not in (door_side, OPPOSITE[door_side])], door_side):
        doors = exit_tiles(floor, door_side)
        for offset in range(len(doors)):
            door = doors[(room * 7 + offset * 5) % len(doors)]
            if previous and door == previous[0] and door_side == previous[1]:
                continue
            reach = distances(door, floor)
            entries = exit_tiles(floor, entry_side)
            limit = 7 + (room - 1) // 10  # Early rooms heal little, so they stay short
            fits = [e for e in entries if e != door and 4 <= reach[e] <= limit
                    and not (previous and e == previous[2] and entry_side == previous[3])]
            if fits:
                fits.sort(key=lambda e: (-reach[e], (e[0] * 3 + e[1] * 5 + room) % 11, e))
                best = door, door_side, fits[len(fits) // 4], entry_side
                break
        if best:
            return best
    sys.exit(f"Room {room}: no exits fit")


def detour(floor, obstacles, sample, free_distances):
    """The most extra steps standing obstacles add between any two tiles near the door.

    A large detour means the obstacles cut a corridor, leaving equipment on one side and
    obstacles on the other, so moving the equipment closer could never help.
    """
    open_floor = floor - set(obstacles)
    worst = 0
    tiles = [t for t in sample if t in open_floor]
    for start in tiles:
        reach = distances(start, open_floor)
        free = free_distances[start]
        for tile in tiles:
            if tile in reach:
                worst = max(worst, reach[tile] - free[tile])
    return worst


def playable(floor, entry, obstacles, hazards=()):
    """Nothing may be cut off, even walking around every obstacle and hazard."""
    open_floor = floor - set(obstacles) - set(hazards)
    reach = distances(entry, open_floor)
    if set(reach) != open_floor:
        return False
    return all(any((x + dx, y + dy) in reach for dx, dy in STEPS) for x, y in obstacles)


def first_attempt_reach(room):
    """(EI reach, R reach, longest EI hop, longest R hop) of a room's first attempt: wider as the game goes on,
    since healing rises with the obstacles and the walk has to outgrow it for the challenge to keep rising."""
    for first_room, reach in REACH_BY_ROOM:
        if room >= first_room:
            return reach
    return REACH_BY_ROOM[-1][1]


def chain_spawns(room, door, open_floor, ei_limit, r_limit, hop_min, r_hop_max, avoid=(), nearest=False, variant=0,
                 ei_hop_max=2):
    """Ten spawn tiles chained out from the door, each a short hop from the one before.

    avoid lists, slot by slot, the tiles a slot may not use (where it stood on earlier attempts).
    """
    reach = distances(door, open_floor | {door})
    spawns = []
    last = door
    for slot in range(10):
        limit = ei_limit if slot < 5 else r_limit  # Heals grow with the need, so later slots may lie further out
        hop_max = ei_hop_max if slot < 5 else r_hop_max
        taken = set(spawns) | {tiles[slot] for tiles in avoid}
        from_last = distances(last, open_floor | {door})
        options = [t for t in reach if t != door and t not in taken
                   and hop_min <= from_last.get(t, 99) <= hop_max and reach[t] <= limit]
        if not options:
            options = [t for t in reach if t != door and t not in taken]
            options.sort(key=lambda t: (reach[t], from_last.get(t, 99), t))
            options = options[:1]
        direction = 1 if nearest else -1
        options.sort(key=lambda t: (direction * reach[t], (t[0] * 7 + t[1] * 11 + room * 13 + slot * 5 + variant * 3) % 17, t))
        last = options[0]
        spawns.append(last)
    return spawns


# How tightly equipment can gather around the door on a restart, from loosest to tightest:
# (EI reach, R reach, shortest hop, longest R hop).
RESTART_LADDER = [(5, 10, 2, 3), (5, 9, 1, 3), (4, 8, 1, 2), (4, 7, 1, 2), (3, 6, 1, 2),
                  (3, 5, 1, 2), (2, 5, 1, 2), (2, 4, 1, 1), (2, 3, 1, 1), (1, 3, 1, 1), (1, 2, 1, 1)]
RESTART_COUNT = 3
RESTART_VARIANTS = 9  # Arrangements tried at each reach


def room_costs(floor, plan, types, spawns):
    """What a careful walk through the room spends on moves with this equipment, for each route."""
    trial = dict(plan, ei=spawns[:5], r=spawns[5:], restarts=[])
    return tuple(walk_room(floor, trial, types, 0, 1 << 20, 1 << 20, order)[1] for order in ROUTE_ORDERS)


def has_margin(floor, plan, types, spawns):
    """Whether a player who wanders still gets through from full health, with the lowest maximum health."""
    lowest = min(MAX_HEALTHS.values())
    trial = dict(plan, ei=spawns[:5], r=spawns[5:], restarts=[])
    return all(walk_room(floor, trial, types, 0, lowest, lowest, order, WANDER_MARGIN) for order in ROUTE_ORDERS)


def place_restarts(room, floor, plan, types):
    """Moves the equipment nearer the door for each restart; nothing else in the room changes.

    The cheapest arrangement found is where the last restart ends up, and the restarts before
    it step towards that, so the room gets easier each time rather than all at once. A restart
    never costs more than the one before on any route, and always moves the equipment.
    """
    plan["routes"] = Routes(floor, plan["hazards"])
    open_floor = floor - set(plan["obstacles"]) - {plan["door"], plan["entry"]} - set(plan["hazards"])

    base = plan["ei"] + plan["r"]
    start_costs = room_costs(floor, plan, types, base)
    candidates = {}

    def add_candidates(variants, avoids):
        for avoid in avoids:
            for ei_limit, r_limit, hop_min, r_hop_max in RESTART_LADDER:
                for variant in variants:
                    spawns = chain_spawns(room, plan["door"], open_floor, ei_limit, r_limit, hop_min, r_hop_max,
                                          avoid=avoid, nearest=True, variant=variant)
                    if spawns != base and tuple(spawns) not in candidates:
                        candidates[tuple(spawns)] = room_costs(floor, plan, types, spawns)

    add_candidates(range(RESTART_VARIANTS), ([], [base]))

    def not_harder(costs, than):
        return all(c <= t for c, t in zip(costs, than))

    def moved(spawns, other):
        return sum(a != b for a, b in zip(spawns, other))

    def chain_from(costs_at_start, start):
        """Three arrangements, each no harder than the last, ending as easy as possible with room for mistakes."""
        pool = {spawns: costs for spawns, costs in candidates.items()
                if list(spawns) != start and not_harder(costs, costs_at_start)}
        finals = sorted(pool, key=lambda spawns: (sum(pool[spawns]), -moved(spawns, start), spawns))
        finals.sort(key=lambda spawns: not has_margin(floor, plan, types, list(spawns)))
        # The last restart must be cheaper on every route, not just no dearer, wherever that can be.
        finals.sort(key=lambda spawns: not all(c < t for c, t in zip(pool[spawns], costs_at_start)))
        total = sum(costs_at_start)

        def towards(goal, later):
            options = [spawns for spawns in pool if spawns != later and not_harder(pool[later], pool[spawns])]
            within = [spawns for spawns in options if sum(pool[spawns]) <= goal] or options
            return sorted(within, key=lambda spawns: (-sum(pool[spawns]), -moved(spawns, later), spawns))

        for final in finals:
            step = (total - sum(pool[final])) / RESTART_COUNT
            for second in towards(total - 2 * step, final):
                for first in towards(total - step, second):
                    if first not in (final, second):
                        return [first, second, final]
        return None

    def gets_cheaper(chain, costs_at_start):
        return chain is not None and all(c < t for c, t in zip(candidates[chain[-1]], costs_at_start))

    chain = chain_from(start_costs, base)
    if not gets_cheaper(chain, start_costs):
        # Harder rooms can need a wider search, using earlier arrangements as tiles to avoid too.
        add_candidates(range(RESTART_VARIANTS, RESTART_VARIANTS * 4), ([], [base]))
        add_candidates(range(RESTART_VARIANTS), [[list(spawns)] for spawns in sorted(candidates)[:12]])
        chain = chain_from(start_costs, base)
    if not gets_cheaper(chain, start_costs):
        # The first arrangement is already about as cheap as any on some route, so restarts have
        # nowhere to go. Start from one that leaves room to get easier: the most expensive that works.
        for start in sorted(candidates, key=lambda spawns: (-sum(candidates[spawns]), spawns)):
            trial = chain_from(candidates[start], list(start))
            if gets_cheaper(trial, candidates[start]):
                chain = trial
                base = list(start)
                plan["ei"], plan["r"] = base[:5], base[5:]
                break
    if chain is None:
        sys.exit(f"Room {room}: no restart arrangements get steadily easier")
    plan["restarts"] = [{"ei": list(spawns[:5]), "r": list(spawns[5:])} for spawns in chain]


def place(room, floor, obstacle_count, previous):
    door, door_side, entry, entry_side = choose_exits(room, floor, previous)
    from_door = distances(door, floor)
    near_entry = {t for t in floor if max(abs(t[0] - entry[0]), abs(t[1] - entry[1])) <= 1}

    # Obstacles gather around the door; the first to be cleared stands furthest out.
    others = sorted(floor - near_entry - {door},
                    key=lambda t: (from_door[t], (t[0] * 5 + t[1] * 3 + room) % 7, t))
    sample = [t for t in floor if from_door[t] <= DETOUR_SAMPLE_REACH]
    free_distances = {t: distances(t, floor) for t in sample}
    obstacles = None
    for detour_limit in DETOUR_LIMITS:
        trial = [door]
        for tile in others:
            if len(trial) == obstacle_count:
                break
            if playable(floor, entry, trial + [tile]) and detour(floor, trial + [tile], sample, free_distances) <= detour_limit:
                trial.append(tile)
        if len(trial) == obstacle_count:
            obstacles = trial
            break
    if obstacles is None:
        sys.exit(f"Room {room}: no space for {obstacle_count} obstacles")
    obstacle_points = obstacles[:0:-1]

    # Equipment runs from the door out towards the entry, so a bigger need is a longer walk.
    open_floor = floor - set(obstacles) - {entry}
    from_door_open = distances(door, open_floor | {door})
    ei_limit, r_limit, ei_hop, r_hop = first_attempt_reach(room)
    spawns = chain_spawns(room, door, open_floor, ei_limit, r_limit, 2, r_hop, ei_hop_max=ei_hop)

    # Hazards sit on the natural route but can always be walked around.
    hazards = []
    from_entry = distances(entry, floor - set(obstacles))
    candidates = sorted((t for t in from_entry if t not in spawns and t != entry),
                        key=lambda t: (abs(from_door_open.get(t, 0) - from_entry[t]),
                                       (t[0] * 3 + t[1] * 7 + room * 5) % 13, t))
    for tile in candidates:
        if len(hazards) == 3:
            break
        spaced = all(max(abs(tile[0] - h[0]), abs(tile[1] - h[1])) >= 3 for h in hazards)
        if spaced and playable(floor, entry, obstacles, hazards + [tile]):
            hazards.append(tile)
    if len(hazards) != 3:
        sys.exit(f"Room {room}: no space for 3 hazards")

    return {"door": door, "door_side": door_side, "entry": entry, "entry_side": entry_side,
            "obstacles": obstacle_points, "ei": spawns[:5], "r": spawns[5:], "hazards": hazards}


class Routes:
    """The cheapest walks through one room, as a careful player takes them, remembered between trials."""

    def __init__(self, floor, hazards):
        self.floor = floor
        self.hazards = set(hazards)
        self.known = {}

    def _from(self, blocked, start):
        key = (blocked, start)
        if key not in self.known:
            best = {start: 0}
            came = {}
            queue = [(0, start)]
            while queue:
                cost, tile = heapq.heappop(queue)
                if cost > best[tile]:
                    continue
                for dx, dy in STEPS:
                    next_tile = (tile[0] + dx, tile[1] + dy)
                    if next_tile in self.floor and next_tile not in blocked:
                        next_cost = cost + 1 + (HAZARD_DAMAGE if next_tile in self.hazards else 0)
                        if next_cost < best.get(next_tile, 1 << 30):
                            best[next_tile] = next_cost
                            came[next_tile] = tile
                            heapq.heappush(queue, (next_cost, next_tile))
            self.known[key] = (best, came)
        return self.known[key]

    def cost(self, blocked, start, goal):
        return self._from(blocked, start)[0][goal]

    def tiles(self, blocked, start, goal):
        """The tiles of the walk, after the start."""
        came = self._from(blocked, start)[1]
        walk = []
        while goal != start:
            walk.append(goal)
            goal = came[goal]
        return walk[::-1]


def attempt_spawns(plan, restarts):
    """The room's equipment after that many restarts; it stays put once it is as near as it gets."""
    if restarts == 0:
        return plan["ei"], plan["r"]
    last = plan["restarts"][min(restarts, len(plan["restarts"])) - 1]
    return last["ei"], last["r"]


def walk_room(floor, plan, types, restarts, health, max_health, order="slot", wander=0.0):
    """Plays a room with the game's rules: returns (health at the exit, health spent moving), or None on a collapse.

    order is how pieces are collected: "slot", or "nearest" first. Walking over a piece of the
    current wave picks it up. wander adds that share of extra moves, for a less careful player.
    """
    routes = plan["routes"]
    ei, r = attempt_spawns(plan, restarts)
    here = plan["entry"]
    tiles = plan["obstacles"] + [plan["door"]]
    spent = 0
    extra = 0.0

    def walk(blocked, goal):
        nonlocal health, here, spent, extra
        crossed = [here]
        moved = 0
        for tile in routes.tiles(blocked, here, goal):
            cost = 1 + (HAZARD_DAMAGE if tile in routes.hazards else 0)
            health -= cost
            spent += cost
            moved += 1
            here = tile
            crossed.append(tile)
            if health <= 0:
                return None
        extra += wander * moved
        whole = int(extra)
        extra -= whole
        health -= whole
        spent += whole
        return crossed if health > 0 else None

    for index, kind in enumerate(types):
        blocked = frozenset(tiles[index:])
        target = tiles[index]
        wave = ei[:min(kind, 5)] + r[:max(kind - 5, 0)]
        while wave:
            goal = wave[0] if order == "slot" else min(wave, key=lambda tile: routes.cost(blocked, here, tile))
            crossed = walk(blocked, goal)
            if crossed is None:
                return None
            wave = [tile for tile in wave if tile not in crossed]
        beside = [(target[0] + dx, target[1] + dy) for dx, dy in STEPS]
        beside = [t for t in beside if t in floor and t not in blocked]
        if walk(blocked, min(beside, key=lambda tile: routes.cost(blocked, here, tile))) is None:
            return None
        health = min(max_health, health + HEAL_BASE + HEAL_PER_TYPE * kind)
    if walk(frozenset(), plan["door"]) is None:
        return None
    health -= 1
    spent += 1
    return (health, spent) if health > 0 else None


def play_through(rooms, obstacle_types, max_health, order):
    """A careful walk through every room, restarting after each collapse: {room: collapses there}."""
    health = max_health
    collapses = {}
    for room in sorted(rooms):
        floor, plan = rooms[room]
        restarts = 0
        while True:
            result = walk_room(floor, plan, obstacle_types[room], restarts, health, max_health, order)
            if result:
                health = result[0]
                break
            restarts += 1
            collapses[room] = restarts
            health = max_health
            if restarts > len(plan["restarts"]) + 1:
                sys.exit(f"Room {room} cannot be finished from full health, even with the equipment nearest")
    return collapses


# The shapes inside obstacles that can be entered, smallest puzzles first. Every room from 44 on,
# every five rooms, has one per obstacle: these turned and mirrored so that no two look alike.
BOARD_FIRST_ROOM, BOARD_ROOM_STEP = 44, 5
BOARD_SHAPES = [
    [".......", ".#####.", ".#...#.", ".#...#.", ".#...#.", ".......", "......."],  # Arch
    [".......", "..###..", "..#.#..", "..#.#..", ".##.##.", ".......", "......."],  # Tower
    [".......", ".#####.", ".#.#.#.", ".#.#.#.", ".......", ".......", "......."],  # Comb
    [".......", ".###...", ".#.###.", ".#...#.", ".###.#.", ".....#.", "......."],  # Stair
    [".......", ".#####.", ".#...#.", ".##.##.", ".......", ".......", "......."],  # Bridge
    [".......", ".####..", ".#..#..", ".#.##..", ".#.#.#.", ".#.###.", "......."],  # Zigzag
    [".......", ".#####.", ".#...#.", ".#.#.#.", ".#.###.", ".#.....", "......."],  # Spiral
    [".......", ".#####.", ".#.#.#.", ".#.#.#.", ".#.#.#.", ".......", "......."],  # Gate
    [".......", ".#####.", ".#...#.", ".#.###.", ".#.#...", ".###...", "......."],  # Loop
    [".#####.", ".#...#.", ".#.#.#.", ".#.#.#.", ".#.#.#.", ".###.#.", "......."],  # Coil
    [".......", "######.", "#.#..#.", "#.#..#.", "#.####.", "#......", "......."],  # Crown
    [".#####.", ".#...#.", "##.#.##", "#..#..#", "#.###.#", "#.....#", "......."],  # Summit
]
BOARD_MIN_BLOCKS, BOARD_MAX_BLOCKS = 11, 20


def board_blocks(rows):
    return sorted((x, y) for y, row in enumerate(rows) for x, tile in enumerate(row) if tile == "#")


def turned_rows(rows, turns, flip):
    """The same shape turned and mirrored, as a different-looking board."""
    size = len(rows)
    tiles = board_blocks(rows)
    for _ in range(turns):
        tiles = [(size - 1 - y, x) for x, y in tiles]
    if flip:
        tiles = [(size - 1 - x, y) for x, y in tiles]
    return ["".join("#" if (x, y) in tiles else "." for x in range(size)) for y in range(size)]


def board_is_fair(rows):
    """One connected shape that can never leave the player stuck, and that reframing is needed for."""
    blocks = board_blocks(rows)
    size = len(rows)
    if not blocks or len(blocks) > BOARD_MAX_BLOCKS:
        return False
    index = {tile: i for i, tile in enumerate(blocks)}

    def connected(standing):
        if not standing:
            return True
        start = min(standing)
        seen, queue = {start}, [start]
        for x, y in queue:
            for dx, dy in SIDES.values():
                tile = (x + dx, y + dy)
                if tile in standing and tile not in seen:
                    seen.add(tile)
                    queue.append(tile)
        return len(seen) == len(standing)

    def turned(tile, turns):
        x, y = tile
        for _ in range(turns):
            x, y = size - 1 - y, x
        return x, y

    def removable(standing, turns):
        tops = {}
        for tile in standing:
            x, y = turned(tile, turns)
            if x not in tops or y < tops[x][0]:
                tops[x] = (y, tile)
        return [tile for _, tile in tops.values() if connected(standing - {tile})]

    everything = frozenset(blocks)
    if not connected(everything):
        return False
    seen, stack = {everything}, [everything]
    while stack:
        standing = stack.pop()
        if not standing:
            continue
        options = [tile for turns in range(4) for tile in removable(standing, turns)]
        if not options:
            return False
        for tile in options:
            smaller = standing - {tile}
            if smaller not in seen:
                seen.add(smaller)
                stack.append(smaller)
    unturned, stack = {everything}, [everything]
    while stack:
        standing = stack.pop()
        if not standing:
            return False  # It came apart without ever needing to be reframed
        for tile in removable(standing, 0):
            smaller = standing - {tile}
            if smaller not in unturned:
                unturned.add(smaller)
                stack.append(smaller)
    return True


def arch_family():
    """Arches of every size and position on the board, some with teeth hanging inside them."""
    shapes = []
    for width in range(3, 8):
        for height in range(2, 7):
            for left in range(0, 8 - width):
                for top in range(0, 8 - height):
                    for tooth in [None] + list(range(left + 2, left + width - 2)):
                        tiles = {(x, top) for x in range(left, left + width)}
                        tiles |= {(x, y) for x in (left, left + width - 1) for y in range(top, top + height)}
                        if tooth is not None:
                            tiles |= {(tooth, y) for y in range(top, top + height - 1)}
                        rows = ["".join("#" if (x, y) in tiles else "." for x in range(7)) for y in range(7)]
                        shapes.append(rows)
    return shapes


def plan_boards(obstacle_types):
    """(room, sequence, rows) for every enterable obstacle. The first boards are the original shapes."""
    variants = []
    for flip in (False, True):
        for turns in range(4):
            for rows in BOARD_SHAPES:
                variant = turned_rows(rows, turns, flip)
                if variant not in variants and board_is_fair(variant):
                    variants.append(variant)
    original = variants[:7]  # Room 44 keeps the first shapes, in order
    rest = []
    for rows in variants[7:] + arch_family():
        if rows not in rest and rows not in original and len(board_blocks(rows)) >= BOARD_MIN_BLOCKS and board_is_fair(rows):
            rest.append(rows)
    rest.sort(key=lambda rows: (len(board_blocks(rows)), rows))
    rooms = list(range(BOARD_FIRST_ROOM, 101, BOARD_ROOM_STEP))
    needed = sum(len(obstacle_types[room]) for room in rooms) - len(original)
    if len(rest) < needed:
        sys.exit(f"Only {len(rest)} different boards for {needed} enterable obstacles")
    # Spread evenly through the sizes, so later rooms get the bigger shapes
    variants = original + [rest[i * len(rest) // needed] for i in range(needed)]
    planned = []
    used = 0
    for room in rooms:
        for sequence in range(1, len(obstacle_types[room]) + 1):
            planned.append((room, sequence, variants[used]))
            used += 1
    return planned


def read_obstacle_types():
    by_room = {}
    with open(os.path.join(SQL, "gauntlet_room_obstacles.csv"), newline="") as table:
        rows = sorted(csv.DictReader(table), key=lambda row: int(row["sequence"]))
    for row in rows:
        by_room.setdefault(int(row["room_id"]), []).append(int(row["obstacle_type"]))
    return by_room


def write_table(name, header, rows):
    with open(os.path.join(SQL, name), "w", newline="") as table:
        writer = csv.writer(table, lineterminator="\n")
        writer.writerow(header)
        writer.writerows(rows)


def draw(floor, plan, width, height):
    canvas = [[("." if (x, y) in floor else "#") for x in range(width)] for y in range(height)]
    for marks, tiles in (("E", plan["ei"]), ("R", plan["r"]), (":", plan["hazards"]), ("o", plan["obstacles"]),
                         ("X", [plan["door"]]), ("@", [plan["entry"]])):
        for x, y in tiles:
            canvas[y][x] = marks
    return ["".join(row) for row in canvas]


def main():
    obstacle_types = read_obstacle_types()
    rooms, names, sizes = {}, {}, {}
    previous = None
    shapes_seen = set()
    for room in range(1, 101):
        names[room], floor = shape_for(room)
        sizes[room] = check_floor(room, floor)
        key = frozenset(floor)
        if key in shapes_seen:
            sys.exit(f"Room {room}: repeats the shape of an earlier room")
        shapes_seen.add(key)
        plan = dict(FIRST_ROOM_PLAN) if room == 1 else place(room, floor, len(obstacle_types[room]), previous)
        if not playable(floor, plan["entry"], plan["obstacles"] + [plan["door"]], plan["hazards"]):
            sys.exit(f"Room {room}: something is cut off")
        place_restarts(room, floor, plan, obstacle_types[room])
        previous = (plan["door"], plan["door_side"], plan["entry"], plan["entry_side"])
        rooms[room] = (floor, plan)

    # On every route, each restart must not make a room harder, and the last must make it easier
    # where anything can. Every room must leave room for mistakes.
    lowest = min(MAX_HEALTHS.values())
    for room, (floor, plan) in rooms.items():
        types = obstacle_types[room]
        for order in ROUTE_ORDERS:
            costs = [walk_room(floor, plan, types, restarts, 1 << 20, 1 << 20, order)[1]
                     for restarts in range(len(plan["restarts"]) + 1)]
            if any(later > earlier for earlier, later in zip(costs, costs[1:])):
                sys.exit(f"Room {room}: restarts get harder on the {order} route: {costs}")
            if costs[-1] >= costs[0]:
                sys.exit(f"Room {room}: the last restart is no cheaper on the {order} route: {costs}")
            if not walk_room(floor, plan, types, RESTART_COUNT, lowest, lowest, order, WANDER_MARGIN):
                sys.exit(f"Room {room}: the {order} route has no margin for wandering, even with the equipment nearest")
    summary = []
    for name, max_health in MAX_HEALTHS.items():
        counts = [sum(play_through(rooms, obstacle_types, max_health, order).values()) for order in ROUTE_ORDERS]
        summary.append(f"{name} collapses {counts[0]} in slot order, {counts[1]} taking the nearest piece")

    layouts, rows, spawn_points, restart_points, obstacle_points, hazards = [], [], [], [], [], []
    for room, (floor, plan) in sorted(rooms.items()):
        width, height = sizes[room]
        layouts.append([room, names[room], width, height, *plan["door"], plan["door_side"],
                        *plan["entry"], plan["entry_side"]])
        for y in range(height):
            rows.append([room, y, "".join("." if (x, y) in floor else "#" for x in range(width))])
        for kind, key in (("EI", "ei"), ("R", "r")):
            for slot, (x, y) in enumerate(plan[key], 1):
                spawn_points.append([len(spawn_points) + 1, room, kind, slot, x, y])
                for restart, moved in enumerate(plan["restarts"], 1):
                    x, y = moved[key][slot - 1]
                    restart_points.append([len(restart_points) + 1, room, restart, kind, slot, x, y])
        for slot, (x, y) in enumerate(plan["obstacles"], 1):
            obstacle_points.append([len(obstacle_points) + 1, room, slot, x, y])
        for x, y in plan["hazards"]:
            hazards.append([len(hazards) + 1, room, x, y, HAZARD_DAMAGE, "Rumination Loop",
                            "The same worried thought, circling. Stepping in costs extra health."])

    write_table("gauntlet_layouts.csv",
                ["layout_id", "name", "width", "height", "door_x", "door_y", "door_side",
                 "entry_x", "entry_y", "entry_side"], layouts)
    write_table("gauntlet_layout_rows.csv", ["layout_id", "row", "tiles"], rows)
    write_table("gauntlet_spawn_points.csv", ["spawn_point_id", "layout_id", "kind", "slot", "x", "y"], spawn_points)
    write_table("gauntlet_restart_spawn_points.csv",
                ["restart_spawn_point_id", "layout_id", "restart", "kind", "slot", "x", "y"], restart_points)
    write_table("gauntlet_obstacle_points.csv", ["obstacle_point_id", "layout_id", "slot", "x", "y"], obstacle_points)
    write_table("gauntlet_hazards.csv", ["hazard_id", "layout_id", "x", "y", "damage", "name", "description"], hazards)

    board_rows = []
    for room, sequence, board in plan_boards(obstacle_types):
        for y, tiles in enumerate(board):
            board_rows.append([room, sequence, y, tiles])
    write_table("gauntlet_obstacle_boards.csv", ["room_id", "sequence", "row", "tiles"], board_rows)

    # Every room uses its own layout; the rest of each line in the rooms table is left as it is.
    path = os.path.join(SQL, "gauntlet_rooms.csv")
    with open(path, newline="") as table:
        lines = table.read().split("\n")
    for index in range(1, len(lines)):
        if lines[index]:
            room_id = lines[index].split(",", 1)[0]
            lines[index] = re.sub(r",\d+$", f",{room_id}", lines[index])
    with open(path, "w", newline="") as table:
        table.write("\n".join(lines))

    if "--preview" in sys.argv:
        for room, (floor, plan) in sorted(rooms.items()):
            print(f"Room {room}: {names[room]} (door {plan['door_side']}, entry {plan['entry_side']})")
            print("\n".join(draw(floor, plan, *sizes[room])))
            print()
    print("Wrote 100 layouts. A careful walk: " + "; ".join(summary) + ".")


if __name__ == "__main__":
    main()

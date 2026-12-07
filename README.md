# QuantaVerse: Integration Specialist

QuantaVerse is a text-based adventure game that incorporates Cognitive Behavioral Therapy (CBT) principles into its gameplay. The player takes on the role of an "Integration Specialist" working through 100 rooms, each guarded by emotional obstacles that take Emotional Intelligence (EI) and Resilience (R) to overcome.

## Prerequisites

- A C++17 compiler: `g++` 9 or later (MinGW-w64 on Windows), `clang++`, or Visual Studio 2019 or later.
- Linux: `make`. Windows: nothing else for the one-line `g++` build.
- Optional, on either platform: CMake 3.16 or later.

The game reads its world from the CSV tables in `sql/` at startup (see [Game Data](#game-data)), so **always run it from the project root**.

## Building

### Linux (make)

```sh
make -C tests quanta_pie     # builds the game as tests/quanta_pie
```

### Windows (MinGW-w64 g++)

Open a terminal (PowerShell, Command Prompt or Git Bash) in the project root:

```sh
g++ src/main.cpp src/Game.cpp src/Room.cpp src/platform/WindowsConsole.cpp src/objects/*.cpp src/players/*.cpp src/environments/*.cpp -Isrc -std=c++17 -O2 -o quanta_pie.exe
```

### Either platform (CMake)

```sh
cmake -S . -B build
cmake --build build                      # builds quanta_pie (quanta_pie.exe on Windows) and quanta_pie_tests
cmake --build build --target package     # optional: a .zip (Windows) or .tar.gz (Linux) with the game, sql/ and this README
```

With Visual Studio, add `--config Release` to the build commands; the programs go in `build/Release/`.

Linux and Windows run the same `Game`; only the console differs (`PosixConsole` or `WindowsConsole`).

## Playing

From the project root:

```sh
make -C tests play           # Linux: build and run
./tests/quanta_pie           # Linux, once built (or ./build/quanta_pie with CMake)
quanta_pie.exe               # Windows (or build\quanta_pie.exe with CMake)
```

### Starting a run

The welcome screen lets you:

- Pick a background with `1`–`4`:
  - **Balanced:** 100 health, dash every 5 turns.
  - **Steadfast:** 130 health, dash every 8 turns.
  - **Swift:** 80 health, dash every 2 turns.
  - **Grounded:** 100 health, dash every 5 turns, never shaken.
- Toggle **hardcore** with `H`.
- Continue a saved game with `L` and a slot number.

Press Enter to begin.

### How it works

- **Every room is harder than the last.** Room *n* is guarded by ⌈√n⌉ obstacles that need *n* EI and R in total, from one Self-Doubt in room 1 to ten Burnouts in room 100.
- **Obstacles are the enemies.** Types 1–5 need 1–5 EI; types 6–10 need 5 EI plus 1–5 R. They gather around the door, the last one on the door itself, and are cleared one at a time, easiest first.
- **Every room has its own shape.** All 100 rooms have a different floor plan, door, entry and item positions. They are fixed in the data, so they are the same in every game.
- **Collect, then clear.** The room's fixed spawn tiles hold exactly the EI and R the *next* obstacle needs. Walk onto the `E` and `R` tiles, stand next to the obstacle and press `f`. Clearing spends the EI and R, restores **5 + 2 × type** health, and brings out new tiles for the next obstacle. When the last one is cleared, the door opens: stand on its tile and step through the wall marked `^`.
- **Every move costs 1 health.** Hazards (`:`) cost 3 more. A dash moves two tiles for the cost of one move, then needs a few turns to recover.
- **Don't attack unprepared.** Pressing `f` without enough EI or R makes the obstacle strike back (2 × type health) and leaves you **shaken**: moves cost 2 until you wait (`s`) to breathe, or 5 turns pass.
- **Collapsing.** At 0 health you collapse. Normally you lose one life and 25 score, and the room starts over from its entry with full health: every obstacle stands again, what you carried is gone, and the score from that attempt goes back. Each restart moves the room's equipment closer to the door, up to three times, so a hard room gets easier the more it beats you. Its shape, doors, obstacles and hazards stay put. On **hardcore** the run ends and its save is deleted.
- **Lives.** A run starts with 5 lives. Below 5, one returns every 30 minutes of real time, including while the game is closed if you saved. With none left, play stops until the next life returns; you can quit and come back, load a save, enter a bonus code, or press `N` to start a new run with 5 lives. Hardcore runs don't use lives.
- **Stepping inside an obstacle (rooms 44, 49, 54 and on to 99).** Obstacles you can enter are drawn as `X` instead of their usual symbol. You don't have to collect anything: stand next to the next obstacle and press `E`, and a new board shows its shape beside a grid of wands.
  - **Building skills.** Each move pushes the whole row or column of the wand under the cursor, and the wand that falls off one side comes back on the other: a move left pushes that row left, and a move up pushes that column up. The cursor stays on its wand. To choose a different wand without pushing, press `f`, move, and press `f` again. When four of a kind line up in a row or column they are used up and that skill grows. Skills stay with you for every later obstacle in the run.
  - **Rising challenge.** Later rooms ask for more: every grid dealt, at the start and after each line, takes at least the pushes below to make a line, and each line earns fewer uses.

    | Rooms | Fewest pushes to a line | Uses per line |
    | --- | --- | --- |
    | 44-64 | 2 | 3 |
    | 69-74 | 3 | 3 |
    | 79-84 | 3 | 2 |
    | 89-99 | 4 | 2 |

  - **Using skills.** Press `l` to switch between the wands and the shape. Each skill has its own wand and key:

    | Wand | Skill | First room | Key | What it does |
    | --- | --- | --- | --- | --- |
    | `F` | Reframing | 44 | `r` | Turns the whole shape so a different side faces you |
    | `P` | Problem solving | 44 | `f` on the shape | Removes the block under the cursor if it faces you and taking it won't split the shape (these are marked `O`) |
    | `T` | Thought records | 59 | `T` | Removes the block under the cursor even if it is covered, as long as that doesn't split the shape |
    | `W` | Self-monitoring | 69 | `W` | Two blocks fall away, from whichever sides they can be reached, and for the rest of that board `o` marks the blocks that would come loose from another side |
    | `V` | Perspective-taking | 79 | `V` | Turns the shape to the opposite side |
    | `M` | Mindfulness | 89 | `M` | Lets go of every loose end facing you at once |

  - **The rules inside.** Nothing costs health and moves are unlimited. When no blocks are left you return to where you stood with the obstacle gone, and it heals you as usual; anything you gathered for it is used up. Stepping out with `E` returns you to where you stood, and the board stays as you left it. You can also save from inside an obstacle: loading that save puts you back in the room where you stood before entering, and stepping in again finds the board as it was when you saved. If the room restarts after a collapse, its boards start over too.
- **Your journal.** Press `J`, in a room or inside an obstacle, to open it. The first screen has 2 empty boxes. Press Enter and type an entry: Enter starts a new line, and Enter on a blank line saves it. Fill the screen and you gain a life, even above 5, and the next screen has more boxes: 4, 8, 25, 36, 49 and then 64. Earlier entries stay in the first boxes, shown as `MM/DD`, then as much text as fits, then `...` if it was cut off. Move the cursor onto a box to read it in full. The last screen keeps showing your 64 latest entries, and every 8 further entries earn another life. Press `I` for a question to write about, and again for another: they're in `sql/journal_prompts.csv`, so you can change them. Press `X` to export every entry, grouped by date, to `quantapie_journal_YYYY-MM-DD.txt` in the save directory, or `P` twice to print them, which also writes that file. The journal belongs to this computer, not one run or copy of the game: entries carry over to new runs and saved games, and each life can be earned once. Entries are stored as plain text in one CSV file, `~/my-journal.csv` by default (in your user profile folder on Windows). Press `F` in the journal to change its name and path: the file moves, and the game remembers the new place in `.quantapie-journal-path` in your home directory. It won't replace a file that already exists. Or set `journal_file` in `config.txt`, which then decides for that copy of the game. **Journal entries cannot contain double quotes**, because your text is stored inside quotes in the CSV file; the game won't type them and tells you so. Commas and line breaks are fine.
- **Autosave.** Every five minutes the game saves your progress to `quantapie_autosave.sav` in the save directory, even if you've stepped away, and again whenever it stops normally. Press `A` on the welcome screen to carry on from it, or `L` then `A` during play. It never uses your three save slots. A crash can't be prevented, but it now costs at most the last five minutes: all saves are written to a temporary file and swapped in, so a crash mid-save leaves the previous one intact. Finished journal entries reach the disk the moment you save them. An entry you're still writing is autosaved separately to `~/.quantapie-journal-draft` and offered back the next time you open the journal, so autosave never creates or changes your journal file. The autosave goes away when a run ends.
- **Bonus codes.** Press `C`, type a code and press Enter for unlimited lives for 15 or 30 minutes of real time: collapses still restart the room but cost no life, and a code gets you playing again if you are out of lives. A second code adds to the time left. Each code works once per run. Codes are listed in `sql/gauntlet_bonus_codes.csv`.
- **Endings.** *Unbroken* if you never collapsed, *Rising Again* if you got back up, *Rest* if a hardcore run ends.

The game is meant to cost you lives. The first rooms are forgiving, then healing stops keeping up with walking. Playing all 100 rooms in the test suite on a careful route, collecting in slot order, costs 25 to 35 collapses depending on background; simulating a sharper player who always takes the nearest piece gives about 18 to 26. Rooms get harder in general as you go: from about room 40, each ten rooms cost more health than the last. No room is a dead end: the tests also finish the whole game as the lowest-health character while wandering a quarter more than needed. Neither of those routes finishes without a collapse, so the *Unbroken* ending is a real challenge; dashing and planning ahead may make it possible, but that is untested.

### Map symbols

| Symbol | Meaning | | Symbol | Obstacle | Needs |
| --- | --- | --- | --- | --- | --- |
| `@` | You | | `?` | Self-Doubt | 1 EI |
| `E` | Emotional Intelligence | | `!` | Impulsive Anger | 2 EI |
| `R` | Resilience | | `~` | Misunderstanding | 3 EI |
| `:` | Hazard | | `z` | Apathy | 4 EI |
| `^` `v` | Door onward, way back (on any wall) | | `&` | Interpersonal Conflict | 5 EI |
| `X` | Obstacle you can enter | | | | |
| `.` | Floor | | `<` | Setback | 5 EI + 1 R |
| `#` | Wall; cleared room (mini-map) | | `%` | Sudden Change | 5 EI + 2 R |
| | | | `=` | Repeated Failure | 5 EI + 3 R |
| | | | `o` | Isolation | 5 EI + 4 R |
| | | | `*` | Burnout | 5 EI + 5 R |

The HUD shows:

- **Health:** with the change from your last action, coloured green, yellow or red as it falls.
- **EI and R:** what you carry against what the next obstacle needs.
- **The room's obstacles:** in clearing order, with the next one marked.
- **Progress:** score, turns, play time, dash readiness and status.
- **A 100-room mini-map:** each room ahead is shown by its hardest obstacle's symbol.
- **The current objective and a message log.**

### Controls

| Keys | Action |
| --- | --- |
| Arrow keys, Home/End/PgUp/PgDn, or `q w e` / `a d` / `z x c` | Move (including diagonally) |
| `s` | Wait a turn (and breathe off being shaken) |
| `l` then a direction | Look without moving |
| `r` then a direction | Dash two tiles |
| `f` | Clear the next obstacle (stand next to it) |
| `p` | Pause / resume (the timer stops too) |
| `i`, `t`, `b`, `h` | Inventory, statistics and achievements, bestiary, help |
| `S` then `1`–`3` | Save to a slot |
| `L` then `1`–`3` | Load a slot, or `A` for the autosave |
| `J` | Open or close your journal; inside it, `I` suggests a question, `X` exports, `P` twice prints and `F` changes its name and path |
| `C` | Enter a bonus code |
| `E` | Step inside the `X` obstacle next to you, or back out |
| `N` | New run, once this one is over or you are out of lives |
| `Q` | Quit (`Ctrl+C` also works) |

Saves are written as `quantapie_slot1.sav` to `quantapie_slot3.sav` in the save directory (the project root unless `config.txt` says otherwise). A hardcore run keeps a single save and cannot be reloaded mid-run.

### Settings (`config.txt`)

Every setting is optional. Put a `config.txt` in the project root to change them:

```ini
# Lines starting with # are comments
data_directory = sql          # where the gauntlet_*.csv tables are
save_directory = .            # where save slots and journal exports are written
journal_file =                # always keep the journal here (normally ~/my-journal.csv, or where you moved it)
background = balanced         # balanced, steadfast, swift or grounded
mode = normal                 # normal, or hardcore (permadeath)
tutorial = on                 # one-time tips as new mechanics come up
color = on                    # coloured text
log_file = quantapie.log      # append every game event to this file (no log when empty)
profile = off                 # time rendering and input, and add the report to the log
key.k = move_north            # rebind a key; command names are listed on the help screen
```

A bad line stops the game at startup with its line number and the problem.

## Testing

```sh
make -C tests                # Linux: build and run the tests (same as make -C tests test)
ctest --test-dir build       # CMake, on either platform, after building
```

The test program exits with status 1 if any test fails.

The tests cover:

- **A full playthrough:** all 100 rooms played through key presses on a careful route, spending lives and restarting rooms along the way, ending *Rising Again*. Every background finishes.
- **Difficulty:** every room harder than the last.
- **Rules:** fixed spawn points, clearing in order, health, hazards, strikes, being shaken, the dash, collapse and hardcore permadeath.
- **Saving:** save slots and save/load (including corrupt files), and the timer.
- **Screens and frontend:** the bestiary, tips, the HUD and colours, and the console frontend (driven by a scripted console).
- **Settings and data:** `config.txt`, the profiler, and rejection of bad world data.

To also check for memory errors and undefined behaviour on Linux:

```sh
make -C tests clean
make -C tests CXXFLAGS="-std=c++17 -Wall -Wextra -fsanitize=address,undefined -g"
make -C tests clean
```

## Game Data

The world is defined by these tables in `sql/` (their schema is documented in `sql/game_data.sql`):

| File | Defines |
| --- | --- |
| `gauntlet_rooms.csv` | Each room's name, description and layout |
| `gauntlet_room_obstacles.csv` | Each room's obstacles, in the order they are cleared |
| `gauntlet_layouts.csv` | Room grids: size, door and entry tiles, and the wall each exit is on |
| `gauntlet_layout_rows.csv` | Each layout's floor plan, drawn with `.` for floor and `#` for wall |
| `gauntlet_spawn_points.csv` | The fixed EI and R spawn tiles of each layout, by slot |
| `gauntlet_restart_spawn_points.csv` | Where each layout's equipment moves after each restart of the room |
| `gauntlet_bonus_codes.csv` | Bonus codes and their minutes of unlimited lives (15 or 30) |
| `gauntlet_obstacle_boards.csv` | The shapes inside obstacles that can be entered, by room and clearing order (written by the layout tool) |
| `gauntlet_skills.csv` | The skills built with wands on those boards, and the room each first appears in |
| `journal_prompts.csv` | The idea questions the journal's `I` key suggests |
| `gauntlet_board_difficulty.csv` | How many pushes a line takes and how much it earns, by room; rows can only get harder |
| `gauntlet_obstacle_points.csv` | Where each layout places every obstacle but the last, which stands on the door |
| `gauntlet_hazards.csv` | Fixed hazard tiles in each layout and the health they cost |
| `gauntlet_exits.csv` | Connections between rooms (`north` through the door, `south` through the entry, whichever walls they are on) |
| `gauntlet_obstacles.csv` | The map symbol, name and description of each obstacle type |
| `gauntlet_equipment.csv` | The EI or R equipment that spawns in each slot |

Some rules the loader enforces:

- An obstacle that needs N EI spawns EI slots 1 to N of its room's layout, and likewise for R.
- Each obstacle type needs its own symbol, and it can't be one the map already uses (`.@ER#+-|^v:X`).
- Points and hazards can't share tiles with each other, the door or the entry, and must be on floor.
- From the entry, every room's equipment and obstacles must be reachable without crossing a hazard or an uncleared obstacle.

If a table is missing or inconsistent, the game stops at startup and names the file, line and problem.

The journal is separate from this world data. It is one CSV file, `~/my-journal.csv` unless you move it: a `date,entry` header, then one row per entry, like `2026-12-06,"Slept well."`, with the date as `YYYY-MM-DD` in local time. The game only ever adds rows to it, and if it finds a file it can't read as a journal, it says which row is the problem and leaves the file alone.

The layout tables were written by `tools/generate_gauntlet_layouts.py`, which uses no randomness and also checks that every room leaves room for mistakes and that restarts never make a room harder, on either a slot-order or a nearest-piece route. The game needs only the CSV files, so Python is only needed to regenerate them.

## Roadmap status

**From `docs/enhancements.md`, implemented:**

| Section | Items |
| --- | --- |
| Engine | 1 incremental redraw, 3 state machine, 5 everything allocated up front, 6 event queue, 8 `config.txt`, 9 modular loop, 10 profiler |
| Controls | 11 key bindings, 12 dash with cooldown, 14 look, 18 wait, 19 diagonal moves |
| Mechanics | 21 collisions, 26 shaken status, 28 and 40 hazards |
| World | 32, 35 (named zones), 36, 101 irregular rooms |
| Items | 41, 42, 43 |
| UI | 61 HUD with health, 62 damage and healing numbers, 63, 64, 65, 66 colour, 67, 68 screen shake on hits, 69 status display, 70 look shows each obstacle's needs |
| Game structure | 91, 92 three slots, 94, 95, 96 tips, 97 hardcore, 98 timer, 99 bestiary, 100 backgrounds |

**From `docs/plan.md`, implemented:**

- The game loop, state and modular structure.
- Data-driven descriptions and challenges.
- Three endings, chosen by how you played.
- Inventory and stats.
- Automated playthroughs and balance checked by simulation.
- The CMake build with packaging, and these instructions.

**Not integrated, and why:**

- **2** (fixed time-step) and **20** (charge): play is turn-based, one key at a time.
- **7** (seeded randomness), **33** (moving terrain) and **37** (procedural layouts): spawn points and layouts are fixed in the data, so each room is the same in every game.
- **13** (stamina) and **23** (hunger): health is already the drain on every move.
- **15**, **21 gravity** and **39**: the rooms are a flat grid.
- **16** (stealth): obstacles don't move or detect.
- **17** (combos): each clear needs fresh equipment.
- **22**, **24**, **25**, **29**, **31**, **48**, **49**, **50** and **93**: each would add, save or discount EI/R, or let you skip an obstacle's fixed cost.
- **27**: no NPCs.
- **30**: EI and R are already the ability resource.
- **34**: nothing for weather to act on.
- **38**: the single path from room 1 to 100 keeps each room harder than the last.
- **44**–**47**: no weapons, ammo or shop.

From the plan:

- **Typed text commands:** single-key input.
- **Branching story:** one path.
- **Playtesting with people:** needs players.
- **A v1.0 tag:** left to the maintainers.

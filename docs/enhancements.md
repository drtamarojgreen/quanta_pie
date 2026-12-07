# 100 Enhancement Ideas for Quanta_Pie

A list of 100 possible enhancements for the game, focusing on action-based gameplay. These ideas do not require any additional libraries or frameworks and can be implemented with standard C++.

## Core Engine & Performance
1.  Implement a more efficient text rendering engine.
2.  Create a fixed time-step game loop for consistent physics.
3.  Develop a state machine for managing game states (menu, playing, paused).
4.  Add a logging system for debugging (output to a file).
5.  Optimize memory usage by using object pooling for common entities like bullets or particles.
6.  Create a simple event queue system for handling inputs and game events.
7.  Implement a seed-based random number generator for reproducible procedural content.
8.  Develop a configuration file loader (e.g., `config.txt`) for game settings.
9.  Refactor the core loop to be more modular and extensible.
10. Add basic profiling tools to measure performance of different game systems.

## Player & Controls
11. Implement customizable keybindings.
12. Add a dash/dodge mechanic with a cooldown.
13. Introduce a stamina bar for actions like sprinting or dodging.
14. Allow the player to look in different directions without moving.
15. Implement a jump mechanic (for 2D platformer-style text-based rooms).
16. Add a stealth/crouch mode to reduce detection by enemies.
17. Implement a combo system for melee attacks (e.g., light-light-heavy).
18. Add a "wait" command to let a turn pass.
19. Allow for diagonal movement.
20. Implement a "charge" attack that gets stronger the longer the key is held.

## Gameplay Mechanics & Systems
21. Add a simple physics system for gravity and collisions (character-based).
22. Implement a day/night cycle that affects gameplay (e.g., enemy spawns).
23. Add a hunger/thirst system.
24. Implement a simple crafting system (e.g., combine two items to make a new one).
25. Add a skill tree or perk system for player progression.
26. Implement status effects (e.g., poison, slow, stun) for player and enemies.
27. Add a simple faction/reputation system.
28. Implement traps that can be placed by the player or found in the world.
29. Add a lock-picking mini-game.
30. Implement a simple "magic" or "tech" system with cooldowns instead of mana.

## World & Environment
31. Create destructible environments (e.g., breakable walls).
32. Add interactive objects (levers, buttons, pressure plates).
33. Implement moving platforms or other dynamic terrain.
34. Add weather effects (rain, snow) that have a gameplay impact.
35. Create special zones with unique properties (e.g., low-gravity, slippery ice).
36. Add persistent changes to the world (e.g., a door that stays unlocked).
37. Implement procedurally generated map layouts.
38. Add secret rooms and hidden passages.
39. Create multi-level rooms (verticality).
40. Add environmental hazards (e.g., lava pits, poison gas).

## Items & Inventory
41. Implement a weight-based inventory system.
42. Add consumable items (potions, food).
43. Implement equippable gear (armor, boots) with stats.
44. Add a weapon durability system.
45. Implement a quick-select slot for items.
46. Add special ammunition types for ranged weapons.
47. Implement a "junk" category for items with no use but to be sold.
48. Add key items that unlock new areas.
49. Implement a system for upgrading weapons and gear.
50. Add item sets that provide bonuses when worn together.

## Enemies & Combat
51. Add different enemy types with unique movement patterns.
52. Implement ranged enemies that shoot projectiles.
53. Add "elite" or "champion" versions of enemies with more health and damage.
54. Implement a simple enemy AI for pathfinding (e.g., A* on a grid).
55. Add enemies with special abilities (e.g., teleportation, healing).
56. Implement a stealth takedown system.
57. Add a parry/riposte mechanic for combat.
58. Implement a simple aggro system for enemies.
59. Add environmental "turrets" or static defenses.
60. Implement boss battles with multiple phases.

## UI & Feedback
61. Add a persistent HUD showing health, stamina, etc.
62. Implement "damage numbers" that appear on hit.
63. Add a mini-map or a compass.
64. Implement a quest log or journal.
65. Add a "look" command to get detailed descriptions of objects or enemies.
66. Implement color-coded text for different types of information (damage, dialogue, description).
67. Add a message log to review past events.
68. Implement screen shake effect (by printing offset text) for impacts.
69. Add visual indicators for status effects in the HUD.
70. Implement a "scan" or "inspect" mode to reveal enemy weaknesses.

## Puzzles & Secrets
71. Add Sokoban-style block-pushing puzzles.
72. Implement Simon Says-style memory puzzles.
73. Add riddles or logic puzzles given by NPCs or terminals.
74. Implement pressure plate puzzles that require multiple objects.
75. Add light-based puzzles (e.g., redirecting beams of light).
76. Implement sound-based puzzles (e.g., repeating a sequence of tones).
77. Add hidden codes or ciphers in item descriptions or the environment.
78. Implement time-based challenges or puzzles.
79. Add puzzles based on the day/night cycle.
80. Implement puzzles that require using items in clever ways.

## Audio & Immersion
81. Implement a simple sound system using ASCII bell characters (`\a`) for feedback.
82. Add different "footstep" sounds (text descriptions) for different terrain types.
83. Implement text-based "sound effects" for actions (e.g., "CLANG!", "WHOOSH!").
84. Add ambient text descriptions that change based on the environment.
85. Implement a system for NPCs to have "barks" or short, repeated lines of dialogue.
86. Add a "heartbeat" sound effect (text or bell) when the player is low on health.
87. Implement a "music" system that describes the current mood of the music.
88. Add sound-occlusion (e.g., "You hear a muffled sound from behind the door.").
89. Implement a system for enemies to make sounds that give away their position.
90. Add text-based feedback for weather sounds (e.g., "The pitter-patter of rain on the metal roof.").

## Game Structure & Meta-Features
91. Implement a save/load game system.
92. Add multiple save slots.
93. Implement a "New Game+" mode with increased difficulty.
94. Add an achievement or trophy system.
95. Implement a statistics screen (e.g., enemies killed, distance traveled).
96. Add an in-game tutorial.
97. Implement a "hardcore" mode with permadeath.
98. Add a speedrun timer.
99. Implement a "lore" or "bestiary" section in the menu that fills out as you discover things.
100. Add different starting classes or backgrounds with unique stats or equipment.

## Follow-up ideas

101. **Support irregular room outlines and balanced spawn placement.** Done: `sql/gauntlet_layout_rows.csv` gives each of the 100 rooms its own floor plan, and `tools/generate_gauntlet_layouts.py` places its exits and items and checks the cost of the full run.

## Play time and scaling plan: 1,000 and 10,000 rooms

This section estimates how long the current 100-room game takes, then plans how to grow it. Nothing here has been built yet.

### How long the 100-room game takes

These figures come from a model of the shipped rooms, not from timing real players. It applies the game's movement, healing, restart and life rules, but its typing speeds, pauses and wandering rates are assumptions. As a check, it gives 31 collapses for the slot-order route, the same as the real test playthrough. It does not model dashing, which would shorten every route somewhat.

| Player (Balanced unless noted) | Assumptions | Key presses | Collapses | Playing | Waiting for lives | Total |
| --- | --- | --- | --- | --- | --- | --- |
| Expert, fast (Steadfast) | Nearest item first, 5 keys/s, 1 s per room, 0.5 s per obstacle | 16,979 | 18 | 1.1 h | 6.2 h | **7.3 h** |
| Expert, fast | As above | 17,331 | 22 | 1.1 h | 8.1 h | **9.2 h** |
| Expert, steady | 2% wandering, 3 keys/s, 3 s per room, 1 s per obstacle | 17,732 | 25 | 2.0 h | 8.9 h | **10.9 h** |
| Novice, good | 5% wandering, 1.5 keys/s, 20 s per room, 5 s per obstacle | 18,329 | 28 | 5.5 h | 7.7 h | **13.1 h** |
| Novice, typical | 10% wandering, otherwise as above | 19,895 | 34 | 5.9 h | 10.2 h | **16.1 h** |
| Novice, slow | 10% wandering, 1 key/s, 30 s per room, 8 s per obstacle | 19,895 | 34 | 8.9 h | 7.7 h | **16.6 h** |
| Novice, struggling | 20% wandering, 1.5 keys/s, 20 s per room, 5 s per obstacle | 21,953 | 45 | 6.4 h | 14.9 h | **21.3 h** |

- **Summary:** an expert needs roughly 7 to 11 hours and a novice roughly 13 to 21. Most of the time is waiting for lives, not walking. Waits grew when later rooms were made harder, so that each stretch of the game asks more than the last.
- **Bonus codes:** using all four shipped codes (2 hours of unlimited lives) cuts the good novice's total to 7.1 h, the typical novice's to 9.6 h, the slow novice's to 12.6 h and the struggling novice's to 15.3 h.
- **Sessions:** waiting happens in real time, so most players would spread a run over several sittings.

**Not yet reflected above:** the model doesn't include the obstacle boards in rooms 44, 49, 54 and on to 99. They cost no health and can replace walking in 12 of the rooms, so those rooms are easier than modelled, but pushing wands into lines adds playing time.

### How the challenge rises

From about room 40 on, each ten rooms cost more health than the ten before, for a player taking the nearest item on a first attempt:

| Rooms | Moves per room | Healing minus moves, per room | Collapses (Balanced) |
| --- | --- | --- | --- |
| 1-10 | 20 | +4 | 0 |
| 11-20 | 42 | +11 | 0 |
| 21-30 | 66 | +13 | 0 |
| 31-40 | 102 | +1 | 0 |
| 41-50 | 137 | -11 | 1 |
| 51-60 | 160 | -9 | 1 |
| 61-70 | 204 | -30 | 3 |
| 71-80 | 245 | -49 | 4 |
| 81-90 | 281 | -60 | 6 |
| 91-100 | 316 | -75 | 7 |

The generator spreads equipment further out in later rooms (`REACH_BY_ROOM`) to keep this rising, since healing rises with the obstacles. Obstacle boards rise separately: `sql/gauntlet_board_difficulty.csv` sets how many pushes a line takes and what it earns, on top of larger shapes and more kinds of wand.

### Balance problems found and fixed

Two problems turned up in this evaluation, and both are now fixed:

1. **Room 44 could stop a player for good.** Its obstacles cut a narrow ring corridor, so walking dominated and moving equipment barely helped. A player wandering about 15% more than needed collapsed there indefinitely. The generator now avoids obstacle placements that force long detours, room 44 has wider corridors, and every room must be winnable from full health by a Swift player (80 health) wandering 25% more than needed, on both routes below. A test plays all 100 rooms that way in the real game.
2. **Restarts didn't always help a nearest-item player.** Restarts were only checked on a slot-order route. The generator now requires each restart to be no harder on both slot-order and nearest-item routes, and the last to be cheaper on both, which all 100 rooms meet.

**Remaining limit:** the margin is 25%, not unlimited. In the model, a Swift player collecting in slot order and wandering 50% more than needed still gets stuck, at room 96.

### What was measured

The benchmarks used synthetic worlds made by repeating the shipped layouts, with every room keeping its own copy as it does today. They ran on the development Linux machine, built with `-O2`. Times will differ on other machines, so the growth pattern matters more than the exact values.

| Measure | 100 rooms | 1,000 rooms | 10,000 rooms | Grows with |
| --- | --- | --- | --- | --- |
| Obstacles | 715 | 9,715 | 99,715 | Rooms |
| Equipment pieces | 5,050 | 95,050 | 995,050 | Rooms |
| World data (CSV files) | 160 KB | 1.8 MB | 19.4 MB | Rooms |
| Save file | 6.2 KB | 107 KB | 1.1 MB | Rooms |
| Load the data | 11 ms | 86 ms | 864 ms | Rooms |
| Build the rooms (new game) | 5 ms | 44-57 ms | 451-657 ms | Rooms |
| Load a save | 5 ms | 73 ms | 827 ms | Rooms |
| Write a save | 0.08 ms | 2.2 ms | 21 ms | Rooms |
| Memory after building | 5 MB | 37 MB | 356 MB | Rooms |
| Peak memory (during a load) | 8 MB | 67 MB | 663 MB | Rooms |
| Take a turn | under 0.001 ms | under 0.001 ms | under 0.001 ms | Nothing |
| Build one screen | 0.009 ms | 0.025 ms | 0.4 ms | Rooms |
| Screen height | 39 lines | 129 lines | 1,029 lines | Rooms |

- **Largest data files:** at 100 rooms, restart positions take 34% of the data and hazards 18%. Each hazard row repeats the same name and description.
- **Default build:** an unoptimized build was about 3.4 times slower to load at 1,000 rooms (324 ms against 86 ms). The default build is now optimized.
- **Other timings at 100 rooms:** the layout generator takes about 50 s and the full test suite about 23 s.

### What the numbers mean

- **Play speed is not the problem.** A turn only looks at the current room, so turn time does not grow with the world.
- **Memory is not a problem at 1,000 rooms.** At 10,000, a 663 MB peak is too much for a text game, and a load holds two complete worlds in memory.
- **The screen breaks first.** The mini-map adds a line per ten rooms, so it no longer fits at 1,000 rooms. Even the current 39 lines need a tall terminal.
- **Waiting at each load is the main cost.** At 10,000 rooms, startup takes about 1.3 s in an optimized build (load plus build),. Loading a save takes a further 0.8 s, with a freeze of up to 0.7 s on each new game.

### The difficulty rules stop at room 100

Room *n* needs *n* EI and R in total, but no room can hold more than 100: ten obstacles of the hardest type, which needs ten each. So a design decision has to come before any scaling work:

| Option | Pieces at 1,000 rooms | Pieces at 10,000 rooms | Effect |
| --- | --- | --- | --- |
| **A. Plateau:** every later room is as hard as room 100 | 95,050 | 995,050 | Simple, but difficulty stops rising. The figures above assume this. |
| **B. Keep the formula:** room *n* needs *n* pieces | 500,500 | 50,005,000 | Needs up to 1,000 obstacles in one room, which no 17×9 grid can hold. At about 145 bytes per piece, a world of 10,000 rooms would need roughly 7 GB, and about double that during a load (extrapolated, not measured). Not workable. |
| **C. New challenge past room 100 (recommended):** keep about 100 pieces per room and add new rules, such as harder hazards, less healing or moving obstacles | About 95,000 | About 995,000 | Keeps the game getting harder at the plateau's size. Needs design work and new content. |

### How long a bigger game would take

This assumes rooms past 100 play like rooms 91-100 (option A) and uses the same speed assumptions. It is a rough extrapolation.

| Time spent playing (excluding waits) | 100 rooms | 1,000 rooms | 10,000 rooms |
| --- | --- | --- | --- |
| Expert | 1-2 h | 22-38 h | 230-395 h |
| Novice | 6-9 h | 80-125 h | 850-1,330 h |

Waiting would add to this. Late in the game both kinds of player collapse about 0.7 times per room, and lives return at 2 per hour, so 1,000 rooms means about 200 to 300 extra hours and 10,000 rooms about 2,100 to 3,200.

**Decision:** the target is 1,000 rooms as one continuous run. A move to 10,000 would need chapters or an endless mode, because the problem at that size is player time, not software.

### Plan

| Phase | Work | Needed for 1,000 rooms | Needed for 10,000 rooms |
| --- | --- | --- | --- |
| 0. Optimize the default build | Done: CMake and the test Makefile now build optimized by default. | Yes | Yes |
| 1. Decide the design | Choose the difficulty option above and the pacing below | Yes | Yes |
| 2. Fix the screen | Show only the current zone on the mini-map, with the overall position as a number, and keep the screen a fixed height | Yes | Yes |
| 3. Shrink the data | Let many rooms share one layout, move hazard text to its own table, and work out chained exits and repeated room names instead of storing them | Recommended | Yes |
| 4. Shrink saves | Store only what differs from a fresh game: the furthest room, the current room's state and any restarted rooms | Recommended | Yes |
| 5. Load rooms on demand | Build only the room being played, share item names and descriptions between pieces, and stop holding two worlds during a load | No | Yes |
| 6. Create content | Add shape families (there are ten now, with ten variants each), and decide how far every room really needs its own shape | Yes | Yes |
| 7. Speed up tools and tests | Speed up the generator, and sample rooms in everyday tests while running the full playthrough on a schedule | Yes | Yes |

**Expected results, to be measured when built:**

- **Data (phase 3):** layouts are about 80% of the data, so sharing 100 of them should keep the world well under 1 MB at any size, once the room, obstacle and exit tables are also compact.
- **Saves (phase 4):** a few KB at most, whatever the world size.
- **Loading (phase 5):** startup and loading should stay near today's 100-room times, and memory should stay in the tens of MB.

**Tools and tests, projected from today's speed:**

- **Generator:** about 8 minutes at 1,000 rooms and about 80 minutes at 10,000.
- **One playthrough in the test suite:** the longer late rooms should take about a minute at 1,000 rooms and over 10 minutes at 10,000, for each background tested.

**Pacing decisions to make with the design:**

- **Life timer:** at 1,000 rooms or more, 30 minutes per life could mean days of waiting. Consider faster regeneration, or a life awarded per zone cleared.
- **Bonus codes:** the four shipped codes are a small share of a much longer run, so more may be needed.
- **Checkpoints:** collapses restart only the current room today, which still suits a long run. Chapters would also give players natural places to stop.
- **Saves and clocks:** a run lasting weeks makes saving more important, so consider saving automatically on each new room.

### Suggested order

1. Choose the difficulty option past room 100.
2. Do phases 2, 3, 4, 6 and 7 for 1,000 rooms, then measure again to see whether phase 5 is needed.

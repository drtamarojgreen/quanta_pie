#include "TestRunner.h"
#include "TestData.h"
#include "../src/environments/Gauntlet.h"
#include "../src/environments/Hud.h"
#include <cstdio>
#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

int sign(int value) {
    return (value > 0) - (value < 0);
}

// Presses the first key bound to a command, exactly as a player would.
bool press(Gauntlet& game, Command command) {
    std::vector<char> keys = game.getKeyBindings().keysFor(command);
    return !keys.empty() && game.handleKey(keys.front());
}

Command moveToward(int dx, int dy) {
    if (dy < 0) return dx < 0 ? Command::MoveNorthWest : dx > 0 ? Command::MoveNorthEast : Command::MoveNorth;
    if (dy > 0) return dx < 0 ? Command::MoveSouthWest : dx > 0 ? Command::MoveSouthEast : Command::MoveSouth;
    return dx < 0 ? Command::MoveWest : Command::MoveEast;
}

// The move that leaves through a wall on the given side of the room.
Command exitMove(Direction side) {
    return side == Direction::North  ? Command::MoveNorth
         : side == Direction::East   ? Command::MoveEast
         : side == Direction::South  ? Command::MoveSouth
                                     : Command::MoveWest;
}

// The cheapest route to every tile, as a careful player would walk it: each step costs 1 and
// a hazard its damage on top; uncleared obstacles cannot be crossed. kUnreachable if there is none.
constexpr int kUnreachable = 1 << 30;
std::vector<int> routeCosts(const Gauntlet& game, std::vector<Position>& previous) {
    const RoomLayout& layout = game.getCurrentLayout();
    auto index = [&layout](const Position& p) { return p.y * layout.width + p.x; };
    auto passable = [&game](const Position& p) {
        for (RoomObject* object : game.getCurrentRoom()->getObjects()) {
            const Obstacle* obstacle = dynamic_cast<const Obstacle*>(object);
            if (obstacle && !obstacle->isCleared() && obstacle->getPosition() == p) {
                return false;
            }
        }
        return true;
    };
    const Direction directions[] = {Direction::North, Direction::NorthEast, Direction::East, Direction::SouthEast,
                                    Direction::South, Direction::SouthWest, Direction::West, Direction::NorthWest};
    std::vector<int> cost(layout.width * layout.height, kUnreachable);
    previous.assign(cost.size(), Position());
    std::set<std::pair<int, int>> frontier; // (cost, tile index), cheapest first
    Position start = game.getPlayer().getPosition();
    cost[index(start)] = 0;
    frontier.insert({0, index(start)});
    while (!frontier.empty()) {
        auto [here_cost, here_index] = *frontier.begin();
        frontier.erase(frontier.begin());
        Position here(here_index % layout.width, here_index / layout.width);
        for (Direction direction : directions) {
            Position next = here.step(direction);
            if (!layout.contains(next) || !passable(next)) {
                continue;
            }
            const Hazard* hazard = layout.hazardAt(next);
            int next_cost = here_cost + 1 + (hazard ? hazard->damage : 0);
            if (next_cost < cost[index(next)]) {
                frontier.erase({cost[index(next)], index(next)});
                cost[index(next)] = next_cost;
                previous[index(next)] = here;
                frontier.insert({next_cost, index(next)});
            }
        }
    }
    return cost;
}

// The first step of the cheapest route to a tile.
Position nextStepToward(const Gauntlet& game, const Position& target) {
    const RoomLayout& layout = game.getCurrentLayout();
    std::vector<Position> previous;
    std::vector<int> cost = routeCosts(game, previous);
    auto index = [&layout](const Position& p) { return p.y * layout.width + p.x; };
    if (!layout.contains(target) || cost[index(target)] == kUnreachable) {
        return Position();
    }
    Position start = game.getPlayer().getPosition();
    Position step = target;
    while (previous[index(step)] != start) {
        step = previous[index(step)];
    }
    return step;
}

// Walks the cheapest route to a tile in the current room, one key press per step. A collapse
// on the way ends the walk: the room has restarted, so the route no longer means anything.
bool walkTo(Gauntlet& game, const Position& target) {
    int collapses = game.getStats().getCollapses();
    for (int guard = 0; guard < 64 && game.getPlayer().getPosition() != target; ++guard) {
        Position at = game.getPlayer().getPosition();
        Position next = nextStepToward(game, target);
        if (!next.isValid() || !press(game, moveToward(sign(next.x - at.x), sign(next.y - at.y)))) {
            return false;
        }
        if (game.getStats().getCollapses() != collapses) {
            return false;
        }
    }
    return game.getPlayer().getPosition() == target;
}

// The tile just south of the door in a room whose door leaves north, like room 1.
Position besideDoor(const RoomLayout& layout) {
    return {layout.door.x, layout.door.y + 1};
}

// The cheapest tile to stand on next to a tile, for working through an obstacle there.
Position beside(const Gauntlet& game, const Position& tile) {
    const RoomLayout& layout = game.getCurrentLayout();
    std::vector<Position> previous;
    std::vector<int> cost = routeCosts(game, previous);
    Position best;
    int best_cost = kUnreachable;
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            Position next(tile.x + dx, tile.y + dy);
            if (layout.contains(next) && cost[next.y * layout.width + next.x] < best_cost) {
                best = next;
                best_cost = cost[next.y * layout.width + next.x];
            }
        }
    }
    return best;
}

Position beside(const Gauntlet& game, const Obstacle* obstacle) {
    return beside(game, obstacle->getPosition());
}

// Whether the player is carrying this piece of equipment.
bool carrying(const Gauntlet& game, const Equipment* piece) {
    const std::vector<Tool*>& tools = game.getPlayer().getTools();
    return std::find(tools.begin(), tools.end(), piece) != tools.end();
}

// Collects the equipment out for the room's next obstacle, in slot order, and clears it.
// Returns false if something went wrong; if the player collapses on the way it stops early and
// sets collapsed, since the room has started over.
bool tryClearActiveObstacle(Gauntlet& game, bool& collapsed) {
    int collapses = game.getStats().getCollapses();
    auto fell = [&]() { return game.getStats().getCollapses() != collapses; };
    Obstacle* obstacle = game.getActiveObstacle();
    ASSERT_TRUE(obstacle != nullptr);
    int need_ei = obstacle->getRequiredEmotionalIntelligence();
    int need_r = obstacle->getRequiredResilience();

    for (const Equipment* piece : game.getEnvironment().getEquipmentFor(obstacle)) {
        if (!carrying(game, piece) && !walkTo(game, piece->getPosition())) {
            collapsed = fell();
            ASSERT_TRUE(collapsed);
            return true;
        }
    }
    ASSERT_EQ(game.getPlayer().getEmotionalIntelligence(), need_ei);
    ASSERT_EQ(game.getPlayer().getResilience(), need_r);

    if (!walkTo(game, beside(game, obstacle))) {
        collapsed = fell();
        ASSERT_TRUE(collapsed);
        return true;
    }
    ASSERT_TRUE(press(game, Command::Clear));
    ASSERT_TRUE(obstacle->isCleared());
    // Everything is spent, though a piece of the next wave may have appeared underfoot
    ASSERT_TRUE(game.getPlayer().getEmotionalIntelligence() + game.getPlayer().getResilience() <= 1);
    return true;
}

// As above, for scenarios where the player has the health to spare.
bool clearActiveObstacle(Gauntlet& game) {
    bool collapsed = false;
    ASSERT_TRUE(tryClearActiveObstacle(game, collapsed));
    ASSERT_TRUE(!collapsed);
    return true;
}

// Moves a game's wall clock on by enough for the next life to come back, and wakes the game.
void waitForNextLife(Gauntlet& game) {
    static long long skipped = 0;
    skipped += Gauntlet::kLifeRegenMilliseconds;
    game.setWallClock([]() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count() + skipped;
    });
    game.execute(Command::Wait);
}

// Clears every obstacle in the current room in order and walks through its door, starting the
// room over after any collapse and waiting out the clock if the lives run out.
bool clearCurrentRoom(Gauntlet& game) {
    int number = game.getCurrentRoomNumber();
    Room* next = game.getCurrentRoom()->getExit(Environment::kForward);
    for (int attempt = 0; attempt < 100; ++attempt) {
        bool collapsed = false;
        while (!collapsed && game.getActiveObstacle()) {
            ASSERT_TRUE(tryClearActiveObstacle(game, collapsed));
        }
        if (!collapsed && next) {
            int collapses = game.getStats().getCollapses();
            if (walkTo(game, game.getCurrentLayout().door)) {
                ASSERT_TRUE(press(game, exitMove(game.getCurrentLayout().door_side)));
                ASSERT_EQ(game.getCurrentRoom(), next);
                ASSERT_TRUE(game.getEnvironment().isRoomCleared(number));
                return true;
            }
            collapsed = game.getStats().getCollapses() != collapses;
            ASSERT_TRUE(collapsed);
        }
        if (!collapsed) {
            return true;
        }
        if (game.getState() == GameState::OutOfLives) {
            waitForNextLife(game);
            ASSERT_TRUE(game.getState() == GameState::Playing);
        }
    }
    return false;
}

bool drainEventsContain(Gauntlet& game, GameEventType type) {
    bool found = false;
    GameEvent event;
    while (game.pollEvent(event)) {
        found = found || event.type == type;
    }
    return found;
}

// A fresh, empty directory under the system temp directory for save slots.
std::string tempDirectory(const std::string& name) {
    std::filesystem::path directory = std::filesystem::temp_directory_path() / ("quantapie_saves_" + name);
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    return directory.string();
}

GameOptions savingTo(const std::string& directory) {
    GameOptions options;
    options.save_directory = directory;
    options.home_directory = directory; // Never the player's real journal
    return options;
}

// Replaces the value of one "label value" line in a save file's text.
std::string withLine(std::string text, const std::string& label, const std::string& value) {
    size_t start = text.find("\n" + label + " ") + 1;
    size_t end = text.find('\n', start);
    return text.replace(start, end - start, label + " " + value);
}

bool logContains(const Gauntlet& game, const std::string& message) {
    for (const std::string& line : game.getMessageLog().getMessages()) {
        if (line == message) {
            return true;
        }
    }
    std::cerr << "Not in the message log: " << message << std::endl;
    return false;
}

// Walks back and forth beside the entry until the player collapses (or the run ends).
bool walkUntilCollapse(Gauntlet& game) {
    ASSERT_TRUE(walkTo(game, game.getCurrentLayout().entry));
    int collapses = game.getStats().getCollapses();
    for (int guard = 0; guard < 1000; ++guard) {
        if (game.getStats().getCollapses() > collapses || game.getState() == GameState::Defeated) {
            return true;
        }
        // Any floor beside the entry that is not a hazard will do, and back again.
        const RoomLayout& layout = game.getCurrentLayout();
        Position entry = layout.entry;
        Position target = entry;
        if (game.getPlayer().getPosition() == entry) {
            for (Direction direction : {Direction::West, Direction::East, Direction::North, Direction::South}) {
                Position next = entry.step(direction);
                if (layout.contains(next) && !layout.hazardAt(next) && nextStepToward(game, next).isValid()) {
                    target = next;
                    break;
                }
            }
        }
        Position at = game.getPlayer().getPosition();
        if (!press(game, moveToward(sign(target.x - at.x), sign(target.y - at.y)))) {
            return false;
        }
    }
    return false;
}

} // namespace

// Test case: default key bindings, rebinding and loading a bindings config
bool testKeyBindings_DefaultsRebindAndLoad() {
    KeyBindings bindings;
    ASSERT_TRUE(bindings.commandFor('w') == Command::MoveNorth);
    ASSERT_TRUE(bindings.commandFor('q') == Command::MoveNorthWest);
    ASSERT_TRUE(bindings.commandFor('s') == Command::Wait);
    ASSERT_TRUE(bindings.commandFor('f') == Command::Clear);
    ASSERT_TRUE(bindings.commandFor('?') == Command::None);
    ASSERT_TRUE(bindings.commandFor(' ') == Command::None);

    bindings.bind('k', Command::MoveNorth);
    bindings.unbind('w');
    ASSERT_TRUE(bindings.commandFor('w') == Command::None);
    ASSERT_TRUE(bindings.keysFor(Command::MoveNorth) == std::vector<char>{'k'});

    std::istringstream config("# arrow-free layout\n8 = move_north\n2 = move_south\n\nf = none\n");
    ASSERT_TRUE(bindings.load(config));
    ASSERT_TRUE(bindings.commandFor('8') == Command::MoveNorth);
    ASSERT_TRUE(bindings.commandFor('2') == Command::MoveSouth);
    ASSERT_TRUE(bindings.commandFor('f') == Command::None);

    std::istringstream bad("9 = move_north\nzz = wait\n");
    ASSERT_TRUE(!bindings.load(bad));
    ASSERT_TRUE(bindings.commandFor('9') == Command::None); // A bad config changes nothing

    bindings.resetToDefaults();
    ASSERT_TRUE(bindings.commandFor('w') == Command::MoveNorth);
    ASSERT_TRUE(KeyBindings::commandFromName(KeyBindings::commandName(Command::Save)) == Command::Save);
    return true;
}

// BDD-style test: a new game starts at the entry of room 1 with a clear objective
bool testGauntlet_StartsInFirstRoom() {
    Gauntlet game(kSqlDir);
    ASSERT_EQ(game.getRoomCount(), 100);
    ASSERT_EQ(game.getCurrentRoomNumber(), 1);
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_TRUE(game.getPlayer().getPosition() == game.getCurrentLayout().entry);
    ASSERT_EQ(game.getObjective(),
              "Collect 1 EI from the E and R tiles, then stand next to ? Self-Doubt and press 'f'.");
    GameEvent event;
    ASSERT_TRUE(game.pollEvent(event));
    ASSERT_TRUE(event.type == GameEventType::RoomEntered);
    ASSERT_EQ(event.message, "You enter Room 1: Hall of Echoes I. ? Self-Doubt blocks the north door.");
    ASSERT_TRUE(!game.pollEvent(event));
    return true;
}

// BDD-style test: the player moves in eight directions and walls stop them
bool testGauntlet_DiagonalMovementAndWalls() {
    Gauntlet game(kSqlDir);
    // WHEN the player steps northwest from the entry (6,6)
    ASSERT_TRUE(press(game, Command::MoveNorthWest));
    // THEN they move diagonally and a turn passes
    ASSERT_TRUE(game.getPlayer().getPosition() == Position(5, 5));
    ASSERT_EQ(game.getStats().getTurns(), 1);
    ASSERT_TRUE(press(game, Command::MoveSouthEast));
    ASSERT_TRUE(game.getPlayer().getPosition() == Position(6, 6));

    // WHEN they walk into the wall of the room's cut corner, inside the grid
    ASSERT_TRUE(walkTo(game, {3, 6}));
    drainEventsContain(game, GameEventType::PickedUp);
    ASSERT_TRUE(!press(game, Command::MoveWest));
    ASSERT_TRUE(!press(game, Command::MoveSouthWest));
    // THEN they stay put, no turn passes, and the blocked moves are recorded
    ASSERT_TRUE(game.getPlayer().getPosition() == Position(3, 6));
    ASSERT_EQ(game.getStats().getBlockedMoves(), 2);
    ASSERT_TRUE(drainEventsContain(game, GameEventType::Blocked));

    // AND there is no way south out of the first room
    ASSERT_TRUE(walkTo(game, game.getCurrentLayout().entry));
    ASSERT_TRUE(!press(game, Command::MoveSouth));
    ASSERT_EQ(game.getCurrentRoomNumber(), 1);
    return true;
}

// BDD-style test: walking onto a fixed spawn point collects the equipment there
bool testGauntlet_CollectsEquipmentFromSpawnPoints() {
    Gauntlet game(kSqlDir);
    const RoomLayout& layout = game.getCurrentLayout();
    ASSERT_TRUE(walkTo(game, layout.ei_spawns[1])); // Nothing spawns on the 2nd EI tile in room 1
    ASSERT_EQ(game.getPlayer().getEmotionalIntelligence(), 0);
    ASSERT_TRUE(walkTo(game, layout.ei_spawns[0]));
    ASSERT_EQ(game.getPlayer().getEmotionalIntelligence(), 1);
    ASSERT_EQ(game.getStats().getEmotionalIntelligenceCollected(), 1);
    ASSERT_EQ(game.getMessageLog().getMessages().back(),
              "You pick up the Mirror of Self-Awareness (+1 EI).");
    ASSERT_EQ(game.getObjective(), "Clear ? Self-Doubt: stand next to ? Self-Doubt and press 'f'.");
    return true;
}

// BDD-style test: the obstacle blocks the door and can only be cleared up close with enough EI and R
bool testGauntlet_ObstacleRules() {
    Gauntlet game(kSqlDir);
    const RoomLayout& layout = game.getCurrentLayout();
    ASSERT_TRUE(walkTo(game, besideDoor(layout)));

    // Walking into the obstacle is blocked
    ASSERT_TRUE(!press(game, Command::MoveNorth));
    ASSERT_TRUE(game.getPlayer().getPosition() == besideDoor(layout));

    // Clearing without the EI it needs fails, and the obstacle strikes back
    int health = game.getPlayer().getHealth();
    ASSERT_TRUE(!press(game, Command::Clear));
    ASSERT_TRUE(logContains(game, "Self-Doubt needs 1 EI; you carry 0 EI and 0 R."));
    ASSERT_TRUE(logContains(game, "Self-Doubt strikes back: -2 health."));
    ASSERT_EQ(game.getPlayer().getHealth(), health - 2);
    ASSERT_TRUE(game.getPlayer().hasStatus(StatusEffect::Shaken));
    ASSERT_EQ(game.getStats().getStrikesTaken(), 1);

    // Clearing from a distance fails even when equipped
    ASSERT_TRUE(walkTo(game, layout.ei_spawns[0]));
    ASSERT_TRUE(!press(game, Command::Clear));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Stand next to ? Self-Doubt to work through it.");

    // Up close and equipped, it clears and the equipment is spent
    ASSERT_TRUE(walkTo(game, {5, 1}));
    ASSERT_TRUE(press(game, Command::Clear));
    ASSERT_TRUE(game.getActiveObstacle() == nullptr);
    ASSERT_TRUE(game.getEnvironment().isRoomCleared(1));
    ASSERT_EQ(game.getPlayer().getEmotionalIntelligence(), 0);
    ASSERT_TRUE(game.getStats().hasAchievement(Achievement::FirstStep));
    ASSERT_TRUE(drainEventsContain(game, GameEventType::AchievementUnlocked));
    ASSERT_EQ(game.getObjective(), "Head north through the door to Room 2.");
    ASSERT_EQ(game.getLastHealthChange(), 7); // Type 1 restores 10 + 3
    ASSERT_TRUE(!press(game, Command::Clear)); // Nothing left to clear
    return true;
}

// BDD-style test: a room's obstacles are cleared one at a time, each bringing out the next one's equipment
bool testGauntlet_ObstaclesClearInOrderAndRefillSpawns() {
    std::string directory = writeWorld("order", customWorldTables());
    Gauntlet game(directory);
    ASSERT_TRUE(clearCurrentRoom(game));

    // GIVEN room 2: N Nerves at (2,0), then C Crossed Wires on the door at (3,0)
    ASSERT_EQ(game.getCurrentRoomNumber(), 2);
    const std::vector<Obstacle*>& obstacles = game.getEnvironment().getObstacles(2);
    ASSERT_EQ(obstacles.size(), 2u);
    ASSERT_EQ(obstacles[0]->getLabel(), "N Nerves");
    ASSERT_EQ(obstacles[1]->getLabel(), "C Crossed Wires");
    ASSERT_TRUE(logContains(game, "You enter Room 2: Study. 2 obstacles block the north door."));

    // WHEN the player tries the door obstacle first
    ASSERT_TRUE(walkTo(game, game.getCurrentLayout().ei_spawns[0]));
    ASSERT_TRUE(walkTo(game, {4, 1}));
    ASSERT_TRUE(!press(game, Command::Clear));
    // THEN it has to wait for the first
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Crossed Wires has to wait: work through N Nerves first.");
    ASSERT_TRUE(press(game, Command::Look));
    ASSERT_TRUE(press(game, Command::MoveNorthWest));
    ASSERT_EQ(game.getMessageLog().getMessages().back(),
              "To the northwest: C Crossed Wires (type 3, needs 3 EI). Someone heard something you never said. "
              "It waits behind N Nerves.");

    // WHEN the first is cleared, standing on a spawn point of the next wave
    ASSERT_TRUE(walkTo(game, {2, 1}));
    ASSERT_TRUE(press(game, Command::Clear));
    // THEN the spawn points refill with what the second needs, the piece underfoot is picked up,
    // and the door stays shut
    ASSERT_TRUE(drainEventsContain(game, GameEventType::EquipmentSpawned));
    ASSERT_EQ(game.getActiveObstacle(), obstacles[1]);
    ASSERT_EQ(game.getPlayer().getEmotionalIntelligence(), 1);
    ASSERT_EQ(Hud::renderRoom(game)[1], "#...C...#");
    ASSERT_EQ(Hud::renderRoom(game)[2], "#.E@.E..#");
    ASSERT_TRUE(!press(game, Command::MoveNorthEast)); // Onto the door obstacle
    ASSERT_EQ(game.getObjective(), "Collect 2 EI from the E and R tiles, then stand next to C Crossed Wires and press 'f'.");

    // WHEN the second is cleared too, THEN the door opens
    ASSERT_TRUE(clearActiveObstacle(game));
    // Clearing a type 3 restores up to 19 health, capped at the maximum
    ASSERT_TRUE(game.getLastHealthChange() > 0 && game.getLastHealthChange() <= 19);
    ASSERT_TRUE(logContains(game, "You work through Crossed Wires, spending 3 EI (+" +
                                  std::to_string(game.getLastHealthChange()) + " health). The way north is open."));
    ASSERT_TRUE(walkTo(game, game.getCurrentLayout().door));
    ASSERT_TRUE(press(game, Command::MoveNorth));
    ASSERT_EQ(game.getCurrentRoomNumber(), 3);
    std::filesystem::remove_all(directory);
    return true;
}

// BDD-style test: looking reveals a neighbouring tile without moving or taking a turn
bool testGauntlet_LookWithoutMoving() {
    Gauntlet game(kSqlDir);
    ASSERT_TRUE(walkTo(game, besideDoor(game.getCurrentLayout())));
    Position before = game.getPlayer().getPosition();
    int turns = game.getStats().getTurns();

    ASSERT_TRUE(press(game, Command::Look));
    ASSERT_TRUE(game.getState() == GameState::Looking);
    ASSERT_TRUE(press(game, Command::MoveNorth));
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_EQ(game.getMessageLog().getMessages().back(),
              "To the north: ? Self-Doubt (type 1, needs 1 EI). A fog of 'I can't do this' hangs across the doorway.");
    ASSERT_TRUE(game.getPlayer().getPosition() == before);
    ASSERT_EQ(game.getStats().getTurns(), turns);

    ASSERT_TRUE(press(game, Command::Look));
    ASSERT_TRUE(press(game, Command::MoveSouth));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "To the south: open floor.");

    // Any non-direction key cancels looking
    ASSERT_TRUE(press(game, Command::Look));
    ASSERT_TRUE(!press(game, Command::Wait));
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_EQ(game.getStats().getWaits(), 0);
    return true;
}

// BDD-style test: waiting passes a turn; pausing freezes play until resumed
bool testGauntlet_WaitAndPause() {
    Gauntlet game(kSqlDir);
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_EQ(game.getStats().getTurns(), 1);
    ASSERT_EQ(game.getStats().getWaits(), 1);

    ASSERT_TRUE(press(game, Command::Pause));
    ASSERT_TRUE(game.getState() == GameState::Paused);
    ASSERT_TRUE(!press(game, Command::MoveNorth));
    ASSERT_TRUE(!press(game, Command::Wait));
    ASSERT_TRUE(game.getPlayer().getPosition() == game.getCurrentLayout().entry);
    ASSERT_EQ(game.getStats().getTurns(), 1);

    ASSERT_TRUE(press(game, Command::Pause));
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_TRUE(press(game, Command::MoveNorth));
    return true;
}

// BDD-style test: going back keeps the world as the player left it
bool testGauntlet_BacktrackKeepsWorldState() {
    Gauntlet game(kSqlDir);
    ASSERT_TRUE(clearCurrentRoom(game));
    ASSERT_EQ(game.getCurrentRoomNumber(), 2);
    ASSERT_TRUE(game.getPlayer().getPosition() == game.getCurrentLayout().entry);

    // WHEN the player steps back south from the entry
    ASSERT_TRUE(press(game, Command::MoveSouth));

    // THEN they are at room 1's door, its obstacle stays cleared and nothing respawns
    ASSERT_EQ(game.getCurrentRoomNumber(), 1);
    ASSERT_TRUE(game.getPlayer().getPosition() == game.getCurrentLayout().door);
    ASSERT_TRUE(game.getEnvironment().isRoomCleared(1));
    ASSERT_EQ(game.getCurrentRoom()->getObjects().size(), 0u);
    ASSERT_EQ(game.getStats().getBacktracks(), 1);
    ASSERT_EQ(game.getStats().getFurthestRoom(), 2);

    // AND they can go forward again
    ASSERT_TRUE(press(game, Command::MoveNorth));
    ASSERT_EQ(game.getCurrentRoomNumber(), 2);
    return true;
}

// Test case: every background can finish, and a straightforward route has to spend lives to do it
bool testGauntlet_EveryBackgroundFinishesUsingLives() {
    for (const BackgroundTraits& traits : allBackgrounds()) {
        GameOptions options;
        options.background = traits.background;
        Gauntlet game(kSqlDir, options);
        for (int number = 1; number <= 100; ++number) {
            ASSERT_EQ(game.getCurrentRoomNumber(), number);
            ASSERT_TRUE(clearCurrentRoom(game));
        }
        ASSERT_TRUE(game.getState() == GameState::Completed);
        ASSERT_TRUE(game.getEnding() == Ending::RisingAgain);
        ASSERT_TRUE(game.getStats().getCollapses() > Gauntlet::kMaxLives);
    }
    return true;
}

// Plays the current room as a player who always heads for the nearest piece and, for every
// four moves in four-times-wander, takes a pointless extra one. Returns how many times it collapsed there.
int playRoomNearestFirst(Gauntlet& game, double wander) {
    Room* room = game.getCurrentRoom();
    Room* next = room->getExit(Environment::kForward);
    int start_collapses = game.getStats().getCollapses();
    double owed = 0;
    int moved_before = game.getStats().getSteps();
    auto settle = [&]() {
        // The extra moves owed for the walking done since last time
        int steps = game.getStats().getSteps();
        owed += wander * (steps - moved_before);
        while (owed >= 1 && game.getCurrentRoom() == room && game.getState() == GameState::Playing) {
            owed -= 1;
            const RoomLayout& layout = game.getCurrentLayout();
            Position at = game.getPlayer().getPosition();
            for (Direction direction : {Direction::West, Direction::East, Direction::North, Direction::South,
                                        Direction::NorthWest, Direction::NorthEast, Direction::SouthWest, Direction::SouthEast}) {
                Position tile = at.step(direction);
                if (layout.contains(tile) && !layout.hazardAt(tile) && nextStepToward(game, tile).isValid()) {
                    press(game, moveToward(sign(tile.x - at.x), sign(tile.y - at.y)));
                    break;
                }
            }
        }
        moved_before = game.getStats().getSteps();
    };
    auto walk = [&](const Position& target) {
        walkTo(game, target);
        settle();
    };
    for (int guard = 0; guard < 20000 && game.getCurrentRoom() == room && game.getState() != GameState::Completed; ++guard) {
        if (game.getState() == GameState::OutOfLives) {
            waitForNextLife(game);
        }
        const RoomLayout& layout = game.getCurrentLayout();
        Obstacle* obstacle = game.getActiveObstacle();
        if (!obstacle) {
            if (!next) {
                break;
            }
            if (game.getPlayer().getPosition() == layout.door) {
                press(game, exitMove(layout.door_side));
            } else {
                walk(layout.door);
            }
            continue;
        }
        std::vector<Position> previous;
        std::vector<int> cost = routeCosts(game, previous);
        const Equipment* nearest = nullptr;
        int nearest_cost = kUnreachable;
        for (const Equipment* piece : game.getEnvironment().getEquipmentFor(obstacle)) {
            Position tile = piece->getPosition();
            int here = cost[tile.y * layout.width + tile.x];
            if (!carrying(game, piece) && here < nearest_cost) {
                nearest = piece;
                nearest_cost = here;
            }
        }
        if (nearest) {
            walk(nearest->getPosition());
        } else if (game.getPlayer().getPosition().distanceTo(obstacle->getPosition()) > 1) {
            walk(beside(game, obstacle));
        } else {
            press(game, Command::Clear);
        }
    }
    return game.getStats().getCollapses() - start_collapses;
}

// Test case: no room is a wall. Even the character with the least health, wandering a quarter
// more than it needs to and using no skill beyond heading for the nearest piece, gets through all 100.
bool testGauntlet_WanderingPlayerFinishesEveryRoom() {
    GameOptions swift;
    swift.background = Background::Swift;
    Gauntlet game(kSqlDir, swift);
    for (int number = 1; number <= 100; ++number) {
        ASSERT_EQ(game.getCurrentRoomNumber(), number);
        int collapses = playRoomNearestFirst(game, 0.25);
        // Equipment stops moving after three restarts, so any more would mean the room cannot be won
        if (collapses > 4) {
            std::cerr << "Room " << number << " took " << collapses << " collapses" << std::endl;
        }
        ASSERT_TRUE(collapses <= 4);
    }
    ASSERT_TRUE(game.getState() == GameState::Completed);
    return true;
}

// Test case: in every room, equipment placed for the last restart takes fewer moves than where
// it starts, for a player heading for the nearest piece
bool testGauntlet_RestartsShortenTheNearestFirstRoute() {
    WorldData first = WorldData::loadFromDirectory(kSqlDir);
    WorldData last = first;
    for (auto& [id, record] : last.layouts) {
        record.layout.ei_spawns = record.layout.restart_spawns.back().ei;
        record.layout.r_spawns = record.layout.restart_spawns.back().r;
    }
    GameOptions steadfast;
    steadfast.background = Background::Steadfast;
    auto stepsPerRoom = [&steadfast](const WorldData& world) {
        Gauntlet game(world, steadfast);
        std::vector<int> steps;
        for (int number = 1; number <= 100; ++number) {
            int before = game.getStats().getSteps();
            // A room that collapsed is not comparable, as it was walked more than once
            int collapses = playRoomNearestFirst(game, 0);
            steps.push_back(collapses == 0 ? game.getStats().getSteps() - before : -1);
        }
        return steps;
    };
    std::vector<int> from_first = stepsPerRoom(first);
    std::vector<int> from_last = stepsPerRoom(last);
    int compared = 0;
    for (size_t i = 0; i < from_first.size(); ++i) {
        if (from_first[i] >= 0 && from_last[i] >= 0) {
            compared++;
            if (from_last[i] > from_first[i]) {
                std::cerr << "Room " << i + 1 << ": " << from_first[i] << " moves becomes " << from_last[i] << std::endl;
            }
            ASSERT_TRUE(from_last[i] <= from_first[i]);
        }
    }
    ASSERT_TRUE(compared >= 80);
    return true;
}

// BDD-style test: play through all 100 rooms using only key presses
bool testGauntlet_PlayThroughAllHundredRoomsWithKeys() {
    // GIVEN a new game
    Gauntlet game(kSqlDir);

    // WHEN the player collects each room's spawns, clears its obstacle and moves on
    for (int number = 1; number <= game.getRoomCount(); ++number) {
        ASSERT_EQ(game.getCurrentRoomNumber(), number);
        if (!clearCurrentRoom(game)) {
            std::cerr << "Could not clear room " << number << std::endl;
            return false;
        }
    }

    // THEN every obstacle is cleared and the game is complete
    ASSERT_TRUE(game.getState() == GameState::Completed);
    ASSERT_TRUE(game.getEnvironment().isComplete());
    ASSERT_TRUE(drainEventsContain(game, GameEventType::Completed));
    const PlayerStats& stats = game.getStats();
    ASSERT_EQ(stats.getObstaclesCleared(), 715);
    const int per_type[] = {5, 14, 27, 44, 65, 90, 119, 152, 144, 55};
    for (int type = 1; type <= 10; ++type) {
        ASSERT_EQ(stats.getObstaclesCleared(type), per_type[type - 1]);
    }
    // Rooms that restarted were collected and spent again
    ASSERT_TRUE(stats.getEmotionalIntelligenceCollected() >= 3415);
    ASSERT_TRUE(stats.getEmotionalIntelligenceSpent() >= 3415);
    ASSERT_TRUE(stats.getResilienceCollected() >= 1635);
    ASSERT_TRUE(stats.getResilienceSpent() >= 1635);
    ASSERT_EQ(stats.getFurthestRoom(), 100);
    ASSERT_EQ(stats.getBlockedMoves(), 0);
    ASSERT_EQ(stats.getAchievements().size(), static_cast<size_t>(Achievement::Count) - 1); // All but Unbroken
    // Even a careful route in slot order runs out of health and has to spend lives
    ASSERT_TRUE(stats.getCollapses() > Gauntlet::kMaxLives);
    ASSERT_TRUE(game.getPlayer().getHealth() > 0);
    ASSERT_TRUE(stats.getDamageTaken() > 0);
    ASSERT_EQ(stats.getHazardsHit(), 0); // The walker steps around every hazard
    ASSERT_TRUE(game.getEnding() == Ending::RisingAgain);
    // Clears redone after a restart score once; each collapse only costs its penalty
    ASSERT_EQ(game.getPlayer().getScore(), 5050 - Gauntlet::kCollapseScorePenalty * stats.getCollapses());
    ASSERT_EQ(game.getObjective(), "Every obstacle is cleared. You have finished all 100 rooms.");

    // AND further actions are refused, and there is no door past the last room
    ASSERT_TRUE(!press(game, Command::MoveNorth));
    std::vector<std::string> map = Hud::renderMiniMap(game);
    ASSERT_EQ(map.back(), "91  #########@");
    return true;
}

// BDD-style test: saving and loading restores the exact game state
bool testGauntlet_SaveAndLoadRoundTrip() {
    std::string directory = tempDirectory("round_trip");
    Gauntlet game(kSqlDir, savingTo(directory));

    // GIVEN a game in room 56 with two of its obstacles cleared and some EI collected for the third
    for (int number = 1; number <= 55; ++number) {
        ASSERT_TRUE(clearCurrentRoom(game));
    }
    ASSERT_TRUE(clearActiveObstacle(game));
    ASSERT_TRUE(clearActiveObstacle(game));
    ASSERT_TRUE(walkTo(game, game.getCurrentLayout().ei_spawns[0]));
    int saved_cleared = game.getStats().getObstaclesCleared();
    int saved_ei = game.getPlayer().getEmotionalIntelligence(); // The walk there crosses other EI tiles
    ASSERT_TRUE(saved_ei >= 1);
    Position saved_position = game.getPlayer().getPosition();
    int saved_turns = game.getStats().getTurns();
    int saved_score = game.getPlayer().getScore();
    int saved_health = game.getPlayer().getHealth();
    long long saved_time = game.getStats().getElapsedMilliseconds();
    size_t saved_objects = game.getCurrentRoom()->getObjects().size();

    // WHEN the player saves to slot 2 with the save key, plays on, then loads slot 2
    ASSERT_TRUE(press(game, Command::Save));
    ASSERT_TRUE(game.getState() == GameState::ChoosingSaveSlot);
    ASSERT_TRUE(game.handleKey('2'));
    ASSERT_TRUE(std::filesystem::exists(game.slotPath(2)));
    ASSERT_TRUE(clearCurrentRoom(game));
    ASSERT_TRUE(clearCurrentRoom(game));
    ASSERT_EQ(game.getCurrentRoomNumber(), 58);
    ASSERT_TRUE(press(game, Command::Load));
    ASSERT_TRUE(game.handleKey('2'));

    // THEN everything is as it was when saved
    ASSERT_EQ(game.getCurrentRoomNumber(), 56);
    ASSERT_TRUE(game.getPlayer().getPosition() == saved_position);
    ASSERT_EQ(game.getPlayer().getEmotionalIntelligence(), saved_ei);
    ASSERT_EQ(game.getPlayer().getResilience(), 0);
    ASSERT_EQ(game.getPlayer().getScore(), saved_score);
    ASSERT_EQ(game.getPlayer().getHealth(), saved_health);
    ASSERT_TRUE(game.getStats().getElapsedMilliseconds() >= saved_time);
    ASSERT_EQ(game.getCurrentSlot(), 2);
    ASSERT_EQ(game.getStats().getTurns(), saved_turns);
    ASSERT_EQ(game.getStats().getObstaclesCleared(), saved_cleared);
    ASSERT_EQ(game.getCurrentRoom()->getObjects().size(), saved_objects);
    ASSERT_EQ(game.getActiveObstacle(), game.getEnvironment().getObstacles(56)[2]);
    ASSERT_TRUE(game.getEnvironment().isRoomCleared(55));
    ASSERT_EQ(game.getEnvironment().getRoom(55)->getObjects().size(), 0u); // Spent equipment stays spent
    int consumed = 0;
    for (const auto& equipment : game.getEnvironment().getEquipment()) {
        consumed += equipment->isConsumed() ? 1 : 0;
    }
    ASSERT_TRUE(consumed <= game.getStats().getEmotionalIntelligenceSpent() + game.getStats().getResilienceSpent());
    ASSERT_EQ(game.getEnvironment().getActiveObstacle(57), game.getEnvironment().getObstacles(57)[0]);
    ASSERT_EQ(game.getEnvironment().getRoom(57)->getObjects().size(), 8u + 5u + 2u); // 8 obstacles, first is type 7
    ASSERT_TRUE(drainEventsContain(game, GameEventType::Loaded));

    // AND the loaded game can be finished
    while (game.getState() != GameState::Completed) {
        ASSERT_TRUE(clearCurrentRoom(game));
    }
    ASSERT_EQ(game.getStats().getObstaclesCleared(), 715);
    std::filesystem::remove_all(directory);
    return true;
}

// BDD-style test: corrupt or missing save data is rejected without touching the game
bool testGauntlet_LoadRejectsBadData() {
    std::string directory = tempDirectory("bad_data");
    Gauntlet game(kSqlDir, savingTo(directory));
    ASSERT_TRUE(clearCurrentRoom(game));

    std::stringstream good;
    ASSERT_TRUE(game.save(good));
    std::string text = good.str();

    std::vector<std::string> corrupt = {
        "",
        "NOT_A_SAVE 1\n",
        text.substr(0, text.size() / 2),                                      // Truncated
        std::string(text).replace(text.find("room 2"), 6, "room 0"),          // Room out of range
        withLine(text, "position", "6 9"),                                    // Off the grid
        withLine(text, "position", "0 0"),                                    // Inside a wall
        std::string(text).replace(text.find("obstacles 1"), 11, "obstacles 7"),   // Bad state digit
        std::string(text).replace(text.find("rooms 100"), 9, "rooms 99"),         // Saved from another world
        std::string(text).replace(text.find("equipment 3"), 11, "equipment 0"),   // First wave marked as waiting
        std::string(text).replace(text.find("QUANTAPIE_GAUNTLET 8"), 20, "QUANTAPIE_GAUNTLET 7"), // An older format
        withLine(text, "health", "0"),                                          // No health left to play with
        withLine(text, "health", "101"),                                        // More than the background allows
        withLine(text, "background", "wizard"),                                 // Not a background
        withLine(text, "hardcore", "2"),
        withLine(text, "lives", "1000000"),                                     // More than could ever be earned
        withLine(text, "lives", "-1"),
        withLine(text, "lives", "3"),                                           // Below the maximum with no countdown
        withLine(text, "life_timer", "1000"),                                   // A countdown at the maximum
    };
    for (const std::string& data : corrupt) {
        std::istringstream in(data);
        ASSERT_TRUE(!game.load(in));
        ASSERT_EQ(game.getCurrentRoomNumber(), 2);
        ASSERT_TRUE(game.getEnvironment().isRoomCleared(1));
    }
    ASSERT_TRUE(press(game, Command::Load));
    ASSERT_TRUE(!game.handleKey('1')); // No save in slot 1
    ASSERT_TRUE(drainEventsContain(game, GameEventType::LoadFailed));
    std::filesystem::remove_all(directory);

    std::istringstream valid(text);
    ASSERT_TRUE(game.load(valid));
    ASSERT_EQ(game.getCurrentRoomNumber(), 2);
    return true;
}

// Test case: events queue in order for frontends while the message log keeps only the latest
bool testGauntlet_EventQueueAndMessageLog() {
    Gauntlet game(kSqlDir);
    GameEvent event;
    ASSERT_TRUE(game.pollEvent(event)); // Room entered
    for (int i = 0; i < 10; ++i) {
        ASSERT_TRUE(press(game, Command::Wait));
    }
    int waited = 0;
    while (game.pollEvent(event)) {
        ASSERT_TRUE(event.type == GameEventType::Waited);
        waited++;
    }
    ASSERT_EQ(waited, 10);
    ASSERT_EQ(game.getMessageLog().getMessages().size(), game.getMessageLog().getCapacity());

    MessageLog log(2);
    log.add("one");
    log.add("two");
    log.add("three");
    ASSERT_EQ(log.getMessages().size(), 2u);
    ASSERT_EQ(log.getMessages().front(), "two");
    return true;
}

// Test case: the room renders with the obstacle, the fixed spawn points and the player
bool testHud_RenderRoom() {
    Gauntlet game(kSqlDir);
    for (int number = 1; number <= 60; ++number) {
        ASSERT_TRUE(clearCurrentRoom(game));
    }
    // Room 61: three Sudden Changes (%) then five Repeated Failures (=), the last on the door.
    // The first, a type 7, has its 5 EI and 2 R out.
    // Its door is on the west wall and the way back in the north wall.
    std::vector<std::string> room = Hud::renderRoom(game);
    ASSERT_EQ(room.front(), "###########v#####");
    ASSERT_EQ(room[5].front(), '^');
    ASSERT_EQ(room[3].substr(0, 4), "#%.#");
    ASSERT_EQ(room[4].substr(0, 4), "#==.");

    // Once the first obstacle is cleared, its tile is free and the next one's wave is out
    auto count = [&game](char symbol) {
        int found = 0;
        for (const std::string& line : Hud::renderRoom(game)) {
            found += static_cast<int>(std::count(line.begin(), line.end(), symbol));
        }
        return found;
    };
    ASSERT_EQ(count('%'), 3);
    ASSERT_EQ(count('E'), 5);
    ASSERT_EQ(count('R'), 2);
    // Room 61 is hard enough that this may take more than one try: a collapse starts the room over
    bool collapsed = true;
    while (collapsed) {
        collapsed = false;
        ASSERT_TRUE(tryClearActiveObstacle(game, collapsed));
        if (game.getState() == GameState::OutOfLives) {
            waitForNextLife(game);
        }
    }
    ASSERT_EQ(count('%'), 2);
    ASSERT_TRUE(count('E') + count('@') >= 5);
    return true;
}

// Test case: the status panel, meters, mini-map and objective reflect the game
bool testHud_StatusMiniMapAndScreen() {
    ASSERT_EQ(Hud::meter(1, 2), "[#-   ]");
    ASSERT_EQ(Hud::meter(5, 5), "[#####]");
    ASSERT_EQ(Hud::meter(0, 0), "[     ]");

    Gauntlet game(kSqlDir);
    for (int number = 1; number <= 12; ++number) {
        ASSERT_TRUE(clearCurrentRoom(game));
    }
    ASSERT_TRUE(walkTo(game, game.getCurrentLayout().ei_spawns[0]));
    std::vector<std::string> status = Hud::renderStatus(game);
    ASSERT_EQ(status[0], "Room 13: Ember Corridor III (13/100)");
    ASSERT_EQ(status[1], "Obstacles cleared 0/4, next ~ Misunderstanding");
    ASSERT_EQ(status[2].substr(0, 8), "Health [");
    ASSERT_EQ(status[3], "EI [##-  ] 2/3"); // The route to the first piece crosses the second
    ASSERT_EQ(status[4], "R  [     ] 0/0");
    ASSERT_EQ(status[5], "Load 2/10  Score 78"); // Rooms 1-12 cost, and score, 1 + 2 + ... + 12
    ASSERT_EQ(status[6].substr(0, status[6].find("Time")), "Turn " + std::to_string(game.getStats().getTurns()) + "  ");
    ASSERT_EQ(status[7], "Dash: ready ('r')");
    ASSERT_EQ(status[8], "Status: steady");

    std::vector<std::string> obstacles = Hud::renderObstacles(game);
    std::vector<std::string> expected_obstacles = {
        "In this room:",
        "  next ~ Misunderstanding       3 EI",
        "       ~ Misunderstanding       3 EI",
        "       ~ Misunderstanding       3 EI",
        "       z Apathy                 4 EI",
    };
    ASSERT_TRUE(obstacles == expected_obstacles);

    // Each room ahead shows its hardest obstacle's symbol
    std::vector<std::string> map = Hud::renderMiniMap(game);
    ASSERT_EQ(map.size(), 11u);
    ASSERT_EQ(map[1], "1   ##########");
    ASSERT_EQ(map[2], "11  ##@zzzzzzz");
    ASSERT_EQ(map[6], "51  %%%X%%==X=");
    ASSERT_EQ(map[10], "91  ***X****X*");

    std::vector<std::string> screen = Hud::renderScreen(game);
    ASSERT_EQ(screen[0], "     ##^##          Room 13: Ember Corridor III (13/100)");
    bool has_objective = false;
    for (const std::string& line : screen) {
        has_objective = has_objective ||
            line == "Objective: Collect 1 EI from the E and R tiles, then stand next to ~ Misunderstanding and press 'f'.";
    }
    ASSERT_TRUE(has_objective);
    return true;
}

// Test case: inventory, stats and help views toggle without changing the world
bool testHud_ViewsAndRebindingInHelp() {
    Gauntlet game(kSqlDir);
    ASSERT_TRUE(walkTo(game, game.getCurrentLayout().ei_spawns[0]));
    int turns = game.getStats().getTurns();

    ASSERT_TRUE(press(game, Command::ShowInventory));
    ASSERT_TRUE(game.getView() == GameView::Inventory);
    std::vector<std::string> inventory = Hud::renderScreen(game);
    ASSERT_EQ(inventory[0], "Inventory (load 1/10, 1 EI, 0 R)");
    ASSERT_EQ(inventory[1], "  E Mirror of Self-Awareness (+1 EI)");
    ASSERT_TRUE(press(game, Command::ShowInventory));
    ASSERT_TRUE(game.getView() == GameView::Room);

    ASSERT_TRUE(press(game, Command::ShowStats));
    std::vector<std::string> stats = Hud::renderScreen(game);
    ASSERT_EQ(stats[0], "Statistics");
    ASSERT_EQ(stats[1].substr(0, 10), "  Balanced");
    ASSERT_EQ(stats[4], "  EI collected 1, spent 0");
    ASSERT_TRUE(press(game, Command::MoveSouth)); // An action returns to the room view
    ASSERT_TRUE(game.getView() == GameView::Room);
    ASSERT_EQ(game.getStats().getTurns(), turns + 1);

    game.getKeyBindings().bind('9', Command::Clear);
    game.getKeyBindings().unbind('f');
    ASSERT_TRUE(press(game, Command::ShowHelp));
    bool listed = false;
    for (const std::string& line : Hud::renderScreen(game)) {
        listed = listed || line == "  9     clear";
    }
    ASSERT_TRUE(listed);
    ASSERT_TRUE(game.getObjective().find("press '9'") != std::string::npos);
    return true;
}

// BDD-style test: a different world loaded from its own tables plays through with the same rules
bool testGauntlet_PlaysCustomWorldFromData() {
    std::string directory = writeWorld("playable", customWorldTables());
    Gauntlet game(directory);
    ASSERT_EQ(game.getRoomCount(), 3);
    ASSERT_TRUE(game.getPlayer().getPosition() == Position(3, 4));
    std::vector<std::string> expected = {
        "####^####",
        "#...N...#",
        "#.E.....#",
        "#.......#",
        "#......:#",
        "#...@...#",
        "#########",
    };
    ASSERT_TRUE(Hud::renderRoom(game) == expected);

    // Exit descriptions come from the data too
    ASSERT_TRUE(clearCurrentRoom(game));
    ASSERT_TRUE(press(game, Command::Look));
    ASSERT_TRUE(press(game, Command::MoveSouth));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "To the south: Stairs lead down to the foyer.");

    while (game.getState() != GameState::Completed) {
        ASSERT_TRUE(clearCurrentRoom(game));
    }
    ASSERT_EQ(game.getStats().getObstaclesCleared(), 5);
    ASSERT_EQ(game.getStats().getObstaclesCleared(6), 1);
    ASSERT_EQ(game.getStats().getResilienceSpent(), 1);
    ASSERT_EQ(Hud::renderStatus(game)[0], "Room 3: Roof (3/3)");
    ASSERT_TRUE(game.getEnding() == Ending::Unbroken); // Short enough to finish without collapsing

    std::vector<std::string> stats = Hud::renderStats(game);
    bool listed = false;
    for (const std::string& line : stats) {
        listed = listed || line == "    6  W Washout                1";
    }
    ASSERT_TRUE(listed);
    std::filesystem::remove_all(directory);
    return true;
}

// BDD-style test: exits can be on any wall, and walls inside the grid block moves and dashes
bool testGauntlet_IrregularRoomsAndExitsOnAnyWall() {
    // GIVEN a floor plan with inner walls, a door to the east and an entry to the west
    auto tables = customWorldTables();
    tables["gauntlet_layouts.csv"] = "layout_id,name,width,height,door_x,door_y,door_side,entry_x,entry_y,entry_side\n"
                                     "7,Compact,7,5,6,1,east,0,4,west\n";
    tables["gauntlet_layout_rows.csv"] = "layout_id,row,tiles\n7,2,...#...\n7,0,...#...\n7,1,.......\n7,4,.......\n7,3,.......\n";
    std::string directory = writeWorld("irregular", tables);
    Gauntlet game(directory);
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "You enter Room 1: Foyer. N Nerves blocks the east door.");

    // THEN the map draws the walls and the door where they are; the first room has no way back
    std::vector<std::string> expected = {
        "#########",
        "#...#...#",
        "#.E....N^",
        "#...#...#",
        "#......:#",
        "#@......#",
        "#########",
    };
    ASSERT_TRUE(Hud::renderRoom(game) == expected);

    // WHEN the player walks or dashes into an inner wall, THEN nothing happens and no health is lost
    ASSERT_TRUE(walkTo(game, {3, 3}));
    int health = game.getPlayer().getHealth();
    ASSERT_TRUE(!press(game, Command::MoveNorth));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "A wall blocks the way north.");
    ASSERT_TRUE(press(game, Command::Look));
    ASSERT_TRUE(press(game, Command::MoveNorth));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "To the north: a wall.");
    ASSERT_TRUE(press(game, Command::Dash));
    ASSERT_TRUE(!press(game, Command::MoveNorth));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "There is no room to dash north.");
    ASSERT_EQ(game.getPlayer().getHealth(), health);
    ASSERT_TRUE(game.getPlayer().getPosition() == Position(3, 3));

    // WHEN the obstacle is cleared, THEN the door opens to the east
    ASSERT_TRUE(clearActiveObstacle(game));
    ASSERT_EQ(game.getObjective(), "Head east through the door to Room 2.");
    ASSERT_TRUE(walkTo(game, game.getCurrentLayout().door));
    ASSERT_TRUE(!press(game, Command::MoveNorthEast)); // Only straight through the door's own wall leads out
    ASSERT_EQ(game.getCurrentRoomNumber(), 1);
    ASSERT_TRUE(press(game, Command::Look));
    ASSERT_TRUE(press(game, Command::MoveEast));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "To the east: Stairs lead up to the study.");
    ASSERT_TRUE(press(game, Command::MoveEast));

    // AND the player arrives on the next room's entry, with the way back to the west
    ASSERT_EQ(game.getCurrentRoomNumber(), 2);
    ASSERT_TRUE(game.getPlayer().getPosition() == Position(0, 4));
    ASSERT_EQ(Hud::renderRoom(game)[5], "v@......#");
    ASSERT_TRUE(!press(game, Command::MoveSouth));
    ASSERT_EQ(game.getCurrentRoomNumber(), 2);
    ASSERT_TRUE(press(game, Command::Look));
    ASSERT_TRUE(press(game, Command::MoveWest));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "To the west: Stairs lead down to the foyer.");
    ASSERT_TRUE(press(game, Command::MoveWest));
    ASSERT_EQ(game.getCurrentRoomNumber(), 1);
    ASSERT_TRUE(game.getPlayer().getPosition() == Position(6, 1));

    // AND a save cannot put the player inside a wall
    std::ostringstream saved;
    ASSERT_TRUE(game.save(saved));
    std::istringstream in_wall(withLine(saved.str(), "position", "3 0"));
    ASSERT_TRUE(!game.load(in_wall));
    std::filesystem::remove_all(directory);
    return true;
}

// BDD-style test: every move costs health; waiting, looking and views do not
bool testGauntlet_EveryMoveCostsHealth() {
    Gauntlet game(kSqlDir);
    ASSERT_EQ(game.getPlayer().getHealth(), 100);
    ASSERT_TRUE(press(game, Command::MoveNorthWest)); // (5,5)
    ASSERT_EQ(game.getPlayer().getHealth(), 99);
    ASSERT_EQ(game.getLastHealthChange(), -1);
    ASSERT_TRUE(press(game, Command::MoveWest));      // (4,5)
    ASSERT_EQ(game.getPlayer().getHealth(), 98);

    // Waiting, looking, views and blocked moves cost nothing
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_TRUE(press(game, Command::Look));
    ASSERT_TRUE(press(game, Command::MoveNorth));
    ASSERT_TRUE(press(game, Command::ShowStats));
    ASSERT_TRUE(press(game, Command::ShowStats));
    ASSERT_TRUE(walkTo(game, {4, 6}));
    ASSERT_TRUE(!press(game, Command::MoveSouth)); // The south wall
    ASSERT_EQ(game.getPlayer().getHealth(), 97);
    ASSERT_EQ(game.getStats().getDamageTaken(), 3);
    ASSERT_TRUE(logContains(game, "Tip: every move costs health. Clearing an obstacle restores 5, plus 2 per type, so plan short routes."));
    return true;
}

// BDD-style test: hazards cost extra health, show on the map and can be looked at
bool testGauntlet_HazardsCostExtraHealth() {
    Gauntlet game(kSqlDir);
    ASSERT_TRUE(game.getCurrentLayout().hazardAt({6, 5}) != nullptr);
    ASSERT_TRUE(press(game, Command::Look));
    ASSERT_TRUE(press(game, Command::MoveNorth));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "To the north: Rumination Loop (-3 health). "
              "The same worried thought, circling. Stepping in costs extra health.");

    // WHEN the player steps onto it
    ASSERT_TRUE(press(game, Command::MoveNorth));
    // THEN it costs the move plus its damage, and the hit is reported with its amount
    ASSERT_EQ(game.getPlayer().getHealth(), 100 - 1 - 3);
    ASSERT_EQ(game.getLastHealthChange(), -4);
    ASSERT_EQ(game.getStats().getHazardsHit(), 1);
    GameEvent event;
    bool hit = false;
    while (game.pollEvent(event)) {
        hit = hit || (event.type == GameEventType::HazardHit && event.amount == 3);
    }
    ASSERT_TRUE(hit);
    ASSERT_TRUE(logContains(game, "Tip: ':' tiles are hazards that cost extra health. Walk around them when you can."));
    ASSERT_EQ(Hud::renderRoom(game)[6], "###....@....###");
    return true;
}

// BDD-style test: being shaken doubles the cost of moving until the player waits to breathe
bool testGauntlet_ShakenDoublesMovesUntilWaiting() {
    Gauntlet game(kSqlDir);
    ASSERT_TRUE(walkTo(game, {5, 1}));
    ASSERT_TRUE(!press(game, Command::Clear)); // No EI yet: struck and shaken
    ASSERT_EQ(game.getPlayer().getStatusTurns(StatusEffect::Shaken), Gauntlet::kShakenTurns);
    ASSERT_EQ(Hud::renderStatus(game)[8], "Status: Shaken (5 turns)");

    int health = game.getPlayer().getHealth();
    ASSERT_TRUE(press(game, Command::MoveSouth));
    ASSERT_EQ(game.getPlayer().getHealth(), health - 2);
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_TRUE(!game.getPlayer().hasStatus(StatusEffect::Shaken));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "You take a slow breath and feel steady again.");
    ASSERT_TRUE(press(game, Command::MoveNorth));
    ASSERT_EQ(game.getPlayer().getHealth(), health - 3);

    // Shaken also wears off by itself
    ASSERT_TRUE(!press(game, Command::Clear));
    for (int turn = 0; turn < Gauntlet::kShakenTurns; ++turn) {
        ASSERT_TRUE(press(game, turn % 2 ? Command::MoveNorth : Command::MoveSouth));
    }
    ASSERT_TRUE(!game.getPlayer().hasStatus(StatusEffect::Shaken));
    ASSERT_TRUE(logContains(game, "The shakiness passes."));

    // A Grounded background is never shaken
    GameOptions grounded;
    grounded.background = Background::Grounded;
    Gauntlet calm(kSqlDir, grounded);
    ASSERT_TRUE(walkTo(calm, {5, 1}));
    ASSERT_TRUE(!press(calm, Command::Clear));
    ASSERT_TRUE(!calm.getPlayer().hasStatus(StatusEffect::Shaken));
    ASSERT_EQ(calm.getStats().getStrikesTaken(), 1);
    return true;
}

// BDD-style test: a dash covers two tiles for the cost of one move, then needs to recover
bool testGauntlet_DashCoversTwoTilesForOneMove() {
    Gauntlet game(kSqlDir);
    ASSERT_TRUE(press(game, Command::Dash));
    ASSERT_TRUE(game.getState() == GameState::Dashing);
    ASSERT_TRUE(press(game, Command::MoveNorthWest));
    ASSERT_TRUE(game.getPlayer().getPosition() == Position(4, 4));
    ASSERT_EQ(game.getPlayer().getHealth(), 99);
    ASSERT_EQ(game.getStats().getTurns(), 1);
    ASSERT_EQ(game.getStats().getDashes(), 1);
    ASSERT_EQ(game.getDashCooldown(), 5);
    ASSERT_EQ(Hud::renderStatus(game)[7], "Dash: 5 turns");

    // It cannot be used again until it recovers
    ASSERT_TRUE(!press(game, Command::Dash));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "You need 5 more turns before you can dash again.");
    for (int turn = 0; turn < 5; ++turn) {
        ASSERT_TRUE(press(game, Command::Wait));
    }
    ASSERT_EQ(game.getDashCooldown(), 0);

    // Dashing collects equipment on the way and stops at walls and obstacles
    ASSERT_TRUE(press(game, Command::Dash));
    ASSERT_TRUE(press(game, Command::MoveNorthWest));
    ASSERT_TRUE(game.getPlayer().getPosition() == Position(2, 2));
    ASSERT_EQ(game.getPlayer().getEmotionalIntelligence(), 1);
    for (int turn = 0; turn < 5; ++turn) {
        ASSERT_TRUE(press(game, Command::Wait));
    }
    ASSERT_TRUE(walkTo(game, {3, 1}));
    for (int turn = 0; turn < 5; ++turn) {
        ASSERT_TRUE(press(game, Command::Wait));
    }
    ASSERT_TRUE(press(game, Command::Dash));
    ASSERT_TRUE(press(game, Command::MoveNorth));
    ASSERT_TRUE(game.getPlayer().getPosition() == Position(3, 0)); // Only one tile before the wall

    // Swift runners recover in 2 turns
    GameOptions swift;
    swift.background = Background::Swift;
    Gauntlet quick(kSqlDir, swift);
    ASSERT_EQ(quick.getPlayer().getMaxHealth(), 80);
    ASSERT_TRUE(press(quick, Command::Dash));
    ASSERT_TRUE(press(quick, Command::MoveNorthWest));
    ASSERT_EQ(quick.getDashCooldown(), 2);
    return true;
}

// BDD-style test: collapses cost lives, which return one per 30 minutes up to five
bool testGauntlet_LivesRegenerateOverTime() {
    const long long minute = 60 * 1000;
    long long now = 1000000;
    std::string directory = writeWorld("lives", customWorldTables());
    GameOptions swift;
    swift.background = Background::Swift;
    Gauntlet game(directory, swift);
    game.setWallClock([&now]() { return now; });

    // GIVEN a new run, THEN it has five lives and nothing counting down
    ASSERT_EQ(game.getLives(), 5);
    ASSERT_EQ(Hud::renderStatus(game)[9], "Lives 5/5");

    // WHEN the player collapses, THEN a life is lost and the countdown starts
    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_EQ(game.getLives(), 4);
    ASSERT_EQ(Hud::renderStatus(game)[9], "Lives 4/5, next in 30:00");
    ASSERT_TRUE(logContains(game, "You collapse and come to with your health restored "
                                  "(-25 score, 4 of 5 lives left)."));

    // AND a second collapse does not restart the countdown already running
    now += 10 * minute;
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_EQ(game.getLives(), 4); // Not yet
    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_EQ(game.getLives(), 3);
    ASSERT_EQ(Hud::renderStatus(game)[9], "Lives 3/5, next in 20:00");

    // WHEN the 30 minutes are up, THEN one life returns and the next countdown begins
    now += 20 * minute;
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_EQ(game.getLives(), 4);
    ASSERT_EQ(Hud::renderStatus(game)[9], "Lives 4/5, next in 30:00");
    ASSERT_TRUE(logContains(game, "You feel ready to go on: +1 life (4 of 5)."));

    // AND it never goes past five, however long the wait, and nothing counts down at the maximum
    now += 5 * 60 * minute;
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_EQ(game.getLives(), 5);
    ASSERT_EQ(Hud::renderStatus(game)[9], "Lives 5/5");
    now += 60 * minute;
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_EQ(game.getLives(), 5);

    // AND a system clock moved backwards never lengthens the wait
    ASSERT_TRUE(walkUntilCollapse(game));
    now -= 24 * 60 * minute;
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_EQ(game.getLives(), 4);
    ASSERT_EQ(Hud::renderStatus(game)[9], "Lives 4/5, next in 30:00");
    std::filesystem::remove_all(directory);
    return true;
}

// BDD-style test: with no lives left play waits for the next one, across saves and quitting
bool testGauntlet_OutOfLivesWaitsForTheNextLife() {
    const long long minute = 60 * 1000;
    long long now = 1000000;
    std::string directory = writeWorld("no_lives", customWorldTables());
    GameOptions swift;
    swift.background = Background::Swift;
    swift.save_directory = tempDirectory("no_lives");
    Gauntlet game(directory, swift);
    game.setWallClock([&now]() { return now; });

    // WHEN all five lives are spent
    for (int life = 0; life < 5; ++life) {
        ASSERT_TRUE(walkUntilCollapse(game));
    }
    // THEN play stops and says how long the wait is
    ASSERT_EQ(game.getLives(), 0);
    ASSERT_TRUE(game.getState() == GameState::OutOfLives);
    ASSERT_TRUE(drainEventsContain(game, GameEventType::OutOfLives));
    ASSERT_EQ(game.getObjective(), "Your next life returns in 30:00. Press any key to check, 'C' for a bonus code, 'N' for a new run, or save and come back later.");
    Position position = game.getPlayer().getPosition();
    int turns = game.getStats().getTurns();
    ASSERT_TRUE(!press(game, Command::MoveNorth));
    ASSERT_TRUE(!press(game, Command::Wait));
    ASSERT_TRUE(game.getPlayer().getPosition() == position);
    ASSERT_EQ(game.getStats().getTurns(), turns);

    // AND a save keeps the wait: reloaded too soon it still waits, with the same deadline
    std::stringstream saved;
    ASSERT_TRUE(game.save(saved));
    Gauntlet too_soon(directory, swift);
    too_soon.setWallClock([&now]() { return now + 10 * minute; });
    std::istringstream early(saved.str());
    ASSERT_TRUE(too_soon.load(early));
    ASSERT_TRUE(too_soon.getState() == GameState::OutOfLives);
    ASSERT_EQ(Hud::renderStatus(too_soon)[9], "Lives 0/5, next in 20:00");

    // AND time away counts: reloaded much later, the lives earned meanwhile are there
    Gauntlet later(directory, swift);
    later.setWallClock([&now]() { return now + 70 * minute; });
    std::istringstream late(saved.str());
    ASSERT_TRUE(later.load(late));
    ASSERT_EQ(later.getLives(), 2);
    ASSERT_TRUE(later.getState() == GameState::Playing);
    ASSERT_EQ(Hud::renderStatus(later)[9], "Lives 2/5, next in 20:00");

    // WHEN the wait is over, THEN the next key only wakes the game, and it then plays on
    now += 30 * minute;
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_EQ(game.getLives(), 1);
    ASSERT_EQ(game.getStats().getTurns(), turns);
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_EQ(game.getStats().getTurns(), turns + 1);

    // AND starting over while out of lives gives a fresh five
    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_TRUE(game.getState() == GameState::OutOfLives);
    ASSERT_TRUE(press(game, Command::NewGame));
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_EQ(game.getLives(), 5);
    ASSERT_EQ(game.getCurrentRoomNumber(), 1);

    // AND hardcore runs end at the first collapse, with lives not in play
    swift.hardcore = true;
    Gauntlet hardcore(directory, swift);
    ASSERT_EQ(Hud::renderStatus(hardcore)[9], "Lives: none to spare (hardcore)");
    ASSERT_TRUE(walkUntilCollapse(hardcore));
    ASSERT_TRUE(hardcore.getState() == GameState::Defeated);
    std::filesystem::remove_all(directory);
    return true;
}

// BDD-style test: a collapse restarts the room with its equipment nearer, and everything else as it was
bool testGauntlet_CollapseRestartsRoomWithEquipmentCloser() {
    auto tables = customWorldTables();
    tables["gauntlet_restart_spawn_points.csv"] =
        "restart_spawn_point_id,layout_id,restart,kind,slot,x,y\n"
        "1,7,1,EI,1,2,2\n2,7,1,EI,2,3,2\n3,7,1,EI,3,4,2\n4,7,1,EI,4,1,1\n5,7,1,EI,5,5,1\n6,7,1,R,1,3,1\n"
        "7,7,2,EI,1,2,1\n8,7,2,EI,2,4,1\n9,7,2,EI,3,3,1\n10,7,2,EI,4,2,2\n11,7,2,EI,5,4,2\n12,7,2,R,1,3,2\n";
    std::string directory = writeWorld("restart", tables);
    GameOptions swift;
    swift.background = Background::Swift;
    Gauntlet game(directory, swift);
    ASSERT_TRUE(clearCurrentRoom(game));
    int cleared_before = game.getStats().getObstaclesCleared();
    int score_before = game.getPlayer().getScore();

    // GIVEN room 2 with its first obstacle cleared and a piece of the next wave carried
    const Environment& environment = game.getEnvironment();
    const std::vector<Obstacle*>& obstacles = environment.getObstacles(2);
    ASSERT_TRUE(clearActiveObstacle(game));
    ASSERT_TRUE(walkTo(game, environment.getEquipmentFor(obstacles[1])[0]->getPosition()));
    ASSERT_TRUE(game.getPlayer().getEmotionalIntelligence() >= 1);
    RoomLayout before = game.getCurrentLayout();

    // WHEN the player collapses
    ASSERT_TRUE(walkUntilCollapse(game));

    // THEN the whole room starts over: nothing cleared, nothing carried, back at the entry
    ASSERT_EQ(game.getCurrentRoomNumber(), 2);
    ASSERT_TRUE(game.getPlayer().getPosition() == before.entry);
    ASSERT_EQ(game.getActiveObstacle(), obstacles[0]);
    ASSERT_TRUE(!obstacles[0]->isCleared() && !obstacles[1]->isCleared());
    ASSERT_EQ(game.getPlayer().getEmotionalIntelligence(), 0);
    ASSERT_TRUE(game.getPlayer().getTools().empty());
    ASSERT_EQ(game.getPlayer().getHealth(), 80);
    ASSERT_EQ(game.getStats().getObstaclesCleared(), cleared_before);
    ASSERT_EQ(game.getPlayer().getScore(), std::max(0, score_before - Gauntlet::kCollapseScorePenalty));
    ASSERT_EQ(environment.getRoomRestarts(2), 1);
    ASSERT_TRUE(logContains(game, "The room starts over from its entry. Its equipment has moved closer to the door."));

    // AND the equipment has moved, but the shape, exits, obstacles and hazards have not
    ASSERT_TRUE(environment.getEquipmentFor(obstacles[0])[0]->getPosition() == Position(2, 2));
    ASSERT_TRUE(environment.getEquipmentFor(obstacles[0])[0]->isSpawned());
    ASSERT_TRUE(!environment.getEquipmentFor(obstacles[1])[0]->isSpawned());
    const RoomLayout& after = game.getCurrentLayout();
    ASSERT_TRUE(after.rows == before.rows && after.door == before.door && after.entry == before.entry);
    ASSERT_TRUE(after.door_side == before.door_side && after.entry_side == before.entry_side);
    ASSERT_TRUE(obstacles[0]->getPosition() == Position(2, 0) && obstacles[1]->getPosition() == after.door);
    ASSERT_TRUE(after.hazardAt({6, 3}) != nullptr);
    std::vector<std::string> expected = {
        "####^####",
        "#..NC...#",
        "#.......#",
        "#..E....#",
        "#......:#",
        "#...@...#",
        "####v####",
    };
    ASSERT_TRUE(Hud::renderRoom(game) == expected);

    // AND a save keeps those places
    std::stringstream saved;
    ASSERT_TRUE(game.save(saved));
    Gauntlet reloaded(directory, swift);
    ASSERT_TRUE(reloaded.load(saved));
    ASSERT_EQ(reloaded.getEnvironment().getRoomRestarts(2), 1);
    ASSERT_TRUE(reloaded.getEnvironment().getEquipmentFor(reloaded.getEnvironment().getObstacles(2)[0])[0]->getPosition() == Position(2, 2));
    ASSERT_TRUE(Hud::renderRoom(reloaded) == expected);

    // WHEN it restarts again, THEN the equipment moves again; once out of new places it stays
    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_TRUE(environment.getEquipmentFor(obstacles[0])[0]->getPosition() == Position(2, 1));
    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_EQ(environment.getRoomRestarts(2), 3);
    ASSERT_TRUE(environment.getEquipmentFor(obstacles[0])[0]->getPosition() == Position(2, 1));
    ASSERT_TRUE(logContains(game, "The room starts over from its entry."));

    // WHEN the player collapses back in a finished room, THEN it stays finished
    ASSERT_TRUE(walkTo(game, after.entry));
    ASSERT_TRUE(press(game, Command::MoveSouth));
    ASSERT_EQ(game.getCurrentRoomNumber(), 1);
    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_EQ(game.getCurrentRoomNumber(), 1);
    ASSERT_TRUE(environment.isRoomCleared(1));
    ASSERT_EQ(environment.getRoomRestarts(1), 0);
    std::filesystem::remove_all(directory);
    return true;
}

// BDD-style test: bonus codes give unlimited lives for their time, once each per run
bool testGauntlet_BonusCodesGiveUnlimitedLives() {
    const long long minute = 60 * 1000;
    long long now = 1000000;
    std::string directory = writeWorld("bonus", customWorldTables());
    GameOptions swift;
    swift.background = Background::Swift;
    Gauntlet game(directory, swift);
    game.setWallClock([&now]() { return now; });
    auto type = [&game](const std::string& keys) {
        for (char key : keys) {
            game.handleKey(key);
        }
    };

    // GIVEN a player out of lives
    for (int life = 0; life < 5; ++life) {
        ASSERT_TRUE(walkUntilCollapse(game));
    }
    ASSERT_TRUE(game.getState() == GameState::OutOfLives);

    // WHEN they open the prompt and change their mind, THEN they are still out of lives
    ASSERT_TRUE(press(game, Command::EnterCode));
    ASSERT_TRUE(game.getState() == GameState::EnteringCode);
    type("\r");
    ASSERT_TRUE(game.getState() == GameState::OutOfLives);

    // WHEN they type a wrong code, THEN it is refused
    ASSERT_TRUE(press(game, Command::EnterCode));
    type("nope\r");
    ASSERT_TRUE(game.getState() == GameState::OutOfLives);
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "That is not a valid bonus code.");

    // WHEN they type a good one, in any case and with a typo fixed
    ASSERT_TRUE(press(game, Command::EnterCode));
    type("quick15x");
    ASSERT_EQ(game.getCodeInput(), "QUICK15X");
    ASSERT_EQ(game.getObjective(), "Type a bonus code and press Enter: QUICK15X_");
    game.handleKey(127);
    type("\r");
    // THEN play resumes with unlimited lives for 15 minutes
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_TRUE(game.hasUnlimitedLives());
    ASSERT_TRUE(logContains(game, "Bonus code accepted: unlimited lives for 15 minutes."));
    ASSERT_EQ(Hud::renderStatus(game)[9], "Lives unlimited, 15:00 left");

    // AND collapsing costs no life but still restarts the room and costs score
    int collapses = game.getStats().getCollapses();
    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_EQ(game.getStats().getCollapses(), collapses + 1);
    ASSERT_EQ(game.getLives(), 0);
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_TRUE(logContains(game, "You collapse and come to with your health restored (-25 score, no life lost, your bonus is running)."));

    // AND a code works only once per run
    ASSERT_TRUE(!game.redeemCode("QUICK15"));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "That code has already been used in this run.");

    // WHEN the time runs out with no lives back yet, THEN the next collapse has to wait
    now += 15 * minute;
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_TRUE(!game.hasUnlimitedLives());
    ASSERT_TRUE(logContains(game, "Your bonus has run out: collapsing costs a life again."));
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_EQ(game.getLives(), 0);
    ASSERT_TRUE(game.getState() == GameState::OutOfLives);

    // WHEN a 30-minute code is used, THEN a second one adds to the time left, and saves keep it all
    ASSERT_TRUE(game.redeemCode("long30"));
    ASSERT_EQ(Hud::renderStatus(game)[9], "Lives unlimited, 30:00 left");
    std::stringstream saved;
    ASSERT_TRUE(game.save(saved));
    Gauntlet reloaded(directory, swift);
    reloaded.setWallClock([&now]() { return now; });
    ASSERT_TRUE(reloaded.load(saved));
    ASSERT_TRUE(reloaded.getState() == GameState::Playing);
    ASSERT_EQ(Hud::renderStatus(reloaded)[9], "Lives unlimited, 30:00 left");
    ASSERT_TRUE(!reloaded.redeemCode("LONG30"));

    // AND a new run has its codes back
    Gauntlet other(directory, swift);
    other.setWallClock([&now]() { return now; });
    ASSERT_TRUE(other.redeemCode("QUICK15"));
    ASSERT_TRUE(other.redeemCode("LONG30"));
    ASSERT_EQ(Hud::renderStatus(other)[9], "Lives unlimited, 45:00 left");

    // AND lives keep returning underneath a bonus
    now += 46 * minute;
    ASSERT_TRUE(press(other, Command::Wait));
    ASSERT_EQ(other.getLives(), 5);
    ASSERT_TRUE(!other.hasUnlimitedLives());

    // AND hardcore runs refuse codes
    swift.hardcore = true;
    Gauntlet hardcore(directory, swift);
    ASSERT_TRUE(!press(hardcore, Command::EnterCode));
    ASSERT_TRUE(!hardcore.redeemCode("QUICK15"));
    std::filesystem::remove_all(directory);
    return true;
}

constexpr int kCustomWorldUsesPerLine = 3; // In gauntlet_board_difficulty.csv of the test world

// Puts the wand cursor on a tile without pushing anything, as a player would: reposition, then back to pushing.
bool steerWandCursor(Gauntlet& game, const Position& target) {
    const ObstacleBoard& board = *game.getBoard();
    ASSERT_TRUE(press(game, Command::Clear));
    ASSERT_TRUE(board.isSteering());
    while (board.getWandCursor() != target) {
        Position at = board.getWandCursor();
        ASSERT_TRUE(press(game, at.x != target.x ? moveToward(sign(target.x - at.x), 0) : moveToward(0, sign(target.y - at.y))));
    }
    ASSERT_TRUE(press(game, Command::Clear));
    return true;
}

// Builds a line of four of a wand along the top row with the keys a player would press. For
// each column in turn, it pushes a wand's row until the wand is under that column, then pushes
// the column up: that disturbs only this column's place in the top row, so a line can always
// be built like this. Other lines that form on the way are fine.
bool lineUpWands(Gauntlet& game, char wand) {
    auto skill = [&game, wand]() { return game.getSkill(wand); };
    int before = skill();
    if (game.getBoard()->getFocus() != ObstacleBoard::Focus::Wands) {
        ASSERT_TRUE(press(game, Command::Look));
    }
    const ObstacleBoard& board = *game.getBoard();
    for (int guard = 0; guard < 200 && skill() == before; ++guard) {
        int column = 0;
        while (column < ObstacleBoard::kLineLength && board.wandAt({column, 0}) == wand) {
            column++;
        }
        ASSERT_TRUE(column < ObstacleBoard::kLineLength);
        Position source;
        for (int y = 1; y < ObstacleBoard::kWandRows && !source.isValid(); ++y) {
            for (int x = 0; x < ObstacleBoard::kWandColumns && !source.isValid(); ++x) {
                if (board.wandAt({x, y}) == wand) {
                    source = {x, y};
                }
            }
        }
        if (!source.isValid()) {
            // Every one is in the top row, past the line being built: push one down
            for (int x = ObstacleBoard::kLineLength; x < ObstacleBoard::kWandColumns && !source.isValid(); ++x) {
                if (board.wandAt({x, 0}) == wand) {
                    source = {x, 0};
                }
            }
            ASSERT_TRUE(source.isValid());
            ASSERT_TRUE(steerWandCursor(game, source));
            ASSERT_TRUE(press(game, Command::MoveSouth));
            continue;
        }
        ASSERT_TRUE(steerWandCursor(game, source));
        while (skill() == before && board.getWandCursor().x != column) {
            ASSERT_TRUE(press(game, board.getWandCursor().x > column ? Command::MoveWest : Command::MoveEast));
        }
        while (skill() == before && board.getWandCursor().y != 0) {
            ASSERT_TRUE(press(game, Command::MoveNorth));
        }
    }
    return skill() > before;
}

// A board with a known grid of two kinds, for exact checks of pushing.
ObstacleBoard knownWands(const std::string& grid) {
    ObstacleBoard board({"##", ".#"}, 1, "FP");
    board.restore(7u, 0, 0, false, grid);
    return board;
}

// Test case: a move pushes the wand's row or column, wrapping round to the far side
bool testObstacleBoard_MovesPushAndWrap() {
    const std::string start = "FFFPPF" "PPPFFP" "FFPPFP" "PPFFPF" "PFPPFF";
    ObstacleBoard board = knownWands(start);
    auto rowText = [&board](int y) {
        std::string row;
        for (int x = 0; x < ObstacleBoard::kWandColumns; ++x) {
            row += board.wandAt({x, y});
        }
        return row;
    };
    auto columnText = [&board](int x) {
        std::string column;
        for (int y = 0; y < ObstacleBoard::kWandRows; ++y) {
            column += board.wandAt({x, y});
        }
        return column;
    };
    ASSERT_TRUE(board.getFocus() == ObstacleBoard::Focus::Wands);
    ASSERT_TRUE(board.getWandCursor() == Position(3, 2));

    // A move left pushes that row left: the wand off the left comes back on the right
    ASSERT_EQ(rowText(2), "FFPPFP");
    ASSERT_TRUE(board.moveCursor(Direction::West).empty());
    ASSERT_EQ(rowText(2), "FPPFPF");
    ASSERT_TRUE(board.getWandCursor() == Position(2, 2)); // The cursor stays on the same wand
    ASSERT_EQ(rowText(1), "PPPFFP"); // Other rows do not move

    // A move right undoes it
    board.moveCursor(Direction::East);
    ASSERT_EQ(rowText(2), "FFPPFP");
    ASSERT_TRUE(board.getWandCursor() == Position(3, 2));

    // A move up pushes that column up: the wand off the top comes back at the bottom
    board.toggleSteering();
    board.moveCursor(Direction::East);
    board.moveCursor(Direction::East);
    board.toggleSteering();
    ASSERT_TRUE(board.getWandCursor() == Position(5, 2));
    ASSERT_EQ(columnText(5), "FPPFF");
    board.moveCursor(Direction::North);
    ASSERT_EQ(columnText(5), "PPFFF");
    ASSERT_TRUE(board.getWandCursor() == Position(5, 1));
    board.moveCursor(Direction::South);
    ASSERT_EQ(columnText(5), "FPPFF");

    // At the edge, the cursor wraps with its wand
    board.toggleSteering();
    for (int step = 0; step < 5; ++step) {
        board.moveCursor(Direction::West);
    }
    board.toggleSteering();
    ASSERT_TRUE(board.getWandCursor() == Position(0, 2));
    char wand = board.wandAt({0, 2});
    board.moveCursor(Direction::West);
    ASSERT_TRUE(board.getWandCursor() == Position(5, 2));
    ASSERT_EQ(board.wandAt({5, 2}), wand);

    // A diagonal does nothing when pushing
    Position at = board.getWandCursor();
    std::string before = rowText(2);
    ASSERT_TRUE(board.moveCursor(Direction::NorthEast).empty());
    ASSERT_TRUE(board.getWandCursor() == at);
    ASSERT_EQ(rowText(2), before);

    // Repositioning moves the cursor alone, wrapping at the edges
    ObstacleBoard steady = knownWands(start);
    steady.toggleSteering();
    ASSERT_TRUE(steady.moveCursor(Direction::NorthEast).empty());
    ASSERT_TRUE(steady.getWandCursor() == Position(4, 1));
    steady.moveCursor(Direction::North);
    steady.moveCursor(Direction::North);
    ASSERT_TRUE(steady.getWandCursor() == Position(4, 4));
    ASSERT_EQ(steady.describeState(), knownWands(start).describeState());

    // Four in a row or column, made by a push, is counted by kind and used up
    ObstacleBoard lining = knownWands(start);
    lining.toggleSteering();
    lining.moveCursor(Direction::North);
    lining.toggleSteering();
    ASSERT_TRUE(lining.getWandCursor() == Position(3, 1));
    ObstacleBoard::Lines lines = lining.moveCursor(Direction::North); // The F below joins the three along the top
    ASSERT_EQ(lines[ObstacleBoard::kReframingWand], 1);
    return true;
}

// Test case: wands of every kind on a board keep their share, however long the player pushes
bool testObstacleBoard_KeepsEveryKindOfWand() {
    for (const std::string& kinds : {std::string("FP"), std::string("FPT"), std::string("FPTW"), std::string("FPTWV"), std::string("FPTWVM")}) {
        ObstacleBoard board({"##", ".#"}, 4401, kinds);
        int share = ObstacleBoard::kWandColumns * ObstacleBoard::kWandRows / static_cast<int>(kinds.size());
        int total_lines = 0;
        unsigned state = 12345u;
        const Direction pushes[] = {Direction::North, Direction::East, Direction::South, Direction::West};
        for (int push = 0; push < 20000; ++push) {
            state = state * 1103515245u + 12345u;
            for (const auto& [kind, lines] : board.moveCursor(pushes[(state >> 16) % 4])) {
                total_lines += lines;
            }
            std::map<char, int> counts;
            for (int y = 0; y < ObstacleBoard::kWandRows; ++y) {
                for (int x = 0; x < ObstacleBoard::kWandColumns; ++x) {
                    counts[board.wandAt({x, y})]++;
                }
            }
            ASSERT_EQ(counts.size(), kinds.size());
            for (const auto& [kind, count] : counts) {
                ASSERT_TRUE(count >= share && count >= ObstacleBoard::kLineLength);
            }
        }
        ASSERT_TRUE(total_lines > 0);
    }
    return true;
}

// Test case: every shipped board's grid takes more pushes to line up as the rooms go on, however it is dealt
bool testObstacleBoard_ChallengeRisesWithTheRooms() {
    WorldData data = WorldData::loadFromDirectory(kSqlDir);
    int previous_pushes = 0;
    int previous_uses = 99;
    for (int room = 44; room <= 99; room += 5) {
        BoardDifficulty level = data.difficultyFor(room);
        ASSERT_TRUE(level.pushes_to_line >= previous_pushes && level.uses_per_line <= previous_uses);
        previous_pushes = level.pushes_to_line;
        previous_uses = level.uses_per_line;
        std::string kinds = data.wandKindsFor(room);
        for (int sequence = 1; data.obstacle_boards.count({room, sequence}); ++sequence) {
            ObstacleBoard board(data.obstacle_boards.at({room, sequence}), room * 100 + sequence, kinds, level.pushes_to_line);
            int pushes = board.pushesToLine(level.pushes_to_line - 1);
            if (pushes < level.pushes_to_line) {
                std::cerr << "Room " << room << " board " << sequence << ": a line in " << pushes << std::endl;
            }
            ASSERT_EQ(pushes, level.pushes_to_line);
        }
    }
    ASSERT_EQ(data.difficultyFor(44).pushes_to_line, 2);
    ASSERT_EQ(data.difficultyFor(99).pushes_to_line, 4);
    ASSERT_TRUE(data.difficultyFor(99).uses_per_line < data.difficultyFor(44).uses_per_line);

    // And what is dealt after a line holds to the same mark, most of the time at the least
    for (int room : {44, 69, 89}) {
        BoardDifficulty level = data.difficultyFor(room);
        ObstacleBoard board(data.obstacle_boards.at({room, 1}), room * 100 + 1, data.wandKindsFor(room), level.pushes_to_line);
        unsigned state = 777u;
        const Direction pushes[] = {Direction::North, Direction::East, Direction::South, Direction::West};
        int lines = 0;
        int on_target = 0;
        for (int push = 0; push < 4000 && lines < 12; ++push) {
            state = state * 1103515245u + 12345u;
            if (!board.moveCursor(pushes[(state >> 16) % 4]).empty()) {
                lines++;
                on_target += board.pushesToLine(level.pushes_to_line - 1) >= level.pushes_to_line ? 1 : 0;
            }
        }
        if (lines > 0) {
            ASSERT_TRUE(on_target * 10 >= lines * 8);
        }
    }
    return true;
}

// Test case: what each later skill does to the shape
bool testObstacleBoard_LaterSkillsChangeTheShape() {
    // Thought records take a covered block that problem solving cannot, but not one holding the shape together
    ObstacleBoard covered({"###", "..#", "..#"}, 1, "FP");
    covered.toggleFocus();
    covered.moveCursor(Direction::East); // (2,1), which joins the two ends
    ASSERT_TRUE(covered.solve() == ObstacleBoard::SolveResult::Covered);
    ASSERT_TRUE(covered.writeThoughtRecord() == ObstacleBoard::SolveResult::HoldsTogether);
    covered.moveCursor(Direction::South); // (2,2), the covered end
    ASSERT_TRUE(covered.solve() == ObstacleBoard::SolveResult::Covered);
    ASSERT_TRUE(covered.writeThoughtRecord() == ObstacleBoard::SolveResult::Removed);
    ASSERT_EQ(covered.getBlocksLeft(), 4);

    // Self-monitoring shows what loosens from another side, for the rest of the board
    ObstacleBoard arch({"###", "#.#", "#.#"}, 1, "FP");
    ASSERT_TRUE(!arch.isMonitoring());
    ASSERT_TRUE(arch.loosensFromAnotherSide({0, 2})); // A leg's foot, reachable once turned
    ASSERT_TRUE(!arch.loosensFromAnotherSide({1, 0})); // The middle of the arch holds it together
    ASSERT_TRUE(!arch.loosensFromAnotherSide({1, 1})); // Empty
    // ...and it makes the obstacle smaller, even when nothing loose faces the player
    ASSERT_EQ(arch.letGo(), 0);
    ASSERT_EQ(arch.monitor(), ObstacleBoard::kSelfMonitoringBlocks);
    ASSERT_TRUE(arch.isMonitoring());
    ASSERT_EQ(arch.getBlocksLeft(), 5);
    // It never splits what is left, and it can finish the job
    for (int use = 0; use < 3; ++use) {
        arch.monitor();
        std::string stays = ObstacleBoard::check({"###", "#.#", "#.#"});
        ASSERT_EQ(stays, "");
    }
    ASSERT_TRUE(arch.isDismantled());

    // Perspective-taking is two reframes at once
    ObstacleBoard opposite({"###", "#.#", "#.#"}, 1, "FP");
    ObstacleBoard twice({"###", "#.#", "#.#"}, 1, "FP");
    opposite.turnToOppositeSide();
    twice.reframe();
    twice.reframe();
    ASSERT_EQ(opposite.describeState(), twice.describeState());

    // Mindfulness lets go of every loose end at once, keeping the rest in one piece
    ObstacleBoard bar({"...", "###", "..."}, 1, "FP");
    ASSERT_EQ(bar.letGo(), 2);
    ASSERT_EQ(bar.getBlocksLeft(), 1);
    ASSERT_EQ(bar.letGo(), 1);
    ASSERT_TRUE(bar.isDismantled());
    ObstacleBoard stuck({"###", "#.#", "#.#"}, 1, "FP");
    ASSERT_EQ(stuck.letGo(), 0);
    return true;
}

// Takes the current board apart, building skills as they run out, with the keys a player would press.
bool dismantleBoard(Gauntlet& game) {
    for (int guard = 0; guard < 500 && game.getBoard(); ++guard) {
        const ObstacleBoard& board = *game.getBoard();
        Position target;
        for (int y = 0; y < board.getSize() && !target.isValid(); ++y) {
            for (int x = 0; x < board.getSize() && !target.isValid(); ++x) {
                if (board.isRemovable({x, y})) {
                    target = {x, y};
                }
            }
        }
        if (!target.isValid()) {
            if (game.getSkill(ObstacleBoard::kReframingWand) == 0) {
                ASSERT_TRUE(lineUpWands(game, ObstacleBoard::kReframingWand));
            }
            ASSERT_TRUE(press(game, Command::Dash));
            continue;
        }
        if (game.getSkill(ObstacleBoard::kSolvingWand) == 0) {
            ASSERT_TRUE(lineUpWands(game, ObstacleBoard::kSolvingWand));
        }
        if (board.getFocus() != ObstacleBoard::Focus::Shape) {
            ASSERT_TRUE(press(game, Command::Look));
        }
        while (board.getCursor() != target) {
            Position at = board.getCursor();
            ASSERT_TRUE(press(game, moveToward(sign(target.x - at.x), sign(target.y - at.y))));
        }
        ASSERT_TRUE(press(game, Command::Clear));
    }
    return game.getBoard() == nullptr;
}

// BDD-style test: later skills appear in later rooms, and each is built and used like the first two
bool testGauntlet_LaterSkillsArriveInLaterRooms() {
    auto tables = customWorldTables();
    tables["gauntlet_skills.csv"] = "symbol,name,first_room,description\n"
                                    "F,reframing,1,Turn it.\nP,problem solving,1,Take it.\n"
                                    "T,thought records,2,Write it down.\nW,self-monitoring,2,Notice it.\n"
                                    "V,perspective-taking,2,See it their way.\nM,mindfulness,2,Let it go.\n";
    tables["gauntlet_obstacle_boards.csv"] = "room_id,sequence,row,tiles\n"
                                             "1,1,0,##\n1,1,1,.#\n"
                                             "2,1,0,###\n2,1,1,#.#\n2,1,2,#.#\n";
    std::string directory = writeWorld("later_skills", tables);
    Gauntlet game(directory);

    // GIVEN the first board, with only the first two kinds of wand
    ASSERT_TRUE(walkTo(game, {3, 1}));
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    ASSERT_EQ(game.getBoard()->getWandKinds(), "FP");
    ASSERT_TRUE(dismantleBoard(game));
    ASSERT_TRUE(walkTo(game, game.getCurrentLayout().door));
    ASSERT_TRUE(press(game, Command::MoveNorth));

    // WHEN the player enters the first board of the room that introduces more
    ASSERT_TRUE(walkTo(game, {2, 1}));
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    // THEN its grid has them, and the game says what they are
    ASSERT_EQ(game.getBoard()->getWandKinds(), "FPTWVM");
    ASSERT_TRUE(logContains(game, "New wands here: T builds thought records. Write it down."));
    ASSERT_TRUE(logContains(game, "New wands here: M builds mindfulness. Let it go."));

    // AND without the skills they refuse
    ASSERT_TRUE(!press(game, Command::SelfMonitor));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "You have no self-monitoring to use. Line up four W wands in a row to build it.");
    ASSERT_TRUE(!press(game, Command::TakePerspective));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "You have no perspective-taking to use. Line up four V wands in a row to build it.");

    // WHEN each is built, THEN it shows in the panel and does its work
    for (char wand : {ObstacleBoard::kThoughtRecordWand, ObstacleBoard::kSelfMonitoringWand,
                      ObstacleBoard::kPerspectiveWand, ObstacleBoard::kMindfulnessWand}) {
        ASSERT_TRUE(lineUpWands(game, wand));
        ASSERT_TRUE(game.getSkill(wand) >= kCustomWorldUsesPerLine);
    }
    bool listed = false;
    for (const std::string& line : Hud::renderScreen(game)) {
        listed = listed || line.find("T thought records") != std::string::npos;
    }
    ASSERT_TRUE(listed);

    // Self-monitoring makes the obstacle smaller, and can be used again
    int monitoring = game.getSkill(ObstacleBoard::kSelfMonitoringWand);
    int blocks = game.getBoard()->getBlocksLeft();
    ASSERT_TRUE(press(game, Command::SelfMonitor));
    ASSERT_EQ(game.getSkill(ObstacleBoard::kSelfMonitoringWand), monitoring - 1);
    ASSERT_EQ(game.getBoard()->getBlocksLeft(), blocks - ObstacleBoard::kSelfMonitoringBlocks);
    ASSERT_TRUE(game.getBoard()->isMonitoring());
    ASSERT_TRUE(logContains(game, "You notice the pattern, and 2 of its blocks fall away. 5 left; o marks what would loosen from another side."));

    int perspective = game.getSkill(ObstacleBoard::kPerspectiveWand);
    ASSERT_TRUE(press(game, Command::TakePerspective));
    ASSERT_EQ(game.getSkill(ObstacleBoard::kPerspectiveWand), perspective - 1);

    // Mindfulness takes what is loose now, and is only spent when something is
    const ObstacleBoard& board = *game.getBoard();
    int mindfulness = game.getSkill(ObstacleBoard::kMindfulnessWand);
    blocks = board.getBlocksLeft();
    while (![&board]() {
        for (int y = 0; y < board.getSize(); ++y) {
            for (int x = 0; x < board.getSize(); ++x) {
                if (board.isRemovable({x, y})) {
                    return true;
                }
            }
        }
        return false;
    }()) {
        ASSERT_TRUE(!press(game, Command::Mindfulness));
        ASSERT_EQ(game.getSkill(ObstacleBoard::kMindfulnessWand), mindfulness);
        ASSERT_TRUE(press(game, Command::Dash) || lineUpWands(game, ObstacleBoard::kReframingWand));
    }
    ASSERT_TRUE(press(game, Command::Mindfulness));
    ASSERT_EQ(game.getSkill(ObstacleBoard::kMindfulnessWand), mindfulness - 1);
    ASSERT_TRUE(board.getBlocksLeft() < blocks);
    blocks = board.getBlocksLeft();

    // A thought record takes the block under the shape's cursor, wherever that is, if it can go
    int records = game.getSkill(ObstacleBoard::kThoughtRecordWand);
    if (board.getFocus() != ObstacleBoard::Focus::Shape) {
        ASSERT_TRUE(press(game, Command::Look));
    }
    bool wrote = false;
    for (int y = 0; y < board.getSize() && !wrote; ++y) {
        for (int x = 0; x < board.getSize() && !wrote; ++x) {
            if (board.hasBlock({x, y})) {
                while (board.getCursor() != Position(x, y)) {
                    Position at = board.getCursor();
                    ASSERT_TRUE(press(game, moveToward(sign(x - at.x), sign(y - at.y))));
                }
                wrote = press(game, Command::ThoughtRecord);
            }
        }
    }
    ASSERT_TRUE(wrote);
    ASSERT_EQ(game.getSkill(ObstacleBoard::kThoughtRecordWand), records - 1);
    ASSERT_EQ(board.getBlocksLeft() < blocks || game.getBoard() == nullptr, true);

    // AND all of it survives a save, and nothing here has cost any health
    int skill_t = game.getSkill(ObstacleBoard::kThoughtRecordWand);
    std::stringstream saved;
    ASSERT_TRUE(game.save(saved));
    Gauntlet reloaded(directory);
    ASSERT_TRUE(reloaded.load(saved));
    ASSERT_EQ(reloaded.getSkill(ObstacleBoard::kThoughtRecordWand), skill_t);
    if (game.getBoard()) { // Still a block or two to go
        ASSERT_TRUE(press(reloaded, Command::EnterObstacle));
        ASSERT_EQ(reloaded.getBoard()->describeState(), game.getBoard()->describeState());
        ASSERT_TRUE(reloaded.getBoard()->isMonitoring());
    }
    std::filesystem::remove_all(directory);
    return true;
}

// BDD-style test: stepping into an obstacle, building skills, changing its shape, and returning to a room without it
bool testGauntlet_DismantlesAnObstacleFromInside() {
    auto tables = customWorldTables();
    // An arch: from above, every block holds the shape together, so reframing is the only way in
    tables["gauntlet_obstacle_boards.csv"] = "room_id,sequence,row,tiles\n"
                                             "2,1,0,###\n2,1,1,#.#\n2,1,2,#.#\n"
                                             "2,2,0,##\n2,2,1,.#\n";
    std::string directory = writeWorld("board", tables);
    Gauntlet game(directory);

    // GIVEN room 1, whose obstacle has no board and keeps its own symbol
    ASSERT_EQ(Hud::renderRoom(game)[1], "#...N...#");
    ASSERT_TRUE(walkTo(game, {3, 1}));
    ASSERT_TRUE(!press(game, Command::EnterObstacle));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Nerves has no way in. Collect what it needs and press 'f'.");
    ASSERT_TRUE(clearCurrentRoom(game));

    // AND room 2, whose obstacles can be entered and are marked differently. Only from next to them, and in order
    const std::vector<Obstacle*>& obstacles = game.getEnvironment().getObstacles(2);
    ASSERT_EQ(Hud::renderRoom(game)[1], "#..XX...#");
    ASSERT_TRUE(logContains(game, "Tip: the X obstacles here can be entered. Stand next to one and press 'E', then build your skills by pushing wands until four line up."));
    ASSERT_EQ(Hud::renderObstacles(game)[1], "  next N Nerves                 1 EI  X can enter");
    ASSERT_TRUE(!press(game, Command::EnterObstacle));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Stand next to N Nerves to step inside it.");
    ASSERT_TRUE(walkTo(game, {4, 1}));
    ASSERT_TRUE(!press(game, Command::EnterObstacle));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Crossed Wires has to wait: work through N Nerves first.");
    // And something carried for it is used up with it
    ASSERT_TRUE(walkTo(game, game.getEnvironment().getEquipmentFor(obstacles[0])[0]->getPosition()));
    ASSERT_EQ(game.getPlayer().getEmotionalIntelligence(), 1);
    ASSERT_TRUE(walkTo(game, {2, 1}));
    Position standing = game.getPlayer().getPosition();
    int score = game.getPlayer().getScore();
    int cleared = game.getStats().getObstaclesCleared();
    int health = game.getPlayer().getHealth();
    int turns = game.getStats().getTurns();

    // WHEN the player steps inside
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    // THEN a new board shows the obstacle's shape beside a grid of tools, half of each kind
    ASSERT_TRUE(game.getState() == GameState::InObstacle);
    ASSERT_EQ(game.getBoardObstacle(), obstacles[0]);
    std::vector<std::string> expected = {
        "+vvvvvvvvv+  <- the side facing you",
        "| #  #  # |",
        "| #  .  # |",
        "| #  .  # |",
        "+---------+",
    };
    ASSERT_TRUE(Hud::renderObstacleBoard(game) == expected);
    ASSERT_EQ(Hud::renderScreen(game)[0].substr(0, 62), "+vvvvvvvvv+  <- the side facing you   Inside N Nerves, Room 2");
    int reframing_tools = 0;
    for (int y = 0; y < ObstacleBoard::kWandRows; ++y) {
        for (int x = 0; x < ObstacleBoard::kWandColumns; ++x) {
            reframing_tools += game.getBoard()->wandAt({x, y}) == ObstacleBoard::kReframingWand ? 1 : 0;
        }
    }
    ASSERT_EQ(reframing_tools, 15);
    // AND the tools are the same in every game
    ASSERT_TRUE(ObstacleBoard({"###", "#.#", "#.#"}, 201, "FP").describeState() == game.getBoard()->describeState());

    // AND neither skill can be used until it is built, however long the player tries
    ASSERT_TRUE(!press(game, Command::Dash));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "You have no reframing to use. Line up four F wands in a row to build it.");
    ASSERT_TRUE(press(game, Command::Look));
    ASSERT_TRUE(press(game, Command::MoveNorth));
    ASSERT_TRUE(!press(game, Command::Clear));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "You have no problem solving to use. Line up four P wands in a row to build it.");
    ASSERT_TRUE(press(game, Command::MoveSouth));
    ASSERT_TRUE(!press(game, Command::Clear));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "There is nothing to solve there. Move the cursor onto a block.");

    // WHEN four tools of a kind are lined up, THEN that skill grows, and the grid keeps its balance
    ASSERT_TRUE(lineUpWands(game, ObstacleBoard::kReframingWand));
    ASSERT_TRUE(game.getSkill(ObstacleBoard::kReframingWand) >= kCustomWorldUsesPerLine);
    ASSERT_TRUE(logContains(game, "Four in a row: your reframing grows to " + std::to_string(game.getSkill(ObstacleBoard::kReframingWand)) + "."));
    reframing_tools = 0;
    for (int y = 0; y < ObstacleBoard::kWandRows; ++y) {
        for (int x = 0; x < ObstacleBoard::kWandColumns; ++x) {
            reframing_tools += game.getBoard()->wandAt({x, y}) == ObstacleBoard::kReframingWand ? 1 : 0;
        }
    }
    ASSERT_EQ(reframing_tools, 15);

    // WHEN the shape is reframed, THEN it turns and the skill is used, and it costs no health
    int reframing = game.getSkill(ObstacleBoard::kReframingWand);
    ASSERT_TRUE(press(game, Command::Dash));
    ASSERT_EQ(game.getSkill(ObstacleBoard::kReframingWand), reframing - 1);
    expected = {
        "+vvvvvvvvv+  <- the side facing you",
        "| O  #  # |",
        "| .  .  # |",
        "| #  #  # |",
        "+---------+",
    };
    ASSERT_TRUE(game.getBoard()->getFocus() == ObstacleBoard::Focus::Wands); // So the shape shows no cursor
    ASSERT_TRUE(Hud::renderObstacleBoard(game) == expected);

    // AND a block that holds the shape together, or is covered, cannot be taken, with the skill unspent
    if (game.getSkill(ObstacleBoard::kSolvingWand) == 0) {
        ASSERT_TRUE(lineUpWands(game, ObstacleBoard::kSolvingWand));
    }
    int solving = game.getSkill(ObstacleBoard::kSolvingWand);
    ASSERT_TRUE(press(game, Command::Look));
    while (game.getBoard()->getCursor() != Position(1, 0)) {
        Position at = game.getBoard()->getCursor();
        ASSERT_TRUE(press(game, moveToward(sign(1 - at.x), sign(0 - at.y))));
    }
    ASSERT_TRUE(!press(game, Command::Clear));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "That piece holds the rest together. Look for a loose end, marked O.");
    ASSERT_TRUE(press(game, Command::MoveSouth));
    ASSERT_TRUE(press(game, Command::MoveSouth));
    ASSERT_TRUE(!press(game, Command::Clear));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Something else is in front of that from this side. Reframe with 'r' to see it another way.");
    ASSERT_EQ(game.getSkill(ObstacleBoard::kSolvingWand), solving);

    // AND all of that, hundreds of moves if need be, costs no health and takes no turn
    for (int move = 0; move < 500; ++move) {
        ASSERT_TRUE(press(game, move % 2 ? Command::MoveEast : Command::MoveWest));
    }
    ASSERT_EQ(game.getPlayer().getHealth(), health);
    ASSERT_EQ(game.getStats().getTurns(), turns);

    // WHEN the player steps out, THEN they are where they were before entering, and nothing else changed
    std::string left_as = game.getBoard()->describeState();
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_TRUE(game.getBoard() == nullptr);
    ASSERT_TRUE(!obstacles[0]->isCleared());
    ASSERT_TRUE(game.getPlayer().getPosition() == standing);
    ASSERT_EQ(game.getPlayer().getEmotionalIntelligence(), 1);
    ASSERT_TRUE(logContains(game, "You step back out of Nerves. What you changed stays changed."));

    // AND a save keeps the board, as the player left it
    std::stringstream partway;
    ASSERT_TRUE(game.save(partway));
    Gauntlet reopened(directory);
    ASSERT_TRUE(reopened.load(partway));
    ASSERT_EQ(reopened.getSkill(ObstacleBoard::kReframingWand), game.getSkill(ObstacleBoard::kReframingWand));
    ASSERT_EQ(reopened.getSkill(ObstacleBoard::kSolvingWand), game.getSkill(ObstacleBoard::kSolvingWand));
    ASSERT_TRUE(press(reopened, Command::EnterObstacle));
    ASSERT_EQ(reopened.getBoard()->describeState(), left_as);

    // WHEN the player steps back in, THEN the board continues from where it was
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    ASSERT_EQ(game.getBoard()->describeState(), left_as);
    ASSERT_TRUE(logContains(game, "You step back inside Nerves. It is as you left it."));

    // WHEN it is taken apart completely
    ASSERT_TRUE(dismantleBoard(game));

    // THEN the player is back where they stood, with the obstacle gone from the room
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_TRUE(game.getPlayer().getPosition() == standing);
    ASSERT_TRUE(obstacles[0]->isCleared());
    ASSERT_EQ(game.getActiveObstacle(), obstacles[1]);
    ASSERT_EQ(Hud::renderRoom(game)[1], "#...X...#");
    ASSERT_EQ(game.getStats().getObstaclesCleared(), cleared + 1);
    ASSERT_EQ(game.getPlayer().getScore(), score + obstacles[0]->getType());
    ASSERT_TRUE(logContains(game, "Nothing of it is left."));
    ASSERT_EQ(game.getStats().getTurns(), turns + 1); // Finishing it is one turn; nothing before that was
    // AND what was gathered for it is gone, while the next obstacle's equipment comes out
    for (const Equipment* piece : game.getEnvironment().getEquipmentFor(obstacles[0])) {
        ASSERT_TRUE(piece->isConsumed());
    }
    ASSERT_TRUE(game.getEnvironment().getEquipmentFor(obstacles[1])[0]->isSpawned());
    ASSERT_EQ(game.getStats().getObstaclesCleared(obstacles[0]->getType()), 2); // Room 1's and this one

    // AND a save keeps all of it
    std::stringstream saved;
    ASSERT_TRUE(game.save(saved));
    Gauntlet reloaded(directory);
    ASSERT_TRUE(reloaded.load(saved));
    ASSERT_TRUE(reloaded.getEnvironment().getObstacles(2)[0]->isCleared());
    ASSERT_EQ(Hud::renderRoom(reloaded)[1], "#...X...#");
    ASSERT_TRUE(reloaded.getEnvironment().getEquipmentFor(reloaded.getEnvironment().getObstacles(2)[0])[0]->isConsumed());

    // WHEN the last obstacle, on the door, is dismantled too, THEN the door opens
    ASSERT_TRUE(walkTo(game, beside(game, obstacles[1])));
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    ASSERT_TRUE(dismantleBoard(game));
    ASSERT_EQ(game.getObjective(), "Head north through the door to Room 3.");
    ASSERT_TRUE(walkTo(game, game.getCurrentLayout().door));
    ASSERT_TRUE(press(game, Command::MoveNorth));
    ASSERT_EQ(game.getCurrentRoomNumber(), 3);
    std::filesystem::remove_all(directory);
    return true;
}

// BDD-style test: saving inside an obstacle keeps the board, and restoring returns to the room
bool testGauntlet_SavesFromInsideAnObstacle() {
    auto tables = customWorldTables();
    tables["gauntlet_obstacle_boards.csv"] = "room_id,sequence,row,tiles\n2,1,0,###\n2,1,1,#.#\n2,1,2,#.#\n";
    std::string directory = writeWorld("board_save", tables);
    std::string saves = tempDirectory("board_save");
    Gauntlet game(directory, savingTo(saves));
    ASSERT_TRUE(clearCurrentRoom(game));
    ASSERT_TRUE(walkTo(game, {2, 1}));
    Position standing = game.getPlayer().getPosition();
    int health = game.getPlayer().getHealth();
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    ASSERT_TRUE(lineUpWands(game, ObstacleBoard::kReframingWand));
    ASSERT_TRUE(press(game, Command::Dash));
    std::string saved_board = game.getBoard()->describeState();
    int saved_reframing = game.getSkill(ObstacleBoard::kReframingWand);
    int saved_solving = game.getSkill(ObstacleBoard::kSolvingWand);

    // WHEN the player opens the save prompt inside the obstacle and changes their mind
    ASSERT_TRUE(press(game, Command::Save));
    ASSERT_TRUE(game.getState() == GameState::ChoosingSaveSlot);
    ASSERT_TRUE(Hud::renderScreen(game)[0].find("Inside N Nerves") != std::string::npos); // The board stays on screen
    ASSERT_TRUE(!game.handleKey('x'));
    // THEN they are still on the board
    ASSERT_TRUE(game.getState() == GameState::InObstacle);

    // WHEN they save
    ASSERT_TRUE(press(game, Command::Save));
    ASSERT_TRUE(game.handleKey('2'));
    // THEN the save is written and they carry on inside
    ASSERT_TRUE(std::filesystem::exists(game.slotPath(2)));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Game saved to slot 2.");
    ASSERT_TRUE(game.getState() == GameState::InObstacle);
    ASSERT_TRUE(game.getBoard() != nullptr);

    // WHEN they play on and then load that save, from inside the obstacle
    ASSERT_TRUE(lineUpWands(game, ObstacleBoard::kSolvingWand));
    ASSERT_TRUE(press(game, Command::Dash));
    ASSERT_TRUE(game.getBoard()->describeState() != saved_board);
    ASSERT_TRUE(press(game, Command::Load));
    ASSERT_TRUE(game.handleKey('2'));

    // THEN they are back in the room, where they stood before entering, with the skills they had
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_TRUE(game.getBoard() == nullptr);
    ASSERT_EQ(game.getCurrentRoomNumber(), 2);
    ASSERT_TRUE(game.getPlayer().getPosition() == standing);
    ASSERT_EQ(game.getPlayer().getHealth(), health);
    ASSERT_EQ(game.getSkill(ObstacleBoard::kReframingWand), saved_reframing);
    ASSERT_EQ(game.getSkill(ObstacleBoard::kSolvingWand), saved_solving);
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Slot 2 loaded. You are in Room 2: Study.");

    // AND stepping in again finds the board as it was saved
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    ASSERT_EQ(game.getBoard()->describeState(), saved_board);

    // AND a new session restores it the same way
    Gauntlet later(directory, savingTo(saves));
    ASSERT_TRUE(later.loadFromSlot(2));
    ASSERT_TRUE(later.getState() == GameState::Playing);
    ASSERT_TRUE(later.getPlayer().getPosition() == standing);
    ASSERT_TRUE(press(later, Command::EnterObstacle));
    ASSERT_EQ(later.getBoard()->describeState(), saved_board);
    std::filesystem::remove_all(directory);
    std::filesystem::remove_all(saves);
    return true;
}

// BDD-style test: skills built in one obstacle are there for later obstacles, in later rooms too
bool testGauntlet_SkillsCarryToFutureObstacles() {
    auto tables = customWorldTables();
    tables["gauntlet_obstacle_boards.csv"] = "room_id,sequence,row,tiles\n"
                                             "2,1,0,###\n2,1,1,#.#\n2,1,2,#.#\n"
                                             "2,2,0,##\n2,2,1,.#\n"
                                             "3,1,0,##\n3,1,1,.#\n";
    std::string directory = writeWorld("board_skills", tables);
    Gauntlet game(directory);
    ASSERT_TRUE(clearCurrentRoom(game));
    const std::vector<Obstacle*>& obstacles = game.getEnvironment().getObstacles(2);

    // GIVEN skills built well beyond what the first obstacle needs
    ASSERT_TRUE(walkTo(game, beside(game, obstacles[0])));
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    while (game.getSkill(ObstacleBoard::kReframingWand) < 9) {
        ASSERT_TRUE(lineUpWands(game, ObstacleBoard::kReframingWand));
    }
    while (game.getSkill(ObstacleBoard::kSolvingWand) < 15) {
        ASSERT_TRUE(lineUpWands(game, ObstacleBoard::kSolvingWand));
    }

    // WHEN it is dismantled, THEN only what it used is gone: seven blocks, and the reframes it took
    int reframing = game.getSkill(ObstacleBoard::kReframingWand);
    int solving = game.getSkill(ObstacleBoard::kSolvingWand);
    ASSERT_TRUE(dismantleBoard(game));
    ASSERT_EQ(game.getSkill(ObstacleBoard::kSolvingWand), solving - 7);
    ASSERT_TRUE(game.getSkill(ObstacleBoard::kReframingWand) < reframing && game.getSkill(ObstacleBoard::kReframingWand) > 0);
    reframing = game.getSkill(ObstacleBoard::kReframingWand);
    solving = game.getSkill(ObstacleBoard::kSolvingWand);

    // AND the next obstacle's fresh board can use them straight away, with no new line built
    ASSERT_TRUE(walkTo(game, beside(game, obstacles[1])));
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    ASSERT_EQ(game.getSkill(ObstacleBoard::kReframingWand), reframing);
    ASSERT_EQ(game.getSkill(ObstacleBoard::kSolvingWand), solving);
    ASSERT_TRUE(press(game, Command::Dash));
    ASSERT_EQ(game.getSkill(ObstacleBoard::kReframingWand), reframing - 1);
    ASSERT_TRUE(dismantleBoard(game));
    solving -= 3;
    ASSERT_EQ(game.getSkill(ObstacleBoard::kSolvingWand), solving);
    reframing = game.getSkill(ObstacleBoard::kReframingWand);

    // AND they carry on into later rooms, and through a save
    ASSERT_TRUE(walkTo(game, game.getCurrentLayout().door));
    ASSERT_TRUE(press(game, Command::MoveNorth));
    ASSERT_EQ(game.getCurrentRoomNumber(), 3);
    std::stringstream saved;
    ASSERT_TRUE(game.save(saved));
    Gauntlet reloaded(directory);
    ASSERT_TRUE(reloaded.load(saved));
    ASSERT_EQ(reloaded.getSkill(ObstacleBoard::kReframingWand), reframing);
    ASSERT_EQ(reloaded.getSkill(ObstacleBoard::kSolvingWand), solving);
    std::filesystem::remove_all(directory);
    return true;
}

// BDD-style test: a room restart starts its boards over too, but skills once built are kept
bool testGauntlet_RestartResetsBoardsButNotSkills() {
    auto tables = customWorldTables();
    tables["gauntlet_obstacle_boards.csv"] = "room_id,sequence,row,tiles\n1,1,0,###\n1,1,1,#.#\n1,1,2,#.#\n";
    std::string directory = writeWorld("board_restart", tables);
    GameOptions swift;
    swift.background = Background::Swift;
    Gauntlet game(directory, swift);
    ASSERT_TRUE(walkTo(game, {3, 1}));
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    std::string fresh = game.getBoard()->describeState();
    ASSERT_TRUE(lineUpWands(game, ObstacleBoard::kReframingWand));
    ASSERT_TRUE(press(game, Command::Dash));
    int skill = game.getSkill(ObstacleBoard::kReframingWand);
    ASSERT_TRUE(game.getBoard()->describeState() != fresh);
    ASSERT_TRUE(press(game, Command::EnterObstacle));

    // WHEN the player collapses out in the room
    ASSERT_TRUE(walkUntilCollapse(game));

    // THEN the board is new again, and the skill is still there
    ASSERT_EQ(game.getSkill(ObstacleBoard::kReframingWand), skill);
    ASSERT_TRUE(walkTo(game, {3, 1}));
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    ASSERT_EQ(game.getBoard()->describeState(), fresh);
    std::filesystem::remove_all(directory);
    return true;
}

// Test case: from room 44, every fifth room's obstacles can be entered, each with its own shape needing both skills
bool testGauntlet_EveryFifthRoomFrom44CanBeEntered() {
    WorldData data = WorldData::loadFromDirectory(kSqlDir);
    std::set<std::vector<std::string>> shapes;
    int previous_blocks = 0;
    for (const RoomRecord& room : data.rooms) {
        bool expected = room.id >= 44 && (room.id - 44) % 5 == 0;
        for (size_t i = 0; i < room.obstacle_types.size(); ++i) {
            auto board = data.obstacle_boards.find({room.id, static_cast<int>(i) + 1});
            ASSERT_EQ(board != data.obstacle_boards.end(), expected);
            if (board != data.obstacle_boards.end()) {
                shapes.insert(board->second);
                ObstacleBoard shape(board->second, 1, data.wandKindsFor(room.id));
                ASSERT_TRUE(shape.getBlocksLeft() < ObstacleBoard::bestActions(board->second)); // So at least one reframe
                if (room.id > 44) {
                    ASSERT_TRUE(shape.getBlocksLeft() >= previous_blocks); // They grow as the game goes on
                    previous_blocks = shape.getBlocksLeft();
                }
            }
        }
    }
    ASSERT_EQ(shapes.size(), 105u);
    // New wands arrive as the game goes on
    ASSERT_EQ(data.wandKindsFor(44), "FP");
    ASSERT_EQ(data.wandKindsFor(54), "FP");
    ASSERT_EQ(data.wandKindsFor(59), "FPT");
    ASSERT_EQ(data.wandKindsFor(69), "FPTW");
    ASSERT_EQ(data.wandKindsFor(79), "FPTWV");
    ASSERT_EQ(data.wandKindsFor(89), "FPTWVM");
    ASSERT_EQ(data.wandKindsFor(99), "FPTWVM");
    ASSERT_EQ(ObstacleBoard::bestActions(data.obstacle_boards.at({44, 1})), 12); // Room 44 keeps its first shapes

    // Room 44 can be finished entirely from inside its obstacles, with no health spent inside
    Gauntlet game(kSqlDir);
    for (int number = 1; number <= 43; ++number) {
        ASSERT_TRUE(clearCurrentRoom(game));
    }
    ASSERT_EQ(game.getCurrentRoomNumber(), 44);
    ASSERT_TRUE(game.getObjective().find("press 'E' to take it apart from inside") != std::string::npos);
    bool marked = false;
    for (const std::string& line : Hud::renderRoom(game)) {
        marked = marked || line.find('X') != std::string::npos;
        ASSERT_TRUE(line.find('<') == std::string::npos && line.find('%') == std::string::npos);
    }
    ASSERT_TRUE(marked);
    int ei_spent = game.getStats().getEmotionalIntelligenceSpent();
    while (Obstacle* obstacle = game.getActiveObstacle()) {
        ASSERT_TRUE(walkTo(game, beside(game, obstacle)));
        int health = game.getPlayer().getHealth();
        int turns = game.getStats().getTurns();
        ASSERT_TRUE(press(game, Command::EnterObstacle));
        // Health and turns stand still until the obstacle goes and heals as usual
        while (game.getBoard()) {
            Position before = game.getPlayer().getPosition();
            ASSERT_TRUE(dismantleBoard(game));
            ASSERT_TRUE(game.getPlayer().getPosition() == before);
        }
        ASSERT_TRUE(obstacle->isCleared());
        ASSERT_TRUE(game.getPlayer().getHealth() >= health);
        ASSERT_EQ(game.getStats().getTurns(), turns + 1); // Finishing it is one turn; nothing before that was
    }
    ASSERT_EQ(game.getStats().getEmotionalIntelligenceSpent(), ei_spent);
    ASSERT_TRUE(game.getEnvironment().isRoomCleared(44));
    ASSERT_TRUE(walkTo(game, game.getCurrentLayout().door));
    ASSERT_TRUE(press(game, exitMove(game.getCurrentLayout().door_side)));
    ASSERT_EQ(game.getCurrentRoomNumber(), 45);
    // The rooms in between have no way in
    ASSERT_TRUE(walkTo(game, beside(game, game.getActiveObstacle())));
    ASSERT_TRUE(!press(game, Command::EnterObstacle));
    return true;
}

// Test case: the mini-map shows which rooms ahead have obstacles to enter, and the colours differ
bool testHud_EnterableObstaclesAreMarkedDifferently() {
    Gauntlet game(kSqlDir);
    std::vector<std::string> map = Hud::renderMiniMap(game);
    ASSERT_EQ(map[5].substr(4), "<<%X%%%%X%");
    ASSERT_EQ(map[10].substr(4), "***X****X*");
    ASSERT_TRUE(!game.hasBoard(1, game.getEnvironment().getObstacles(1)[0]));
    ASSERT_TRUE(game.hasBoard(44, game.getEnvironment().getObstacles(44)[0]));
    ASSERT_EQ(game.symbolFor(1, game.getEnvironment().getObstacles(1)[0]), '?');
    ASSERT_EQ(game.symbolFor(44, game.getEnvironment().getObstacles(44)[0]), WorldData::kEnterableSymbol);
    ASSERT_TRUE(game.getEnvironment().getObstacles(44)[0]->getSymbol() != WorldData::kEnterableSymbol);
    return true;
}

// Types a journal entry with the keys a player would press.
void writeJournalEntry(Gauntlet& game, const std::string& text) {
    game.handleKey('\r'); // Start writing
    for (char key : text) {
        game.handleKey(key == '\n' ? '\r' : key);
    }
    game.handleKey('\r'); // End the line
    game.handleKey('\r'); // A blank line saves
}

// Noon on a local date, as a wall clock reading.
long long localNoon(int year, int month, int day) {
    std::tm when = {};
    when.tm_year = year - 1900;
    when.tm_mon = month - 1;
    when.tm_mday = day;
    when.tm_hour = 12;
    when.tm_isdst = -1;
    return static_cast<long long>(std::mktime(&when)) * 1000;
}

// BDD-style test: the journal opens from anywhere, grows as it fills, and each full screen earns a life
bool testJournal_GrowsAndEarnsLives() {
    std::string saves = tempDirectory("journal_grow");
    long long now = localNoon(2026, 12, 6);
    Gauntlet game(kSqlDir, savingTo(saves));
    game.setWallClock([&now]() { return now; });

    // GIVEN no journal yet, THEN playing without opening it creates nothing
    const std::string journal_file = saves + "/my-journal.csv";
    ASSERT_TRUE(!std::filesystem::exists(journal_file));
    ASSERT_TRUE(game.getJournal() == nullptr);

    // WHEN the player presses J, THEN the screen has two empty boxes, and it is a separate screen
    ASSERT_TRUE(game.handleKey('J'));
    ASSERT_TRUE(game.getView() == GameView::Journal);
    ASSERT_TRUE(!std::filesystem::exists(journal_file)); // Only once there is something to keep
    std::vector<std::string> screen = Hud::renderJournal(game);
    ASSERT_EQ(screen[0], "Journal: 0 entries, 2 boxes");
    ASSERT_EQ(screen[1], "======================================+-------------------------------------+");
    ASSERT_EQ(Journal::boxesFor(game.getJournal()->getCount()), 2);
    Position before = game.getPlayer().getPosition();
    int turns = game.getStats().getTurns();

    // WHEN the first entry is written, with more than one line, in a game that is not the board
    writeJournalEntry(game, "Slept well.\nFelt calm at lunch.");
    ASSERT_EQ(game.getJournal()->getCount(), 1);
    ASSERT_TRUE(std::filesystem::exists(journal_file));
    ASSERT_EQ(game.getJournal()->getEntries()[0].date, "2026-12-06");
    ASSERT_EQ(game.getJournal()->getEntries()[0].body, "Slept well.\nFelt calm at lunch.");
    ASSERT_EQ(game.getLives(), Gauntlet::kMaxLives); // Not until the screen is full
    screen = Hud::renderJournal(game);
    ASSERT_EQ(screen[2].substr(0, 39), "|12/06 Slept well. Felt calm at lunch.|");
    // AND it took no turn and moved nothing
    ASSERT_TRUE(game.getPlayer().getPosition() == before);
    ASSERT_EQ(game.getStats().getTurns(), turns);

    // WHEN the second is written, THEN a life is added, above the usual five, and there are four boxes
    writeJournalEntry(game, "Second entry.");
    ASSERT_EQ(game.getLives(), Gauntlet::kMaxLives + 1);
    ASSERT_TRUE(logContains(game, "Your journal grows to 4 boxes. You gain a life (6)."));
    screen = Hud::renderJournal(game);
    ASSERT_EQ(screen[0], "Journal: 2 entries, 4 boxes");
    ASSERT_EQ(screen[2].substr(0, 7), "|12/06 ");
    ASSERT_EQ(screen[2].substr(38, 8), "|12/06 S");
    ASSERT_EQ(Hud::renderStatus(game)[9], "Lives 6/5");

    // AND each later screen is the next size, with a life each time
    const std::vector<int> sizes = {4, 8, 25, 36, 49, 64};
    int lives = game.getLives();
    int written = 2;
    for (int size : sizes) {
        while (written < size) {
            ASSERT_EQ(Journal::boxesFor(written), size);
            ASSERT_EQ(game.getLives(), lives);
            writeJournalEntry(game, "Entry " + std::to_string(++written));
        }
        ASSERT_EQ(game.getLives(), ++lives);
    }
    ASSERT_EQ(game.getLives(), Gauntlet::kMaxLives + 7);
    ASSERT_EQ(game.getJournal()->getCount(), 64);
    ASSERT_TRUE(logContains(game, "Your journal is at its full size, and every 8 more entries earn a life. You gain a life (12)."));

    // AND past the last screen, entries are still kept, showing the latest, with a life every 8 entries
    writeJournalEntry(game, "Number sixty-five");
    ASSERT_EQ(game.getJournal()->getCount(), 65);
    ASSERT_EQ(game.getLives(), lives);
    screen = Hud::renderJournal(game);
    bool counts_down = false;
    for (const std::string& line : screen) {
        counts_down = counts_down || line == "Write 7 more entries to earn a life.";
    }
    ASSERT_TRUE(counts_down);
    for (int entry = 66; entry <= 71; ++entry) {
        writeJournalEntry(game, "Number " + std::to_string(entry));
        ASSERT_EQ(game.getLives(), lives);
    }
    writeJournalEntry(game, "Number seventy-two");
    ASSERT_EQ(game.getLives(), ++lives);
    ASSERT_TRUE(logContains(game, "Another 8 entries written. You gain a life (13)."));
    for (int entry = 73; entry <= 79; ++entry) {
        writeJournalEntry(game, "Number " + std::to_string(entry));
        ASSERT_EQ(game.getLives(), lives);
    }
    writeJournalEntry(game, "Number sixty-five, again");
    ASSERT_EQ(game.getLives(), ++lives);
    ASSERT_EQ(game.getJournal()->getCount(), 80);
    // AND those lives survive a save, however many there are
    std::stringstream rich;
    ASSERT_TRUE(game.save(rich));
    Gauntlet restored(kSqlDir, savingTo(saves));
    ASSERT_TRUE(restored.load(rich));
    ASSERT_EQ(restored.getLives(), lives);
    screen = Hud::renderJournal(game);
    ASSERT_EQ(screen[0], "Journal: 80 entries, 64 boxes");
    bool shows_latest = false;
    bool shows_first = false;
    for (const std::string& line : screen) {
        shows_latest = shows_latest || line.find("12/06 Nu") != std::string::npos;
        shows_first = shows_first || line.find("12/06 Sl") != std::string::npos;
    }
    ASSERT_TRUE(shows_latest && !shows_first);
    for (int line = 1; line < 26; ++line) {
        ASSERT_TRUE(screen[line].size() <= 78); // Even the largest screen fits a wide terminal
    }

    // AND J closes it, back to where the player was
    ASSERT_TRUE(game.handleKey('J'));
    ASSERT_TRUE(game.getView() == GameView::Room);
    ASSERT_TRUE(game.getPlayer().getPosition() == before);
    std::filesystem::remove_all(saves);
    return true;
}

// Test case: journal boxes show the date, then what fits, then an ellipsis if it was cut off
bool testJournal_BoxesShowDateAndWhatFits() {
    JournalEntry entry;
    entry.date = "2026-03-09";
    entry.body = "abcdefghijklmnopqrstuvwxyz";
    ASSERT_EQ(Journal::monthAndDay(entry.date), "03/09");
    std::vector<std::string> lines = Journal::boxLines(entry, 8, 2);
    ASSERT_EQ(lines[0], "03/09 ab");
    ASSERT_EQ(lines[1], "cdefg...");
    lines = Journal::boxLines(entry, 37, 5);
    ASSERT_EQ(lines[0], "03/09 abcdefghijklmnopqrstuvwxyz     ");
    entry.body = "Line one\nLine two";
    ASSERT_EQ(Journal::boxLines(entry, 37, 5)[0].substr(0, 23), "03/09 Line one Line two");
    entry.body = "abc";
    lines = Journal::boxLines(entry, 8, 2);
    ASSERT_EQ(lines[0], "03/09 ab");
    ASSERT_EQ(lines[1], "c       "); // Nothing was cut off
    const int sizes[] = {2, 4, 8, 25, 36, 49, 64};
    for (int size : sizes) {
        Journal::Layout layout = Journal::layoutFor(size);
        ASSERT_EQ(layout.boxes, size);
        ASSERT_EQ(size % layout.columns, 0);
        ASSERT_TRUE(layout.columns * (layout.inner_width + 1) + 1 <= 78);
    }
    return true;
}

// BDD-style test: entries are kept in one CSV file by date, across runs, with no lives earned twice
bool testJournal_PersistsByDate() {
    std::string saves = tempDirectory("journal_store");
    long long now = localNoon(2026, 12, 6);
    GameOptions options = savingTo(saves);
    {
        Gauntlet game(kSqlDir, options);
        game.setWallClock([&now]() { return now; });
        game.handleKey('J');
        writeJournalEntry(game, "It's a test; DROP TABLE journal_entries; --");
        now = localNoon(2026, 12, 8);
        writeJournalEntry(game, "Two days later");
        ASSERT_EQ(game.getLives(), Gauntlet::kMaxLives + 1);
    }

    // WHEN the game is started again, THEN the entries are there, exactly as written, by date
    Gauntlet later(kSqlDir, options);
    later.setWallClock([&now]() { return now; });
    later.handleKey('J');
    const std::vector<JournalEntry>& entries = later.getJournal()->getEntries();
    ASSERT_EQ(entries.size(), 2u);
    ASSERT_EQ(entries[0].date, "2026-12-06");
    ASSERT_EQ(entries[0].body, "It's a test; DROP TABLE journal_entries; --");
    ASSERT_EQ(entries[1].date, "2026-12-08");
    ASSERT_EQ(Journal::boxesFor(2), 4);
    // AND the new run does not get those lives again
    ASSERT_EQ(later.getLives(), Gauntlet::kMaxLives);
    ASSERT_EQ(Hud::renderJournal(later)[0], "Journal: 2 entries, 4 boxes");
    later.handleKey('J');

    // AND they sort by date, whatever order they were written in
    {
        Journal direct(saves + "/my-journal.csv");
        ASSERT_TRUE(direct.isOpen());
        ASSERT_TRUE(direct.add("2026-12-07", "Filed in between"));
        ASSERT_EQ(direct.getEntries()[1].body, "Filed in between");
    }

    // AND the file is plain CSV, with each entry's text in quotes
    {
        std::ifstream in(saves + "/my-journal.csv");
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        ASSERT_EQ(text, "date,entry\n"
                        "2026-12-06,\"It's a test; DROP TABLE journal_entries; --\"\n"
                        "2026-12-08,\"Two days later\"\n"
                        "2026-12-07,\"Filed in between\"\n");
    }

    // AND a place the journal cannot be stored is reported without stopping the game, keeping the draft
    std::ofstream(saves + "/a_file") << "not a directory";
    GameOptions nowhere = savingTo(saves);
    nowhere.journal_file = saves + "/a_file/journal.csv";
    Gauntlet stranded(kSqlDir, nowhere);
    ASSERT_TRUE(stranded.handleKey('J'));
    writeJournalEntry(stranded, "Do not lose this");
    ASSERT_TRUE(stranded.isWritingJournal());
    ASSERT_EQ(stranded.getJournalDraft(), "Do not lose this\n");
    ASSERT_EQ(stranded.getJournal()->getCount(), 0);
    GameEvent event;
    bool reported = false;
    while (stranded.pollEvent(event)) {
        reported = reported || event.type == GameEventType::JournalFailed;
    }
    ASSERT_TRUE(reported);
    std::filesystem::remove_all(saves);
    return true;
}

// Test case: the journal reads whatever a spreadsheet or text editor may have made of its file
bool testJournal_ReadsItsCsvFile() {
    std::string directory = tempDirectory("journal_csv");
    std::string path = directory + "/journal.csv";
    auto writeFile = [&path](const std::string& text) { std::ofstream(path, std::ios::binary) << text; };

    // Commas and several lines, with the entries out of date order
    writeFile("date,entry\n2026-02-01,\"One, two\nthree\"\n2026-01-01,\"Earlier\"\n");
    {
        Journal journal(path);
        ASSERT_TRUE(journal.isOpen());
        ASSERT_EQ(journal.getCount(), 2);
        ASSERT_EQ(journal.getEntries()[0].body, "Earlier");
        ASSERT_EQ(journal.getEntries()[1].body, "One, two\nthree");
    }
    // What a spreadsheet may do: a byte order mark, Windows line endings, quotes only where needed,
    // doubled quotes, and no line ending at the end
    writeFile("\xEF\xBB\xBF" "date,entry\r\n2026-01-01,Plain text\r\n2026-01-02,\"Said \"\"hi\"\"\"");
    {
        Journal journal(path);
        ASSERT_TRUE(journal.isOpen());
        ASSERT_EQ(journal.getEntries()[0].body, "Plain text");
        ASSERT_EQ(journal.getEntries()[1].body, "Said \"hi\"");
        // A new row still starts on its own line
        ASSERT_TRUE(journal.add("2026-01-03", "Next"));
        Journal again(path);
        ASSERT_EQ(again.getCount(), 3);
        ASSERT_EQ(again.getEntries()[1].body, "Said \"hi\"");
        ASSERT_EQ(again.getEntries()[2].body, "Next");
    }
    // A file it cannot understand is reported and left exactly as it was
    for (const auto& [text, complaint] : std::vector<std::pair<std::string, std::string>>{
             {"date,entry\n2026-01-01,\"never closed\n", "never closed"},
             {"my shopping list\neggs\n", "Row 1"},
             {"date,entry\nyesterday,\"Bad date\"\n", "Row 2"},
             {"date,entry\n2026-01-01,a,b\n", "Row 2"},
         }) {
        writeFile(text);
        Journal journal(path);
        ASSERT_TRUE(!journal.isOpen());
        ASSERT_TRUE(journal.getError().find(complaint) != std::string::npos);
        ASSERT_TRUE(!journal.add("2026-01-03", "Should not be written"));
        std::ifstream in(path, std::ios::binary);
        std::string kept((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        ASSERT_EQ(kept, text);
    }
    // The game says so too, without opening the screen
    GameOptions options = savingTo(directory);
    options.journal_file = path;
    Gauntlet game(kSqlDir, options);
    ASSERT_TRUE(!game.handleKey('J'));
    ASSERT_TRUE(game.getView() == GameView::Room);

    // And the journal itself refuses double quotes, whatever calls it
    std::filesystem::remove(path);
    Journal fresh(path);
    ASSERT_TRUE(!fresh.add("2026-01-01", "Has a \" in it"));
    ASSERT_EQ(fresh.getCount(), 0);
    ASSERT_TRUE(!std::filesystem::exists(path));
    std::filesystem::remove_all(directory);
    return true;
}

// BDD-style test: the player cannot type double quotes in an entry, and is told why
bool testJournal_RefusesDoubleQuotes() {
    std::string saves = tempDirectory("journal_quotes");
    Gauntlet game(kSqlDir, savingTo(saves));
    game.handleKey('J');

    // WHEN the player starts writing, THEN the screen warns them
    game.handleKey('\r');
    const std::string advice = "Double quotes cannot be used: your text is stored inside quotes in a CSV file.";
    std::vector<std::string> screen = Hud::renderJournal(game);
    ASSERT_TRUE(std::find(screen.begin(), screen.end(), advice) != screen.end());

    // WHEN they type one, THEN it does not go in, and they are told why
    for (char key : std::string("say \"hi\" it's, fine")) {
        game.handleKey(key);
    }
    ASSERT_EQ(game.getJournalDraft(), "say hi it's, fine");
    ASSERT_TRUE(logContains(game, "Double quotes cannot be used in journal entries: your text is stored inside quotes in a CSV file."));
    game.handleKey('\r');
    game.handleKey('\r');
    ASSERT_EQ(game.getJournal()->getEntries()[0].body, "say hi it's, fine");

    // AND the help screen says so too
    game.handleKey('J');
    bool in_help = false;
    for (const std::string& line : Hud::renderHelp(game)) {
        in_help = in_help || line.find("cannot contain double quotes") != std::string::npos;
    }
    ASSERT_TRUE(in_help);
    std::filesystem::remove_all(saves);
    return true;
}

// BDD-style test: the journal stays in one file for the whole computer, and the player can move it
bool testJournal_BelongsToTheComputer() {
    std::string home = tempDirectory("journal_home");
    std::string saves_a = tempDirectory("journal_saves_a");
    std::string saves_b = tempDirectory("journal_saves_b");
    GameOptions a = savingTo(saves_a);
    a.home_directory = home;
    GameOptions b = savingTo(saves_b);
    b.home_directory = home;
    {
        Gauntlet first(kSqlDir, a);
        first.handleKey('J');
        writeJournalEntry(first, "Written in one copy");
    }
    // THEN it is ~/my-journal.csv, not beside the saves
    ASSERT_TRUE(std::filesystem::exists(home + "/my-journal.csv"));
    ASSERT_TRUE(!std::filesystem::exists(saves_a + "/my-journal.csv"));

    // WHEN another copy of the game saves somewhere else, THEN it finds the same journal, and shows where
    Gauntlet second(kSqlDir, b);
    second.handleKey('J');
    ASSERT_EQ(second.getJournal()->getCount(), 1);
    ASSERT_EQ(second.getJournal()->getEntries()[0].body, "Written in one copy");
    std::vector<std::string> screen = Hud::renderJournal(second);
    ASSERT_TRUE(std::find(screen.begin(), screen.end(), "Kept in " + home + "/my-journal.csv") != screen.end());

    // WHEN the player changes its name and path, THEN the prompt starts from where it is now
    ASSERT_TRUE(second.handleKey('F'));
    ASSERT_TRUE(second.isChoosingJournalFile());
    ASSERT_EQ(second.getJournalPathInput(), home + "/my-journal.csv");
    // AND Esc changes nothing, and keys are text while typing
    second.handleKey(27);
    ASSERT_TRUE(!second.isChoosingJournalFile());
    ASSERT_TRUE(std::filesystem::exists(home + "/my-journal.csv"));
    auto typePath = [&second](const std::string& path) {
        second.handleKey('F');
        for (size_t i = second.getJournalPathInput().size(); i > 0; --i) {
            second.handleKey(127);
        }
        for (char key : path) {
            second.handleKey(key);
        }
        second.handleKey('\r');
    };
    typePath("~/notes/daily/thoughts.csv");

    // THEN the file moves, with its entries, creating the folders, and the old one is gone
    const std::string moved = home + "/notes/daily/thoughts.csv";
    ASSERT_TRUE(std::filesystem::exists(moved));
    ASSERT_TRUE(!std::filesystem::exists(home + "/my-journal.csv"));
    ASSERT_EQ(second.getJournal()->getPath(), moved);
    ASSERT_EQ(second.getJournal()->getCount(), 1);
    ASSERT_TRUE(logContains(second, "Your journal is now at " + moved + "."));

    // AND new entries go there, and every copy of the game finds it next time
    writeJournalEntry(second, "After the move");
    {
        Gauntlet third(kSqlDir, a);
        third.handleKey('J');
        ASSERT_EQ(third.getJournal()->getPath(), moved);
        ASSERT_EQ(third.getJournal()->getCount(), 2);
    }

    // AND a name alone goes in the home directory
    typePath("renamed.csv");
    ASSERT_EQ(second.getJournal()->getPath(), home + "/renamed.csv");
    ASSERT_TRUE(!std::filesystem::exists(moved));

    // AND it will not replace a file that is already there, or become a folder
    std::ofstream(home + "/taken.csv") << "something else";
    typePath("taken.csv");
    ASSERT_EQ(second.getJournal()->getPath(), home + "/renamed.csv");
    ASSERT_TRUE(std::filesystem::exists(home + "/renamed.csv"));
    {
        std::ifstream in(home + "/taken.csv");
        std::string kept((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        ASSERT_EQ(kept, "something else");
    }
    typePath(saves_a + "/");
    ASSERT_EQ(second.getJournal()->getPath(), home + "/renamed.csv");
    typePath(saves_a);
    ASSERT_EQ(second.getJournal()->getPath(), home + "/renamed.csv");

    // AND before anything is written, moving just changes where it will go
    std::string empty_home = tempDirectory("journal_empty_home");
    Gauntlet fresh(kSqlDir, savingTo(empty_home));
    fresh.handleKey('J');
    fresh.handleKey('F');
    for (size_t i = fresh.getJournalPathInput().size(); i > 0; --i) {
        fresh.handleKey(127);
    }
    for (char key : std::string("elsewhere.csv")) {
        fresh.handleKey(key);
    }
    fresh.handleKey('\r');
    ASSERT_EQ(fresh.getJournal()->getPath(), empty_home + "/elsewhere.csv");
    ASSERT_TRUE(!std::filesystem::exists(empty_home + "/elsewhere.csv"));
    writeJournalEntry(fresh, "First");
    ASSERT_TRUE(std::filesystem::exists(empty_home + "/elsewhere.csv"));

    // AND config.txt can decide instead, in which case the game does not move it
    GameOptions configured = savingTo(saves_a);
    configured.home_directory = home;
    configured.journal_file = "~/from-config.csv";
    Gauntlet set(kSqlDir, configured);
    set.handleKey('J');
    ASSERT_EQ(set.getJournal()->getPath(), home + "/from-config.csv");
    ASSERT_TRUE(!set.handleKey('F'));
    ASSERT_TRUE(!set.isChoosingJournalFile());

    // AND the real default is my-journal.csv in the real home directory
    ASSERT_TRUE(!Journal::homeDirectory().empty());
    ASSERT_EQ(std::string(Journal::kDefaultFileName), "my-journal.csv");
    ASSERT_EQ(Journal::resolvePath("~/a.csv", "/h"), "/h/a.csv");
    ASSERT_EQ(Journal::resolvePath("b.csv", "/h"), "/h/b.csv");
    ASSERT_EQ(Journal::resolvePath("/x/c.csv", "/h"), "/x/c.csv");
    for (const std::string& directory : {home, saves_a, saves_b, empty_home}) {
        std::filesystem::remove_all(directory);
    }
    return true;
}

// BDD-style test: exporting writes every entry to a text file by date, and printing asks first
bool testJournal_ExportsAndPrints() {
    std::string saves = tempDirectory("journal_export");
    long long now = localNoon(2026, 12, 6);
    Gauntlet game(kSqlDir, savingTo(saves));
    game.setWallClock([&now]() { return now; });
    std::vector<std::string> printed;
    std::string problem;
    game.setPrinter([&](const std::string& file) {
        printed.push_back(file);
        return problem;
    });
    const std::string path = saves + "/quantapie_journal_2026-12-06.txt";

    // GIVEN an empty journal, THEN there is nothing to export or print, and no file appears
    game.handleKey('J');
    ASSERT_TRUE(!game.handleKey('X'));
    ASSERT_TRUE(!game.handleKey('P'));
    ASSERT_TRUE(!std::filesystem::exists(path));
    ASSERT_TRUE(printed.empty());

    // WHEN entries across two days are exported from the journal screen
    writeJournalEntry(game, "First thing.\nA second line.");
    writeJournalEntry(game, "Same day, later.");
    now = localNoon(2026, 12, 7);
    writeJournalEntry(game, "The next day.");
    now = localNoon(2026, 12, 6);
    ASSERT_TRUE(game.handleKey('X'));
    // THEN they are all in the file, grouped by date, and the screen says where
    std::ifstream in(path);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ASSERT_EQ(text, "Quanta_Pie journal, exported 2026-12-06: 3 entries\n"
                    "\n2026-12-06\n----------\nFirst thing.\nA second line.\n"
                    "\nSame day, later.\n"
                    "\n2026-12-07\n----------\nThe next day.\n");
    ASSERT_TRUE(logContains(game, "Exported 3 entries to " + path + "."));
    ASSERT_TRUE(printed.empty());

    // WHEN P is pressed once, THEN nothing prints until it is pressed again
    ASSERT_TRUE(game.handleKey('P'));
    ASSERT_TRUE(printed.empty());
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Print all 3 entries? Press 'P' again to print; anything else cancels.");
    // AND anything else cancels
    ASSERT_TRUE(game.execute(Command::MoveWest));
    ASSERT_TRUE(logContains(game, "Printing cancelled."));
    ASSERT_TRUE(game.handleKey('P'));
    ASSERT_TRUE(printed.empty());
    ASSERT_TRUE(game.handleKey('P'));
    ASSERT_EQ(printed.size(), 1u);
    ASSERT_EQ(printed[0], path);
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Sent 3 entries to the printer.");

    // WHEN the printer fails, THEN the player is told, and the file is still there
    problem = "This computer has no print command (lp or lpr). Is printing set up?";
    game.handleKey('P');
    ASSERT_TRUE(!game.handleKey('P'));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Could not print: " + problem + " Your entries are in " + path + ".");
    ASSERT_TRUE(std::filesystem::exists(path));

    // AND while writing, those keys are only letters
    game.handleKey('\r');
    game.handleKey('X');
    game.handleKey('P');
    game.handleKey('P');
    ASSERT_EQ(game.getJournalDraft(), "XPP");
    ASSERT_EQ(printed.size(), 2u);
    game.handleKey(27);

    // AND on the board they do nothing, and an export that cannot be written is reported
    game.handleKey('J');
    ASSERT_TRUE(!game.handleKey('X'));
    ASSERT_TRUE(!game.handleKey('P'));
    ASSERT_EQ(printed.size(), 2u);
    std::ofstream(saves + "/a_file") << "not a directory";
    GameOptions unwritable = savingTo(saves + "/a_file");
    unwritable.home_directory = saves;
    Gauntlet stuck(kSqlDir, unwritable);
    stuck.handleKey('J');
    ASSERT_TRUE(!stuck.handleKey('X'));
    ASSERT_TRUE(game.getView() == GameView::Room);
    GameEvent event;
    bool reported = false;
    while (stuck.pollEvent(event)) {
        reported = reported || event.type == GameEventType::JournalFailed;
    }
    ASSERT_TRUE(reported);
    std::filesystem::remove_all(saves);
    return true;
}

// BDD-style test: the keys while writing are text, and writing can be cancelled
bool testJournal_Writing() {
    std::string saves = tempDirectory("journal_writing");
    Gauntlet game(kSqlDir, savingTo(saves));
    game.handleKey('J');

    // WHEN Enter starts an entry, THEN game keys are just letters, including J and Q
    game.handleKey('\r');
    ASSERT_TRUE(game.isWritingJournal());
    for (char key : std::string("JQSwx")) {
        game.handleKey(key);
    }
    ASSERT_EQ(game.getJournalDraft(), "JQSwx");
    ASSERT_TRUE(!game.isQuitRequested());
    ASSERT_TRUE(game.getView() == GameView::Journal);
    ASSERT_EQ(game.getPlayer().getHealth(), 100);

    // AND backspace edits, and the screen shows the draft
    game.handleKey(127);
    ASSERT_EQ(game.getJournalDraft(), "JQSw");
    bool shown = false;
    for (const std::string& line : Hud::renderJournal(game)) {
        shown = shown || line == "  JQSw_";
    }
    ASSERT_TRUE(shown);

    // AND Esc throws it away, saving nothing
    game.handleKey(27);
    ASSERT_TRUE(!game.isWritingJournal());
    ASSERT_EQ(game.getJournal()->getCount(), 0);

    // AND an empty entry is not an entry
    game.handleKey('\r');
    game.handleKey(' ');
    game.handleKey('\r');
    game.handleKey('\r');
    ASSERT_TRUE(!game.isWritingJournal());
    ASSERT_EQ(game.getJournal()->getCount(), 0);

    // AND outside writing, moves pick a box to read in full, without moving the player
    writeJournalEntry(game, "A long first entry that goes on far past what any of the little boxes on the screen could possibly hold at once, here.");
    ASSERT_EQ(game.getJournalSelection(), 1);
    Position at = game.getPlayer().getPosition();
    ASSERT_TRUE(game.execute(Command::MoveWest));
    ASSERT_EQ(game.getJournalSelection(), 0);
    ASSERT_TRUE(game.getPlayer().getPosition() == at);
    std::vector<std::string> screen = Hud::renderJournal(game);
    bool full_text = false;
    for (const std::string& line : screen) {
        full_text = full_text || line.find("A long first entry") == 2;
    }
    ASSERT_TRUE(full_text);
    ASSERT_TRUE(screen[2].find("...") == std::string::npos); // It fits this large a box

    // AND Q still quits when not writing
    ASSERT_TRUE(game.handleKey('Q'));
    ASSERT_TRUE(game.isQuitRequested());
    std::filesystem::remove_all(saves);
    return true;
}

// BDD-style test: the journal works from inside an obstacle and out of lives, and extra lives behave
bool testJournal_FromAnywhere() {
    auto tables = customWorldTables();
    tables["gauntlet_obstacle_boards.csv"] = "room_id,sequence,row,tiles\n1,1,0,###\n1,1,1,#.#\n1,1,2,#.#\n";
    std::string directory = writeWorld("journal", tables);
    std::string saves = tempDirectory("journal_anywhere");
    GameOptions swift = savingTo(saves);
    swift.background = Background::Swift;
    const long long minute = 60 * 1000;
    long long now = localNoon(2026, 12, 6);
    Gauntlet game(directory, swift);
    game.setWallClock([&now]() { return now; });

    // GIVEN a player inside an obstacle, partway through
    ASSERT_TRUE(walkTo(game, {3, 1}));
    ASSERT_TRUE(press(game, Command::EnterObstacle));
    ASSERT_TRUE(lineUpWands(game, ObstacleBoard::kReframingWand));
    std::string board_state = game.getBoard()->describeState();

    // WHEN they open the journal and write, THEN they come back to the board just as it was
    ASSERT_TRUE(game.handleKey('J'));
    ASSERT_TRUE(game.getView() == GameView::Journal);
    ASSERT_EQ(Hud::renderScreen(game)[0], "Journal: 0 entries, 2 boxes");
    writeJournalEntry(game, "Inside it, I noticed something.");
    ASSERT_TRUE(game.handleKey('J'));
    ASSERT_TRUE(game.getState() == GameState::InObstacle);
    ASSERT_EQ(game.getBoard()->describeState(), board_state);
    ASSERT_EQ(game.getJournal()->getCount(), 1);
    ASSERT_TRUE(game.handleKey('E')); // Step back out

    // GIVEN no lives left
    for (int life = 0; life < 5; ++life) {
        ASSERT_TRUE(walkUntilCollapse(game));
    }
    ASSERT_TRUE(game.getState() == GameState::OutOfLives);

    // WHEN the journal fills a screen, THEN its life gets the player going again
    ASSERT_TRUE(game.handleKey('J'));
    writeJournalEntry(game, "A second one.");
    ASSERT_EQ(game.getLives(), 1);
    ASSERT_TRUE(game.handleKey('J'));
    ASSERT_TRUE(game.getState() == GameState::Playing);

    // WHEN lives go above the usual five, THEN the timer stays off until they drop below five
    now += 5 * 60 * minute;
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_EQ(game.getLives(), 5);
    ASSERT_TRUE(game.handleKey('J'));
    writeJournalEntry(game, "Third.");
    writeJournalEntry(game, "Fourth.");
    ASSERT_TRUE(game.handleKey('J'));
    ASSERT_EQ(game.getLives(), 6);
    ASSERT_EQ(Hud::renderStatus(game)[9], "Lives 6/5");
    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_EQ(game.getLives(), 5);
    ASSERT_EQ(Hud::renderStatus(game)[9], "Lives 5/5"); // Nothing is counting down yet
    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_EQ(game.getLives(), 4);
    ASSERT_EQ(Hud::renderStatus(game)[9], "Lives 4/5, next in 30:00");

    // AND extra lives survive a save
    ASSERT_TRUE(game.handleKey('J'));
    for (int entry = 5; entry <= 8; ++entry) {
        writeJournalEntry(game, "More");
    }
    ASSERT_EQ(game.getLives(), 5);
    writeJournalEntry(game, "Not yet another life");
    ASSERT_EQ(game.getLives(), 5);
    ASSERT_TRUE(game.handleKey('J'));
    std::stringstream saved;
    ASSERT_TRUE(game.save(saved));
    Gauntlet reloaded(directory, swift);
    reloaded.setWallClock([&now]() { return now; });
    ASSERT_TRUE(reloaded.load(saved));
    ASSERT_EQ(reloaded.getLives(), 5);

    // AND on hardcore the journal still works, with no lives to gain
    std::string hardcore_saves = tempDirectory("journal_hardcore");
    GameOptions hardcore = savingTo(hardcore_saves);
    hardcore.hardcore = true;
    Gauntlet strict(directory, hardcore);
    ASSERT_TRUE(strict.handleKey('J'));
    writeJournalEntry(strict, "One");
    writeJournalEntry(strict, "Two");
    ASSERT_EQ(strict.getLives(), Gauntlet::kMaxLives);
    ASSERT_TRUE(logContains(strict, "Your journal grows to 4 boxes. Hardcore runs do not use lives."));
    std::filesystem::remove_all(directory);
    std::filesystem::remove_all(saves);
    std::filesystem::remove_all(hardcore_saves);
    return true;
}

// BDD-style test: every five minutes, progress is saved where a crash cannot hurt it
bool testAutosave_SavesEveryFiveMinutes() {
    const long long minute = 60 * 1000;
    std::string saves = tempDirectory("autosave");
    long long now = 1000000;
    Gauntlet game(kSqlDir, savingTo(saves));
    game.setClock([&now]() { return now; });
    const std::string path = saves + "/quantapie_autosave.sav";
    auto read = [&path]() {
        std::ifstream in(path);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    ASSERT_TRUE(!game.hasAutosave());

    // WHEN less than five minutes have passed, THEN nothing is written
    now += 5 * minute - 1;
    ASSERT_TRUE(!game.tick());
    ASSERT_TRUE(!std::filesystem::exists(path));

    // WHEN five minutes have passed, THEN it saves, says so, and starts counting again
    now += 1;
    ASSERT_TRUE(press(game, Command::MoveNorthWest));
    ASSERT_TRUE(game.tick());
    ASSERT_TRUE(std::filesystem::exists(path));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Autosaved.");
    ASSERT_TRUE(!game.tick());
    now += 4 * minute;
    ASSERT_TRUE(!game.tick());
    Position saved_at = game.getPlayer().getPosition();

    // AND the save slots are left alone
    for (int slot = 1; slot <= Gauntlet::kSaveSlots; ++slot) {
        ASSERT_TRUE(!std::filesystem::exists(game.slotPath(slot)));
    }
    ASSERT_EQ(game.getCurrentSlot(), 0);

    // WHEN the game stops without warning, THEN a new session carries on from there
    {
        Gauntlet after_crash(kSqlDir, savingTo(saves));
        ASSERT_TRUE(after_crash.hasAutosave());
        ASSERT_TRUE(after_crash.loadAutosave());
        ASSERT_TRUE(after_crash.getPlayer().getPosition() == saved_at);
        ASSERT_EQ(after_crash.getMessageLog().getMessages().back(), "Autosave loaded. You are in Room 1: Hall of Echoes I.");
    }

    // AND during play, L then A loads it, offered only because it is there
    ASSERT_TRUE(press(game, Command::MoveSouthEast));
    ASSERT_TRUE(press(game, Command::Load));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Load which slot? Press 1-3, or A for the autosave (any other key cancels).");
    ASSERT_TRUE(game.handleKey('A'));
    ASSERT_TRUE(game.getPlayer().getPosition() == saved_at);

    // WHEN the save fails, THEN the player is told once, the last good one survives, and it recovers
    std::string good = read();
    std::filesystem::create_directories(path + ".tmp"); // Something in the way of writing
    std::ofstream(path + ".tmp/blocker") << "x";
    now += 5 * minute;
    ASSERT_TRUE(press(game, Command::MoveSouthEast));
    ASSERT_TRUE(game.tick());
    ASSERT_TRUE(logContains(game, "Could not autosave to " + path + ". Save by hand if you can."));
    ASSERT_EQ(read(), good);
    now += 5 * minute;
    ASSERT_TRUE(!game.tick());
    std::filesystem::remove_all(path + ".tmp");
    now += 5 * minute;
    ASSERT_TRUE(game.tick());
    ASSERT_TRUE(read() != good);

    // AND what a crash mid-save would leave behind does no harm
    std::ofstream(path + ".tmp") << "half a save";
    good = read();
    Gauntlet fresh(kSqlDir, savingTo(saves));
    ASSERT_TRUE(fresh.loadAutosave());
    ASSERT_TRUE(game.saveToFile(path));
    ASSERT_TRUE(!std::filesystem::exists(path + ".tmp"));

    // AND a damaged autosave is refused, without harm
    std::ofstream(path) << "QUANTAPIE_GAUNTLET 8\nrooms";
    Position here = fresh.getPlayer().getPosition();
    ASSERT_TRUE(!fresh.loadAutosave());
    ASSERT_EQ(fresh.getMessageLog().getMessages().back(), "The autosave could not be loaded.");
    ASSERT_TRUE(fresh.getPlayer().getPosition() == here);

    // AND save slots are written just as safely
    ASSERT_TRUE(game.saveToSlot(1));
    std::string slot_text;
    {
        std::ifstream in(game.slotPath(1));
        slot_text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    std::filesystem::create_directories(game.slotPath(1) + ".tmp");
    std::ofstream(game.slotPath(1) + ".tmp/blocker") << "x";
    ASSERT_TRUE(press(game, Command::MoveNorthWest));
    ASSERT_TRUE(!game.saveToSlot(1));
    {
        std::ifstream in(game.slotPath(1));
        std::string kept((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        ASSERT_EQ(kept, slot_text);
    }
    std::filesystem::remove_all(saves);
    return true;
}

// BDD-style test: an autosave never starts a run over, or keeps one that has ended
bool testAutosave_EndsWithTheRun() {
    const long long minute = 60 * 1000;
    std::string directory = writeWorld("autosave_end", customWorldTables());
    std::string saves = tempDirectory("autosave_end");
    GameOptions options = savingTo(saves);
    options.background = Background::Swift;
    options.hardcore = true;
    long long now = 1000000;
    Gauntlet game(directory, options);
    game.setClock([&now]() { return now; });
    now += 6 * minute;
    ASSERT_TRUE(game.tick());
    ASSERT_TRUE(game.hasAutosave());

    // WHEN a hardcore run ends, THEN its autosave goes with it
    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_TRUE(game.getState() == GameState::Defeated);
    ASSERT_TRUE(!game.hasAutosave());
    // AND a finished run writes no more
    now += 6 * minute;
    game.tick();
    ASSERT_TRUE(!game.hasAutosave());

    // AND finishing every room clears it too
    options.hardcore = false;
    options.background = Background::Balanced;
    Gauntlet winner(directory, options);
    winner.setClock([&now]() { return now; });
    now += 6 * minute;
    ASSERT_TRUE(winner.tick());
    ASSERT_TRUE(winner.hasAutosave());
    while (winner.getState() != GameState::Completed) {
        ASSERT_TRUE(clearCurrentRoom(winner));
    }
    ASSERT_TRUE(!winner.hasAutosave());
    std::filesystem::remove_all(directory);
    std::filesystem::remove_all(saves);
    return true;
}

// BDD-style test: autosaving keeps an unfinished entry safe without touching the journal itself
bool testAutosave_LeavesTheJournalAlone() {
    const long long minute = 60 * 1000;
    std::string saves = tempDirectory("autosave_journal");
    const std::string journal_path = saves + "/my-journal.csv";
    const std::string draft_path = saves + "/.quantapie-journal-draft";
    long long now = 1000000;
    {
        Gauntlet game(kSqlDir, savingTo(saves));
        game.setClock([&now]() { return now; });

        // GIVEN no journal, WHEN the game autosaves, THEN none is created, even from the journal screen
        now += 6 * minute;
        ASSERT_TRUE(game.tick());
        game.handleKey('J');
        now += 6 * minute;
        ASSERT_TRUE(game.tick());
        ASSERT_TRUE(!std::filesystem::exists(journal_path));
        ASSERT_TRUE(!std::filesystem::exists(draft_path));

        // AND an unfinished entry is kept apart, still with no journal created
        game.handleKey('\r');
        for (char key : std::string("Unfinished thought")) {
            game.handleKey(key);
        }
        now += 6 * minute;
        ASSERT_TRUE(game.tick());
        ASSERT_TRUE(std::filesystem::exists(draft_path));
        ASSERT_TRUE(!std::filesystem::exists(journal_path));
        ASSERT_EQ(game.getJournal()->getCount(), 0);
        // The game stops here, without warning
    }

    // WHEN the player opens the journal next time, THEN they can carry on from there
    std::string existing;
    {
        Gauntlet game(kSqlDir, savingTo(saves));
        game.setClock([&now]() { return now; });
        ASSERT_TRUE(game.handleKey('J'));
        ASSERT_TRUE(game.isWritingJournal());
        ASSERT_EQ(game.getJournalDraft(), "Unfinished thought");
        ASSERT_TRUE(logContains(game, "Recovered an unfinished entry. Carry on writing, or Esc to discard it."));
        for (char key : std::string(", finished")) {
            game.handleKey(key);
        }
        game.handleKey('\r');
        game.handleKey('\r');
        // THEN once saved, it is in the journal, once, and the recovery file is gone
        ASSERT_EQ(game.getJournal()->getCount(), 1);
        ASSERT_EQ(game.getJournal()->getEntries()[0].body, "Unfinished thought, finished");
        ASSERT_TRUE(!std::filesystem::exists(draft_path));

        // GIVEN a journal now exists, WHEN the game autosaves, THEN it is exactly as it was
        std::ifstream in(journal_path, std::ios::binary);
        existing.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        auto stamp = std::filesystem::last_write_time(journal_path);
        now += 6 * minute;
        ASSERT_TRUE(game.tick());
        game.handleKey('\r');
        for (char key : std::string("Another one")) {
            game.handleKey(key);
        }
        now += 6 * minute;
        ASSERT_TRUE(game.tick());
        ASSERT_TRUE(game.autosave());
        ASSERT_TRUE(std::filesystem::last_write_time(journal_path) == stamp);
        std::ifstream again(journal_path, std::ios::binary);
        std::string after((std::istreambuf_iterator<char>(again)), std::istreambuf_iterator<char>());
        ASSERT_EQ(after, existing);

        // AND throwing an entry away throws away its recovery file too
        ASSERT_TRUE(std::filesystem::exists(draft_path));
        game.handleKey(27);
        ASSERT_TRUE(!std::filesystem::exists(draft_path));
        // AND the next start offers nothing
    }
    Gauntlet last(kSqlDir, savingTo(saves));
    ASSERT_TRUE(last.handleKey('J'));
    ASSERT_TRUE(!last.isWritingJournal());
    ASSERT_EQ(last.getJournal()->getCount(), 1);
    std::filesystem::remove_all(saves);
    return true;
}

// BDD-style test: the I key offers questions to write about, from journal_prompts.csv
bool testJournal_IdeaQuestions() {
    WorldData data = WorldData::loadFromDirectory(kSqlDir);
    ASSERT_EQ(data.journal_prompts.size(), 7u);
    ASSERT_EQ(data.journal_prompts[0], "Describe a recent event that triggered strong emotions or stress.");
    ASSERT_EQ(data.journal_prompts[3], "What is a more balanced way to view a negative thought?");
    ASSERT_EQ(data.journal_prompts[6], "What aspects of your behavior would you like to work on this week?");

    std::string saves = tempDirectory("journal_ideas");
    Gauntlet game(kSqlDir, savingTo(saves));

    // WHEN I is pressed outside the journal, THEN nothing happens
    ASSERT_TRUE(!game.handleKey('I'));
    ASSERT_EQ(game.getJournalPrompt(), "");
    ASSERT_TRUE(game.handleKey('J'));
    ASSERT_EQ(game.getJournalPrompt(), "");

    // WHEN it is pressed in the journal, THEN a question shows, and each press steps through them all
    std::set<std::string> asked;
    for (int press_count = 0; press_count < 7; ++press_count) {
        ASSERT_TRUE(game.handleKey('I'));
        asked.insert(game.getJournalPrompt());
        std::vector<std::string> screen = Hud::renderJournal(game);
        ASSERT_TRUE(std::find(screen.begin(), screen.end(), "Idea: " + game.getJournalPrompt()) != screen.end());
    }
    ASSERT_EQ(asked.size(), 7u);

    // AND it stays in view while writing, and I is just a letter there
    std::string question = game.getJournalPrompt();
    game.handleKey('\r');
    game.handleKey('I');
    ASSERT_EQ(game.getJournalDraft(), "I");
    ASSERT_EQ(game.getJournalPrompt(), question);
    std::vector<std::string> writing = Hud::renderJournal(game);
    ASSERT_TRUE(std::find(writing.begin(), writing.end(), "Idea: " + question) != writing.end());

    // AND once saved, it is gone, and only the player's own words were stored
    game.handleKey('\r');
    game.handleKey('\r');
    ASSERT_EQ(game.getJournal()->getEntries()[0].body, "I");
    ASSERT_EQ(game.getJournalPrompt(), "");

    // AND a custom list in journal_prompts.csv is used, in its own order
    auto tables = customWorldTables();
    std::string directory = writeWorld("journal_prompts", tables);
    std::string other_saves = tempDirectory("journal_prompts");
    Gauntlet custom(directory, savingTo(other_saves));
    custom.handleKey('J');
    custom.handleKey('I');
    ASSERT_EQ(custom.getJournalPrompt(), "First question?");
    custom.handleKey('I');
    ASSERT_EQ(custom.getJournalPrompt(), "Second question?");
    std::filesystem::remove_all(directory);
    std::filesystem::remove_all(saves);
    std::filesystem::remove_all(other_saves);
    return true;
}

// BDD-style test: at 0 health the player collapses back to the room's entry, and the ending shows it
bool testGauntlet_CollapseAndRisingAgainEnding() {
    std::string directory = writeWorld("collapse", customWorldTables());
    GameOptions swift;
    swift.background = Background::Swift;
    Gauntlet game(directory, swift);
    ASSERT_TRUE(clearCurrentRoom(game)); // Earns some score to lose

    int score = game.getPlayer().getScore();
    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_EQ(game.getStats().getCollapses(), 1);
    ASSERT_EQ(game.getPlayer().getHealth(), 80);
    ASSERT_TRUE(game.getPlayer().getPosition() == game.getCurrentLayout().entry);
    ASSERT_EQ(game.getPlayer().getScore(), std::max(0, score - Gauntlet::kCollapseScorePenalty));
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_TRUE(drainEventsContain(game, GameEventType::Collapsed));

    while (game.getState() != GameState::Completed) {
        ASSERT_TRUE(clearCurrentRoom(game));
    }
    ASSERT_TRUE(game.getEnding() == Ending::RisingAgain);
    ASSERT_TRUE(!game.getStats().hasAchievement(Achievement::Unbroken));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "You have cleared all 3 rooms. Ending: Rising Again. "
              "You fell 1 time and got back up every time. That is what resilience means.");

    // A new run can begin once this one is over
    ASSERT_TRUE(press(game, Command::NewGame));
    ASSERT_EQ(game.getCurrentRoomNumber(), 1);
    ASSERT_EQ(game.getStats().getCollapses(), 0);
    ASSERT_TRUE(!press(game, Command::NewGame)); // Not in the middle of a run
    std::filesystem::remove_all(directory);
    return true;
}

// BDD-style test: on hardcore, collapsing ends the run and deletes its save
bool testGauntlet_HardcorePermadeath() {
    std::string world = writeWorld("hardcore", customWorldTables());
    std::string saves = tempDirectory("hardcore");
    GameOptions options = savingTo(saves);
    options.hardcore = true;
    Gauntlet game(world, options);

    // The first save picks a slot; later saves go to the same slot without asking
    ASSERT_TRUE(press(game, Command::Save));
    ASSERT_TRUE(game.handleKey('3'));
    ASSERT_TRUE(press(game, Command::MoveWest));
    ASSERT_TRUE(press(game, Command::Save));
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_TRUE(std::filesystem::exists(game.slotPath(3)));
    ASSERT_TRUE(!press(game, Command::Load));
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Hardcore runs cannot be reloaded.");

    ASSERT_TRUE(walkUntilCollapse(game));
    ASSERT_TRUE(game.getState() == GameState::Defeated);
    ASSERT_TRUE(game.getEnding() == Ending::Rest);
    ASSERT_TRUE(!std::filesystem::exists(game.slotPath(3)));
    ASSERT_TRUE(!press(game, Command::MoveNorth));
    ASSERT_TRUE(!press(game, Command::Save));
    ASSERT_EQ(game.getObjective(), "The run is over. Press 'N' to begin a new one.");

    ASSERT_TRUE(press(game, Command::NewGame));
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_EQ(game.getPlayer().getHealth(), 100);
    ASSERT_TRUE(game.getOptions().hardcore);
    std::filesystem::remove_all(world);
    std::filesystem::remove_all(saves);
    return true;
}

// BDD-style test: three save slots are independent, and a slot prompt can be cancelled
bool testGauntlet_SaveSlots() {
    std::string saves = tempDirectory("slots");
    Gauntlet game(kSqlDir, savingTo(saves));
    ASSERT_TRUE(clearCurrentRoom(game));
    ASSERT_TRUE(press(game, Command::Save));
    ASSERT_TRUE(game.handleKey('1'));
    ASSERT_TRUE(clearCurrentRoom(game));
    ASSERT_TRUE(press(game, Command::Save));
    ASSERT_TRUE(game.handleKey('3'));

    ASSERT_TRUE(press(game, Command::Save));
    ASSERT_TRUE(!game.handleKey('x')); // Cancels
    ASSERT_TRUE(game.getState() == GameState::Playing);
    ASSERT_TRUE(!std::filesystem::exists(game.slotPath(2)));

    ASSERT_TRUE(press(game, Command::Load));
    ASSERT_TRUE(game.handleKey('1'));
    ASSERT_EQ(game.getCurrentRoomNumber(), 2);
    ASSERT_TRUE(press(game, Command::Load));
    ASSERT_TRUE(game.handleKey('3'));
    ASSERT_EQ(game.getCurrentRoomNumber(), 3);
    ASSERT_EQ(game.getMessageLog().getMessages().back(), "Slot 3 loaded. You are in Room 3: Hall of Echoes III.");
    std::filesystem::remove_all(saves);
    return true;
}

// Test case: the speedrun timer counts play time, stops while paused, and is saved
bool testGauntlet_SpeedrunTimer() {
    Gauntlet game(kSqlDir);
    long long now = 1000;
    game.setClock([&now]() { return now; });
    now += 1500;
    ASSERT_TRUE(press(game, Command::Wait));
    ASSERT_EQ(game.getElapsedMilliseconds(), 1500);
    ASSERT_TRUE(press(game, Command::Pause));
    now += 60000; // Paused: does not count
    ASSERT_EQ(game.getElapsedMilliseconds(), 1500);
    ASSERT_TRUE(press(game, Command::Pause));
    now += 500;
    ASSERT_EQ(game.getElapsedMilliseconds(), 2000);
    ASSERT_EQ(Hud::formatTime(game.getElapsedMilliseconds()), "0:02");
    ASSERT_EQ(Hud::formatTime(3723000), "1:02:03");

    std::stringstream saved;
    ASSERT_TRUE(game.save(saved));
    Gauntlet other(kSqlDir);
    other.setClock([&now]() { return now; });
    ASSERT_TRUE(other.load(saved));
    ASSERT_EQ(other.getElapsedMilliseconds(), 2000);
    return true;
}

// Test case: the bestiary fills in as obstacle types are met
bool testGauntlet_BestiaryFillsIn() {
    Gauntlet game(kSqlDir);
    ASSERT_TRUE(game.getStats().hasSeen(1));
    ASSERT_TRUE(!game.getStats().hasSeen(2));
    ASSERT_TRUE(press(game, Command::ShowBestiary));
    ASSERT_TRUE(game.getView() == GameView::Bestiary);
    std::vector<std::string> lines = Hud::renderScreen(game);
    ASSERT_EQ(lines[1], "  1  ? Self-Doubt  needs 1 EI, strikes for 2, cleared 0");
    ASSERT_EQ(lines[2], "       A fog of 'I can't do this' hangs across the doorway.");
    ASSERT_EQ(lines[3], "  2  ? ???  (not met yet)");
    ASSERT_TRUE(press(game, Command::ShowBestiary));

    ASSERT_TRUE(clearCurrentRoom(game));
    ASSERT_TRUE(clearCurrentRoom(game));
    ASSERT_TRUE(game.getStats().hasSeen(2)); // Room 3 holds an Impulsive Anger
    ASSERT_EQ(Hud::renderBestiary(game)[3], "  2  ! Impulsive Anger  needs 2 EI, strikes for 4, cleared 0");
    return true;
}

// Test case: tutorial tips appear once each, and not at all when turned off
bool testGauntlet_TutorialTips() {
    Gauntlet game(kSqlDir);
    ASSERT_TRUE(press(game, Command::MoveNorthWest));
    ASSERT_TRUE(press(game, Command::MoveSouthEast));
    int tips = 0;
    GameEvent event;
    while (game.pollEvent(event)) {
        tips += event.type == GameEventType::Tip ? 1 : 0;
    }
    ASSERT_EQ(tips, 1);

    GameOptions quiet;
    quiet.tutorial = false;
    Gauntlet silent(kSqlDir, quiet);
    ASSERT_TRUE(press(silent, Command::MoveNorth)); // A hazard, and the first move
    ASSERT_TRUE(!drainEventsContain(silent, GameEventType::Tip));
    return true;
}

// Test case: the quit key asks the frontend to stop
bool testGauntlet_Quit() {
    Gauntlet game(kSqlDir);
    ASSERT_TRUE(!game.isQuitRequested());
    ASSERT_TRUE(game.handleKey('Q'));
    ASSERT_TRUE(game.isQuitRequested());
    ASSERT_TRUE(!game.handleKey('?')); // Unbound keys do nothing
    return true;
}

// Function to register all gauntlet tests with the runner
void registerGauntletTests(TestRunner& runner) {
    runner.addTest("testKeyBindings_DefaultsRebindAndLoad", testKeyBindings_DefaultsRebindAndLoad);
    runner.addTest("testGauntlet_StartsInFirstRoom", testGauntlet_StartsInFirstRoom);
    runner.addTest("testGauntlet_DiagonalMovementAndWalls", testGauntlet_DiagonalMovementAndWalls);
    runner.addTest("testGauntlet_CollectsEquipmentFromSpawnPoints", testGauntlet_CollectsEquipmentFromSpawnPoints);
    runner.addTest("testGauntlet_ObstacleRules", testGauntlet_ObstacleRules);
    runner.addTest("testGauntlet_ObstaclesClearInOrderAndRefillSpawns", testGauntlet_ObstaclesClearInOrderAndRefillSpawns);
    runner.addTest("testGauntlet_LookWithoutMoving", testGauntlet_LookWithoutMoving);
    runner.addTest("testGauntlet_WaitAndPause", testGauntlet_WaitAndPause);
    runner.addTest("testGauntlet_BacktrackKeepsWorldState", testGauntlet_BacktrackKeepsWorldState);
    runner.addTest("testGauntlet_PlayThroughAllHundredRoomsWithKeys", testGauntlet_PlayThroughAllHundredRoomsWithKeys);
    runner.addTest("testGauntlet_EveryBackgroundFinishesUsingLives", testGauntlet_EveryBackgroundFinishesUsingLives);
    runner.addTest("testGauntlet_WanderingPlayerFinishesEveryRoom", testGauntlet_WanderingPlayerFinishesEveryRoom);
    runner.addTest("testGauntlet_RestartsShortenTheNearestFirstRoute", testGauntlet_RestartsShortenTheNearestFirstRoute);
    runner.addTest("testGauntlet_SaveAndLoadRoundTrip", testGauntlet_SaveAndLoadRoundTrip);
    runner.addTest("testGauntlet_LoadRejectsBadData", testGauntlet_LoadRejectsBadData);
    runner.addTest("testGauntlet_EventQueueAndMessageLog", testGauntlet_EventQueueAndMessageLog);
    runner.addTest("testHud_RenderRoom", testHud_RenderRoom);
    runner.addTest("testHud_StatusMiniMapAndScreen", testHud_StatusMiniMapAndScreen);
    runner.addTest("testHud_ViewsAndRebindingInHelp", testHud_ViewsAndRebindingInHelp);
    runner.addTest("testGauntlet_PlaysCustomWorldFromData", testGauntlet_PlaysCustomWorldFromData);
    runner.addTest("testGauntlet_IrregularRoomsAndExitsOnAnyWall", testGauntlet_IrregularRoomsAndExitsOnAnyWall);
    runner.addTest("testGauntlet_EveryMoveCostsHealth", testGauntlet_EveryMoveCostsHealth);
    runner.addTest("testGauntlet_HazardsCostExtraHealth", testGauntlet_HazardsCostExtraHealth);
    runner.addTest("testGauntlet_ShakenDoublesMovesUntilWaiting", testGauntlet_ShakenDoublesMovesUntilWaiting);
    runner.addTest("testGauntlet_DashCoversTwoTilesForOneMove", testGauntlet_DashCoversTwoTilesForOneMove);
    runner.addTest("testGauntlet_CollapseAndRisingAgainEnding", testGauntlet_CollapseAndRisingAgainEnding);
    runner.addTest("testObstacleBoard_MovesPushAndWrap", testObstacleBoard_MovesPushAndWrap);
    runner.addTest("testObstacleBoard_KeepsEveryKindOfWand", testObstacleBoard_KeepsEveryKindOfWand);
    runner.addTest("testObstacleBoard_ChallengeRisesWithTheRooms", testObstacleBoard_ChallengeRisesWithTheRooms);
    runner.addTest("testObstacleBoard_LaterSkillsChangeTheShape", testObstacleBoard_LaterSkillsChangeTheShape);
    runner.addTest("testGauntlet_LaterSkillsArriveInLaterRooms", testGauntlet_LaterSkillsArriveInLaterRooms);
    runner.addTest("testGauntlet_DismantlesAnObstacleFromInside", testGauntlet_DismantlesAnObstacleFromInside);
    runner.addTest("testGauntlet_SavesFromInsideAnObstacle", testGauntlet_SavesFromInsideAnObstacle);
    runner.addTest("testGauntlet_SkillsCarryToFutureObstacles", testGauntlet_SkillsCarryToFutureObstacles);
    runner.addTest("testGauntlet_RestartResetsBoardsButNotSkills", testGauntlet_RestartResetsBoardsButNotSkills);
    runner.addTest("testGauntlet_EveryFifthRoomFrom44CanBeEntered", testGauntlet_EveryFifthRoomFrom44CanBeEntered);
    runner.addTest("testHud_EnterableObstaclesAreMarkedDifferently", testHud_EnterableObstaclesAreMarkedDifferently);
    runner.addTest("testJournal_GrowsAndEarnsLives", testJournal_GrowsAndEarnsLives);
    runner.addTest("testJournal_BoxesShowDateAndWhatFits", testJournal_BoxesShowDateAndWhatFits);
    runner.addTest("testJournal_PersistsByDate", testJournal_PersistsByDate);
    runner.addTest("testJournal_BelongsToTheComputer", testJournal_BelongsToTheComputer);
    runner.addTest("testJournal_ExportsAndPrints", testJournal_ExportsAndPrints);
    runner.addTest("testJournal_ReadsItsCsvFile", testJournal_ReadsItsCsvFile);
    runner.addTest("testJournal_RefusesDoubleQuotes", testJournal_RefusesDoubleQuotes);
    runner.addTest("testJournal_Writing", testJournal_Writing);
    runner.addTest("testJournal_IdeaQuestions", testJournal_IdeaQuestions);
    runner.addTest("testAutosave_SavesEveryFiveMinutes", testAutosave_SavesEveryFiveMinutes);
    runner.addTest("testAutosave_EndsWithTheRun", testAutosave_EndsWithTheRun);
    runner.addTest("testAutosave_LeavesTheJournalAlone", testAutosave_LeavesTheJournalAlone);
    runner.addTest("testJournal_FromAnywhere", testJournal_FromAnywhere);
    runner.addTest("testGauntlet_CollapseRestartsRoomWithEquipmentCloser", testGauntlet_CollapseRestartsRoomWithEquipmentCloser);
    runner.addTest("testGauntlet_BonusCodesGiveUnlimitedLives", testGauntlet_BonusCodesGiveUnlimitedLives);
    runner.addTest("testGauntlet_LivesRegenerateOverTime", testGauntlet_LivesRegenerateOverTime);
    runner.addTest("testGauntlet_OutOfLivesWaitsForTheNextLife", testGauntlet_OutOfLivesWaitsForTheNextLife);
    runner.addTest("testGauntlet_HardcorePermadeath", testGauntlet_HardcorePermadeath);
    runner.addTest("testGauntlet_SaveSlots", testGauntlet_SaveSlots);
    runner.addTest("testGauntlet_SpeedrunTimer", testGauntlet_SpeedrunTimer);
    runner.addTest("testGauntlet_BestiaryFillsIn", testGauntlet_BestiaryFillsIn);
    runner.addTest("testGauntlet_TutorialTips", testGauntlet_TutorialTips);
    runner.addTest("testGauntlet_Quit", testGauntlet_Quit);
}

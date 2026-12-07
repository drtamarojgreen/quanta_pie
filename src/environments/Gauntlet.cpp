#include "Gauntlet.h"
#include "SafeFile.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <unordered_set>

namespace {

const char* kSaveHeader = "QUANTAPIE_GAUNTLET";
const int kSaveVersion = 8;

// One-time tutorial tips, by the bit they use in PlayerStats.
enum Tip {
    kTipHealth,
    kTipHazard,
    kTipShaken,
    kTipDash,
    kTipRefill,
    kTipCollapse,
    kTipBoard
};

std::string amounts(int ei, int r) {
    if (ei > 0 && r > 0) {
        return std::to_string(ei) + " EI and " + std::to_string(r) + " R";
    }
    if (r > 0) {
        return std::to_string(r) + " R";
    }
    return std::to_string(ei) + " EI";
}

std::string kindLabel(EquipmentKind kind) {
    return kind == EquipmentKind::EmotionalIntelligence ? "EI" : "R";
}

long long steadyMilliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

long long systemMilliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

} // namespace

const std::string Gauntlet::kDefaultDataDirectory = "sql";

Gauntlet::Gauntlet(const std::string& data_directory, const GameOptions& options)
    : Gauntlet(WorldData::loadFromDirectory(data_directory), options) {
}

Gauntlet::Gauntlet(const WorldData& world, const GameOptions& options)
    : world(world), room_count(static_cast<int>(world.rooms.size())), options(options),
      state(GameState::Playing), resume_state(GameState::Playing), view(GameView::Room), ending(Ending::None),
      current_room(1), current_slot(0), dash_cooldown(0), health_change(0), quit_requested(false),
      clock(steadyMilliseconds), last_tick(0), wall_clock(systemMilliseconds), lives(kMaxLives),
      life_timer_start(kNoLifeTimer), unlimited_until(0), journal_selection(0), journal_writing(false), journal_print_pending(false), journal_choosing_file(false), journal_prompt(-1), last_autosave(0), autosave_failing(false), printer(Journal::sendToPrinter), board(nullptr), board_obstacle(nullptr) {
    newGame();
}

void Gauntlet::newGame() {
    newGame(options);
}

void Gauntlet::newGame(const GameOptions& new_options) {
    options = new_options;
    environment = std::make_unique<Environment>(world);
    player = std::make_unique<Player>(1, "Integration Specialist", "N/A", environment->getStartingRoom());
    player->setMaxHealth(traitsOf(options.background).max_health);
    stats = PlayerStats();
    log.clear();
    events.clear();
    state = GameState::Playing;
    view = GameView::Room;
    ending = Ending::None;
    current_slot = 0;
    dash_cooldown = 0;
    health_change = 0;
    quit_requested = false;
    lives = kMaxLives;
    life_timer_start = kNoLifeTimer;
    unlimited_until = 0;
    used_codes.clear();
    code_input.clear();
    leaveBoard();
    boards.clear();
    journal_writing = false;
    journal_print_pending = false;
    journal_choosing_file = false;
    journal_draft.clear();
    journal.reset(); // It may live in a different directory now; it reopens when next used
    journal_prompt = -1;
    skills.clear();
    last_tick = clock();
    last_autosave = clock();
    enterRoom(1, environment->getLayout(1).entry);
}

const GameOptions& Gauntlet::getOptions() const {
    return options;
}

bool Gauntlet::handleKey(char key) {
    if (view == GameView::Journal) {
        updateTimer();
        if (journal_writing) {
            journalWritingKey(key);
            return true;
        }
        if (journal_choosing_file) {
            journalFileKey(key);
            return true;
        }
        if (key == '\r' || key == '\n') {
            journal_print_pending = false;
            selectNextEmptyBox();
            journal_writing = true;
            journal_draft.clear();
            return true;
        }
        return journalCommand(bindings.commandFor(key));
    }
    if (state == GameState::EnteringCode) {
        updateTimer();
        handleCodeKey(key);
        return true;
    }
    if (state == GameState::ChoosingSaveSlot || state == GameState::ChoosingLoadSlot) {
        updateTimer();
        int slot = key - '0';
        if (slot >= 1 && slot <= kSaveSlots) {
            return chooseSlot(slot);
        }
        if (state == GameState::ChoosingLoadSlot && (key == 'A' || key == 'a') && hasAutosave()) {
            state = resume_state;
            return loadAutosave();
        }
        state = resume_state;
        emit(GameEventType::Ignored, "Cancelled.");
        return false;
    }
    return execute(bindings.commandFor(key));
}

bool Gauntlet::execute(Command command) {
    bool was_out_of_lives = state == GameState::OutOfLives;
    updateTimer();
    if (was_out_of_lives && state != GameState::OutOfLives && command != Command::Quit) {
        return true; // This key press only woke the game; it should not also take a turn
    }
    if (command == Command::None) {
        return false;
    }
    if (view == GameView::Journal) {
        return journalCommand(command);
    }
    if (state == GameState::ChoosingSaveSlot || state == GameState::ChoosingLoadSlot ||
        state == GameState::EnteringCode) {
        state = resume_state;
        emit(GameEventType::Ignored, "Cancelled.");
        return false;
    }

    // Commands that work in every state and never take a turn
    switch (command) {
        case Command::Quit:
            quit_requested = true;
            return true;
        case Command::Save:
            if (state == GameState::Defeated) {
                emit(GameEventType::Ignored, "There is nothing left to save. Press " + keyHint(Command::NewGame) +
                     " for a new run.");
                return false;
            }
            if (options.hardcore && current_slot > 0) {
                return saveToSlot(current_slot); // A hardcore run keeps one save
            }
            resume_state = state;
            state = GameState::ChoosingSaveSlot;
            emit(GameEventType::Prompt, "Save to which slot? Press 1-" + std::to_string(kSaveSlots) +
                 " (any other key cancels).");
            return true;
        case Command::Load:
            if (options.hardcore) {
                emit(GameEventType::Ignored, "Hardcore runs cannot be reloaded.");
                return false;
            }
            resume_state = state;
            state = GameState::ChoosingLoadSlot;
            emit(GameEventType::Prompt, "Load which slot? Press 1-" + std::to_string(kSaveSlots) +
                 (hasAutosave() ? ", or A for the autosave" : "") + " (any other key cancels).");
            return true;
        case Command::ShowJournal:
            if (!openJournal()) {
                return false;
            }
            view = GameView::Journal;
            selectNextEmptyBox();
            if (!journal_writing) {
                // An entry that was being written when the game last stopped
                std::ifstream draft(journalDraftPath(), std::ios::binary);
                std::string kept((std::istreambuf_iterator<char>(draft)), std::istreambuf_iterator<char>());
                kept.erase(std::remove(kept.begin(), kept.end(), '"'), kept.end());
                if (!kept.empty()) {
                    journal_writing = true;
                    journal_draft = kept.substr(0, Journal::kMaxEntryLength);
                    emit(GameEventType::JournalRecovered, "Recovered an unfinished entry. Carry on writing, or Esc to discard it.");
                }
            }
            return true;
        case Command::EnterCode:
            if (options.hardcore) {
                emit(GameEventType::Ignored, "Hardcore runs do not use lives, so bonus codes have no effect.");
                return false;
            }
            if (state == GameState::Completed || state == GameState::Defeated) {
                emit(GameEventType::Ignored, "This run is over. Save your code for the next one.");
                return false;
            }
            resume_state = state;
            state = GameState::EnteringCode;
            code_input.clear();
            emit(GameEventType::Prompt, "Type a bonus code, then press Enter (Enter alone cancels).");
            return true;
        case Command::NewGame:
            if (state != GameState::Completed && state != GameState::Defeated && state != GameState::OutOfLives) {
                emit(GameEventType::Ignored, "A new run can start once this one is over.");
                return false;
            }
            newGame();
            return true;
        case Command::ShowInventory:
        case Command::ShowStats:
        case Command::ShowBestiary:
        case Command::ShowHelp: {
            GameView target = command == Command::ShowInventory ? GameView::Inventory
                            : command == Command::ShowStats     ? GameView::Stats
                            : command == Command::ShowBestiary  ? GameView::Bestiary
                                                                : GameView::Help;
            view = view == target ? GameView::Room : target;
            return true;
        }
        default:
            break;
    }

    view = GameView::Room;
    health_change = 0;
    Direction direction;
    bool is_move = KeyBindings::directionFor(command, direction);

    switch (state) {
        case GameState::Looking:
            state = GameState::Playing;
            if (is_move) {
                emit(GameEventType::Looked, describe(direction));
                return true;
            }
            emit(GameEventType::Looked, "You stop looking around.");
            return false;
        case GameState::Dashing:
            state = GameState::Playing;
            if (is_move) {
                return dash(direction);
            }
            emit(GameEventType::Ignored, "You decide not to dash.");
            return false;
        case GameState::Paused:
            if (command == Command::Pause) {
                state = GameState::Playing;
                emit(GameEventType::Resumed, "Resumed.");
                return true;
            }
            emit(GameEventType::Ignored, "The game is paused. Press " + keyHint(Command::Pause) + " to resume.");
            return false;
        case GameState::OutOfLives:
            emit(GameEventType::Ignored, "You are out of lives. " + getObjective());
            return false;
        case GameState::InObstacle:
            return boardCommand(command, is_move, direction);
        case GameState::Completed:
            emit(GameEventType::Ignored, "Every obstacle is cleared. Press " + keyHint(Command::NewGame) +
                 " for a new run.");
            return false;
        case GameState::Defeated:
            emit(GameEventType::Ignored, "This run is over. Press " + keyHint(Command::NewGame) + " for a new one.");
            return false;
        case GameState::Playing:
        case GameState::ChoosingSaveSlot:
        case GameState::ChoosingLoadSlot:
        case GameState::EnteringCode:
            break;
    }

    if (is_move) {
        return step(direction);
    }
    switch (command) {
        case Command::Wait:
            return wait();
        case Command::Look:
            state = GameState::Looking;
            emit(GameEventType::Prompt, "Look which way? Press a direction key.");
            return true;
        case Command::Dash:
            if (dash_cooldown > 0) {
                emit(GameEventType::Ignored, "You need " + std::to_string(dash_cooldown) +
                     " more turn" + (dash_cooldown == 1 ? "" : "s") + " before you can dash again.");
                return false;
            }
            state = GameState::Dashing;
            emit(GameEventType::Prompt, "Dash which way? Press a direction key.");
            return true;
        case Command::Clear:
            return clearObstacle();
        case Command::EnterObstacle:
            return enterObstacle();
        case Command::Pause:
            state = GameState::Paused;
            emit(GameEventType::Paused, "Paused. Press " + keyHint(Command::Pause) + " to resume.");
            return true;
        default:
            return false;
    }
}

bool Gauntlet::step(Direction direction) {
    const RoomLayout& layout = getCurrentLayout();
    Position from = player->getPosition();
    Position target = from.step(direction);

    if (!layout.contains(target)) {
        if (direction == layout.door_side && from == layout.door) {
            return changeRoom(Environment::kForward);
        }
        if (direction == layout.entry_side && from == layout.entry) {
            return changeRoom(Environment::kBack);
        }
        return blocked("A wall blocks the way " + directionName(direction) + ".");
    }
    if (Obstacle* obstacle = obstacleAt(target)) {
        return blocked(obstacle->getName() + " blocks the way. Stand beside it and press " +
                       keyHint(Command::Clear) + " to work through it.");
    }

    payMove();
    stats.recordStep();
    moveTo(target);
    endTurn();
    checkCollapse();
    return true;
}

bool Gauntlet::dash(Direction direction) {
    const RoomLayout& layout = getCurrentLayout();
    Position at = player->getPosition();
    int moved = 0;
    for (; moved < kDashDistance; ++moved) {
        Position next = at.step(direction);
        if (!layout.contains(next) || obstacleAt(next)) {
            break;
        }
        if (moved == 0) {
            payMove(); // The whole dash costs one move
        }
        at = next;
        stats.recordStep();
        moveTo(at);
        if (player->isDefeated()) {
            moved++;
            break; // Collapsed mid-dash
        }
    }
    if (moved == 0) {
        return blocked("There is no room to dash " + directionName(direction) + ".");
    }
    stats.recordDash();
    emit(GameEventType::Dashed, "You dash " + directionName(direction) + " " + std::to_string(moved) +
         (moved == 1 ? " tile." : " tiles."));
    endTurn();
    dash_cooldown = traitsOf(options.background).dash_cooldown;
    checkCollapse();
    return true;
}

bool Gauntlet::changeRoom(const std::string& exit) {
    const RoomLayout& layout = getCurrentLayout();
    bool forward = exit == Environment::kForward;
    std::string side = directionName(forward ? layout.door_side : layout.entry_side);
    if (player->getBlockingObstacle(exit)) {
        return blocked("The way " + side + " stays shut until every obstacle in this room is cleared.");
    }
    if (!player->move(exit)) {
        return blocked(forward ? "There is no way further " + side + "." : "There is no way back from here.");
    }
    int next_room = environment->getRoomNumber(player->getCurrentRoom());
    payMove();
    if (exit == Environment::kBack) {
        stats.recordBacktrack();
        enterRoom(next_room, environment->getLayout(next_room).door);
    } else {
        enterRoom(next_room, environment->getLayout(next_room).entry);
    }
    endTurn();
    checkCollapse();
    return true;
}

void Gauntlet::moveTo(const Position& position) {
    player->setPosition(position);
    collectAt(position);
    if (const Hazard* hazard = getCurrentLayout().hazardAt(position)) {
        int before = player->getHealth();
        loseHealth(hazard->damage);
        stats.recordHazard();
        emit(GameEventType::HazardHit, "You step into a " + hazard->name + ": -" +
             std::to_string(before - player->getHealth()) + " health.", before - player->getHealth());
        tip(kTipHazard);
    }
}

Obstacle* Gauntlet::obstacleAt(const Position& position) const {
    for (RoomObject* object : getCurrentRoom()->getObjects()) {
        Obstacle* obstacle = dynamic_cast<Obstacle*>(object);
        if (obstacle && !obstacle->isCleared() && obstacle->getPosition() == position) {
            return obstacle;
        }
    }
    return nullptr;
}

bool Gauntlet::blocked(const std::string& message) {
    stats.recordBlockedMove();
    emit(GameEventType::Blocked, message);
    return false;
}

void Gauntlet::collectAt(const Position& position) {
    // Copy first: taking equipment removes it from the room we are iterating.
    std::vector<RoomObject*> objects = getCurrentRoom()->getObjects();
    for (RoomObject* object : objects) {
        Equipment* equipment = dynamic_cast<Equipment*>(object);
        if (!equipment || equipment->getPosition() != position) {
            continue;
        }
        if (player->takeTool(equipment)) {
            stats.recordPickup(equipment->getKind());
            emit(GameEventType::PickedUp, "You pick up the " + equipment->getName() + " (+" +
                 std::to_string(equipment->getPoints()) + " " + kindLabel(equipment->getKind()) + ").");
        } else {
            emit(GameEventType::InventoryFull, "You cannot carry the " + equipment->getName() + ": load " +
                 std::to_string(player->getCarryWeight()) + "/" + std::to_string(player->getCarryCapacity()) + ".");
        }
    }
}

bool Gauntlet::wait() {
    stats.recordWait();
    if (player->hasStatus(StatusEffect::Shaken)) {
        player->removeStatus(StatusEffect::Shaken);
        emit(GameEventType::StatusChanged, "You take a slow breath and feel steady again.");
    } else {
        emit(GameEventType::Waited, "You pause and take a slow breath.");
    }
    endTurn();
    return true;
}

bool Gauntlet::clearObstacle() {
    Obstacle* obstacle = getActiveObstacle();
    if (!obstacle) {
        emit(GameEventType::CannotClear, "Nothing here needs clearing. The way " + doorSide() + " is open.");
        return false;
    }
    if (player->getPosition().distanceTo(obstacle->getPosition()) > 1) {
        // Say so if the player is beside a later obstacle that is not ready yet.
        for (Obstacle* waiting : environment->getObstacles(current_room)) {
            if (!waiting->isCleared() && player->getPosition().distanceTo(waiting->getPosition()) <= 1) {
                emit(GameEventType::CannotClear, waiting->getName() + " has to wait: work through " +
                     obstacle->getLabel() + " first.");
                return false;
            }
        }
        emit(GameEventType::CannotClear, "Stand next to " + obstacle->getLabel() + " to work through it.");
        return false;
    }
    int ei = obstacle->getRequiredEmotionalIntelligence();
    int r = obstacle->getRequiredResilience();
    if (!player->clearObstacle(obstacle)) {
        // Facing an obstacle unprepared is an attack it answers.
        emit(GameEventType::CannotClear, obstacle->getName() + " needs " + amounts(ei, r) + "; you carry " +
             std::to_string(player->getEmotionalIntelligence()) + " EI and " +
             std::to_string(player->getResilience()) + " R.");
        int before = player->getHealth();
        loseHealth(kStrikePerType * obstacle->getType());
        stats.recordStrike();
        emit(GameEventType::Struck, obstacle->getName() + " strikes back: -" +
             std::to_string(before - player->getHealth()) + " health.", before - player->getHealth());
        endTurn();
        if (!traitsOf(options.background).shaken_immune && !player->isDefeated()) {
            player->addStatus(StatusEffect::Shaken, kShakenTurns);
            emit(GameEventType::StatusChanged, "You feel shaken: moves cost double until you wait (" +
                 keyHint(Command::Wait) + ") to breathe.");
            tip(kTipShaken);
        }
        checkCollapse();
        return false;
    }

    completeClear(obstacle, ei, r, "You work through " + obstacle->getName() + ", spending " + amounts(ei, r));
    return true;
}

void Gauntlet::completeClear(Obstacle* obstacle, int ei, int r, const std::string& opening) {
    int healed = player->heal(kHealBase + kHealPerType * obstacle->getType());
    stats.recordHealing(healed);
    health_change += healed;
    Obstacle* next = getActiveObstacle();
    emit(GameEventType::Cleared, opening + " (+" + std::to_string(healed) + " health)." +
         (next ? " Next: " + next->getLabel() + "." : " The way " + doorSide() + " is open."), healed);
    if (next && environment->spawnEquipmentForActiveObstacle(current_room) > 0) {
        emit(GameEventType::EquipmentSpawned, "New equipment appears for " + next->getName() + ".");
        tip(kTipRefill);
        collectAt(player->getPosition()); // A piece may appear right under the player
    }
    endTurn();
    int total_obstacles = environment->getObstacleCount();
    for (Achievement achievement : stats.recordClear(obstacle->getType(), ei, r, total_obstacles)) {
        emit(GameEventType::AchievementUnlocked, "Achievement unlocked: " + PlayerStats::achievementName(achievement) + ".");
    }
    if (stats.getObstaclesCleared() >= total_obstacles) {
        finish();
    }
}

bool Gauntlet::hasBoard(int room_number, const Obstacle* obstacle) const {
    const std::vector<Obstacle*>& obstacles = environment->getObstacles(room_number);
    auto found = std::find(obstacles.begin(), obstacles.end(), obstacle);
    if (found == obstacles.end()) {
        return false;
    }
    int sequence = static_cast<int>(found - obstacles.begin()) + 1;
    return world.obstacle_boards.count({room_number, sequence}) > 0;
}

bool Gauntlet::enterObstacle() {
    Obstacle* obstacle = getActiveObstacle();
    if (!obstacle) {
        emit(GameEventType::CannotClear, "Nothing here needs dismantling. The way " + doorSide() + " is open.");
        return false;
    }
    if (!hasBoard(current_room, obstacle)) {
        emit(GameEventType::CannotClear, obstacle->getName() + " has no way in. Collect what it needs and press " +
             keyHint(Command::Clear) + ".");
        return false;
    }
    if (player->getPosition().distanceTo(obstacle->getPosition()) > 1) {
        for (Obstacle* waiting : environment->getObstacles(current_room)) {
            if (!waiting->isCleared() && player->getPosition().distanceTo(waiting->getPosition()) <= 1) {
                emit(GameEventType::CannotClear, waiting->getName() + " has to wait: work through " +
                     obstacle->getLabel() + " first.");
                return false;
            }
        }
        emit(GameEventType::CannotClear, "Stand next to " + obstacle->getLabel() + " to step inside it.");
        return false;
    }
    const std::vector<Obstacle*>& obstacles = environment->getObstacles(current_room);
    int sequence = static_cast<int>(std::find(obstacles.begin(), obstacles.end(), obstacle) - obstacles.begin()) + 1;
    std::pair<int, int> key = {current_room, sequence};
    auto found = boards.find(key);
    bool returning = found != boards.end();
    if (!returning) {
        found = boards.emplace(key, ObstacleBoard(world.obstacle_boards.at(key), current_room * 100 + sequence,
                                                  world.wandKindsFor(current_room),
                                                  world.difficultyFor(current_room).pushes_to_line)).first;
    }
    board = &found->second;
    board_obstacle = obstacle;
    state = GameState::InObstacle;
    emit(GameEventType::ObstacleEntered, returning
         ? "You step back inside " + obstacle->getName() + ". It is as you left it."
         : "You step inside " + obstacle->getName() + ". Up close it is only a shape, and shapes can change.");
    for (const SkillRecord& skill : world.skills) {
        if (skill.first_room == current_room && !returning && sequence == 1) {
            emit(GameEventType::SkillIntroduced, "New wands here: " + std::string(1, skill.symbol) + " builds " + skill.name +
                 ". " + skill.description);
        }
    }
    return true;
}

void Gauntlet::leaveBoard() {
    board = nullptr;
    board_obstacle = nullptr;
}

void Gauntlet::forgetBoards(int room_number) {
    for (auto it = boards.begin(); it != boards.end();) {
        it = it->first.first == room_number ? boards.erase(it) : std::next(it);
    }
}

bool Gauntlet::spendSkill(char wand) {
    if (skills[wand] < 1) {
        emit(GameEventType::Ignored, "You have no " + world.skillFor(wand)->name + " to use. Line up four " +
             std::string(1, wand) + " wands in a row to build it.");
        return false;
    }
    skills[wand]--;
    return true;
}

bool Gauntlet::finishBoardIfDismantled() {
    if (!board->isDismantled()) {
        return false;
    }
    Obstacle* obstacle = board_obstacle;
    const std::vector<Obstacle*>& obstacles = environment->getObstacles(current_room);
    int sequence = static_cast<int>(std::find(obstacles.begin(), obstacles.end(), obstacle) - obstacles.begin()) + 1;
    boards.erase({current_room, sequence});
    leaveBoard();
    state = GameState::Playing;
    std::vector<Tool*> carried = player->getTools();
    const std::vector<Equipment*>& wave = environment->getEquipmentFor(obstacle);
    for (Tool* tool : carried) {
        if (std::find(wave.begin(), wave.end(), tool) != wave.end()) {
            player->releaseTool(tool);
        }
    }
    environment->retireEquipmentFor(obstacle);
    player->dismantleObstacle(obstacle);
    emit(GameEventType::ObstacleDismantled, "Nothing of it is left.");
    completeClear(obstacle, 0, 0, "You dismantle " + obstacle->getName() + " and step back into the room");
    return true;
}

bool Gauntlet::boardCommand(Command command, bool is_move, Direction direction) {
    if (is_move) {
        for (const auto& [wand, lines] : board->moveCursor(direction)) {
            skills[wand] += lines * world.difficultyFor(current_room).uses_per_line;
            emit(GameEventType::SkillBuilt, "Four in a row: your " + world.skillFor(wand)->name + " grows to " +
                 std::to_string(skills[wand]) + ".");
        }
        return true;
    }
    Obstacle* obstacle = board_obstacle;
    auto refuse = [&](ObstacleBoard::SolveResult result) {
        if (result == ObstacleBoard::SolveResult::Covered) {
            emit(GameEventType::Ignored, "Something else is in front of that from this side. Reframe with " +
                 keyHint(Command::Dash) + " to see it another way.");
        } else if (result == ObstacleBoard::SolveResult::HoldsTogether) {
            emit(GameEventType::Ignored, "That piece holds the rest together. Look for a loose end, marked O.");
        } else {
            emit(GameEventType::Ignored, "There is nothing to solve there. Move the cursor onto a block.");
        }
        return false;
    };
    switch (command) {
        case Command::EnterObstacle:
            leaveBoard();
            state = GameState::Playing;
            emit(GameEventType::ObstacleLeft, "You step back out of " + obstacle->getName() +
                 ". What you changed stays changed.");
            return true;
        case Command::Look:
            board->toggleFocus();
            return true;
        case Command::Dash:
            if (!spendSkill(ObstacleBoard::kReframingWand)) {
                return false;
            }
            board->reframe();
            emit(GameEventType::ObstacleReframed, "You reframe " + obstacle->getName() + ", and another side of it faces you.");
            return true;
        case Command::TakePerspective:
            if (!spendSkill(ObstacleBoard::kPerspectiveWand)) {
                return false;
            }
            board->turnToOppositeSide();
            emit(GameEventType::ObstacleReframed, "You see " + obstacle->getName() + " as someone else would, from the opposite side.");
            return true;
        case Command::SelfMonitor: {
            if (!spendSkill(ObstacleBoard::kSelfMonitoringWand)) {
                return false;
            }
            int removed = board->monitor();
            emit(GameEventType::ObstacleSolved, "You notice the pattern, and " + std::to_string(removed) + " of its blocks " +
                 (removed == 1 ? "falls" : "fall") + " away. " + std::to_string(board->getBlocksLeft()) +
                 " left; o marks what would loosen from another side.");
            finishBoardIfDismantled();
            return true;
        }
        case Command::Mindfulness: {
            bool any = false;
            for (int y = 0; y < board->getSize(); ++y) {
                for (int x = 0; x < board->getSize(); ++x) {
                    any = any || board->isRemovable({x, y});
                }
            }
            if (!any) {
                emit(GameEventType::Ignored, "No loose end faces you to let go of. Reframe with " + keyHint(Command::Dash) + " first.");
                return false;
            }
            if (!spendSkill(ObstacleBoard::kMindfulnessWand)) {
                return false;
            }
            int removed = board->letGo();
            emit(GameEventType::ObstacleSolved, "You breathe and let go of " + std::to_string(removed) + " loose " +
                 (removed == 1 ? "end. " : "ends. ") + std::to_string(board->getBlocksLeft()) + " left.");
            finishBoardIfDismantled();
            return true;
        }
        case Command::ThoughtRecord: {
            if (!board->hasBlock(board->getCursor())) {
                return refuse(ObstacleBoard::SolveResult::Empty);
            }
            if (skills[ObstacleBoard::kThoughtRecordWand] < 1) {
                return spendSkill(ObstacleBoard::kThoughtRecordWand);
            }
            ObstacleBoard::SolveResult result = board->writeThoughtRecord();
            if (result != ObstacleBoard::SolveResult::Removed) {
                return refuse(result);
            }
            spendSkill(ObstacleBoard::kThoughtRecordWand);
            emit(GameEventType::ObstacleSolved, "You write the thought down and see it for what it is. " +
                 std::to_string(board->getBlocksLeft()) + " left.");
            finishBoardIfDismantled();
            return true;
        }
        case Command::Clear: {
            if (board->getFocus() == ObstacleBoard::Focus::Wands) {
                board->toggleSteering();
                return true;
            }
            if (!board->hasBlock(board->getCursor())) {
                return refuse(ObstacleBoard::SolveResult::Empty);
            }
            if (skills[ObstacleBoard::kSolvingWand] < 1) {
                return spendSkill(ObstacleBoard::kSolvingWand);
            }
            ObstacleBoard::SolveResult result = board->solve();
            if (result != ObstacleBoard::SolveResult::Removed) {
                return refuse(result);
            }
            spendSkill(ObstacleBoard::kSolvingWand);
            emit(GameEventType::ObstacleSolved, "You solve one small part of " + obstacle->getName() + ". " +
                 std::to_string(board->getBlocksLeft()) + " left.");
            finishBoardIfDismantled();
            return true;
        }
        default:
            emit(GameEventType::Ignored, "You are inside " + obstacle->getName() + ". " + getObjective());
            return false;
    }
}

const ObstacleBoard* Gauntlet::getBoard() const {
    return board;
}

const Obstacle* Gauntlet::getBoardObstacle() const {
    return board_obstacle;
}

int Gauntlet::getSkill(char wand) const {
    auto found = skills.find(wand);
    return found == skills.end() ? 0 : found->second;
}

const WorldData& Gauntlet::getWorld() const {
    return world;
}

char Gauntlet::symbolFor(int room_number, const Obstacle* obstacle) const {
    return hasBoard(room_number, obstacle) ? WorldData::kEnterableSymbol : obstacle->getSymbol();
}

void Gauntlet::payMove() {
    loseHealth(player->hasStatus(StatusEffect::Shaken) ? kShakenStepCost : kStepCost);
    tip(kTipHealth);
}

void Gauntlet::loseHealth(int amount) {
    int lost = player->damage(amount);
    stats.recordDamage(lost);
    health_change -= lost;
}

void Gauntlet::endTurn() {
    stats.recordTurn();
    bool was_shaken = player->hasStatus(StatusEffect::Shaken);
    player->tickStatuses();
    if (was_shaken && !player->hasStatus(StatusEffect::Shaken)) {
        emit(GameEventType::StatusChanged, "The shakiness passes.");
    }
    if (dash_cooldown > 0) {
        dash_cooldown--;
    }
}

void Gauntlet::checkCollapse() {
    if (!player->isDefeated()) {
        return;
    }
    if (options.hardcore) {
        state = GameState::Defeated;
        ending = Ending::Rest;
        std::string lost_save;
        if (current_slot > 0) {
            std::remove(slotPath(current_slot).c_str());
            lost_save = " Its save in slot " + std::to_string(current_slot) + " is gone.";
        }
        forgetAutosave();
        emit(GameEventType::Defeated, "You collapse. On hardcore, the run ends here." + lost_save + " " + getEndingText());
        return;
    }
    stats.recordCollapse();
    player->restoreHealth();
    player->removeStatus(StatusEffect::Shaken);
    player->incrementScore(-std::min(kCollapseScorePenalty, player->getScore()));
    bool unlimited = hasUnlimitedLives();
    if (!unlimited && lives > 0) { // A bonus can run out with no lives left; the next collapse then just waits
        lives--;
        if (lives == kMaxLives - 1) {
            life_timer_start = wall_clock(); // Losing more lives does not restart a countdown already running
        }
    }
    std::string lives_left = unlimited ? "no life lost, your bonus is running"
                                       : std::to_string(lives) + " of " + std::to_string(kMaxLives) + " lives left";
    emit(GameEventType::Collapsed, "You collapse and come to with your health restored (-" +
         std::to_string(kCollapseScorePenalty) + " score, " + lives_left + ").");
    restartCurrentRoom();
    tip(kTipCollapse);
    if (lives == 0 && !unlimited) {
        state = GameState::OutOfLives;
        emit(GameEventType::OutOfLives, "You are out of lives. " + getObjective());
    }
}

void Gauntlet::restartCurrentRoom() {
    player->setPosition(getCurrentLayout().entry);
    if (environment->isRoomCleared(current_room)) {
        return; // Passing back through a finished room: nothing in it starts over
    }
    // What was earned in this attempt goes back with the room, so it can be earned again.
    int earned = 0;
    int reopened = 0;
    for (Obstacle* obstacle : environment->getObstacles(current_room)) {
        if (obstacle->isCleared()) {
            earned += obstacle->getType();
            reopened++;
            stats.revokeClear(obstacle->getType());
        }
    }
    player->incrementScore(-std::min(earned, player->getScore()));
    player->forgetClearedObstacles(reopened);
    std::vector<Tool*> carried = player->getTools();
    for (Tool* tool : carried) {
        if (tool->getRoomId() == current_room) {
            player->releaseTool(tool);
        }
    }
    environment->restartRoom(current_room);
    forgetBoards(current_room);
    bool moved = environment->getRoomRestarts(current_room) <=
                 static_cast<int>(getCurrentLayout().restart_spawns.size());
    emit(GameEventType::RoomRestarted, std::string("The room starts over from its entry.") +
         (moved ? " Its equipment has moved closer to the door." : ""));
}

void Gauntlet::finish() {
    forgetAutosave();
    state = GameState::Completed;
    ending = stats.getCollapses() == 0 ? Ending::Unbroken : Ending::RisingAgain;
    emit(GameEventType::Completed, "You have cleared all " + std::to_string(room_count) + " rooms. Ending: " +
         endingTitle(ending) + ". " + getEndingText());
}

bool Gauntlet::chooseSlot(int slot) {
    GameState choosing = state;
    state = resume_state;
    return choosing == GameState::ChoosingSaveSlot ? saveToSlot(slot) : loadFromSlot(slot);
}

void Gauntlet::enterRoom(int room_number, const Position& arrival) {
    current_room = room_number;
    player->setCurrentRoom(environment->getRoom(room_number));
    player->setPosition(arrival);
    stats.recordRoomReached(room_number);

    int remaining = 0;
    for (Obstacle* obstacle : environment->getObstacles(room_number)) {
        stats.recordSeen(obstacle->getType());
        remaining += obstacle->isCleared() ? 0 : 1;
    }
    std::string message = "You enter " + getRoomTitle(room_number) + ".";
    if (remaining == 1) {
        message += " " + getActiveObstacle()->getLabel() + " blocks the " + doorSide() + " door.";
    } else if (remaining > 1) {
        message += " " + std::to_string(remaining) + " obstacles block the " + doorSide() + " door.";
    }
    emit(GameEventType::RoomEntered, message);
    collectAt(arrival);
    if (room_number > 1) {
        tip(kTipDash);
    }
    if (Obstacle* active = getActiveObstacle(); active && hasBoard(room_number, active)) {
        tip(kTipBoard);
    }
}

void Gauntlet::tip(int which) {
    static const char* const kTips[] = {
        "Tip: every move costs health. Clearing an obstacle restores 5, plus 2 per type, so plan short routes.",
        "Tip: ':' tiles are hazards that cost extra health. Walk around them when you can.",
        "Tip: while shaken, moves cost double. Wait to breathe and steady yourself.",
        "Tip: press 'r' and a direction to dash two tiles for the cost of one move.",
        "Tip: each cleared obstacle brings out the equipment for the next one on the same tiles.",
        "Tip: collapsing costs score and a life and restarts the room, with its equipment closer to the door. On hardcore it ends the run.",
        "Tip: the X obstacles here can be entered. Stand next to one and press 'E', then build your skills by pushing wands until four line up.",
    };
    if (options.tutorial && stats.markTipShown(which)) {
        emit(GameEventType::Tip, kTips[which]);
    }
}

bool Gauntlet::timerRunning() const {
    return state != GameState::Paused && state != GameState::OutOfLives && state != GameState::Completed &&
           state != GameState::Defeated;
}

void Gauntlet::updateTimer() {
    long long now = clock();
    if (timerRunning() && now > last_tick) {
        stats.addElapsed(now - last_tick);
    }
    last_tick = now;
    updateLives();
}

void Gauntlet::updateLives() {
    long long now = wall_clock();
    if (unlimited_until > 0 && now >= unlimited_until) {
        unlimited_until = 0;
        emit(GameEventType::BonusExpired, "Your bonus has run out: collapsing costs a life again.");
    }
    if (lives >= kMaxLives) {
        return;
    }
    if (now < life_timer_start) {
        life_timer_start = now; // The system clock went back; never wait longer than one full countdown
    }
    long long earned = (now - life_timer_start) / kLifeRegenMilliseconds;
    if (earned == 0) {
        return;
    }
    int gained = static_cast<int>(std::min<long long>(earned, kMaxLives - lives));
    lives += gained;
    life_timer_start = lives == kMaxLives ? kNoLifeTimer : life_timer_start + gained * kLifeRegenMilliseconds;
    emit(GameEventType::LivesRegained, "You feel ready to go on: +" + std::to_string(gained) +
         (gained == 1 ? " life (" : " lives (") + std::to_string(lives) + " of " + std::to_string(kMaxLives) + ").", gained);
    if (state == GameState::OutOfLives) {
        state = GameState::Playing;
        last_tick = clock(); // The wait does not count towards play time
    }
    if (resume_state == GameState::OutOfLives) {
        resume_state = GameState::Playing;
    }
}

bool Gauntlet::hasUnlimitedLives() const {
    return unlimited_until > 0 && wall_clock() < unlimited_until;
}

std::string Gauntlet::getUnlimitedCountdown() const {
    if (!hasUnlimitedLives()) {
        return "";
    }
    long long seconds = (unlimited_until - wall_clock() + 999) / 1000;
    return std::to_string(seconds / 60) + ":" + (seconds % 60 < 10 ? "0" : "") + std::to_string(seconds % 60);
}

const std::string& Gauntlet::getCodeInput() const {
    return code_input;
}

void Gauntlet::handleCodeKey(char key) {
    if (key == '\r' || key == '\n') {
        std::string typed = code_input;
        code_input.clear();
        state = resume_state;
        if (typed.empty()) {
            emit(GameEventType::Ignored, "Cancelled.");
        } else {
            redeemCode(typed);
        }
    } else if (key == 27) { // Escape
        code_input.clear();
        state = resume_state;
        emit(GameEventType::Ignored, "Cancelled.");
    } else if (key == 8 || key == 127) { // Backspace
        if (!code_input.empty()) {
            code_input.pop_back();
        }
    } else if (std::isalnum(static_cast<unsigned char>(key)) && code_input.size() < WorldData::kMaxBonusCodeLength) {
        code_input.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(key))));
    }
}

bool Gauntlet::redeemCode(const std::string& typed) {
    std::string code = typed;
    std::transform(code.begin(), code.end(), code.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    if (options.hardcore) {
        emit(GameEventType::BonusCodeRejected, "Hardcore runs do not use lives, so bonus codes have no effect.");
        return false;
    }
    auto found = world.bonus_codes.find(code);
    if (found == world.bonus_codes.end()) {
        emit(GameEventType::BonusCodeRejected, "That is not a valid bonus code.");
        return false;
    }
    if (!used_codes.insert(code).second) {
        emit(GameEventType::BonusCodeRejected, "That code has already been used in this run.");
        return false;
    }
    long long now = wall_clock();
    unlimited_until = std::max(now, unlimited_until) + found->second * 60LL * 1000;
    emit(GameEventType::BonusCodeAccepted, "Bonus code accepted: unlimited lives for " + std::to_string(found->second) +
         " minutes" + (unlimited_until - now > found->second * 60LL * 1000 ? ", added to the time you had." : "."),
         found->second);
    if (state == GameState::OutOfLives) {
        state = GameState::Playing;
        last_tick = clock();
    }
    if (resume_state == GameState::OutOfLives) {
        resume_state = GameState::Playing;
    }
    return true;
}

std::string Gauntlet::journalHome() const {
    if (!options.home_directory.empty()) {
        return options.home_directory;
    }
    std::string home = Journal::homeDirectory();
    return home.empty() ? options.save_directory : home;
}

std::string Gauntlet::journalFile() const {
    std::string home = journalHome();
    if (!options.journal_file.empty()) {
        return Journal::resolvePath(options.journal_file, home);
    }
    std::ifstream setting(std::filesystem::path(home) / Journal::kPathSettingFile);
    std::string chosen;
    if (setting && std::getline(setting, chosen) && !chosen.empty()) {
        return chosen; // Where the player moved it to
    }
    return (std::filesystem::path(home) / Journal::kDefaultFileName).string();
}

bool Gauntlet::openJournal() {
    if (!journal) {
        journal = std::make_unique<Journal>(journalFile());
    }
    if (journal->isOpen()) {
        return true;
    }
    emit(GameEventType::JournalFailed, journal->getError());
    journal.reset();
    return false;
}

void Gauntlet::journalFileKey(char key) {
    if (key == 27) { // Escape
        journal_choosing_file = false;
        emit(GameEventType::Ignored, "The journal stays where it is.");
    } else if (key == '\r' || key == '\n') {
        journal_choosing_file = false;
        moveJournal(journal_path_input);
    } else if (key == 8 || key == 127) {
        if (!journal_path_input.empty()) {
            journal_path_input.pop_back();
        }
    } else if (key >= ' ' && key < 127 && static_cast<int>(journal_path_input.size()) < Journal::kMaxPathLength) {
        journal_path_input.push_back(key);
    }
}

void Gauntlet::moveJournal(const std::string& typed) {
    std::string trimmed = typed;
    while (!trimmed.empty() && trimmed.back() == ' ') {
        trimmed.pop_back();
    }
    if (trimmed.empty() || trimmed.back() == '/' || trimmed.back() == '\\') {
        emit(GameEventType::JournalFailed, "That is a folder. Type a full path with a file name, such as ~/my-journal.csv.");
        return;
    }
    std::string home = journalHome();
    std::string target = Journal::resolvePath(trimmed, home);
    if (target == journal->getPath()) {
        emit(GameEventType::Ignored, "The journal is already there.");
        return;
    }
    std::error_code ignored;
    if (std::filesystem::is_directory(target, ignored)) {
        emit(GameEventType::JournalFailed, target + " is a folder. Type a full path with a file name.");
        return;
    }
    std::string previous = journal->getPath();
    if (!journal->moveTo(target)) {
        emit(GameEventType::JournalFailed, journal->getError());
        return;
    }
    // Remembered in the home directory, so that every copy of the game finds it.
    if (!SafeFile::write((std::filesystem::path(home) / Journal::kPathSettingFile).string(), target + "\n")) {
        journal->moveTo(previous);
        emit(GameEventType::JournalFailed, "Could not remember the new place, so the journal stayed at " + previous + ".");
        return;
    }
    emit(GameEventType::JournalMoved, "Your journal is now at " + target + ".");
}

std::string Gauntlet::journalExportPath() const {
    return (std::filesystem::path(options.save_directory) /
            ("quantapie_journal_" + Journal::dateFor(wall_clock()) + ".txt")).string();
}

bool Gauntlet::exportJournal() {
    if (journal->getCount() == 0) {
        emit(GameEventType::Ignored, "There are no journal entries to export yet.");
        return false;
    }
    std::string path = journalExportPath();
    std::ofstream out(path, std::ios::trunc);
    out << journal->exportText(Journal::dateFor(wall_clock()));
    out.close();
    if (!out) {
        emit(GameEventType::JournalFailed, "Could not write " + path + ".");
        return false;
    }
    emit(GameEventType::JournalExported, "Exported " + std::to_string(journal->getCount()) + " entries to " + path + ".");
    return true;
}

bool Gauntlet::printJournal() {
    if (journal->getCount() == 0) {
        emit(GameEventType::Ignored, "There are no journal entries to print yet.");
        return false;
    }
    if (!journal_print_pending) {
        journal_print_pending = true;
        emit(GameEventType::Prompt, "Print all " + std::to_string(journal->getCount()) + " entries? Press " +
             keyHint(Command::PrintJournal) + " again to print; anything else cancels.");
        return true;
    }
    journal_print_pending = false;
    if (!exportJournal()) {
        return false;
    }
    std::string problem = printer(journalExportPath());
    if (!problem.empty()) {
        emit(GameEventType::JournalFailed, "Could not print: " + problem + " Your entries are in " + journalExportPath() + ".");
        return false;
    }
    emit(GameEventType::JournalPrinted, "Sent " + std::to_string(journal->getCount()) + " entries to the printer.");
    return true;
}

void Gauntlet::selectNextEmptyBox() {
    int boxes = Journal::boxesFor(journal->getCount());
    journal_selection = std::min(journal->getCount(), boxes - 1);
}

bool Gauntlet::journalCommand(Command command) {
    if (journal_writing || journal_choosing_file) {
        return false;
    }
    if (command == Command::PrintJournal) {
        return printJournal();
    }
    if (journal_print_pending) {
        journal_print_pending = false;
        emit(GameEventType::Ignored, "Printing cancelled.");
    }
    Direction direction;
    if (KeyBindings::directionFor(command, direction)) {
        int boxes = Journal::boxesFor(journal->getCount());
        int columns = Journal::layoutFor(boxes).columns;
        Position at(journal_selection % columns, journal_selection / columns);
        Position next = at.step(direction);
        if (next.x >= 0 && next.x < columns && next.y >= 0 && next.y * columns + next.x < boxes) {
            journal_selection = next.y * columns + next.x;
        }
        return true;
    }
    switch (command) {
        case Command::ShowJournal:
            view = GameView::Room;
            return true;
        case Command::ExportJournal:
            return exportJournal();
        case Command::JournalIdea: {
            int prompts = static_cast<int>(world.journal_prompts.size());
            // Starts somewhere new as the journal grows, then steps through them all
            journal_prompt = journal_prompt < 0 ? journal->getCount() % prompts : (journal_prompt + 1) % prompts;
            return true;
        }
        case Command::ChangeJournalFile:
            if (!options.journal_file.empty()) {
                emit(GameEventType::Ignored, "config.txt sets where the journal is kept (journal_file). Change it there.");
                return false;
            }
            journal_choosing_file = true;
            journal_path_input = journal->getPath();
            return true;
        case Command::Quit:
            quit_requested = true;
            return true;
        default:
            return false;
    }
}

void Gauntlet::journalWritingKey(char key) {
    if (key == 27) { // Escape
        journal_writing = false;
        journal_draft.clear();
        forgetJournalDraft();
        emit(GameEventType::Ignored, "Entry discarded.");
    } else if (key == '\r' || key == '\n') {
        if (journal_draft.empty() || journal_draft.back() == '\n') {
            saveJournalEntry(); // A blank line finishes the entry
        } else if (static_cast<int>(journal_draft.size()) < Journal::kMaxEntryLength) {
            journal_draft.push_back('\n');
        }
    } else if (key == 8 || key == 127) {
        if (!journal_draft.empty()) {
            journal_draft.pop_back();
        }
    } else if (key == '"') {
        emit(GameEventType::Ignored, "Double quotes cannot be used in journal entries: your text is stored inside quotes in a CSV file.");
    } else if (key >= ' ' && key < 127 && static_cast<int>(journal_draft.size()) < Journal::kMaxEntryLength) {
        journal_draft.push_back(key);
    }
}

void Gauntlet::saveJournalEntry() {
    std::string body = journal_draft;
    while (!body.empty() && (body.back() == '\n' || body.back() == ' ')) {
        body.pop_back();
    }
    size_t start = body.find_first_not_of(" \n");
    body = start == std::string::npos ? "" : body.substr(start);
    if (body.empty()) {
        journal_writing = false;
        journal_draft.clear();
        forgetJournalDraft();
        emit(GameEventType::Ignored, "Nothing to save.");
        return;
    }
    std::string date = Journal::dateFor(wall_clock());
    if (!journal->add(date, body)) {
        emit(GameEventType::JournalFailed, journal->getError() + " Your entry is still here.");
        return; // Keeps the draft, so nothing the player wrote is lost
    }
    journal_writing = false;
    journal_draft.clear();
    journal_prompt = -1;
    forgetJournalDraft();
    int count = journal->getCount();
    emit(GameEventType::JournalSaved, "Journal entry saved for " + Journal::monthAndDay(date) + ".");
    if (Journal::earnsLife(count)) {
        std::string grown = count > Journal::boxesFor(count)
            ? "Another " + std::to_string(Journal::kEntriesPerLifeAfterLastScreen) + " entries written."
            : count == Journal::boxesFor(count)
            ? "Your journal is at its full size, and every " + std::to_string(Journal::kEntriesPerLifeAfterLastScreen) +
              " more entries earn a life."
            : "Your journal grows to " + std::to_string(Journal::boxesFor(count)) + " boxes.";
        if (options.hardcore) {
            emit(GameEventType::JournalReward, grown + " Hardcore runs do not use lives.", 0);
        } else {
            lives++;
            if (lives >= kMaxLives) {
                life_timer_start = kNoLifeTimer;
            }
            emit(GameEventType::JournalReward, grown + " You gain a life (" + std::to_string(lives) + ").", 1);
            if (state == GameState::OutOfLives) {
                state = GameState::Playing;
                last_tick = clock();
            }
            if (resume_state == GameState::OutOfLives) {
                resume_state = GameState::Playing;
            }
        }
    }
    selectNextEmptyBox();
}

const Journal* Gauntlet::getJournal() const {
    return journal.get();
}

int Gauntlet::getJournalSelection() const {
    return journal_selection;
}

bool Gauntlet::isWritingJournal() const {
    return journal_writing;
}

std::string Gauntlet::getJournalPrompt() const {
    return journal_prompt < 0 ? "" : world.journal_prompts[journal_prompt];
}

std::string Gauntlet::journalDraftPath() const {
    return (std::filesystem::path(journalHome()) / ".quantapie-journal-draft").string();
}

void Gauntlet::forgetJournalDraft() {
    std::error_code ignored;
    std::filesystem::remove(journalDraftPath(), ignored);
}

std::string Gauntlet::autosavePath() const {
    return options.save_directory + "/quantapie_autosave.sav";
}

bool Gauntlet::hasAutosave() const {
    std::error_code ignored;
    return std::filesystem::exists(autosavePath(), ignored);
}

void Gauntlet::forgetAutosave() {
    std::error_code ignored;
    std::filesystem::remove(autosavePath(), ignored);
}

bool Gauntlet::loadAutosave() {
    bool loaded = loadFromFile(autosavePath());
    emit(loaded ? GameEventType::Loaded : GameEventType::LoadFailed,
         loaded ? "Autosave loaded. You are in " + getRoomTitle(current_room) + "."
                : "The autosave could not be loaded.");
    return loaded;
}

bool Gauntlet::autosave() {
    last_autosave = clock();
    if (state == GameState::Completed || state == GameState::Defeated) {
        return true; // The run is over: nothing to come back to
    }
    bool saved = saveToFile(autosavePath());
    // Finished journal entries reach the disk as they are saved. Only one being written can still be lost,
    // and it is kept apart so that autosaving never creates or changes the journal itself.
    if (journal_writing && !journal_draft.empty()) {
        saved = SafeFile::write(journalDraftPath(), journal_draft, true) && saved;
    } else if (journal_writing) {
        forgetJournalDraft();
    }
    return saved;
}

bool Gauntlet::tick() {
    if (clock() - last_autosave < kAutosaveMilliseconds) {
        return false;
    }
    if (autosave()) {
        autosave_failing = false;
        emit(GameEventType::Autosaved, "Autosaved.");
        return true;
    }
    if (!autosave_failing) {
        autosave_failing = true;
        emit(GameEventType::AutosaveFailed, "Could not autosave to " + autosavePath() + ". Save by hand if you can.");
        return true;
    }
    return false;
}

const std::string& Gauntlet::getJournalDraft() const {
    return journal_draft;
}

bool Gauntlet::isChoosingJournalFile() const {
    return journal_choosing_file;
}

const std::string& Gauntlet::getJournalPathInput() const {
    return journal_path_input;
}

void Gauntlet::setPrinter(Printer new_printer) {
    printer = std::move(new_printer);
}

void Gauntlet::setWallClock(Clock new_clock) {
    wall_clock = std::move(new_clock);
}

int Gauntlet::getLives() const {
    return lives;
}

std::string Gauntlet::getNextLifeCountdown() const {
    if (lives >= kMaxLives) {
        return "";
    }
    long long waited = std::max(0LL, wall_clock() - life_timer_start);
    long long left = std::max(0LL, kLifeRegenMilliseconds - waited);
    long long seconds = (left + 999) / 1000; // Round up, so it only reads 0:00 once the life is due
    return std::to_string(seconds / 60) + ":" + (seconds % 60 < 10 ? "0" : "") + std::to_string(seconds % 60);
}

void Gauntlet::setClock(Clock new_clock) {
    clock = std::move(new_clock);
    last_tick = clock();
    last_autosave = clock();
}

long long Gauntlet::getElapsedMilliseconds() const {
    long long running = timerRunning() ? std::max(0LL, clock() - last_tick) : 0;
    return stats.getElapsedMilliseconds() + running;
}

void Gauntlet::emit(GameEventType type, const std::string& message, int amount) {
    MessageTone tone = MessageTone::Neutral;
    switch (type) {
        case GameEventType::Struck:
        case GameEventType::HazardHit:
        case GameEventType::Collapsed:
        case GameEventType::OutOfLives:
        case GameEventType::BonusCodeRejected:
        case GameEventType::JournalFailed:
        case GameEventType::AutosaveFailed:
        case GameEventType::Defeated:
        case GameEventType::CannotClear:
        case GameEventType::InventoryFull:
        case GameEventType::SaveFailed:
        case GameEventType::LoadFailed:
            tone = MessageTone::Bad;
            break;
        case GameEventType::Cleared:
        case GameEventType::Healed:
        case GameEventType::LivesRegained:
        case GameEventType::BonusCodeAccepted:
        case GameEventType::JournalSaved:
        case GameEventType::JournalReward:
        case GameEventType::JournalExported:
        case GameEventType::JournalPrinted:
        case GameEventType::JournalMoved:
        case GameEventType::JournalRecovered:
        case GameEventType::PickedUp:
        case GameEventType::AchievementUnlocked:
        case GameEventType::Completed:
        case GameEventType::Saved:
        case GameEventType::Loaded:
            tone = MessageTone::Good;
            break;
        case GameEventType::Tip:
            tone = MessageTone::Tip;
            break;
        default:
            break;
    }
    log.add(message, tone);
    events.push_back({type, message, amount});
    while (events.size() > kMaxPendingEvents) {
        events.pop_front();
    }
}

bool Gauntlet::pollEvent(GameEvent& event) {
    if (events.empty()) {
        return false;
    }
    event = events.front();
    events.pop_front();
    return true;
}

GameState Gauntlet::getState() const { return state; }
GameView Gauntlet::getView() const { return view; }
bool Gauntlet::isQuitRequested() const { return quit_requested; }
Ending Gauntlet::getEnding() const { return ending; }
const Environment& Gauntlet::getEnvironment() const { return *environment; }
const Player& Gauntlet::getPlayer() const { return *player; }
const PlayerStats& Gauntlet::getStats() const { return stats; }
const MessageLog& Gauntlet::getMessageLog() const { return log; }
KeyBindings& Gauntlet::getKeyBindings() { return bindings; }
const KeyBindings& Gauntlet::getKeyBindings() const { return bindings; }
int Gauntlet::getRoomCount() const { return room_count; }
int Gauntlet::getCurrentRoomNumber() const { return current_room; }
int Gauntlet::getDashCooldown() const { return dash_cooldown; }
int Gauntlet::getLastHealthChange() const { return health_change; }
int Gauntlet::getCurrentSlot() const { return current_slot; }

std::string Gauntlet::endingTitle(Ending ending) {
    switch (ending) {
        case Ending::Unbroken:    return "Unbroken";
        case Ending::RisingAgain: return "Rising Again";
        case Ending::Rest:        return "Rest";
        case Ending::None:        break;
    }
    return "";
}

std::string Gauntlet::getEndingText() const {
    switch (ending) {
        case Ending::Unbroken:
            return "You crossed every room without once losing your footing.";
        case Ending::RisingAgain:
            return "You fell " + std::to_string(stats.getCollapses()) +
                   (stats.getCollapses() == 1 ? " time" : " times") +
                   " and got back up every time. That is what resilience means.";
        case Ending::Rest:
            return "Your strength ran out. Rest, and begin again when you are ready.";
        case Ending::None:
            break;
    }
    return "";
}

std::string Gauntlet::getRoomTitle(int room_number) const {
    return "Room " + std::to_string(room_number) + ": " + environment->getRoomName(room_number);
}
Room* Gauntlet::getCurrentRoom() const { return environment->getRoom(current_room); }
const RoomLayout& Gauntlet::getCurrentLayout() const { return environment->getLayout(current_room); }
Obstacle* Gauntlet::getActiveObstacle() const { return environment->getActiveObstacle(current_room); }
std::string Gauntlet::doorSide() const { return directionName(getCurrentLayout().door_side); }

std::string Gauntlet::keyHint(Command command) const {
    std::vector<char> keys = bindings.keysFor(command);
    if (keys.empty()) {
        return "(unbound: " + KeyBindings::commandName(command) + ")";
    }
    return std::string("'") + keys.front() + "'";
}

std::string Gauntlet::describe(Direction direction) const {
    const RoomLayout& layout = getCurrentLayout();
    Position from = player->getPosition();
    Position target = from.step(direction);
    std::string where = "To the " + directionName(direction) + ": ";

    if (!layout.contains(target)) {
        bool at_door = direction == layout.door_side && from == layout.door;
        bool at_entry = direction == layout.entry_side && from == layout.entry;
        std::string exit = at_door ? environment->getExitDescription(current_room, Environment::kForward)
                         : at_entry ? environment->getExitDescription(current_room, Environment::kBack) : "";
        if (!exit.empty()) {
            return where + exit;
        }
        return where + (at_door ? "the end of your journey." : "a wall.");
    }
    for (RoomObject* object : getCurrentRoom()->getObjects()) {
        if (object->getPosition() != target) {
            continue;
        }
        if (Obstacle* obstacle = dynamic_cast<Obstacle*>(object)) {
            Obstacle* active = getActiveObstacle();
            return where + obstacle->getLabel() + " (type " + std::to_string(obstacle->getType()) + ", needs " +
                   amounts(obstacle->getRequiredEmotionalIntelligence(), obstacle->getRequiredResilience()) +
                   "). " + obstacle->getDescription() +
                   (obstacle != active ? " It waits behind " + active->getLabel() + "." : "") +
                   (hasBoard(current_room, obstacle) ? " It can be entered." : "");
        }
        if (Equipment* equipment = dynamic_cast<Equipment*>(object)) {
            return where + equipment->getName() + " (+" + std::to_string(equipment->getPoints()) + " " +
                   kindLabel(equipment->getKind()) + "). " + equipment->getDescription();
        }
    }
    if (const Hazard* hazard = layout.hazardAt(target)) {
        return where + hazard->name + " (-" + std::to_string(hazard->damage) + " health). " + hazard->description;
    }
    return where + "open floor.";
}

std::string Gauntlet::getObjective() const {
    if (state == GameState::Defeated) {
        return "The run is over. Press " + keyHint(Command::NewGame) + " to begin a new one.";
    }
    if (state == GameState::InObstacle) {
        if (board->getFocus() == ObstacleBoard::Focus::Wands) {
            return board->isSteering()
                ? "Choose a wand: moves reposition the cursor. " + keyHint(Command::Clear) + " goes back to pushing."
                : "Line up four of a wand in a row: a move pushes its row or column, wrapping round. " +
                  keyHint(Command::Clear) + " repositions without pushing. " + keyHint(Command::Look) + " switches to the shape.";
        }
        return "Take " + board_obstacle->getName() + " apart: on a block marked O, " + keyHint(Command::Clear) +
               " solves it. " + keyHint(Command::Dash) + " reframes. " + keyHint(Command::Look) + " switches to the wands.";
    }
    if (state == GameState::EnteringCode) {
        return "Type a bonus code and press Enter: " + code_input + "_";
    }
    if (state == GameState::OutOfLives) {
        return "Your next life returns in " + getNextLifeCountdown() + ". Press any key to check, " +
               keyHint(Command::EnterCode) + " for a bonus code, " + keyHint(Command::NewGame) +
               " for a new run, or save and come back later.";
    }
    if (state == GameState::Completed) {
        return "Every obstacle is cleared. You have finished all " + std::to_string(room_count) + " rooms.";
    }
    Obstacle* obstacle = getActiveObstacle();
    if (!obstacle) {
        int next_room = environment->getRoomNumber(getCurrentRoom()->getExit(Environment::kForward));
        return next_room > 0 ? "Head " + doorSide() + " through the door to Room " + std::to_string(next_room) + "."
                             : "Head " + doorSide() + " through the door.";
    }
    std::string clear_hint = "stand next to " + obstacle->getLabel() + " and press " + keyHint(Command::Clear);
    std::string enter_hint = hasBoard(current_room, obstacle)
        ? " Or stand next to it and press " + keyHint(Command::EnterObstacle) + " to take it apart from inside." : "";
    int missing_ei = std::max(0, obstacle->getRequiredEmotionalIntelligence() - player->getEmotionalIntelligence());
    int missing_r = std::max(0, obstacle->getRequiredResilience() - player->getResilience());
    if (missing_ei > 0 || missing_r > 0) {
        return "Collect " + amounts(missing_ei, missing_r) + " from the E and R tiles, then " + clear_hint + "." + enter_hint;
    }
    return "Clear " + obstacle->getLabel() + ": " + clear_hint + "." + enter_hint;
}

std::string Gauntlet::slotPath(int slot) const {
    return options.save_directory + "/quantapie_slot" + std::to_string(slot) + ".sav";
}

bool Gauntlet::saveToSlot(int slot) {
    if (slot < 1 || slot > kSaveSlots) {
        return false;
    }
    bool saved = saveToFile(slotPath(slot));
    if (saved) {
        current_slot = slot;
    }
    emit(saved ? GameEventType::Saved : GameEventType::SaveFailed,
         saved ? "Game saved to slot " + std::to_string(slot) + "." : "Could not save to " + slotPath(slot) + ".");
    return saved;
}

bool Gauntlet::loadFromSlot(int slot) {
    bool loaded = slot >= 1 && slot <= kSaveSlots && loadFromFile(slotPath(slot));
    if (loaded) {
        current_slot = slot;
    }
    emit(loaded ? GameEventType::Loaded : GameEventType::LoadFailed,
         loaded ? "Slot " + std::to_string(slot) + " loaded. You are in " + getRoomTitle(current_room) + "."
                : "Slot " + std::to_string(slot) + " has no saved game that can be loaded.");
    return loaded;
}

bool Gauntlet::save(std::ostream& out) const {
    std::unordered_set<const Tool*> carried(player->getTools().begin(), player->getTools().end());
    Position position = player->getPosition();

    out << kSaveHeader << ' ' << kSaveVersion << '\n'
        << "rooms " << room_count << '\n'
        << "room " << current_room << '\n'
        << "position " << position.x << ' ' << position.y << '\n'
        << "score " << player->getScore() << '\n'
        << "background " << traitsOf(options.background).name << '\n'
        << "hardcore " << (options.hardcore ? 1 : 0) << '\n'
        << "health " << player->getHealth() << '\n'
        << "shaken " << player->getStatusTurns(StatusEffect::Shaken) << '\n'
        << "dash " << dash_cooldown << '\n'
        << "lives " << lives << '\n'
        << "life_timer " << life_timer_start << '\n'
        << "unlimited_until " << unlimited_until << '\n'
        << "codes " << used_codes.size();
    for (const std::string& code : used_codes) {
        out << ' ' << code;
    }
    out << "\nrestarts";
    for (int number = 1; number <= room_count; ++number) {
        out << ' ' << environment->getRoomRestarts(number);
    }
    out << "\nskills " << skills.size();
    for (const auto& [wand, uses] : skills) {
        out << ' ' << wand << ' ' << uses;
    }
    out << "\nboards " << boards.size();
    for (const auto& [key, kept] : boards) {
        out << ' ' << key.first << ' ' << key.second << ' ' << kept.describeState();
    }
    out << '\n'
        << "obstacles ";
    for (const auto& obstacle : environment->getAllObstacles()) {
        out << (obstacle->isCleared() ? '1' : '0');
    }
    // Each piece of equipment is 0 = waiting to spawn, 1 = on its spawn point, 2 = carried, 3 = consumed.
    out << "\nequipment ";
    for (const auto& equipment : environment->getEquipment()) {
        out << (!equipment->isSpawned()                ? '0'
              : equipment->isConsumed()                ? '3'
              : carried.count(equipment.get()) ? '2' : '1');
    }
    out << "\nstats ";
    PlayerStats snapshot = stats; // Include the play time since the last key press
    snapshot.addElapsed(getElapsedMilliseconds() - stats.getElapsedMilliseconds());
    snapshot.write(out);
    out << "\nend\n";
    return static_cast<bool>(out);
}

bool Gauntlet::load(std::istream& in) {
    std::string header;
    int version = 0;
    if (!(in >> header >> version) || header != kSaveHeader || version != kSaveVersion) {
        return false;
    }
    auto expect = [&in](const char* label) {
        std::string word;
        return (in >> word) && word == label;
    };
    int rooms = 0;
    int room = 0;
    int score = 0;
    int hardcore = 0;
    int health = 0;
    int shaken = 0;
    int dash = 0;
    int saved_lives = 0;
    long long saved_life_timer = 0;
    long long saved_unlimited = 0;
    size_t code_count = 0;
    std::set<std::string> saved_codes;
    std::vector<int> saved_restarts;
    std::map<char, int> saved_skills;
    auto read_skills = [&]() {
        size_t count = 0;
        if (!(in >> count) || count > world.skills.size()) {
            return false;
        }
        for (size_t i = 0; i < count; ++i) {
            char wand = 0;
            int uses = 0;
            if (!(in >> wand >> uses) || uses < 0 || !world.skillFor(wand)) {
                return false;
            }
            saved_skills[wand] = uses;
        }
        return true;
    };
    std::map<std::pair<int, int>, ObstacleBoard> saved_boards;
    auto read_boards = [&]() {
        size_t count = 0;
        if (!(in >> count) || count > world.obstacle_boards.size()) {
            return false;
        }
        for (size_t i = 0; i < count; ++i) {
            std::pair<int, int> key;
            unsigned long standing = 0;
            int turns = 0;
            int salt = 0;
            int monitoring = 0;
            std::string wands;
            if (!(in >> key.first >> key.second >> standing >> turns >> salt >> monitoring >> wands) ||
                (monitoring != 0 && monitoring != 1)) {
                return false;
            }
            auto shape = world.obstacle_boards.find(key);
            if (shape == world.obstacle_boards.end()) {
                return false;
            }
            ObstacleBoard kept(shape->second, key.first * 100 + key.second, world.wandKindsFor(key.first),
                               world.difficultyFor(key.first).pushes_to_line);
            if (!kept.restore(static_cast<uint32_t>(standing), turns, salt, monitoring == 1, wands)) {
                return false;
            }
            saved_boards.emplace(key, kept);
        }
        return true;
    };
    auto read_codes = [&]() {
        if (!(in >> code_count) || code_count > world.bonus_codes.size() + kMaxPendingEvents) {
            return false;
        }
        for (size_t i = 0; i < code_count; ++i) {
            std::string code;
            if (!(in >> code)) {
                return false;
            }
            saved_codes.insert(code);
        }
        return true;
    };
    auto read_restarts = [&]() {
        for (int i = 0; i < room_count; ++i) {
            int restarts = 0;
            if (!(in >> restarts) || restarts < 0) {
                return false;
            }
            saved_restarts.push_back(restarts);
        }
        return true;
    };
    Position position;
    std::string background_name;
    std::string obstacle_states;
    std::string equipment_states;
    PlayerStats loaded_stats;
    if (!expect("rooms") || !(in >> rooms) || rooms != room_count ||
        !expect("room") || !(in >> room) ||
        !expect("position") || !(in >> position.x >> position.y) ||
        !expect("score") || !(in >> score) ||
        !expect("background") || !(in >> background_name) ||
        !expect("hardcore") || !(in >> hardcore) ||
        !expect("health") || !(in >> health) ||
        !expect("shaken") || !(in >> shaken) ||
        !expect("dash") || !(in >> dash) ||
        !expect("lives") || !(in >> saved_lives) ||
        !expect("life_timer") || !(in >> saved_life_timer) ||
        !expect("unlimited_until") || !(in >> saved_unlimited) || saved_unlimited < 0 ||
        !expect("codes") || !read_codes() ||
        !expect("restarts") || !read_restarts() ||
        !expect("skills") || !read_skills() ||
        !expect("boards") || !read_boards() ||
        !expect("obstacles") || !(in >> obstacle_states) ||
        !expect("equipment") || !(in >> equipment_states) ||
        !expect("stats") || !loaded_stats.read(in) ||
        !expect("end")) {
        return false;
    }
    Background background;
    if (room < 1 || room > rooms || !backgroundFromName(background_name, background) ||
        health < 1 || health > traitsOf(background).max_health || shaken < 0 || dash < 0 ||
        (hardcore != 0 && hardcore != 1) || saved_lives < 0 || saved_lives > kMostLivesInASave ||
        (saved_lives >= kMaxLives ? saved_life_timer != kNoLifeTimer : saved_life_timer < 0)) {
        return false;
    }

    // Rebuild the world from the loaded data, then replay the saved state onto it.
    auto loaded_environment = std::make_unique<Environment>(world);
    for (int number = 1; number <= room_count; ++number) {
        loaded_environment->setRoomRestarts(number, saved_restarts[number - 1]);
    }
    const auto& all_obstacles = loaded_environment->getAllObstacles();
    const auto& all_equipment = loaded_environment->getEquipment();
    if (obstacle_states.size() != all_obstacles.size() || equipment_states.size() != all_equipment.size() ||
        !loaded_environment->getLayout(room).contains(position)) {
        return false;
    }
    auto loaded_player = std::make_unique<Player>(1, "Integration Specialist", "N/A", loaded_environment->getRoom(room));
    loaded_player->setPosition(position);
    loaded_player->incrementScore(score);
    loaded_player->setMaxHealth(traitsOf(background).max_health);
    loaded_player->damage(traitsOf(background).max_health - health);
    loaded_player->addStatus(StatusEffect::Shaken, shaken);

    for (size_t i = 0; i < all_obstacles.size(); ++i) {
        Obstacle* obstacle = all_obstacles[i].get();
        if (obstacle_states[i] == '1') {
            obstacle->clear();
            loaded_environment->getRoom(obstacle->getRoomId())->removeObject(obstacle);
        } else if (obstacle_states[i] != '0') {
            return false;
        } else if (obstacle->getRoomId() == room && obstacle->getPosition() == position) {
            return false; // The player cannot stand on an obstacle
        }
    }
    for (size_t i = 0; i < all_equipment.size(); ++i) {
        Equipment* equipment = all_equipment[i].get();
        Room* origin = loaded_environment->getRoom(equipment->getRoomId());
        char saved = equipment_states[i];
        if (saved < '0' || saved > '3' || (saved == '0' && equipment->isSpawned())) {
            return false; // Unknown state, or a first wave (spawned when a room is built) marked as waiting
        }
        origin->removeObject(equipment);
        if (saved != '0' && !equipment->isSpawned()) {
            equipment->spawn();
        }
        if (saved == '1') {
            origin->addObject(equipment);
        } else if (saved == '2' && !loaded_player->takeTool(equipment)) {
            return false;
        } else if (saved == '3') {
            equipment->consume();
        }
    }

    environment = std::move(loaded_environment);
    player = std::move(loaded_player);
    stats = loaded_stats;
    options.background = background;
    options.hardcore = hardcore == 1;
    current_room = room;
    dash_cooldown = dash;
    health_change = 0;
    lives = saved_lives;
    life_timer_start = saved_life_timer;
    unlimited_until = saved_unlimited;
    used_codes = saved_codes;
    code_input.clear();
    leaveBoard();
    journal_writing = false;
    journal_draft.clear();
    boards = std::move(saved_boards);
    skills = saved_skills;
    state = lives == 0 && !hasUnlimitedLives() ? GameState::OutOfLives : GameState::Playing;
    resume_state = GameState::Playing;
    ending = Ending::None;
    if (environment->isComplete()) {
        state = GameState::Completed;
        ending = stats.getCollapses() == 0 ? Ending::Unbroken : Ending::RisingAgain;
    }
    view = GameView::Room;
    updateLives(); // Lives also return while a save sits on disk
    last_tick = clock();
    last_autosave = clock();
    return true;
}

bool Gauntlet::saveToFile(const std::string& path) const {
    std::stringstream text;
    return save(text) && SafeFile::write(path, text.str()); // So a crash mid-save cannot damage the last one
}

bool Gauntlet::loadFromFile(const std::string& path) {
    std::ifstream in(path);
    return in && load(in);
}

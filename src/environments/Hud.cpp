#include "Hud.h"
#include "Gauntlet.h"
#include <algorithm>
#include <map>
#include <set>

namespace {

const std::string kGap = "   ";
const size_t kTextWidth = 78;

std::string padRight(const std::string& text, size_t width) {
    return text.size() >= width ? text : text + std::string(width - text.size(), ' ');
}

std::string stateName(GameState state) {
    switch (state) {
        case GameState::Playing:          return "playing";
        case GameState::Looking:          return "looking";
        case GameState::Dashing:          return "dashing";
        case GameState::ChoosingSaveSlot: return "saving";
        case GameState::ChoosingLoadSlot: return "loading";
        case GameState::EnteringCode:     return "entering a code";
        case GameState::InObstacle:       return "inside an obstacle";
        case GameState::Paused:           return "paused";
        case GameState::OutOfLives:       return "out of lives";
        case GameState::Completed:        return "complete";
        case GameState::Defeated:         return "defeated";
    }
    return "";
}

std::vector<std::string> sideBySide(const std::vector<std::string>& left, const std::vector<std::string>& right) {
    size_t width = 0;
    for (const std::string& line : left) {
        width = std::max(width, line.size());
    }
    std::vector<std::string> lines;
    for (size_t i = 0; i < std::max(left.size(), right.size()); ++i) {
        std::string line = padRight(i < left.size() ? left[i] : "", width);
        if (i < right.size()) {
            line += kGap + right[i];
        }
        lines.push_back(line);
    }
    return lines;
}

// Breaks text into lines of at most width characters, at spaces where possible.
std::vector<std::string> wrap(const std::string& text, size_t width) {
    std::vector<std::string> lines;
    std::string line;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find(' ', start);
        std::string word = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
        start = end == std::string::npos ? text.size() : end + 1;
        if (!line.empty() && line.size() + 1 + word.size() > width) {
            lines.push_back(line);
            line.clear();
        }
        line += (line.empty() ? "" : " ") + word;
    }
    if (!line.empty()) {
        lines.push_back(line);
    }
    return lines;
}

void append(std::vector<std::string>& lines, const std::vector<std::string>& more) {
    lines.insert(lines.end(), more.begin(), more.end());
}

std::string needs(const Obstacle& obstacle) {
    std::string text = std::to_string(obstacle.getRequiredEmotionalIntelligence()) + " EI";
    if (obstacle.getRequiredResilience() > 0) {
        text += " + " + std::to_string(obstacle.getRequiredResilience()) + " R";
    }
    return text;
}

std::string returnHint(const Gauntlet& game, Command command) {
    return "Press " + game.keyHint(command) + " again, or any action key, to return.";
}

std::string signedChange(int change) {
    if (change == 0) {
        return "";
    }
    return change > 0 ? " (+" + std::to_string(change) + ")" : " (" + std::to_string(change) + ")";
}

ConsoleColor healthColor(int health, int max_health) {
    if (health * 2 > max_health) {
        return ConsoleColor::Green;
    }
    return health * 4 > max_health ? ConsoleColor::Yellow : ConsoleColor::Red;
}

ConsoleColor toneColor(MessageTone tone) {
    switch (tone) {
        case MessageTone::Good:    return ConsoleColor::Green;
        case MessageTone::Bad:     return ConsoleColor::Red;
        case MessageTone::Tip:     return ConsoleColor::Cyan;
        case MessageTone::Neutral: break;
    }
    return ConsoleColor::Default;
}

std::vector<Hud::StyledLine> plain(const std::vector<std::string>& lines) {
    return std::vector<Hud::StyledLine>(lines.begin(), lines.end());
}

} // namespace

namespace Hud {

void StyledLine::paint(size_t from, size_t to, ConsoleColor color) {
    for (size_t i = from; i < std::min(to, colors.size()); ++i) {
        colors[i] = color;
    }
}

std::string meter(int have, int need, int width) {
    std::string bar = "[";
    for (int i = 0; i < width; ++i) {
        bar += i < std::min(have, need) ? '#' : i < need ? '-' : ' ';
    }
    return bar + "]";
}

std::string healthBar(int health, int max_health) {
    const int width = 10;
    int filled = max_health > 0 ? (health * width + max_health - 1) / max_health : 0; // Round up: any health shows
    return "[" + std::string(filled, '#') + std::string(width - filled, '-') + "]";
}

std::string formatTime(long long milliseconds) {
    long long seconds = milliseconds / 1000;
    long long hours = seconds / 3600;
    long long minutes = (seconds / 60) % 60;
    std::string ss = (seconds % 60 < 10 ? "0" : "") + std::to_string(seconds % 60);
    if (hours > 0) {
        return std::to_string(hours) + ":" + (minutes < 10 ? "0" : "") + std::to_string(minutes) + ":" + ss;
    }
    return std::to_string(minutes) + ":" + ss;
}

std::vector<std::string> renderRoom(const Gauntlet& game) {
    const RoomLayout& layout = game.getCurrentLayout();
    Room* room = game.getCurrentRoom();
    std::vector<std::string> grid(layout.height, std::string(layout.width, '.'));

    auto place = [&](const Position& at, char symbol) {
        if (layout.contains(at)) {
            grid[at.y][at.x] = symbol;
        }
    };
    for (const Hazard& hazard : layout.hazards) {
        place(hazard.position, ':');
    }
    for (RoomObject* object : room->getObjects()) {
        if (const Equipment* equipment = dynamic_cast<const Equipment*>(object)) {
            place(equipment->getPosition(), equipment->getKind() == EquipmentKind::EmotionalIntelligence ? 'E' : 'R');
        }
    }
    for (RoomObject* object : room->getObjects()) {
        const Obstacle* obstacle = dynamic_cast<const Obstacle*>(object);
        if (obstacle && !obstacle->isCleared()) {
            place(obstacle->getPosition(), game.symbolFor(game.getCurrentRoomNumber(), obstacle));
        }
    }
    place(game.getPlayer().getPosition(), '@');

    // The grid inside a one-tile margin: walls outline the floor, and whatever lies beyond them stays blank.
    std::vector<std::string> lines(layout.height + 2, std::string(layout.width + 2, ' '));
    for (int y = -1; y <= layout.height; ++y) {
        for (int x = -1; x <= layout.width; ++x) {
            if (layout.contains({x, y})) {
                lines[y + 1][x + 1] = grid[y][x];
                continue;
            }
            bool touches_floor = false;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    touches_floor = touches_floor || layout.contains({x + dx, y + dy});
                }
            }
            lines[y + 1][x + 1] = touches_floor ? '#' : ' ';
        }
    }
    auto mark_exit = [&](const Position& tile, Direction side, bool open, char symbol) {
        Position wall = tile.step(side);
        if (open) {
            lines[wall.y + 1][wall.x + 1] = symbol;
        }
    };
    mark_exit(layout.door, layout.door_side, room->getExit(Environment::kForward) != nullptr, '^');
    mark_exit(layout.entry, layout.entry_side, room->getExit(Environment::kBack) != nullptr, 'v');
    return lines;
}

std::vector<std::string> renderStatus(const Gauntlet& game) {
    const Player& player = game.getPlayer();
    const Obstacle* obstacle = game.getActiveObstacle();
    int need_ei = obstacle ? obstacle->getRequiredEmotionalIntelligence() : 0;
    int need_r = obstacle ? obstacle->getRequiredResilience() : 0;
    int ei = player.getEmotionalIntelligence();
    int r = player.getResilience();
    const std::vector<Obstacle*>& obstacles = game.getEnvironment().getObstacles(game.getCurrentRoomNumber());
    int cleared = 0;
    for (const Obstacle* each : obstacles) {
        cleared += each->isCleared() ? 1 : 0;
    }
    int shaken = player.getStatusTurns(StatusEffect::Shaken);

    return {
        game.getRoomTitle(game.getCurrentRoomNumber()) + " (" + std::to_string(game.getCurrentRoomNumber()) + "/" +
            std::to_string(game.getRoomCount()) + ")",
        "Obstacles cleared " + std::to_string(cleared) + "/" + std::to_string(obstacles.size()) +
            (obstacle ? ", next " + obstacle->getLabel() : ", door open"),
        "Health " + healthBar(player.getHealth(), player.getMaxHealth()) + " " + std::to_string(player.getHealth()) +
            "/" + std::to_string(player.getMaxHealth()) + signedChange(game.getLastHealthChange()),
        "EI " + meter(ei, need_ei) + " " + std::to_string(ei) + "/" + std::to_string(need_ei),
        "R  " + meter(r, need_r) + " " + std::to_string(r) + "/" + std::to_string(need_r),
        "Load " + std::to_string(player.getCarryWeight()) + "/" + std::to_string(player.getCarryCapacity()) +
            "  Score " + std::to_string(player.getScore()),
        "Turn " + std::to_string(game.getStats().getTurns()) + "  Time " +
            formatTime(game.getElapsedMilliseconds()) + "  Mode: " + stateName(game.getState()),
        game.getDashCooldown() == 0 ? "Dash: ready (" + game.keyHint(Command::Dash) + ")"
                                    : "Dash: " + std::to_string(game.getDashCooldown()) + " turns",
        shaken > 0 ? "Status: Shaken (" + std::to_string(shaken) + " turns)" : "Status: steady",
        game.getOptions().hardcore ? "Lives: none to spare (hardcore)"
        : game.hasUnlimitedLives() ? "Lives unlimited, " + game.getUnlimitedCountdown() + " left"
        : game.getLives() >= Gauntlet::kMaxLives
            ? "Lives " + std::to_string(game.getLives()) + "/" + std::to_string(Gauntlet::kMaxLives)
            : "Lives " + std::to_string(game.getLives()) + "/" + std::to_string(Gauntlet::kMaxLives) +
                  ", next in " + game.getNextLifeCountdown(),
    };
}

std::vector<std::string> renderObstacles(const Gauntlet& game) {
    const Obstacle* active = game.getActiveObstacle();
    std::vector<std::string> lines = {"In this room:"};
    for (const Obstacle* obstacle : game.getEnvironment().getObstacles(game.getCurrentRoomNumber())) {
        std::string mark = obstacle->isCleared() ? "done" : obstacle == active ? "next" : "";
        bool enterable = game.hasBoard(game.getCurrentRoomNumber(), obstacle);
        lines.push_back("  " + padRight(mark, 5) + padRight(obstacle->getLabel(), 25) + needs(*obstacle) +
                        (enterable ? "  X can enter" : ""));
    }
    return lines;
}

std::vector<std::string> renderMiniMap(const Gauntlet& game) {
    const int per_row = 10;
    const Environment& environment = game.getEnvironment();
    std::vector<std::string> lines = {"Progress (# cleared, @ you, X can be entered, ahead: each room's hardest obstacle)"};
    for (int first = 1; first <= game.getRoomCount(); first += per_row) {
        std::string row = padRight(std::to_string(first), 4);
        for (int number = first; number < first + per_row && number <= game.getRoomCount(); ++number) {
            row += number == game.getCurrentRoomNumber() ? '@'
                 : environment.isRoomCleared(number) ? '#'
                 : game.symbolFor(number, environment.getObstacles(number).back());
        }
        lines.push_back(row);
    }
    return lines;
}

std::vector<std::string> renderInventory(const Gauntlet& game) {
    const Player& player = game.getPlayer();
    std::vector<std::string> lines = {
        "Inventory (load " + std::to_string(player.getCarryWeight()) + "/" + std::to_string(player.getCarryCapacity()) +
            ", " + std::to_string(player.getEmotionalIntelligence()) + " EI, " +
            std::to_string(player.getResilience()) + " R)",
    };
    for (const Tool* tool : player.getTools()) {
        const Equipment* equipment = dynamic_cast<const Equipment*>(tool);
        if (!equipment) {
            lines.push_back("  - " + tool->getName());
            continue;
        }
        bool ei = equipment->getKind() == EquipmentKind::EmotionalIntelligence;
        lines.push_back(std::string("  ") + (ei ? 'E' : 'R') + " " + equipment->getName() + " (+" +
                        std::to_string(equipment->getPoints()) + (ei ? " EI)" : " R)"));
    }
    if (player.getTools().empty()) {
        lines.push_back("  (empty)");
    }
    lines.push_back("");
    lines.push_back(returnHint(game, Command::ShowInventory));
    return lines;
}

std::vector<std::string> renderStats(const Gauntlet& game) {
    const PlayerStats& stats = game.getStats();
    const GameOptions& options = game.getOptions();
    std::vector<std::string> lines = {
        "Statistics",
        "  " + std::string(traitsOf(options.background).title) + (options.hardcore ? ", hardcore" : "") +
            ", time " + formatTime(game.getElapsedMilliseconds()),
        "  Turns " + std::to_string(stats.getTurns()) + ", steps " + std::to_string(stats.getSteps()) +
            ", waits " + std::to_string(stats.getWaits()) + ", dashes " + std::to_string(stats.getDashes()) +
            ", blocked moves " + std::to_string(stats.getBlockedMoves()),
        "  Furthest room " + std::to_string(stats.getFurthestRoom()) + ", times turned back " +
            std::to_string(stats.getBacktracks()),
        "  EI collected " + std::to_string(stats.getEmotionalIntelligenceCollected()) + ", spent " +
            std::to_string(stats.getEmotionalIntelligenceSpent()),
        "  R collected " + std::to_string(stats.getResilienceCollected()) + ", spent " +
            std::to_string(stats.getResilienceSpent()),
        "  Health lost " + std::to_string(stats.getDamageTaken()) + ", recovered " +
            std::to_string(stats.getHealingReceived()) + ", hazards " + std::to_string(stats.getHazardsHit()) +
            ", strikes " + std::to_string(stats.getStrikesTaken()) + ", collapses " + std::to_string(stats.getCollapses()),
        "  Obstacles cleared " + std::to_string(stats.getObstaclesCleared()) + ":",
    };
    for (int type = Obstacle::kMinType; type <= Obstacle::kMaxType; ++type) {
        std::string name = game.getEnvironment().getObstacleName(type);
        if (name.empty()) {
            continue; // This world's data does not use the type
        }
        lines.push_back("    " + padRight(std::to_string(type), 3) +
                        padRight(std::string(1, game.getEnvironment().getObstacleSymbol(type)) + " " + name, 25) +
                        std::to_string(stats.getObstaclesCleared(type)));
    }
    lines.push_back("Achievements");
    for (int i = 0; i < static_cast<int>(Achievement::Count); ++i) {
        Achievement achievement = static_cast<Achievement>(i);
        lines.push_back(std::string("  [") + (stats.hasAchievement(achievement) ? 'x' : ' ') + "] " +
                        PlayerStats::achievementName(achievement) + " - " +
                        PlayerStats::achievementDescription(achievement));
    }
    lines.push_back("");
    lines.push_back(returnHint(game, Command::ShowStats));
    return lines;
}

std::vector<std::string> renderBestiary(const Gauntlet& game) {
    const Environment& environment = game.getEnvironment();
    std::vector<std::string> lines = {"Bestiary (obstacles fill in as you meet them)"};
    for (int type = Obstacle::kMinType; type <= Obstacle::kMaxType; ++type) {
        std::string name = environment.getObstacleName(type);
        if (name.empty()) {
            continue;
        }
        if (!game.getStats().hasSeen(type)) {
            lines.push_back("  " + padRight(std::to_string(type), 3) + "? ???  (not met yet)");
            continue;
        }
        int ei = Obstacle::requiredEmotionalIntelligenceFor(type);
        int r = Obstacle::requiredResilienceFor(type);
        // Look up a description from any obstacle of this type.
        std::string description;
        for (const auto& obstacle : environment.getAllObstacles()) {
            if (obstacle->getType() == type) {
                description = obstacle->getDescription();
                break;
            }
        }
        lines.push_back("  " + padRight(std::to_string(type), 3) + environment.getObstacleSymbol(type) + " " + name +
                        "  needs " + std::to_string(ei) + " EI" + (r > 0 ? " + " + std::to_string(r) + " R" : "") +
                        ", strikes for " + std::to_string(Gauntlet::kStrikePerType * type) + ", cleared " +
                        std::to_string(game.getStats().getObstaclesCleared(type)));
        lines.push_back("       " + description);
    }
    lines.push_back("");
    lines.push_back(returnHint(game, Command::ShowBestiary));
    return lines;
}

std::vector<std::string> renderObstacleBoard(const Gauntlet& game) {
    const ObstacleBoard* board = game.getBoard();
    std::vector<std::string> lines;
    if (!board) {
        return lines;
    }
    // Three columns a tile: O can be solved now, # cannot yet, . is empty; [ ] is the cursor.
    int size = board->getSize();
    bool active = board->getFocus() == ObstacleBoard::Focus::Shape;
    lines.push_back("+" + std::string(size * 3, 'v') + "+  <- the side facing you");
    for (int y = 0; y < size; ++y) {
        std::string row = "|";
        for (int x = 0; x < size; ++x) {
            Position tile(x, y);
            char mark = board->isRemovable(tile) ? 'O'
                      : board->isMonitoring() && board->loosensFromAnotherSide(tile) ? 'o'
                      : board->hasBlock(tile) ? '#' : '.';
            bool here = active && board->getCursor() == tile;
            row += here ? '[' : ' ';
            row += mark;
            row += here ? ']' : ' ';
        }
        lines.push_back(row + "|");
    }
    lines.push_back("+" + std::string(size * 3, '-') + "+");
    return lines;
}

std::vector<std::string> renderWandGrid(const Gauntlet& game) {
    const ObstacleBoard* board = game.getBoard();
    std::vector<std::string> lines;
    if (!board) {
        return lines;
    }
    // [ ] is the wand a move will push with its row or column, and ( ) a cursor being repositioned.
    bool active = board->getFocus() == ObstacleBoard::Focus::Wands;
    lines.push_back("+" + std::string(ObstacleBoard::kWandColumns * 3, '-') + "+  wands");
    for (int y = 0; y < ObstacleBoard::kWandRows; ++y) {
        std::string row = "|";
        for (int x = 0; x < ObstacleBoard::kWandColumns; ++x) {
            Position tile(x, y);
            bool here = active && board->getWandCursor() == tile;
            bool steering = here && board->isSteering();
            row += steering ? '(' : here ? '[' : ' ';
            row += board->wandAt(tile);
            row += steering ? ')' : here ? ']' : ' ';
        }
        lines.push_back(row + "|");
    }
    lines.push_back("+" + std::string(ObstacleBoard::kWandColumns * 3, '-') + "+");
    return lines;
}

std::vector<std::string> renderJournal(const Gauntlet& game) {
    const Journal* journal = game.getJournal();
    std::vector<std::string> lines;
    if (!journal) {
        return lines;
    }
    const std::vector<JournalEntry>& entries = journal->getEntries();
    int boxes = Journal::boxesFor(journal->getCount());
    Journal::Layout layout = Journal::layoutFor(boxes);
    // Past the last screen, it shows the latest entries; every one stays in the database.
    size_t first = entries.size() > static_cast<size_t>(boxes) ? entries.size() - boxes : 0;
    int shown = static_cast<int>(entries.size() - first);
    lines.push_back("Journal: " + std::to_string(journal->getCount()) + " " +
                    (journal->getCount() == 1 ? "entry" : "entries") + ", " + std::to_string(boxes) + " boxes");
    int rows = (boxes + layout.columns - 1) / layout.columns;
    int selection = game.getJournalSelection();
    auto border = [&](int above, int below) {
        std::string line;
        for (int column = 0; column < layout.columns; ++column) {
            bool lit = (above >= 0 && above * layout.columns + column == selection) ||
                       (below < rows && below * layout.columns + column == selection);
            bool exists = (above >= 0 && above * layout.columns + column < boxes) ||
                          (below < rows && below * layout.columns + column < boxes);
            line += exists ? (lit ? "=" : "+") : " ";
            line += std::string(layout.inner_width, exists ? (lit ? '=' : '-') : ' ');
        }
        return line + "+";
    };
    for (int row = 0; row < rows; ++row) {
        lines.push_back(border(row - 1, row));
        for (int text_row = 0; text_row < layout.inner_height; ++text_row) {
            std::string line = "|";
            for (int column = 0; column < layout.columns; ++column) {
                int box = row * layout.columns + column;
                std::string text(layout.inner_width, ' ');
                if (box < shown) {
                    text = Journal::boxLines(entries[first + box], layout.inner_width, layout.inner_height)[text_row];
                }
                line += text + "|";
            }
            lines.push_back(line);
        }
    }
    lines.push_back(border(rows - 1, rows));
    lines.push_back("");
    if (game.isChoosingJournalFile()) {
        lines.push_back("Move your journal to (Enter moves it; Esc cancels; ~ is your home directory):");
        lines.push_back("  " + game.getJournalPathInput() + "_");
    } else if (game.isWritingJournal()) {
        if (!game.getJournalPrompt().empty()) {
            lines.push_back("Idea: " + game.getJournalPrompt());
        }
        lines.push_back("Today's entry (Enter starts a new line; Enter on a blank line saves; Esc discards):");
        lines.push_back("Double quotes cannot be used: your text is stored inside quotes in a CSV file.");
        std::string draft = game.getJournalDraft();
        size_t start = 0;
        while (true) {
            size_t end = draft.find('\n', start);
            bool last = end == std::string::npos;
            std::string line = last ? draft.substr(start) : draft.substr(start, end - start);
            lines.push_back("  " + line + (last ? "_" : ""));
            if (last) {
                break;
            }
            start = end + 1;
        }
    } else {
        if (!game.getJournalPrompt().empty()) {
            lines.push_back("Idea: " + game.getJournalPrompt());
            lines.push_back("Press Enter to write about it, or " + game.keyHint(Command::JournalIdea) + " for another.");
            lines.push_back("");
        }
        if (selection < shown) {
            const JournalEntry& entry = entries[first + selection];
            lines.push_back(entry.date + ":");
            for (const std::string& line : wrap(entry.body, kTextWidth - 2)) {
                lines.push_back("  " + line);
            }
        } else {
            lines.push_back("This box is empty.");
        }
        lines.push_back("");
        lines.push_back("Press Enter to write an entry. Move keys choose a box to read in full. " +
                        game.keyHint(Command::ShowJournal) + " closes.");
        lines.push_back(game.keyHint(Command::JournalIdea) + " suggests a question to write about.");
        lines.push_back(game.keyHint(Command::ExportJournal) + " exports every entry to a text file. " +
                        game.keyHint(Command::PrintJournal) + " prints them. " +
                        game.keyHint(Command::ChangeJournalFile) + " changes the journal's name and path.");
        lines.push_back("Kept in " + journal->getPath());
        int left = Journal::entriesToNextLife(journal->getCount());
        lines.push_back(journal->getCount() < boxes
            ? "Fill " + std::to_string(left) + " more " + (left == 1 ? "box" : "boxes") + " to earn a life and a bigger journal."
            : "Write " + std::to_string(left) + " more " + (left == 1 ? "entry" : "entries") + " to earn a life.");
    }
    const auto& messages = game.getMessageLog().getMessages();
    if (!messages.empty()) {
        lines.push_back("");
        lines.push_back("> " + messages.back());
    }
    return lines;
}

std::vector<std::string> renderHelp(const Gauntlet& game) {
    const Command commands[] = {
        Command::MoveNorthWest, Command::MoveNorth, Command::MoveNorthEast, Command::MoveWest,
        Command::MoveEast, Command::MoveSouthWest, Command::MoveSouth, Command::MoveSouthEast,
        Command::Wait, Command::Look, Command::Dash, Command::Clear, Command::Pause, Command::ShowInventory,
        Command::ShowStats, Command::ShowBestiary, Command::ShowHelp, Command::ShowJournal, Command::Save, Command::Load,
        Command::EnterCode, Command::EnterObstacle, Command::NewGame, Command::Quit,
    };
    std::vector<std::string> lines = {
        "Controls",
        "  Walk onto E (Emotional Intelligence) and R (Resilience) tiles to collect them.",
        "  Clear a room's obstacles in the order listed, standing next to each one;",
        "  clearing spends what it needs and brings new E and R for the next.",
        "  Each obstacle type has its own symbol. The door (^) opens when all are cleared;",
        "  step through the wall it is on. The v in the wall leads back a room.",
        "  Every move costs 1 health (2 while shaken), and ':' hazards cost more.",
        "  Clearing an obstacle restores 5 + 2 per type. Attempting one unprepared",
        "  makes it strike back and leaves you shaken; wait to breathe it off.",
        "  At 0 health you collapse and lose a life, and the room starts over with its",
        "  equipment closer to the door (hardcore: the run ends). You start with 5 lives;",
        "  below 5, one returns every 30 minutes, even in a saved game while it is closed.",
        "  With none left, play waits for one. A bonus code gives unlimited lives for a time.",
        "  From room 44, every fifth room has X obstacles you can step inside, with no EI or R",
        "  and no health cost. A move pushes a row or column of wands, wrapping round. Four in",
        "  a row builds a skill: problem solving removes a block facing you that does not",
        "  split the shape; reframing turns the shape. More skills appear in later rooms.",
        "  J opens your journal, here or inside an obstacle. Each filled screen earns a life.",
"  Journal entries cannot contain double quotes: they are stored quoted in a CSV file.",
        "",
    };
    for (Command command : commands) {
        std::string keys;
        for (char key : game.getKeyBindings().keysFor(command)) {
            keys += keys.empty() ? std::string(1, key) : std::string(" ") + key;
        }
        lines.push_back("  " + padRight(keys.empty() ? "-" : keys, 6) + KeyBindings::commandName(command));
    }
    lines.push_back("  Arrow keys and Home/End/PgUp/PgDn also move.");
    lines.push_back("");
    lines.push_back(returnHint(game, Command::ShowHelp));
    return lines;
}

std::vector<StyledLine> renderStyledScreen(const Gauntlet& game) {
    switch (game.getView()) {
        case GameView::Inventory: return plain(renderInventory(game));
        case GameView::Stats:     return plain(renderStats(game));
        case GameView::Bestiary:  return plain(renderBestiary(game));
        case GameView::Help:      return plain(renderHelp(game));
        case GameView::Journal:   return plain(renderJournal(game));
        case GameView::Room:      break;
    }

    if (const ObstacleBoard* board = game.getBoard()) {
        const Player& player = game.getPlayer();
        std::vector<std::string> left = renderObstacleBoard(game);
        append(left, renderWandGrid(game));
        bool on_wands = board->getFocus() == ObstacleBoard::Focus::Wands;
        const std::map<char, Command> keys = {
            {ObstacleBoard::kReframingWand, Command::Dash},
            {ObstacleBoard::kSolvingWand, Command::Clear},
            {ObstacleBoard::kThoughtRecordWand, Command::ThoughtRecord},
            {ObstacleBoard::kSelfMonitoringWand, Command::SelfMonitor},
            {ObstacleBoard::kPerspectiveWand, Command::TakePerspective},
            {ObstacleBoard::kMindfulnessWand, Command::Mindfulness},
        };
        std::vector<std::string> info = {
            "Inside " + game.getBoardObstacle()->getLabel() + ", Room " + std::to_string(game.getCurrentRoomNumber()),
            "Health " + healthBar(player.getHealth(), player.getMaxHealth()) + " " + std::to_string(player.getHealth()) +
                "/" + std::to_string(player.getMaxHealth()) + " (nothing here costs any)",
            "Blocks left " + std::to_string(board->getBlocksLeft()),
            "Four in a row builds a skill by " +
                std::to_string(game.getWorld().difficultyFor(game.getCurrentRoomNumber()).uses_per_line) + ":",
        };
        for (const SkillRecord& skill : game.getWorld().skills) {
            bool here = board->getWandKinds().find(skill.symbol) != std::string::npos;
            if (here || game.getSkill(skill.symbol) > 0) {
                info.push_back("  " + std::string(1, skill.symbol) + " " + padRight(skill.name, 19) +
                               padRight(std::to_string(game.getSkill(skill.symbol)), 3) + "key " + game.keyHint(keys.at(skill.symbol)));
            }
        }
        info.push_back("");
        info.push_back(game.keyHint(Command::Look) + (on_wands ? " Work on the shape" : " Work on the wands"));
        if (on_wands) {
            info.push_back(game.keyHint(Command::Clear) + (board->isSteering() ? " Go back to pushing" : " Reposition without pushing"));
        }
        info.push_back(game.keyHint(Command::EnterObstacle) + " Step out; it stays as you left it");
        info.push_back(game.keyHint(Command::Save) + " Save; loading it returns you to the room");
        info.push_back(game.keyHint(Command::ShowJournal) + " Journal");
        std::vector<StyledLine> board_lines = plain(sideBySide(left, info));
        size_t left_width = 0;
        for (const std::string& line : left) {
            left_width = std::max(left_width, line.size());
        }
        for (size_t row = 0; row < left.size() && row < board_lines.size(); ++row) {
            for (size_t column = 1; column + 1 < left[row].size(); ++column) {
                char tile = board_lines[row].text[column];
                board_lines[row].paint(column, column + 1, tile == 'O' ? ConsoleColor::Green
                                                         : tile == 'o' ? ConsoleColor::Yellow
                                                         : tile == '#' ? ConsoleColor::Red
                                                         : tile == ObstacleBoard::kReframingWand ? ConsoleColor::Cyan
                                                         : tile == ObstacleBoard::kSolvingWand ? ConsoleColor::Yellow
                                                         : tile == ObstacleBoard::kThoughtRecordWand ? ConsoleColor::Green
                                                         : tile == ObstacleBoard::kSelfMonitoringWand ? ConsoleColor::Magenta
                                                         : tile == ObstacleBoard::kPerspectiveWand ? ConsoleColor::Blue
                                                         : tile == ObstacleBoard::kMindfulnessWand ? ConsoleColor::White
                                                         : tile == '[' || tile == ']' || tile == '(' || tile == ')' ? ConsoleColor::White
                                                                                                                    : ConsoleColor::Default);
            }
        }
        board_lines[1].paint(left_width + kGap.size(), board_lines[1].text.size(), healthColor(player.getHealth(), player.getMaxHealth()));
        board_lines.emplace_back("");
        board_lines.emplace_back("Objective: " + game.getObjective());
        board_lines.emplace_back("");
        const auto& messages = game.getMessageLog().getMessages();
        const auto& tones = game.getMessageLog().getTones();
        for (size_t i = 0; i < messages.size(); ++i) {
            std::string text = "> " + messages[i];
            board_lines.emplace_back(text);
            board_lines.back().paint(0, text.size(), toneColor(tones[i]));
        }
        return board_lines;
    }

    std::vector<std::string> room = renderRoom(game);
    std::vector<std::string> panel = renderStatus(game);
    const size_t health_line = 2;
    const size_t status_line = 8;
    const size_t lives_line = 9;
    panel.push_back("");
    append(panel, renderObstacles(game));
    std::vector<StyledLine> lines = plain(sideBySide(room, panel));
    const size_t room_width = room.front().size();
    const size_t panel_column = room_width + kGap.size();

    // Room grid: each kind of thing in its own colour
    std::set<char> obstacle_symbols;
    for (int type = Obstacle::kMinType; type <= Obstacle::kMaxType; ++type) {
        if (char symbol = game.getEnvironment().getObstacleSymbol(type)) {
            obstacle_symbols.insert(symbol);
        }
    }
    for (size_t row = 1; row + 1 < room.size(); ++row) {
        for (size_t column = 1; column + 1 < room_width; ++column) {
            char tile = lines[row].text[column];
            ConsoleColor color = tile == '@' ? ConsoleColor::White
                               : tile == 'E' ? ConsoleColor::Cyan
                               : tile == 'R' ? ConsoleColor::Green
                               : tile == ':' ? ConsoleColor::Magenta
                               : tile == WorldData::kEnterableSymbol ? ConsoleColor::Cyan
                               : obstacle_symbols.count(tile) ? ConsoleColor::Red
                               : ConsoleColor::Default;
            lines[row].paint(column, column + 1, color);
        }
    }
    const Player& player = game.getPlayer();
    lines[health_line].paint(panel_column, std::string::npos, healthColor(player.getHealth(), player.getMaxHealth()));
    if (player.hasStatus(StatusEffect::Shaken)) {
        lines[status_line].paint(panel_column, std::string::npos, ConsoleColor::Yellow);
    }

    if (game.hasUnlimitedLives()) {
        lines[lives_line].paint(panel_column, std::string::npos, ConsoleColor::Green);
    } else if (!game.getOptions().hardcore && game.getLives() < Gauntlet::kMaxLives) {
        lines[lives_line].paint(panel_column, std::string::npos, game.getLives() <= 1 ? ConsoleColor::Red : ConsoleColor::Yellow);
    }

    auto add = [&lines](const std::string& text, ConsoleColor color = ConsoleColor::Default) {
        lines.emplace_back(text);
        lines.back().paint(0, text.size(), color);
    };
    add("");
    for (const std::string& line : wrap(game.getCurrentRoom()->getDescription(), kTextWidth)) {
        add(line);
    }
    add("");
    std::vector<std::string> map = renderMiniMap(game);
    add(map.front());
    for (size_t i = 1; i < map.size(); ++i) {
        lines.emplace_back(map[i]);
        for (size_t column = 4; column < map[i].size(); ++column) {
            char room_mark = map[i][column];
            lines.back().paint(column, column + 1, room_mark == '#' ? ConsoleColor::Green
                                                 : room_mark == '@' ? ConsoleColor::White
                                                 : room_mark == WorldData::kEnterableSymbol ? ConsoleColor::Cyan : ConsoleColor::Red);
        }
    }
    add("");
    add("Objective: " + game.getObjective(), game.getState() == GameState::Defeated || game.getState() == GameState::OutOfLives ? ConsoleColor::Red
                                           : game.getState() == GameState::Completed ? ConsoleColor::Green
                                                                                     : ConsoleColor::Default);
    add("");
    const auto& messages = game.getMessageLog().getMessages();
    const auto& tones = game.getMessageLog().getTones();
    for (size_t i = 0; i < messages.size(); ++i) {
        add("> " + messages[i], toneColor(tones[i]));
    }
    add("");
    add("Press " + game.keyHint(Command::ShowHelp) + " for help.");
    return lines;
}

std::vector<std::string> renderScreen(const Gauntlet& game) {
    std::vector<std::string> lines;
    for (const StyledLine& line : renderStyledScreen(game)) {
        lines.push_back(line.text);
    }
    return lines;
}

} // namespace Hud

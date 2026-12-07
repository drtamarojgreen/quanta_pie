#ifndef GAUNTLET_H
#define GAUNTLET_H

#include <deque>
#include <functional>
#include <istream>
#include <map>
#include <memory>
#include <ostream>
#include <set>
#include <string>

#include "Environment.h"
#include "Journal.h"
#include "ObstacleBoard.h"
#include "MessageLog.h"
#include "RoomLayout.h"
#include "WorldData.h"
#include "../players/Background.h"
#include "../players/KeyBindings.h"
#include "../players/Player.h"
#include "../players/PlayerStats.h"

/**
 * @enum GameState
 * @brief The engine's state machine. Looking and Dashing wait for a direction;
 *        the slot states wait for a slot number.
 */
enum class GameState {
    Playing,
    Looking,
    Dashing,
    ChoosingSaveSlot,
    ChoosingLoadSlot,
    EnteringCode, // Typing a bonus code; keys are text until Enter
    InObstacle,   // Inside an obstacle, on its board; moves steer the cursor
    Paused,
    OutOfLives, // Every life is spent: play waits for one to come back
    Completed,
    Defeated // Hardcore only: the run is over
};

/**
 * @enum GameView
 * @brief Which screen the HUD should draw. Views never change the game world.
 */
enum class GameView {
    Room,
    Inventory,
    Stats,
    Bestiary,
    Help,
    Journal
};

/**
 * @enum Ending
 * @brief How a run finished, chosen by how it was played.
 */
enum class Ending {
    None,        // Still playing
    Unbroken,    // Every room cleared without collapsing
    RisingAgain, // Every room cleared after collapsing at least once
    Rest         // Collapsed on hardcore
};

enum class GameEventType {
    RoomEntered,
    PickedUp,
    InventoryFull,
    Blocked,
    Cleared,
    CannotClear,
    EquipmentSpawned,
    Struck,      // An obstacle struck back; amount is the health lost
    HazardHit,   // amount is the health lost
    Healed,      // amount is the health gained
    StatusChanged,
    Dashed,
    Collapsed,
    OutOfLives,
    LivesRegained, // amount is the lives gained
    RoomRestarted,
    BonusCodeAccepted, // amount is the minutes of unlimited lives
    BonusCodeRejected,
    BonusExpired,
    ObstacleEntered,
    ObstacleLeft,
    ObstacleReframed,
    ObstacleSolved,
    ObstacleDismantled,
    SkillBuilt,
    SkillIntroduced,
    JournalSaved,
    JournalReward, // amount is the lives gained
    JournalFailed,
    JournalExported,
    JournalPrinted,
    JournalMoved,
    JournalRecovered,
    Autosaved,
    AutosaveFailed,
    Defeated,
    Looked,
    Waited,
    Paused,
    Resumed,
    Prompt,
    Ignored,
    Saved,
    SaveFailed,
    Loaded,
    LoadFailed,
    AchievementUnlocked,
    Tip,
    Completed
};

struct GameEvent {
    GameEventType type;
    std::string message;
    int amount = 0;
};

/**
 * @struct GameOptions
 * @brief Choices made before a run starts (normally from config.txt or the welcome screen).
 */
struct GameOptions {
    std::string save_directory = ".";
    std::string journal_file;      // From config.txt: always keep the journal here. Empty: the home directory decides
    std::string home_directory;    // Empty: the player's real home directory
    Background background = Background::Balanced;
    bool hardcore = false; // Collapsing ends the run and deletes its save
    bool tutorial = true;  // Show one-time tips as new mechanics come up
};

/**
 * @class Gauntlet
 * @brief Runs a playthrough of an Environment: input, rules, events, objectives and save/load.
 *
 * The world comes from the CSV tables in a data directory (normally "sql"); it is read once
 * and rebuilt from memory for a new game or a loaded save.
 *
 * Input arrives as keys (through KeyBindings) or Commands. Every notable outcome is
 * queued as a GameEvent for frontends and also written to the MessageLog for the HUD.
 * A room's obstacles are the enemies: they are cleared one at a time, in order, and the
 * door opens when the last one is gone. Every move costs health; clearing an
 * obstacle restores some, and attempting one unprepared makes it strike back. At 0 health
 * the player collapses: the room starts over with full health, one life fewer and its
 * equipment nearer the door, or the run ends on hardcore. Below the maximum, one life returns
 * every 30 minutes of real time, even while the game is closed; with none left, play waits
 * for the next one. A bonus code gives unlimited lives for 15 or 30 minutes. Some obstacles
 * can also be entered and dismantled on a board of their own (see ObstacleBoard).
 */
class Gauntlet {
public:
    static const std::string kDefaultDataDirectory;
    static constexpr int kSaveSlots = 3;
    static constexpr int kStepCost = 1;        // Health per move
    static constexpr int kShakenStepCost = 2;  // Health per move while shaken
    static constexpr int kHealBase = 5;        // Clearing a type-t obstacle heals kHealBase + kHealPerType * t
    static constexpr int kHealPerType = 2;
    static constexpr int kStrikePerType = 2;   // An unprepared attempt at a type-t obstacle costs 2t health
    static constexpr int kShakenTurns = 5;
    static constexpr int kDashDistance = 2;
    static constexpr int kCollapseScorePenalty = 25;
    static constexpr int kMaxLives = 5;        // A run starts with this many, and time alone returns no more
    static constexpr long long kLifeRegenMilliseconds = 30 * 60 * 1000; // One life back per 30 minutes below the maximum

    using Clock = std::function<long long()>; // Milliseconds since any fixed point

    /**
     * @throws WorldDataError if the data directory's tables are missing or invalid.
     */
    explicit Gauntlet(const std::string& data_directory = kDefaultDataDirectory,
                      const GameOptions& options = GameOptions());
    explicit Gauntlet(const WorldData& world, const GameOptions& options = GameOptions());

    void newGame(); // With the current options
    void newGame(const GameOptions& options);
    const GameOptions& getOptions() const;

    bool handleKey(char key);       // Returns true if the key's command took effect
    bool execute(Command command);  // Returns true if the command took effect

    GameState getState() const;
    GameView getView() const;
    bool isQuitRequested() const;
    Ending getEnding() const;
    static std::string endingTitle(Ending ending);
    std::string getEndingText() const;

    const Environment& getEnvironment() const;
    const Player& getPlayer() const;
    const PlayerStats& getStats() const;
    const MessageLog& getMessageLog() const;
    KeyBindings& getKeyBindings();
    const KeyBindings& getKeyBindings() const;

    int getRoomCount() const;
    int getCurrentRoomNumber() const;
    std::string getRoomTitle(int room_number) const; // e.g. "Room 13: Ember Corridor III"
    Room* getCurrentRoom() const;
    const RoomLayout& getCurrentLayout() const;
    Obstacle* getActiveObstacle() const; // The current room's next obstacle; nullptr once it is clear
    std::string doorSide() const;        // The wall the current room's door is on, e.g. "north"

    int getDashCooldown() const;      // Turns until the dash can be used; 0 when ready
    int getLastHealthChange() const;  // Health gained (+) or lost (-) by the last action
    long long getElapsedMilliseconds() const; // Play time, not counting pauses
    void setClock(Clock clock);       // For tests; defaults to a steady wall clock
    using Printer = std::function<std::string(const std::string& file)>; // Returns what went wrong, or nothing
    void setPrinter(Printer printer); // For tests; defaults to the system's printer
    void setWallClock(Clock clock);   // For tests; defaults to the system clock, so lives return between sessions
    int getLives() const;
    std::string getNextLifeCountdown() const; // e.g. "29:40"; empty at the maximum
    bool hasUnlimitedLives() const;           // A bonus code is running: collapsing costs no life
    std::string getUnlimitedCountdown() const; // e.g. "14:32"; empty when no bonus is running
    const std::string& getCodeInput() const;  // What has been typed so far while entering a code
    bool redeemCode(const std::string& code); // Applies a bonus code; false if it is unknown, used or not allowed
    const Journal* getJournal() const;        // Opened the first time the journal screen is; nullptr before
    int getJournalSelection() const;          // The box the journal's cursor is on, counting along the rows
    bool isWritingJournal() const;
    std::string journalExportPath() const;    // Where exporting today would write
    const std::string& getJournalDraft() const;
    std::string getJournalPrompt() const;     // The idea question showing, if any
    bool isChoosingJournalFile() const;
    const std::string& getJournalPathInput() const;
    const ObstacleBoard* getBoard() const;    // The board being played; nullptr outside an obstacle
    const Obstacle* getBoardObstacle() const; // The obstacle that board is inside
    int getSkill(char wand) const;            // Uses built up of the skill with that wand symbol
    const WorldData& getWorld() const;
    char symbolFor(int room_number, const Obstacle* obstacle) const; // Its map marker, distinct if it can be entered
    bool hasBoard(int room_number, const Obstacle* obstacle) const; // Whether that obstacle can be entered

    std::string describe(Direction direction) const; // What lies one tile away, without moving
    std::string getObjective() const;                // The current goal, in words
    std::string keyHint(Command command) const;      // e.g. "'f'", for messages

    bool pollEvent(GameEvent& event); // Pops the oldest pending event; false when none are left

    std::string slotPath(int slot) const; // The save file for slot 1..kSaveSlots
    int getCurrentSlot() const;           // The slot last saved to or loaded from; 0 if none
    static constexpr long long kAutosaveMilliseconds = 5 * 60 * 1000;
    bool tick();                          // Does whatever is due with time alone; true if there is anything new to show
    bool autosave();                      // Saves progress and any unfinished journal entry now, in one safe step each
    std::string autosavePath() const;
    bool hasAutosave() const;
    bool loadAutosave();
    bool saveToSlot(int slot);
    bool loadFromSlot(int slot);
    bool save(std::ostream& out) const;
    bool load(std::istream& in); // Leaves the game untouched and returns false if the data is invalid
    bool saveToFile(const std::string& path) const;
    bool loadFromFile(const std::string& path);

private:
    static constexpr size_t kMaxPendingEvents = 256;
    static constexpr long long kNoLifeTimer = -1;
    static constexpr int kMostLivesInASave = 100000; // Journal entries keep earning lives, so there is no real limit

    WorldData world;
    int room_count;
    GameOptions options;
    std::unique_ptr<Environment> environment;
    std::unique_ptr<Player> player;
    KeyBindings bindings;
    PlayerStats stats;
    MessageLog log;
    std::deque<GameEvent> events;
    GameState state;
    GameState resume_state; // Where a slot prompt returns to
    GameView view;
    Ending ending;
    int current_room;
    int current_slot;
    int dash_cooldown;
    int health_change;
    bool quit_requested;
    Clock clock;
    long long last_tick;
    Clock wall_clock;
    int lives;
    long long life_timer_start; // When the wall clock started counting to the next life; kNoLifeTimer at the maximum
    long long unlimited_until;  // When the wall clock ends a bonus code's unlimited lives; 0 if none is running
    std::set<std::string> used_codes; // Each code works once per run
    std::string code_input;
    std::unique_ptr<Journal> journal;
    int journal_selection;
    bool journal_writing;
    bool journal_print_pending; // P has been pressed once, and needs pressing again to print
    bool journal_choosing_file;
    std::string journal_path_input;
    int journal_prompt; // Which idea question is showing; -1 for none
    long long last_autosave;
    bool autosave_failing; // The player has been told; said again only once it works, then fails again
    Printer printer;
    std::string journal_draft;
    std::map<std::pair<int, int>, ObstacleBoard> boards; // Every board started so far, as it was left, by (room, sequence)
    ObstacleBoard* board;      // The one being played, in boards; nullptr outside an obstacle
    Obstacle* board_obstacle;
    std::map<char, int> skills; // Uses built up, by wand symbol; they last for the whole run

    bool step(Direction direction);
    bool dash(Direction direction);
    bool changeRoom(const std::string& exit);
    void moveTo(const Position& position);
    bool blocked(const std::string& message);
    Obstacle* obstacleAt(const Position& position) const; // An uncleared obstacle on that tile, if any
    void collectAt(const Position& position);
    bool wait();
    bool clearObstacle();
    void completeClear(Obstacle* obstacle, int ei, int r, const std::string& opening);
    bool enterObstacle();
    bool boardCommand(Command command, bool is_move, Direction direction);
    void leaveBoard();
    void forgetBoards(int room_number);
    bool openJournal();
    bool exportJournal();
    bool printJournal();
    std::string journalHome() const;
    std::string journalFile() const;
    void journalFileKey(char key);
    void moveJournal(const std::string& typed);
    std::string journalDraftPath() const;
    void forgetJournalDraft();
    void forgetAutosave();
    bool journalCommand(Command command);
    void journalWritingKey(char key);
    void saveJournalEntry();
    void selectNextEmptyBox();
    bool spendSkill(char wand);
    bool finishBoardIfDismantled();
    void payMove();
    void loseHealth(int amount);
    void endTurn();
    void checkCollapse();
    void finish();
    bool chooseSlot(int slot);
    void enterRoom(int room_number, const Position& arrival);
    void tip(int which);
    bool timerRunning() const;
    void updateTimer();
    void updateLives();
    void restartCurrentRoom();
    void handleCodeKey(char key);
    void emit(GameEventType type, const std::string& message, int amount = 0);
};

#endif // GAUNTLET_H

#ifndef WORLD_DATA_H
#define WORLD_DATA_H

#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "RoomLayout.h"
#include "../objects/Equipment.h"

/**
 * @class WorldDataError
 * @brief Thrown when the world data is missing or inconsistent. The message names the file and row.
 */
class WorldDataError : public std::runtime_error {
public:
    explicit WorldDataError(const std::string& message) : std::runtime_error(message) {}
};

struct SkillRecord {
    char symbol = 0;     // Its wand, and the key that uses it unless it has one of its own
    std::string name;
    int first_room = 1;  // Its wands appear on boards from this room on
    std::string description;
};

struct BoardDifficulty {
    int from_room = 1;
    int pushes_to_line = 1; // Every grid dealt takes at least this many pushes to make a line
    int uses_per_line = 3;  // Uses of a skill that a line earns
};

struct RoomRecord {
    int id = 0;
    std::string name;
    std::string description;
    int layout_id = 0;
    std::vector<int> obstacle_types; // In clearing order, from gauntlet_room_obstacles.csv
};

struct LayoutRecord {
    int id = 0;
    std::string name;
    RoomLayout layout; // Points are ordered by slot: ei_spawns[0] and obstacle_points[0] are slot 1
};

struct ExitRecord {
    int id = 0;
    int from_room_id = 0;
    int to_room_id = 0;
    std::string direction;
    std::string description;
};

struct ObstacleRecord {
    int type = 0;
    char symbol = 0; // Drawn on the map; unique to the type
    std::string name;
    std::string description;
};

struct EquipmentRecord {
    int id = 0;
    EquipmentKind kind = EquipmentKind::EmotionalIntelligence;
    int slot = 0; // The nth piece of this kind a room needs
    std::string name;
    std::string description;
};

/**
 * @struct WorldData
 * @brief The rooms and locations of the gauntlet, as loaded from the CSV tables in sql/.
 *
 * Tables (see sql/game_data.sql for the schema):
 *   gauntlet_rooms.csv            room_id,name,description,layout_id
 *   gauntlet_room_obstacles.csv   room_obstacle_id,room_id,sequence,obstacle_type
 *   gauntlet_layouts.csv          layout_id,name,width,height,door_x,door_y,door_side,entry_x,entry_y,entry_side
 *   gauntlet_layout_rows.csv      layout_id,row,tiles
 *   gauntlet_spawn_points.csv     spawn_point_id,layout_id,kind,slot,x,y
 *   gauntlet_restart_spawn_points.csv  restart_spawn_point_id,layout_id,restart,kind,slot,x,y
 *   gauntlet_obstacle_points.csv  obstacle_point_id,layout_id,slot,x,y
 *   gauntlet_hazards.csv          hazard_id,layout_id,x,y,damage,name,description
 *   gauntlet_exits.csv            exit_id,from_room_id,to_room_id,direction,description
 *   gauntlet_obstacles.csv        obstacle_type,symbol,name,description
 *   gauntlet_equipment.csv        equipment_id,kind,slot,name,description
 *   gauntlet_bonus_codes.csv      code,minutes
 *   gauntlet_obstacle_boards.csv  room_id,sequence,row,tiles
 *   gauntlet_skills.csv           symbol,name,first_room,description
 *   gauntlet_board_difficulty.csv from_room,pushes_to_line,uses_per_line
 *   journal_prompts.csv           prompt_id,prompt
 */
struct WorldData {
    static const char* const kRoomsFile;
    static const char* const kRoomObstaclesFile;
    static const char* const kLayoutsFile;
    static const char* const kLayoutRowsFile;
    static const char* const kSpawnPointsFile;
    static const char* const kRestartSpawnPointsFile;
    static const char* const kBonusCodesFile;
    static const char* const kObstacleBoardsFile;
    static const char* const kSkillsFile;
    static const char* const kBoardDifficultyFile;
    static const char* const kJournalPromptsFile;
    static const char* const kObstaclePointsFile;
    static const char* const kHazardsFile;
    static const char* const kExitsFile;
    static const char* const kObstaclesFile;
    static const char* const kEquipmentFile;

    std::vector<RoomRecord> rooms; // Sorted, so rooms[i].id == i + 1
    std::map<int, LayoutRecord> layouts;
    std::vector<ExitRecord> exits;
    std::map<int, ObstacleRecord> obstacles; // By obstacle type
    std::map<int, EquipmentRecord> ei_equipment; // By slot
    std::map<int, EquipmentRecord> r_equipment;  // By slot
    std::map<std::string, int> bonus_codes; // Upper-case code -> minutes of unlimited lives
    std::map<std::pair<int, int>, std::vector<std::string>> obstacle_boards; // (room, sequence) -> the shape inside
    std::vector<SkillRecord> skills; // In the order they are introduced
    std::vector<BoardDifficulty> board_difficulty; // By from_room, rising
    std::vector<std::string> journal_prompts; // The journal's idea questions, by prompt_id

    BoardDifficulty difficultyFor(int room_number) const;

    std::string wandKindsFor(int room_number) const; // The wand symbols on that room's boards
    const SkillRecord* skillFor(char symbol) const;

    /**
     * @brief Reads and validates every table in a directory.
     * @throws WorldDataError if a file is missing, a row is malformed or the data is inconsistent.
     */
    static WorldData loadFromDirectory(const std::string& directory);

    /**
     * @brief Checks that every room can be built and played.
     * @throws WorldDataError describing the first problem found.
     */
    void validate() const;

    const EquipmentRecord& equipmentFor(EquipmentKind kind, int slot) const;

    static constexpr size_t kMaxBonusCodeLength = 16;

    // Characters the map already uses, so no obstacle may take them as its symbol
    static const char* const kReservedSymbols;
    static constexpr char kEnterableSymbol = 'X'; // Drawn for any obstacle that can be entered
};

#endif // WORLD_DATA_H

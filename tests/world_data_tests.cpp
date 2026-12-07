#include "TestRunner.h"
#include "TestData.h"
#include "../src/CSVParser.h"
#include "../src/environments/WorldData.h"
#include "../src/objects/Obstacle.h"
#include "../src/environments/Environment.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace {

// Loads a world and returns the WorldDataError message, or "" if it loaded.
std::string loadError(const std::string& directory) {
    try {
        WorldData::loadFromDirectory(directory);
    } catch (const WorldDataError& error) {
        return error.what();
    }
    return "";
}

bool contains(const std::string& text, const std::string& part) {
    if (text.find(part) == std::string::npos) {
        std::cerr << "Expected \"" << part << "\" in \"" << text << "\"" << std::endl;
        return false;
    }
    return true;
}

} // namespace

// Test case: quoted fields, escaped quotes and Windows line endings
bool testCSVParser_QuotesAndLineEndings() {
    std::vector<std::string> fields = CSVParser::split("1,\"a, b\",\"say \"\"hi\"\"\",", ',');
    ASSERT_EQ(fields.size(), 4u);
    ASSERT_EQ(fields[1], "a, b");
    ASSERT_EQ(fields[2], "say \"hi\"");
    ASSERT_EQ(fields[3], "");

    std::string directory = writeWorld("csv", {{"table.csv", "id,name\r\n1,\"x\"\r\n"}});
    std::vector<std::vector<std::string>> rows = CSVParser::readCSV(directory + "/table.csv");
    ASSERT_EQ(rows.size(), 2u);
    ASSERT_EQ(rows[0][1], "name");
    ASSERT_EQ(rows[1][1], "x");
    ASSERT_TRUE(CSVParser::readCSV(directory + "/missing.csv").empty());
    std::filesystem::remove_all(directory);
    return true;
}

// Test case: the shipped tables in sql/ describe 100 rooms of increasing difficulty
bool testWorldData_LoadsShippedTables() {
    WorldData data = WorldData::loadFromDirectory(kSqlDir);
    ASSERT_EQ(data.rooms.size(), 100u);

    std::set<std::string> room_names;
    size_t previous_count = 0;
    for (size_t i = 0; i < data.rooms.size(); ++i) {
        const RoomRecord& room = data.rooms[i];
        ASSERT_EQ(room.id, static_cast<int>(i) + 1);
        ASSERT_TRUE(!room.description.empty());
        ASSERT_TRUE(room.obstacle_types.size() >= previous_count);
        previous_count = room.obstacle_types.size();
        int cost = 0;
        for (int type : room.obstacle_types) {
            cost += type; // A type-t obstacle needs t EI+R in total
        }
        ASSERT_EQ(cost, room.id);
        room_names.insert(room.name);
    }
    ASSERT_EQ(room_names.size(), 100u);
    ASSERT_TRUE(data.rooms[0].obstacle_types == std::vector<int>{1});
    ASSERT_TRUE(data.rooms[56].obstacle_types == std::vector<int>({7, 7, 7, 7, 7, 7, 7, 8}));
    ASSERT_TRUE(data.rooms[99].obstacle_types == std::vector<int>(10, 10));
    ASSERT_EQ(data.rooms[0].name, "Hall of Echoes I");
    ASSERT_EQ(data.rooms[99].name, "Summit of Embers X");

    std::set<std::string> obstacle_names;
    std::set<char> symbols;
    for (const auto& [type, obstacle] : data.obstacles) {
        obstacle_names.insert(obstacle.name);
        symbols.insert(obstacle.symbol);
    }
    ASSERT_EQ(obstacle_names.size(), 10u); // Ten distinct obstacles...
    ASSERT_EQ(symbols.size(), 10u);        // ...each drawn with its own symbol
    ASSERT_EQ(data.obstacles.at(5).symbol, '&');
    ASSERT_EQ(data.obstacles.at(1).name, "Self-Doubt");
    ASSERT_EQ(data.obstacles.at(10).name, "Burnout");

    ASSERT_EQ(data.layouts.size(), 100u);
    const RoomLayout& layout = data.layouts.at(1).layout;
    ASSERT_EQ(layout.width, 13);
    ASSERT_EQ(layout.height, 7);
    ASSERT_TRUE(layout.door == Position(6, 0));
    ASSERT_TRUE(layout.entry == Position(6, 6));
    ASSERT_EQ(layout.ei_spawns.size(), 5u);
    ASSERT_EQ(layout.r_spawns.size(), 5u);
    ASSERT_TRUE(layout.door_side == Direction::North);
    ASSERT_TRUE(layout.entry_side == Direction::South);
    ASSERT_EQ(layout.rows.size(), 7u);
    ASSERT_TRUE(!layout.contains({0, 0})); // A cut corner
    ASSERT_TRUE(layout.contains({6, 3}));
    ASSERT_EQ(data.layouts.at(100).layout.obstacle_points.size(), 9u); // Room 100's ten obstacles
    ASSERT_TRUE(layout.obstacle_points.empty()); // Room 1's only obstacle stands on the door
    ASSERT_EQ(layout.hazards.size(), 3u);
    ASSERT_TRUE(layout.hazardAt({6, 5}) != nullptr);
    ASSERT_EQ(layout.hazardAt({6, 5})->damage, 3);
    ASSERT_EQ(layout.hazardAt({6, 5})->name, "Rumination Loop");
    ASSERT_TRUE(layout.hazardAt({6, 6}) == nullptr);
    ASSERT_EQ(data.ei_equipment.size(), 5u);
    ASSERT_EQ(data.r_equipment.size(), 5u);
    ASSERT_EQ(data.equipmentFor(EquipmentKind::Resilience, 5).name, "Ember of Purpose");

    // Rooms are chained north and south
    ASSERT_EQ(data.exits.size(), 198u);
    std::set<std::pair<int, int>> north;
    std::set<std::pair<int, int>> south;
    for (const ExitRecord& exit : data.exits) {
        (exit.direction == "north" ? north : south).insert({exit.from_room_id, exit.to_room_id});
    }
    for (int number = 1; number < 100; ++number) {
        ASSERT_TRUE(north.count({number, number + 1}) == 1);
        ASSERT_TRUE(south.count({number + 1, number}) == 1);
    }
    return true;
}

// Test case: every shipped room has its own shape, exits and item positions, none of them a plain rectangle
bool testWorldData_EveryRoomHasItsOwnFloorPlan() {
    WorldData data = WorldData::loadFromDirectory(kSqlDir);
    ASSERT_EQ(data.rooms.size(), 100u);
    std::set<std::vector<std::string>> shapes;
    std::set<std::vector<Position>, bool (*)(const std::vector<Position>&, const std::vector<Position>&)> spawns(
        [](const std::vector<Position>& a, const std::vector<Position>& b) {
            return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](const Position& p, const Position& q) {
                return std::make_pair(p.x, p.y) < std::make_pair(q.x, q.y);
            });
        });
    std::set<std::pair<int, int>> door_tiles;
    std::set<Direction> door_sides;
    const RoomLayout* previous = nullptr;
    for (const RoomRecord& room : data.rooms) {
        const RoomLayout& layout = data.layouts.at(room.layout_id).layout;
        ASSERT_EQ(layout.rows.size(), static_cast<size_t>(layout.height));
        bool has_wall = false;
        for (const std::string& row : layout.rows) {
            has_wall = has_wall || row.find('#') != std::string::npos;
        }
        ASSERT_TRUE(has_wall);
        shapes.insert(layout.rows);
        std::vector<Position> items = layout.ei_spawns;
        items.insert(items.end(), layout.r_spawns.begin(), layout.r_spawns.end());
        spawns.insert(items);
        door_tiles.insert({layout.door.x, layout.door.y});
        door_sides.insert(layout.door_side);
        if (previous) {
            ASSERT_TRUE(layout.door != previous->door || layout.door_side != previous->door_side);
        }
        previous = &layout;
    }
    ASSERT_EQ(shapes.size(), 100u);
    ASSERT_EQ(spawns.size(), 100u);
    ASSERT_TRUE(door_tiles.size() > 20);
    ASSERT_EQ(door_sides.size(), 4u);
    return true;
}

// Test case: every shipped room's equipment moves on each restart, and gathers nearer the door overall
bool testWorldData_RestartsMoveEquipmentCloser() {
    WorldData data = WorldData::loadFromDirectory(kSqlDir);
    std::vector<int> total_distance(4, 0);
    for (const RoomRecord& room : data.rooms) {
        const RoomLayout& layout = data.layouts.at(room.layout_id).layout;
        ASSERT_EQ(layout.restart_spawns.size(), 3u);
        for (int restarts = 0; restarts <= 3; ++restarts) {
            std::vector<Position> tiles = layout.eiSpawnsAfter(restarts);
            const std::vector<Position>& r = layout.rSpawnsAfter(restarts);
            ASSERT_EQ(tiles.size() + r.size(), 10u);
            // Only the slots this room's obstacles use affect how hard it is
            int most_ei = 0;
            int most_r = 0;
            for (int type : room.obstacle_types) {
                most_ei = std::max(most_ei, Obstacle::requiredEmotionalIntelligenceFor(type));
                most_r = std::max(most_r, Obstacle::requiredResilienceFor(type));
            }
            for (int slot = 0; slot < most_ei; ++slot) {
                total_distance[restarts] += tiles[slot].distanceTo(layout.door);
            }
            for (int slot = 0; slot < most_r; ++slot) {
                total_distance[restarts] += r[slot].distanceTo(layout.door);
            }
            tiles.insert(tiles.end(), r.begin(), r.end());
            for (const Position& tile : tiles) {
                ASSERT_TRUE(layout.contains(tile));
            }
            if (restarts > 0) {
                ASSERT_TRUE(layout.eiSpawnsAfter(restarts) != layout.eiSpawnsAfter(restarts - 1) ||
                            layout.rSpawnsAfter(restarts) != layout.rSpawnsAfter(restarts - 1));
            }
        }
        ASSERT_TRUE(layout.eiSpawnsAfter(99) == layout.eiSpawnsAfter(3)); // It stops moving after the last
    }
    ASSERT_TRUE(total_distance[0] > total_distance[1]);
    ASSERT_TRUE(total_distance[1] > total_distance[2]);
    ASSERT_TRUE(total_distance[2] > total_distance[3]);
    ASSERT_EQ(data.bonus_codes.size(), 4u);
    return true;
}

// Test case: a custom world's rooms and spawn points come entirely from its tables
bool testWorldData_BuildsCustomWorld() {
    std::string directory = writeWorld("custom", customWorldTables());
    Environment env(directory);
    ASSERT_EQ(env.getRoomCount(), 3);
    ASSERT_EQ(env.getRoomName(3), "Roof");
    ASSERT_EQ(env.getRoom(1)->getDescription(), "A small, bright foyer.");
    ASSERT_EQ(env.getRoom(3)->getDescription(), "A windy roof, under a \"huge\" sky.");
    // Room 2's obstacles were listed out of order; they are placed by sequence
    const std::vector<Obstacle*>& study = env.getObstacles(2);
    ASSERT_EQ(study.size(), 2u);
    ASSERT_EQ(study[0]->getLabel(), "N Nerves");
    ASSERT_TRUE(study[0]->getPosition() == Position(2, 0)); // Obstacle point 1
    ASSERT_EQ(study[1]->getLabel(), "C Crossed Wires");
    ASSERT_TRUE(study[1]->getPosition() == Position(3, 0)); // The door
    ASSERT_EQ(env.getRoom(1)->getExit("north"), env.getRoom(2));
    ASSERT_EQ(env.getRoom(1)->getExit("south"), nullptr);

    // Room 3's second obstacle (type 6) fills all five EI slots and the one R slot of the compact layout
    std::set<std::pair<int, int>> tiles;
    for (const Equipment* piece : env.getEquipmentFor(env.getObstacles(3)[1])) {
        tiles.insert({piece->getPosition().x, piece->getPosition().y});
    }
    std::set<std::pair<int, int>> expected = {{1, 1}, {2, 1}, {4, 1}, {5, 1}, {1, 2}, {5, 2}};
    ASSERT_TRUE(tiles == expected);
    std::filesystem::remove_all(directory);
    return true;
}

// Test case: missing or inconsistent tables are rejected with the file and problem named
bool testWorldData_RejectsBadData() {
    struct Case {
        const char* file;
        std::string contents; // Empty means delete the file
        const char* expected;
    };
    auto tables = customWorldTables();
    const std::string rooms_header = "room_id,name,description,layout_id\n";
    const std::string sequence_header = "room_obstacle_id,room_id,sequence,obstacle_type\n";
    const std::string spawn_header = "spawn_point_id,layout_id,kind,slot,x,y\n";
    const std::string points_header = "obstacle_point_id,layout_id,slot,x,y\n";
    const std::string obstacles_header = "obstacle_type,symbol,name,description\n";
    const std::vector<Case> cases = {
        {"gauntlet_rooms.csv", "", "gauntlet_rooms.csv: missing or empty"},
        {"gauntlet_rooms.csv", "id,name\n1,Foyer\n", "gauntlet_rooms.csv line 1: header must be room_id,name"},
        {"gauntlet_rooms.csv", rooms_header + "1,Foyer,x\n", "gauntlet_rooms.csv line 2: expected 4 fields, found 3"},
        {"gauntlet_rooms.csv", rooms_header + "1,Foyer,x,7\n3,Study,x,7\n", "room ids must run 1, 2, 3"},
        {"gauntlet_rooms.csv", rooms_header + "1,Foyer,x,9\n2,Study,x,7\n3,Roof,x,7\n", "room 1 uses layout 9, which is not in gauntlet_layouts.csv"},
        {"gauntlet_room_obstacles.csv", sequence_header + "1,1,1,11\n", "gauntlet_room_obstacles.csv line 2: obstacle_type must be 1-10"},
        {"gauntlet_room_obstacles.csv", sequence_header + "1,1,1,one\n", "line 2: obstacle_type must be a whole number, found 'one'"},
        {"gauntlet_room_obstacles.csv", sequence_header + "1,4,1,1\n", "line 2: room 4 does not exist"},
        {"gauntlet_room_obstacles.csv", sequence_header + "1,1,1,1\n2,1,1,1\n", "room 1 already has an obstacle at sequence 1"},
        {"gauntlet_room_obstacles.csv", sequence_header + "1,1,1,1\n2,1,3,1\n", "room 1 is missing sequence 2"},
        {"gauntlet_room_obstacles.csv", sequence_header + "1,1,1,1\n2,3,1,1\n", "room 2 has no obstacles in gauntlet_room_obstacles.csv"},
        {"gauntlet_room_obstacles.csv", sequence_header + "1,1,1,1\n2,2,1,2\n3,3,1,1\n", "room 2 uses obstacle type 2, which is not in gauntlet_obstacles.csv"},
        {"gauntlet_room_obstacles.csv", sequence_header + "1,1,1,1\n2,1,2,1\n3,1,3,1\n4,1,4,1\n5,2,1,1\n6,3,1,1\n",
         "room 1 has 4 obstacles, but layout 7 has room for 3 (its obstacle points plus the door)"},
        {"gauntlet_obstacle_points.csv", points_header + "1,7,1,1,1\n", "has obstacle point (1,1) on the door, the entry or another point"},
        {"gauntlet_obstacle_points.csv", points_header + "1,7,2,2,0\n", "layout 7 is missing obstacle slot 1"},
        {"gauntlet_obstacles.csv", obstacles_header + "1,@,Nerves,x\n3,C,Crossed Wires,x\n6,W,Washout,x\n",
         "gauntlet_obstacles.csv line 2: symbol must be one visible character other than .@ER#+-|^v:X, found '@'"},
        {"gauntlet_hazards.csv", "hazard_id,layout_id,x,y,damage,name,description\n1,7,1,1,3,Pit,x\n",
         "layout 7 has hazard (1,1) on the door, the entry or another point"},
        {"gauntlet_hazards.csv", "hazard_id,layout_id,x,y,damage,name,description\n1,7,0,3,0,Pit,x\n",
         "gauntlet_hazards.csv line 2: a hazard needs a name and damage of 1 or more"},
        {"gauntlet_hazards.csv", "hazard_id,layout_id,x,y,damage,name,description\n1,7,9,9,3,Pit,x\n",
         "gauntlet_hazards.csv line 2: point (9,9) is outside layout 7"},
        {"gauntlet_hazards.csv", "hazard_id,layout_id,x,y,damage,name,description\n1,8,0,3,3,Pit,x\n",
         "gauntlet_hazards.csv line 2: layout 8 does not exist"},
        {"gauntlet_obstacles.csv", obstacles_header + "1,NN,Nerves,x\n", "symbol must be one visible character"},
        {"gauntlet_obstacles.csv", obstacles_header + "1,N,Nerves,x\n3,N,Crossed Wires,x\n", "line 3: symbol 'N' is already used by Nerves"},
        {"gauntlet_spawn_points.csv", spawn_header + "1,7,EI,1,9,1\n", "line 2: point (9,1) is outside layout 7"},
        {"gauntlet_spawn_points.csv", spawn_header + "1,7,EI,1,3,0\n", "has spawn point (3,0) on the door"},
        {"gauntlet_spawn_points.csv", spawn_header + "1,7,EI,1,1,1\n2,7,EI,3,2,1\n", "layout 7 is missing EI slot 2"},
        {"gauntlet_spawn_points.csv", spawn_header + "1,7,XP,1,1,1\n", "kind must be EI or R, found 'XP'"},
        {"gauntlet_spawn_points.csv", spawn_header + "1,7,EI,1,1,1\n2,7,EI,2,2,1\n3,7,EI,3,4,1\n4,7,R,1,5,2\n",
         "room 3 has an obstacle needing 5 EI and 1 R spawn points, but layout 7 has 3 and 1"},
        {"gauntlet_exits.csv", "exit_id,from_room_id,to_room_id,direction,description\n1,1,2,east,x\n", "use north for the way on through the door"},
        {"gauntlet_exits.csv", "exit_id,from_room_id,to_room_id,direction,description\n1,1,4,north,x\n", "connects a room that does not exist"},
        {"gauntlet_equipment.csv", "equipment_id,kind,slot,name,description\n1,EI,1,Pause,x\n", "no EI equipment for slot 2"},
        {"gauntlet_layouts.csv", "layout_id,name,width,height,door_x,door_y,door_side,entry_x,entry_y,entry_side\n7,Compact,7,5,3,0,north,3,0,south\n",
         "layout 7 has its door and entry on the same tile"},
        {"gauntlet_layouts.csv", "layout_id,name,width,height,door_x,door_y,door_side,entry_x,entry_y,entry_side\n7,Compact,7,5,3,0,up,3,4,south\n",
         "gauntlet_layouts.csv line 2: door_side must be north, east, south or west, found 'up'"},
        {"gauntlet_layouts.csv", "layout_id,name,width,height,door_x,door_y,door_side,entry_x,entry_y,entry_side\n7,Compact,7,5,3,0,south,3,4,south\n",
         "layout 7 has its door or entry leaving through open floor instead of a wall"},
        {"gauntlet_obstacle_boards.csv", "room_id,sequence,row,tiles\n9,1,0,#\n", "room 9 sequence 1 is not an obstacle in the world"},
        {"gauntlet_obstacle_boards.csv", "room_id,sequence,row,tiles\n1,2,0,##\n1,2,1,##\n", "room 1 sequence 2 is not an obstacle in the world"},
        {"gauntlet_obstacle_boards.csv", "room_id,sequence,row,tiles\n1,1,0,###\n1,1,1,###\n", "room 1 sequence 1 must be square"},
        {"gauntlet_obstacle_boards.csv", "room_id,sequence,row,tiles\n1,1,0,#.\n1,1,1,.#\n", "room 1 sequence 1 must be one connected shape"},
        {"gauntlet_obstacle_boards.csv", "room_id,sequence,row,tiles\n1,1,0,..\n1,1,1,..\n", "must have 1 to 20 blocks"},
        {"gauntlet_obstacle_boards.csv", "room_id,sequence,row,tiles\n1,1,0,#x\n1,1,1,##\n", "tiles must be . (empty) or # (block)"},
        {"gauntlet_obstacle_boards.csv", "room_id,sequence,row,tiles\n1,1,1,##\n", "is missing row 0"},
        {"gauntlet_obstacle_boards.csv", "room_id,sequence,row,tiles\n1,1,0,##\n1,1,0,##\n", "line 3: row 0 is defined twice"},
        {"gauntlet_board_difficulty.csv", "from_room,pushes_to_line,uses_per_line\n1,5,3\n", "line 2: needs a room of 1 or more, pushes_to_line of 1 to 4"},
        {"gauntlet_board_difficulty.csv", "from_room,pushes_to_line,uses_per_line\n1,2,3\n2,1,3\n", "line 3: rows must go up by room, and never get easier"},
        {"gauntlet_board_difficulty.csv", "from_room,pushes_to_line,uses_per_line\n1,2,2\n2,2,3\n", "line 3: rows must go up by room, and never get easier"},
        {"journal_prompts.csv", "prompt_id,prompt\n", "journal_prompts.csv: there must be at least one prompt"},
        {"journal_prompts.csv", "prompt_id,prompt\n1,\n", "journal_prompts.csv line 2: prompt must not be empty"},
        {"journal_prompts.csv", "prompt_id,prompt\n1,a\n1,b\n", "line 3: prompt 1 is defined twice"},
        {"gauntlet_skills.csv", "symbol,name,first_room,description\nX,mystery,1,x\n", "gauntlet_skills.csv line 2: symbol must be one of FPTWVM, found 'X'"},
        {"gauntlet_skills.csv", "symbol,name,first_room,description\nF,reframing,0,x\n", "line 2: a skill needs a name and a first room of 1 or more"},
        {"gauntlet_skills.csv", "symbol,name,first_room,description\nF,reframing,1,x\nF,again,1,x\n", "line 3: skill F is defined twice"},
        {"gauntlet_bonus_codes.csv", "code,minutes\nWEEK,20\n", "gauntlet_bonus_codes.csv line 2: minutes must be 15 or 30, found 20"},
        {"gauntlet_bonus_codes.csv", "code,minutes\nA B,15\n", "line 2: code must be 1-16 letters or digits, found 'A B'"},
        {"gauntlet_bonus_codes.csv", "code,minutes\nAbc,15\nABC,30\n", "line 3: code ABC is defined twice"},
        {"gauntlet_restart_spawn_points.csv", "restart_spawn_point_id,layout_id,restart,kind,slot,x,y\n1,7,1,EI,1,2,2\n",
         "layout 7 restart 1 must place as many EI and R pieces"},
        {"gauntlet_restart_spawn_points.csv", "restart_spawn_point_id,layout_id,restart,kind,slot,x,y\n1,7,2,EI,1,2,2\n",
         "layout 7 is missing restart 1"},
        {"gauntlet_restart_spawn_points.csv", "restart_spawn_point_id,layout_id,restart,kind,slot,x,y\n1,7,1,EI,1,9,9\n",
         "gauntlet_restart_spawn_points.csv line 2: point (9,9) is outside layout 7"},
        {"gauntlet_restart_spawn_points.csv", "restart_spawn_point_id,layout_id,restart,kind,slot,x,y\n"
         "1,7,1,EI,1,3,0\n2,7,1,EI,2,3,1\n3,7,1,EI,3,4,1\n4,7,1,EI,4,1,1\n5,7,1,EI,5,5,1\n6,7,1,R,1,2,1\n",
         "layout 7 restart 1 has spawn point (3,0) on the door"},
        {"gauntlet_layout_rows.csv", "layout_id,row,tiles\n8,0,.......\n", "gauntlet_layout_rows.csv line 2: layout 8 does not exist"},
        {"gauntlet_layout_rows.csv", "layout_id,row,tiles\n7,5,.......\n", "line 2: row 5 is outside layout 7"},
        {"gauntlet_layout_rows.csv", "layout_id,row,tiles\n7,0,......\n", "line 2: tiles must be 7 characters of . (floor) or # (wall)"},
        {"gauntlet_layout_rows.csv", "layout_id,row,tiles\n7,0,..x....\n", "line 2: tiles must be 7 characters"},
        {"gauntlet_layout_rows.csv", "layout_id,row,tiles\n7,0,.......\n7,0,.......\n", "line 3: row 0 is defined twice for layout 7"},
        {"gauntlet_layout_rows.csv", "layout_id,row,tiles\n7,0,.......\n", "layout 7 has 1 rows, but its height is 5"},
        {"gauntlet_layout_rows.csv", "layout_id,row,tiles\n7,0,###.###\n7,1,.......\n7,2,.......\n7,3,.......\n7,4,.......\n",
         "gauntlet_obstacle_points.csv line 2: point (2,0) is outside layout 7"},
        // Row 3 is walled off except for the hazard, so the only way out of the entry crosses it
        {"gauntlet_layout_rows.csv", "layout_id,row,tiles\n7,0,.......\n7,1,.......\n7,2,.......\n7,3,######.\n7,4,.......\n",
         "room 1 cannot reach its EI spawn point (1,1) from the entry"},
    };
    for (const Case& test_case : cases) {
        auto broken = tables;
        broken[test_case.file] = test_case.contents;
        std::string directory = writeWorld("broken", broken);
        if (test_case.contents.empty()) {
            std::filesystem::remove(std::filesystem::path(directory) / test_case.file);
        }
        std::string error = loadError(directory);
        std::filesystem::remove_all(directory);
        ASSERT_TRUE(contains(error, test_case.expected));
    }
    ASSERT_TRUE(contains(loadError("/nonexistent/quantapie"), "gauntlet_rooms.csv: missing or empty"));
    return true;
}

// Function to register all world data tests with the runner
void registerWorldDataTests(TestRunner& runner) {
    runner.addTest("testCSVParser_QuotesAndLineEndings", testCSVParser_QuotesAndLineEndings);
    runner.addTest("testWorldData_LoadsShippedTables", testWorldData_LoadsShippedTables);
    runner.addTest("testWorldData_EveryRoomHasItsOwnFloorPlan", testWorldData_EveryRoomHasItsOwnFloorPlan);
    runner.addTest("testWorldData_RestartsMoveEquipmentCloser", testWorldData_RestartsMoveEquipmentCloser);
    runner.addTest("testWorldData_BuildsCustomWorld", testWorldData_BuildsCustomWorld);
    runner.addTest("testWorldData_RejectsBadData", testWorldData_RejectsBadData);
}

#ifndef ROOM_LAYOUT_H
#define ROOM_LAYOUT_H

#include <algorithm>
#include <string>
#include <vector>
#include "../objects/Position.h"

/**
 * @struct Hazard
 * @brief A fixed tile that costs extra health to step on.
 */
struct Hazard {
    Position position;
    int damage = 0;
    std::string name;
    std::string description;
};

/**
 * @struct SpawnSet
 * @brief Where a room's equipment stands: the nth EI piece on ei[n-1], the nth R piece on r[n-1].
 */
struct SpawnSet {
    std::vector<Position> ei;
    std::vector<Position> r;
};

/**
 * @struct RoomLayout
 * @brief The floor plan of a room and its fixed points, loaded from sql/gauntlet_layouts.csv,
 *        sql/gauntlet_layout_rows.csv, sql/gauntlet_spawn_points.csv,
 *        sql/gauntlet_restart_spawn_points.csv, sql/gauntlet_obstacle_points.csv and
 *        sql/gauntlet_hazards.csv.
 *
 * A room's last obstacle stands on the door tile; the ones before it stand on
 * obstacle_points[0], [1] and so on. Equipment always spawns on the same tiles: the
 * nth EI piece an obstacle needs goes on ei_spawns[n-1], and likewise for R. When a room
 * restarts, its equipment moves to the next set in restart_spawns, nearer the door; after
 * the last set it stays there. The shape, exits, obstacles and hazards never move.
 *
 * Rooms can be any shape, and their exits can be on any outer wall. For example:
 *   ####^####
 *   ###.X.###   X  last obstacle on the door tile; the door leaves north
 *   ##.1.E.##   1  another obstacle point; E, R  spawn points
 *   #..:.R..#   :  hazard
 *   ##..@..##   @  entry tile
 *   ####v####
 */
struct RoomLayout {
    int width = 0;
    int height = 0;
    std::vector<std::string> rows; // height strings of width characters: '.' floor, '#' wall. Empty: all floor
    Position door;  // The exit onward; the room's last obstacle stands here
    Position entry; // The exit back; where the player arrives from the previous room
    Direction door_side = Direction::North;  // The wall the door leaves through
    Direction entry_side = Direction::South; // The wall the entry leaves through
    std::vector<Position> ei_spawns;
    std::vector<Position> r_spawns;
    std::vector<SpawnSet> restart_spawns; // restart_spawns[n-1] is used after n restarts of the room
    std::vector<Position> obstacle_points; // For every obstacle but the last, in clearing order
    std::vector<Hazard> hazards;

    const std::vector<Position>& eiSpawnsAfter(int restarts) const {
        return restarts <= 0 || restart_spawns.empty()
            ? ei_spawns
            : restart_spawns[std::min<size_t>(restarts, restart_spawns.size()) - 1].ei;
    }

    const std::vector<Position>& rSpawnsAfter(int restarts) const {
        return restarts <= 0 || restart_spawns.empty()
            ? r_spawns
            : restart_spawns[std::min<size_t>(restarts, restart_spawns.size()) - 1].r;
    }

    const Hazard* hazardAt(const Position& position) const {
        for (const Hazard& hazard : hazards) {
            if (hazard.position == position) {
                return &hazard;
            }
        }
        return nullptr;
    }

    // Whether a tile is floor: inside the grid and not a wall.
    bool contains(const Position& position) const {
        if (position.x < 0 || position.y < 0 || position.x >= width || position.y >= height) {
            return false;
        }
        return rows.empty() || rows[position.y][position.x] != '#';
    }
};

#endif // ROOM_LAYOUT_H

#ifndef OBSTACLE_BOARD_H
#define OBSTACLE_BOARD_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "../objects/Position.h"

/**
 * @class ObstacleBoard
 * @brief The puzzle inside an obstacle: its shape, taken apart block by block, and the wands that build the skills to do it.
 *
 * Skills change the shape:
 *   - Problem solving removes one block: it must be the top block of its column, the side
 *     the player is facing, and taking it must not split what is left in two.
 *   - Reframing turns the whole shape a quarter turn, so a different side faces the player.
 *   - Thought records remove a block that is covered, as long as that does not split the shape.
 *   - Self-monitoring takes two blocks away, from whichever sides they can be reached, and
 *     shows for the rest of this board which others would loosen from another side.
 *   - Perspective-taking turns the shape to the opposite side.
 *   - Mindfulness lets go of every loose end at once.
 *
 * The player earns skills on the wand grid beside the shape. A move pushes the wand's whole
 * row or column in that direction, wrapping round to the far side, and when four of a kind
 * line up in a row or column they are used up. The grid refills from a fixed pattern and always
 * keeps the same number of each kind, so a line of any kind can always be made. Grids dealt in
 * later rooms take more pushes to line up. Nothing here costs health and moves are unlimited.
 *
 * The obstacle is dismantled when no blocks are left. Shapes come from
 * sql/gauntlet_obstacle_boards.csv; check() rejects any that cannot be finished.
 */
class ObstacleBoard {
public:
    enum class SolveResult {
        Removed,
        Empty,          // No block under the cursor
        Covered,        // Another block is in front of it on this side
        HoldsTogether   // Taking it would split the shape
    };

    enum class Focus { Shape, Wands };

    // Lines of four completed by a move, by wand symbol
    using Lines = std::map<char, int>;

    static constexpr int kMaxBlocks = 20;
    static constexpr int kWandColumns = 6;
    static constexpr int kWandRows = 5;
    static constexpr int kLineLength = 4;
    static constexpr int kMaxWandKinds = 6; // So every kind has at least five wands, enough for a line
    static constexpr int kMaxPushesToLine = 4;
    static constexpr int kSelfMonitoringBlocks = 2; // Blocks that fall away each time it is used
    static constexpr char kReframingWand = 'F';
    static constexpr char kSolvingWand = 'P';
    static constexpr char kThoughtRecordWand = 'T';
    static constexpr char kSelfMonitoringWand = 'W';
    static constexpr char kPerspectiveWand = 'V';
    static constexpr char kMindfulnessWand = 'M';

    // Rows of . and #; check() them first. The seed fixes the wands' pattern, the same in every
    // game, and kinds lists the wand symbols this board deals in. Every grid it deals, at the start
    // and after each line, takes at least pushes_to_line pushes to make a line.
    ObstacleBoard(const std::vector<std::string>& rows, int seed, const std::string& kinds, int pushes_to_line = 1);

    /** @brief The fewest pushes from the grid as it stands to a line, up to and past limit (limit + 1 if none). */
    int pushesToLine(int limit) const;

    /**
     * @brief Why a shape cannot be used as a board.
     * @return Empty if it is fine: square, one connected shape, and impossible to get stuck on.
     */
    static std::string check(const std::vector<std::string>& rows);

    /** @brief The fewest reframes and solves that take the shape apart; -1 if it cannot be done. */
    static int bestActions(const std::vector<std::string>& rows);

    int getSize() const;
    int getBlocksLeft() const;
    bool isDismantled() const;
    const Position& getCursor() const;

    bool hasBlock(const Position& tile) const;     // On the board as it is turned now
    bool isRemovable(const Position& tile) const;  // Problem solving would work on this tile now
    bool loosensFromAnotherSide(const Position& tile) const; // Not removable now, but would be if turned
    bool isMonitoring() const;                     // Self-monitoring has been used on this board

    Focus getFocus() const;
    void toggleFocus();
    const Position& getWandCursor() const;
    char wandAt(const Position& tile) const;
    const std::string& getWandKinds() const;
    bool isSteering() const;                       // Moves reposition the wand cursor instead of pushing
    void toggleSteering();

    // On the shape: moves the cursor, stopping at the edges. On the wands: pushes the row or column
    // along with the wand under the cursor, wrapping; diagonals do nothing unless steering.
    Lines moveCursor(Direction direction);
    void reframe();
    void turnToOppositeSide();
    int monitor();                                 // Self-monitoring: returns how many blocks fell away
    SolveResult solve();                           // Acts on the block under the shape's cursor
    SolveResult writeThoughtRecord();              // The same, even if the block is covered
    int letGo();                                   // Removes every loose end at once; returns how many

    // For save files. restore returns false, changing nothing, if the values do not fit this board.
    std::string describeState() const;             // "standing turns salt monitoring wands"
    bool restore(uint32_t standing_blocks, int turn_count, int wand_salt, bool monitoring_on, const std::string& wand_grid);

private:
    int size;
    std::vector<Position> blocks; // In the unturned shape
    uint32_t standing;            // Bit n is set while blocks[n] remains
    int turns;                    // Quarter turns so far, 0-3
    Position cursor;
    Focus focus;
    Position wand_cursor;
    bool steering;
    bool monitoring;
    std::string kinds;
    std::string wands;            // kWandRows rows of kWandColumns wands
    int salt;                     // Advances with each line, so refills keep varying

    Position turned(int block) const;
    int blockAt(const Position& tile) const; // -1 if none
    SolveResult attempt(int block) const;
    std::vector<bool> findLines(Lines& found) const;
    bool makesLine(int index) const;
    Lines collectLines();
    int targetCount(char kind) const;
    void deal();                                   // Rearranges the grid to meet pushes_to_line, as far as it can
    int pushes_needed;
};

#endif // OBSTACLE_BOARD_H

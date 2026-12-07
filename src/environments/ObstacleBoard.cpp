#include "ObstacleBoard.h"
#include <algorithm>
#include <deque>
#include <map>
#include <set>

namespace {

struct Shape {
    int size = 0;
    std::vector<Position> blocks;
};

Shape parse(const std::vector<std::string>& rows) {
    Shape shape;
    shape.size = static_cast<int>(rows.size());
    for (int y = 0; y < shape.size; ++y) {
        for (int x = 0; x < static_cast<int>(rows[y].size()); ++x) {
            if (rows[y][x] == '#') {
                shape.blocks.push_back({x, y});
            }
        }
    }
    return shape;
}

Position turn(Position tile, int turns, int size) {
    for (int i = 0; i < turns; ++i) {
        tile = {size - 1 - tile.y, tile.x};
    }
    return tile;
}

bool connected(const std::vector<Position>& blocks, uint32_t standing) {
    if (standing == 0) {
        return true;
    }
    uint32_t reached = standing & (~standing + 1); // The lowest block standing
    std::deque<int> frontier;
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (reached >> i & 1u) {
            frontier.push_back(static_cast<int>(i));
        }
    }
    while (!frontier.empty()) {
        Position here = blocks[frontier.front()];
        frontier.pop_front();
        for (size_t i = 0; i < blocks.size(); ++i) {
            bool next_to = here.x == blocks[i].x ? std::abs(here.y - blocks[i].y) == 1
                         : here.y == blocks[i].y && std::abs(here.x - blocks[i].x) == 1;
            if (next_to && (standing >> i & 1u) && !(reached >> i & 1u)) {
                reached |= 1u << i;
                frontier.push_back(static_cast<int>(i));
            }
        }
    }
    return reached == standing;
}

// The top block of its column on the side facing the player, turned as given.
bool facing(const Shape& shape, uint32_t standing, int turns, int block) {
    Position tile = turn(shape.blocks[block], turns, shape.size);
    for (size_t i = 0; i < shape.blocks.size(); ++i) {
        if (standing >> i & 1u) {
            Position other = turn(shape.blocks[i], turns, shape.size);
            if (other.x == tile.x && other.y < tile.y) {
                return false;
            }
        }
    }
    return true;
}

std::vector<int> removable(const Shape& shape, uint32_t standing, int turns) {
    std::vector<int> found;
    for (size_t i = 0; i < shape.blocks.size(); ++i) {
        if ((standing >> i & 1u) && facing(shape, standing, turns, static_cast<int>(i)) &&
            connected(shape.blocks, standing & ~(1u << i))) {
            found.push_back(static_cast<int>(i));
        }
    }
    return found;
}

constexpr int kPushes = 2 * ObstacleBoard::kWandRows + 2 * ObstacleBoard::kWandColumns;

// The grid after one of the possible pushes: each row either way, then each column either way.
std::string afterPush(const std::string& grid, int push) {
    const int columns = ObstacleBoard::kWandColumns;
    const int rows = ObstacleBoard::kWandRows;
    std::string moved = grid;
    if (push < 2 * rows) {
        int y = push / 2;
        int by = push % 2 ? columns - 1 : 1;
        for (int x = 0; x < columns; ++x) {
            moved[y * columns + (x + by) % columns] = grid[y * columns + x];
        }
    } else {
        int x = (push - 2 * rows) / 2;
        int by = (push - 2 * rows) % 2 ? rows - 1 : 1;
        for (int y = 0; y < rows; ++y) {
            moved[(y + by) % rows * columns + x] = grid[y * columns + x];
        }
    }
    return moved;
}

bool hasLine(const std::string& grid) {
    const int columns = ObstacleBoard::kWandColumns;
    const int rows = ObstacleBoard::kWandRows;
    for (int y = 0; y < rows; ++y) {
        int run = 1;
        for (int x = 1; x < columns; ++x) {
            run = grid[y * columns + x] == grid[y * columns + x - 1] ? run + 1 : 1;
            if (run >= ObstacleBoard::kLineLength) {
                return true;
            }
        }
    }
    for (int x = 0; x < columns; ++x) {
        int run = 1;
        for (int y = 1; y < rows; ++y) {
            run = grid[y * columns + x] == grid[(y - 1) * columns + x] ? run + 1 : 1;
            if (run >= ObstacleBoard::kLineLength) {
                return true;
            }
        }
    }
    return false;
}

// How many ways of pushing up to depth times end in a line.
int linesWithin(const std::string& grid, int depth) {
    int found = 0;
    for (int push = 0; push < kPushes; ++push) {
        std::string moved = afterPush(grid, push);
        if (hasLine(moved)) {
            found++;
        } else if (depth > 1) {
            found += linesWithin(moved, depth - 1);
        }
    }
    return found;
}

} // namespace

ObstacleBoard::ObstacleBoard(const std::vector<std::string>& rows, int seed, const std::string& wand_kinds, int pushes_to_line)
    : standing(0), turns(0), focus(Focus::Wands), wand_cursor(kWandColumns / 2, kWandRows / 2), steering(false),
      monitoring(false), kinds(wand_kinds), salt(seed), pushes_needed(pushes_to_line) {
    Shape shape = parse(rows);
    size = shape.size;
    blocks = shape.blocks;
    for (size_t i = 0; i < blocks.size(); ++i) {
        standing |= 1u << i;
    }
    cursor = {size / 2, size / 2};

    // Even shares of each kind, shuffled by a fixed sequence: the same wands in every game.
    int count = kWandColumns * kWandRows;
    for (char kind : kinds) {
        wands += std::string(targetCount(kind), kind);
    }
    unsigned state = static_cast<unsigned>(seed) * 2654435761u + 97u;
    for (int i = count - 1; i > 0; --i) {
        state = state * 1103515245u + 12345u;
        std::swap(wands[i], wands[(state >> 16) % static_cast<unsigned>(i + 1)]);
    }
    // No line is handed over for free: break up any the shuffle made.
    for (int index = 0; index < count; ++index) {
        if (!makesLine(index)) {
            continue;
        }
        for (int other = 0; other < count; ++other) {
            if (wands[other] != wands[index]) {
                std::swap(wands[index], wands[other]);
                if (!makesLine(index) && !makesLine(other)) {
                    break;
                }
                std::swap(wands[index], wands[other]);
            }
        }
    }
    deal();
}

int ObstacleBoard::targetCount(char kind) const {
    int count = kWandColumns * kWandRows;
    int share = count / static_cast<int>(kinds.size());
    int extra = count % static_cast<int>(kinds.size());
    return share + (static_cast<int>(kinds.find(kind)) < extra ? 1 : 0);
}

bool ObstacleBoard::makesLine(int index) const {
    int x = index % kWandColumns;
    int y = index / kWandColumns;
    auto run = [&](int dx, int dy) {
        int length = 1;
        for (int sign : {-1, 1}) {
            for (int step = 1;; ++step) {
                int nx = x + sign * step * dx;
                int ny = y + sign * step * dy;
                if (nx < 0 || ny < 0 || nx >= kWandColumns || ny >= kWandRows ||
                    wands[ny * kWandColumns + nx] != wands[index]) {
                    break;
                }
                length++;
            }
        }
        return length;
    };
    return run(1, 0) >= kLineLength || run(0, 1) >= kLineLength;
}

std::vector<bool> ObstacleBoard::findLines(Lines& found) const {
    std::vector<bool> marked(wands.size(), false);
    auto scan = [&](int lines, int length, int step_line, int step_along) {
        for (int line = 0; line < lines; ++line) {
            int start = 0;
            while (start < length) {
                int first = line * step_line + start * step_along;
                int end = start + 1;
                while (end < length && wands[line * step_line + end * step_along] == wands[first]) {
                    end++;
                }
                if (end - start >= kLineLength) {
                    found[wands[first]]++;
                    for (int i = start; i < end; ++i) {
                        marked[line * step_line + i * step_along] = true;
                    }
                }
                start = end;
            }
        }
    };
    scan(kWandRows, kWandColumns, kWandColumns, 1);
    scan(kWandColumns, kWandRows, 1, kWandColumns);
    return marked;
}

ObstacleBoard::Lines ObstacleBoard::collectLines() {
    Lines total;
    int count = static_cast<int>(wands.size());
    for (int round = 0; round < 8; ++round) {
        Lines found;
        std::vector<bool> marked = findLines(found);
        if (found.empty()) {
            break;
        }
        for (const auto& [kind, lines] : found) {
            total[kind] += lines;
        }
        // The line's tiles take each kind in turn, which cannot simply remake it...
        int next = salt;
        for (int i = 0; i < count; ++i) {
            if (marked[i]) {
                wands[i] = kinds[next++ % kinds.size()];
            }
        }
        // ...then wands elsewhere change kind to keep every kind at its share.
        for (int avoid_lines = 1; avoid_lines >= 0; --avoid_lines) {
            for (int step = 0; step < count; ++step) {
                int index = (salt * 7 + step * 11) % count;
                if (marked[index]) {
                    continue;
                }
                char here = wands[index];
                if (std::count(wands.begin(), wands.end(), here) <= targetCount(here)) {
                    continue;
                }
                for (char kind : kinds) {
                    if (std::count(wands.begin(), wands.end(), kind) < targetCount(kind)) {
                        wands[index] = kind;
                        if (avoid_lines && makesLine(index)) {
                            wands[index] = here; // Prefer not to make a free line, if there is another way
                            continue;
                        }
                        break;
                    }
                }
            }
        }
        // Whatever could not be levelled elsewhere is levelled on the refilled tiles themselves.
        for (int i = 0; i < count; ++i) {
            char here = wands[i];
            if (std::count(wands.begin(), wands.end(), here) > targetCount(here)) {
                for (char kind : kinds) {
                    if (std::count(wands.begin(), wands.end(), kind) < targetCount(kind)) {
                        wands[i] = kind;
                        break;
                    }
                }
            }
        }
        salt++;
    }
    if (!total.empty()) {
        deal();
    }
    return total;
}

int ObstacleBoard::pushesToLine(int limit) const {
    if (hasLine(wands)) {
        return 0;
    }
    for (int depth = 1; depth <= limit; ++depth) {
        if (linesWithin(wands, depth) > 0) {
            return depth;
        }
    }
    return limit + 1;
}

void ObstacleBoard::deal() {
    int depth = pushes_needed - 1;
    if (depth < 1) {
        return;
    }
    // Trade wands around, keeping each trade that leaves fewer ways to a line. A fixed sequence
    // makes this the same in every game.
    unsigned state = static_cast<unsigned>(salt) * 2654435761u + 193u;
    auto next = [&state](int below) {
        state = state * 1103515245u + 12345u;
        return static_cast<int>((state >> 16) % static_cast<unsigned>(below));
    };
    int count = static_cast<int>(wands.size());
    auto settle = [&](std::string& grid) {
        int ways = hasLine(grid) ? 1 << 30 : linesWithin(grid, depth);
        for (int attempt_number = 0; attempt_number < 400 && ways > 0; ++attempt_number) {
            int a = next(count);
            int b = next(count);
            if (grid[a] == grid[b]) {
                continue;
            }
            std::swap(grid[a], grid[b]);
            int after = hasLine(grid) ? 1 << 30 : linesWithin(grid, depth);
            if (after <= ways) {
                ways = after;
            } else {
                std::swap(grid[a], grid[b]);
            }
        }
        return ways;
    };
    std::string best = wands;
    int best_ways = settle(best);
    if (best_ways > 0) {
        // With few kinds, trading alone can miss it. An even pattern is a good place to start from.
        std::string pattern = wands;
        std::vector<int> left(kinds.size());
        for (size_t i = 0; i < kinds.size(); ++i) {
            left[i] = targetCount(kinds[i]);
        }
        for (int i = 0; i < count; ++i) {
            int x = i % kWandColumns;
            int y = i / kWandColumns;
            size_t kind = (static_cast<size_t>(x + y) + static_cast<size_t>(salt)) % kinds.size();
            while (left[kind] == 0) {
                kind = (kind + 1) % kinds.size();
            }
            left[kind]--;
            pattern[i] = kinds[kind];
        }
        int pattern_ways = settle(pattern);
        if (pattern_ways < best_ways) {
            best = pattern;
        }
    }
    wands = best;
}

ObstacleBoard::Focus ObstacleBoard::getFocus() const {
    return focus;
}

void ObstacleBoard::toggleFocus() {
    focus = focus == Focus::Shape ? Focus::Wands : Focus::Shape;
}

const Position& ObstacleBoard::getWandCursor() const {
    return wand_cursor;
}

char ObstacleBoard::wandAt(const Position& tile) const {
    return wands[tile.y * kWandColumns + tile.x];
}

const std::string& ObstacleBoard::getWandKinds() const {
    return kinds;
}

bool ObstacleBoard::isSteering() const {
    return steering;
}

void ObstacleBoard::toggleSteering() {
    steering = !steering;
}

std::string ObstacleBoard::describeState() const {
    return std::to_string(standing) + " " + std::to_string(turns) + " " + std::to_string(salt) + " " +
           (monitoring ? "1 " : "0 ") + wands;
}

bool ObstacleBoard::restore(uint32_t standing_blocks, int turn_count, int wand_salt, bool monitoring_on, const std::string& wand_grid) {
    uint32_t all = blocks.size() >= 32 ? ~0u : (1u << blocks.size()) - 1;
    if ((standing_blocks & ~all) != 0 || turn_count < 0 || turn_count > 3 || wand_salt < 0 ||
        wand_grid.size() != wands.size()) {
        return false;
    }
    for (char kind : kinds) {
        if (std::count(wand_grid.begin(), wand_grid.end(), kind) != targetCount(kind)) {
            return false;
        }
    }
    standing = standing_blocks;
    turns = turn_count;
    salt = wand_salt;
    monitoring = monitoring_on;
    wands = wand_grid;
    return true;
}

std::string ObstacleBoard::check(const std::vector<std::string>& rows) {
    if (rows.size() < 2) {
        return "must be at least 2 rows";
    }
    for (const std::string& row : rows) {
        if (row.size() != rows.size()) {
            return "must be square: it has " + std::to_string(rows.size()) + " rows, but a row of " +
                   std::to_string(row.size()) + " tiles";
        }
        if (row.find_first_not_of(".#") != std::string::npos) {
            return "tiles must be . (empty) or # (block)";
        }
    }
    Shape shape = parse(rows);
    if (shape.blocks.empty() || static_cast<int>(shape.blocks.size()) > kMaxBlocks) {
        return "must have 1 to " + std::to_string(kMaxBlocks) + " blocks";
    }
    uint32_t all = 0;
    for (size_t i = 0; i < shape.blocks.size(); ++i) {
        all |= 1u << i;
    }
    if (!connected(shape.blocks, all)) {
        return "must be one connected shape";
    }
    // Every set of blocks the player can reach needs a way on from some side, or they would be stuck.
    std::set<uint32_t> seen = {all};
    std::deque<uint32_t> frontier = {all};
    while (!frontier.empty()) {
        uint32_t here = frontier.front();
        frontier.pop_front();
        if (here == 0) {
            continue;
        }
        bool any = false;
        for (int turns = 0; turns < 4; ++turns) {
            for (int block : removable(shape, here, turns)) {
                any = true;
                uint32_t next = here & ~(1u << block);
                if (seen.insert(next).second) {
                    frontier.push_back(next);
                }
            }
        }
        if (!any) {
            return "can leave the player stuck, with no block removable from any side";
        }
    }
    return "";
}

int ObstacleBoard::bestActions(const std::vector<std::string>& rows) {
    Shape shape = parse(rows);
    uint32_t all = 0;
    for (size_t i = 0; i < shape.blocks.size(); ++i) {
        all |= 1u << i;
    }
    std::map<std::pair<uint32_t, int>, int> actions = {{{all, 0}, 0}};
    std::deque<std::pair<uint32_t, int>> frontier = {{all, 0}};
    while (!frontier.empty()) {
        auto state = frontier.front();
        frontier.pop_front();
        int spent = actions[state];
        if (state.first == 0) {
            return spent;
        }
        std::vector<std::pair<uint32_t, int>> next = {{state.first, (state.second + 1) % 4}};
        for (int block : removable(shape, state.first, state.second)) {
            next.push_back({state.first & ~(1u << block), state.second});
        }
        for (const auto& after : next) {
            if (actions.emplace(after, spent + 1).second) {
                frontier.push_back(after);
            }
        }
    }
    return -1;
}

int ObstacleBoard::getSize() const {
    return size;
}

int ObstacleBoard::getBlocksLeft() const {
    int left = 0;
    for (size_t i = 0; i < blocks.size(); ++i) {
        left += standing >> i & 1u;
    }
    return left;
}

bool ObstacleBoard::isDismantled() const {
    return standing == 0;
}

const Position& ObstacleBoard::getCursor() const {
    return cursor;
}

Position ObstacleBoard::turned(int block) const {
    return turn(blocks[block], turns, size);
}

int ObstacleBoard::blockAt(const Position& tile) const {
    for (size_t i = 0; i < blocks.size(); ++i) {
        if ((standing >> i & 1u) && turned(static_cast<int>(i)) == tile) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool ObstacleBoard::hasBlock(const Position& tile) const {
    return blockAt(tile) >= 0;
}

ObstacleBoard::SolveResult ObstacleBoard::attempt(int block) const {
    if (block < 0) {
        return SolveResult::Empty;
    }
    Shape shape;
    shape.size = size;
    shape.blocks = blocks;
    if (!facing(shape, standing, turns, block)) {
        return SolveResult::Covered;
    }
    return connected(blocks, standing & ~(1u << block)) ? SolveResult::Removed : SolveResult::HoldsTogether;
}

bool ObstacleBoard::isRemovable(const Position& tile) const {
    return attempt(blockAt(tile)) == SolveResult::Removed;
}

ObstacleBoard::Lines ObstacleBoard::moveCursor(Direction direction) {
    if (focus == Focus::Shape) {
        Position next = cursor.step(direction);
        next.x = next.x < 0 ? 0 : next.x >= size ? size - 1 : next.x;
        next.y = next.y < 0 ? 0 : next.y >= size ? size - 1 : next.y;
        cursor = next;
        return {};
    }
    Position next = wand_cursor.step(direction);
    next = {(next.x + kWandColumns) % kWandColumns, (next.y + kWandRows) % kWandRows};
    if (steering) {
        wand_cursor = next;
        return {};
    }
    if (next.x != wand_cursor.x && next.y != wand_cursor.y) {
        return {}; // A push goes along a row or a column, not across
    }
    // The whole row or column shifts one place, the wand at the end wrapping to the other side.
    int across = next.x != wand_cursor.x ? kWandColumns : kWandRows;
    int forward = next.x != wand_cursor.x ? (direction == Direction::East ? 1 : across - 1)
                                          : (direction == Direction::South ? 1 : across - 1);
    std::string moved = wands;
    for (int i = 0; i < across; ++i) {
        int to = (i + forward) % across;
        if (next.x != wand_cursor.x) {
            moved[wand_cursor.y * kWandColumns + to] = wands[wand_cursor.y * kWandColumns + i];
        } else {
            moved[to * kWandColumns + wand_cursor.x] = wands[i * kWandColumns + wand_cursor.x];
        }
    }
    wands = moved;
    wand_cursor = next;
    return collectLines();
}

void ObstacleBoard::reframe() {
    turns = (turns + 1) % 4;
}

void ObstacleBoard::turnToOppositeSide() {
    turns = (turns + 2) % 4;
}

int ObstacleBoard::monitor() {
    monitoring = true;
    Shape shape;
    shape.size = size;
    shape.blocks = blocks;
    int removed = 0;
    for (int take = 0; take < kSelfMonitoringBlocks; ++take) {
        int chosen = -1;
        for (int side = 0; side < 4 && chosen < 0; ++side) {
            std::vector<int> found = removable(shape, standing, (turns + side) % 4);
            if (!found.empty()) {
                chosen = found.front();
            }
        }
        if (chosen < 0) {
            break;
        }
        standing &= ~(1u << chosen);
        removed++;
    }
    return removed;
}

bool ObstacleBoard::isMonitoring() const {
    return monitoring;
}

bool ObstacleBoard::loosensFromAnotherSide(const Position& tile) const {
    int block = blockAt(tile);
    if (block < 0 || attempt(block) == SolveResult::Removed || !connected(blocks, standing & ~(1u << block))) {
        return false;
    }
    Shape shape;
    shape.size = size;
    shape.blocks = blocks;
    for (int other = 1; other < 4; ++other) {
        if (facing(shape, standing, (turns + other) % 4, block)) {
            return true;
        }
    }
    return false;
}

ObstacleBoard::SolveResult ObstacleBoard::writeThoughtRecord() {
    int block = blockAt(cursor);
    if (block < 0) {
        return SolveResult::Empty;
    }
    if (!connected(blocks, standing & ~(1u << block))) {
        return SolveResult::HoldsTogether;
    }
    standing &= ~(1u << block);
    return SolveResult::Removed;
}

int ObstacleBoard::letGo() {
    // Each loose end as it stands now, taken one at a time so that the shape stays in one piece.
    std::vector<int> loose;
    for (size_t i = 0; i < blocks.size(); ++i) {
        if ((standing >> i & 1u) && attempt(static_cast<int>(i)) == SolveResult::Removed) {
            loose.push_back(static_cast<int>(i));
        }
    }
    int removed = 0;
    for (int block : loose) {
        if (attempt(block) == SolveResult::Removed) {
            standing &= ~(1u << block);
            removed++;
        }
    }
    return removed;
}

ObstacleBoard::SolveResult ObstacleBoard::solve() {
    int block = blockAt(cursor);
    SolveResult result = attempt(block);
    if (result == SolveResult::Removed) {
        standing &= ~(1u << block);
    }
    return result;
}

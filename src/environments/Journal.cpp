#include "Journal.h"
#include "SafeFile.h"
#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#pragma comment(lib, "shell32")
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

const char* const Journal::kDefaultFileName = "my-journal.csv";
const char* const Journal::kPathSettingFile = ".quantapie-journal-path";

namespace {

const int kSizes[Journal::kStages] = {2, 4, 8, 25, 36, 49, 64};
const char* const kHeader = "date,entry";

// Splits a whole CSV file into rows. Unlike the game's world tables, a quoted field here may run
// over several lines. Returns false if a quote is never closed.
bool readRows(const std::string& text, std::vector<std::vector<std::string>>& rows) {
    std::vector<std::string> row;
    std::string field;
    bool quoted = false;
    bool any = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (quoted) {
            if (c == '"' && i + 1 < text.size() && text[i + 1] == '"') {
                field += '"';
                ++i;
            } else if (c == '"') {
                quoted = false;
            } else if (c != '\r') { // Spreadsheets on Windows may write line breaks as \r\n
                field += c;
            }
        } else if (c == '"') {
            quoted = true;
            any = true;
        } else if (c == ',') {
            row.push_back(field);
            field.clear();
            any = true;
        } else if (c == '\n') {
            row.push_back(field);
            rows.push_back(row);
            row.clear();
            field.clear();
            any = false;
        } else if (c != '\r') {
            field += c;
            any = true;
        }
    }
    if (quoted) {
        return false;
    }
    if (any) {
        row.push_back(field);
        rows.push_back(row);
    }
    return true;
}

bool looksLikeDate(const std::string& date) {
    if (date.size() != 10 || date[4] != '-' || date[7] != '-') {
        return false;
    }
    for (size_t i : {0, 1, 2, 3, 5, 6, 8, 9}) {
        if (date[i] < '0' || date[i] > '9') {
            return false;
        }
    }
    return true;
}

std::string rowFor(const JournalEntry& entry) {
    std::string quoted = entry.body;
    for (size_t at = quoted.find('"'); at != std::string::npos; at = quoted.find('"', at + 2)) {
        quoted.insert(at, 1, '"'); // Only a file edited by hand can have these, but it should survive a move
    }
    return entry.date + ",\"" + quoted + "\"\n";
}

// The journal is private: on systems with file permissions, only its owner can read a new one.
void keepPrivate(const std::string& path) {
    std::error_code ignored;
    std::filesystem::permissions(path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::replace, ignored);
}

} // namespace

Journal::Journal(const std::string& file_path) : path(file_path), readable(true) {
    readable = load();
}

bool Journal::isOpen() const {
    return readable;
}

const std::string& Journal::getError() const {
    return error;
}

const std::string& Journal::getPath() const {
    return path;
}

bool Journal::load() {
    std::error_code problem;
    if (!std::filesystem::exists(path, problem)) {
        return true; // Created when the first entry is written
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "Could not read the journal at " + path + ".";
        return false;
    }
    std::stringstream whole;
    whole << in.rdbuf();
    std::string text = whole.str();
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) {
        text.erase(0, 3); // The mark spreadsheets put at the start of a UTF-8 file
    }
    std::vector<std::vector<std::string>> rows;
    if (!readRows(text, rows)) {
        error = "The journal at " + path + " has a quote that is never closed. It has been left alone.";
        return false;
    }
    std::vector<JournalEntry> loaded;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (i == 0 && rows[0].size() == 2 && rows[0][0] == "date") {
            continue;
        }
        if (rows[i].size() == 1 && rows[i][0].empty()) {
            continue; // A blank line
        }
        if (rows[i].size() != 2 || !looksLikeDate(rows[i][0])) {
            error = "Row " + std::to_string(i + 1) + " of the journal at " + path +
                    " is not a YYYY-MM-DD date and one quoted entry. It has been left alone.";
            return false;
        }
        JournalEntry entry;
        entry.date = rows[i][0];
        entry.body = rows[i][1];
        loaded.push_back(entry);
    }
    entries = std::move(loaded);
    keepInDateOrder();
    return true;
}

void Journal::keepInDateOrder() {
    std::stable_sort(entries.begin(), entries.end(),
                     [](const JournalEntry& a, const JournalEntry& b) { return a.date < b.date; });
}

bool Journal::add(const std::string& date, const std::string& body) {
    if (!readable) {
        return false;
    }
    if (body.find('"') != std::string::npos) {
        error = "Journal entries cannot contain double quotes.";
        return false;
    }
    JournalEntry entry;
    entry.date = date;
    entry.body = body;

    std::error_code problem;
    bool is_new = !std::filesystem::exists(path, problem);
    bool ends_cleanly = true;
    if (!is_new) {
        // A file last saved by another program may not end its last row
        std::ifstream check(path, std::ios::binary | std::ios::ate);
        if (check && check.tellg() > 0) {
            check.seekg(-1, std::ios::end);
            ends_cleanly = check.get() == '\n';
        }
    }
    std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (is_new && !parent.empty()) {
        std::filesystem::create_directories(parent, problem);
    }
    {
        std::ofstream out(path, std::ios::binary | std::ios::app);
        if (is_new) {
            out << kHeader << "\n";
        }
        if (!ends_cleanly) {
            out << "\n";
        }
        out << rowFor(entry);
        out.close();
        if (!out) {
            error = "Could not write to the journal at " + path + ".";
            return false;
        }
    }
    SafeFile::sync(path); // Once the player is told it is saved, a crash should not lose it
    if (is_new) {
        keepPrivate(path);
    }
    entries.push_back(entry);
    keepInDateOrder();
    return true;
}

bool Journal::moveTo(const std::string& new_path) {
    std::error_code problem;
    if (std::filesystem::exists(new_path, problem)) {
        error = new_path + " already exists, so the journal was not moved. Choose another name.";
        return false;
    }
    std::filesystem::path parent = std::filesystem::path(new_path).parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, problem);
    }
    if (std::filesystem::exists(path, problem)) {
        // Written fresh rather than renamed, so this also works across drives
        std::string contents = std::string(kHeader) + "\n";
        for (const JournalEntry& entry : entries) {
            contents += rowFor(entry);
        }
        if (!SafeFile::write(new_path, contents, true)) {
            error = "Could not write to " + new_path + ", so the journal was not moved.";
            return false;
        }
        std::filesystem::remove(path, problem);
    } else {
        // Nothing to move yet: check the new place can be written, without leaving anything there
        std::ofstream out(new_path, std::ios::binary);
        if (!out) {
            error = "Could not write to " + new_path + ", so the journal was not moved.";
            return false;
        }
        out.close();
        std::filesystem::remove(new_path, problem);
    }
    path = new_path;
    return true;
}

const std::vector<JournalEntry>& Journal::getEntries() const {
    return entries;
}

int Journal::getCount() const {
    return static_cast<int>(entries.size());
}

int Journal::boxesFor(int count) {
    for (int size : kSizes) {
        if (count < size) {
            return size;
        }
    }
    return kSizes[kStages - 1];
}

bool Journal::earnsLife(int count) {
    int last = kSizes[kStages - 1];
    return count > last ? (count - last) % kEntriesPerLifeAfterLastScreen == 0
                        : std::find(std::begin(kSizes), std::end(kSizes), count) != std::end(kSizes);
}

int Journal::entriesToNextLife(int count) {
    int last = kSizes[kStages - 1];
    if (count < last) {
        return boxesFor(count) - count;
    }
    return kEntriesPerLifeAfterLastScreen - (count - last) % kEntriesPerLifeAfterLastScreen;
}

std::string Journal::homeDirectory() {
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    return home ? home : "";
}

std::string Journal::resolvePath(const std::string& typed, const std::string& home) {
    std::string text = typed;
    if (text == "~" || text.rfind("~/", 0) == 0 || text.rfind("~\\", 0) == 0) {
        text = text.size() > 2 ? text.substr(2) : "";
    }
    std::filesystem::path given(text);
    return given.is_absolute() ? given.string() : (std::filesystem::path(home) / given).string();
}

std::string Journal::exportText(const std::string& today) const {
    std::string text = "Quanta_Pie journal, exported " + today + ": " + std::to_string(entries.size()) +
                       (entries.size() == 1 ? " entry\n" : " entries\n");
    std::string date;
    for (const JournalEntry& entry : entries) {
        if (entry.date != date) {
            date = entry.date;
            text += "\n" + date + "\n" + std::string(date.size(), '-') + "\n";
        } else {
            text += "\n";
        }
        text += entry.body + "\n";
    }
    return text;
}

std::string Journal::sendToPrinter(const std::string& file) {
#ifdef _WIN32
    // Asks whichever program is set up to print text files
    HINSTANCE result = ShellExecuteA(nullptr, "print", file.c_str(), nullptr, nullptr, SW_HIDE);
    return reinterpret_cast<INT_PTR>(result) > 32 ? "" : "Windows could not print the file.";
#else
    for (const char* command : {"lp", "lpr"}) {
        pid_t child = fork();
        if (child < 0) {
            return "The game could not start the print command.";
        }
        if (child == 0) {
            // The print command's own messages would scribble over the game's screen.
            int quiet = open("/dev/null", O_WRONLY);
            if (quiet >= 0) {
                dup2(quiet, STDOUT_FILENO);
                dup2(quiet, STDERR_FILENO);
            }
            execlp(command, command, file.c_str(), static_cast<char*>(nullptr));
            _exit(127); // Not installed
        }
        int status = 0;
        if (waitpid(child, &status, 0) < 0 || !WIFEXITED(status)) {
            return std::string("The print command ") + command + " did not finish.";
        }
        if (WEXITSTATUS(status) == 0) {
            return "";
        }
        if (WEXITSTATUS(status) != 127) {
            return std::string("The print command ") + command + " failed. Is a printer set up?";
        }
    }
    return "This computer has no print command (lp or lpr). Is printing set up?";
#endif
}

Journal::Layout Journal::layoutFor(int boxes) {
    // Each fits within 78 columns: columns * (inner width + 1) + 1.
    static const Layout kLayouts[kStages] = {
        {2, 2, 37, 5}, {4, 2, 37, 3}, {8, 4, 18, 4}, {25, 5, 14, 3}, {36, 6, 11, 2}, {49, 7, 10, 2}, {64, 8, 8, 2},
    };
    for (const Layout& layout : kLayouts) {
        if (layout.boxes == boxes) {
            return layout;
        }
    }
    return kLayouts[kStages - 1];
}

std::string Journal::dateFor(long long milliseconds) {
    std::time_t seconds = static_cast<std::time_t>(milliseconds / 1000);
    char text[16] = "";
    if (const std::tm* local = std::localtime(&seconds)) {
        std::strftime(text, sizeof(text), "%Y-%m-%d", local);
    }
    return text;
}

std::string Journal::monthAndDay(const std::string& date) {
    return date.size() >= 10 ? date.substr(5, 2) + "/" + date.substr(8, 2) : date;
}

std::vector<std::string> Journal::boxLines(const JournalEntry& entry, int inner_width, int inner_height) {
    std::string text = monthAndDay(entry.date) + " " + entry.body;
    std::replace(text.begin(), text.end(), '\n', ' ');
    size_t room = static_cast<size_t>(inner_width) * inner_height;
    if (text.size() > room) {
        text = text.substr(0, room - 3) + "...";
    }
    std::vector<std::string> lines;
    for (int row = 0; row < inner_height; ++row) {
        size_t start = static_cast<size_t>(row) * inner_width;
        std::string line = start < text.size() ? text.substr(start, inner_width) : "";
        lines.push_back(line + std::string(inner_width - line.size(), ' '));
    }
    return lines;
}

#ifndef JOURNAL_H
#define JOURNAL_H

#include <string>
#include <vector>

struct JournalEntry {
    std::string date; // YYYY-MM-DD, local time
    std::string body; // One or more lines
};

/**
 * @class Journal
 * @brief The player's journal records, kept as one CSV file in their home directory.
 *
 * The file has a header row, then one row per entry: date,"text". The text is always quoted,
 * so it may hold commas and line breaks, but the game does not accept double quotes in it.
 * Entries are only ever appended, so a file the game cannot read is reported and left alone.
 *
 * The journal belongs to the computer, not to one run, save slot or copy of the game, so
 * starting a new run or loading an old save leaves it as it is. Its screen grows as it fills,
 * through 2, 4, 8, 25, 36, 49 and then 64 boxes. Each time a screen fills, the player earns a
 * life, and past 64 entries, every further 8 entries earn another.
 */
class Journal {
public:
    struct Layout {
        int boxes;
        int columns;
        int inner_width;
        int inner_height;
    };

    static const char* const kDefaultFileName;   // my-journal.csv, in the home directory
    static const char* const kPathSettingFile;   // In the home directory: where the player moved the journal to
    static constexpr int kMaxEntryLength = 2000;
    static constexpr int kMaxPathLength = 512;
    static constexpr int kStages = 7;
    static constexpr int kEntriesPerLifeAfterLastScreen = 8;

    explicit Journal(const std::string& path);   // A missing file is an empty journal; check isOpen() afterwards

    bool isOpen() const;                         // False if the file is there but cannot be read as a journal
    const std::string& getError() const;
    const std::string& getPath() const;

    // Each is false, with getError() set and nothing lost, if it could not be done.
    bool add(const std::string& date, const std::string& body);
    bool moveTo(const std::string& new_path);    // Refuses a place where a file already exists

    const std::vector<JournalEntry>& getEntries() const; // By date, then in the order written
    int getCount() const;

    static int boxesFor(int entries);      // The size of the screen for that many entries
    static bool earnsLife(int entries);    // Whether reaching that many entries just earned a life
    static int entriesToNextLife(int entries); // How many more entries until the next life
    static Layout layoutFor(int boxes);
    static std::string dateFor(long long milliseconds_since_epoch); // YYYY-MM-DD in local time
    static std::string monthAndDay(const std::string& date);        // MM/DD
    static std::vector<std::string> boxLines(const JournalEntry& entry, int inner_width, int inner_height);

    static std::string homeDirectory();    // %USERPROFILE% or $HOME; empty if the system does not say
    // Turns what a player typed into a full path: ~ means the home directory, and so does no directory at all.
    static std::string resolvePath(const std::string& typed, const std::string& home);

    std::string exportText(const std::string& today) const; // Every entry as plain text, grouped by date

    // Sends a text file to the system's printer. Returns an empty string, or what went wrong.
    static std::string sendToPrinter(const std::string& file);

private:
    std::string path;
    std::string error;
    bool readable;
    std::vector<JournalEntry> entries;

    bool load();
    void keepInDateOrder();
};

#endif // JOURNAL_H

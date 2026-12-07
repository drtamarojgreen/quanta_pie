#ifndef SAFE_FILE_H
#define SAFE_FILE_H

#include <string>

namespace SafeFile {

/**
 * @brief Replaces a file in one step: writes a temporary file beside it, forces that to disk, then
 * swaps it in. A crash or power cut at any moment leaves either the old file or the new one, never
 * half of either.
 * @param owner_only On systems with file permissions, only the owner can read the result.
 * @return False, with the old file untouched, if it could not be done.
 */
bool write(const std::string& path, const std::string& contents, bool owner_only = false);

/** @brief Forces what has been written to a file onto the disk. */
bool sync(const std::string& path);

} // namespace SafeFile

#endif // SAFE_FILE_H

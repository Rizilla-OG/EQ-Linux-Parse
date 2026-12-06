// files.h -- small helpers shared by every part: text case, reading and safe saves.

#pragma once

#include <cstdio>
#include <functional>
#include <string>

// "Lord Inquisitor Seru" -> "lord inquisitor seru" (ASCII)
std::string Str_Lower (std::string text);

// writes a file through `write` without ever leaving it half written: the
// text goes to path.tmp, is flushed to disk, then renamed over path.
// false (and path untouched) when anything fails.
bool File_WriteAtomic (const std::string &path, const std::function<void(FILE *file)> &write);

// a whole (small) file as text; "" when it can't be read
std::string File_ReadAll (const std::string &path);

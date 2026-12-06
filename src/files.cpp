// files.cpp -- shared text and file helpers, see files.h.

#include "files.h"

#include <algorithm>
#include <cctype>
#include <unistd.h>

std::string Str_Lower (std::string text)
{
	std::transform(text.begin(), text.end(), text.begin(), [] (unsigned char ch)
		{ return (char)tolower(ch); });
	return text;
}

bool File_WriteAtomic (const std::string &path, const std::function<void(FILE *file)> &write)
{
	std::string temp = path + ".tmp";
	FILE *file = fopen(temp.c_str(), "w");
	if (!file)
		return false;
	write(file);
	bool ok = !ferror(file) && fflush(file) == 0 && fsync(fileno(file)) == 0;
	ok = fclose(file) == 0 && ok;
	if (!ok || rename(temp.c_str(), path.c_str()) != 0)
	{
		remove(temp.c_str());
		return false;
	}
	return true;
}

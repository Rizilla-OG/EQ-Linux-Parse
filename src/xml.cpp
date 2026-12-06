// xml.cpp -- recursive descent XML reader, see xml.h.

#include "xml.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <strings.h>

namespace
{
const xml_node_t	xml_none;

struct reader_t
{
	// cppcheck-suppress uninitMemberVarNoCtor ; false positive: a reference member, always bound by the aggregate init
	const std::string	&text;
	size_t				at = 0;
	std::string			error;
	int					depth = 0;
};

bool Fail (reader_t *reader, const char *why)
{
	if (reader->error.empty())
		reader->error = std::string(why) + " at byte " + std::to_string(reader->at);
	return false;
}

void AppendUtf8 (std::string &out, unsigned code)
{
	if (code < 0x80)
		out += (char)code;
	else if (code < 0x800)
	{
		out += (char)(0xC0 | (code >> 6));
		out += (char)(0x80 | (code & 0x3F));
	}
	else if (code < 0x10000)
	{
		out += (char)(0xE0 | (code >> 12));
		out += (char)(0x80 | ((code >> 6) & 0x3F));
		out += (char)(0x80 | (code & 0x3F));
	}
	else
	{
		out += (char)(0xF0 | (code >> 18));
		out += (char)(0x80 | ((code >> 12) & 0x3F));
		out += (char)(0x80 | ((code >> 6) & 0x3F));
		out += (char)(0x80 | (code & 0x3F));
	}
}

// "&amp;" and friends at reader->at (just past the '&') into out
void ReadEntity (reader_t *reader, std::string &out)
{
	size_t	semicolon = reader->text.find(';', reader->at);
	if (semicolon == std::string::npos || semicolon - reader->at > 10)
	{
		out += '&';
		return;
	}
	std::string	name = reader->text.substr(reader->at, semicolon - reader->at);
	reader->at = semicolon + 1;
	if (name == "amp")			out += '&';
	else if (name == "lt")		out += '<';
	else if (name == "gt")		out += '>';
	else if (name == "quot")	out += '"';
	else if (name == "apos")	out += '\'';
	else if (name.size() > 1 && name[0] == '#')
		AppendUtf8(out, (unsigned)strtoul(name.c_str() + (name[1] == 'x' ? 2 : 1), nullptr, name[1] == 'x' ? 16 : 10));
	else
		out += "&" + name + ";";
}

// skips <?...?>, <!-- -->, <!DOCTYPE ...> and whitespace; true when one was skipped
bool SkipMarkup (reader_t *reader)
{
	const std::string	&text = reader->text;
	size_t				&at = reader->at;
	if (text.compare(at, 4, "<!--") == 0)
	{
		size_t	end = text.find("-->", at + 4);
		at = end == std::string::npos ? text.size() : end + 3;
		return true;
	}
	if (text.compare(at, 2, "<?") == 0)
	{
		size_t	end = text.find("?>", at + 2);
		at = end == std::string::npos ? text.size() : end + 2;
		return true;
	}
	if (text.compare(at, 2, "<!") == 0 && text.compare(at, 9, "<![CDATA[") != 0)
	{
		size_t	end = text.find('>', at + 2);
		at = end == std::string::npos ? text.size() : end + 1;
		return true;
	}
	return false;
}

std::string Trim (const std::string &text)
{
	size_t	first = text.find_first_not_of(" \t\r\n");
	if (first == std::string::npos)
		return "";
	size_t	last = text.find_last_not_of(" \t\r\n");
	return text.substr(first, last - first + 1);
}

bool ReadElement (reader_t *reader, xml_node_t *node)
{
	const std::string	&text = reader->text;
	size_t				&at = reader->at;
	if (++reader->depth > 200)
		return Fail(reader, "nested too deep");
	if (at >= text.size() || text[at] != '<')
		return Fail(reader, "expected '<'");
	at++;

	// <Name attr="..."> or <Name/>
	size_t	name_end = text.find_first_of(" \t\r\n/>", at);
	if (name_end == std::string::npos)
		return Fail(reader, "unterminated tag");
	node->name = text.substr(at, name_end - at);
	size_t	tag_end = text.find('>', name_end);
	if (tag_end == std::string::npos)
		return Fail(reader, "unterminated tag");
	at = tag_end + 1;
	if (text[tag_end - 1] == '/')
	{
		reader->depth--;
		return true;
	}

	std::string	inner;
	while (at < text.size())
	{
		if (text[at] == '<')
		{
			if (text.compare(at, 2, "</") == 0)
			{
				size_t	close = text.find('>', at);
				if (close == std::string::npos)
					return Fail(reader, "unterminated end tag");
				at = close + 1;
				node->text = Trim(inner);
				reader->depth--;
				return true;
			}
			if (text.compare(at, 9, "<![CDATA[") == 0)
			{
				size_t	end = text.find("]]>", at + 9);
				if (end == std::string::npos)
					return Fail(reader, "unterminated CDATA");
				inner += text.substr(at + 9, end - at - 9);
				at = end + 3;
				continue;
			}
			if (SkipMarkup(reader))
				continue;
			node->children.emplace_back();
			if (!ReadElement(reader, &node->children.back()))
				return false;
			continue;
		}
		if (text[at] == '&')
		{
			at++;
			ReadEntity(reader, inner);
			continue;
		}
		inner += text[at++];
	}
	return Fail(reader, "missing end tag");
}
}

const xml_node_t &xml_node_t::Child (const char *child_name) const
{
	auto	found = std::find_if(children.begin(), children.end(), [&](const xml_node_t &child) { return child.name == child_name; });
	return found != children.end() ? *found : xml_none;
}

bool xml_node_t::Flag (const char *child_name) const
{
	return !strcasecmp(Text(child_name).c_str(), "true");
}

bool Xml_Parse (const std::string &text, xml_node_t *root, std::string *error)
{
	reader_t	reader = { text, 0, "", 0 };
	*root = xml_node_t();

	// a UTF-8 byte order mark, then declarations and comments
	if (text.compare(0, 3, "\xEF\xBB\xBF") == 0)
		reader.at = 3;
	while (reader.at < text.size())
	{
		if (strchr(" \t\r\n", text[reader.at]))
			reader.at++;
		else if (!SkipMarkup(&reader))
			break;
	}
	bool	ok = ReadElement(&reader, root);
	if (!ok && error)
		*error = reader.error;
	return ok;
}

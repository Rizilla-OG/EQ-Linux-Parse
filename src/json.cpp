// json.cpp -- recursive descent JSON reader, see json.h.

#include "json.h"

#include <cstdlib>
#include <cstring>

namespace
{
const json_t	json_none;

struct reader_t
{
	const char	*p;
	const char	*end;
	std::string	error;
	int			depth;
};

void SkipSpace (reader_t *r)
{
	while (r->p < r->end && (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r'))
		r->p++;
}

bool Fail (reader_t *r, const char *why)
{
	if (r->error.empty())
		r->error = why;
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

unsigned Hex4 (const char *p)
{
	char	buf[5] = { p[0], p[1], p[2], p[3], 0 };
	return (unsigned)strtoul(buf, nullptr, 16);
}

bool ReadString (reader_t *r, std::string *out)
{
	r->p++;		// opening quote
	while (r->p < r->end && *r->p != '"')
	{
		char	c = *r->p++;
		if (c != '\\')
		{
			*out += c;
			continue;
		}
		if (r->p >= r->end)
			return Fail(r, "bad escape");
		char	e = *r->p++;
		switch (e)
		{
		case 'n':	*out += '\n'; break;
		case 't':	*out += '\t'; break;
		case 'r':	*out += '\r'; break;
		case 'b':	*out += '\b'; break;
		case 'f':	*out += '\f'; break;
		case 'u':
		{
			if (r->end - r->p < 4)
				return Fail(r, "bad \\u escape");
			unsigned	code = Hex4(r->p);
			r->p += 4;
			// surrogate pair
			if (code >= 0xD800 && code < 0xDC00 && r->end - r->p >= 6 && r->p[0] == '\\' && r->p[1] == 'u')
			{
				unsigned	low = Hex4(r->p + 2);
				if (low >= 0xDC00 && low < 0xE000)
				{
					code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
					r->p += 6;
				}
			}
			AppendUtf8(*out, code);
			break;
		}
		default:	*out += e; break;		// \" \\ \/
		}
	}
	if (r->p >= r->end)
		return Fail(r, "unterminated string");
	r->p++;
	return true;
}

bool ReadValue (reader_t *r, json_t *out)
{
	SkipSpace(r);
	if (r->p >= r->end)
		return Fail(r, "unexpected end");
	if (++r->depth > 200)
		return Fail(r, "nested too deep");

	bool	ok = true;
	char	c = *r->p;
	if (c == '{')
	{
		out->type = JSON_OBJECT;
		r->p++;
		SkipSpace(r);
		if (r->p < r->end && *r->p == '}')
			r->p++;
		else
		{
			while (ok)
			{
				SkipSpace(r);
				if (r->p >= r->end || *r->p != '"')
					return Fail(r, "expected key");
				std::string	key;
				if (!ReadString(r, &key))
					return false;
				SkipSpace(r);
				if (r->p >= r->end || *r->p != ':')
					return Fail(r, "expected ':'");
				r->p++;
				out->members.emplace_back(std::move(key), json_t());
				ok = ReadValue(r, &out->members.back().second);
				SkipSpace(r);
				if (r->p < r->end && *r->p == ',')
				{
					r->p++;
					continue;
				}
				if (r->p < r->end && *r->p == '}')
				{
					r->p++;
					break;
				}
				return Fail(r, "expected ',' or '}'");
			}
		}
	}
	else if (c == '[')
	{
		out->type = JSON_ARRAY;
		r->p++;
		SkipSpace(r);
		if (r->p < r->end && *r->p == ']')
			r->p++;
		else
		{
			while (ok)
			{
				out->items.emplace_back();
				ok = ReadValue(r, &out->items.back());
				SkipSpace(r);
				if (r->p < r->end && *r->p == ',')
				{
					r->p++;
					continue;
				}
				if (r->p < r->end && *r->p == ']')
				{
					r->p++;
					break;
				}
				return Fail(r, "expected ',' or ']'");
			}
		}
	}
	else if (c == '"')
	{
		out->type = JSON_STRING;
		ok = ReadString(r, &out->text);
	}
	else if (r->end - r->p >= 4 && !strncmp(r->p, "true", 4))
	{
		out->type = JSON_BOOL;
		out->boolean = true;
		r->p += 4;
	}
	else if (r->end - r->p >= 5 && !strncmp(r->p, "false", 5))
	{
		out->type = JSON_BOOL;
		r->p += 5;
	}
	else if (r->end - r->p >= 4 && !strncmp(r->p, "null", 4))
		r->p += 4;
	else
	{
		char	*stop;
		out->number = strtod(r->p, &stop);
		if (stop == r->p)
			return Fail(r, "unexpected character");
		out->type = JSON_NUMBER;
		r->p = stop;
	}
	r->depth--;
	return ok;
}
}

const json_t &json_t::Get (const char *key) const
{
	for (const auto &m : members)
	{
		if (m.first == key)
			return m.second;
	}
	return json_none;
}

bool Json_Parse (const char *text, size_t len, json_t *out, std::string *error)
{
	reader_t	r = { text, text + len, "", 0 };
	*out = json_t();
	bool	ok = ReadValue(&r, out);
	if (!ok && error)
		*error = r.error + " at byte " + std::to_string(r.p - text);
	return ok;
}

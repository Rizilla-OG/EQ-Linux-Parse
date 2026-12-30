// json.cpp -- recursive descent JSON reader, see json.h.

#include "json.h"

#include <algorithm>
#include <cstdio>

#include <cstdlib>
#include <cstring>

namespace
{
const json_t json_none;

struct reader_t
{
	const char *p = nullptr;
	const char *end = nullptr;
	std::string error;
	int depth = 0;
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
	const char buf[5] = { p[0], p[1], p[2], p[3], 0 };
	return (unsigned)strtoul(buf, nullptr, 16);
}

bool ReadString (reader_t *r, std::string *out)
{
	r->p++;  // opening quote
	while (r->p < r->end && *r->p != '"')
	{
		char c = *r->p++;
		if (c != '\\')
		{
			*out += c;
			continue;
		}
		if (r->p >= r->end)
			return Fail(r, "bad escape");
		char e = *r->p++;
		switch (e)
		{
		case 'n':
			*out += '\n';
			break;
		case 't':
			*out += '\t';
			break;
		case 'r':
			*out += '\r';
			break;
		case 'b':
			*out += '\b';
			break;
		case 'f':
			*out += '\f';
			break;
		case 'u':
		{
			if (r->end - r->p < 4)
				return Fail(r, "bad \\u escape");
			unsigned code = Hex4(r->p);
			r->p += 4;
			// surrogate pair
			if (code >= 0xD800 && code < 0xDC00 && r->end - r->p >= 6 && r->p[0] == '\\' && r->p[1] == 'u')
			{
				unsigned low = Hex4(r->p + 2);
				if (low >= 0xDC00 && low < 0xE000)
				{
					code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
					r->p += 6;
				}
			}
			AppendUtf8(*out, code);
			break;
		}
		default:
			*out += e;
			break;  // \" \\ \/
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

	bool ok = true;
	char c = *r->p;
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
				std::string key;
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
		char *stop;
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
	auto found = std::find_if(members.begin(), members.end(), [&] (const auto &m)
		{ return m.first == key; });
	return found != members.end() ? found->second : json_none;
}

bool Json_Parse (const char *text, size_t len, json_t *out, std::string *error)
{
	reader_t r = { text, text + len, "", 0 };
	*out = json_t();
	bool ok = ReadValue(&r, out);
	if (!ok && error)
		*error = r.error + " at byte " + std::to_string(r.p - text);
	return ok;
}

namespace
{
void WriteString (const std::string &text, std::string *out)
{
	*out += '"';
	for (unsigned char ch : text)
	{
		switch (ch)
		{
		case '"':
			*out += "\\\"";
			break;
		case '\\':
			*out += "\\\\";
			break;
		case '\n':
			*out += "\\n";
			break;
		case '\r':
			*out += "\\r";
			break;
		case '\t':
			*out += "\\t";
			break;
		default:
			if (ch < 0x20)
			{
				char escaped[8];
				snprintf(escaped, sizeof(escaped), "\\u%04x", ch);
				*out += escaped;
			}
			else
				*out += (char)ch;  // UTF-8 passes through as it is
		}
	}
	*out += '"';
}

void WriteValue (const json_t &value, int depth, std::string *out)
{
	std::string indent((depth + 1) * 2, ' '), closing(depth * 2, ' ');
	switch (value.type)
	{
	case JSON_NULL:
		*out += "null";
		break;
	case JSON_BOOL:
		*out += value.boolean ? "true" : "false";
		break;
	case JSON_STRING:
		WriteString(value.text, out);
		break;
	case JSON_NUMBER:
	{
		char number[40];
		if (value.number == (double)(long long)value.number && value.number > -1e15 && value.number < 1e15)
			snprintf(number, sizeof(number), "%lld", (long long)value.number);
		else
			snprintf(number, sizeof(number), "%.17g", value.number);
		*out += number;
		break;
	}
	case JSON_ARRAY:
		*out += '[';
		for (size_t i = 0; i < value.items.size(); i++)
		{
			*out += i ? ", " : "";
			WriteValue(value.items[i], depth + 1, out);
		}
		*out += ']';
		break;
	case JSON_OBJECT:
		*out += value.members.empty() ? "{" : "{\n";
		for (size_t i = 0; i < value.members.size(); i++)
		{
			*out += indent;
			WriteString(value.members[i].first, out);
			*out += ": ";
			WriteValue(value.members[i].second, depth + 1, out);
			*out += i + 1 < value.members.size() ? ",\n" : "\n";
		}
		*out += value.members.empty() ? "}" : closing + "}";
		break;
	}
}
}

std::string Json_Write (const json_t &value)
{
	std::string out;
	WriteValue(value, 0, &out);
	return out + "\n";
}

json_t Json_Text (const std::string &text)
{
	json_t value;
	value.type = JSON_STRING;
	value.text = text;
	return value;
}

json_t Json_Number (double number)
{
	json_t value;
	value.type = JSON_NUMBER;
	value.number = number;
	return value;
}

json_t Json_Bool (bool yes)
{
	json_t value;
	value.type = JSON_BOOL;
	value.boolean = yes;
	return value;
}

json_t Json_Array (std::vector<json_t> items)
{
	json_t value;
	value.type = JSON_ARRAY;
	value.items = std::move(items);
	return value;
}

json_t Json_Object (std::vector<std::pair<std::string, json_t>> members)
{
	json_t value;
	value.type = JSON_OBJECT;
	value.members = std::move(members);
	return value;
}

std::string Json_ForScript (const std::string &text)
{
	std::string safe;
	safe.reserve(text.size());
	for (size_t i = 0; i < text.size(); i++)
	{
		if (text[i] == '<' && i + 1 < text.size() && text[i + 1] == '/')
			safe += "<\\";
		else
			safe += text[i];
	}
	return safe;
}

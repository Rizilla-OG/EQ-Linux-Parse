// json.h -- a small JSON reader (and writer), enough for EQLogParser
// trigger exports and Piper voice files.
//
// Json_Parse builds a json_t tree. Lookups on the wrong type or a missing
// key give an empty json_t (type JSON_NULL), so chains like
// node.Get("TriggerData").Get("Pattern").Str() never need checks.

#pragma once

#include <string>
#include <utility>
#include <vector>

enum json_type_t
{
	JSON_NULL,
	JSON_BOOL,
	JSON_NUMBER,
	JSON_STRING,
	JSON_ARRAY,
	JSON_OBJECT,
};

struct json_t
{
	json_type_t type = JSON_NULL;
	bool boolean = false;
	double number = 0;
	std::string text;
	std::vector<json_t> items;  // array
	std::vector<std::pair<std::string, json_t>> members;  // object, in file order

	const json_t &Get (const char *key) const;
	const std::string &Str () const { return text; }
	double Num () const { return type == JSON_NUMBER ? number : 0; }
	bool Bool () const { return type == JSON_BOOL ? boolean : type == JSON_NUMBER && number != 0; }
};

// false (and *error set) on malformed input
bool Json_Parse (const char *text, size_t len, json_t *out, std::string *error);

// values to build a tree from
json_t Json_Text (const std::string &text);
json_t Json_Number (double number);
json_t Json_Bool (bool yes);
json_t Json_Array (std::vector<json_t> items = {});
json_t Json_Object (std::vector<std::pair<std::string, json_t>> members = {});

// JSON text that can sit inside a web page's <script>: "</" could end it early, "<\/" means the same
std::string Json_ForScript (const std::string &text);

// the tree as JSON text again (objects keep their order, two-space indents)
std::string Json_Write (const json_t &value);

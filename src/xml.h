// xml.h -- a small XML reader, enough for GINA's ShareData.xml.
//
// Elements, their text, entities (&amp; &lt; &#39; ...), CDATA; the
// declaration, comments and attributes are skipped (GINA keeps everything
// in elements). Like json.h, a missing child gives an empty node, so
// trigger.Child("TimerEndingTrigger").Text("DisplayText") never needs checks.

#pragma once

#include <string>
#include <vector>

struct xml_node_t
{
	std::string				name;
	std::string				text;		// the text directly inside, trimmed
	std::vector<xml_node_t>	children;

	const xml_node_t	&Child (const char *child_name) const;
	std::string			Text (const char *child_name) const	{ return Child(child_name).text; }
	bool				Flag (const char *child_name) const;	// "True"/"true" -> true
};

// false (and *error set) on malformed input; *root is the document element
bool	Xml_Parse (const std::string &text, xml_node_t *root, std::string *error);

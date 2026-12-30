// ui_logview.cpp -- the Log window: chat by channel, and search the whole log.
//
// Chat: every chat line is caught as the log is read (backlog and live) and
// kept (the newest CHAT_KEEP), sorted into channels: raid, group, guild,
// tells, say, shout, auction, ooc and custom channels ("Luclin:3"). Your
// own lines ("You tell your raid, ...") go in their channel too. Channels
// can be hidden and the list filtered by speaker or words.
//
// Search: reads the whole log file (not only what the app loaded) on a
// background thread for plain text or a regex, newest SEARCH_KEEP matches
// kept. It can be stopped; the window stays usable meanwhile.

#include "app.h"
#include "files.h"
#include "imgui.h"
#include "imgui_stdlib.h"

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

#include <atomic>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

bool log_window_open;
static std::string wanted_tab;  // UI_LogWindowTab: picked on the next draw

void UI_LogWindowTab (const char *tab)
{
	log_window_open = true;
	wanted_tab = tab;
}

namespace
{
const size_t CHAT_KEEP = 50000;
const size_t SEARCH_KEEP = 5000;

struct chat_line_t
{
	time_t when = 0;
	std::string channel;  // "raid", "group", "Luclin:3"...
	std::string speaker;
	std::string text;
	std::string body;  // the whole line after the stamp, for "Make trigger"
};

std::deque<chat_line_t> chat;
std::map<std::string, bool> channel_shown;  // every channel seen, and whether it shows
std::string chat_filter;

// search state, shared with the search thread
std::thread search_thread;
std::atomic<bool> search_running;
std::atomic<bool> search_stop;
std::atomic<long long> search_read;  // bytes read so far
long long search_size;
std::mutex search_lock;
std::deque<std::string> search_hits;  // guarded by search_lock
std::atomic<int> search_count;
std::string search_text;
bool search_regex;
std::string search_error;

// "Fennick tells the raid, 'pull'" -> channel, speaker, text. false: not chat
bool ReadChat (const std::string &body, chat_line_t *line)
{
	if (body.size() < 4 || body.back() != '\'')
		return false;
	size_t quote = body.find(", '");
	if (quote == std::string::npos)
		return false;
	std::string head = body.substr(0, quote);
	line->text = body.substr(quote + 3, body.size() - quote - 4);

	static const struct
	{
		const char *form;  // after the speaker (or "You")
		const char *channel;
	} forms[] = {
		{ " tells the raid", "raid" },
		{ " tells the group", "group" },
		{ " tells the guild", "guild" },
		{ " tells you", "tell" },
		{ " says out of character", "ooc" },
		{ " says", "say" },
		{ " shouts", "shout" },
		{ " auctions", "auction" },
	};
	for (const auto &form : forms)
	{
		size_t at = head.size() >= strlen(form.form) ? head.size() - strlen(form.form) : std::string::npos;
		if (at != std::string::npos && at > 0 && head.compare(at, std::string::npos, form.form) == 0)
		{
			line->speaker = head.substr(0, at);
			line->channel = form.channel;
			return line->speaker.find(' ') == std::string::npos || line->channel == "say" || line->channel == "shout";
		}
	}

	// your own: "You tell your raid", "You tell your party", "You say to your guild",
	// "You told Fennick", "You say", "You shout", "You auction", "You tell Luclin:3"
	if (head.compare(0, 4, "You ") == 0)
	{
		line->speaker = Log_Player();
		std::string rest = head.substr(4);
		if (rest == "tell your raid")
			line->channel = "raid";
		else if (rest == "tell your party")
			line->channel = "group";
		else if (rest == "say to your guild")
			line->channel = "guild";
		else if (rest.compare(0, 5, "told ") == 0)
			line->channel = "tell";
		else if (rest == "say")
			line->channel = "say";
		else if (rest == "shout")
			line->channel = "shout";
		else if (rest == "auction")
			line->channel = "auction";
		else if (rest == "say out of character")
			line->channel = "ooc";
		else if (rest.compare(0, 5, "tell ") == 0 && rest.find(':') != std::string::npos)
			line->channel = rest.substr(5);
		else
			return false;
		if (line->channel == "tell")
			line->speaker = std::string(Log_Player()) + " -> " + rest.substr(5);
		return true;
	}

	// custom channels: "Fennick tells Luclin:3"
	size_t tells = head.find(" tells ");
	if (tells != std::string::npos && head.find(':', tells) != std::string::npos && head.find(' ') == tells)
	{
		line->speaker = head.substr(0, tells);
		line->channel = head.substr(tells + 7);
		return true;
	}
	return false;
}

void SearchThread (const std::string &path, const std::string &text, bool regex)
{
	FILE *file = fopen(path.c_str(), "rb");
	if (!file)
	{
		search_running = false;
		return;
	}
	pcre2_code *code = nullptr;
	pcre2_match_data *match = nullptr;
	if (regex)
	{
		int error;
		PCRE2_SIZE offset;
		code = pcre2_compile((PCRE2_SPTR)text.c_str(), text.size(), PCRE2_CASELESS, &error, &offset, nullptr);
		if (code)
		{
			pcre2_jit_compile(code, PCRE2_JIT_COMPLETE);
			match = pcre2_match_data_create_from_pattern(code, nullptr);
		}
	}
	std::string lower_text = Str_Lower(text);
	std::string line, lower;
	long long read = 0;
	while (!search_stop && Log_ReadLine(file, &line))
	{
		read += (long long)line.size();
		if ((read & 0xFFFF) < (long long)line.size())
			search_read = read;
		bool hit;
		if (code)
			hit = pcre2_match(code, (PCRE2_SPTR)line.c_str(), line.size(), 0, 0, match, nullptr) >= 0;
		else
		{
			lower = Str_Lower(line);
			hit = lower.find(lower_text) != std::string::npos;
		}
		if (!hit)
			continue;
		line.resize(strcspn(line.c_str(), "\r\n"));
		std::lock_guard<std::mutex> hold(search_lock);
		search_hits.push_back(line);
		if (search_hits.size() > SEARCH_KEEP)
			search_hits.pop_front();
		search_count++;
	}
	search_read = read;
	fclose(file);
	if (match)
		pcre2_match_data_free(match);
	if (code)
		pcre2_code_free(code);
	search_running = false;
}

void StartSearch ()
{
	search_stop = true;
	if (search_thread.joinable())
		search_thread.join();
	search_error.clear();
	if (search_text.empty() || current_log.empty())
		return;
	if (search_regex)
	{
		// check the pattern here so the error shows in the window
		int error;
		PCRE2_SIZE offset;
		pcre2_code *code = pcre2_compile(reinterpret_cast<PCRE2_SPTR>(search_text.c_str()), search_text.size(), PCRE2_CASELESS, &error, &offset, nullptr);
		if (!code)
		{
			PCRE2_UCHAR message[200];
			pcre2_get_error_message(error, message, sizeof(message));
			search_error = std::string(reinterpret_cast<const char *>(message)) + " at " + std::to_string(offset);
			return;
		}
		pcre2_code_free(code);
	}
	{
		std::lock_guard<std::mutex> hold(search_lock);
		search_hits.clear();
	}
	search_count = 0;
	search_read = 0;
	FILE *file = fopen(current_log.c_str(), "rb");
	search_size = 0;
	if (file)
	{
		fseeko(file, 0, SEEK_END);
		search_size = ftello(file);
		fclose(file);
	}
	search_stop = false;
	search_running = true;
	search_thread = std::thread(SearchThread, current_log, search_text, search_regex);
}

ImVec4 ChannelColor (const std::string &channel)
{
	if (channel == "raid")
		return ImVec4(1.0f, 0.55f, 0.25f, 1);
	if (channel == "group")
		return ImVec4(0.45f, 0.8f, 1.0f, 1);
	if (channel == "guild")
		return ImVec4(0.45f, 1.0f, 0.5f, 1);
	if (channel == "tell")
		return ImVec4(0.95f, 0.5f, 0.95f, 1);
	if (channel == "shout")
		return ImVec4(1.0f, 0.4f, 0.4f, 1);
	if (channel == "say")
		return ImVec4(0.9f, 0.9f, 0.9f, 1);
	return ImVec4(0.75f, 0.75f, 0.55f, 1);
}

// right-click the row just drawn: make a trigger from its line
void LineMenu (int row, const std::string &line)
{
	ImGui::PushID(row);
	if (ImGui::BeginPopupContextItem("line_menu"))
	{
		if (ImGui::MenuItem("Make trigger from this line"))
			Triggers_NewFromLine(line);
		if (ImGui::MenuItem("Copy line"))
			ImGui::SetClipboardText(line.c_str());
		ImGui::EndPopup();
	}
	ImGui::PopID();
}

void ChatTab ()
{
	// channel boxes
	for (auto &[channel, shown] : channel_shown)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ChannelColor(channel));
		ImGui::Checkbox(channel.c_str(), &shown);
		ImGui::PopStyleColor();
		ImGui::SameLine();
	}
	ImGui::NewLine();
	ImGui::SetNextItemWidth(280);
	ImGui::InputTextWithHint("##chatfilter", "filter by speaker or words", &chat_filter);
	ImGui::SameLine();
	ImGui::TextDisabled("%zu lines   (right-click what was said to make a trigger from it)", chat.size());

	std::string wanted = Str_Lower(chat_filter);
	static std::vector<int> rows;
	rows.clear();
	for (int i = (int)chat.size() - 1; i >= 0; i--)
	{
		const chat_line_t &line = chat[i];
		if (!channel_shown[line.channel])
			continue;
		if (!wanted.empty() && Str_Lower(line.speaker).find(wanted) == std::string::npos && Str_Lower(line.text).find(wanted) == std::string::npos)
			continue;
		rows.push_back(i);
	}

	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable;
	if (!ImGui::BeginTable("chat", 4, flags))
		return;
	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 130);
	ImGui::TableSetupColumn("Channel", ImGuiTableColumnFlags_WidthFixed, 80);
	ImGui::TableSetupColumn("Who", ImGuiTableColumnFlags_WidthFixed, 140);
	ImGui::TableSetupColumn("Said", ImGuiTableColumnFlags_WidthStretch);
	ImGui::TableHeadersRow();
	ImGuiListClipper clipper;
	clipper.Begin((int)rows.size());
	while (clipper.Step())
	{
		for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
		{
			const chat_line_t &line = chat[rows[row]];
			char when[32];
			tm date;
			gmtime_r(&line.when, &date);
			strftime(when, sizeof(when), "%b %d %H:%M:%S", &date);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled("%s", when);
			ImGui::TableNextColumn();
			ImGui::TextColored(ChannelColor(line.channel), "%s", line.channel.c_str());
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(line.speaker.c_str());
			ImGui::TableNextColumn();
			ImGui::TextWrapped("%s", line.text.c_str());
			LineMenu(row, line.body);
		}
	}
	ImGui::EndTable();
}

void SearchTab ()
{
	ImGui::SetNextItemWidth(360);
	bool go = ImGui::InputTextWithHint("##search", "words, or a regex", &search_text, ImGuiInputTextFlags_EnterReturnsTrue);
	ImGui::SameLine();
	ImGui::Checkbox("regex", &search_regex);
	ImGui::SameLine();
	if (ImGui::Button("Search whole log") || go)
		StartSearch();
	if (search_running)
	{
		ImGui::SameLine();
		if (ImGui::Button("Stop"))
			search_stop = true;
		ImGui::SameLine();
		ImGui::ProgressBar(search_size ? (float)search_read / search_size : 0.0f, ImVec2(160, 0));
	}
	if (!search_error.empty())
		ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1), "Pattern error: %s", search_error.c_str());
	ImGui::TextDisabled("%d matches%s   (right-click a line to make a trigger from it)", (int)search_count, search_count > (int)SEARCH_KEEP ? ", newest 5000 shown" : "");

	std::lock_guard<std::mutex> hold(search_lock);
	ImGui::BeginChild("hits", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
	ImGuiListClipper clipper;
	clipper.Begin((int)search_hits.size());
	while (clipper.Step())
	{
		for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
		{
			const std::string &hit = search_hits[search_hits.size() - 1 - row];  // newest first
			ImGui::TextUnformatted(hit.c_str());
			LineMenu(row, hit);
		}
	}
	ImGui::EndChild();
}
}

void Chat_Line (const char *line, int len)
{
	while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
		len--;
	if (len <= 27)
		return;
	chat_line_t entry;
	if (!ReadChat(std::string(line + 27, len - 27), &entry))
		return;
	entry.when = Log_ParseStamp(line, len);
	entry.body.assign(line + 27, len - 27);
	if (!channel_shown.count(entry.channel))
		channel_shown[entry.channel] = true;
	chat.push_back(std::move(entry));
	if (chat.size() > CHAT_KEEP)
		chat.pop_front();
}

void Chat_Clear ()
{
	chat.clear();
}

void Logview_Shutdown ()
{
	search_stop = true;
	if (search_thread.joinable())
		search_thread.join();
}

void UI_LogWindow (bool *open)
{
	ImGui::SetNextWindowSize(ImVec2(980, 600), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowPos(ImVec2(60, 60), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Log###logwindow", open))
	{
		ImGui::End();
		return;
	}
	if (ImGui::BeginTabBar("logtabs"))
	{
		if (ImGui::BeginTabItem("Chat"))
		{
			ChatTab();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Search"))
		{
			SearchTab();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Loot"))
		{
			UI_LootTab();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Rolls"))
		{
			UI_RollsTab();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("Coin", nullptr, wanted_tab == "Coin" ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None))
		{
			wanted_tab.clear();
			UI_CoinTab();
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}
	ImGui::End();
}

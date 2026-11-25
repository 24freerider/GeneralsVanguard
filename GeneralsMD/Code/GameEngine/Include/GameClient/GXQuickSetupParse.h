// GeneralsX: The grammar of the quick setup line ("1v31 hard autopos", wh1ter0se's words: "/setup 1v1/FFA/1v31 hard/medium/easy/mixed autopos"), asked for by a player: "setup takes long / if i could type set me up 1 vs 31 hard tanks". Plain C++ and no engine
// type, on purpose, so the words can be tested without a game (scripts/test/audit/bench/quick_setup_grammar.cpp). What the
// words DO to a lobby is GXQuickSetup.inl.
//
// Everything is one short hint or nothing at all: an unknown word changes no seat, because half a line applied to a
// lobby looks like a bug. The hint names the word it did not understand.
#pragma once

#include <cstdlib>
#include <string>
#include <vector>

enum GXQuickSetupDifficulty { GXQS_DIFFICULTY_UNSET = -1, GXQS_EASY, GXQS_MEDIUM, GXQS_HARD, GXQS_MIXED };

enum { GXQS_FFA_FILL = -1, GXQS_MAX_SEATS = 32 };

struct GXQuickSetupSpec
{
	std::vector<int> teams;				///< seats per team: 1v31 is {1, 31}; empty when the line names no shape
	int ffaSeats;									///< ffa8 is 8; GXQS_FFA_FILL for a bare ffa (every seat the map has); 0 when not asked
	int difficulty;								///< GXQuickSetupDifficulty
	std::vector<std::string> armies;	///< canonical ids in the order named (see gxqsArmyId)
	long cash;										///< -1 when not asked
	int superweapons;							///< -1 not asked, 0 "sw off" (the Limit Superweapons box ticked), 1 "sw on" (unticked)
	bool autoPos;									///< autopos: give every player a start position now

	GXQuickSetupSpec() : ffaSeats(0), difficulty(GXQS_DIFFICULTY_UNSET), cash(-1), superweapons(-1), autoPos(false) {}

	/// 0 for no shape, and for a bare ffa, whose count comes from the map.
	int seatCount() const
	{
		if (ffaSeats > 0)
			return ffaSeats;
		int n = 0;
		for (size_t i = 0; i < teams.size(); ++i)
			n += teams[i];
		return n;
	}
};

/// The canonical id of an army word, "" if it is not one. "superweapon" counts only as a general: the on/off switch is
/// caught before this is asked.
inline std::string gxqsArmyId(const std::string &t)
{
	static const char * const table[][2] =
	{
		{ "usa", "usa" }, { "america", "usa" }, { "us", "usa" },
		{ "china", "china" },
		{ "gla", "gla" },
		{ "airforce", "airforce" }, { "air", "airforce" },
		{ "laser", "laser" },
		{ "superweapon", "superweapon" }, { "super", "superweapon" },
		{ "tank", "tank" }, { "tanks", "tank" },
		{ "infantry", "infantry" }, { "inf", "infantry" },
		{ "nuke", "nuke" }, { "nukes", "nuke" },
		{ "demo", "demo" }, { "demolition", "demo" },
		{ "stealth", "stealth" },
		{ "toxin", "toxin" }, { "chem", "toxin" },
		{ "random", "random" },
	};
	for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); ++i)
		if (t == table[i][0])
			return table[i][1];
	return std::string();
}

inline bool gxqsDigits(const std::string &t)
{
	if (t.empty())
		return false;
	for (size_t i = 0; i < t.size(); ++i)
		if (t[i] < '0' || t[i] > '9')
			return false;
	return true;
}

/// "1v31" or "2v2v2v2" into its seats.
inline bool gxqsTeamShape(const std::string &t, std::vector<int> &seats)
{
	seats.clear();
	size_t start = 0;
	while (true)
	{
		const size_t v = t.find('v', start);
		const std::string part = t.substr(start, v == std::string::npos ? std::string::npos : v - start);
		if (part.size() > 3 || !gxqsDigits(part))
			return false;
		seats.push_back(atoi(part.c_str()));
		if (v == std::string::npos)
			break;
		start = v + 1;
	}
	return seats.size() >= 2;
}

/// "200k", "1m", "$50000", "$1.5m" into a whole amount; -1 if it is none of those. A bare number is not cash unless the
/// word "cash" came first (allowBare), so a stray "32" still reaches the hint instead of quietly becoming $32.
inline long gxqsAmount(const std::string &word, bool allowBare)
{
	std::string t = word;
	bool marked = false;
	if (!t.empty() && t[0] == '$')
	{
		t.erase(0, 1);
		marked = true;
	}
	long multiplier = 1;
	if (!t.empty() && (t[t.size() - 1] == 'k' || t[t.size() - 1] == 'm'))
	{
		multiplier = t[t.size() - 1] == 'k' ? 1000 : 1000000;
		t.erase(t.size() - 1);
		marked = true;
	}
	if (t.empty() || t.size() > 9 || (!marked && !allowBare))
		return -1;
	int dots = 0;
	for (size_t i = 0; i < t.size(); ++i)
	{
		if (t[i] == '.')
		{
			if (++dots > 1)
				return -1;
		}
		else if (t[i] < '0' || t[i] > '9')
			return -1;
	}
	return (long)(atof(t.c_str()) * (double)multiplier + 0.5);
}

inline std::vector<std::string> gxqsWords(const char *line)
{
	std::vector<std::string> words;
	std::string word;
	for (const char *p = line; ; ++p)
	{
		const char c = *p;
		if (c == 0 || c == ' ' || c == '\t' || c == ',' || c == ';')
		{
			if (!word.empty())
				words.push_back(word);
			word.clear();
			if (c == 0)
				break;
		}
		else
			word += (char)((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
	}
	return words;
}

/// Reads the whole line. Returns false with one short hint in `error` when any word is not understood; `out` is then
/// not to be applied.
inline bool gxqsParse(const char *line, GXQuickSetupSpec &out, std::string &error)
{
	const std::vector<std::string> w = gxqsWords(line);
	const char * const example = "try 1v31 hard autopos";
	if (w.empty())
	{
		error = example;
		return false;
	}

	for (size_t i = 0; i < w.size(); ++i)
	{
		const std::string &t = w[i];
		const std::string next = i + 1 < w.size() ? w[i + 1] : std::string();

		if (t == "set" || t == "me" || t == "up" || t == "a" || t == "an" || t == "the" || t == "game" || t == "with" ||
				t == "on" || t == "and" || t == "of" || t == "players" || t == "vs" || t == "v")
			continue;

		if (t == "map")
		{
			error = "Pick the map with Select Map";
			return false;
		}

		if (t.compare(0, 3, "ffa") == 0)
		{
			std::string count = t.substr(3);
			if (count.empty() && gxqsDigits(next))
			{
				count = next;
				++i;
			}
			if (count.empty())
			{
				out.ffaSeats = GXQS_FFA_FILL;
				continue;
			}
			if (!gxqsDigits(count))
			{
				error = "Free for all: ffa, or a count like ffa8";
				return false;
			}
			out.ffaSeats = atoi(count.c_str());
			if (out.ffaSeats == 0)
			{
				error = "At least 2 players";
				return false;
			}
			continue;
		}

		std::vector<int> seats;
		if (gxqsTeamShape(t, seats))
		{
			out.teams = seats;
			continue;
		}
		if (gxqsDigits(t) && next == "vs" && i + 2 < w.size() && gxqsDigits(w[i + 2]))
		{
			seats.clear();
			seats.push_back(atoi(t.c_str()));
			i += 2;
			seats.push_back(atoi(w[i].c_str()));
			while (i + 2 < w.size() && w[i + 1] == "vs" && gxqsDigits(w[i + 2]))
			{
				i += 2;
				seats.push_back(atoi(w[i].c_str()));
			}
			out.teams = seats;
			continue;
		}

		if (t == "easy") { out.difficulty = GXQS_EASY; continue; }
		if (t == "medium" || t == "med" || t == "normal") { out.difficulty = GXQS_MEDIUM; continue; }
		if (t == "hard") { out.difficulty = GXQS_HARD; continue; }
		if (t == "mixed") { out.difficulty = GXQS_MIXED; continue; }
		if (t == "autopos") { out.autoPos = true; continue; }
		if (t == "brutal")
		{
			error = "No Brutal AI in this build - hard is the top one";
			return false;
		}

		if (t == "cash")
		{
			const long amount = i + 1 < w.size() ? gxqsAmount(next, true) : -1;
			if (amount < 0)
			{
				error = "Cash: say how much, e.g. cash 200k";
				return false;
			}
			out.cash = amount;
			++i;
			continue;
		}
		const long amount = gxqsAmount(t, false);
		if (amount >= 0)
		{
			out.cash = amount;
			continue;
		}

		const bool switchWord = (next == "on" || next == "off" || next == "yes" || next == "no");
		if (t == "nosw" || ((t == "sw" || t == "superweapons" || t == "superweapon") && switchWord))
		{
			out.superweapons = (t == "nosw" || next == "off" || next == "no") ? 0 : 1;
			if (t != "nosw")
				++i;
			continue;
		}

		const std::string army = gxqsArmyId(t);
		if (!army.empty())
		{
			out.armies.push_back(army);
			continue;
		}

		error = "Unknown word \"" + t + "\" - " + example;
		return false;
	}

	if (out.ffaSeats != 0 && !out.teams.empty())
	{
		error = "Teams or free for all, not both";
		return false;
	}
	for (size_t i = 0; i < out.teams.size(); ++i)
	{
		if (out.teams[i] < 1)
		{
			error = "Every team needs a player";
			return false;
		}
	}
	const int seats = out.seatCount();
	if ((out.ffaSeats > 0 || !out.teams.empty()) && seats < 2)
	{
		error = "At least 2 players";
		return false;
	}
	if (seats > GXQS_MAX_SEATS)
	{
		error = "32 players is the most";
		return false;
	}

	if (out.armies.size() > 1)
	{
		const size_t sides = out.teams.size();
		if (out.ffaSeats != 0 || sides < 2)
		{
			error = "Name one army, or give teams: 1v1 usa vs china";
			return false;
		}
		if (out.armies.size() != 2 && out.armies.size() != sides)
		{
			error = "Armies must match the teams: 2v2v2 usa china gla";
			return false;
		}
	}
	return true;
}

/// What a seat the /setup shape leaves over becomes. CLOSED, always: a seat the map change closed
/// past its capacity must not reopen, and an open seat past the shape lets a stranger join a lobby whose Start then
/// refuses (TooManyPlayers). `wasClosed` is the seat's state before the line ran.
enum GxqsLeftover { GXQS_LEFTOVER_OPEN, GXQS_LEFTOVER_CLOSED };
inline GxqsLeftover gxqsLeftoverState( bool wasClosed )
{
	(void)wasClosed;
	return GXQS_LEFTOVER_CLOSED;
}

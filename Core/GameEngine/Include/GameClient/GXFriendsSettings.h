/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 GeneralsX contributors
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

// GeneralsX: The pure half of the friend settings and blocks the relay keeps per account (relay.js
// SET_TAG, README "Friend settings and blocks"): GXLobbyPresence speaks the wire, the Communicator's Settings tab shows it
// (WOLBuddyOverlay.cpp), and everything here is tested by scripts/test/friends-settings-test.cpp. GameClient only and
// header-only, so nothing here is in the SimID digest and no build list changes. No engine types: the presence-socket test
// (lobby-presence-fsm-test.cpp) compiles GXLobbyPresence.cpp, which includes this, with empty stand-ins for the engine.
//
//   SETTINGS  [0] direct messages from e(veryone) f(riends) n(obody); [1] friend requests y/n; [2] game invites e/f/n;
//             [3] whispers while in a game e/f/n. "eyef" is the behaviour before the feature, and the relay's default.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace GXFriendsSettings
{
enum { POSITIONS = 4, HANDLE_LEN = 12, PAGE_MAX = 64, PAGES_MAX = 4, FRIENDS_MAX = PAGE_MAX * PAGES_MAX };
enum { LOST_MAX = 3 };			///< an op lost this many times running is given up (each loss is five unanswered tries)
static const unsigned long long VERSION_MAX = 4294967295ULL;	///< relay.js: an f version is 1-10 digits, at most 2^32 - 1
static const char DEFAULT_SETTINGS[] = "eyef";

inline bool letterOk( int pos, char c )
{
	if (pos == 1)
		return c == 'y' || c == 'n';
	return (pos == 0 || pos == 2 || pos == 3) && (c == 'e' || c == 'f' || c == 'n');
}

/// The relay's SET_RE, [efn][yn][efn][efn], exactly.
inline bool valid( const char *s )
{
	if (s == nullptr || std::strlen( s ) != POSITIONS)
		return false;
	for (int i = 0; i < POSITIONS; ++i)
		if (!letterOk( i, s[i] ))
			return false;
	return true;
}

/// The value one click moves a position to: e -> f -> n -> e, and y -> n -> y for friend requests.
inline char nextLetter( int pos, char c )
{
	if (pos == 1)
		return c == 'y' ? 'n' : 'y';
	return c == 'e' ? 'f' : (c == 'f' ? 'n' : 'e');
}

/// `s` with position `pos` clicked once; a string that is not settings is clicked from the default.
inline std::string cycled( const std::string &s, int pos )
{
	std::string out = valid( s.c_str() ) ? s : std::string( DEFAULT_SETTINGS );
	if (pos >= 0 && pos < POSITIONS)
		out[pos] = nextLetter( pos, out[pos] );
	return out;
}

/// The relay's SOC_HANDLE_RE: twelve of [A-Za-z0-9_-].
inline bool isHandle( const std::string &h )
{
	if (h.size() != HANDLE_LEN)
		return false;
	for (size_t i = 0; i < h.size(); ++i)
	{
		const char c = h[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
			return false;
	}
	return true;
}

/// A string-table label and the English used when the table has none (TheGameText->FETCH_OR_SUBSTITUTE).
struct Label
{
	const char *key;
	const wchar_t *fallback;
};

inline Label rowLabel( int pos )
{
	switch (pos)
	{
		case 0: return { "GUI:GXSetDMs", L"Direct messages" };
		case 1: return { "GUI:GXSetRequests", L"Friend requests" };
		case 2: return { "GUI:GXSetInvites", L"Game invites" };
		default: return { "GUI:GXSetWhispers", L"Whispers while I'm in a game" };
	}
}

inline Label valueLabel( int pos, char c )
{
	if (!letterOk( pos, c ))
		return { "GUI:GXSetUnknown", L"?" };
	if (pos == 1)
		return c == 'y' ? Label{ "GUI:GXSetOn", L"On" } : Label{ "GUI:GXSetOff", L"Off" };
	return c == 'e' ? Label{ "GUI:GXSetEveryone", L"Everyone" }
		: (c == 'f' ? Label{ "GUI:GXSetFriendsOnly", L"Friends only" } : Label{ "GUI:GXSetNobody", L"Nobody" });
}

inline bool digitsOk( const std::string &s, size_t maxLen )
{
	if (s.empty() || s.size() > maxLen)
		return false;
	for (size_t i = 0; i < s.size(); ++i)
		if (s[i] < '0' || s[i] > '9')
			return false;
	return true;
}

/// An op the relay reads (relay.js parseSetRequest): "?", "s <settings>", "b+ <handle>", "b- <handle>" or
/// "f <ver> <i> <n> [<handle> ...]". The relay answers a malformed line with nothing at all, so one is never queued.
inline bool opOk( const char *op )
{
	if (op == nullptr)
		return false;
	std::vector<std::string> w;
	const std::string s( op );
	size_t p = 0;
	while (p <= s.size())
	{
		size_t q = s.find( ' ', p );
		if (q == std::string::npos)
			q = s.size();
		w.push_back( s.substr( p, q - p ) );
		p = q + 1;
	}
	if (w.size() == 1)
		return w[0] == "?";
	if (w.size() == 2 && w[0] == "s")
		return valid( w[1].c_str() );
	if (w.size() == 2 && (w[0] == "b+" || w[0] == "b-"))
		return isHandle( w[1] );
	if (w[0] != "f" || w.size() < 4 || w.size() > 4 + PAGE_MAX || !digitsOk( w[1], 10 ) || w[1][0] == '0'
		|| std::strtoull( w[1].c_str(), nullptr, 10 ) > VERSION_MAX || !digitsOk( w[2], 1 ) || !digitsOk( w[3], 1 ))
		return false;
	const int i = w[2][0] - '0', n = w[3][0] - '0';
	if (i < 1 || i > n || n > PAGES_MAX)
		return false;
	for (size_t k = 4; k < w.size(); ++k)
		if (!isHandle( w[k] ))
			return false;
	return true;
}

/// A friends list as the relay keeps it: handles only, sorted, once each, at most FRIENDS_MAX.
/// Trade-off: past 256 friends the rest are not sent (the relay refuses the whole list as 'full'); only "friends only" reads it.
inline std::vector<std::string> canonical( const std::vector<std::string> &handles )
{
	std::vector<std::string> out;
	for (size_t i = 0; i < handles.size(); ++i)
		if (isHandle( handles[i] ))
			out.push_back( handles[i] );
	std::sort( out.begin(), out.end() );
	out.erase( std::unique( out.begin(), out.end() ), out.end() );
	if (out.size() > (size_t)FRIENDS_MAX)
		out.resize( FRIENDS_MAX );
	return out;
}

/// The next friends-list version. The relay ignores one at or below the last it took for the account - kept across its
/// restarts, and shared by every device of the account - so it must GROW: past the last this client sent, and at least the
/// clock (unix seconds), which is what makes another device's or an earlier run's lower. 32 bits, never 0.
inline unsigned long long nextVersion( unsigned long long lastSent, unsigned long long nowSeconds )
{
	const unsigned long long next = (lastSent >= VERSION_MAX ? VERSION_MAX : lastSent + 1);
	const unsigned long long v = next > nowSeconds ? next : nowSeconds;
	return v > VERSION_MAX ? VERSION_MAX : v;
}

/// The WHOLE friends list as GXSET f ops, version `ver` (1 to 2^32 - 1): one page even for no friends, so the relay's copy is
/// emptied too.
inline std::vector<std::string> friendPages( const std::vector<std::string> &handles, unsigned long long ver )
{
	const std::vector<std::string> list = canonical( handles );
	const size_t pages = list.empty() ? 1 : (list.size() + PAGE_MAX - 1) / PAGE_MAX;
	const std::string v = std::to_string( ver == 0 ? 1ULL : (ver > VERSION_MAX ? VERSION_MAX : ver) );
	std::vector<std::string> out;
	for (size_t i = 0; i < pages; ++i)
	{
		std::string op = "f " + v + " " + std::to_string( i + 1 ) + " " + std::to_string( pages );
		for (size_t k = i * PAGE_MAX; k < list.size() && k < (i + 1) * PAGE_MAX; ++k)
			op += " " + list[k];
		out.push_back( op );
	}
	return out;
}

/// One op in flight per key: the settings are one key, each handle's b+ and b- another, every f page and the ask their own. A
/// later intent for a key goes out only after the earlier op's answer, so the relay never takes them in the other order.
inline std::string opKey( const std::string &op )
{
	if (op.compare( 0, 2, "s " ) == 0)
		return "s";
	if (op.size() == 3 + HANDLE_LEN && (op.compare( 0, 3, "b+ " ) == 0 || op.compare( 0, 3, "b- " ) == 0))
		return "b " + op.substr( 3 );
	return op;
}

/// GXSETS pages back into one list. Every page names the ask it answers (its req), and GXLobbyPresence sends each ask - and
/// each retry of one - with a new req and says so (expect): only the current ask's pages are taken, so a page of an older ask
/// is nobody's however soon after it comes (c1 + c2 P1: an old ask's page must never complete a newer one's). Within one
/// ask, a page that disagrees with what is held (another n, other settings, a held page that now lists other handles) starts
/// the build again; a repeat of a held page is a duplicate.
struct Assembly
{
	unsigned req;		///< the current ask; 0 = none, every page is nobody's
	int n;
	std::string settings;
	std::vector<std::string> pages[PAGES_MAX];
	unsigned got;		///< bit (i - 1) per page held

	Assembly() { clear(); }
	/// Nothing held and no ask expected.
	void clear()
	{
		req = 0;
		restart();
	}
	/// The ask `ask` is the current one: what is held for another goes.
	void expect( unsigned ask )
	{
		if (ask != req)
			clear();
		req = ask;
	}
	void restart()
	{
		n = 0;
		settings.clear();
		got = 0;
		for (int i = 0; i < PAGES_MAX; ++i)
			pages[i].clear();
	}

	/// Page i of count of the answer to the ask `ask`. TRUE when it completed the current ask's list: then `outSettings` and
	/// `outBlocks` (page order, once each) are it.
	bool feed( unsigned ask, int i, int count, const std::string &s, const std::vector<std::string> &handles,
		std::string &outSettings, std::vector<std::string> &outBlocks )
	{
		if (req == 0 || ask != req || count < 1 || count > PAGES_MAX || i < 1 || i > count || !valid( s.c_str() ))
			return false;
		std::vector<std::string> page;
		for (size_t k = 0; k < handles.size() && page.size() < (size_t)PAGE_MAX; ++k)
			if (isHandle( handles[k] ))
				page.push_back( handles[k] );
		const unsigned bit = 1u << (i - 1);
		if (got == 0 || count != n || s != settings || ((got & bit) != 0 && pages[i - 1] != page))
		{
			restart();
			n = count;
			settings = s;
		}
		else if (got & bit)
			return false;		// a duplicate
		pages[i - 1] = page;
		got |= bit;
		if (got != (1u << n) - 1u)
			return false;
		outSettings = settings;
		outBlocks.clear();
		for (int p = 0; p < n; ++p)
			for (size_t k = 0; k < pages[p].size(); ++k)
				if (std::find( outBlocks.begin(), outBlocks.end(), pages[p][k] ) == outBlocks.end())
					outBlocks.push_back( pages[p][k] );
		restart();
		return true;
	}
};

/// MIGRATE: the local ignores' handles the relay does not list yet, in local order, once each. Sent as b+ once per admission;
/// the relay's list is the one shown, and the local ignores stay (they still hide chat on a relay without set1).
inline std::vector<std::string> toBlock( const std::vector<std::string> &localHandles, const std::vector<std::string> &serverBlocks )
{
	std::vector<std::string> out;
	for (size_t i = 0; i < localHandles.size(); ++i)
	{
		const std::string &h = localHandles[i];
		if (isHandle( h ) && std::find( serverBlocks.begin(), serverBlocks.end(), h ) == serverBlocks.end()
			&& std::find( out.begin(), out.end(), h ) == out.end())
			out.push_back( h );
	}
	return out;
}

/// What became of one answer, for the player: the intent it settles DONE or REFUSED (full, self, bad), RETRY_LATER ('slow', or 'auth' -
/// the same op after a pause; the sync gives the intents up after several 'auth' in a row), UNSURE ('lost': the relay may or may not have taken it - ask, and send it again; it is idempotent),
/// LOST (lost LOST_MAX times running: given up), or NOTHING (no intent of the player's was settled by it). A settings or block
/// op LOST that no intent carries any more (superseded, or a migrated b+) is UNSURE too: what the relay holds for that key is
/// not known, so the sync asks and the snapshot decides what goes out (c2 P1).
/// RETRY_LATER, not AGAIN: the digested udp.h spells UDP::AGAIN, and simid-closure matches constants by spelling.
enum Outcome { NOTHING, DONE, REFUSED, RETRY_LATER, UNSURE, LOST };

/// What the Settings tab shows: the relay's confirmed state, and the player's INTENTS it has not confirmed yet - the settings
/// asked for (`pending`, "" when none) and, per handle, the block wanted (`want`). Only the answer to the op that carries an
/// intent, or a snapshot that already shows it, settles it; an answer to an older op only updates what the relay holds, and
/// the intent is sent next (wantedOps). Review c1: superseded ops, ambiguous loss, and success said before the relay said it.
struct Model
{
	bool have;							///< a whole GXSETS answer arrived this admission
	std::string settings;				///< confirmed by the relay
	std::vector<std::string> blocks;	///< confirmed, in the relay's order
	std::string pending;
	std::map<std::string, bool> want;
	std::map<std::string, int> losses;	///< opKey -> 'lost' answers running

	Model() { reset(); }
	void reset()
	{
		have = false;
		settings = DEFAULT_SETTINGS;
		blocks.clear();
		pending.clear();
		want.clear();
		losses.clear();
	}
	bool blocked( const std::string &h ) const
	{
		return std::find( blocks.begin(), blocks.end(), h ) != blocks.end();
	}
	/// The settings a click cycles from and the rows show as asked: the pending change, else the confirmed one.
	std::string shown() const
	{
		return pending.empty() ? settings : pending;
	}
	void wantSettings( const std::string &s )
	{
		pending = s;
		losses.erase( "s" );
	}
	void wantBlock( const std::string &h, bool on )
	{
		want[h] = on;
		losses.erase( "b " + h );
	}
	/// The ops that move the relay to the intents: one per key, only where it differs from what the relay confirmed.
	std::vector<std::string> wantedOps() const
	{
		std::vector<std::string> out;
		if (!pending.empty() && pending != settings)
			out.push_back( "s " + pending );
		for (std::map<std::string, bool>::const_iterator it = want.begin(); it != want.end(); ++it)
			if (it->second != blocked( it->first ))
				out.push_back( std::string( it->second ? "b+ " : "b- " ) + it->first );
		return out;
	}
	/// A whole answer: the relay's state now. Returns the block intents it settles (handle, blocked), for the player to be told.
	std::vector<std::pair<std::string, bool> > snapshot( const std::string &s, const std::vector<std::string> &b )
	{
		have = true;
		settings = s;
		blocks = b;
		if (pending == settings)
		{
			pending.clear();
			losses.erase( "s" );
		}
		std::vector<std::pair<std::string, bool> > settled;
		for (std::map<std::string, bool>::iterator it = want.begin(); it != want.end(); )
		{
			if (it->second == blocked( it->first ))
			{
				settled.push_back( *it );
				losses.erase( "b " + it->first );
				want.erase( it++ );
			}
			else
				++it;
		}
		return settled;
	}
	/// The relay's answer to one op.
	Outcome answer( const std::string &op, const std::string &code )
	{
		const bool ok = code == "ok";
		const std::string key = opKey( op );
		bool on = false;
		std::string h;
		bool intent = false;
		if (key == "s")
		{
			const std::string s = op.substr( 2 );
			if (ok && valid( s.c_str() ))
				settings = s;
			intent = !pending.empty() && s == pending;
		}
		else if (key.compare( 0, 2, "b " ) == 0)
		{
			h = op.substr( 3 );
			on = op[1] == '+';
			if (ok && on && !blocked( h ))
				blocks.push_back( h );
			if (ok && !on && blocked( h ))
				blocks.erase( std::find( blocks.begin(), blocks.end(), h ) );
			std::map<std::string, bool>::const_iterator it = want.find( h );
			intent = it != want.end() && it->second == on;
		}
		if (!intent)
			return code == "lost" && (key == "s" || key.compare( 0, 2, "b " ) == 0) ? UNSURE : NOTHING;
		Outcome out = REFUSED;
		if (ok)
			out = DONE;
		else if (code == "slow" || code == "auth")
			return RETRY_LATER;		// auth: a sign-in on its way, as a rule - the sync pauses, and decides when it is final
		else if (code == "lost" && ++losses[key] < LOST_MAX)
			return UNSURE;
		else if (code == "lost")
			out = LOST;
		losses.erase( key );
		if (key == "s")
			pending.clear();
		else
			want.erase( h );
		return out;
	}
};

/// 'auth' answers in a row, counted by PAUSE (c3 P1): the first starts a pause of `pauseMs`; every 'auth' inside it - ops
/// already on their way - is that pause; one after it is the next. `maxPauses` in a row is FINAL (a login the relay never takes).
/// Only an answer the relay gave to a signed-in account ends the run - not 'lost', which the relay never said.
struct AuthRun
{
	enum { NONE, PAUSE, FINAL };
	int pauses;
	unsigned until;		///< the current pause ends (ms, wrap-safe)
	bool armed;			///< a pause has begun

	AuthRun() : pauses( 0 ), until( 0 ), armed( false ) {}
	int answer( const std::string &code, unsigned now, unsigned pauseMs, int maxPauses )
	{
		if (code != "auth")
		{
			if (code != "lost")
				reset();			// the run AND its pause end (c4 P2)
			return NONE;
		}
		if (armed && (int)(now - until) < 0)
			return PAUSE;
		if (++pauses >= maxPauses)
			return FINAL;
		armed = true;
		until = now + pauseMs;
		return PAUSE;
	}
	void reset() { pauses = 0; armed = false; }
};
/// What holds the sync back: the relay's 'slow' back-off and an 'auth' pause are two deadlines. Each runs to its own end; the sync
/// waits for the LATER live one, so ending an auth run never ends a back-off still running (s6 P2).
struct SyncHold
{
	unsigned slowUntil, authUntil;
	bool slowSet, authSet;

	SyncHold() : slowUntil( 0 ), authUntil( 0 ), slowSet( false ), authSet( false ) {}
	static bool live( unsigned at, unsigned now ) { return (int)(at - now) > 0; }	// wrap-safe
	void slow( unsigned now, unsigned ms ) { slowUntil = now + ms; slowSet = true; }
	void authPause( unsigned until ) { authUntil = until; authSet = true; }
	void authEnd() { authSet = false; }
	void reset() { slowSet = authSet = false; }
	bool authLive() const { return authSet; }
	/// When the sync may go on: the later live deadline, or `now` when neither is.
	unsigned until( unsigned now ) const
	{
		const bool s = slowSet && live( slowUntil, now ), a = authSet && live( authUntil, now );
		if (s && a)
			return (int)(authUntil - slowUntil) > 0 ? authUntil : slowUntil;
		return s ? slowUntil : a ? authUntil : now;
	}
};
}

/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////////////////////////////////
// FILE: WOLBuddyOverlay.cpp
// Author: Chris Huybregts, November 2001
// Description: Lan Lobby Menu
///////////////////////////////////////////////////////////////////////////////////////

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine
// GeneralsX: wcslcpy is a BSD/macOS libc function with no glibc
// equivalent, so this compiles on macOS and fails on Linux. WWLib/stringex.h provides a portable
// inline fallback guarded by HAVE_WCSLCPY - the same one LANAPI.cpp already relies on.
#include "WWLib/stringex.h"

#include "Common/AudioEventRTS.h"
#include "Common/PlayerList.h"
#include "Common/Player.h"
#include "GameClient/GameText.h"
#include "GameClient/WindowLayout.h"
#include "GameClient/Gadget.h"
#include "GameClient/Shell.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/GadgetListBox.h"
#include "GameClient/GadgetPushButton.h"
#include "GameClient/GadgetStaticText.h"
#include "GameClient/GadgetTextEntry.h"
#include "GameClient/GadgetRadioButton.h"
#include "GameClient/Display.h"
#include "GameNetwork/GameSpyOverlay.h"
#include "GameNetwork/GameSpy/PeerDefs.h"
#include "GameNetwork/GameSpy/BuddyDefs.h"
#include "GameNetwork/GameSpy/BuddyThread.h"
#include "GameNetwork/GameSpy/LobbyUtils.h"
#include "GameNetwork/GameSpy/PersistentStorageDefs.h"
#include "GameNetwork/GameSpy/PersistentStorageThread.h"
#include "GameNetwork/GameSpy/ThreadUtils.h"
#include "GameClient/GUICallbacks.h"	// GeneralsX: GXBuddyOverlayClose
#include "GameClient/GXPlayerIdentity.h"	// GeneralsX: the local store
#include "GameClient/GXBuddyRCData.h"	// GeneralsX: gx RC payload
#include "GameClient/GXFriendsPanel.h"	// GeneralsX: the Communicator panel's spot, open state and friend status
#include "Common/GlobalData.h"			// GeneralsX: getPath_UserData, for GXHud.ini
#include "GameClient/GXLobbyPresence.h"	// GeneralsX: the relay's friend settings and blocks (GXSET)
#include "GameClient/GXFriendsSettings.h"	// GeneralsX: ...and their pure rules
#include <algorithm>
#include <ctime>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

// PRIVATE DATA ///////////////////////////////////////////////////////////////////////////////////


// window ids ------------------------------------------------------------------------------
static NameKeyType parentID = NAMEKEY_INVALID;
static NameKeyType buttonHideID = NAMEKEY_INVALID;
static NameKeyType buttonAddBuddyID = NAMEKEY_INVALID;
static NameKeyType buttonDeleteBuddyID = NAMEKEY_INVALID;
static NameKeyType textEntryID = NAMEKEY_INVALID;
static NameKeyType listboxBuddyID = NAMEKEY_INVALID;
static NameKeyType listboxChatID = NAMEKEY_INVALID;
static NameKeyType buttonAcceptBuddyID = NAMEKEY_INVALID;
static NameKeyType buttonDenyBuddyID = NAMEKEY_INVALID;
static NameKeyType radioButtonBuddiesID = NAMEKEY_INVALID;
static NameKeyType radioButtonIgnoreID = NAMEKEY_INVALID;
static NameKeyType parentBuddiesID = NAMEKEY_INVALID;
static NameKeyType parentIgnoreID = NAMEKEY_INVALID;
static NameKeyType listboxIgnoreID = NAMEKEY_INVALID;
static NameKeyType buttonNotificationID = NAMEKEY_INVALID;


// Window Pointers ------------------------------------------------------------------------
static GameWindow *parent = nullptr;
static GameWindow *buttonHide = nullptr;
static GameWindow *buttonAddBuddy = nullptr;
static GameWindow *buttonDeleteBuddy = nullptr;
static GameWindow *textEntry = nullptr;
static GameWindow *listboxBuddy = nullptr;
static GameWindow *listboxChat = nullptr;
static GameWindow *buttonAcceptBuddy = nullptr;
static GameWindow *buttonDenyBuddy = nullptr;
static GameWindow *radioButtonBuddies = nullptr;
static GameWindow *radioButtonIgnore = nullptr;
static GameWindow *parentBuddies = nullptr;
static GameWindow *parentIgnore = nullptr;
static GameWindow *listboxIgnore = nullptr;

static Bool isOverlayActive = false;
void insertChat( BuddyMessage msg );

// gx mode: this screen is re-pointed at the local friends store. On the relay path there is no GameSpy
// behind these controls, so GameSpy-coupled bodies early-out on this flag.
// Last list state rendered: the 1 Hz tick rebuilds only on change (GadgetListBoxReset clears selection and scroll);
// cleared when gx mode turns on, since reopening recreates an empty listbox.
static AsciiString s_gxListFingerprint;
static AsciiString s_gxIgnoreFingerprint;

static Bool s_gxMode = FALSE;
void GXBuddyOverlaySetGxMode( Bool on )
{
	s_gxMode = (on ? TRUE : FALSE);
	if (s_gxMode)
	{
		// A fresh open recreates empty listboxes, which must be drawn whatever the store says.
		// A sentinel, not an empty string: an empty ignore store hashes to "" too, and clearing
		// to "" would make the first refresh a no-op and leave the tab blank instead of saying
		// "Nobody ignored".
		s_gxListFingerprint = "!fresh";
		s_gxIgnoreFingerprint = "!fresh";
	}
}

// GeneralsX: THE COMMUNICATOR PANEL'S SPOT AND OPEN STATE, in <userdata>/GXHud.ini
// (GXFriendsPanel.h says why there, and how a spot stays on screen at any resolution). Read once a session; a file that
// exists and cannot be read is never written over this session. Every save merges only these keys into the file as it
// is then, so the HUD's and the launcher's lines are kept.
static GXFriendsPanel::Prefs s_gxPanel;
static Bool s_gxPanelRead = FALSE;
static Bool s_gxPanelUnreadable = FALSE;

static AsciiString gxPanelPath()
{
	AsciiString path = TheGlobalData ? TheGlobalData->getPath_UserData() : AsciiString::TheEmptyString;
	path.concat( "GXHud.ini" );
	return path;
}

static void gxPanelLoad()
{
	if (s_gxPanelRead)
		return;
	s_gxPanelRead = TRUE;
	bool unreadable = false;
	std::string why;
	s_gxPanel = GXFriendsPanel::loadPrefs( gxPanelPath().str(), &unreadable, &why );
	s_gxPanelUnreadable = unreadable ? TRUE : FALSE;
	if (unreadable)
		fprintf( stderr, "[GXFRIENDS] %s\n", why.c_str() );
}

static void gxPanelSave()
{
	if (s_gxPanelUnreadable)
		return;
	std::string why;
	if (!GXFriendsPanel::savePrefs( gxPanelPath().str(), s_gxPanel, &why ))
		fprintf( stderr, "[GXFRIENDS] %s\n", why.c_str() );
}

Bool GXBuddyOverlaySavedOpen( void )
{
	gxPanelLoad();
	return s_gxPanel.open ? TRUE : FALSE;
}

void GXBuddyOverlaySaveOpen( Bool open )
{
	gxPanelLoad();
	if ((s_gxPanel.open ? TRUE : FALSE) == (open ? TRUE : FALSE))
		return;
	s_gxPanel.open = (open != FALSE);
	gxPanelSave();
}

/// Where the player left it, on this screen: the same share of the free space, so it is on screen at any resolution.
static void gxPanelPlace( GameWindow *panel )
{
	gxPanelLoad();
	if (!s_gxPanel.placed || panel == nullptr || TheDisplay == nullptr)
		return;
	Int w = 0, h = 0;
	panel->winGetSize( &w, &h );
	panel->winSetPosition( GXFriendsPanel::placeFromShare( s_gxPanel.x, (Int)TheDisplay->getWidth(), w ),
		GXFriendsPanel::placeFromShare( s_gxPanel.y, (Int)TheDisplay->getHeight(), h ) );
}

/// A drag ended: remember the spot as shares of this screen's free space.
static void gxPanelRememberSpot( GameWindow *panel )
{
	if (panel == nullptr || TheDisplay == nullptr)
		return;
	gxPanelLoad();
	Int x = 0, y = 0, w = 0, h = 0;
	panel->winGetPosition( &x, &y );
	panel->winGetSize( &w, &h );
	s_gxPanel.x = GXFriendsPanel::shareFromPlace( x, (Int)TheDisplay->getWidth(), w );
	s_gxPanel.y = GXFriendsPanel::shareFromPlace( y, (Int)TheDisplay->getHeight(), h );
	s_gxPanel.placed = true;
	gxPanelSave();
}

// The drag: the parent is DRAGABLE in the retail layout, but the window manager moves only a window that took the
// press (GameWindowManager.cpp: m_grabWindow), and this layout's input callback never took one - so the Communicator
// never moved. It takes a press on its TITLE BAR now (above the tabs; the title text passes mouse input up), and the
// window manager does the rest: it follows the mouse while the button is held, keeps the panel whole on screen, and
// sends the release here, where the spot is saved.
static ICoord2D s_gxDragFrom = { 0, 0 };
static Bool s_gxDragging = FALSE;		///< a press on the title bar is held (not a position: a clamped spot can be negative)

//-------------------------------------------------------------------------------------------------
// GeneralsX: FRIEND SETTINGS AND BLOCKS KEPT BY THE RELAY - the sync (GUICallbacks.h GXFriendsSyncPump).
// The wire is GXLobbyPresence's (sendSetting), the rules GXFriendsSettings.h's. Everything here belongs to one admission of one
// signed-in account to a set1 relay: the presence socket moves getSettingsEpoch whenever that ends, and the sync starts over.
//
// The player's changes are INTENTS in the model (the settings asked for, each handle's wanted block); the op that carries one
// is derived from it (Model::wantedOps) and only one op per key is ever in flight (opKey), so a later click never overtakes an
// earlier op on the wire (c1 P1). An intent is settled only by its own op's answer or by a snapshot that shows it, and
// only then is the player told (GXRelayBlockSettled); 'lost' asks the relay again and resends (the ops are idempotent), three
// times; a 'lost' op no intent carries any more asks too (c2 P1). The rest - the ask, the friends list's pages, the local
// ignores moved across - go out of `work` in order. One op a frame; 'slow' (12 then one per 1.5 s per account) pauses everything
// for GX_SYNC_SLOW_MS; 'auth' for GX_SYNC_AUTH_MS (a sign-in on its way: a lost GXIDN goes again with the next keepalive), and
// GX_SYNC_AUTHS of them in a row stop it all (c2 P1).
//-------------------------------------------------------------------------------------------------
namespace
{
	const UnsignedInt GX_SYNC_SLOW_MS    = 1600;		///< relay.js SET_REFILL_MS, and a little
	const UnsignedInt GX_SYNC_ASK_MS     = 5000;		///< an ok to '?' whose pages never came is asked again after this
	const Int         GX_SYNC_ASKS       = 5;			///< ...this many times, then the tab says the relay did not answer
	const UnsignedInt GX_SYNC_FRIENDS_MS = 1000;		///< how often the friends list is compared with what was uploaded
	const UnsignedInt GX_SYNC_AUTH_MS    = 6000;		///< after an 'auth': one keepalive (GXLobbyPresence GX_KEEPALIVE_MS 5 s) and a little
	const Int         GX_SYNC_AUTHS      = 3;			///< 'auth' pauses this many times in a row: the relay never takes this login
	const Int         GX_SYNC_MIGRATIONS = 3;			///< the local blocks are moved across at most this many times an admission

	struct FriendsSync
	{
		Bool active = FALSE;				///< admitted to a set1 relay, signed in
		UnsignedInt epoch = 0;				///< GXLobbyPresence::getSettingsEpoch this state belongs to
		GXFriendsSettings::Model model;
		UnsignedInt seenGen = 0;			///< the presence socket's published answer last taken
		std::deque<std::string> work;		///< the ask, f pages, migrated b+: in order
		std::set<std::string> out;			///< opKey of every op handed to the socket and not answered yet
		GXFriendsSettings::SyncHold hold;	///< the 'slow' back-off and the 'auth' pause, apart (s6 P2)
		Bool askOut = FALSE;
		Bool askAgain = FALSE;				///< an intent's op was lost: what the relay holds is not known - ask
		Int asks = 0;						///< asks since the last answer
		UnsignedInt askDue = 0;
		Bool refused = FALSE;				///< 'auth' GX_SYNC_AUTHS times in a row: the relay never takes this login - nothing more
		GXFriendsSettings::AuthRun auth;	///< 'auth' pauses in a row (one pause however many answers say it)
		UnsignedInt identityGen = 0;		///< GXLobbyPresence::getIdentityGeneration when the sync began
		Int migrations = 0;
		Bool migrated = FALSE;
		Bool uploaded = FALSE;
		std::vector<std::string> uploadedList;
		Int friendsOut = 0;					///< f pages queued or unanswered
		Bool friendsStop = FALSE;			///< the relay refused the list ('full', 'bad'): not again this admission
		Bool friendsOldRetried = FALSE;		///< this list went again once past another device's newer version ('old')
		UnsignedInt friendsCheckMs = 0;
	};
	FriendsSync s_sync;
	std::map<std::string, std::string> s_blockNick;		///< this session: the name a handle was blocked under
	unsigned long long s_friendsVer = 0;				///< the last f version sent (nextVersion: it must keep growing)

	Bool gxSyncDue( UnsignedInt now, UnsignedInt at )
	{
		return (Int)(now - at) >= 0;
	}
}

/// The best name known for an account by its handle - the relay-wide list's first (it is who holds that handle NOW), then a
/// friend's, then the one it was blocked under this session; "" when none. Never anything of an id: an id is a credential.
static AsciiString gxBlockedNick( const std::string &h )
{
	if (!GXFriendsSettings::isHandle(h))
		return AsciiString::TheEmptyString;
	GXLobbyPresence *p = TheGXLobbyPresence;
	if (p != NULL && p->isAdmitted() && p->hasPresenceList())
	{
		for (Int i = 0; i < p->getPresenceCount(); ++i)
		{
			if (h == p->getPresenceHandle(i) && p->getPresenceNick(i)[0] != '\0')
				return AsciiString(p->getPresenceNick(i));
		}
	}
	const char *id = GXPlayerIdentity::getIdOfHandle(h.c_str());
	const char *nick = (id != NULL && id[0] != '\0') ? GXPlayerIdentity::getFriendNickById(id) : "";
	if (nick != NULL && nick[0] != '\0')
		return AsciiString(nick);
	std::map<std::string, std::string>::const_iterator it = s_blockNick.find(h);
	return (it != s_blockNick.end()) ? AsciiString(it->second.c_str()) : AsciiString::TheEmptyString;
}

/// The name a blocked row or note shows: gxBlockedNick, else "Player " and the HANDLE's first six characters, else (no handle
/// at all) "Blocked player" - never an id fragment (the Mini run showed one).
static UnicodeString gxBlockedName( const std::string &h )
{
	const AsciiString nick = gxBlockedNick(h);
	UnicodeString name;
	if (!nick.isEmpty())
		name.translate(nick);
	else if (GXFriendsSettings::isHandle(h))
		name.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBlockedPlayer", L"Player %hs").str(), h.substr(0, 6).c_str());
	else
		name = TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBlockedNoName", L"Blocked player");
	return name;
}

/// Tell the player how a Block or Unblock ended on the relay - only now, from its answer (c1 P1).
static void gxSyncSettled( const std::string &h, Bool on, Int outcome, const std::string &code )
{
	if (outcome == GXFriendsSettings::DONE || outcome == GXFriendsSettings::REFUSED || outcome == GXFriendsSettings::LOST)
		GXRelayBlockSettled(gxBlockedName(h), on, outcome, outcome == GXFriendsSettings::LOST ? "lost" : code.c_str());
}

static void gxSyncAnswer( const std::string &op, const std::string &code, UnsignedInt arg, UnsignedInt now )
{
	s_sync.out.erase(GXFriendsSettings::opKey(op));
	const Bool slow = code == "slow";
	// 'auth': the relay does not have this account signed in - as a rule a sign-in on its way, so a pause and the same again;
	// only GX_SYNC_AUTHS PAUSES in a row are final (below). Every answer that says it inside one pause is that pause - ops already
	// on their way when it began (c3 P1) - and only an answer given to a signed-in account (not 'lost', which the relay
	// never said) ends the run.
	const Bool authPause = s_sync.auth.answer(code, now, GX_SYNC_AUTH_MS, GX_SYNC_AUTHS) == GXFriendsSettings::AuthRun::PAUSE;
	// Two deadlines, each to its own end: the sync waits for the later live one (SyncHold), so the 'ok' that ends an auth run
	// never ends a 'slow' back-off still running, and an 'auth' never shortens one (s6 P2).
	if (slow)
		s_sync.hold.slow(now, GX_SYNC_SLOW_MS);
	if (authPause)
		s_sync.hold.authPause(s_sync.auth.until);
	else if (s_sync.hold.authLive() && code != "auth" && code != "lost")
		s_sync.hold.authEnd();				// the run ended (AuthRun::reset): so does its pause (s5 P2)
	const GXFriendsSettings::Outcome outcome = s_sync.model.answer(op, code);
	if (op == "?")
	{
		s_sync.askOut = FALSE;
		if (slow || authPause)
			s_sync.askDue = s_sync.hold.until(now);
		else if (code == "lost")
			s_sync.askDue = now;
	}
	else if (op[0] == 'f')
	{
		if (slow)
			s_sync.work.push_front(op);			// the same page: the relay is still building that version
		else if (--s_sync.friendsOut < 0)
			s_sync.friendsOut = 0;
		if (code == "lost" || authPause)
			s_sync.uploaded = FALSE;			// all of it again, as a newer version
		else if (code == "old")
		{
			// Another device of this account sent a version at or past ours (the same second, a clock ahead, or one still
			// arriving): ours went nowhere. Once, all of it again past the relay's (c2 P2); after that theirs stands.
			if ((unsigned long long)arg > s_friendsVer)
				s_friendsVer = arg;
			if (!s_sync.friendsOldRetried)
			{
				s_sync.friendsOldRetried = TRUE;
				s_sync.uploaded = FALSE;
			}
		}
		else if (!slow && code != "ok" && code != "auth")
			s_sync.friendsStop = TRUE;
	}
	else if (outcome == GXFriendsSettings::NOTHING && (slow || authPause) && op.compare(0, 3, "b+ ") == 0
		&& s_sync.model.want.find(op.substr(3)) == s_sync.model.want.end())
	{
		s_sync.work.push_front(op);				// a migrated b+ (no intent): the same op again
	}
	if (outcome == GXFriendsSettings::UNSURE)
		s_sync.askAgain = TRUE;
	// A migrated b+ (no intent) lost: the relay may not have it - the local blocks are moved across again, the ones the relay
	// does not list, GX_SYNC_MIGRATIONS times an admission (c3 P1; b+ is idempotent).
	if (outcome == GXFriendsSettings::UNSURE && op.compare(0, 3, "b+ ") == 0 && s_sync.model.want.count(op.substr(3)) == 0
		&& s_sync.migrations < GX_SYNC_MIGRATIONS)
		s_sync.migrated = FALSE;
	if (op.compare(0, 3, "b+ ") == 0 || op.compare(0, 3, "b- ") == 0)
		gxSyncSettled(op.substr(3), op[1] == '+', outcome, code);
	if (code == "auth" && !authPause)
	{
		// GX_SYNC_AUTHS in a row: signed in here, never to the relay (a bot login, by design) - every intent ends now, and
		// nothing more is asked this admission.
		s_sync.refused = TRUE;
		for (std::map<std::string, bool>::const_iterator it = s_sync.model.want.begin(); it != s_sync.model.want.end(); ++it)
			gxSyncSettled(it->first, it->second, GXFriendsSettings::REFUSED, code);
		s_sync.model.want.clear();
		s_sync.model.pending.clear();
		s_sync.work.clear();
	}
}

void GXFriendsSyncPump( void )
{
	GXLobbyPresence *p = TheGXLobbyPresence;
	const Bool live = p != NULL && p->isAdmitted() && p->relaySaidSet1() && GXPlayerIdentity::hasVerifiedIdentity();
	if (!live)
	{
		if (s_sync.active)
			s_sync = FriendsSync();
		return;
	}
	const UnsignedInt now = timeGetTime();
	// A new membership or account starts over - and so does a sync that gave up on 'auth', once the sign-in itself changes (a
	// renewed login of the same account: c3 P2).
	if (!s_sync.active || p->getSettingsEpoch() != s_sync.epoch || (s_sync.refused && p->getIdentityGeneration() != s_sync.identityGen))
	{
		// A restart for a renewed sign-in alone keeps the admission's migration count: its bound is per admission (c4 P2).
		const Int migrations = (s_sync.active && p->getSettingsEpoch() == s_sync.epoch) ? s_sync.migrations : 0;
		s_sync = FriendsSync();
		s_sync.migrations = migrations;
		s_sync.active = TRUE;
		s_sync.epoch = p->getSettingsEpoch();
		s_sync.identityGen = p->getIdentityGeneration();
		// Deadlines from now, never 0: the wrap-safe test reads 0 as the future once the clock is past 2^31 ms (~25 days).
		s_sync.askDue = s_sync.friendsCheckMs = now;
	}

	char op[GXLobbyPresence::GX_SET_OP_MAX], code[GXLobbyPresence::GX_SOC_CODE_MAX];
	UnsignedInt arg = 0;
	while (p->takeSettingResult(op, code, &arg))
		gxSyncAnswer(op, code, arg, now);
	if (s_sync.refused)
		return;
	if (p->hasSettings() && p->getSettingsGeneration() != s_sync.seenGen)
	{
		s_sync.seenGen = p->getSettingsGeneration();
		std::vector<std::string> blocks;
		for (Int i = 0; i < p->getBlockCount(); ++i)
			blocks.push_back(p->getBlock(i));
		const std::vector<std::pair<std::string, bool> > settled = s_sync.model.snapshot(p->getSettings(), blocks);
		for (size_t i = 0; i < settled.size(); ++i)
			gxSyncSettled(settled[i].first, settled[i].second, GXFriendsSettings::DONE, "ok");
		s_sync.asks = 0;
		s_sync.auth.reset();				// a whole answer: the relay has this account signed in
		s_sync.hold.authEnd();				// ...and the 'auth' pause ends with the run (a 'slow' back-off does not)
	}

	// Ask: once an admission, again when its pages never came, and after a lost op (what the relay holds is then not known).
	if ((!s_sync.model.have || s_sync.askAgain) && !s_sync.askOut && s_sync.asks < GX_SYNC_ASKS && gxSyncDue(now, s_sync.askDue))
	{
		s_sync.work.push_front("?");
		s_sync.askOut = TRUE;
		s_sync.askAgain = FALSE;
		++s_sync.asks;
		s_sync.askDue = now + GX_SYNC_ASK_MS;
	}
	if (s_sync.model.have)
	{
		// MIGRATE, once an admission: the local ignores with a handle that the relay does not list (GXFriendsSettings::toBlock).
		if (!s_sync.migrated && s_sync.migrations < GX_SYNC_MIGRATIONS)
		{
			s_sync.migrated = TRUE;
			++s_sync.migrations;
			std::vector<std::string> local;
			for (Int i = 0; i < GXPlayerIdentity::getIgnoreCount(); ++i)
				local.push_back(GXPlayerIdentity::getHandleOfId(GXPlayerIdentity::getIgnoreId(i)));
			const std::vector<std::string> add = GXFriendsSettings::toBlock(local, s_sync.model.blocks);
			for (size_t i = 0; i < add.size(); ++i)
				s_sync.work.push_back("b+ " + add[i]);
		}
		// The friends list's handles (the relay's "friends only"), once an admission and whenever they change, each upload with
		// a version past every earlier one of this account's (GXFriendsSettings::nextVersion).
		if (!s_sync.friendsStop && s_sync.friendsOut == 0 && gxSyncDue(now, s_sync.friendsCheckMs))
		{
			s_sync.friendsCheckMs = now + GX_SYNC_FRIENDS_MS;
			std::vector<std::string> handles;
			for (Int i = 0; i < GXPlayerIdentity::getFriendCount(); ++i)
				handles.push_back(GXPlayerIdentity::getHandleOfId(GXPlayerIdentity::getFriendId(i)));
			const std::vector<std::string> list = GXFriendsSettings::canonical(handles);
			if (!s_sync.uploaded || list != s_sync.uploadedList)
			{
				if (list != s_sync.uploadedList)
					s_sync.friendsOldRetried = FALSE;		// a list of its own: it may go past another device's once again
				s_friendsVer = GXFriendsSettings::nextVersion(s_friendsVer, (unsigned long long)time(NULL));
				const std::vector<std::string> pages = GXFriendsSettings::friendPages(list, s_friendsVer);
				for (size_t i = 0; i < pages.size(); ++i)
					s_sync.work.push_back(pages[i]);
				s_sync.friendsOut = (Int)pages.size();
				s_sync.uploaded = TRUE;
				s_sync.uploadedList = list;
			}
		}
	}

	// One op this frame: the player's intents first, then `work` in order; never a second op for a key already out.
	if (!gxSyncDue(now, s_sync.hold.until(now)))
		return;
	std::string next;
	Bool fromWork = FALSE;
	const std::vector<std::string> wanted = s_sync.model.wantedOps();
	for (size_t i = 0; i < wanted.size() && next.empty(); ++i)
	{
		if (s_sync.out.count(GXFriendsSettings::opKey(wanted[i])) == 0)
			next = wanted[i];
	}
	while (next.empty() && !s_sync.work.empty())
	{
		const std::string &w = s_sync.work.front();
		// A migrated b+ for a handle the player has an intent about is the intent's business; an op the socket would never
		// take is dropped rather than left to block the queue.
		if (!GXFriendsSettings::opOk(w.c_str()) || (w.compare(0, 3, "b+ ") == 0 && s_sync.model.want.count(w.substr(3)) != 0))
		{
			s_sync.work.pop_front();
			continue;
		}
		if (s_sync.out.count(GXFriendsSettings::opKey(w)) != 0)
			break;
		next = w;
		fromWork = TRUE;
	}
	if (!next.empty() && p->sendSetting(next.c_str()))
	{
		s_sync.out.insert(GXFriendsSettings::opKey(next));
		if (fromWork)
			s_sync.work.pop_front();
	}
}

Bool GXFriendsSyncBlock( const char *handle, Bool on, const char *nick )
{
	if (handle == NULL || !GXFriendsSettings::isHandle(handle))
		return FALSE;
	if (on && nick != NULL && nick[0] != '\0')
		s_blockNick[handle] = nick;
	// Not live: the local ignore is all there is. A durable one goes across with the next admission's migration.
	if (!s_sync.active || s_sync.refused)
		return FALSE;
	s_sync.model.wantBlock(handle, on != FALSE);
	return TRUE;
}

Bool GXFriendsSyncIsBlocked( const char *handle )
{
	return s_sync.active && handle != NULL && s_sync.model.blocked(handle);
}

/// A click on setting row `pos`: the next value from what the row shows, wanted of the relay. The row says "..." until the
/// relay answers (GXFriendsSettings::Model::pending). FALSE: nothing to change it on (not live).
static Bool gxFriendsSyncClick( Int pos )
{
	if (!s_sync.active || s_sync.refused || !s_sync.model.have || pos < 0 || pos >= GXFriendsSettings::POSITIONS)
		return FALSE;
	s_sync.model.wantSettings(GXFriendsSettings::cycled(s_sync.model.shown(), pos));
	return TRUE;
}

/// The Settings tab's two columns, label | value: retail's Ignore list is 50/50, too narrow for "Whispers while I'm in a game"
/// (it wrapped at 1920x1080). Widened in code as WOLLobbyMenu.cpp relayFixPlayerListColumns widens the player list: the
/// percentages live in ListboxData and become pixels by one formula, so no layout changes.
static void gxFixSettingsColumns( GameWindow *listbox )
{
	ListboxData *list = (listbox != nullptr) ? (ListboxData *)listbox->winGetUserData() : nullptr;
	if (list == nullptr || list->columnWidth == nullptr || list->columnWidthPercentage == nullptr || list->columns != 2)
		return;			// a modded layout keeps whatever its author intended
	list->columnWidthPercentage[0] = 64;
	list->columnWidthPercentage[1] = 36;
	Int totalWidth, height;
	listbox->winGetSize(&totalWidth, &height);
	if (list->slider)
	{
		ICoord2D sliderSize;
		list->slider->winGetSize(&sliderSize.x, &sliderSize.y);
		totalWidth -= sliderSize.x;
	}
	for (Int i = 0; i < 2; ++i)
		list->columnWidth[i] = list->columnWidthPercentage[i] * totalWidth / 100;
}

/// What the Settings tab can show: signed out (or the relay says so - 'auth'), not in the online lobby (in a match the socket is
/// parked), a relay without set1, the relay's answer on its way, no answer after every ask, or live.
enum { GXSV_SIGNED_OUT, GXSV_AWAY, GXSV_OLD_RELAY, GXSV_LOADING, GXSV_NO_ANSWER, GXSV_LIVE };
static Int gxSettingsView( void )
{
	if (!GXPlayerIdentity::hasVerifiedIdentity() || (s_sync.active && s_sync.refused))
		return GXSV_SIGNED_OUT;
	if (TheGXLobbyPresence == NULL || !TheGXLobbyPresence->isAdmitted())
		return GXSV_AWAY;
	if (!TheGXLobbyPresence->relaySaidSet1())
		return GXSV_OLD_RELAY;
	if (s_sync.active && s_sync.model.have)
		return GXSV_LIVE;
	return (s_sync.active && !s_sync.askOut && s_sync.asks >= GX_SYNC_ASKS) ? GXSV_NO_ANSWER : GXSV_LOADING;
}

// gx row payloads. The listbox item-data carries INDEX+1 into these arrays - 0 means an info row
// with nothing behind it, so a click on "No friends yet" can never act on anything. The arrays
// are rewritten wholesale on every refresh and the ids are COPIED in: GXPlayerIdentity's returned
// pointers die on the next store mutation and row indices have no stability across refreshes -
// the LobbyFriendsPanel idiom, kept for the same reasons.
enum { GX_BUDDY_ROWS = 128 };
// The friend rows: as many as the store holds (friends-panel - 128 fixed rows hid the 129th friend on, while
// the section counts named them). Rebuilt with the list.
static std::vector<AsciiString> s_gxBuddyRowIds;
static Bool gxBuddyRow( Int idx )
{
	return idx > 0 && idx <= (Int)s_gxBuddyRowIds.size();
}
// A header row's item data: below every request row's -slot, one per section, so the list can find "the same row" again
// after a refill (the RC menu and the message pane refuse anything at or below -GX_RC_PEER_MAX).
enum { GX_BUDDY_HDR_BASE = -(GX_RC_PEER_MAX + 1) };
static char s_gxIgnoreRowId[GX_BUDDY_ROWS][GX_PLAYER_ID_LEN + 1];
// GeneralsX: The Settings tab (retail's Ignore tab) shares that listbox: a setting row's item data is
// -(position + 1), a row of the relay's block list GX_BLOCK_ROW_BASE + index into s_gxBlockRowHandle, a local ignore INDEX+1 as
// before, and 0 an info row.
enum { GX_BLOCK_ROW_BASE = 1000 };
static std::vector<std::string> s_gxBlockRowHandle;
static Bool gxIsSettingRow( Int d ) { return d <= -1 && d >= -GXFriendsSettings::POSITIONS; }
static Bool gxIsBlockRow( Int d ) { return d >= GX_BLOCK_ROW_BASE && d < GX_BLOCK_ROW_BASE + (Int)s_gxBlockRowHandle.size(); }
/// Blocked, as the menus say it: ignored here, or blocked by the relay for this account (WOLLobbyMenu.cpp relayPeerBlocked).
static Bool gxIdBlocked( const char *id )
{
	return GXPlayerIdentity::isIgnored(id) || GXFriendsSyncIsBlocked(GXPlayerIdentity::getHandleOfId(id));
}
// RightClick pointers ---------------------------------------------------------------------
static GameWindow *rcMenu = nullptr;
static WindowLayout *noticeLayout = nullptr;
static UnsignedInt noticeExpires = 0;
enum { NOTIFICATION_EXPIRES = 3000 };

void setUnignoreText( WindowLayout *layout, AsciiString nick, GPProfile id);
void refreshIgnoreList();
// GeneralsX: gx RC menu creation, shared by both listboxes and the
// lobby roster (through GXBuddyOpenRosterRCMenu).
static void gxOpenRCMenu( const char *layoutName, Int gxKind, const char *id, Int slot,
						  UnicodeString nickWide, Int mouseX, Int mouseY, RCItemType itemType,
						  Bool flipIgnoreLabel );
// The latched nick behind each pending-request row, keyed by SLOT; written at render, read by the
// right-click so the payload snapshot is the exact name the human saw - the P<n> spelling in the
// row is presentation, never identity.
static AsciiString s_gxPendingNick[GX_RC_PEER_MAX + 1];
static AsciiString s_gxPendingHandle[GX_RC_PEER_MAX + 1];		///< who the row was drawn for, when it is a remote peer
void showNotificationBox( AsciiString nick, UnicodeString message);
void deleteNotificationBox();
static Bool lastNotificationWasStatus = FALSE;
static Int numOnlineInNotification = 0;

class BuddyControls
{
public:
	BuddyControls();
	GameWindow *listboxChat;
	NameKeyType listboxChatID;

	GameWindow *listboxBuddies;
	NameKeyType listboxBuddiesID;

	GameWindow *textEntryEdit;
	NameKeyType textEntryEditID;
	Bool isInit;
};

static BuddyControls buddyControls;
BuddyControls::BuddyControls(	)
{
	listboxChat = nullptr;
	listboxChatID = NAMEKEY_INVALID;
	listboxBuddies = nullptr;
	listboxBuddiesID = NAMEKEY_INVALID;
	textEntryEdit = nullptr;
	textEntryEditID = NAMEKEY_INVALID;
	isInit = FALSE;
}
// At this point I don't give a damn about how good this way is.  I'm doing it anyway.
enum
{
	BUDDY_RESETALL_CRAP = -1,
	BUDDY_WINDOW_BUDDIES = 0,
	BUDDY_WINDOW_DIPLOMACY,
	BUDDY_WINDOW_WELCOME_SCREEN,
};

void InitBuddyControls(Int type)
{
	// GeneralsX: gx mode needs no TheGameSpyInfo: its list is the local store.
	// The relay lobby happens to own one, but the game room and a match - where F5 now opens this overlay
	// too - do not (WOLLobbyMenuShutdown tears it down), and requiring it left the list empty there.
	// Only the overlay's own controls; the in-game Diplomacy pane keeps the GameSpy rule.
	if(!TheGameSpyInfo && !(s_gxMode && type == BUDDY_WINDOW_BUDDIES))
	{
		buddyControls.textEntryEditID = NAMEKEY_INVALID;
		buddyControls.textEntryEdit = nullptr;
		buddyControls.listboxBuddiesID = NAMEKEY_INVALID;
		buddyControls.listboxChatID = NAMEKEY_INVALID;
		buddyControls.listboxBuddies = nullptr;
		buddyControls.listboxChat = nullptr;
		buddyControls.isInit = FALSE;
		return;
	}
	switch (type) {
	case BUDDY_RESETALL_CRAP:
		buddyControls.textEntryEditID = NAMEKEY_INVALID;
		buddyControls.textEntryEdit = nullptr;
		buddyControls.listboxBuddiesID = NAMEKEY_INVALID;
		buddyControls.listboxChatID = NAMEKEY_INVALID;
		buddyControls.listboxBuddies = nullptr;
		buddyControls.listboxChat = nullptr;
		buddyControls.isInit = FALSE;
	break;
	case BUDDY_WINDOW_BUDDIES:
		buddyControls.textEntryEditID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:TextEntryChat" );
		buddyControls.textEntryEdit = TheWindowManager->winGetWindowFromId(nullptr,  buddyControls.textEntryEditID);
		buddyControls.listboxBuddiesID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:ListboxBuddies" );
		buddyControls.listboxChatID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:ListboxBuddyChat" );
		buddyControls.listboxBuddies = TheWindowManager->winGetWindowFromId( nullptr,  buddyControls.listboxBuddiesID );
		buddyControls.listboxChat = TheWindowManager->winGetWindowFromId( nullptr,  buddyControls.listboxChatID);
		GadgetTextEntrySetText(buddyControls.textEntryEdit, UnicodeString::TheEmptyString);
		buddyControls.isInit = TRUE;
		break;
	case BUDDY_WINDOW_DIPLOMACY:
		buddyControls.textEntryEditID = TheNameKeyGenerator->nameToKey( "Diplomacy.wnd:TextEntryChat" );
		buddyControls.textEntryEdit = TheWindowManager->winGetWindowFromId(nullptr,  buddyControls.textEntryEditID);
		buddyControls.listboxBuddiesID = TheNameKeyGenerator->nameToKey( "Diplomacy.wnd:ListboxBuddies" );
		buddyControls.listboxChatID = TheNameKeyGenerator->nameToKey( "Diplomacy.wnd:ListboxBuddyChat" );
		buddyControls.listboxBuddies = TheWindowManager->winGetWindowFromId( nullptr,  buddyControls.listboxBuddiesID );
		buddyControls.listboxChat = TheWindowManager->winGetWindowFromId( nullptr,  buddyControls.listboxChatID);
		GadgetTextEntrySetText(buddyControls.textEntryEdit, UnicodeString::TheEmptyString);
		buddyControls.isInit = TRUE;
		break;
	case BUDDY_WINDOW_WELCOME_SCREEN:
		break;
	default:
		DEBUG_CRASH(("Well, you really shouldn't have gotten here, if you really care about GUI Bugs, search for this string, you you don't care, call chris (who probably doesn't care either"));
	}

}

WindowMsgHandledType BuddyControlSystem( GameWindow *window, UnsignedInt msg,
														 WindowMsgData mData1, WindowMsgData mData2)
{
	// GeneralsX: gx mode has no GameSpy profile - that is the point -
	// so the profile gate applies only to the GameSpy path. TheGameSpyInfo itself still exists on
	// the relay (SetUpGameSpyForRelayLobby creates it) and every gx body below is its own branch.
	// GeneralsX: ...and, since F5 opens the overlay outside the lobby, with no
	// TheGameSpyInfo at all in gx mode: every gx branch below reads the local store, never that object.
	if((!s_gxMode && (!TheGameSpyInfo || TheGameSpyInfo->getLocalProfileID() == 0)) || !buddyControls.isInit)
	{
		return MSG_IGNORED;
	}

	switch( msg )
	{
		case GLM_RIGHT_CLICKED:
			{
				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();

				if( controlID == buddyControls.listboxBuddiesID )
				{
					RightClickStruct *rc = (RightClickStruct *)mData2;
					WindowLayout *rcLayout;
					if(rc->pos < 0)
						break;

					// GeneralsX: gx: friend rows carry INDEX+1 into the
					// copied-id array, pending-request rows carry the NEGATED room slot, and 0 is
					// an info row that gets no menu.
					if (s_gxMode)
					{
						const Int idx = static_cast<Int>(reinterpret_cast<intptr_t>(
							GadgetListBoxGetItemData(control, rc->pos, 0)));
						if (idx == 0 || idx < -GX_RC_PEER_MAX || (idx > 0 && !gxBuddyRow(idx)))
							break;
						GadgetListBoxSetSelected(control, rc->pos);
						if (idx < 0)
						{
							// A pending-request row: BY_SLOT, snapshot = the latched nick the row
							// was rendered from (raw, possibly empty - P<n> is presentation).
							const Int slot = -idx;
							gxOpenRCMenu("Menus/RCBuddyRequestMenu.wnd", GXRCMenuData::BY_SLOT,
								NULL, slot, UnicodeString::TheEmptyString, rc->mouseX, rc->mouseY,
								ITEM_REQUEST, FALSE);
							// The payload nick must be the raw latch, not the rendered text.
							if (rcMenu != nullptr)
							{
								GXRCMenuData *pd = (GXRCMenuData *)rcMenu->winGetUserData();
								if (pd != nullptr && pd->m_id == (GPProfile)GX_RC_PROFILE_SENTINEL
										&& slot >= 1 && slot <= GX_RC_PEER_MAX)
								{
									pd->m_nick = s_gxPendingNick[slot];
									strlcpy(pd->m_gxHandle, s_gxPendingHandle[slot].str(), sizeof(pd->m_gxHandle));
								}
							}
							break;
						}
						gxOpenRCMenu("Menus/RCBuddiesMenu.wnd", GXRCMenuData::BY_ID,
							s_gxBuddyRowIds[idx - 1].str(), 0, GadgetListBoxGetText(control, rc->pos),
							rc->mouseX, rc->mouseY, ITEM_BUDDY, gxIdBlocked(s_gxBuddyRowIds[idx - 1].str()));
						break;
					}

					// GeneralsX: 64-bit safe pointer cast
					GPProfile profileID = static_cast<GPProfile>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(control, rc->pos, 0)));
					// GeneralsX: 64-bit safe pointer cast
					RCItemType itemType = static_cast<RCItemType>(static_cast<Int>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(control, rc->pos, 1))));
					UnicodeString nick = GadgetListBoxGetText(control, rc->pos);

					GadgetListBoxSetSelected(control, rc->pos);
					if (itemType == ITEM_BUDDY)
						rcLayout = TheWindowManager->winCreateLayout("Menus/RCBuddiesMenu.wnd");
					else if (itemType == ITEM_REQUEST)
						rcLayout = TheWindowManager->winCreateLayout("Menus/RCBuddyRequestMenu.wnd");
					else
						rcLayout = TheWindowManager->winCreateLayout("Menus/RCNonBuddiesMenu.wnd");
					rcMenu = rcLayout->getFirstWindow();
					rcMenu->winGetLayout()->runInit();
					rcMenu->winBringToTop();
					rcMenu->winHide(FALSE);


					ICoord2D rcSize, rcPos;
					rcMenu->winGetSize(&rcSize.x, &rcSize.y);
					rcPos.x = rc->mouseX;
					rcPos.y = rc->mouseY;
					if(rc->mouseX + rcSize.x > TheDisplay->getWidth())
						rcPos.x = TheDisplay->getWidth() - rcSize.x;
					if(rc->mouseY + rcSize.y > TheDisplay->getHeight())
						rcPos.y = TheDisplay->getHeight() - rcSize.y;
					rcMenu->winSetPosition(rcPos.x, rcPos.y);


					GameSpyRCMenuData *rcData = NEW GameSpyRCMenuData;
					rcData->m_id = profileID;
					rcData->m_nick.translate(nick);
					rcData->m_itemType = itemType;
					setUnignoreText(rcLayout, rcData->m_nick, rcData->m_id);
					rcMenu->winSetUserData((void *)rcData);
					TheWindowManager->winSetLoneWindow(rcMenu);
				}
				else
					return MSG_IGNORED;
				break;
			}
			case GEM_EDIT_DONE:
			{
				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();
				if(controlID != buddyControls.textEntryEditID)
					return MSG_IGNORED;

				// GeneralsX: gx: the pane sends a private message to the
				// selected FRIEND row, dispatched BY ID through the one social-command seam -
				// never by P<slot>, because the resolver revalidates id->slot at send time and a
				// roster reshuffle between selection and send must not deliver to a replacement
				// occupant. A friend with no bound slot (not in this room, or codes never
				// swapped) is refused by the resolver; its refusal line prints in the lobby chat,
				// which this overlay floats above. The peer-line channel is byte-oriented, so the
				// text narrows exactly as a typed /msg does - same constraint, same place.
				if (s_gxMode)
				{
					// GeneralsX: LOBBY ONLY. F5 opens this
					// overlay in a game room and a match too, but private messages are the lobby screen's:
					// replies are drained, and every refusal printed, only while it runs (WOLLobbyMenuUpdate).
					// Sending from anywhere else would go out with no visible outcome and no reply ever shown,
					// so say so here. The typed text stays in the box only while this overlay is open: every
					// screen change closes it (Shell::doPush/doPop), so promising it back in the lobby would lie.
					if (!GXRelayLobbyIsActive())
					{
						if (buddyControls.listboxChat)
							GadgetListBoxAddEntryText(buddyControls.listboxChat,
								TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBuddyChatLobbyOnly",
									L"Private messages work in the online lobby only."),
								GameSpyColor[GSCOLOR_DEFAULT], -1, -1);
						break;
					}
					UnicodeString entry;
					entry.set(GadgetTextEntryGetText(buddyControls.textEntryEdit));
					GadgetTextEntrySetText(buddyControls.textEntryEdit, UnicodeString::TheEmptyString);
					entry.trim();
					if (entry.isEmpty())
						break;

					Int selected = -1;
					GadgetListBoxGetSelected(buddyControls.listboxBuddies, &selected);
					Int idx = 0;
					if (selected >= 0)
					{
						// GeneralsX: 64-bit safe pointer cast, as elsewhere in this file
						idx = static_cast<Int>(reinterpret_cast<intptr_t>(
							GadgetListBoxGetItemData(buddyControls.listboxBuddies, selected, 0)));
					}
					if (!gxBuddyRow(idx))
					{
						// No friend row selected (info and pending rows do not receive messages).
						if (buddyControls.listboxChat)
							GadgetListBoxAddEntryText(buddyControls.listboxChat,
								TheGameText->fetch("Buddy:SelectBuddyToChat"),
								GameSpyColor[GSCOLOR_DEFAULT], -1, -1);
						break;
					}

					// No pane echo: relayHandleSocialCommand returns TRUE for its error paths too,
					// so a pane echo gated on it would claim delivery for a refused send. The
					// /msg machinery already prints both the sent line and any refusal into the
					// lobby chat this overlay floats above - one record, one place.
					AsciiString text;
					text.translate(entry);
					AsciiString cmd;
					cmd.format("/msg %s %s", s_gxBuddyRowIds[idx - 1].str(), text.str());
					GXRelayRunSocialCommand(cmd);
					break;
				}

				// see if someone's selected
				Int selected = -1;
				GadgetListBoxGetSelected(buddyControls.listboxBuddies, &selected);
				if (selected >= 0)
				{
					// GeneralsX: 64-bit safe pointer cast
					GPProfile selectedProfile = static_cast<GPProfile>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(buddyControls.listboxBuddies, selected)));
					BuddyInfoMap *m = TheGameSpyInfo->getBuddyMap();
					BuddyInfoMap::iterator recipIt = m->find(selectedProfile);
					if (recipIt == m->end())
						break;

					DEBUG_LOG(("Trying to send a buddy message to %d.", selectedProfile));
					if (TheGameSpyGame && TheGameSpyGame->isInGame() && TheGameSpyGame->isGameInProgress() &&
						!ThePlayerList->getLocalPlayer()->isPlayerActive())
					{
						DEBUG_LOG(("I'm dead - gotta look for cheats."));
						for (Int i=0; i<MAX_SLOTS; ++i)
						{
							DEBUG_LOG(("Slot[%d] profile is %d", i, TheGameSpyGame->getGameSpySlot(i)->getProfileID()));
							if (TheGameSpyGame->getGameSpySlot(i)->getProfileID() == selectedProfile)
							{
								// can't send to someone in our game if we're dead/observing.  security breach and all that.  no seances for you.
								if (buddyControls.listboxChat)
								{
									GadgetListBoxAddEntryText( buddyControls.listboxChat, TheGameText->fetch("Buddy:CantTalkToIngameBuddy"),
										GameSpyColor[GSCOLOR_DEFAULT], -1, -1 );
								}
								return MSG_HANDLED;
							}
						}
					}

					// read the user's input and clear the entry box
					UnicodeString txtInput;
					txtInput.set(GadgetTextEntryGetText( buddyControls.textEntryEdit ));
					GadgetTextEntrySetText(buddyControls.textEntryEdit, UnicodeString::TheEmptyString);
					txtInput.trim();
					if (!txtInput.isEmpty())
					{
						// Send the message
						BuddyRequest req;
						req.buddyRequestType = BuddyRequest::BUDDYREQUEST_MESSAGE;
						wcslcpy(req.arg.message.text, txtInput.str(), MAX_BUDDY_CHAT_LEN);
						req.arg.message.recipient = selectedProfile;
						TheGameSpyBuddyMessageQueue->addRequest(req);

						// save message for future incarnations of the buddy window
						BuddyMessageList *messages = TheGameSpyInfo->getBuddyMessages();
						BuddyMessage message;
						message.m_timestamp = time(nullptr);
						message.m_senderID = TheGameSpyInfo->getLocalProfileID();
						message.m_senderNick = TheGameSpyInfo->getLocalBaseName();
						message.m_recipientID = selectedProfile;
						message.m_recipientNick = recipIt->second.m_name;
						message.m_message = UnicodeString(req.arg.message.text);
						messages->push_back(message);

						// put message on screen
						insertChat(message);
					}
				}
				else
				{
					// nobody selected.  Prompt the user.
					if (buddyControls.listboxChat)
					{
						GadgetListBoxAddEntryText( buddyControls.listboxChat, TheGameText->fetch("Buddy:SelectBuddyToChat"),
							GameSpyColor[GSCOLOR_DEFAULT], -1, -1 );
					}
				}
				break;
			}
		default:
			return MSG_IGNORED;
	}
	return MSG_HANDLED;
}


void insertChat( BuddyMessage msg )
{
	if (buddyControls.listboxChat)
	{
		BuddyInfoMap *m = TheGameSpyInfo->getBuddyMap();
		BuddyInfoMap::iterator senderIt = m->find(msg.m_senderID);
		BuddyInfoMap::iterator recipientIt = m->find(msg.m_recipientID);
		Bool localSender = (msg.m_senderID == TheGameSpyInfo->getLocalProfileID());
		UnicodeString s;
		//UnicodeString timeStr = UnicodeString(_wctime( (const time_t *)&msg.m_timestamp ));
		UnicodeString timeStr;
		if (localSender /*&& recipientIt != m->end()*/)
		{
			s.format(L"[%hs -> %hs] %s", TheGameSpyInfo->getLocalBaseName().str(), msg.m_recipientNick.str(), msg.m_message.str());
			Int index = GadgetListBoxAddEntryText( buddyControls.listboxChat, s, GameSpyColor[GSCOLOR_PLAYER_SELF], -1, -1 );
			GadgetListBoxAddEntryText( buddyControls.listboxChat, timeStr, GameSpyColor[GSCOLOR_PLAYER_SELF], index, 1);
		}
		else if (!localSender /*&& senderIt != m->end()*/)
		{
			if (!msg.m_senderID)
			{
				s = msg.m_message;
				Int index = GadgetListBoxAddEntryText( buddyControls.listboxChat, s, GameSpyColor[GSCOLOR_DEFAULT], -1, -1 );
				GadgetListBoxAddEntryText( buddyControls.listboxChat, timeStr, GameSpyColor[GSCOLOR_DEFAULT], index, 1);
			}
			else
			{
				s.format(L"[%hs] %s", msg.m_senderNick.str(), msg.m_message.str());
				Int index = GadgetListBoxAddEntryText( buddyControls.listboxChat, s, GameSpyColor[GSCOLOR_PLAYER_BUDDY], -1, -1 );
				GadgetListBoxAddEntryText( buddyControls.listboxChat, timeStr, GameSpyColor[GSCOLOR_PLAYER_BUDDY], index, 1);
			}
		}
	}
}

void updateBuddyInfo()
{
	// GeneralsX: gx: the list IS the local store, plus relay presence.
	//
	// GeneralsX: THE COMMUNICATOR, REDONE (see friends when they are offline,
	// better, movable). Sections, each under a header row with its count, in the lavender the lobby's player list uses
	// for its own section caps: REQUESTS first (answer them with a right-click, as the chat line says), then ONLINE -
	// in the lobby, in a game room, playing, online, away, in that order - then CHECKING (no answer yet) and OFFLINE,
	// greyed. Alphabetical inside each. Status per friend from GXRelayFriendStatus (the relay-wide list by handle, then
	// GXSEEN); never from a second Transport consumer - takeRelayPresence is a destructive read with one caller.
	// No "last seen": nothing on the client or the relay records it, and it is not invented here.
	if (s_gxMode)
	{
		if (!buddyControls.isInit || buddyControls.listboxBuddies == nullptr)
			return;

		struct FriendRow
		{
			Int store;						///< index in GXPlayerIdentity's friend list
			GXFriendsPanel::Status status;
			UnicodeString name;
		};
		std::vector<FriendRow> friends;
		const char *self = GXPlayerIdentity::getPlayerId();
		const Bool haveSelf = (self != NULL && self[0] != '\0');

		// Rebuild ONLY when the rendered state would differ: reset wipes selection and scroll,
		// and the 1 Hz tick must not fight the player's mouse. The fingerprint covers everything
		// a row is drawn from - ids, nicks, status, the pending set.
		AsciiString fingerprint;
		if (!haveSelf)
		{
			fingerprint = "!";
		}
		else
		{
			const Int fn = GXPlayerIdentity::getFriendCount();
			for (Int i = 0; i < fn; ++i)
			{
				const char *fid = GXPlayerIdentity::getFriendId(i);
				if (fid == NULL || fid[0] == '\0')
					continue;
				FriendRow r;
				r.store = i;
				r.status = (GXFriendsPanel::Status)GXRelayFriendStatus(fid);
				const char *fnick = GXPlayerIdentity::getFriendNick(i);
				if (fnick != NULL && fnick[0] != '\0')
				{
					r.name.translate(AsciiString(fnick));
				}
				else
				{
					char prefixBuf[8];
					strlcpy(prefixBuf, fid, 7);	// enough to recognise it; never the whole credential
					r.name.translate(AsciiString(prefixBuf));
				}
				friends.push_back(r);
				fingerprint.concat(fid);
				fingerprint.concat((char)('a' + (Int)r.status));
				if (fnick != NULL)
					fingerprint.concat(fnick);
				fingerprint.concat('\n');
			}
			const Int fpend = GXRelayPendingRequestCount();
			for (Int p = 0; p < fpend; ++p)
			{
				Int fslot = 0;
				AsciiString fpnick;
				if (!GXRelayPendingRequestAt(p, &fslot, &fpnick))
					continue;
				AsciiString fkey;
				fkey.format("#%d %s ", fslot, GXRelayPeerHandle(fslot));
				fingerprint.concat(fkey);
				fingerprint.concat(fpnick);
				fingerprint.concat('\n');
			}
		}
		if (fingerprint == s_gxListFingerprint)
			return;
		s_gxListFingerprint = fingerprint;

		// Remember which FRIEND was selected, by id - the row index means nothing after a reset - and where the list
		// was scrolled to, so a friend coming online does not throw the reader back to the top.
		// The top row is kept by WHO it is too (friends-panel): a friend changing section moves every row under it,
		// and the same index would then show the reader somebody else.
		AsciiString keepSelId, keepTopId;
		Int keepTopData = 0;
		const Int keepTop = GadgetListBoxGetTopVisibleEntry(buddyControls.listboxBuddies);
		{
			// GeneralsX: 64-bit safe pointer cast, as elsewhere in this file
			Int selRow = -1;
			GadgetListBoxGetSelected(buddyControls.listboxBuddies, &selRow);
			if (selRow >= 0)
			{
				const Int selIdx = static_cast<Int>(reinterpret_cast<intptr_t>(
					GadgetListBoxGetItemData(buddyControls.listboxBuddies, selRow, 0)));
				if (gxBuddyRow(selIdx))
					keepSelId = s_gxBuddyRowIds[selIdx - 1];
			}
			if (keepTop >= 0 && keepTop < GadgetListBoxGetNumEntries(buddyControls.listboxBuddies))
			{
				keepTopData = static_cast<Int>(reinterpret_cast<intptr_t>(
					GadgetListBoxGetItemData(buddyControls.listboxBuddies, keepTop, 0)));
				if (gxBuddyRow(keepTopData))
					keepTopId = s_gxBuddyRowIds[keepTopData - 1];
			}
		}

		GadgetListBoxReset(buddyControls.listboxBuddies);
		s_gxBuddyRowIds.clear();

		if (!haveSelf)
		{
			// The CSPRNG-failure state is real and documented: an empty id means the store could
			// not mint an identity, and every friends feature is honestly unavailable. It is also
			// the state while the Windows migration has not yet brought the old GXPlayer.ini across
			// (GXPlayerIdentity::holdNewIdentity).
			GadgetListBoxAddEntryText(buddyControls.listboxBuddies,
				TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBuddyUnavailable",
					L"Friends are unavailable this session - your player identity could not be loaded. See the [GXID] line on stderr."),
				GameMakeColor(128, 128, 128, 255), -1, 0);
			return;
		}

		const Color hdrColor = GameMakeColor(178, 183, 255, 255);	// WOLLobbyMenu.cpp GX_PRES_LAVENDER: the player list's caps
		const Color reqColor = GameMakeColor(255, 200, 120, 255);
		const Color nameOnline = GameMakeColor(105, 190, 255, 255);
		const Color nameOffline = GameMakeColor(140, 140, 140, 255);
		const Color statusOnline = GameMakeColor(220, 220, 220, 255);
		const Color statusQuiet = GameMakeColor(128, 128, 128, 255);
		GameWindow *list = buddyControls.listboxBuddies;
		// Every row fits: retail's list holds 100, and a store can hold more friends than that.
		const Int rowsNeeded = (Int)friends.size() + GXRelayPendingRequestCount() + 5;
		if (GadgetListBoxGetListLength(list) < rowsNeeded)
			GadgetListBoxSetListLength(list, rowsNeeded);
		auto header = [&]( const char *label, const wchar_t *fallback, Int count, Int section )
		{
			UnicodeString text;
			text.format(TheGameText->FETCH_OR_SUBSTITUTE(label, fallback).str(), count);
			const Int row = GadgetListBoxAddEntryText(list, text, hdrColor, -1, 0);
			// GeneralsX: 64-bit safe pointer cast, as elsewhere in this file. A header is nobody: no menu, no message.
			if (row >= 0)
				GadgetListBoxSetItemData(list, reinterpret_cast<void *>(static_cast<intptr_t>(GX_BUDDY_HDR_BASE - section)), row, 0);
		};

		// Pending requests, first: rows for peers who sent "fq". These are BY_SLOT - an inbound "fq" deliberately
		// carries no id - so the item-data is the NEGATED slot and the latched nick is kept beside it for the
		// right-click's snapshot. A transient chat line is never the only record of a request; that is the Phase 0 lesson.
		const Int pend = GXRelayPendingRequestCount();
		Int pendingShown = 0;
		for (Int p = 0; p < pend; ++p)
		{
			Int slot = 0;
			AsciiString pnick;
			if (!GXRelayPendingRequestAt(p, &slot, &pnick) || slot < 1 || slot > GX_RC_PEER_MAX)
				continue;
			if (pendingShown == 0)
				header("GUI:GXBuddyHdrRequests", L"REQUESTS %d", pend, 0);
			s_gxPendingNick[slot] = pnick;
			s_gxPendingHandle[slot] = GXRelayPeerHandle(slot);

			UnicodeString name;
			if (!pnick.isEmpty())
				name.translate(pnick);
			else
				name.format(L"P%d", slot);

			const Int row = GadgetListBoxAddEntryText(list, name, reqColor, -1, 0);
			if (row < 0)
				break;
			GadgetListBoxAddEntryText(list,
				TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBuddyWantsFriends", L"wants to be friends"),
				reqColor, row, 1);
			// GeneralsX: 64-bit safe pointer cast, as elsewhere in this file
			GadgetListBoxSetItemData(list, reinterpret_cast<void *>(static_cast<intptr_t>(-slot)), row, 0);
			++pendingShown;
		}

		// Friends: online first, by what they are doing, then the ones nobody has answered for, then offline.
		std::stable_sort(friends.begin(), friends.end(), []( const FriendRow &a, const FriendRow &b )
		{
			const Int ra = GXFriendsPanel::rankOf(a.status), rb = GXFriendsPanel::rankOf(b.status);
			if (ra != rb)
				return ra < rb;
			return a.name.compareNoCase(b.name) < 0;
		});
		Int online = 0, checking = 0, offline = 0;
		for (size_t i = 0; i < friends.size(); ++i)
		{
			if (GXFriendsPanel::isOnline(friends[i].status))
				++online;
			else if (friends[i].status == GXFriendsPanel::ST_UNKNOWN)
				++checking;
			else
				++offline;
		}

		Int shown = 0;
		Int section = -1;		// 0 online, 1 checking, 2 offline: a header row opens each
		for (size_t i = 0; i < friends.size(); ++i)
		{
			const FriendRow &f = friends[i];
			const Bool isOn = GXFriendsPanel::isOnline(f.status);
			const Int sec = isOn ? 0 : (f.status == GXFriendsPanel::ST_UNKNOWN ? 1 : 2);
			if (sec != section)
			{
				section = sec;
				if (sec == 0)
					header("GUI:GXBuddyHdrOnline", L"ONLINE %d", online, 1);
				else if (sec == 1)
					header("GUI:GXBuddyHdrChecking", L"CHECKING %d", checking, 2);
				else
					header("GUI:GXBuddyHdrOffline", L"OFFLINE %d", offline, 3);
			}

			s_gxBuddyRowIds.push_back(AsciiString(GXPlayerIdentity::getFriendId(f.store)));

			UnicodeString status;
			Color statusColor = statusOnline;
			switch (f.status)
			{
				case GXFriendsPanel::ST_LOBBY:
					status = TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBuddyInLobby", L"In the lobby");
					break;
				case GXFriendsPanel::ST_ROOM:
					status = TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBuddyInRoom", L"In a game room");
					break;
				case GXFriendsPanel::ST_MATCH:
					status = TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBuddyInMatch", L"Playing a match");
					break;
				case GXFriendsPanel::ST_ONLINE:
					status = TheGameText->fetch("Buddy:Online");
					break;
				case GXFriendsPanel::ST_AWAY:
					status = TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBuddyAway", L"Away");
					statusColor = statusQuiet;
					break;
				case GXFriendsPanel::ST_UNKNOWN:
					status = TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBuddyChecking", L"checking...");
					statusColor = statusQuiet;
					break;
				default:
					status = TheGameText->fetch("Buddy:Offline");
					statusColor = statusQuiet;
					break;
			}

			const Int row = GadgetListBoxAddEntryText(list, f.name, isOn ? nameOnline : nameOffline, -1, 0);
			if (row < 0)
				break;
			GadgetListBoxAddEntryText(list, status, statusColor, row, 1);
			// GeneralsX: 64-bit safe pointer cast, as elsewhere in this file
			GadgetListBoxSetItemData(list, reinterpret_cast<void *>(static_cast<intptr_t>(shown + 1)), row, 0);
			if (!keepSelId.isEmpty() && keepSelId == s_gxBuddyRowIds[shown])
				GadgetListBoxSetSelected(list, row);
			++shown;
		}

		if (shown == 0 && pendingShown == 0)
		{
			GadgetListBoxAddEntryText(list,
				TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBuddyEmpty",
					L"No friends yet. Right-click a player in the lobby list, or /add <code>."),
				GameMakeColor(128, 128, 128, 255), -1, 0);
		}
		// Back to the reader's row - the top, the first time. Retail's list is AUTOSCROLL, so a refill that is longer than the box
		// otherwise ends at its LAST row, and the requests above everything would be scrolled out of sight. The row is found by
		// who it is (a friend's id, a request's slot, a section's header); its old index only when it is gone. A reader at the
		// START stays at the start, so a request arriving above everything is seen, not scrolled past (Mini, fp6-b).
		const Int entries = GadgetListBoxGetNumEntries(list);
		Int top = -1;
		for (Int r = 0; r < entries && top < 0 && keepTop > 0 && (keepTopData != 0 || !keepTopId.isEmpty()); ++r)
		{
			const Int d = static_cast<Int>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(list, r, 0)));
			if (!keepTopId.isEmpty() ? (gxBuddyRow(d) && s_gxBuddyRowIds[d - 1] == keepTopId) : d == keepTopData)
				top = r;
		}
		if (top < 0)
			top = (keepTop > 0 && keepTop < entries) ? keepTop : 0;
		GadgetListBoxSetTopVisibleEntry(list, top);
		return;
	}

	if (!TheGameSpyBuddyMessageQueue->isConnected())
	{
		GadgetListBoxReset(buddyControls.listboxBuddies);
		return;
	}

	if (!buddyControls.isInit)
		return;

	int selected;
	GPProfile selectedProfile = 0;
	int visiblePos = GadgetListBoxGetTopVisibleEntry(buddyControls.listboxBuddies);

	GadgetListBoxGetSelected(buddyControls.listboxBuddies, &selected);
	if (selected >= 0)
		// GeneralsX: 64-bit safe pointer cast
		selectedProfile = static_cast<GPProfile>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(buddyControls.listboxBuddies, selected)));

	selected = -1;
	GadgetListBoxReset(buddyControls.listboxBuddies);

	// Add buddies
	BuddyInfoMap *buddies = TheGameSpyInfo->getBuddyMap();
	BuddyInfoMap::iterator bIt;
	for (bIt = buddies->begin(); bIt != buddies->end(); ++bIt)
	{
		BuddyInfo info = bIt->second;
		GPProfile profileID = bIt->first;

		// insert name into box
		UnicodeString formatStr;
		formatStr.translate(info.m_name.str());//, info.m_status, info.m_statusString.str(), info.m_locationString.str());
		Color nameColor = (TheGameSpyInfo->isSavedIgnored(profileID)) ?
			GameSpyColor[GSCOLOR_PLAYER_IGNORED] : GameSpyColor[GSCOLOR_PLAYER_BUDDY];
		int index = GadgetListBoxAddEntryText(buddyControls.listboxBuddies, formatStr, nameColor, -1, -1);

		// insert status into box
		AsciiString marker;
		marker.format("Buddy:%ls", info.m_statusString.str());
		if (!info.m_statusString.compareNoCase(L"Offline") ||
			!info.m_statusString.compareNoCase(L"Online") ||
			!info.m_statusString.compareNoCase(L"Matching"))
		{
			formatStr = TheGameText->fetch(marker);
		}
		else if (!info.m_statusString.compareNoCase(L"Staging") ||
			!info.m_statusString.compareNoCase(L"Loading") ||
			!info.m_statusString.compareNoCase(L"Playing"))
		{
			formatStr.format(TheGameText->fetchGameOnly(marker.str()), info.m_locationString.str());
		}
		else if (!info.m_statusString.compareNoCase(L"Chatting"))
		{
			UnicodeString roomName;
			GroupRoomMap::iterator gIt = TheGameSpyInfo->getGroupRoomList()->find( _wtoi(info.m_locationString.str()) );
			if (gIt != TheGameSpyInfo->getGroupRoomList()->end())
			{
				AsciiString s;
				s.format("GUI:%s", gIt->second.m_name.str());
				roomName = TheGameText->fetch(s);
			}
			formatStr.format(TheGameText->fetchGameOnly(marker.str()), roomName.str());
		}
		else
		{
			formatStr = info.m_statusString;
		}
		GadgetListBoxAddEntryText(buddyControls.listboxBuddies, formatStr, GameSpyColor[GSCOLOR_DEFAULT], index, 1);
		GadgetListBoxSetItemData(buddyControls.listboxBuddies, (void *)(profileID), index, 0 );
		GadgetListBoxSetItemData(buddyControls.listboxBuddies, (void *)(ITEM_BUDDY), index, 1 );

		if (profileID == selectedProfile)
			selected = index;
	}

	// add requests
	buddies = TheGameSpyInfo->getBuddyRequestMap();
	for (bIt = buddies->begin(); bIt != buddies->end(); ++bIt)
	{
		BuddyInfo info = bIt->second;
		GPProfile profileID = bIt->first;

		// insert name into box
		UnicodeString formatStr;
		formatStr.translate(info.m_name.str());
		int index = GadgetListBoxAddEntryText(buddyControls.listboxBuddies, formatStr, GameSpyColor[GSCOLOR_DEFAULT], -1, -1);
		GadgetListBoxSetItemData(buddyControls.listboxBuddies, (void *)(profileID), index, 0 );

		// insert status into box
		formatStr = TheGameText->fetch("GUI:BuddyAddReq");
		GadgetListBoxAddEntryText(buddyControls.listboxBuddies, formatStr, GameSpyColor[GSCOLOR_DEFAULT], index, 1);
		GadgetListBoxSetItemData(buddyControls.listboxBuddies, (void *)(ITEM_REQUEST), index, 1 );

		if (profileID == selectedProfile)
			selected = index;
	}


	// select the same guy
	if (selected >= 0)
	{
		GadgetListBoxSetSelected(buddyControls.listboxBuddies, selected);
	}

	// view the same spot
	GadgetListBoxSetTopVisibleEntry(buddyControls.listboxBuddies, visiblePos);
}

void HandleBuddyResponses()
{
	if (TheGameSpyBuddyMessageQueue)
	{
		BuddyResponse resp;
		if (TheGameSpyBuddyMessageQueue->getResponse( resp ))
		{
			switch (resp.buddyResponseType)
			{
			case BuddyResponse::BUDDYRESPONSE_LOGIN:
				{
					deleteNotificationBox();
				}
				break;
			case BuddyResponse::BUDDYRESPONSE_DISCONNECT:
				{
					lastNotificationWasStatus = FALSE;
					numOnlineInNotification = 0;
					showNotificationBox(AsciiString::TheEmptyString, TheGameText->fetch("Buddy:MessageDisconnected"));
				}
				break;
			case BuddyResponse::BUDDYRESPONSE_MESSAGE:
				{
					if ( wcscmp(resp.arg.message.text, L"I have authorized your request to add me to your list") == 0 )
						break;

					if (TheGameSpyInfo->isSavedIgnored(resp.profile))
					{
						//DEBUG_CRASH(("Player is ignored!"));
						break; // no buddy messages from ignored people
					}

					// save message for future incarnations of the buddy window
					BuddyMessageList *messages = TheGameSpyInfo->getBuddyMessages();
					BuddyMessage message;
					message.m_timestamp = resp.arg.message.date;
					message.m_senderID = resp.profile;
					message.m_recipientID = TheGameSpyInfo->getLocalProfileID();
					message.m_recipientNick = TheGameSpyInfo->getLocalBaseName();
					message.m_message = resp.arg.message.text;
					// insert status into box
					BuddyInfoMap *m = TheGameSpyInfo->getBuddyMap();
					BuddyInfoMap::iterator senderIt = m->find(message.m_senderID);
					AsciiString nick;
					if (senderIt != m->end())
						nick = senderIt->second.m_name.str();
					else
						nick = resp.arg.message.nick;
					message.m_senderNick = nick;
					messages->push_back(message);

					DEBUG_LOG(("Inserting buddy chat from '%s'/'%s'", nick.str(), resp.arg.message.nick));

					// put message on screen
					insertChat(message);

					// play audio notification
					AudioEventRTS buddyMsgAudio("GUIMessageReceived");
					if( TheAudio )
					{
						TheAudio->addAudioEvent( &buddyMsgAudio );
					}

					UnicodeString snippet = message.m_message;
					snippet.truncateTo(11);

					UnicodeString s;
					s.format(TheGameText->fetchGameOnly("Buddy:MessageNotification"), nick.str(), snippet.str());
					lastNotificationWasStatus = FALSE;
					numOnlineInNotification = 0;
					showNotificationBox(AsciiString::TheEmptyString, s);
				}
				break;
			case BuddyResponse::BUDDYRESPONSE_REQUEST:
				{
					// save request for future incarnations of the buddy window
					BuddyInfoMap *m = TheGameSpyInfo->getBuddyRequestMap();
					BuddyInfo info;
					info.m_countryCode = resp.arg.request.countrycode;
					info.m_email = resp.arg.request.email;
					info.m_name = resp.arg.request.nick;
					info.m_id = resp.profile;
					info.m_status = (GPEnum)0;
					info.m_statusString = resp.arg.request.text;
					(*m)[resp.profile] = info;

					// TODO: put request on screen
					updateBuddyInfo();
					// insert status into box
					lastNotificationWasStatus = FALSE;
					numOnlineInNotification = 0;
					showNotificationBox(info.m_name, TheGameText->fetchGameOnly("Buddy:AddNotification"));
				}
				break;
			case BuddyResponse::BUDDYRESPONSE_STATUS:
				{
					BuddyInfoMap *m = TheGameSpyInfo->getBuddyMap();
					BuddyInfoMap::const_iterator bit = m->find(resp.profile);
					Bool seenPreviously = FALSE;
					GPEnum oldStatus = GP_OFFLINE;
					GPEnum newStatus = resp.arg.status.status;
					if (bit != m->end())
					{
						seenPreviously = TRUE;
						oldStatus = (*m)[resp.profile].m_status;
					}
					BuddyInfo info;
					info.m_countryCode = resp.arg.status.countrycode;
					info.m_email = resp.arg.status.email;
					info.m_name = resp.arg.status.nick;
					info.m_id = resp.profile;
					info.m_status = newStatus;
					info.m_statusString = UnicodeString(MultiByteToWideCharSingleLine(resp.arg.status.statusString).c_str());
					info.m_locationString = UnicodeString(MultiByteToWideCharSingleLine(resp.arg.status.location).c_str());
					(*m)[resp.profile] = info;

					updateBuddyInfo();
					PopulateLobbyPlayerListbox();
					RefreshGameListBoxes();
					if ( (newStatus == GP_OFFLINE && seenPreviously) ||
						(newStatus == GP_ONLINE && (oldStatus == GP_OFFLINE || !seenPreviously)) )
					//if (!info.m_statusString.compareNoCase(L"Offline") ||
					//!info.m_statusString.compareNoCase(L"Online"))
					{
						// insert status into box
						// GeneralsX: The status text is the peer's own (GameSpy statusString). It used to name the
						// label directly, so a status of "Message" picked Buddy:MessageNotification - a two-argument template given one argument
						// below. Only the six status lines the game ships, each a one-argument (nick) template, are
						// selectable; any other status takes the plain online / offline line.
						AsciiString marker;
						static const WideChar *const s_statusLines[] = { L"Online", L"Offline", L"Loading", L"Matching", L"Playing", L"Staging" };
						for (size_t k = 0; k < sizeof(s_statusLines) / sizeof(s_statusLines[0]) && marker.isEmpty(); ++k)
						{
							if (!info.m_statusString.compareNoCase(s_statusLines[k]))
								marker.format("Buddy:%lsNotification", s_statusLines[k]);
						}

						lastNotificationWasStatus = TRUE;
						if (newStatus != GP_OFFLINE)
							++numOnlineInNotification;

						// GeneralsX: The template is a printf format for the nick: game-table text only (a label a
						// localisation lacks fell through fetch() to the loaded map's map.str); a missing one takes the plain line too.
						Bool exists = FALSE;
						UnicodeString note;
						if (marker.isNotEmpty())
							note = TheGameText->fetchGameOnly( marker.str(), &exists );
						if( !exists )
							note = TheGameText->fetchGameOnly( newStatus == GP_OFFLINE ? "Buddy:OfflineNotification" : "Buddy:OnlineNotification" );
						showNotificationBox(info.m_name, note);
					}
					else if( newStatus == GP_RECV_GAME_INVITE && !seenPreviously)
					{
						lastNotificationWasStatus = TRUE;
						if (newStatus != GP_OFFLINE)
							++numOnlineInNotification;

						showNotificationBox(info.m_name, TheGameText->fetchGameOnly("Buddy:OnlineNotification"));
					}
				}
				break;
			}
		}
	}
	else
	{
		DEBUG_CRASH(("No buddy message queue!"));
	}
	if(noticeLayout && timeGetTime() > noticeExpires)
	{
		deleteNotificationBox();
	}
}

void showNotificationBox( AsciiString nick, UnicodeString message)
{
//	if(!GameSpyIsOverlayOpen(GSOVERLAY_BUDDY))
//		return;
	if( !noticeLayout )
		noticeLayout = TheWindowManager->winCreateLayout( "Menus/PopupBuddyListNotification.wnd" );
	noticeLayout->hide( FALSE );
	if (buttonNotificationID == NAMEKEY_INVALID)
	{
		buttonNotificationID = TheNameKeyGenerator->nameToKey("PopupBuddyListNotification.wnd:ButtonNotification");
	}
	GameWindow *win = TheWindowManager->winGetWindowFromId(nullptr,buttonNotificationID);
	if(!win)
	{
		deleteNotificationBox();
		return;
	}

	if (lastNotificationWasStatus && numOnlineInNotification > 1)
	{
		message = TheGameText->fetchGameOnly("Buddy:MultipleOnlineNotification");
	}

	if (nick.isNotEmpty())
		message.format(message, nick.str());
	GadgetButtonSetText(win, message);
	//GadgetStaticTextSetText(win, message);
	noticeExpires = timeGetTime() + NOTIFICATION_EXPIRES;
	noticeLayout->bringForward();

	AudioEventRTS buttonClick("GUICommunicatorIncoming");

	if( TheAudio )
	{
		TheAudio->addAudioEvent( &buttonClick );
	}

}

void deleteNotificationBox()
{
	lastNotificationWasStatus = FALSE;
	numOnlineInNotification = 0;
	if(noticeLayout)
	{
		noticeLayout->destroyWindows();
		deleteInstance(noticeLayout);
		noticeLayout = nullptr;
	}
}

void PopulateOldBuddyMessages()
{
	// show previous messages
	BuddyMessageList *messages = TheGameSpyInfo->getBuddyMessages();
	for (BuddyMessageList::iterator mIt = messages->begin(); mIt != messages->end(); ++mIt)
	{
		const BuddyMessage &message = *mIt;
		insertChat(message);
	}
}

//-------------------------------------------------------------------------------------------------
/** Initialize the WOL Buddy Overlay */
//-------------------------------------------------------------------------------------------------
void WOLBuddyOverlayInit( WindowLayout *layout, void *userData )
{
	parentID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:BuddyMenuParent" );
	buttonHideID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:ButtonHide" );
	buttonAddBuddyID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:ButtonAdd" );
	buttonDeleteBuddyID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:ButtonDelete" );
	//textEntryID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:TextEntryChat" );
	//listboxBuddyID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:ListboxBuddies" );
	//listboxChatID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:ListboxBuddyChat" );
	buttonAcceptBuddyID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:ButtonYes" );
	buttonDenyBuddyID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:ButtonNo" );
	radioButtonBuddiesID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:RadioButtonBuddies" );
	radioButtonIgnoreID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:RadioButtonIgnore" );
	parentBuddiesID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:BuddiesParent" );
	parentIgnoreID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:IgnoreParent" );
	listboxIgnoreID = TheNameKeyGenerator->nameToKey( "WOLBuddyOverlay.wnd:ListboxIgnore" );


	parent = TheWindowManager->winGetWindowFromId( nullptr, parentID );
	buttonHide = TheWindowManager->winGetWindowFromId( parent,  buttonHideID);
	buttonAddBuddy = TheWindowManager->winGetWindowFromId( parent,  buttonAddBuddyID);
	buttonDeleteBuddy = TheWindowManager->winGetWindowFromId( parent,  buttonDeleteBuddyID);
	//	textEntry = TheWindowManager->winGetWindowFromId( parent,  textEntryID);
	//listboxBuddy = TheWindowManager->winGetWindowFromId( parent,  listboxBuddyID);
	//listboxChat = TheWindowManager->winGetWindowFromId( parent,  listboxChatID);
	buttonAcceptBuddy = TheWindowManager->winGetWindowFromId( parent,  buttonAcceptBuddyID);
	buttonDenyBuddy = TheWindowManager->winGetWindowFromId( parent,  buttonDenyBuddyID);
	radioButtonBuddies = TheWindowManager->winGetWindowFromId( parent,  radioButtonBuddiesID);
	radioButtonIgnore = TheWindowManager->winGetWindowFromId( parent,  radioButtonIgnoreID);
	parentBuddies = TheWindowManager->winGetWindowFromId( parent,  parentBuddiesID);
	parentIgnore = TheWindowManager->winGetWindowFromId( parent,  parentIgnoreID);
	listboxIgnore = TheWindowManager->winGetWindowFromId( parent,  listboxIgnoreID);

	InitBuddyControls(BUDDY_WINDOW_BUDDIES);

	// GeneralsX: Where the player left it, and the tab named as the lobby names it (the FRIENDS
	// button, the Friends filter): retail's "Buddies" was GameSpy's word.
	if (s_gxMode)
	{
		gxPanelPlace( parent );
		s_gxDragging = FALSE;
		if (radioButtonBuddies != nullptr)
			GadgetRadioSetText( radioButtonBuddies, TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXBuddyFriendsTab", L"Friends" ) );
		// GeneralsX: Retail's Ignore tab is the Settings tab: who may reach you, and who is blocked.
		if (radioButtonIgnore != nullptr)
			GadgetRadioSetText( radioButtonIgnore, TheGameText->FETCH_OR_SUBSTITUTE( "GUI:GXSettingsTab", L"Settings" ) );
		gxFixSettingsColumns( listboxIgnore );
	}

	GadgetRadioSetSelection(radioButtonBuddies,FALSE);
	parentBuddies->winHide(FALSE);
	parentIgnore->winHide(TRUE);

	//GadgetTextEntrySetText(textEntry, UnicodeString::TheEmptyString);

	// GeneralsX: Both calls are GameSpy-fed and one of them crashes on
	// the relay path: updateBuddyInfo dereferences TheGameSpyBuddyMessageQueue->isConnected()
	// unguarded, and that queue is never created here. The gx population arrives with the store
	// re-point; until then the overlay opens with its controls live and its lists empty.
	if (!s_gxMode)
	{
		PopulateOldBuddyMessages();
	}

	// Show Menu
	layout->hide( FALSE );

	// Set Keyboard to Main Parent
	TheWindowManager->winSetFocus( parent );

	isOverlayActive = true;
	updateBuddyInfo();	// branches on gx mode internally - the gx body reads the local store

}

//-------------------------------------------------------------------------------------------------
/** WOL Buddy Overlay shutdown method */
//-------------------------------------------------------------------------------------------------
void WOLBuddyOverlayShutdown( WindowLayout *layout, void *userData )
{
	listboxIgnore = nullptr;

	// hide menu
	layout->hide( TRUE );

	// our shutdown is complete
	//TheShell->shutdownComplete( layout );

	isOverlayActive = false;

	InitBuddyControls(BUDDY_RESETALL_CRAP);

}


//-------------------------------------------------------------------------------------------------
/** WOL Buddy Overlay update method */
//-------------------------------------------------------------------------------------------------
void WOLBuddyOverlayUpdate( WindowLayout * layout, void *userData)
{
	// GeneralsX: In gx mode this update DRIVES the screen instead of
	// closing it. The GameSpy branch below closed the overlay whenever the buddy queue was absent
	// - which on the relay path is always - and that single line is why the retail overlay was
	// unreachable for as long as it was. The notification expiry lives here too: the GameSpy
	// path polls it inside HandleBuddyResponses, which gx mode never calls.
	if (s_gxMode)
	{
		// 1 Hz refresh: presence answers ride the lobby's own poll cadence (30 s tick, 3 s min
		// gap), so redrawing faster buys nothing, and the store only changes through actions that
		// already redraw. The persistent stamp across open/close is harmless - Init draws
		// immediately on open regardless.
		static UnsignedInt s_lastGxRefreshMs = 0;
		const UnsignedInt now = timeGetTime();
		if (now - s_lastGxRefreshMs >= 1000)
		{
			s_lastGxRefreshMs = now;
			updateBuddyInfo();
			if (parentIgnore != nullptr && !parentIgnore->winIsHidden())
				refreshIgnoreList();
		}
		if (noticeExpires != 0 && timeGetTime() > noticeExpires)
			deleteNotificationBox();
		return;
	}

	if (!TheGameSpyBuddyMessageQueue || !TheGameSpyBuddyMessageQueue->isConnected())
		GameSpyCloseOverlay(GSOVERLAY_BUDDY);
}

//-------------------------------------------------------------------------------------------------
/** WOL Buddy Overlay input callback */
//-------------------------------------------------------------------------------------------------
WindowMsgHandledType WOLBuddyOverlayInput( GameWindow *window, UnsignedInt msg,
																			 WindowMsgData mData1, WindowMsgData mData2 )
{
	switch( msg )
	{
		// GeneralsX: Drag by the title bar - see s_gxDragFrom.
		case GWM_LEFT_DOWN:
		{
			if (!s_gxMode || radioButtonBuddies == nullptr)
				break;
			Int px = 0, py = 0, tx = 0, ty = 0;
			window->winGetScreenPosition( &px, &py );
			radioButtonBuddies->winGetScreenPosition( &tx, &ty );
			const Int mouseY = (Int)HILONGTOSHORT( mData1 );
			if (mouseY < py || mouseY >= ty)
				break;		// below the title bar: not a drag; the controls take their own clicks
			window->winGetPosition( &s_gxDragFrom.x, &s_gxDragFrom.y );
			s_gxDragging = TRUE;
			window->winBringToTop();
			return MSG_HANDLED;
		}
		case GWM_LEFT_DRAG:
		{
			if (!s_gxMode || !s_gxDragging)
				break;
			// The window manager has moved it already (GameWindowManager.cpp), keeping its FAR edge on screen; a panel bigger
			// than the screen then goes negative (friends-panel). Its title bar - the handle - stays reachable.
			Int x = 0, y = 0;
			window->winGetPosition( &x, &y );
			if (x < 0 || y < 0)
				window->winSetPosition( x < 0 ? 0 : x, y < 0 ? 0 : y );
			return MSG_HANDLED;
		}
		case GWM_LEFT_UP:
		{
			if (!s_gxMode || !s_gxDragging)
				break;
			ICoord2D now;
			window->winGetPosition( &now.x, &now.y );
			if (now.x != s_gxDragFrom.x || now.y != s_gxDragFrom.y)
				gxPanelRememberSpot( window );
			s_gxDragging = FALSE;
			return MSG_HANDLED;
		}

		// --------------------------------------------------------------------------------------------
		case GWM_CHAR:
		{
			UnsignedByte key = mData1;
			UnsignedByte state = mData2;

			switch( key )
			{

				// ----------------------------------------------------------------------------------------
				case KEY_ESC:
				{

					//
					// send a simulated selected event to the parent window of the
					// back/exit button
					//
					if( BitIsSet( state, KEY_STATE_UP ) )
					{
						TheWindowManager->winSendSystemMsg( window, GBM_SELECTED,
																							(WindowMsgData)buttonHide, buttonHideID );

					}

					// don't let key fall through anywhere else
					return MSG_HANDLED;

				}

			}

		}

	}

	return MSG_IGNORED;
}

//-------------------------------------------------------------------------------------------------
/** WOL Buddy Overlay window system callback */
//-------------------------------------------------------------------------------------------------
WindowMsgHandledType WOLBuddyOverlaySystem( GameWindow *window, UnsignedInt msg,
														 WindowMsgData mData1, WindowMsgData mData2 )
{
	UnicodeString txtInput;
	if(BuddyControlSystem(window, msg, mData1, mData2) == MSG_HANDLED)
	{
		return MSG_HANDLED;
	}
	switch( msg )
	{


		case GWM_CREATE:
			{

				break;
			}

		case GWM_DESTROY:
			{
				break;
			}

		case GWM_INPUT_FOCUS:
			{
				// if we're givin the opportunity to take the keyboard focus we must say we want it
				if( mData1 == TRUE )
					*(Bool *)mData2 = TRUE;

				return MSG_HANDLED;
			}
		case GLM_RIGHT_CLICKED:
			{
				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();

				if( controlID == listboxIgnoreID )
				{
					RightClickStruct *rc = (RightClickStruct *)mData2;
					WindowLayout *rcLayout;
					if(rc->pos < 0)
						break;

					// GeneralsX: gx: ignore-tab rows carry INDEX+1 into
					// the copied-id array; 0 is an info row. A row that is also a friend gets the
					// friend menu; anyone else gets the stranger menu - whose Ignore button the
					// label helper has already flipped to Unignore. The shared creation helper
					// also brings the screen-edge clamp this site never had.
					if (s_gxMode)
					{
						const Int idx = static_cast<Int>(reinterpret_cast<intptr_t>(
							GadgetListBoxGetItemData(control, rc->pos)));
						// A row of the relay's block list: the stranger menu with Unblock alone (BY_HANDLE).
						if (gxIsBlockRow(idx))
						{
							GadgetListBoxSetSelected(control, rc->pos);
							gxOpenRCMenu("Menus/RCNonBuddiesMenu.wnd", GXRCMenuData::BY_HANDLE,
								s_gxBlockRowHandle[idx - GX_BLOCK_ROW_BASE].c_str(), 0, GadgetListBoxGetText(control, rc->pos),
								rc->mouseX, rc->mouseY, ITEM_NONBUDDY, TRUE);
							break;
						}
						if (idx <= 0 || idx > GX_BUDDY_ROWS)
							break;
						GadgetListBoxSetSelected(control, rc->pos);
						const char *rowId = s_gxIgnoreRowId[idx - 1];
						const Bool rowIsFriend = GXPlayerIdentity::isFriend(rowId);
						gxOpenRCMenu(rowIsFriend ? "Menus/RCBuddiesMenu.wnd" : "Menus/RCNonBuddiesMenu.wnd",
							GXRCMenuData::BY_ID, rowId, 0, GadgetListBoxGetText(control, rc->pos),
							rc->mouseX, rc->mouseY, rowIsFriend ? ITEM_BUDDY : ITEM_NONBUDDY, gxIdBlocked(rowId));
						break;
					}

					Bool isBuddy = false, isRequest = false;
					// GeneralsX: 64-bit safe pointer cast
					GPProfile profileID = static_cast<GPProfile>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(control, rc->pos)));
					UnicodeString nick = GadgetListBoxGetText(control, rc->pos);
					BuddyInfoMap *buddies = TheGameSpyInfo->getBuddyMap();
					BuddyInfoMap::iterator bIt;
					bIt = buddies->find(profileID);
					if (bIt != buddies->end())
					{
						isBuddy = true;
					}
					else
					{
						buddies = TheGameSpyInfo->getBuddyRequestMap();
						bIt = buddies->find(profileID);
						if (bIt != buddies->end())
						{
							isRequest = true;
						}
						else
						{
							// neither buddy nor request
							//break;
						}
					}

					GadgetListBoxSetSelected(control, rc->pos);
					if (isBuddy)
						rcLayout = TheWindowManager->winCreateLayout("Menus/RCBuddiesMenu.wnd");
					else if (isRequest)
						rcLayout = TheWindowManager->winCreateLayout("Menus/RCBuddyRequestMenu.wnd");
					else
						rcLayout = TheWindowManager->winCreateLayout("Menus/RCNonBuddiesMenu.wnd");
					rcMenu = rcLayout->getFirstWindow();
					rcMenu->winGetLayout()->runInit();
					rcMenu->winBringToTop();
					rcMenu->winHide(FALSE);



					rcMenu->winSetPosition(rc->mouseX, rc->mouseY);
					GameSpyRCMenuData *rcData = NEW GameSpyRCMenuData;
					rcData->m_id = profileID;
					rcData->m_nick.translate(nick);
					rcData->m_itemType = (isBuddy)?ITEM_BUDDY:((isRequest)?ITEM_REQUEST:ITEM_NONBUDDY);
					setUnignoreText(rcLayout, rcData->m_nick, rcData->m_id);
					rcMenu->winSetUserData((void *)rcData);
					TheWindowManager->winSetLoneWindow(rcMenu);
				}
				break;
			}
		// GeneralsX: A left click on a setting row of the Settings tab cycles it (GXFriendsSyncClick).
		// The selection is dropped again at once, so a second click on the same row is a click too, not a deselect.
		case GLM_SELECTED:
			{
				GameWindow *control = (GameWindow *)mData1;
				if (!s_gxMode || control == nullptr || listboxIgnore == nullptr || control != listboxIgnore)
					return MSG_IGNORED;
				const Int row = (Int)mData2;
				if (row < 0)
					break;
				const Int d = static_cast<Int>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(control, row, 0)));
				GadgetListBoxSetSelected(control, -1);
				if (gxIsSettingRow(d) && gxFriendsSyncClick(-d - 1))
					refreshIgnoreList();
				break;
			}

		case GBM_SELECTED:
			{
				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();

				if (controlID == buttonHideID)
				{
					// GeneralsX: The gx layout is not in overlayLayouts[]
					// - GameSpyCloseOverlay would find a null entry and the overlay would never
					// close. Its owner closes it, with the same runShutdown/destroy sequence.
					if (s_gxMode)
					{
						GXBuddyOverlayCloseByPlayer();	// EXIT and Esc: the player closed it, so it stays closed
						break;
					}
					GameSpyCloseOverlay( GSOVERLAY_BUDDY );
				}
				else if (controlID == radioButtonBuddiesID)
				{
					parentBuddies->winHide(FALSE);
					parentIgnore->winHide(TRUE);
				}
				else if (controlID == radioButtonIgnoreID)
				{
					parentBuddies->winHide(TRUE);
					parentIgnore->winHide(FALSE);
					refreshIgnoreList();
				}
				else if (controlID == buttonAddBuddyID)
				{
					/*
					UnicodeString uName = GadgetTextEntryGetText(textEntry);
					AsciiString aName;
					aName.translate(uName);
					if (!aName.isEmpty())
					{
						TheWOLBuddyList->requestBuddyAdd(aName);
					}
					GadgetTextEntrySetText(textEntry, UnicodeString::TheEmptyString);
					*/
				}
				else if (controlID == buttonDeleteBuddyID)
				{
					/*
					int selected;
					AsciiString selectedName = AsciiString::TheEmptyString;

					GadgetListBoxGetSelected(listbox, &selected);
					if (selected >= 0)
						selectedName = TheNameKeyGenerator->keyToName((NameKeyType)(int)GadgetListBoxGetItemData(listbox, selected));

					if (!selectedName.isEmpty())
					{
						TheWOLBuddyList->requestBuddyDelete(selectedName);
					}
					*/
				}
				break;
			}
		case GLM_DOUBLE_CLICKED:
			{
				/*
				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();
				if( controlID == listboxBuddyID )
				{
					int rowSelected = mData2;

					if (rowSelected >= 0)
					{
						UnicodeString buddyName;
						GameWindow *listboxWindow = TheWindowManager->winGetWindowFromId( parent, listboxBuddyID );

							// get text of buddy name
						buddyName = GadgetListBoxGetText( listboxWindow, rowSelected,0 );
						GPProfile buddyID = (GPProfile)GadgetListBoxGetItemData( listboxWindow, rowSelected, 0 );

						Int index = -1;
						gpGetBuddyIndex(TheGPConnection, buddyID, &index);
						if (index >= 0)
						{
							GPBuddyStatus status;
							gpGetBuddyStatus(TheGPConnection, rowSelected, &status);

							UnicodeString string;
							string.format(L"To join %s in %hs:", buddyName.str(), status.locationString);
							GameSpyAddText(string, GSCOLOR_DEFAULT);

							if (status.status == GP_CHATTING)
							{
								AsciiString location = status.locationString;
								AsciiString val;
								location.nextToken(&val, "/");
								location.nextToken(&val, "/");
								location.nextToken(&val, "/");

								string.format(L"  ???");
								if (!val.isEmpty())
								{
									Int groupRoom = atoi(val.str());
									if (TheGameSpyChat->getCurrentGroupRoomID() == groupRoom)
									{
										// already there
										string.format(L"  nothing");
										GameSpyAddText(string, GSCOLOR_DEFAULT);
									}
									else
									{
										GroupRoomMap *rooms = TheGameSpyChat->getGroupRooms();
										if (rooms)
										{
											Bool needToJoin = true;
											GroupRoomMap::iterator it = rooms->find(groupRoom);
											if (it != rooms->end())
											{
												// he's in a different room
												if (TheGameSpyChat->getCurrentGroupRoomID())
												{
													string.format(L"  leave group room");
													GameSpyAddText(string, GSCOLOR_DEFAULT);

													TheGameSpyChat->leaveRoom(GroupRoom);
												}
												else if (TheGameSpyGame->isInGame())
												{
													if (TheGameSpyGame->isGameInProgress())
													{
														string.format(L"  can't leave game in progress");
														GameSpyAddText(string, GSCOLOR_DEFAULT);
														needToJoin = false;
													}
													else
													{
														string.format(L"  leave game setup");
														GameSpyAddText(string, GSCOLOR_DEFAULT);

														TheGameSpyChat->leaveRoom(StagingRoom);
														TheGameSpyGame->leaveGame();
													}
												}
												if (needToJoin)
												{
													string.format(L"  join lobby %d", groupRoom);
													TheGameSpyChat->joinGroupRoom(groupRoom);
													GameSpyAddText(string, GSCOLOR_DEFAULT);
												}
											}
										}
									}
								}
							}
						}
						else
						{
							DEBUG_CRASH(("No buddy associated with that ProfileID"));
							GameSpyUpdateBuddyOverlay();
						}
					}
				}
				*/
				break;
			}

		default:
			return MSG_IGNORED;

	}

	return MSG_HANDLED;
}

WindowMsgHandledType PopupBuddyNotificationSystem( GameWindow *window, UnsignedInt msg,
														 WindowMsgData mData1, WindowMsgData mData2 )
{
	switch( msg )
	{
		case GWM_CREATE:
			{
				break;
			}

		case GWM_DESTROY:
			{
				break;
			}

		case GBM_SELECTED:
			{
				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();

				if (controlID == buttonNotificationID)
				{
					GameSpyOpenOverlay( GSOVERLAY_BUDDY );
				}
				break;
			}

		default:
			return MSG_IGNORED;

	}

	return MSG_HANDLED;
}

/*
static NameKeyType buttonAcceptBuddyID = NAMEKEY_INVALID;
static NameKeyType buttonDenyBuddyID = NAMEKEY_INVALID;
*/
static NameKeyType buttonAddID = NAMEKEY_INVALID;
static NameKeyType buttonDeleteID = NAMEKEY_INVALID;
static NameKeyType buttonPlayID = NAMEKEY_INVALID;
static NameKeyType buttonIgnoreID = NAMEKEY_INVALID;
static NameKeyType buttonStatsID = NAMEKEY_INVALID;
static NameKeyType buttonInviteID = NAMEKEY_INVALID;	///< made at runtime: retail's menus have no such button
// Window Pointers ------------------------------------------------------------------------
//static GameWindow *rCparent = nullptr;


//-------------------------------------------------------------------------------------------------
/** WOL Buddy Overlay Right Click menu callbacks */
//-------------------------------------------------------------------------------------------------
void WOLBuddyOverlayRCMenuInit( WindowLayout *layout, void *userData )
{
	AsciiString controlName;
	controlName.format("%s:ButtonAdd",layout->getFilename().str()+6);
	buttonAddID =  TheNameKeyGenerator->nameToKey( controlName );
	controlName.format("%s:ButtonDelete",layout->getFilename().str()+6);
	buttonDeleteID =  TheNameKeyGenerator->nameToKey( controlName );
	controlName.format("%s:ButtonPlay",layout->getFilename().str()+6);
	buttonPlayID =  TheNameKeyGenerator->nameToKey( controlName );
	controlName.format("%s:ButtonIgnore",layout->getFilename().str()+6);
	buttonIgnoreID =  TheNameKeyGenerator->nameToKey( controlName );
	controlName.format("%s:ButtonStats",layout->getFilename().str()+6);
	buttonStatsID =  TheNameKeyGenerator->nameToKey( controlName );
	buttonInviteID = TheNameKeyGenerator->nameToKey( "GXRCMenu:ButtonInvite" );
}

// GeneralsX @feature One more button for a retail right-click menu, cut from one it has: the same art, colours, font and size, so a
// menu with four entries looks like the three EA drew. Nothing in a .wnd or a .big changes.
static GameWindow *gxCloneRCButton( GameWindow *menu, GameWindow *from, NameKeyType id, const UnicodeString &text )
{
	if (menu == nullptr || from == nullptr)
		return nullptr;
	Int x, y, w, h;
	from->winGetPosition(&x, &y);
	from->winGetSize(&w, &h);
	WinInstanceData inst;
	inst.init();
	BitSet(inst.m_style, GWS_PUSH_BUTTON | GWS_MOUSE_TRACK);
	GameWindow *b = TheWindowManager->gogoGadgetPushButton(menu, WIN_STATUS_ENABLED | WIN_STATUS_IMAGE, x, y, w, h,
		&inst, from->winGetFont(), FALSE);
	if (b == nullptr)
		return nullptr;
	b->winSetWindowId((Int)id);
	b->winSetOwner(from->winGetOwner());
	WinInstanceData *to = b->winGetInstanceData();
	const WinInstanceData *src = from->winGetInstanceData();
	for (Int i = 0; i < MAX_DRAW_DATA; ++i)
	{
		to->m_enabledDrawData[i]  = src->m_enabledDrawData[i];
		to->m_disabledDrawData[i] = src->m_disabledDrawData[i];
		to->m_hiliteDrawData[i]   = src->m_hiliteDrawData[i];
	}
	to->m_enabledText  = src->m_enabledText;
	to->m_disabledText = src->m_disabledText;
	to->m_hiliteText   = src->m_hiliteText;
	to->m_imageOffset  = src->m_imageOffset;
	GadgetButtonSetText(b, text);
	return b;
}

// GeneralsX @feature The menu's visible buttons from the top in one order, with the gaps of the hidden ones closed and the frame cut or
// grown to fit. The pitch and the margin are the layout's own, read off its first two buttons.
static void gxStackRCButtons( GameWindow *menu )
{
	const NameKeyType order[] = { buttonAddID, buttonStatsID, buttonInviteID, buttonPlayID, buttonDeleteID, buttonIgnoreID };
	enum { GX_RC_BUTTONS = sizeof(order) / sizeof(order[0]) };
	GameWindow *win[GX_RC_BUTTONS];
	Int n = 0;
	Int pad = -1, second = -1, h = 0, x = 0;
	for (GameWindow *c = menu->winGetChild(); c != nullptr; c = c->winGetNext())
	{
		Int cx, cy, cw, ch;
		c->winGetPosition(&cx, &cy);
		c->winGetSize(&cw, &ch);
		if (pad < 0 || cy < pad)
		{
			second = pad;
			pad = cy;
			x = cx;
			h = ch;
		}
		else if (cy > pad && (second < 0 || cy < second))
			second = cy;
	}
	if (pad < 0)
		return;
	const Int pitch = (second > pad) ? second - pad : h + h / 5;
	for (Int i = 0; i < GX_RC_BUTTONS; ++i)
	{
		GameWindow *b = TheWindowManager->winGetWindowFromId(menu, order[i]);
		if (b != nullptr && !BitIsSet(b->winGetStatus(), WIN_STATUS_HIDDEN))
			win[n++] = b;
	}
	if (n == 0)
		return;
	for (Int i = 0; i < n; ++i)
		win[i]->winSetPosition(x, pad + i * pitch);
	Int mw, mh;
	menu->winGetSize(&mw, &mh);
	menu->winSetSize(mw, pad + (n - 1) * pitch + h + pad);
}
static void closeRightClickMenu(GameWindow *win)
{

	if(win)
	{
		// GeneralsX: Release the manager's lone-window claim BEFORE the
		// destroy. The menu was registered with winSetLoneWindow at creation; destroying it
		// directly (the transition-close path never goes through the manager's GGM_CLOSE
		// dispatch) left m_loneWindow pointing at freed memory, and the next mouse event
		// dereferenced it.
		//
		// RE-ENTRANT, and that is why the guard exists: winSetLoneWindow SENDS GGM_CLOSE to the
		// current lone window before clearing it, and this file's GGM_CLOSE handler calls right
		// back into here - it would recurse until the stack died. The guard lets the inner call
		// return immediately; the outer one then completes the release and the destroy.
		static Bool s_closing = FALSE;
		if (s_closing)
			return;
		s_closing = TRUE;
		TheWindowManager->winSetLoneWindow(nullptr);
		s_closing = FALSE;

		// GeneralsX: A menu dismissed without a click still holds its
		// payload - the historical GameSpy path leaked it here. Freed by the DERIVED type after
		// the sentinel check: the base has no virtual dtor.
		GameSpyRCMenuData *lingering = (GameSpyRCMenuData *)win->winGetUserData();
		if (lingering)
		{
			win->winSetUserData(nullptr);
			if (lingering->m_id == (GPProfile)GX_RC_PROFILE_SENTINEL)
				delete static_cast<GXRCMenuData *>(lingering);
			else
				delete lingering;
		}

		WindowLayout *winLay = win->winGetLayout();
		if(!winLay)
			return;
		winLay->destroyWindows();
		deleteInstance(winLay);
		winLay = nullptr;

	}
}

// GeneralsX: The one gx way to open an RC menu, from either listbox and
// (later) the lobby roster. Mirrors the GameSpy creation sites exactly - runInit, bring to top,
// screen-edge clamp - then diverges where gx must: the Stats and Play buttons are hidden (no
// stats service exists here, and Play is a stub even upstream), the Ignore button's label is
// flipped from the LOCAL store's answer, and the payload is the sentinel-tagged gx type.
static void gxOpenRCMenu( const char *layoutName, Int gxKind, const char *id, Int slot,
						  UnicodeString nickWide, Int mouseX, Int mouseY, RCItemType itemType,
						  Bool flipIgnoreLabel )
{
	// Close any menu already open FIRST. winSetLoneWindow below synchronously closes the previous
	// lone window, and that menu's GWM_DESTROY nulls the shared rcMenu - which would throw away
	// the handle to the menu being created here, leaving it open and unclosable.
	if (rcMenu != nullptr)
		closeRightClickMenu(rcMenu);

	WindowLayout *rcLayout = TheWindowManager->winCreateLayout(layoutName);
	if (rcLayout == nullptr)
		return;
	rcMenu = rcLayout->getFirstWindow();
	rcMenu->winGetLayout()->runInit();
	rcMenu->winBringToTop();
	rcMenu->winHide(FALSE);

	// runInit refreshed the file-static button ids for THIS layout.
	GameWindow *hideMe = TheWindowManager->winGetWindowFromId(rcMenu, buttonStatsID);
	if (hideMe)
	{
		// GeneralsX: EXCEPT ON THE PLAYER'S OWN ROW. RCLocalPlayerMenu.wnd
		// has exactly one control, ButtonStats (measured: extracted from stock WindowZH.big), so
		// hiding it there would open an empty box. There is no stats service to point it at, and
		// the one thing a player can do to themselves here is sign out - so it keeps EA's button,
		// art, size and position, and only its words change. Relabelling is a runtime text set:
		// no layout is edited, so there is no data rollout and dataID does not move.
		// GeneralsX @feature ...AND ON SOMEBODY ELSE'S LOBBY ROW, where it is Whisper: the command goes into the lobby's own
		// chat box. In the friends list there is already a box to write in.
		if (gxKind == GXRCMenuData::SELF)
			GadgetButtonSetText(hideMe, TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXSignOut", L"Sign Out"));
		else if (gxKind == GXRCMenuData::BY_SLOT && GXRelayLobbyIsActive())
			GadgetButtonSetText(hideMe, TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXWhisper", L"Whisper"));
		else
			hideMe->winHide(TRUE);
	}
	hideMe = TheWindowManager->winGetWindowFromId(rcMenu, buttonPlayID);
	if (hideMe)
		hideMe->winHide(TRUE);

	// GeneralsX @feature The words say what the button does to whom: retail's "Add" and "Delete" sat under a heading this menu does not
	// have, and its request menu wrote ACCEPT over Reject.
	const Bool friendMenu = strcmp(layoutName, "Menus/RCBuddiesMenu.wnd") == 0;
	GameWindow *label = TheWindowManager->winGetWindowFromId(rcMenu, buttonAddID);
	if (label != nullptr && strcmp(layoutName, "Menus/RCNonBuddiesMenu.wnd") == 0)
		GadgetButtonSetText(label, TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXAddFriend", L"Add Friend"));
	const Bool requestMenu = strcmp(layoutName, "Menus/RCBuddyRequestMenu.wnd") == 0;
	if (label != nullptr && requestMenu)
		GadgetButtonSetText(label, TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXAcceptFriend", L"Accept"));
	label = TheWindowManager->winGetWindowFromId(rcMenu, buttonDeleteID);
	if (label != nullptr && friendMenu)
		GadgetButtonSetText(label, TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXRemoveFriend", L"Remove"));
	else if (label != nullptr && requestMenu)
		GadgetButtonSetText(label, TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXDeclineFriend", L"Decline"));

	// Invite, for friends: from a lobby row it creates the game first; from the friends list only while in one.
	if (friendMenu && ((gxKind == GXRCMenuData::BY_SLOT && slot > 0 && GXRelayLobbyIsActive())
			|| (gxKind == GXRCMenuData::BY_ID && GXRelayCanInviteFriend(id))))
		gxCloneRCButton(rcMenu, TheWindowManager->winGetWindowFromId(rcMenu, buttonIgnoreID), buttonInviteID,
			TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXInvite", L"Invite"));

	// A row of the relay's block list (the Settings tab): Unblock is the one thing to do to an account known only by its handle.
	if (gxKind == GXRCMenuData::BY_HANDLE)
	{
		const NameKeyType others[] = { buttonAddID, buttonDeleteID, buttonStatsID, buttonPlayID, buttonInviteID };
		for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); ++i)
		{
			GameWindow *w = TheWindowManager->winGetWindowFromId(rcMenu, others[i]);
			if (w != nullptr)
				w->winHide(TRUE);
		}
	}

	// Nobody to act on (WOLLobbyMenu's right-click handler says why): the menu opens, greyed.
	if (gxKind == GXRCMenuData::BY_SLOT && slot <= 0)
	{
		for (GameWindow *c = rcMenu->winGetChild(); c != nullptr; c = c->winGetNext())
			c->winEnable(FALSE);
	}

	gxStackRCButtons(rcMenu);
	ICoord2D rcSize, rcPos;
	rcMenu->winGetSize(&rcSize.x, &rcSize.y);
	rcPos.x = mouseX;
	rcPos.y = mouseY;
	if(mouseX + rcSize.x > TheDisplay->getWidth())
		rcPos.x = TheDisplay->getWidth() - rcSize.x;
	if(mouseY + rcSize.y > TheDisplay->getHeight())
		rcPos.y = TheDisplay->getHeight() - rcSize.y;
	rcMenu->winSetPosition(rcPos.x, rcPos.y);


	// The label helper: same control lookup as setUnignoreText. The caller answers the "is this
	// one blocked" question from whichever store owns the row - the id store for BY_ID rows, the
	// session slot bookkeeping for roster rows, the relay's list for both - because only the caller knows which applies.
	// GeneralsX: Retail's Ignore is Block here, on every menu: the local ignore plus the relay's block.
	{
		AsciiString controlName;
		controlName.format("%s:ButtonIgnore", rcLayout->getFilename().str()+6);
		GameWindow *win = TheWindowManager->winGetWindowFromId(rcLayout->getFirstWindow(),
			TheNameKeyGenerator->nameToKey( controlName ));
		if (win)
			GadgetButtonSetText(win, flipIgnoreLabel ? TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXUnblock", L"Unblock")
				: TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBlock", L"Block"));
	}

	GXRCMenuData *rcData = NEW GXRCMenuData;
	rcData->m_gxKind = (GXRCMenuData::Kind)gxKind;
	if (id != NULL)
		strlcpy(rcData->m_gxId, id, sizeof(rcData->m_gxId));
	rcData->m_gxSlot = slot;
	if (gxKind == GXRCMenuData::BY_SLOT)
		strlcpy(rcData->m_gxHandle, GXRelayPeerHandle(slot), sizeof(rcData->m_gxHandle));
	if (gxKind == GXRCMenuData::BY_HANDLE)
	{
		rcData->m_gxId[0] = '\0';		// `id` was the handle
		strlcpy(rcData->m_gxHandle, id != NULL ? id : "", sizeof(rcData->m_gxHandle));
	}
	rcData->m_nick.translate(nickWide);
	rcData->m_itemType = requestMenu ? ITEM_REQUEST : itemType;
	rcMenu->winSetUserData((void *)rcData);
	TheWindowManager->winSetLoneWindow(rcMenu);
}

// GeneralsX: Close whatever RC menu is open. The menus are independent
// lone-window layouts - a roster menu can exist while the overlay itself is closed - so screen
// transitions must close them EXPLICITLY or a menu survives above the next screen, holding a
// payload whose slot no longer means anything. rcMenu is nulled by
// the GWM_DESTROY the destruction raises.
void GXBuddyCloseRCMenu( void )
{
	if (rcMenu != nullptr)
		closeRightClickMenu(rcMenu);
}

// GeneralsX: The lobby roster's way in - see GUICallbacks.h. The
// snapshot arrives as the RAW roster nick and is carried into the payload verbatim; roster nicks
// are GXNICK tokens (seven-bit), so the ascii/wide round trip here is lossless.
void GXBuddyOpenRosterRCMenu( const char *layoutName, Int slot, const AsciiString &nickSnapshot,
							  Int mouseX, Int mouseY, Bool flipIgnoreLabel )
{
	UnicodeString wide;
	wide.translate(nickSnapshot);
	gxOpenRCMenu(layoutName, GXRCMenuData::BY_SLOT, NULL, slot, wide, mouseX, mouseY,
		ITEM_NONE, flipIgnoreLabel);
}

// GeneralsX: The player's own roster row - see GUICallbacks.h.
// EA's own "this is me" menu, which the GameSpy lobby opened for the local player and the relay
// lobby never opened at all. No id, no slot: SELF acts only on this player's own sign-in.
void GXBuddyOpenSelfRCMenu( Int mouseX, Int mouseY )
{
	gxOpenRCMenu("Menus/RCLocalPlayerMenu.wnd", GXRCMenuData::SELF, NULL, 0, UnicodeString::TheEmptyString,
		mouseX, mouseY, ITEM_NONE, FALSE);
}

void RequestBuddyAdd(Int profileID, AsciiString nick)
{
	// request to add a buddy
	BuddyRequest req;
	req.buddyRequestType = BuddyRequest::BUDDYREQUEST_ADDBUDDY;
	req.arg.addbuddy.id = profileID;
	UnicodeString buddyAddstr;
	buddyAddstr = TheGameText->fetch("GUI:BuddyAddReq");
	wcslcpy(req.arg.addbuddy.text, buddyAddstr.str(), MAX_BUDDY_CHAT_LEN);
	TheGameSpyBuddyMessageQueue->addRequest(req);

	// GeneralsX: Neither invite label is in the game's own tables, so a plain fetch() fell back to the loaded
	// map's map.str (the buddy overlay opens in game), and both texts are printf formats. Game tables only (a missing label is the
	// literal MISSING line, as before).
	UnicodeString s;
	Bool exists = TRUE;
	s.format(TheGameText->fetchGameOnly("Buddy:InviteSent", &exists));
	if (!exists)
	{
		// no string yet.  don't display.
		return;
	}

	// save message for future incarnations of the buddy window
	BuddyMessageList *messages = TheGameSpyInfo->getBuddyMessages();
	BuddyMessage message;
	message.m_timestamp = time(nullptr);
	message.m_senderID = 0;
	message.m_senderNick = "";
	message.m_recipientID = TheGameSpyInfo->getLocalProfileID();
	message.m_recipientNick = TheGameSpyInfo->getLocalBaseName();
	message.m_message.format(TheGameText->fetchGameOnly("Buddy:InviteSentToPlayer"), nick.str());

	// insert status into box
	messages->push_back(message);

	DEBUG_LOG(("Inserting buddy add request"));

	// put message on screen
	insertChat(message);

	// play audio notification
	AudioEventRTS buddyMsgAudio("GUIMessageReceived");
	if( TheAudio )
	{
		TheAudio->addAudioEvent( &buddyMsgAudio );
	}

	lastNotificationWasStatus = FALSE;
	numOnlineInNotification = 0;
	showNotificationBox(AsciiString::TheEmptyString, s);
}

WindowMsgHandledType WOLBuddyOverlayRCMenuSystem( GameWindow *window, UnsignedInt msg, WindowMsgData mData1, WindowMsgData mData2 )
{

	switch( msg )
	{

		case GWM_CREATE:
			{

				break;
			}

		case GWM_DESTROY:
			{
				// Destruction is deferred: by now the pointer can be the menu that replaced this one.
				if (rcMenu == window)
					rcMenu = nullptr;
				break;
			}

		case GGM_CLOSE:
			{
				closeRightClickMenu(window);
				//rcMenu = nullptr;
				break;
			}


		case GBM_SELECTED:
			{
				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();
				GameSpyRCMenuData *rcData = (GameSpyRCMenuData*)window->winGetUserData();
				if(!rcData)
					break;

				// GeneralsX: gx payloads discriminate on the sentinel
				// BEFORE any use of the GameSpy fields, and are deleted as their DERIVED type -
				// the base has no virtual dtor. Every action routes through the one shared seam
				// (GXRelayRunSocialCommand) so the format checks, error strings and refusals stay
				// in relayHandleSocialCommand; the id came from the store, so the taxonomy holds:
				// only id-keyed rows ever reach an id-keyed mutation. BY_SLOT actions arrive with
				// the card exchange.
				if (rcData->m_id == (GPProfile)GX_RC_PROFILE_SENTINEL)
				{
					GXRCMenuData *gx = static_cast<GXRCMenuData *>(rcData);
					window->winSetUserData(nullptr);

					Bool acted = FALSE;
					AsciiString line;
					if (gx->m_gxKind == GXRCMenuData::BY_ID && gx->m_gxId[0] != '\0')
					{
						if (controlID == buttonDeleteID)
							line.format("/remove %s", gx->m_gxId);
						else if (controlID == buttonIgnoreID)
							line.format(gxIdBlocked(gx->m_gxId) ? "/unignore %s" : "/ignore %s", gx->m_gxId);
						else if (controlID == buttonAddID)
							line.format("/add %s %s", gx->m_gxId, gx->m_nick.str());
						else if (controlID == buttonInviteID)
							acted = GXRelayInviteFriend(gx->m_gxId);
					}
					else if (gx->m_gxKind == GXRCMenuData::BY_HANDLE)
					{
						UnicodeString name;
						name.translate(gx->m_nick);
						if (controlID == buttonIgnoreID)
							acted = GXRelayUnblockHandle(gx->m_gxHandle, name);
					}
					else if (gx->m_gxKind == GXRCMenuData::SELF)
					{
						// GeneralsX: Sign Out. NOTHING IS DONE HERE: this
						// only asks the lobby to show its confirmation, next frame, once this menu is
						// gone. Opening a message box from inside another window's callback is the
						// wedge MainMenu.cpp documents (a stranded modal, every button dead), and
						// signing out without asking would be the one irreversible click on a menu
						// whose other entries all undo.
						if (controlID == buttonStatsID)
							GXLobbyAskSignOut();
					}
					else if (gx->m_gxKind == GXRCMenuData::BY_SLOT && gx->m_gxSlot > 0)
					{
						// The slot semantics - offer, accept, decline, ignore, remove-by-resolved-
						// id - live with the latches in WOLLobbyMenu.cpp. m_nick is the snapshot
						// the menu was opened with; the action revalidates it against the roster.
						Int act = -1;
						if (controlID == buttonAddID)
							act = GX_RC_ACT_ADD;
						else if (controlID == buttonDeleteID)
							act = GX_RC_ACT_DELETE;
						else if (controlID == buttonIgnoreID)
							act = GX_RC_ACT_IGNORE;
						else if (controlID == buttonStatsID)
							act = GX_RC_ACT_WHISPER;
						else if (controlID == buttonInviteID)
							act = GX_RC_ACT_INVITE;
						if (gx->m_itemType == ITEM_REQUEST)
							act = (act == GX_RC_ACT_ADD) ? GX_RC_ACT_ACCEPT : (act == GX_RC_ACT_DELETE) ? GX_RC_ACT_DECLINE : act;
						if (act >= 0)
							acted = GXRelayCardAction(act, gx->m_gxSlot, gx->m_nick, gx->m_gxHandle);
					}
					delete gx;

					if (!line.isEmpty())
						acted = GXRelayRunSocialCommand(line) || acted;
					// ONLY when the overlay is actually open. A roster right-click opens these
					// same menus with the overlay closed, and s_gxMode is set only by
					// GXBuddyOverlayOpen - so refreshing unconditionally would take
					// updateBuddyInfo's GameSpy branch and dereference the buddy queue the relay
					// path never creates. The lobby's own list is redrawn by the seam's callees.
					if ((acted || !line.isEmpty()) && s_gxMode)
					{
						updateBuddyInfo();
						refreshIgnoreList();
					}
					closeRightClickMenu(window);
					break;
				}

				DEBUG_ASSERTCRASH(rcData, ("WOLBuddyOverlayRCMenuSystem GBM_SELECTED:: we're attempting to read the GameSpyRCMenuData from the window, but the data's not there"));
				GPProfile profileID = rcData->m_id;
				AsciiString nick = rcData->m_nick;

				Bool isBuddy = false, isRequest = false;
				Bool isGameSpyUser = profileID > 0;
				if (rcData->m_itemType == ITEM_BUDDY)
					isBuddy = TRUE;
				else if (rcData->m_itemType == ITEM_REQUEST)
					isRequest = TRUE;

				delete rcData;
				rcData = nullptr;

				window->winSetUserData(nullptr);
				//DEBUG_ASSERTCRASH(profileID > 0, ("Bad profile ID in user data!"));

				if( controlID == buttonAddID )
				{
					if(!isGameSpyUser)
						break;
					DEBUG_LOG(("ButtonAdd was pushed"));
					if (isRequest)
					{
						// ok the request
						BuddyRequest req;
						req.buddyRequestType = BuddyRequest::BUDDYREQUEST_OKADD;
						req.arg.profile.id = profileID;
						TheGameSpyBuddyMessageQueue->addRequest(req);

						BuddyInfoMap *m = TheGameSpyInfo->getBuddyRequestMap();
						m->erase( profileID );
						// if the profile ID is not from a buddy and we're okaying his request, then
						// request to add him to our list automatically CLH 2-18-03
						if(!TheGameSpyInfo->isBuddy(profileID))
						{
							RequestBuddyAdd(profileID, nick);
						}
						updateBuddyInfo();
					}
					else if (!isBuddy)
					{
						RequestBuddyAdd(profileID, nick);
					}
				}
				else if( controlID == buttonDeleteID )
				{
					if(!isGameSpyUser)
						break;
					if (isBuddy)
					{
						// delete the buddy
						BuddyRequest req;
						req.buddyRequestType = BuddyRequest::BUDDYREQUEST_DELBUDDY;
						req.arg.profile.id = profileID;
						TheGameSpyBuddyMessageQueue->addRequest(req);
					}
					else
					{
						// delete the request
						BuddyRequest req;
						req.buddyRequestType = BuddyRequest::BUDDYREQUEST_DENYADD;
						req.arg.profile.id = profileID;
						TheGameSpyBuddyMessageQueue->addRequest(req);
						BuddyInfoMap *m = TheGameSpyInfo->getBuddyRequestMap();
						m->erase( profileID );
					}
					BuddyInfoMap *buddies = (isBuddy)?TheGameSpyInfo->getBuddyMap():TheGameSpyInfo->getBuddyRequestMap();
					buddies->erase(profileID);
					updateBuddyInfo();
					DEBUG_LOG(("ButtonDelete was pushed"));
					PopulateLobbyPlayerListbox();
				}
				else if( controlID == buttonPlayID )
				{
					DEBUG_LOG(("buttonPlayID was pushed"));
				}
				else if( controlID == buttonIgnoreID )
				{
					DEBUG_LOG(("%s is isGameSpyUser %d", nick.str(), isGameSpyUser));
					if( isGameSpyUser )
					{
						if(TheGameSpyInfo->isSavedIgnored(profileID))
						{
							TheGameSpyInfo->removeFromSavedIgnoreList(profileID);
						}
						else
						{
							TheGameSpyInfo->addToSavedIgnoreList(profileID, nick);
						}
					}
					else
					{
						if(TheGameSpyInfo->isIgnored(nick))
						{
							TheGameSpyInfo->removeFromIgnoreList(nick);
						}
						else
						{
							TheGameSpyInfo->addToIgnoreList(nick);
						}
					}
					updateBuddyInfo();
					refreshIgnoreList();
					// repopulate our player listboxes now
					PopulateLobbyPlayerListbox();
				}
				else if( controlID == buttonStatsID )
				{
					DEBUG_LOG(("buttonStatsID was pushed"));
					GameSpyCloseOverlay(GSOVERLAY_PLAYERINFO);
					SetLookAtPlayer(profileID,nick );
					GameSpyOpenOverlay(GSOVERLAY_PLAYERINFO);
					PSRequest req;
					req.requestType = PSRequest::PSREQUEST_READPLAYERSTATS;
					req.player.id = profileID;
					TheGameSpyPSMessageQueue->addRequest(req);
				}
				closeRightClickMenu(window);
				break;
			}
		default:
			return MSG_IGNORED;

	}
	return MSG_HANDLED;
}


void setUnignoreText( WindowLayout *layout, AsciiString nick, GPProfile id)
{
	AsciiString controlName;
	controlName.format("%s:ButtonIgnore",layout->getFilename().str()+6);
	NameKeyType ID =  TheNameKeyGenerator->nameToKey( controlName );
	GameWindow *win = TheWindowManager->winGetWindowFromId(layout->getFirstWindow(), ID);
	if(win)
	{
		if(TheGameSpyInfo->isSavedIgnored(id) || TheGameSpyInfo->isIgnored(nick))
			GadgetButtonSetText(win, TheGameText->fetch("GUI:Unignore"));
	}
}

void refreshIgnoreList()
{
	// GeneralsX: gx: THE SETTINGS TAB (retail's Ignore tab, same listbox, its two columns: label |
	// value, as the friends tab's name | status, so nothing wraps). Four rows - who may send you direct messages, friend
	// requests on or off, who may invite you, whispers while you play - with what the RELAY confirmed, "..." while a change is
	// unanswered; a left click cycles one (WOLBuddyOverlaySystem, GLM_SELECTED). With no confirmed value (signed out, 'auth',
	// outside the lobby, a relay without set1, no answer) the value is blank and a note row says why - never an endless "...".
	// Then BLOCKED <n> in the friends tab's lavender and the blocked: on a set1 relay the relay's list and the blocks still on
	// their way ("..."), right-click -> Unblock; anywhere else the local ignores. Every name is looked up by HANDLE (the
	// relay-wide list first) and never shows any part of an id, which is a credential (gxBlockedName).
	if (s_gxMode)
	{
		if (listboxIgnore == nullptr)
			return;
		const Int view = gxSettingsView();
		const GXFriendsSettings::Model &m = s_sync.model;
		const Bool live = view == GXSV_LIVE;

		// The blocked rows: (handle, still on its way), and beside each the local ignore's id when it is THIS DEVICE's ("" for
		// a row of the relay's). Live: the relay's list, then wanted blocks it does not show yet, then every local ignore the
		// relay does not list - one it refused ('full', 'bad') or without a handle: still enforced here, so shown, marked so,
		// and unblocked here (c2 P2). Elsewhere: the local ignores.
		std::vector<std::pair<std::string, Bool> > rows;
		std::vector<std::string> rowIds;
		if (live)
		{
			for (size_t i = 0; i < m.blocks.size(); ++i)
			{
				std::map<std::string, bool>::const_iterator w = m.want.find(m.blocks[i]);
				rows.push_back(std::make_pair(m.blocks[i], w != m.want.end() && !w->second));
				rowIds.push_back(std::string());
			}
			for (std::map<std::string, bool>::const_iterator w = m.want.begin(); w != m.want.end(); ++w)
				if (w->second && !m.blocked(w->first))
				{
					rows.push_back(std::make_pair(w->first, TRUE));
					rowIds.push_back(std::string());
				}
		}
		Int localRows = 0;
		for (Int i = 0; i < GXPlayerIdentity::getIgnoreCount() && localRows < GX_BUDDY_ROWS; ++i)
		{
			const char *id = GXPlayerIdentity::getIgnoreId(i);
			if (id == NULL || id[0] == '\0')
				continue;
			const std::string h = GXPlayerIdentity::getHandleOfId(id);
			if (live && GXFriendsSettings::isHandle(h) && (m.blocked(h) || m.want.count(h) != 0))
				continue;		// the relay's row above says it
			rows.push_back(std::make_pair(h, FALSE));
			rowIds.push_back(std::string(id));
			++localRows;
		}
		std::vector<UnicodeString> names;
		for (size_t i = 0; i < rows.size(); ++i)
			names.push_back(gxBlockedName(rows[i].first));

		// Rebuild ONLY when the rendered state would differ: the 1 Hz tick must not reset scroll under the player's mouse.
		AsciiString fingerprint;
		fingerprint.format("%d %s %s\n", view, m.settings.c_str(), m.pending.c_str());
		for (size_t i = 0; i < rows.size(); ++i)
		{
			AsciiString line;
			line.translate(names[i]);
			fingerprint.concat(rows[i].first.c_str());
			fingerprint.concat(rows[i].second ? '+' : ' ');
			// A local row by the id behind it, not only its kind: two rows that look alike must not keep a stale id for the
			// right-click (c3 P2). Held in memory here as in s_gxIgnoreRowId, never shown or logged.
			fingerprint.concat(rowIds[i].empty() ? "r" : rowIds[i].c_str());
			fingerprint.concat(line);
			fingerprint.concat('\n');
		}
		if (fingerprint == s_gxIgnoreFingerprint)
			return;
		s_gxIgnoreFingerprint = fingerprint;

		const Int keepTop = GadgetListBoxGetTopVisibleEntry(listboxIgnore);
		GadgetListBoxReset(listboxIgnore);
		s_gxBlockRowHandle.clear();
		const Int rowsNeeded = GXFriendsSettings::POSITIONS + 3 + (Int)rows.size();
		if (GadgetListBoxGetListLength(listboxIgnore) < rowsNeeded)
			GadgetListBoxSetListLength(listboxIgnore, rowsNeeded);

		const Color textOn = GameMakeColor(220, 220, 220, 255);
		const Color textQuiet = GameMakeColor(128, 128, 128, 255);
		const Color hdrColor = GameMakeColor(178, 183, 255, 255);	// the friends tab's section caps (updateBuddyInfo)
		const Color blockedColor = GameMakeColor(110, 110, 110, 255);	// the grey the player list uses for ignored rows
		auto add = [&]( const UnicodeString &text, Color color, Int data, const UnicodeString &value, Color valueColor )
		{
			const Int row = GadgetListBoxAddEntryText(listboxIgnore, text, color, -1, 0);
			if (row < 0)
				return false;
			if (!value.isEmpty())
				GadgetListBoxAddEntryText(listboxIgnore, value, valueColor, row, 1);
			// GeneralsX: 64-bit safe pointer cast, as elsewhere in this file
			GadgetListBoxSetItemData(listboxIgnore, reinterpret_cast<void *>(static_cast<intptr_t>(data)), row, 0);
			return true;
		};
		const UnicodeString none, asking(L"...");

		for (Int pos = 0; pos < GXFriendsSettings::POSITIONS; ++pos)
		{
			const GXFriendsSettings::Label rl = GXFriendsSettings::rowLabel(pos);
			const GXFriendsSettings::Label vl = GXFriendsSettings::valueLabel(pos, m.settings[pos]);
			const Bool changing = live && !m.pending.empty() && m.pending[pos] != m.settings[pos];
			UnicodeString value;
			if (view == GXSV_LOADING || changing)
				value = asking;
			else if (live)
				value = TheGameText->FETCH_OR_SUBSTITUTE(vl.key, vl.fallback);
			add(TheGameText->FETCH_OR_SUBSTITUTE(rl.key, rl.fallback), (live && !changing) ? textOn : textQuiet, -(pos + 1),
				value, (live && !changing) ? textOn : textQuiet);
		}
		if (view == GXSV_SIGNED_OUT)
			add(TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXSetSignIn", L"Sign in to change these"), textQuiet, 0, none, textQuiet);
		else if (view == GXSV_AWAY)
			add(TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXSetLobbyOnly", L"Change these in the online lobby"), textQuiet, 0, none, textQuiet);
		else if (view == GXSV_OLD_RELAY)
			add(TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXSetNeedsRelay", L"Needs a newer relay"), textQuiet, 0, none, textQuiet);
		else if (view == GXSV_NO_ANSWER)
			add(TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXSetNoAnswer", L"The relay did not answer"), textQuiet, 0, none, textQuiet);

		UnicodeString hdr;
		hdr.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXSetHdrBlocked", L"BLOCKED %d").str(), (Int)rows.size());
		add(hdr, hdrColor, 0, none, hdrColor);
		const UnicodeString thisDevice = TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBlockedHere", L"This device");
		Int shown = 0, local = 0;
		for (size_t i = 0; i < rows.size(); ++i)
		{
			// A relay row: Unblock BY_HANDLE (GX_BLOCK_ROW_BASE + its index in s_gxBlockRowHandle). A local one: BY_ID, its id
			// copied in (INDEX+1 into s_gxIgnoreRowId), and live, marked as this device's.
			Int data;
			UnicodeString value = rows[i].second ? asking : none;
			if (rowIds[i].empty())
			{
				data = GX_BLOCK_ROW_BASE + (Int)s_gxBlockRowHandle.size();
				s_gxBlockRowHandle.push_back(rows[i].first);
			}
			else
			{
				strlcpy(s_gxIgnoreRowId[local], rowIds[i].c_str(), sizeof(s_gxIgnoreRowId[0]));
				data = ++local;
				if (live)
					value = thisDevice;
			}
			if (!add(names[i], blockedColor, data, value, textQuiet))
				break;
			++shown;
		}
		if (shown == 0)
			add(TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXBlockedEmpty", L"Nobody blocked."), textQuiet, 0, none, textQuiet);
		const Int entries = GadgetListBoxGetNumEntries(listboxIgnore);
		GadgetListBoxSetTopVisibleEntry(listboxIgnore, (keepTop > 0 && keepTop < entries) ? keepTop : 0);
		return;
	}

	SavedIgnoreMap tempMap;
	tempMap = TheGameSpyInfo->returnSavedIgnoreList();
	SavedIgnoreMap::iterator it = tempMap.begin();
	GadgetListBoxReset(listboxIgnore);
	while(it != tempMap.end())
	{
		UnicodeString name;
		name.translate(it->second);
		Int pos = GadgetListBoxAddEntryText(listboxIgnore, name, GameMakeColor(255,100,100,255),-1);
		GadgetListBoxSetItemData(listboxIgnore, (void *)it->first,pos );
		++it;
	}
	IgnoreList tempList;
	tempList = TheGameSpyInfo->returnIgnoreList();
	IgnoreList::iterator iListIt = tempList.begin();
	while( iListIt != tempList.end())
	{
		AsciiString aName = *iListIt;
		UnicodeString name;
		name.translate(aName);
		Int pos = GadgetListBoxAddEntryText(listboxIgnore, name, GameMakeColor(255,100,100,255),-1);
		GadgetListBoxSetItemData(listboxIgnore, nullptr,pos );
		++iListIt;
	}

//
//	GPProfile profileID = 0;
//	PlayerInfoMap::iterator it = TheGameSpyInfo->getPlayerInfoMap()->find(aName);
//	if (it != TheGameSpyInfo->getPlayerInfoMap()->end())
//		profileID = it->second.m_profileID;

}

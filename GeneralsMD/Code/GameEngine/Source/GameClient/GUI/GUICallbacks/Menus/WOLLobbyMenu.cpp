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
// FILE: WOLLobbyMenu.cpp
// Author: Chris Huybregts, November 2001
// Description: WOL Lobby Menu
///////////////////////////////////////////////////////////////////////////////////////

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/GameEngine.h"
#include "Common/GameState.h"
#include "Common/MiniLog.h"
#include "Common/MultiplayerSettings.h"
#include "Common/PlayerTemplate.h"
#include "Common/CustomMatchPreferences.h"
#include "Common/version.h"
#include "Common/QuotedPrintable.h"		// UserName is stored quoted-printable; see GXApplyNickname
#include "GameClient/AnimateWindowManager.h"
#include "GameClient/MapUtil.h"
#include "GameClient/WindowLayout.h"
#include "GameClient/Gadget.h"
#include "GameClient/GameClient.h"
#include "GameClient/Shell.h"
#include "GameClient/ShellHooks.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/GadgetComboBox.h"
#include "GameClient/ChatRateLimit.h"
#include "GameClient/GXNickname.h"		// gxNormalizeNickname - see gxLobbySetNickname
#include "GameClient/GadgetListBox.h"
#include "GameClient/GadgetPushButton.h"		// GeneralsX: relabelling ButtonBuddy - see WOLLobbyMenuInit
#include "GameClient/GadgetSlider.h"
#include "GameClient/GadgetTextEntry.h"
#include "GameClient/GameText.h"
#include "GameClient/MessageBox.h"
#include "GameClient/Mouse.h"
#include "GameClient/Display.h"
#include "GameClient/DisplayString.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/CodeGui.h"			// CodeGuiTemplateFont / CodeGuiMapAuthoredRect: the Discord label sits in EA's 800x600 foot band
#include "GameClient/GadgetStaticText.h"
#include "GameClient/GameFont.h"
#include "GameClient/Image.h"
#include "GameClient/GadgetRadioButton.h"
#include <algorithm>
#include <vector>
#include "GameNetwork/GameSpyOverlay.h"
#include "GameClient/GameWindowTransitions.h"

#include "GameLogic/GameLogic.h"

#include "GameClient/LanguageFilter.h"
#include "GameNetwork/GameSpy/BuddyDefs.h"
#include "GameNetwork/GameSpy/GSConfig.h"
#include "GameNetwork/GameSpy/LadderDefs.h"
#include "GameNetwork/GameSpy/PeerDefs.h"
#include "GameNetwork/GameSpy/PeerThread.h"
#include "GameNetwork/GameSpy/PersistentStorageDefs.h"
#include "GameNetwork/GameSpy/PersistentStorageThread.h"
#include "GameNetwork/GameSpy/LobbyUtils.h"
#include "GameNetwork/RankPointValue.h"

// GeneralsX: Matchmaking. This screen is now also driven by our own relay - see the
// "relay lobby" block below.
#include "Common/OptionPreferences.h"
#include "GameClient/GUICallbacks.h"
#include "GameNetwork/LANAPI.h"
#include "GameNetwork/LANAPICallbacks.h"
#include "GameClient/GXFriendsKey.h"	// GXFriendsKeyOnline
#include "GameClient/GXFriendsPanel.h"	// GXFriendsPanel::statusOf - the Communicator's friend status
#include <set>
#include <string>
#include "GameClient/GXBuddyRCData.h"	// GX_RC_PEER_MAX
#include "GameNetwork/NetworkInterface.h"	// TheNetwork, for GXFriendsKeyHere
#include "GameNetwork/Transport.h"
#include "GameNetwork/GXRelaySay.h"

// GeneralsX: Friends and ignore. The store lives under GameClient/ and
// is not digested; see the long block by relayFriendIndexByNick for what it can and cannot do
// from this screen.
#include "GameClient/GXLobbyCommands.h"
#include "GameClient/GXRosterTone.h"
#include "GameClient/GXPlayerIdentity.h"
#include "GameClient/GXLoginFlow.h"
#include "GameClient/GXLobbyPresence.h"


// ==============================================================================================
// GeneralsX: Roster and chat come from the SHARED lobby room.
//
// This screen was always wired to a roster and a chat box; they were just wired to the WRONG room.
// SetUpOnlineLobbyLAN() enters Transport::getLocalHostRoom() - the room this client would HOST in -
// so the roster could only ever contain one member: you. Hence "I cannot see anyone until after a
// game": joining moves you into the host's room, and only then is anybody else in it.
//
// These adapters prefer TheGXLobbyPresence, which holds a membership in a room everyone shares, and
// fall back to TheLAN when it is not admitted. The fallback is not a nicety - it is what keeps a
// relay-less LAN game, and a client whose relay is unreachable, behaving exactly as it does today.
// ==============================================================================================
static inline Bool gxHaveLobbyPresence( void )
{
	return (TheGXLobbyPresence != NULL) && TheGXLobbyPresence->isAdmitted();
}

static Int gxLobbyRoster( UnsignedInt *outIps, Int maxIps )
{
	if (gxHaveLobbyPresence())
		return TheGXLobbyPresence->getRoster(outIps, maxIps);
	return (TheLAN != nullptr) ? TheLAN->getLobbyRoster(outIps, maxIps) : 0;
}

static const char *gxLobbyRosterNick( Int i )
{
	if (gxHaveLobbyPresence())
		return TheGXLobbyPresence->getRosterNick(i);
	return (TheLAN != nullptr) ? TheLAN->getLobbyRosterNick(i) : "";
}

static const char *gxLobbyRosterOS( Int i )
{
	if (gxHaveLobbyPresence())
		return TheGXLobbyPresence->getRosterOS(i);
	return (TheLAN != nullptr) ? TheLAN->getLobbyRosterOS(i) : "";
}

static const char *gxLobbyRosterRole( Int i )
{
	if (gxHaveLobbyPresence())
		return TheGXLobbyPresence->getRosterRole(i);
	return (TheLAN != nullptr) ? TheLAN->getLobbyRosterRole(i) : "";
}

static void gxLobbyRequestRoster( void )
{
	// The presence socket refreshes on its own 4 s timer, so an explicit request is a no-op there;
	// the LAN path still needs poking because its roster is request/reply.
	if (!gxHaveLobbyPresence() && TheLAN != nullptr)
		TheLAN->requestLobbyRoster();
}

static Bool gxLobbySendChat( const char *text )
{
	if (gxHaveLobbyPresence())
	{
		UnicodeString wide;
		wide.translate(AsciiString(text));
		return TheGXLobbyPresence->say(wide);
	}
	return (TheLAN != nullptr) ? TheLAN->sendLobbyChat(text) : FALSE;
}

static Bool gxLobbyTakeChat( char *outText, Int outSize, UnsignedInt *outSenderIp )
{
	if (outText == NULL || outSize <= 0)
		return FALSE;

	// Drain the shared room first, then the game room. Both, deliberately: a player sitting in a
	// game's setup screen still wants to see the lobby, and somebody browsing still wants to hear
	// the room they have joined. Neither queue starves the other - this returns one line per call
	// and the caller loops.
	if (gxHaveLobbyPresence())
	{
		UnicodeString wide;
		UnsignedInt from = 0;
		if (TheGXLobbyPresence->takeChat(wide, from))
		{
			AsciiString narrow;
			narrow.translate(wide);
			strncpy(outText, narrow.str(), outSize - 1);
			outText[outSize - 1] = '\0';
			if (outSenderIp != NULL)
				*outSenderIp = from;
			return TRUE;
		}
	}
	return (TheLAN != nullptr) ? TheLAN->takeLobbyChat(outText, outSize, outSenderIp) : FALSE;
}

// One normalised nickname goes to both senders: TheLAN->setLobbyNickname (filters to [A-Za-z0-9_.-], max 23) and
// TheGXLobbyPresence->setNickname (no filter). The relay silently refuses names outside NICK_RE, and the player
// then shows as "P3". Not fixed in Transport::sendRelayNickname (in the sim digest: a wire break).
// A refusal goes back through outNote; relayClaimPersistedNickname passes nullptr (no chat box yet).
static void gxLobbySetNickname( const char *name, UnicodeString *outRefusal )
{
	// ONCE, here, so the two senders below cannot disagree. gxNormalizeNickname empties `clean` on
	// FALSE, so an early return is the only path that can follow it.
	char clean[GX_RELAY_NICK_MAX + 1];
	if (!gxNormalizeNickname(name, clean, (Int)sizeof(clean)))
	{
		// Nothing survivable (all punctuation or empty): send nothing, the member keeps its old name.
		// Length is never why this fires: gxNormalizeNickname truncates and fails only when no character was accepted.
		// A clause appended to "You are now known as X"; not a printf format, so a translation cannot inject a %s.
		if (outRefusal != NULL)
		{
			*outRefusal = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayNickUnusable",
				L"- but not in the lobby list: there is nothing in that name it can use. A lobby name "
				L"takes letters, digits, underscore, dot and hyphen. "
				L"Try /nick <name> again with some of them.");
		}
		return;
	}

	// BOTH, always. The name has to be claimed in the shared room so other browsers see it, and in
	// the game room so the slot list does. Claiming only one is how a player ends up named in one
	// list and "P3" in the other.
	if (TheGXLobbyPresence != NULL)
		TheGXLobbyPresence->setNickname(AsciiString(clean));
	if (TheLAN != nullptr)
		TheLAN->setLobbyNickname(clean);
}

void refreshGameList( Bool forceRefresh = FALSE );
void refreshPlayerList( Bool forceRefresh = FALSE );

#ifdef DEBUG_LOGGING
#define PERF_TEST
static LogClass s_perfLog("Perf.txt");
#define PERF_LOG(x) s_perfLog.log x
#else // DEBUG_LOGGING
#define PERF_LOG(x)
#endif // DEBUG_LOGGING

// Defined in LanLobbyMenu.cpp. The LAN screens all declare it the same way; see the note in
// WOLLobbyMenuInit for why this screen has to clear it too.
extern Bool LANbuttonPushed;

// PRIVATE DATA ///////////////////////////////////////////////////////////////////////////////////
static Bool isShuttingDown = false;
static Bool buttonPushed = false;
static const char *nextScreen = nullptr;
static Bool raiseMessageBoxes = false;
static time_t gameListRefreshTime = 0;
// 3 s: at a 10 s sweep the browser showed stale slot counts for too long.
// The relay's REPLY_BUDGET_PER_SEC (relay.js, 1000 datagrams/s) is shared by every client on the port, so B browsers
// against G games spend B*G/interval of it. Transport::settleGameList() ends a sweep on silence.
static const time_t gameListRefreshInterval = 3000;
static time_t playerListRefreshTime = 0;
static const time_t playerListRefreshInterval = 5000;
// GeneralsX: The roster as it was last PAINTED - see gxLobbyRosterPrint
// and refreshPlayerList. The initial value is not load-bearing and no claim is made that a real roster
// cannot hash to it: the first paint is forced by `playerListRefreshTime == 0` regardless, and it is that
// arm, not this value, that guarantees the screen is drawn once before the print means anything.
static UnsignedInt s_playerListPrint = 0;

void setUnignoreText( WindowLayout *layout, AsciiString nick, GPProfile id);
static void doSliderTrack(GameWindow *control, Int val);
Bool DontShowMainMenu = FALSE;
enum { COLUMN_PLAYERNAME = 1 };

// window ids ------------------------------------------------------------------------------
static NameKeyType parentWOLLobbyID = NAMEKEY_INVALID;
static NameKeyType buttonBackID = NAMEKEY_INVALID;
static NameKeyType buttonHostID = NAMEKEY_INVALID;
static NameKeyType buttonRefreshID = NAMEKEY_INVALID;
static NameKeyType buttonJoinID = NAMEKEY_INVALID;
static NameKeyType buttonBuddyID = NAMEKEY_INVALID;
static NameKeyType buttonEmoteID = NAMEKEY_INVALID;
static NameKeyType textEntryChatID = NAMEKEY_INVALID;
static NameKeyType listboxLobbyPlayersID = NAMEKEY_INVALID;
static NameKeyType listboxLobbyChatID = NAMEKEY_INVALID;
static NameKeyType comboLobbyGroupRoomsID = NAMEKEY_INVALID;
//static NameKeyType // sliderChatAdjustID = NAMEKEY_INVALID;

// Window Pointers ------------------------------------------------------------------------
static GameWindow *parentWOLLobby = nullptr;

// GeneralsX: "Issues? Discord: whattheactualfu" - always on, bottom-right of the Online lobby
// Drawn the way the main menu's "Generals Vanguard" mark is (MainMenu.cpp initLabelVersion): the
// LabelSmall template face with a black border, a static text that takes no input. IN CODE, not in
// Generals.csf nor a .wnd: a string-table or layout change re-ships the data tier (~243 MB). It lives in the foot
// band below the lobby's gadget frame, which no list, chat box or button reaches (GadgetParent ends at 564,
// ButtonBack at 552) - right-aligned from the measured text and the display width, so it is in the corner at
// 800x600, 1080p and 1440p alike. WHERE in the band (measured's frames, 23/11/2026,
// finding): the shell art draws a ruler - a bright line with tick marks - across the band at authored y 571-576,
// and EA's version-line band (560-578) put this label's baseline right on it, so it read struck through. The only
// dark rows above the ruler (552-558, 560-563) are 6-7 px tall, under the text's ~11, so the label sits fully BELOW
// the ruler instead, authored 577-595: plain terrain under a faint grid, 4 px clear of the tick line and of the
// bottom edge at 800x600, 8 and 15 px at 1080p.
static GameWindow *s_gxDiscordLabel = nullptr;

static void gxDiscordLabelCreate( GameWindow *parent )
{
	if (s_gxDiscordLabel != nullptr || parent == nullptr || TheWindowManager == nullptr || TheDisplay == nullptr
		|| TheDisplayStringManager == nullptr)
		return;

	const UnicodeString text(L"Issues? Discord: whattheactualfu");
	GameFont *font = CodeGuiTemplateFont("LabelSmall");
	if (font == nullptr)
		font = TheWindowManager->winFindFont("Arial", 8, FALSE);
	// GeneralsX: bold, in Discord's colour. The bold cut of the same face at the
	// same size, the way the lobby's presence headers get theirs (gxPresUiInit), so the label's weight follows the layout
	// scale with the template. Measured BEFORE the probe below: the bold cut is wider.
	if (font != nullptr && TheFontLibrary != nullptr)
	{
		GameFont *bold = TheFontLibrary->getFont(font->nameString, font->pointSize, TRUE);
		if (bold != nullptr)
			font = bold;
	}

	Int textW = 0, textH = 0;
	DisplayString *probe = TheDisplayStringManager->newDisplayString();
	if (probe == nullptr)
		return;
	probe->setFont(font);
	probe->setText(text);
	probe->getSize(&textW, &textH);
	TheDisplayStringManager->freeDisplayString(probe);
	if (textW <= 0 || textH <= 0)
		return;

	// The band and the right margin, mapped from 800x600 as the parser maps a top-level control: y and height are
	// the rows below the ruler (577-595, see above), the margin is 8 authored px, so the label keeps its place at
	// every size.
	Int bandX, bandY, margin, bandH;
	CodeGuiMapAuthoredRect(0, 577, 8, 595, &bandX, &bandY, &margin, &bandH);
	// A static text word-wraps at its width less 10 (GadgetStaticText.cpp, the same rule the untrusted-line
	// fitter mirrors), so the gadget is the text plus that slack plus a 2 px margin each side; the slack sits past
	// the text's right end, so x is placed from the TEXT's right edge, not the gadget's. Measured 23/11/2026: a
	// gadget of text + 4 wrapped the label onto two lines and clipped both.
	const Int pad = 2;
	const Int wrapSlack = 10;
	const Int width = textW + wrapSlack + 2 * pad;
	const Int height = (bandH > textH) ? bandH : textH;
	const Int x = TheDisplay->getWidth() - margin - pad - textW - pad;
	const Int y = bandY + (bandH - height) / 2;

	WinInstanceData instData;
	TextData textData;
	instData.init();
	memset(&textData, 0, sizeof(textData));
	textData.centered = FALSE;
	textData.centeredVertically = TRUE;
	textData.leftMargin = pad;
	textData.topMargin = 0;
	instData.m_style = GWS_STATIC_TEXT;
	instData.m_textLabelString = "GXDiscordLabel";

	s_gxDiscordLabel = TheWindowManager->gogoGadgetStaticText(parent, WIN_STATUS_ENABLED | WIN_STATUS_NO_INPUT,
		x, y, width, height, &instData, &textData, font, FALSE);
	if (s_gxDiscordLabel == nullptr)
		return;
	// Discord Blurple is #5865F2 (discord.com/branding). Measured's 1080p lobby frame (23/11/2026): the foot
	// band under the label averages (25,25,39), and pure Blurple on it is 3.77:1 - under the 4.5:1 a line this small
	// needs, 3.2:1 on the band's brighter patches. #7984F5 is Blurple 20% toward white, hue kept (the brand kit's only
	// published tint, Light Blurple #E0E3FF, is near white and no longer reads as Discord): 5.3:1 on the band, 4.5:1 on
	// its brightest patches, with the same black border the version line has. Full alpha: the white mark's 240 was a
	// softening the colour does not want.
	s_gxDiscordLabel->winSetEnabledTextColors(GameMakeColor(0x79, 0x84, 0xF5, 255), GameMakeColor(0, 0, 0, 255));
	s_gxDiscordLabel->winSetDisabledTextColors(GameMakeColor(192, 192, 192, 255), GameMakeColor(64, 64, 64, 255));
	GadgetStaticTextSetText(s_gxDiscordLabel, text);
}

static void gxDiscordLabelDestroy( void )
{
	if (s_gxDiscordLabel == nullptr)
		return;
	TheWindowManager->winDestroy(s_gxDiscordLabel);
	s_gxDiscordLabel = nullptr;
}
static GameWindow *buttonBack = nullptr;
static GameWindow *buttonHost = nullptr;
static GameWindow *buttonRefresh = nullptr;
static GameWindow *buttonJoin = nullptr;
static GameWindow *buttonBuddy = nullptr;
static GameWindow *buttonEmote = nullptr;
static GameWindow *textEntryChat = nullptr;
static GameWindow *listboxLobbyPlayers = nullptr;
static GameWindow *listboxLobbyChat = nullptr;
static GameWindow *comboLobbyGroupRooms = nullptr;
static GameWindow *parent = nullptr;

static Int groupRoomToJoin = 0;
static Int	initialGadgetDelay = 2;
static Bool justEntered = FALSE;

// Matchmaking - the relay lobby. This screen (WOLCustomLobby.wnd) is a data-source swap: the relay's GXGAME replies
// are mapped onto GameSpyStagingRoom objects for addStagingRoom, and RefreshGameListBoxes draws them.
// "No GameSpy backend" means TheGameSpyPeerMessageQueue is null, which WOLLobbyMenuUpdate already gates on.

/// TRUE when this screen is being driven by our relay rather than by GameSpy. Decided once, in
/// WOLLobbyMenuInit, off the absence of a GameSpy backend.
static Bool s_relayLobby = FALSE;

// GeneralsX: The entry banner is printed ONCE per run. See the long note
// at the print site for why this is a flag and not the chat box's own emptiness.
static Bool s_lobbyBannerPrinted = FALSE;

/// TRUE when WE created the GameSpy presentation singletons and must therefore tear them down
/// again on the way out. Never true if a real GameSpy session was already up.
static Bool s_relayOwnsGameSpy = FALSE;

// The reply to a GXLIST is a burst of one datagram per game with no terminator, and
// Transport::requestGameList zeroes the count the moment it asks. So the count walks 0, 1, 2, 3
// across successive pumps and there is nothing that says "that was all of them". Rebuilding on
// every step would empty and refill the listbox under the player's cursor every ten seconds.
// Rebuild when the count has stopped moving instead: one frame of latency, no flicker, and a sweep
// that legitimately returns nothing still empties the list (0 twice in a row is settled too).
static Int s_relayCountLastFrame = -1;
static Int s_relayCountLastBuilt = -1;
// GeneralsX: What the list CONTAINED when it was last built, not just how
// many rows it had. See relayLobbyUpdate.
static UnsignedInt s_relayListLastBuilt = 0;
static time_t s_relayLastQueryTime = 0;
// GeneralsX: The withdrawal serial this screen has already asked about.
//
// A player who leaves a game they hosted lands back HERE, and the relay has just been told the game
// is gone - but this screen browses on a 3 s cadence, so their own browser could still show their
// own dead game for most of a poll after the relay had stopped serving it. That is the one case
// where the row is stale purely because we did not ask, and asking costs one small datagram.
static UnsignedInt s_relayWithdrawSerialSeen = 0;
// TRUE once the relay has answered anything about this room, so the UI can tell "still asking"
// from "asked, and the answer is nobody". Cleared on every lobby entry.
static Bool s_relayHeardFromRelay = FALSE;
static Int s_relaySelectedID = -1;

/// The listbox item data is a plain Int game ID, so a row the player clicked has to be resolvable
/// back to the room it lives in. The room is not optional and is not derivable from the address:
/// the relay allocates identities PER ROOM, so the first player in every room is 10.42.0.1 and the
/// host address does not identify a game.
struct RelayListedGame
{
	Int id;
	char room[32];
	UnsignedInt hostVirtualIP;
	Int players;
	Int slots;
};
static RelayListedGame s_relayGames[Transport::MAX_RELAY_LISTINGS];
static Int s_relayGameCount = 0;
static Int s_relayNextGameID = 1;

static void relayResetGameTable()
{
	s_relayGameCount = 0;
	s_relayNextGameID = 1;
	s_relayCountLastFrame = -1;
	s_relayCountLastBuilt = -1;
	s_relayListLastBuilt = 0;
	s_relayLastQueryTime = 0;
	s_relayHeardFromRelay = FALSE;
	s_relaySelectedID = -1;
	// GeneralsX: Reset with its siblings: a print carried over from the
	// previous visit would match the new screen's first roster and hold the repaint back exactly when the
	// player is waiting for it.
	s_playerListPrint = 0;
}

static const RelayListedGame *relayFindGameByID( Int id )
{
	for (Int i = 0; i < s_relayGameCount; ++i)
	{
		if (s_relayGames[i].id == id)
			return &s_relayGames[i];
	}
	return nullptr;
}

/// The transport, but only when it is actually relaying. Everything that reads a game list has to
/// ask the TRANSPORT rather than the preferences file: since the relay assigns identities,
/// LocalVirtualIP is usually absent, and keying off it hides the list on exactly the setups
/// assignment was built for.
static Transport *relayTransport()
{
	Transport *t = (TheLAN != nullptr) ? TheLAN->getTransport() : nullptr;
	return (t != nullptr && t->isRelayEnabled()) ? t : nullptr;
}

/// Turn the relay's current game list into staging rooms, rebuilt wholesale rather than diffed:
/// the relay has no teardown message, so a room drops off by missing from the next sweep.
// The relay advertises only the map's leaf stem, so TheMapCache->findMap() never hits: scan for the leaf instead.
// Official maps win ties so the result is deterministic when a user map shadows a stock folder name.
static AsciiString relayResolveAdvertisedMap( const char *advertised )
{
	AsciiString raw( advertised ? advertised : "" );

	if (raw.isEmpty() || TheMapCache == nullptr)
		return raw;

	// A peer that advertises a real path (or a stem that happens to be one) needs no scan.
	if (TheMapCache->findMap( raw ) != nullptr)
		return raw;

	AsciiString wanted = raw;
	if (wanted.endsWithNoCase( ".map" ))
		wanted.truncateBy( 4 );

	AsciiString best;
	Bool bestIsOfficial = FALSE;

	for (MapCache::const_iterator it = TheMapCache->begin(); it != TheMapCache->end(); ++it)
	{
		// Cache keys are full paths and carry whichever separator the platform produced, so look
		// for the last of EITHER. LobbyUtils' own fallback checks only '\\', which is one of the
		// reasons a POSIX-separated key reads back as the whole path.
		const char *key = it->first.str();
		const char *leaf = key;
		for (const char *c = key; *c != '\0'; ++c)
		{
			if (*c == '\\' || *c == '/')
				leaf = c + 1;
		}

		AsciiString stem( leaf );
		if (stem.endsWithNoCase( ".map" ))
			stem.truncateBy( 4 );

		if (stem.compareNoCase( wanted ) != 0)
			continue;

		const Bool isOfficial = it->second.m_isOfficial;
		if (best.isEmpty() || (isOfficial && !bestIsOfficial))
		{
			best = it->first;
			bestIsOfficial = isOfficial;
		}

		if (bestIsOfficial)
			break;			// an official map is the best answer available; stop looking
	}

	// Missing the map entirely is normal - the host may own one we do not. Keeping the raw stem
	// leaves today's behaviour rather than blanking the column.
	return best.isEmpty() ? raw : best;
}

// GeneralsX: Turn the wire's OS tag into something readable.
//
// The tag on the wire stays one or two characters ("W", "M", "L", "iP") because it rides a
// keepalive and is validated by the relay's PLAT_RE. The label is expanded HERE, on the client,
// so the wording can change without touching the protocol or redeploying the relay - and so an
// unknown tag from a future peer still renders as itself rather than vanishing.
//
// Real logos would need texture art inside a .big plus a MappedImages INI entry, and dataID does
// scan Data\INI, so that risks refusing joins unless every peer ships identical data. The Apple
// and Windows marks are also trademarks, which is a separate question from whether it is possible.
static UnicodeString relayPlatformLabel( const char *tag )
{
	UnicodeString label;
	if (tag == NULL || tag[0] == '\0')
		return label;

	if (strcmp(tag, "W") == 0)
		label = L"Win";
	else if (strcmp(tag, "M") == 0)
		label = L"Mac";
	else if (strcmp(tag, "L") == 0)
		label = L"Linux";
	else if (strcmp(tag, "iP") == 0)
		label = L"iPad";
	else
		label.translate(AsciiString(tag));	// unknown platform: show what it claimed

	return label;
}

// GeneralsX: Widen the player list's icon column.
//
// WOLCustomLobby.wnd declares this listbox COLUMNS: 2 at 10% and 90%. Ten percent is about two
// characters, and the note further down records that overflow WRAPS rather than clipping - so a
// longer label would make one row visibly taller than its neighbours. That ceiling was a data
// artefact, not a law: the percentages live in ListboxData and are turned into pixels by one
// formula, so widening the column in code lifts it. See RelayFixGameListColumns for the same
// treatment of the game list, and why this is preferred to shipping a corrected .wnd.
static void relayFixPlayerListColumns( GameWindow *listbox )
{
	if (listbox == nullptr)
		return;

	ListboxData *list = (ListboxData *)listbox->winGetUserData();
	if (list == nullptr || list->columnWidth == nullptr || list->columnWidthPercentage == nullptr)
		return;

	if (list->columns != 2)
		return;			// a modded layout keeps whatever its author intended

	list->columnWidthPercentage[0] = 22;	// fits "Linux"
	list->columnWidthPercentage[1] = 78;

	Int totalWidth, height;
	listbox->winGetSize( &totalWidth, &height );
	if (list->slider)
	{
		ICoord2D sliderSize;
		list->slider->winGetSize( &sliderSize.x, &sliderSize.y );
		totalWidth -= sliderSize.x;
	}

	for (Int i = 0; i < 2; ++i)
		list->columnWidth[i] = list->columnWidthPercentage[i] * totalWidth / 100;
}

// Claim the persisted name (LANPreferences) as the relay-held nickname too: the player list and chat render that.
// The transport re-announces it on a room change, since a relay nickname lives on a per-room member record.
// Device-scoped and not authenticated: two peers can still claim the same name.
static void relayClaimPersistedNickname()
{
	if (TheLAN == nullptr)
		return;

	LANPreferences userprefs;
	UnicodeString name = userprefs.getUserName();
	if (name.isEmpty())
		return;			// nothing chosen yet; the relay will show us as P<slot>

	AsciiString ascii;
	ascii.translate(name);

	// gxLobbySetNickname normalises to the relay's own rule - [A-Za-z0-9_.-], capped at 20 - so a
	// name with spaces or punctuation is narrowed rather than rejected. sendRelayNickname filters
	// too, but caps at GX_NICK_MAX - 1 = 23, which is exactly why it cannot be the only guard:
	// a 21-to-23 character name survives it and the relay still refuses it on NICK_RE.
	//
	// nullptr: this is not the player asking, and there is no outNote going anywhere from here.
	// A refusal here is their MACHINE NAME being unusable, at a moment they did not choose - see
	// the block on the function itself.
	gxLobbySetNickname(ascii.str(), nullptr);
}

// Friends, lobby ignore and a friends-only game filter, on the GXPlayerIdentity store.
// A friend edge is keyed by the durable 26-character id, a bearer token never put in a roster, listing or broadcast.
// It is learned only by disclosure through the friend card: A "fq <nick>", B "fa <idB> <nickB>", A "fi <idA> <nickA>".
// Unsolicited cards are dropped; names are display only and never a trust boundary.

/// Room slots are the last octet of a relay-assigned virtual address, 1..MEMBERS_PER_ROOM.
// Statics are sized [GX_ROOM_SLOTS + 1] and indexed by a relay-issued slot, so a smaller value is an
// out-of-bounds write (reachable via "/ignore <name>").
// MUST equal Transport::GX_ROSTER_MAX and relay.js MEMBERS_PER_ROOM; a literal as those are private or in the digest.
enum { GX_ROOM_SLOTS = 34 };
/// GeneralsX @feature PEOPLE WHO ARE NOT IN OUR ROOM. Every table below is keyed by a "peer": 1..GX_ROOM_SLOTS is a room
/// slot, as ever, and the keys above GX_REMOTE_BASE are remote peers - a person known by the HANDLE of their signed-in account
/// (GXLobbyPresence::sendSocial), who may be in a match, in a game's setup room or in another lobby. A handle never changes
/// hands, so nothing keyed on a remote peer expires the way a recycled slot's state does (relayIsRemotePeer). The base is past
/// every address octet, so no slot read off the wire is ever a remote peer.
enum { GX_REMOTE_BASE = 255, GX_REMOTE_PEERS = 64, GX_PEER_KEYS = GX_REMOTE_BASE + GX_REMOTE_PEERS };
static_assert((int)GX_PEER_KEYS == (int)GX_RC_PEER_MAX, "the right-click payload and the friends overlay size their tables by GX_RC_PEER_MAX");
/// Comfortably over the relay's MAX_NICK_LEN (20) and over Transport's own GX_NICK_MAX (24),
/// which is private. Sized here rather than shared so this file cannot be broken by a change
/// inside the digest.
enum { GX_LOBBY_NICK_MAX = 32 };

/// TRUE while the browser is showing only games hosted by somebody on the friends list. Session
/// state on purpose: it is a view setting, and a filter silently restored on a later launch is how
/// an empty browser gets reported as the relay being down.
static Bool s_relayFriendsOnly = FALSE;

/// 26 base32 characters plus a NUL - GX_PLAYER_ID_LEN + 1. Sized here rather than taken from
/// Transport for the same reason GX_LOBBY_NICK_MAX is: this file must not be breakable by a change
/// inside the digest.
enum { GX_LOBBY_ID_MAX = 27 };

/// Transport::m_relayRoom is char[32] and the relay's TOKEN_RE caps a room at 31 characters. Sized
/// here rather than shared for the same reason GX_LOBBY_NICK_MAX is: this file must not be
/// breakable by a change inside the digest.
enum { GX_LOBBY_ROOM_MAX = 32 };

// Session ignore, keyed by room slot, remembering the nickname that slot held when it was set.
// The nickname is not decoration. Slots are recycled across humans, so an entry is DROPPED as soon
// as the name at that slot changes - muting an innocent arrival is a worse failure than an ignore
// that a rename escapes, and a rename is visible in the lobby while a silent mute is not.
//
// This is the FALLBACK path now. A slot whose durable id is known is ignored durably instead, in
// the store, and the two are checked in that order - see relaySlotIsIgnored.
static Bool s_ignoreSlot[GX_PEER_KEYS + 1];
static char s_ignoreNick[GX_PEER_KEYS + 1][GX_LOBBY_NICK_MAX];

// Slot -> durable id, learned this session from friend cards.
// Session scope on purpose: the relay recycles room slots, so a longer-lived binding would attach a real
// person's identity to the next occupant. s_slotIdNick is the name at bind time; a roster mismatch drops it.
static char s_slotId[GX_PEER_KEYS + 1][GX_LOBBY_ID_MAX];
static char s_slotIdNick[GX_PEER_KEYS + 1][GX_LOBBY_NICK_MAX];

// The friend-card handshake, one pending state per slot; these flags make an unsolicited card droppable.
// GXRelayCardAction is the single writer (buddy overlay): Add on a stranger arms s_cardWeAsked, Add on a request
// row arms s_cardWeAccepted, Decline clears s_cardTheyAsked. Flags are armed only after the send succeeds.
static Bool s_cardTheyAsked[GX_PEER_KEYS + 1];		///< they sent "fq"; an overlay row offers Add/Decline
static Bool s_cardWeAsked[GX_PEER_KEYS + 1];		///< our "fq" is out; solicits exactly one "fa"
static Bool s_cardWeAccepted[GX_PEER_KEYS + 1];	///< our "fa" is out; solicits exactly one "fi"

// The nonce is the continuity proof: slots are recycled and nicknames claimable, so neither authenticates the peer.
// Each "fq" carries a fresh unguessable token unicast to the slot's occupant; every "fa"/"fi" must echo it.
// s_cardOurs are the ones we minted, s_cardTheirNonce arrived in their "fq", s_cardAnswered are those of theirs we accepted. Wipe
// them wherever the flags are wiped. The newest few, not one: a request said again has a new nonce, and the answer may be to the
// one before - ours or theirs.
enum { GX_CARD_NONCE_LEN = 12, GX_CARD_NONCES = 4 };
typedef char RelayNonces[GX_CARD_NONCES][GX_CARD_NONCE_LEN + 1];		///< newest first, "" = none
static RelayNonces s_cardOurs[GX_PEER_KEYS + 1];
static RelayNonces s_cardAnswered[GX_PEER_KEYS + 1];
static char s_cardTheirNonce[GX_PEER_KEYS + 1][GX_CARD_NONCE_LEN + 1];

// The nonce stops a replacement occupant completing an exchange it did not start, but not us disclosing to one:
// accepting unicasts our card to whoever holds the slot, and the cached roster may be stale.
// A request may only be click-accepted while fresh, which bounds the window without removing it.
enum { GX_CARD_REQUEST_TTL_MS = 20000 };
static UnsignedInt s_cardTheyAskedMs[GX_PEER_KEYS + 1];
// GeneralsX: The mirror of the above for the OUTGOING offer. Without
// it s_cardWeAsked never expires: sendRelayPeerLine does not report whether the datagram left,
// so one lost 'fq' made every later Add answer "you have already asked" for the rest of the
// session, and only a restart cleared it. Same TTL as the incoming side.
static UnsignedInt s_cardWeAskedMs[GX_PEER_KEYS + 1];

// The name the slot held when any of the three flags above was set. Without it, waiting defeats the consent
// check: pending state is keyed on a recyclable slot, so a stranger could answer a question never asked.
// Same latch-and-compare as the ignore bookkeeping, with its weakness: two nickname-less occupants compare equal.
static char s_cardNick[GX_PEER_KEYS + 1][GX_LOBBY_NICK_MAX];

// Slot of the last private message we received, so /r has something to answer. 0 = none.
//
// s_lastDmNick is NOT decoration and is not a display cache. Room slots are recycled across humans
// while a lobby is open, so a bare slot number would make /r send a private reply to whoever
// inherited the slot of the person who messaged you - a message intended for one person delivered
// to a stranger, which is the precise failure this whole feature exists to prevent, reached by
// pressing reply. The name is latched at receive time and re-checked before the reply goes out.
static UnsignedInt s_lastDmFrom = 0;
static char s_lastDmNick[GX_LOBBY_NICK_MAX] = { 0 };

// GeneralsX @feature The remote peers - see GX_REMOTE_PEERS. Session state, like every table here; a sign-out or an account
// switch empties it (relayClearRemotePeers), because a pending request belongs to the account that made it.
struct RelayRemotePeer
{
	char        handle[GXLobbyPresence::GX_SOC_HANDLE_MAX];	///< "" = free
	char        nick[GX_LOBBY_NICK_MAX];					///< the name the relay showed last
	UnsignedInt usedMs;
};
static RelayRemotePeer s_remote[GX_REMOTE_PEERS];
/// The remote peer a Whisper click named, until a /msg to that name uses it: two people can show one name.
static UnsignedInt s_whisperPeer = 0;
static const UnsignedInt GX_WHISPER_GONE = 0xFFFFFFFFu;		///< ...whose draft is still in the box but who is not: refused, never another of that name
static char s_whisperNick[GX_LOBBY_NICK_MAX] = { 0 };
static char s_whisperHandle[GXLobbyPresence::GX_SOC_HANDLE_MAX] = { 0 };		///< ...its account, "" for a room slot
/// Remote peers only: the nonce of an exchange whose last card ("fi") the relay has not taken yet - the friend is on our list, and
/// we are not on theirs until it does. Said again every GX_CARD_FI_RETRY_MS (relayPumpCards).
enum { GX_CARD_FI_RETRY_MS = 10000 };
static char s_cardFiNonce[GX_PEER_KEYS + 1][GX_CARD_NONCE_LEN + 1];
static UnsignedInt s_cardFiMs[GX_PEER_KEYS + 1];
/// The nonce of a request we have answered, so the same request said again is not a new one.
static char s_cardDoneNonce[GX_PEER_KEYS + 1][GX_CARD_NONCE_LEN + 1];

static Bool relayNonceIn( const RelayNonces &set, const char *nonce )
{
	for (Int i = 0; i < GX_CARD_NONCES; ++i)
	{
		if (nonce[0] != '\0' && strcmp(set[i], nonce) == 0)
			return TRUE;
	}
	return FALSE;
}

static void relayNonceDrop( RelayNonces &set, const char *nonce )
{
	for (Int i = 0; i < GX_CARD_NONCES; ++i)
	{
		if (strcmp(set[i], nonce) != 0)
			continue;
		memmove(set[i], set[i + 1], (GX_CARD_NONCES - 1 - i) * sizeof(set[0]));
		set[GX_CARD_NONCES - 1][0] = '\0';
		return;
	}
}

static void relayNoncePush( RelayNonces &set, const char *nonce )
{
	relayNonceDrop(set, nonce);
	memmove(set[1], set[0], (GX_CARD_NONCES - 1) * sizeof(set[0]));
	strlcpy(set[0], nonce, sizeof(set[0]));
}

/// What we asked this peer, and what we answered them, is over.
static void relayEndOurHalf( UnsignedInt peer )
{
	s_cardWeAsked[peer] = FALSE;
	s_cardWeAskedMs[peer] = 0;
	s_cardWeAccepted[peer] = FALSE;
	memset(s_cardOurs[peer], 0, sizeof(s_cardOurs[peer]));
	memset(s_cardAnswered[peer], 0, sizeof(s_cardAnswered[peer]));
}

static Int s_friendsLabelCount = -1;		///< what the FRIENDS button says, -1 = not labelled yet
static void relayLabelFriendsButton();
static void relayCloseInvite( Bool keep );
static Bool relayRequestLive( Int peer );

// Invites, both halves - see relayAskInvite and relayTakeInvite.
static char s_inviteOwedHandle[GXLobbyPresence::GX_SOC_HANDLE_MAX] = { 0 };		///< who to invite once we are in a game, "" = nobody
static UnsignedInt s_inviteOwedMs = 0;
static Bool s_inviteOwedAsHost = FALSE;		///< ...in a game we create for it, not one we happen to join first
static char s_inviteOwedRoom[GX_LOBBY_ROOM_MAX] = { 0 };		///< ...else the room the button was pressed in
static Bool s_inviteHostAsk = FALSE;		///< open Create Game on the next update, outside the menu's own callback
static char s_inviteRoom[GX_LOBBY_ROOM_MAX] = { 0 };		///< the room of the invite being shown or waited for, "" = none
static UnicodeString s_inviteFrom;
static UnsignedInt s_inviteAtMs = 0;
static UnsignedInt s_inviteArrivedMs = 0;		///< when it came: it is kept GX_INVITE_KEEP_MS from then (relayInviteStale)
static char s_inviteFromId[GX_LOBBY_ID_MAX] = { 0 };		///< the friend it is from, by account
struct RelayWaitingInvite
{
	char          room[GX_LOBBY_ROOM_MAX];
	UnicodeString from;
	char          fromId[GX_LOBBY_ID_MAX];
	UnsignedInt   arrivedMs;
};
// The next ones, asked when the one before is answered: GX_INVITES_HELD with it, oldest first. They outlive the lobby screen (see
// relayCloseInvite), so joining one invited game, or leaving the lobby, loses none of the others.
static std::vector<RelayWaitingInvite> s_invitesWaiting;
static GameWindow *s_inviteBox = nullptr;		///< the question on screen
static Bool s_inviteGo = FALSE;
static UnsignedInt s_inviteShownMs[GX_PEER_KEYS + 1];		///< when each peer's last invite was shown: one per GX_INVITE_GAP_MS

static Bool relayIsRemotePeer( UnsignedInt peer )
{
	return peer > (UnsignedInt)GX_REMOTE_BASE && peer <= (UnsignedInt)GX_PEER_KEYS && s_remote[peer - GX_REMOTE_BASE - 1].handle[0] != '\0';
}

static const char *relayRemoteHandle( UnsignedInt peer )
{
	return relayIsRemotePeer(peer) ? s_remote[peer - GX_REMOTE_BASE - 1].handle : "";
}

/// A key the tables can be asked about: a room slot, or a remote peer in use.
static Bool relayPeerOk( UnsignedInt peer )
{
	return (peer >= 1 && peer <= (UnsignedInt)GX_ROOM_SLOTS) || relayIsRemotePeer(peer);
}

/// Who a menu or a pending row is about, for the payload: a remote peer's handle, "" for a room slot (which the roster
/// revalidates by name). The key alone is not enough - a remote peer's key can be given to somebody else.
const char *GXRelayPeerHandle( Int peer )
{
	return (peer > 0) ? relayRemoteHandle((UnsignedInt)peer) : "";
}

/// The peer already known by this handle, 0 when there is none.
static UnsignedInt relayFindRemotePeer( const char *handle )
{
	if (handle == nullptr || handle[0] == '\0')
		return 0;
	for (Int i = 0; i < GX_REMOTE_PEERS; ++i)
	{
		if (strcmp(s_remote[i].handle, handle) == 0)
			return (UnsignedInt)(GX_REMOTE_BASE + 1 + i);
	}
	return 0;
}

/// Drop everything keyed on one peer. The slot arrays and the remote ones share every table, so one place forgets.
static void relayForgetPeer( UnsignedInt peer )
{
	s_slotId[peer][0] = '\0';
	s_slotIdNick[peer][0] = '\0';
	s_cardTheyAsked[peer] = FALSE;
	relayEndOurHalf(peer);
	s_cardNick[peer][0] = '\0';
	s_cardTheirNonce[peer][0] = '\0';
	s_cardTheyAskedMs[peer] = 0;
	if (s_lastDmFrom == peer)
	{
		s_lastDmFrom = 0;
		s_lastDmNick[0] = '\0';
	}
	if (s_whisperPeer == peer && s_whisperHandle[0] == '\0')
		s_whisperPeer = GX_WHISPER_GONE;
	s_inviteShownMs[peer] = 0;
	s_cardFiNonce[peer][0] = '\0';
	s_cardFiMs[peer] = 0;
	s_cardDoneNonce[peer][0] = '\0';
}

/// The peer for this handle, made if it is new; 0 only for text that is not a handle. The least recently used one makes room: one
/// with nothing pending first, then one that only asked us, one we were writing with, one whose exchange is open, and one ignored
/// last. Nothing durable is lost by it - a friend's account is known by the stored handle (relayIdForHandle).
static Int relayRemoteRank( Int i )
{
	const UnsignedInt k = (UnsignedInt)(GX_REMOTE_BASE + 1 + i);
	if (s_remote[i].handle[0] == '\0')
		return -1;
	if (s_ignoreSlot[k])
		return 4;
	if (s_cardWeAsked[k] || s_cardWeAccepted[k] || s_cardFiNonce[k][0] != '\0')
		return 3;
	if (s_lastDmFrom == k)
		return 2;
	return s_cardTheyAsked[k] ? 1 : 0;
}

static UnsignedInt relayRemotePeer( const char *handle, const char *nick )
{
	if (!GXLobbyPresence::isSocialHandle(handle))
		return 0;
	UnsignedInt peer = relayFindRemotePeer(handle);
	if (peer == 0)
	{
		const UnsignedInt now = timeGetTime();
		Int best = 0;
		for (Int i = 1; i < GX_REMOTE_PEERS; ++i)
		{
			const Int rank = relayRemoteRank(i), bestRank = relayRemoteRank(best);
			if (rank < bestRank || (rank == bestRank && (now - s_remote[i].usedMs) > (now - s_remote[best].usedMs)))
				best = i;
		}
		peer = (UnsignedInt)(GX_REMOTE_BASE + 1 + best);
		relayForgetPeer(peer);
		s_ignoreSlot[peer] = FALSE;
		s_ignoreNick[peer][0] = '\0';
		s_remote[best].nick[0] = '\0';
		strlcpy(s_remote[best].handle, handle, sizeof(s_remote[best].handle));
	}
	RelayRemotePeer &r = s_remote[peer - GX_REMOTE_BASE - 1];
	if (nick != nullptr && nick[0] != '\0')
		strlcpy(r.nick, nick, sizeof(r.nick));
	r.usedMs = timeGetTime();
	return peer;
}

static void relayClearRemotePeers()
{
	for (Int i = 0; i < GX_REMOTE_PEERS; ++i)
	{
		const UnsignedInt peer = (UnsignedInt)(GX_REMOTE_BASE + 1 + i);
		relayForgetPeer(peer);
		s_ignoreSlot[peer] = FALSE;
		s_ignoreNick[peer][0] = '\0';
		s_remote[i].handle[0] = '\0';
		s_remote[i].nick[0] = '\0';
	}
}

/// The durable id we hold for the account behind a handle: swapped this session, or kept with the friend it belongs to.
static const char *relayIdForHandle( const char *handle )
{
	const UnsignedInt peer = relayFindRemotePeer(handle);
	if (peer != 0 && s_slotId[peer][0] != '\0')
		return s_slotId[peer];
	return GXPlayerIdentity::getIdOfHandle(handle);
}

// The outstanding presence question. GXHERE is a POSITIONAL bitmask with no request id, so the ids
// have to be remembered in the order they were asked about or the answer is read against the wrong
// friends. Snapshotted rather than re-derived from the store at reply time: the list can change
// between question and answer (a /friend add lands, or a name refresh reorders nothing but could),
// and re-deriving would silently shift every bit.
static char s_presenceAsked[16][GX_LOBBY_ID_MAX];
static Int  s_presenceAskedCount = 0;
static UnsignedInt s_presenceMask = 0;			///< bit i = s_presenceAsked[i] is online
static Int  s_presenceKnownCount = 0;			///< ids the last answer covered, 0 = never answered
static UnsignedInt s_presenceLastPollMs = 0;
static UnsignedInt s_presenceAnsweredMs = 0;	///< when that answer arrived; GXPresenceAnswerCurrent ages it out

// Room slots only: a remote peer is not renumbered when the room changes.
static void relayClearIgnores()
{
	for (Int i = 0; i <= GX_ROOM_SLOTS; ++i)
	{
		s_ignoreSlot[i] = FALSE;
		s_ignoreNick[i][0] = '\0';
	}
}

/// Drop every per-room binding. A stale binding is worse than none, so this is unconditional - see
/// relaySyncSocialSessionToRoom for WHEN it is right to call it.
static void relayClearSocialSession()
{
	// Room slots only - see relayClearIgnores.
	for (UnsignedInt i = 0; i <= (UnsignedInt)GX_ROOM_SLOTS; ++i)
		relayForgetPeer(i);
}

// Pending social state is wiped on a room change, not on screen entry: re-entering must not destroy pending requests,
// but bindings must not carry into another room (slots are the last octet of a per-room address space).
// The key identifies the slot space: carrier, room, and for presence the admitted address. getRoom() == "" for
// "not admitted" is load-bearing. relaySlotDurableId() and relayCardPeerUnchanged() re-read the roster on every use.
static char s_socialRoom[GX_LOBBY_ROOM_MAX * 2] = { 0 };

/// Wipe the per-room bindings if and only if the slot space they are keyed by changed under us.
static void relaySyncSocialSessionToRoom()
{
	char key[sizeof(s_socialRoom)];

	if (gxHaveLobbyPresence())
	{
		snprintf(key, sizeof(key), "P %s %u",
			TheGXLobbyPresence->getRoom(), TheGXLobbyPresence->getMyAddress());
	}
	else
	{
		Transport *transport = relayTransport();
		const char *room = (transport != nullptr) ? transport->getRelayRoom() : "";
		if (room == nullptr)
			room = "";
		snprintf(key, sizeof(key), "G %s", room);
	}

	if (strcmp(key, s_socialRoom) == 0)
		return;						// same slot space we made them in - a pending request is valid

	relayClearSocialSession();
	strlcpy(s_socialRoom, key, sizeof(s_socialRoom));
}

/// TRUE when c is inside the relay's nickname charset (relay.js NICK_RE, [A-Za-z0-9_.-]).
static Bool relayNameCharIsSignificant( char c )
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
	    || c == '_' || c == '.' || c == '-';
}

/// Compare two display names the way this lobby produces them.
///
/// The relay-held nickname is filtered to [A-Za-z0-9_.-], while a game advertises the host's unfiltered LAN name.
/// Both are folded to the relay's charset and compared without case; a name that folds to nothing matches nobody.
static Bool relayNamesMatch( const char *a, const char *b )
{
	if (a == nullptr || b == nullptr)
		return FALSE;

	Bool sawOne = FALSE;
	for (;;)
	{
		while (*a != '\0' && !relayNameCharIsSignificant(*a))
			++a;
		while (*b != '\0' && !relayNameCharIsSignificant(*b))
			++b;

		if (*a == '\0' || *b == '\0')
			return (*a == *b && sawOne) ? TRUE : FALSE;

		if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
			return FALSE;

		sawOne = TRUE;
		++a;
		++b;
	}
}

/// The relay-held nickname for a room slot, "" when that slot has not claimed one or is not in the
/// roster at all. outPresent distinguishes those two, which matters: "absent" must not be read as
/// "renamed" by the ignore bookkeeping, or a roster that has not come back yet would clear entries.
static const char *relayRosterNickForSlot( UnsignedInt slot, Bool *outPresent = nullptr )
{
	if (outPresent != nullptr)
		*outPresent = FALSE;
	if (relayIsRemotePeer(slot))
	{
		if (outPresent != nullptr)
			*outPresent = TRUE;
		return s_remote[slot - GX_REMOTE_BASE - 1].nick;
	}
	if (TheLAN == nullptr)
		return "";

	UnsignedInt ips[GX_ROOM_SLOTS];
	const Int n = gxLobbyRoster(ips, GX_ROOM_SLOTS);
	for (Int i = 0; i < n; ++i)
	{
		if (ips[i] != slot)
			continue;
		if (outPresent != nullptr)
			*outPresent = TRUE;
		const char *nick = gxLobbyRosterNick(i);
		return (nick != nullptr) ? nick : "";
	}
	return "";
}

/// GeneralsX: The role code the relay published for a room slot: "m", "a"
/// or "". Mirrors relayRosterNickForSlot exactly, because the two are read from the same roster and
/// a second lookup shape would be a second place for the slot arithmetic to go wrong.
///
/// PRESENTATION ONLY. The relay decided this from a signed assertion and enforces every rule that
/// binds; what this returns decides a colour and a pair of brackets.
static const char *relayRosterRoleForSlot( UnsignedInt slot )
{
	if (TheLAN == nullptr)
		return "";

	UnsignedInt ips[GX_ROOM_SLOTS];
	const Int n = gxLobbyRoster(ips, GX_ROOM_SLOTS);
	for (Int i = 0; i < n; ++i)
	{
		if (ips[i] != slot)
			continue;
		const char *role = gxLobbyRosterRole(i);
		return (role != nullptr) ? role : "";
	}
	return "";
}

/// The handle of the account in a room slot, "" when the relay-wide list does not name the same player there now.
static const char *relayHandleForSlot( UnsignedInt slot )
{
	if (!gxHaveLobbyPresence() || !TheGXLobbyPresence->hasPresenceList())
		return "";
	const Int n = TheGXLobbyPresence->getPresenceCount();
	for (Int i = 0; i < n; ++i)
	{
		if (TheGXLobbyPresence->getPresenceSlot(i) != slot)
			continue;
		return strcmp(TheGXLobbyPresence->getPresenceNick(i), relayRosterNickForSlot(slot)) == 0
			? TheGXLobbyPresence->getPresenceHandle(i) : "";
	}
	return "";
}

/// The durable id bound to a room slot, "" when we have not exchanged a friend card with whoever is in it.
///
/// A binding expires here, lazily (no roster callback): a slot that changed hands or was renamed loses it.
/// "Absent from the roster" is not "renamed": a roster request still in flight must not wipe every binding.
static const char *relaySlotDurableId( UnsignedInt slot )
{
	if (relayIsRemotePeer(slot))
		return relayIdForHandle(relayRemoteHandle(slot));
	if (slot == 0 || slot > (UnsignedInt)GX_ROOM_SLOTS)
		return "";
	if (s_slotId[slot][0] == '\0')
		return relayIdForHandle(relayHandleForSlot(slot));

	Bool present = FALSE;
	const char *now = relayRosterNickForSlot(slot, &present);
	if (present && strcmp(now, s_slotIdNick[slot]) != 0)
	{
		// The card handshake state belongs to the person who left with the slot, not to whoever
		// arrived in it, or an inherited "they asked" would let a stranger be accepted by mistake.
		relayForgetPeer(slot);
		return "";
	}
	return s_slotId[slot];
}

/// Latch the name a slot holds now, so pending card state can be expired when it changes hands.
static void relayCardLatch( UnsignedInt slot )
{
	if (!relayPeerOk(slot))
		return;
	strlcpy(s_cardNick[slot], relayRosterNickForSlot(slot), sizeof(s_cardNick[slot]));
}

/// TRUE while the slot is still held by whoever the pending card state was recorded against.
/// Clears all three flags and answers FALSE otherwise, so a stale exchange cannot be completed by
/// the next occupant. See s_cardNick for why this is a security check and not tidiness.
static Bool relayCardPeerUnchanged( UnsignedInt slot )
{
	if (relayIsRemotePeer(slot))
		return TRUE;		// a handle is one account, whatever name it shows
	if (slot == 0 || slot > (UnsignedInt)GX_ROOM_SLOTS)
		return FALSE;

	Bool present = FALSE;
	const char *now = relayRosterNickForSlot(slot, &present);
	// "Not in the roster yet" is not "somebody else" - a roster request that has not come back must
	// not cancel an exchange in progress. Only a slot that IS present under a DIFFERENT name does.
	if (present && strcmp(now, s_cardNick[slot]) != 0)
	{
		s_cardTheyAsked[slot] = FALSE;
		relayEndOurHalf(slot);
		s_cardNick[slot][0] = '\0';
		s_cardTheirNonce[slot][0] = '\0';
		s_cardTheyAskedMs[slot] = 0;
		return FALSE;
	}
	return TRUE;
}

/// Record the id a slot just disclosed, latching the name it holds right now so the binding expires
/// by itself when the slot changes hands.
static void relayBindSlotId( UnsignedInt slot, const char *id )
{
	if (!relayPeerOk(slot))
		return;
	if (!GXPlayerIdentity::isValidPlayerId(id))
		return;
	strlcpy(s_slotId[slot], id, sizeof(s_slotId[slot]));
	strlcpy(s_slotIdNick[slot], relayRosterNickForSlot(slot), sizeof(s_slotIdNick[slot]));
}

/// The room slot a remote peer's account is in now, 0 when it is in none.
static UnsignedInt relaySeatOfRemote( UnsignedInt peer )
{
	if (!relayIsRemotePeer(peer) || !gxHaveLobbyPresence() || !TheGXLobbyPresence->hasPresenceList())
		return 0;
	const Int n = TheGXLobbyPresence->getPresenceCount();
	for (Int i = 0; i < n; ++i)
	{
		const UnsignedInt seat = TheGXLobbyPresence->getPresenceSlot(i);
		if (seat >= 1 && seat <= (UnsignedInt)GX_ROOM_SLOTS && strcmp(TheGXLobbyPresence->getPresenceHandle(i), relayRemoteHandle(peer)) == 0
				&& strcmp(TheGXLobbyPresence->getPresenceNick(i), relayRosterNickForSlot(seat)) == 0)
			return seat;
	}
	return 0;
}

/// The durable id of the person behind a peer: for a remote one also the code swapped with the seat that account is in now.
static const char *relayPersonId( UnsignedInt peer )
{
	const char *id = relaySlotDurableId(peer);
	const UnsignedInt seat = (id[0] == '\0') ? relaySeatOfRemote(peer) : 0;
	return (seat != 0) ? relaySlotDurableId(seat) : id;
}

/// The session entry of a room slot, which expires here when the slot is somebody else's.
static Bool relaySeatIgnored( UnsignedInt slot )
{
	if (!s_ignoreSlot[slot])
		return FALSE;

	Bool present = FALSE;
	const char *now = relayRosterNickForSlot(slot, &present);
	if (present && strcmp(now, s_ignoreNick[slot]) != 0)
	{
		// Somebody else holds this slot now, or the same person renamed. Either way the entry no
		// longer names the person it was aimed at, so it goes rather than muting a stranger.
		s_ignoreSlot[slot] = FALSE;
		s_ignoreNick[slot][0] = '\0';
		return FALSE;
	}
	return TRUE;
}

/// TRUE if chat from this room slot should be dropped. A stale SESSION entry expires here, lazily.
///
/// Two scopes, in order: (1) the durable id-keyed list in GXPlayerIdentity, for a slot we exchanged a card with;
/// (2) the session, slot-keyed entry. The durable list must not replace it: a claimable key mutes the wrong person.
static Bool relaySlotIsIgnored( UnsignedInt slot )
{
	if (!relayPeerOk(slot))
		return FALSE;

	const char *id = relayPersonId(slot);
	if (id[0] != '\0' && GXPlayerIdentity::isIgnored(id))
		return TRUE;

	if (relayIsRemotePeer(slot))
	{
		// Ignored as a seat, before this account had a name to be known by: from here on it is the account's.
		const UnsignedInt seat = s_ignoreSlot[slot] ? 0 : relaySeatOfRemote(slot);
		if (seat != 0 && relaySeatIgnored(seat))
		{
			s_ignoreSlot[seat] = FALSE;
			s_ignoreSlot[slot] = TRUE;
		}
		return s_ignoreSlot[slot];
	}
	// The same person ignored from another room, or while they were in a match: the handle carries it into this slot.
	{
		const UnsignedInt remote = relayFindRemotePeer(relayHandleForSlot(slot));
		if (remote != 0 && s_ignoreSlot[remote])
			return TRUE;
	}
	return relaySeatIgnored(slot);
}

/// GeneralsX: Blocked, as the menus say it: ignored here, or blocked by the relay for this account (from
/// any device) - so the menu offers Unblock for both, and its Unblock clears both.
static Bool relayPeerBlocked( UnsignedInt peer )
{
	if (relaySlotIsIgnored(peer))
		return TRUE;
	return GXFriendsSyncIsBlocked(relayIsRemotePeer(peer) ? relayRemoteHandle(peer) : relayHandleForSlot(peer));
}

/// Resolve a chat argument to a room slot: "P3", "3", or a nickname currently in the roster.
/// 0 when nothing matches.
static UnsignedInt relayResolveRoomSlot( const AsciiString &arg )
{
	if (arg.isEmpty() || TheLAN == nullptr)
		return 0;

	const char *s = arg.str();
	if ((s[0] == 'P' || s[0] == 'p') && s[1] != '\0')
		++s;

	Bool allDigits = (*s != '\0');
	for (const char *c = s; *c != '\0'; ++c)
	{
		if (*c < '0' || *c > '9')
		{
			allDigits = FALSE;
			break;
		}
	}
	if (allDigits)
	{
		const UnsignedInt slot = (UnsignedInt)atoi(s);
		return (slot >= 1 && slot <= (UnsignedInt)GX_ROOM_SLOTS) ? slot : 0;
	}

	UnsignedInt ips[GX_ROOM_SLOTS];
	const Int n = gxLobbyRoster(ips, GX_ROOM_SLOTS);
	for (Int i = 0; i < n; ++i)
	{
		const char *nick = gxLobbyRosterNick(i);
		if (nick != nullptr && nick[0] != '\0' && relayNamesMatch(nick, arg.str()))
			// GeneralsX: scale32: the relay admits ids up to 10.42.0.254, so a roster entry can exceed
			// GX_ROOM_SLOTS; every caller indexes a [GX_ROOM_SLOTS + 1] table (s_ignoreSlot...) with this - bound it like the digits arm.
			return (ips[i] >= 1 && ips[i] <= (UnsignedInt)GX_ROOM_SLOTS) ? ips[i] : 0;
	}
	return 0;
}

/// Index into the friends list of the friend whose cached nickname is `name`, or -1.
/// No side effects - this is the predicate the player list paints with, and it runs per row.
static Int relayFriendIndexByNick( const char *name )
{
	if (name == nullptr || name[0] == '\0')
		return -1;

	const Int n = GXPlayerIdentity::getFriendCount();
	for (Int i = 0; i < n; ++i)
	{
		const char *nick = GXPlayerIdentity::getFriendNick(i);
		// A friend with no cached name cannot be matched by name, and must not match everybody.
		if (nick == nullptr || nick[0] == '\0')
			continue;
		if (relayNamesMatch(nick, name))
			return i;
	}
	return -1;
}

/// Index of the friend identified by `token`, which may be a full 26-character code or a cached
/// nickname. -1 when neither matches.
static Int relayFriendIndexByToken( const AsciiString &token )
{
	if (token.isEmpty())
		return -1;

	AsciiString upper = token;
	upper.toUpper();
	if (GXPlayerIdentity::isValidPlayerId(upper.str()))
	{
		const Int n = GXPlayerIdentity::getFriendCount();
		for (Int i = 0; i < n; ++i)
		{
			if (strcmp(GXPlayerIdentity::getFriendId(i), upper.str()) == 0)
				return i;
		}
		return -1;
	}
	return relayFriendIndexByNick(token.str());
}

/// Our own room slot, 0 when we are not on a relay.
///
/// With presence up, roster and chat queue are keyed by the shared-room slot, so ask TheGXLobbyPresence (m_mySlot),
/// not the game transport's virtual IP (a different session). The wrong slot still matches some roster row.
static UnsignedInt relayMySlot()
{
	if (gxHaveLobbyPresence())
		return TheGXLobbyPresence->getMySlot();
	Transport *t = relayTransport();
	return (t != nullptr) ? (t->getLocalVirtualIP() & 0xff) : 0;
}

/// Our slot in the OTHER room: slots from Transport::takeRelayPeerLine() are assigned in the game room, an unrelated
/// number space from relayMySlot(). Compare against the transport's own identity, never the presence slot, or a
/// game-room peer with the same number is treated as me.
static UnsignedInt relayMyTransportSlot()
{
	Transport *t = relayTransport();
	return (t != nullptr) ? (t->getLocalVirtualIP() & 0xff) : 0;
}

/// GeneralsX: The name to put in a friend card, filtered to the relay's
/// nickname charset.
///
/// FILTERED HERE EVEN THOUGH THE RELAY ALREADY FILTERS ITS COPY. A card is a space-separated line
/// composed by this client and parsed by another one; a space in the middle of it would shift every
/// field after it, and the field after the name in "fa <id> <nick>" is nothing - but in a future
/// kind it would be. Cheaper to make the invariant true than to remember it holds today.
static AsciiString relayMyCardNick()
{
	const char *fromRoster = relayRosterNickForSlot(relayMySlot());
	AsciiString source(fromRoster);
	if (source.isEmpty() && TheLAN != nullptr)
		source.translate(TheLAN->GetMyName());

	AsciiString out;
	for (const char *p = source.str(); *p != '\0'; ++p)
	{
		if (relayNameCharIsSignificant(*p))
			out.concat(*p);
	}
	return out;
}

/// The word a slot answers to in a command: its name, or P<slot> when it has none.
static AsciiString relayLobbyNameOf( UnsignedInt slot )
{
	AsciiString out(relayRosterNickForSlot(slot));
	if (out.isEmpty())
		out.format("P%u", slot);
	return out;
}

/// The remote peer for the ONE person on the relay-wide list with this name who is not in our room. 0 when nobody has it, and
/// when two people do: a private line must not go to whichever came first.
static UnsignedInt relayRemotePeerByName( const char *name )
{
	if (!gxHaveLobbyPresence() || !TheGXLobbyPresence->relaySaidSoc1())
		return 0;
	Int found = -1;
	const Int n = TheGXLobbyPresence->getPresenceCount();
	for (Int i = 0; i < n; ++i)
	{
		if (TheGXLobbyPresence->getPresenceSlot(i) == relayMySlot() || !relayNamesMatch(TheGXLobbyPresence->getPresenceNick(i), name))
			continue;
		if (found >= 0)
			return 0;
		found = i;
	}
	if (found < 0)
		return 0;
	return relayRemotePeer(TheGXLobbyPresence->getPresenceHandle(found), TheGXLobbyPresence->getPresenceNick(found));
}

/// Resolve a command argument to a room slot, also accepting a friend's code or cached name via this session's
/// slot bindings. Returns 0 on no match; `outWasFriendNotHere` tells "no such player" from "friend, not here".
static UnsignedInt relayResolveTargetSlot( const AsciiString &arg, Bool *outWasFriendNotHere = nullptr )
{
	if (outWasFriendNotHere != nullptr)
		*outWasFriendNotHere = FALSE;

	const UnsignedInt direct = relayResolveRoomSlot(arg);
	if (direct != 0)
		return direct;

	const Int idx = relayFriendIndexByToken(arg);
	if (idx < 0)
		return relayRemotePeerByName(arg.str());

	const char *id = GXPlayerIdentity::getFriendId(idx);
	for (Int s = 1; s <= GX_ROOM_SLOTS; ++s)
	{
		if (strcmp(relaySlotDurableId((UnsignedInt)s), id) == 0)
			return (UnsignedInt)s;
	}

	// Not in this room. A friend whose account we know is reachable by its handle wherever they are.
	{
		const char *handle = GXPlayerIdentity::getHandleOfId(id);
		if (handle[0] != '\0' && gxHaveLobbyPresence() && TheGXLobbyPresence->relaySaidSoc1())
			return relayRemotePeer(handle, GXPlayerIdentity::getFriendNick(idx));
		// By name only when a name is what was typed: a friend code says WHO, and a stranger can show a friend's name.
		AsciiString upper = arg;
		upper.toUpper();
		const UnsignedInt byName = GXPlayerIdentity::isValidPlayerId(upper.str()) ? 0 : relayRemotePeerByName(arg.str());
		if (byName != 0)
			return byName;
	}

	if (outWasFriendNotHere != nullptr)
		*outWasFriendNotHere = TRUE;
	return 0;
}

/// The browser's test. Same match as relayFriendIndexByNick, plus one write-back: the host is
/// using that spelling of their name right now, so record it. noteFriendNick compares before it
/// saves, so this settles after a single rewrite and cannot touch the file on every sweep.
///
/// STILL NAME-MATCHED, and it has to be. A GXGAME listing carries the host's advertised name and
/// nothing else; there is no field for an id and no channel to learn one before joining, and GXHERE
/// answers "this id is connected to the relay" rather than "this id is hosting room X". So this is
/// a display filter, exactly as it was, and a stranger who picks a friend's name appears in a
/// filtered list. Annoying, not dangerous - nothing downstream of it grants anything.
static Bool relayHostIsFriend( const char *advertisedName )
{
	const Int idx = relayFriendIndexByNick(advertisedName);
	if (idx < 0)
		return FALSE;

	GXPlayerIdentity::noteFriendNick(GXPlayerIdentity::getFriendId(idx), advertisedName);
	return TRUE;
}

/// Is the player in this room slot a friend?
///
/// `outByName` is TRUE when the match came from the nickname fallback, so a caller can refuse to act on it.
/// A held durable id is matched on that id; otherwise the roster nickname against cached friend names.
static Bool relaySlotIsFriend( UnsignedInt slot, Bool *outByName = nullptr )
{
	if (outByName != nullptr)
		*outByName = FALSE;

	const char *id = relaySlotDurableId(slot);
	if (id[0] != '\0')
		return GXPlayerIdentity::isFriend(id);

	if (outByName != nullptr)
		*outByName = TRUE;
	return (relayFriendIndexByNick(relayRosterNickForSlot(slot)) >= 0) ? TRUE : FALSE;
}

// The unicast peer line: private messages and friend cards. Not a relay control tag: a relay-header unicast
// (12-byte GXR1 header) reaches one member on every relay build, while text primitives may be broadcast.
// Kinds, parsed here outside the digest: "dm", "fq", "fa", "fi". Unknown kinds are ignored.
// Send on the carrier sharing a room with the roster (gxHaveLobbyPresence() picks it).
static Bool relaySendPeerLine( UnsignedInt slot, const char *body )
{
	if (body == nullptr)
		return FALSE;

	if (relayIsRemotePeer(slot))
		return gxHaveLobbyPresence() && TheGXLobbyPresence->sendSocial(relayRemoteHandle(slot), body);

	if (gxHaveLobbyPresence())
		return TheGXLobbyPresence->sendPeerLine(slot, body);

	Transport *transport = relayTransport();
	if (transport == nullptr)
		return FALSE;
	return transport->sendRelayPeerLine(slot, body);
}

static UnicodeString relayLabelFor( UnsignedInt slot );

/// One line into the lobby chat box. Every message this feature produces is local - none of it is
/// ever sent to the relay, which is the whole point of doing the filtering on the receive side.
static void relaySocialSayKind( const UnicodeString &line, Color color, GXNoticeKind kind )
{
	// Single output chokepoint for relay/friends output. With no chat listbox (headless) lines go to stderr
	// with a [GXLOBBY] prefix a harness can grep. Client-originated lines get a "[S]HH:MM " prefix here
	// so no caller can forget it; the headless branch stays bare.
	if (TheGameSpyInfo == nullptr || listboxLobbyChat == nullptr)
	{
		// The answer to an invite sent from a game's setup room belongs in that room's chat.
		if (GXLanGameNotice(line, color, kind))
			return;
		AsciiString plain;
		plain.translate(line);
		fprintf(stderr, "[GXLOBBY] %s\n", plain.str());
		fflush(stderr);
		return;
	}

	GXChatBoxAdd(listboxLobbyChat, UnicodeString(L"[S]"), line, GXChatNoticeColorOf(kind, color));
}

/// The two-argument form is the GXLobbySayFunc the shared lobby commands take (function-pointer type).
static void relaySocialSay( const UnicodeString &line, Color color )
{
	relaySocialSayKind(line, color, GX_NOTICE_PLAIN);
}

// GXKEY and GXSEEN/GXHERE: the client half of the presence protocol in tools/relay/relay.js.
// GXKEY tells the relay our durable id so it can answer "is this id connected"; it never puts our id in the roster.
// A relay without the tags drops both requests, so presence reads as unknown rather than offline (three return values).

/// Declare our durable id to the relay. Cheap and idempotent: Transport remembers it and re-sends
/// it on its own 30 s tag tick, so calling this on every entry to the lobby costs one datagram.
static void relayDeclareIdentity()
{
	// Give the lobby presence socket the identity too, before anything can return early: it is a second relay member,
	// and without `sub` moderation never applies, so a muted or banned account could keep talking in the shared lobby.
	// Pass the pointer as-is, not an AsciiString temporary. "" when signed out, which setIdentity treats as a clear.
	if (TheGXLobbyPresence != NULL)
		TheGXLobbyPresence->setIdentity(GXPlayerIdentity::getVerifiedAssertionText());

	Transport *transport = relayTransport();
	if (transport == nullptr)
		return;

	const char *id = GXPlayerIdentity::getPlayerId();
	if (id == nullptr || id[0] == '\0')
		return;			// the CSPRNG refused at startup; GXPlayerIdentity has already said so loudly

	transport->sendRelayKey(id);

	// GeneralsX: And the SIGNED identity, beside the self-minted one.
	//
	// The two are not alternatives. The durable id is a client-minted bearer token and is what
	// friendship and presence are keyed on; the assertion is what a relay can actually verify, and
	// is what a ban keys on. Sending both here means one call site declares everything this peer
	// claims to be, rather than two that can drift.
	//
	// "" when nobody is logged in, which sendRelayIdentity treats as "forget it" - so this is a
	// no-op for a LAN player, an offline player and anyone without an account, forever.
	transport->sendRelayIdentity(GXPlayerIdentity::getVerifiedAssertionText());
}

/// Re-declare when the identity changes while the lobby is open: a /login or /logout must reach the relay, and
/// Transport's own 30 s resend is a no-op while m_relayIdentity is empty. Compared by value.
// Keep a fingerprint, not a copy: a copy would be a second bearer token living as long as the process. A 64-bit
// FNV-1a only has to detect a change; a collision costs one skipped re-declare (about 2^-64).
static unsigned long long gxAssertionFingerprint( const char *s )
{
	unsigned long long h = 1469598103934665603ULL;		// FNV-1a 64 offset basis
	for (int i = 0; s[i] != '\0' && i < GX_ASSERTION_MAX; ++i)
	{
		h ^= (unsigned char)s[i];
		h *= 1099511628211ULL;							// FNV-1a 64 prime
	}
	return h;
}

static void relayRedeclareIdentityIfChanged()
{
	static unsigned long long s_lastDeclared = gxAssertionFingerprint("");

	const char *now = GXPlayerIdentity::getVerifiedAssertionText();
	if (now == NULL)
		now = "";
	const unsigned long long fp = gxAssertionFingerprint(now);
	if (fp == s_lastDeclared)
		return;

	s_lastDeclared = fp;
	// Another ACCOUNT, not a renewed sign-in: every exchange, draft and invite was the other one's.
	{
		static AsciiString s_lastSub;
		const char *sub = GXPlayerIdentity::getVerifiedSub();
		if (s_lastSub.compare(sub != nullptr ? sub : "") != 0)
		{
			s_lastSub = (sub != nullptr) ? sub : "";
			relayClearRemotePeers();
			relayClearSocialSession();
			s_inviteOwedHandle[0] = '\0';
			if (s_whisperPeer != 0)
				s_whisperPeer = GX_WHISPER_GONE;
			relayCloseInvite(FALSE);
		}
	}

	// GeneralsX: The lobby presence socket follows every change too, and
	// above the transport guard for the reason relayDeclareIdentity gives. A /login that completes
	// while the player sits in the lobby has to reach BOTH sockets, or the shared room goes on
	// treating them as nobody; a /logout has to clear BOTH, or the relay keeps applying that account's
	// role and sanctions to the presence member. (A sign-out also clears it directly, in
	// GXLobbySignOut - this is the change detector catching up, and a repeat clear is a no-op.)
	if (TheGXLobbyPresence != NULL)
		TheGXLobbyPresence->setIdentity(now);

	Transport *transport = relayTransport();
	if (transport == nullptr)
		return;
	// "" is the clear, and sendRelayIdentity turns it into the wire clear rather than silence.
	transport->sendRelayIdentity(now);
}

/// Ask which friends are connected. At most 16 per datagram, which is the relay's MAX_SEEN_IDS.
///
/// PAGINATION IS NOT IMPLEMENTED AND THAT IS A STATED LIMITATION, not an oversight: with more than
/// 16 friends the first 16 get presence and the rest read as unknown. The alternative - rotating
/// which page is asked for - would make the panel flicker between "online" and "unknown" for the
/// same person, which is worse than a stable "I do not know".
static void relayPollPresence()
{
	Transport *transport = relayTransport();
	if (transport == nullptr)
		return;

	// A second question while the first is unanswered POISONS both, in Transport, by design - GXHERE
	// carries no request id and a mispaired answer reports a stranger's presence against a friend.
	// So do not fire one off the back of a /friend the player typed twice in a row: that would cost
	// a whole poll interval of "checking..." for no reason. The background tick is 30 s; this only
	// has to be short enough not to feel like the panel is ignoring the command.
	static const UnsignedInt PRESENCE_MIN_GAP_MS = 3000;
	const UnsignedInt now = timeGetTime();
	if (s_presenceLastPollMs != 0 && (now - s_presenceLastPollMs) < PRESENCE_MIN_GAP_MS)
		return;

	// Built into a LOCAL snapshot and copied in only on success. Writing straight into
	// s_presenceAsked would break the pairing on the failure path: the ids would have been replaced
	// while s_presenceMask and s_presenceKnownCount still described the PREVIOUS question, and
	// relayPresenceFor would then report one friend's presence against another's name.
	const Int have = GXPlayerIdentity::getFriendCount();
	Int n = 0;
	char snapshot[16][GX_LOBBY_ID_MAX];
	const char *ids[16];
	for (Int i = 0; i < have && n < 16; ++i)
	{
		const char *id = GXPlayerIdentity::getFriendId(i);
		if (!GXPlayerIdentity::isValidPlayerId(id))
			continue;
		strlcpy(snapshot[n], id, sizeof(snapshot[n]));
		ids[n] = snapshot[n];
		++n;
	}

	if (n == 0)
	{
		s_presenceAskedCount = 0;
		s_presenceKnownCount = 0;
		return;
	}

	if (!transport->requestRelayPresence(ids, n))
		return;

	// Is this the SAME question as last time? Almost always yes - the poll runs every 30 s and a
	// friends list rarely changes - and the answer to an identical question stays valid while the
	// new one is in flight. Without this test the panel would drop back to "checking..." for one
	// round trip on every tick, which reads as the feature being broken rather than as it working.
	//
	// Compared rather than assumed, because when the list DOES change every bit after the change is
	// off by one, and a friend silently reported with somebody else's presence is the exact class of
	// wrong answer this whole feature is trying to stop being.
	Bool sameQuestion = (n == s_presenceAskedCount);
	for (Int i = 0; sameQuestion && i < n; ++i)
	{
		if (strcmp(s_presenceAsked[i], snapshot[i]) != 0)
			sameQuestion = FALSE;
	}

	for (Int i = 0; i < n; ++i)
		strlcpy(s_presenceAsked[i], snapshot[i], sizeof(s_presenceAsked[i]));
	s_presenceAskedCount = n;
	s_presenceLastPollMs = now;

	if (!sameQuestion)
		s_presenceKnownCount = 0;
}

/// Presence of one id: 1 online, 0 offline, -1 not known.
///
/// THREE VALUES, DELIBERATELY. Folding "I have not been told" into "offline" is how a relay that
/// does not speak GXSEEN turns into a friends list that confidently reports everybody as away -
/// and the deployed relay is exactly that relay today.
static Int relayPresenceFor( const char *id )
{
	if (s_presenceKnownCount <= 0 || id == nullptr || id[0] == '\0')
		return -1;
	// GeneralsX: An answer nobody has renewed is not an answer (GXFriendsKey.h).
	if (!GXPresenceAnswerCurrent(timeGetTime(), s_presenceAnsweredMs))
		return -1;
	for (Int i = 0; i < s_presenceKnownCount && i < 16; ++i)
	{
		if (strcmp(s_presenceAsked[i], id) == 0)
			return ((s_presenceMask >> i) & 1u) ? 1 : 0;
	}
	return -1;
}

// GeneralsX: The buddy overlay's window into the SAME answer. A thin
// exported wrapper rather than promoting the static: takeRelayPresence is a destructive read
// with exactly one permitted consumer (relayUpdatePresence, above), and every other reader must
// come through this lobby-side decode or the two would race and each see half the answers.
Int GXRelayPresenceFor( const char *id )
{
	return relayPresenceFor(id);
}

// GeneralsX: The Communicator's status for one friend (GXFriendsPanel::statusOf says why each
// answer). The relay-wide list is looked up by the handle kept with the friend - never by name, which a stranger can
// share - and is read only while it is current; GXSEEN covers what it cannot.
// review friends-panel: a handle names an account only in the relay process that gave it out - without RELAY_SOCIAL_KEY
// every relay restart renames everybody - so a STORED handle may match nobody, and its absence from a whole list would read
// an online friend as offline. A stored handle counts only once a presence list of THIS admission has carried it; losing the
// admission, or a relay that restarted and re-admitted us with a new secret while we stayed admitted (friends-panel:
// GXLobbyPresence::getAdmissionEpoch), forgets them all.
static std::set<std::string> s_handlesSeen;
static UnsignedInt s_handlesGen = 0;
static Bool s_handlesAdmitted = FALSE;
static UnsignedInt s_handlesEpoch = 0;
static void gxNoteSeenHandles( void )
{
	if (!gxHaveLobbyPresence())
	{
		s_handlesSeen.clear();
		s_handlesAdmitted = FALSE;
		return;
	}
	if (!s_handlesAdmitted || TheGXLobbyPresence->getAdmissionEpoch() != s_handlesEpoch)
	{
		s_handlesSeen.clear();
		s_handlesAdmitted = TRUE;
		s_handlesEpoch = TheGXLobbyPresence->getAdmissionEpoch();
		s_handlesGen = TheGXLobbyPresence->getPresenceGeneration();	// the list on hand may predate it: learn from the next one
	}
	const UnsignedInt gen = TheGXLobbyPresence->getPresenceGeneration();
	if (gen == s_handlesGen || !TheGXLobbyPresence->hasPresenceList())
		return;
	s_handlesGen = gen;
	const Int n = TheGXLobbyPresence->getPresenceCount();
	for (Int i = 0; i < n; ++i)
	{
		const char *h = TheGXLobbyPresence->getPresenceHandle(i);
		// Only handles the store keeps (a friend's or an ignored person's): bounded by the store, and nobody else's is ever
		// asked about (friends-panel - a flat cap filled up with strangers and stopped learning friends).
		const char *known = (h != nullptr && h[0] != '\0') ? GXPlayerIdentity::getIdOfHandle(h) : "";
		if (known != nullptr && known[0] != '\0')
			s_handlesSeen.insert(std::string(h));
	}
}

Int GXRelayFriendStatus( const char *id )
{
	gxNoteSeenHandles();
	const Int seen = relayPresenceFor(id);
	const Bool haveList = gxHaveLobbyPresence() && TheGXLobbyPresence->hasPresenceList();
	const Bool whole = haveList && TheGXLobbyPresence->getPresenceTotal() <= TheGXLobbyPresence->getPresenceCount();
	char state = '\0';
	const char *handle = (id != nullptr && id[0] != '\0') ? GXPlayerIdentity::getHandleOfId(id) : "";
	if (haveList && handle != nullptr && handle[0] != '\0')
	{
		const Int n = TheGXLobbyPresence->getPresenceCount();
		for (Int i = 0; i < n; ++i)
		{
			if (strcmp(TheGXLobbyPresence->getPresenceHandle(i), handle) != 0)
				continue;
			state = TheGXLobbyPresence->getPresenceState(i);
			if (state == '\0')
				state = '?';		// listed with no state letter: connected, and that is all it says
			break;
		}
	}
	const Bool handleKnown = handle != nullptr && handle[0] != '\0' && s_handlesSeen.count(std::string(handle)) != 0;
	return (Int)GXFriendsPanel::statusOf(haveList != FALSE, whole != FALSE, handleKnown != FALSE, state, seen);
}

static void relayRebuildStagingRooms()
{
	Transport *transport = relayTransport();
	if (transport == nullptr || TheGameSpyInfo == nullptr || TheLAN == nullptr)
		return;

	// GeneralsX: The transient-empty guard that used to live here is gone,
	// because the cause is now fixed at source.
	//
	// It debounced three consecutive empty sweeps before believing the browser was empty, which
	// worked but was the wrong place: Transport::requestGameList() was zeroing the list callers
	// read, so the emptiness was an artefact of the transport's own refresh and every reader would
	// have needed the same guard. The transport now double-buffers the sweep and only publishes it
	// once it has something to say, so getGameListCount() no longer reports a lobby as empty while
	// its answer is still in flight. See the note on getGameListCount() in Transport.h.
	//
	// Debouncing on top of that would only delay a lobby that has genuinely emptied.

	// IDs must survive a rebuild or the selection moves under the player's cursor:
	// RefreshGameListBox restores the selection by ID, and LobbyUtils re-sorts every time.
	RelayListedGame previous[Transport::MAX_RELAY_LISTINGS];
	const Int previousCount = s_relayGameCount;
	for (Int i = 0; i < previousCount; ++i)
		previous[i] = s_relayGames[i];
	s_relayGameCount = 0;

	TheGameSpyInfo->clearStagingRoomList();

	// addStagingRoom only marks the list dirty once the caller has said the list is complete, and
	// hasStagingRoomListChanged() is what refreshGameList() gates the redraw on. One GXLIST sweep
	// IS the complete list, so say so before adding anything.
	TheGameSpyInfo->sawFullGameList();

	const Int count = transport->getGameListCount();
	for (Int g = 0; g < count; ++g)
	{
		const Transport::RelayGameListing *listing = transport->getGameListing(g);
		if (listing == nullptr || listing->hostVirtualIP == 0)
			continue;

		// Do not offer our own game - browsing it would be dialling ourselves. The ROOM is half of
		// that test and not an optimisation: addresses are allocated per room, so every host in the
		// browser is 10.42.0.1 and so are we. Matching on the address alone hides every game.
		if (listing->hostVirtualIP == TheLAN->GetLocalIP()
			&& strcmp(listing->room, transport->getRelayRoom()) == 0)
			continue;

		// GeneralsX: Friends-only filter.
		//
		// Applied HERE rather than when drawing, so a hidden game is absent from s_relayGames as
		// well as from the listbox. That matters: relayJoinSelectedGame resolves the selected row
		// back through relayFindGameByID, and a row filtered out of the display but left in the
		// table would still be dialable from a stale selection.
		//
		// Matched on the advertised name, which is unauthenticated - see the block above. A
		// filtered browser is a convenience, never a safety property.
		if (s_relayFriendsOnly && !relayHostIsFriend(listing->name))
			continue;

		if (s_relayGameCount >= Transport::MAX_RELAY_LISTINGS)
			break;

		RelayListedGame &entry = s_relayGames[s_relayGameCount];
		entry.id = 0;
		for (Int p = 0; p < previousCount; ++p)
		{
			if (previous[p].hostVirtualIP == listing->hostVirtualIP
				&& strcmp(previous[p].room, listing->room) == 0)
			{
				entry.id = previous[p].id;
				break;
			}
		}
		if (entry.id == 0)
			entry.id = s_relayNextGameID++;
		strlcpy(entry.room, listing->room, sizeof(entry.room));
		entry.hostVirtualIP = listing->hostVirtualIP;
		entry.players = listing->players;
		entry.slots = listing->slots;
		++s_relayGameCount;

		// Prefix the row with the relay's region ("[EU] FFA 10k NO RULES"), composed here, not on the wire: the region
		// belongs to the relay we asked. GameClient/ is not digested, so presentation lives here, not in LANAPI.
		// The lobby name leads, host in parentheses; games with no lobby name get the plain row.
		UnicodeString hostName;
		if (listing->lobbyName[0] != '\0')
		{
			hostName.format(L"[%hs] %hs (%hs)", transport->getRelayRegion(),
				listing->lobbyName, listing->name);
		}
		else
		{
			hostName.format(L"[%hs] %hs", transport->getRelayRegion(), listing->name);
		}

		GameSpyStagingRoom room;
		room.init();					// resets every slot; must run before the slots are filled in
		room.setID(entry.id);
		room.setGameName(hostName);
		room.setMap(relayResolveAdvertisedMap(listing->map));

		// The relay's reply carries no exe/ini CRC, so the version check this screen would normally
		// do CANNOT be performed here. Reporting our own CRCs is the honest encoding of "unknown":
		// the alternative, zero, paints every row with the mismatch colour and refuses every join,
		// which claims a version conflict we have not detected. A genuine mismatch still fails, it
		// just fails later - the lobby's own slot-list exchange is where it surfaces.
		room.setExeCRC(TheGlobalData->m_exeCRC);
		room.setIniCRC(TheGlobalData->m_iniCRC);

		room.setHasPassword(FALSE);
		room.setAllowObservers(FALSE);
		room.setLadderIP(AsciiString::TheEmptyString);
		room.setLadderPort(0);

		// End-to-end latency is our leg (from the GXROOM/GXMEMB pair) plus the host's (GXPING, returned with the listing).
		// Both are required: ours alone gives every row the same number, the host's alone flatters a host near the relay.
		// If either is missing the cell stays blank. Both are stored so the tooltip breakdown is from one instant.
		const UnsignedInt myLegMs = (TheLAN != nullptr) ? TheLAN->getRelayRttMs() : 0;
		if (myLegMs > 0 && listing->pingMs > 0)
			room.setPingMs((Int)myLegMs + listing->pingMs, listing->pingMs);
		else
			room.setPingMs(0, 0);

		room.setReportedNumPlayers(listing->players);
		room.setReportedMaxPlayers(listing->slots);
		room.setReportedNumObservers(0);

		// Slot occupancy. The relay advertises a COUNT and the host's name, and nothing else - it
		// deliberately does not track who is in a room. So slot 0 is the host, named, and the rest
		// of the occupied slots are real (the count comes from the host's own slot list) but
		// anonymous. Numbering them rather than inventing names keeps that visible.
		for (Int s = 0; s < MAX_SLOTS; ++s)
		{
			GameSpyGameSlot *slot = room.getGameSpySlot(s);
			if (slot == nullptr)
				continue;

			if (s < listing->players)
			{
				UnicodeString slotName;
				if (s == 0)
					slotName = hostName;
				else
					slotName = TheGameText->FETCH_OR_SUBSTITUTE_FORMAT(
						"GUI:RelayLobbyOccupiedSlot", L"Player %d", s + 1);
				slot->setState(SLOT_PLAYER, slotName, (s == 0) ? listing->hostVirtualIP : 0);
			}
			else if (s < listing->slots)
			{
				slot->setState(SLOT_OPEN);
			}
			else
			{
				slot->setState(SLOT_CLOSED);
			}
			slot->setPingString(AsciiString::TheEmptyString);
		}

		TheGameSpyInfo->addStagingRoom(room);
	}
}

/// The ID of the row the player has selected, or 0.
static Int relaySelectedGameID()
{
	GameWindow *listbox = GetGameListBox();
	if (listbox == nullptr)
		return 0;

	Int selected = -1;
	GadgetListBoxGetSelected(listbox, &selected);
	if (selected < 0)
		return 0;

	// GeneralsX: 64-bit safe pointer cast, as elsewhere in this file
	return static_cast<Int>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(listbox, selected)));
}

/// The player list, filled from the SELECTED game's slots.
///
/// GameSpy filled this from chat-room presence: everyone in the lobby, whether or not they were in
/// a game. We have no presence and the relay will not give us one - it does not track identities
/// across rooms, by design. The occupants of the game you are looking at is the honest equivalent,
/// and it is the only player data that actually exists.
static void relayRefreshPlayerList()
{
	if (TheGameSpyInfo == nullptr)
		return;

	PlayerInfoMap *players = TheGameSpyInfo->getPlayerInfoMap();
	players->clear();

	GameSpyStagingRoom *room = TheGameSpyInfo->findStagingRoomByID(relaySelectedGameID());
	if (room != nullptr)
	{
		room->cleanUpSlotPointers();
		for (Int s = 0; s < MAX_SLOTS; ++s)
		{
			const GameSpyGameSlot *slot = room->getGameSpySlot(s);
			if (slot == nullptr || !slot->isHuman())
				continue;

			PlayerInfo info;
			info.m_name.translate(slot->getName());
			if (info.m_name.isEmpty())
				continue;

			// The map is keyed by the displayed name and playerTooltip looks a clicked row straight
			// back up in it without checking for a miss, so every row drawn must be a key here.
			// Everything else stays at its PlayerInfo default: profile 0, no rank, no locale, which
			// is exactly what we know about these people.
			(*players)[info.m_name] = info;
		}
	}

	PopulateLobbyPlayerListbox();
}

/// Ask the relay what games exist. The replies arrive asynchronously on the transport's own socket,
/// so nothing is waited on - relayLobbyUpdate notices the count moving and rebuilds.
static void relayRequestGameList()
{
	Transport *transport = relayTransport();
	if (transport == nullptr)
		return;

	transport->requestGameList();
	s_relayLastQueryTime = timeGetTime();
	// Any query answers "has a withdrawal happened since we last asked", so recording the serial
	// here - rather than only where the forced query is decided - is what keeps one withdrawal from
	// forcing a query on every frame that follows it.
	s_relayWithdrawSerialSeen = Transport::getAdvertWithdrawSerial();

	// A re-query that returns the same NUMBER of games can still be a different set of games -
	// one host leaves as another arrives - and the count alone would call that "no change" and
	// never redraw. Clearing what we last built from forces the settled count, whatever it turns
	// out to be, to rebuild.
	s_relayCountLastFrame = -1;
	s_relayCountLastBuilt = -1;
	s_relayListLastBuilt = 0;
}

// --- friends, ignore and the browser filter: presentation --------------------------------------

/// Point the group-room dropdown at the current filter without re-entering the toggle. Setting the
/// selection programmatically can raise GCM_SELECTED, and that handler calls relaySetFriendsOnly -
/// which returns immediately when the value has not changed, so the loop closes after one step.
static void relaySyncFilterCombo()
{
	if (comboLobbyGroupRooms == nullptr)
		return;

	const Int wanted = s_relayFriendsOnly ? 1 : 0;
	const Int entries = GadgetComboBoxGetLength(comboLobbyGroupRooms);
	for (Int i = 0; i < entries; ++i)
	{
		// GeneralsX: 64-bit safe pointer cast, as elsewhere in this file
		const Int data = static_cast<Int>(reinterpret_cast<intptr_t>(
			GadgetComboBoxGetItemData(comboLobbyGroupRooms, i)));
		if (data == wanted)
		{
			GadgetComboBoxSetSelectedPos(comboLobbyGroupRooms, i, FALSE);
			return;
		}
	}
}

static void relaySetFriendsOnly( Bool on )
{
	if (s_relayFriendsOnly == (on ? TRUE : FALSE))
		return;
	s_relayFriendsOnly = on ? TRUE : FALSE;

	// Force relayLobbyUpdate to rebuild. Its gate compares the settled game count and a content
	// fingerprint against what it last built from - and the relay's answer has not changed, only
	// our view of it has, so neither of those would ever move on their own.
	s_relayCountLastBuilt = -1;
	s_relayListLastBuilt = 0;

	relaySyncFilterCombo();

	if (s_relayFriendsOnly)
	{
		UnicodeString note;
		note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendsFilterOn",
			L"Showing only games hosted by one of your %d friend(s). Matched by name, which anyone "
			L"can claim - treat it as a shortcut, not a guarantee."),
			GXPlayerIdentity::getFriendCount());
		relaySocialSay(note, GameSpyColor[GSCOLOR_MOTD]);
	}
	else
	{
		relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendsFilterOff",
			L"Showing all games."), GameSpyColor[GSCOLOR_MOTD]);
	}
}

/// The friends panel, printed into the chat box: needs no shipped data (a .wnd edit in WindowZH.big moves dataID).
///
/// The player's own code is not printed: it is a bearer credential; /mycode prints it on demand with a warning.
static void relayPrintFriends()
{
	const Int n = GXPlayerIdentity::getFriendCount();

	UnicodeString header;
	header.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendsHeader",
		L"Friends (%d). /help lists what you can do with them."), n);
	relaySocialSay(header, GameSpyColor[GSCOLOR_MOTD]);

	if (n == 0)
	{
		relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendsEmpty",
			L"  Nobody yet. Ask somebody for their code - /mycode shows yours - and /add <code> "
			L"<name>. You are friends once you have each other."),
			GameSpyColor[GSCOLOR_MOTD]);
	}

	// GeneralsX: Refresh presence while the panel is being read. The
	// answer arrives asynchronously and lands in the NEXT print - which is why the rows below say
	// "checking" rather than "offline" when nothing has come back yet.
	relayPollPresence();

	Transport *transport = relayTransport();
	const Int listed = (transport != nullptr) ? transport->getGameListCount() : 0;

	for (Int i = 0; i < n; ++i)
	{
		const char *id = GXPlayerIdentity::getFriendId(i);
		const char *nick = GXPlayerIdentity::getFriendNick(i);
		const Bool named = (nick != nullptr && nick[0] != '\0');

		// GeneralsX: "Here in the lobby" is now an ID match wherever we
		// have exchanged a card with the slot, and only falls back to the name otherwise. That is
		// the difference between "somebody using your friend's name is in this room" and "your
		// friend is in this room", and the panel now distinguishes them.
		Bool inLobby = FALSE;
		Bool inLobbyByName = FALSE;
		UnsignedInt inLobbySlot = 0;
		for (Int s = 1; s <= GX_ROOM_SLOTS && !inLobby; ++s)
		{
			if (strcmp(relaySlotDurableId((UnsignedInt)s), id) == 0)
			{
				inLobby = TRUE;
				inLobbySlot = (UnsignedInt)s;
			}
		}
		if (!inLobby && named)
		{
			UnsignedInt ips[GX_ROOM_SLOTS];
			const Int rosterCount = gxLobbyRoster(ips, GX_ROOM_SLOTS);
			for (Int r = 0; r < rosterCount && !inLobby; ++r)
			{
				if (relayNamesMatch(gxLobbyRosterNick(r), nick))
				{
					inLobby = TRUE;
					inLobbyByName = TRUE;
					inLobbySlot = ips[r];
				}
			}
		}

		// Hosting stays a NAME match, and it is the one thing here that cannot be improved: a game
		// listing carries the host's advertised name and no identity at all. See relayHostIsFriend.
		Bool hosting = FALSE;
		if (named)
		{
			for (Int g = 0; g < listed && !hosting; ++g)
			{
				const Transport::RelayGameListing *l = transport->getGameListing(g);
				if (l != nullptr && relayNamesMatch(l->name, nick))
					hosting = TRUE;
			}
		}

		UnicodeString wideNick;
		if (named)
			wideNick.translate(AsciiString(nick));
		else
			wideNick = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendUnnamed",
				L"(no name recorded - /add their code again with a name)");

		UnicodeString where;
		if (inLobby && !inLobbyByName)
			where.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendInLobbyConfirmed",
				L"  - here in the lobby as P%d (code confirmed)"), (Int)inLobbySlot);
		else if (hosting)
			where = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendHosting",
				L"  - hosting a game in the list (matched by name)");
		else if (inLobby)
			where.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendInLobbyByName",
				L"  - someone called that is here as P%d (matched by name)"), (Int)inLobbySlot);
		else
		{
			// GeneralsX: Presence, from GXHERE. THREE states, not two: a
			// relay that does not speak GXSEEN must not make every friend read as offline, because
			// that is indistinguishable from them actually being away and it is what the deployed
			// relay would do today.
			switch (relayPresenceFor(id))
			{
				case 1:
					where = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendOnline",
						L"  - online, somewhere else on this relay");
					break;
				case 0:
					where = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendOffline",
						L"  - offline");
					break;
				default:
					where = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendPresenceUnknown",
						L"  - checking...");
					break;
			}
		}

		UnicodeString row;
		row.format(L"  %d. %ls%ls", i + 1, wideNick.str(), where.str());
		// GeneralsX: Blue, matching the player list, so "a friend" is one
		// colour everywhere instead of gold here and blue three inches to the right. The two shades
		// keep the reachable/not distinction this line already made: bright for somebody you can
		// act on right now, dim for a name on the list who is not here.
		relaySocialSay(row, (hosting || inLobby) ? GameMakeColor( 105, 190, 255, 255 )
		                                         : GameMakeColor(  95, 150, 205, 255 ));
	}

	// GeneralsX: Anyone who has asked to swap codes, so a friend request
	// is not something you have to have been looking at the chat box to notice.
	for (Int s = 1; s <= GX_PEER_KEYS; ++s)
	{
		if (!relayRequestLive(s))
			continue;
		if (relayIsRemotePeer((UnsignedInt)s))
		{
			UnicodeString remoteRow;
			remoteRow.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendPendingRemote",
				L"  %ls would like to be friends   (FRIENDS, then right-click the name)"), relayLabelFor((UnsignedInt)s).str());
			relaySocialSay(remoteRow, GameSpyColor[GSCOLOR_MOTD]);
			continue;
		}
		UnicodeString wideNick;
		wideNick.translate(AsciiString(relayRosterNickForSlot((UnsignedInt)s)));
		UnicodeString row;
		row.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendPendingRow",
			L"  P%d %ls would like to be friends   (ask them for their code, then /add it)"),
			s, wideNick.str());
		relaySocialSay(row, GameSpyColor[GSCOLOR_MOTD]);
	}

	// The ignores, so "why can I not see so-and-so" has an answer on screen. Both scopes are listed
	// and they are LABELLED differently, because "for this lobby" and "forever" are things a player
	// has to be able to tell apart before they wonder why somebody is still silent tomorrow.
	Int ignored = 0;
	for (Int s = 1; s <= GX_ROOM_SLOTS; ++s)
	{
		if (!relaySlotIsIgnored((UnsignedInt)s))
			continue;
		++ignored;

		const char *slotId = relaySlotDurableId((UnsignedInt)s);
		const Bool durable = (slotId[0] != '\0' && GXPlayerIdentity::isIgnored(slotId));

		UnicodeString wideNick;
		const char *shown = durable ? relayRosterNickForSlot((UnsignedInt)s) : s_ignoreNick[s];
		if (shown != nullptr && shown[0] != '\0')
			wideNick.translate(AsciiString(shown));

		UnicodeString row;
		row.format(durable
			? TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoredRowDurable",
				L"  Ignored permanently: P%d %ls   (/unignore P%d)")
			: TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoredRow",
				L"  Ignored in this lobby: P%d %ls   (/unignore P%d)"), s, wideNick.str(), s);
		relaySocialSay(row, GameMakeColor( 160, 160, 160, 255 ));
	}

	// The durable list can hold people who are not in this room, and they would otherwise be
	// invisible - which is the failure mode of a permanent mute nobody can see.
	const Int durableIgnores = GXPlayerIdentity::getIgnoreCount();
	if (durableIgnores > 0)
	{
		UnicodeString row;
		row.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreDurableCount",
			L"  %d player(s) are ignored permanently, in this lobby or not. /unignore <name or P3> "
			L"clears one who is here."), durableIgnores);
		relaySocialSay(row, GameMakeColor( 160, 160, 160, 255 ));
	}
	else if (ignored == 0)
	{
		relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreHint",
			L"  /ignore <name or P3> hides someone's chat. It lasts for this lobby, or forever if "
			L"you have swapped friend codes with them."),
			GameMakeColor( 160, 160, 160, 255 ));
	}
}

/// GeneralsX: How a Block or Unblock ended on the relay - see GUICallbacks.h. Said only from the relay's
/// answer (or a snapshot that shows it), never when it was merely asked (c1 P1): the local half has its own line at the click.
void GXRelayBlockSettled( const UnicodeString &name, Bool on, Int outcome, const char *code )
{
	UnicodeString note;
	if (outcome == GXFriendsSettings::DONE)
	{
		note.format(on ? TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayBlockDone",
				L"Blocked %ls for your account: it holds on every device you sign in on.")
			: TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayUnblockDone", L"Unblocked %ls for your account."), name.str());
		relaySocialSay(note, GameSpyColor[GSCOLOR_MOTD]);
		return;
	}
	note.format(on ? TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayBlockFailed",
			L"%ls is not blocked for your account; they stay blocked on this device.")
		: TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayUnblockFailed",
			L"%ls may still be blocked for your account; try Unblock again in Settings."), name.str());
	// The reason as its own sentence, so no line here composes two names' worth of %ls (chat-line-invariant.sh check 2).
	UnicodeString why;
	if (outcome == GXFriendsSettings::LOST)
		why = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayBlockWhyLost", L"The relay did not answer.");
	else if (code != nullptr && strcmp(code, "full") == 0)
		why = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayBlockWhyFull", L"Your block list is full (100).");
	else if (code != nullptr && strcmp(code, "auth") == 0)
		why = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayBlockWhyAuth", L"The relay does not have you signed in.");
	else
		why.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayBlockWhyCode", L"The relay said %hs.").str(), code != nullptr ? code : "");
	note.concat(L" ");
	note.concat(why);
	relaySocialSay(note, GameSpyColor[GSCOLOR_MOTD]);
}

/// Blocking a friend ends the friendship (the product decision), and the player is told so.
static void relayUnfriendedNote( const UnicodeString &wide )
{
	UnicodeString note;
	note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayBlockUnfriended", L"%ls is no longer on your friends list."), wide.str());
	relaySocialSay(note, GameSpyColor[GSCOLOR_MOTD]);
}

/// Ignore, or stop ignoring, one peer. `wide` is the name the player used for them, for the line that says so.
static void relayIgnorePeer( UnsignedInt slot, Bool wantIgnore, const UnicodeString &wide )
{
	// Durable only with a real identity to key it on: one keyed on a nickname would silence whoever claims that
	// name next. A slot we swapped codes with is ignored permanently, anyone else for this lobby only.
	// Copied before use: relaySlotDurableId returns a pointer into s_slotId, and the durable path drops the session entry.
	char durableId[GX_LOBBY_ID_MAX];
	strlcpy(durableId, relayPersonId(slot), sizeof(durableId));
	// GeneralsX: BLOCK: this ignore, plus the relay's block for the account (GXFriendsSyncBlock) and,
	// for a friend, the end of the friendship. The account's handle and name are read here, before anything below changes the
	// store (removeIgnore drops a handle kept only for the ignore) or moves `slot` to the remote peer.
	char handle[GX_RC_HANDLE_MAX];
	strlcpy(handle, relayIsRemotePeer(slot) ? relayRemoteHandle(slot) : relayHandleForSlot(slot), sizeof(handle));
	if (handle[0] == '\0' && durableId[0] != '\0')
		strlcpy(handle, GXPlayerIdentity::getHandleOfId(durableId), sizeof(handle));
	char nickNow[GX_LOBBY_NICK_MAX];
	strlcpy(nickNow, relayRosterNickForSlot(slot), sizeof(nickNow));
	// One person, one entry: a seat whose account we can name is ignored by account, or their handle messages would still arrive.
	const UnsignedInt seat = relayIsRemotePeer(slot) ? relaySeatOfRemote(slot) : slot;
	if (!relayIsRemotePeer(slot))
	{
		const UnsignedInt remote = relayRemotePeer(relayHandleForSlot(slot), relayRosterNickForSlot(slot));
		if (remote != 0)
			slot = remote;
	}
	if (seat != 0 && seat != slot)
		s_ignoreSlot[seat] = FALSE;
	const Bool haveId = (durableId[0] != '\0');

	Bool wentDurable = FALSE;
	if (haveId)
	{
		wentDurable = wantIgnore ? GXPlayerIdentity::addIgnore(durableId)
		                         : GXPlayerIdentity::removeIgnore(durableId);
	}
	// After the ignore, so the store keeps the handle with it (removeFriend keeps one an ignore still holds).
	const Bool unfriended = wantIgnore && haveId && GXPlayerIdentity::isFriend(durableId) && GXPlayerIdentity::removeFriend(durableId);
	GXFriendsSyncBlock(handle, wantIgnore, nickNow);		// the relay's half: told when it answers (GXRelayBlockSettled)

	// The session entry is maintained either way. On the durable path it is cleared rather than
	// set, so a player who was session-ignored and is now permanently ignored does not carry two
	// entries that expire on different rules - unless the list does not know this handle for that id: then the id alone
	// would let their handle messages through.
	const Bool covered = wentDurable && strcmp(relaySlotDurableId(slot), durableId) == 0;
	s_ignoreSlot[slot] = (wantIgnore && !covered) ? TRUE : FALSE;
	if (s_ignoreSlot[slot])
	{
		// Latch the name they hold RIGHT NOW. relaySlotIsIgnored compares against it, so the
		// entry expires by itself the moment the slot is somebody else.
		strlcpy(s_ignoreNick[slot], relayRosterNickForSlot(slot), sizeof(s_ignoreNick[slot]));
	}
	else
	{
		s_ignoreNick[slot][0] = '\0';
	}

	UnicodeString note;
	if (relayIsRemotePeer(slot))
		note.format(wantIgnore
			? TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreSetRemote", L"Ignoring %ls. You will not see their messages.")
			: TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreClearedRemote", L"No longer ignoring %ls."), wide.str());
	else if (wantIgnore && wentDurable)
		note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreSetDurable",
			L"Ignoring %ls (P%d) permanently - you have their friend code, so this survives a "
			L"restart and follows them between lobbies."), wide.str(), (Int)slot);
	else if (wantIgnore)
		note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreSet",
			L"Ignoring %ls (P%d) for this lobby. Their chat will not appear."),
			wide.str(), (Int)slot);
	else
		note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreCleared",
			L"No longer ignoring %ls (P%d)."), wide.str(), (Int)slot);
	relaySocialSay(note, GameSpyColor[GSCOLOR_MOTD]);
	if (unfriended)
		relayUnfriendedNote(wide);
	PopulateLobbyPlayerListbox();
}

// GeneralsX: Unblock from the Settings tab's list, which names accounts by handle - see GUICallbacks.h.
Bool GXRelayUnblockHandle( const char *handle, const UnicodeString &name )
{
	if (!GXLobbyPresence::isSocialHandle(handle))
		return FALSE;
	char h[GX_RC_HANDLE_MAX];
	strlcpy(h, handle, sizeof(h));			// the caller's may be the menu's payload
	char id[GX_LOBBY_ID_MAX];
	strlcpy(id, GXPlayerIdentity::getIdOfHandle(h), sizeof(id));		// copied: removeIgnore may erase what it points into
	if (id[0] != '\0' && GXPlayerIdentity::isIgnored(id))
		GXPlayerIdentity::removeIgnore(id);
	// This session's ignores of the same account: as a remote peer, and as whoever holds a room seat under that handle now.
	const UnsignedInt remote = relayFindRemotePeer(h);
	if (remote != 0)
	{
		s_ignoreSlot[remote] = FALSE;
		s_ignoreNick[remote][0] = '\0';
	}
	for (Int s = 1; s <= GX_ROOM_SLOTS; ++s)
	{
		if (s_ignoreSlot[s] && strcmp(relayHandleForSlot((UnsignedInt)s), h) == 0)
		{
			s_ignoreSlot[s] = FALSE;
			s_ignoreNick[s][0] = '\0';
		}
	}
	(void)name;		// the row's name: GXRelayBlockSettled names them when the relay answers
	GXFriendsSyncBlock(h, FALSE, NULL);
	PopulateLobbyPlayerListbox();
	return TRUE;
}

/// Handle one of this feature's slash commands. TRUE when the line was consumed.
///
/// EVERY branch under a verb we own returns TRUE, including the error paths. That is deliberate
/// and it is a safety property, not tidiness: a "/add <code>" that fell through would put the
/// player's bearer credential in front of the whole room.
///
/// GeneralsX: That is now belt AND braces. relaySubmitChat used to
/// broadcast anything it did not recognise; GXLobbyGuardUnknownCommand refuses it instead, so a
/// fallthrough here is a bug rather than a disclosure. Keep the returns anyway - the guard is the
/// backstop, not the design.
static Bool relayHandleSocialCommand( const AsciiString &verb, AsciiString rest )
{
	if (verb == "friends")
	{
		relayPrintFriends();
		return TRUE;
	}

	// /add and /remove, flattened out of /friend's sub-verbs.
	//
	// Adding is unilateral and immediate (GXPlayerIdentity::addFriend): if two people add each other that is the friendship, with no accept step. The card exchange only carries the two codes.
	//
	// The receive half stays: a peer on an older build can still send an 'fq' peer line, and an unanswered request must read as something the player can act on rather than becoming a crash or a silent drop (see relayCardLatch).
	if (verb == "add")
	{
		AsciiString code;
		rest.nextToken(&code);
		rest.trim();				// whatever is left is the name
		code.toUpper();				// codes are base32 upper; accept a lower-case paste

		if (!GXPlayerIdentity::isValidPlayerId(code.str()))
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendBadCode",
				L"That is not a friend code. A code is exactly 26 characters using A-Z and 2-7. "
			L"Usage: /add <code> <name>"), GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		// Tested here rather than inferred from addFriend's return. addFriend answers FALSE for
		// a malformed id (already excluded), for your own id, AND for a failed save - one
		// value for three causes. Reporting "that is your own code" at a read-only UserData
		// directory would send somebody hunting the wrong problem entirely.
		if (strcmp(code.str(), GXPlayerIdentity::getPlayerId()) == 0)
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendSelf",
				L"That is your own code - you cannot add yourself."), GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		if (!GXPlayerIdentity::addFriend(code.str(), rest.str()))
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendSaveFailed",
				L"Could not save your friends list. Check that GXPlayer.ini in your user data "
				L"folder is writable."), GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		if (rest.isEmpty())
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendAddedNoName",
				L"Friend added, but with no name - the game list filter matches on name, so run "
				L"/add <code> <name> again once you know what they call themselves."),
				GameSpyColor[GSCOLOR_MOTD]);
		}
		else
		{
			UnicodeString wide;
			wide.translate(rest);
			UnicodeString note;
			note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendAdded",
				L"%ls is now on your friends list. It is saved, so it survives a restart."),
				wide.str());
			relaySocialSay(note, GameSpyColor[GSCOLOR_MOTD]);
		}
		return TRUE;
	}

	if (verb == "remove")
	{
		const Int idx = relayFriendIndexByToken(rest);
		if (idx < 0)
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendNotFound",
				L"No friend by that name or code. /friends lists them."),
				GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		// COPY the id before removing. getFriendId returns a pointer into the store's own map
		// node, and removeFriend erases that node - passing the pointer straight back in would
		// be reading it after the erase.
		const AsciiString id( GXPlayerIdentity::getFriendId(idx) );
		AsciiString shownName( GXPlayerIdentity::getFriendNick(idx) );
		if (shownName.isEmpty())
			shownName = id;

		// The id came out of the store a line ago, so "not present" is not a possible cause of a
		// FALSE here and neither is a malformed id. That leaves the save, and the entry IS
		// already gone from memory at this point - so the honest report is that the change will
		// not survive a restart, not that nothing happened.
		if (!GXPlayerIdentity::removeFriend(id.str()))
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendRemoveFailed",
				L"Removed for now, but the friends list could not be written - it will come back "
				L"next time you start the game. Check that GXPlayer.ini is writable."),
				GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		UnicodeString wide;
		wide.translate(shownName);
		UnicodeString note;
		note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendRemoved",
			L"%ls removed from your friends list."), wide.str());
		relaySocialSay(note, GameSpyColor[GSCOLOR_MOTD]);
		return TRUE;
	}

	if (verb == "mycode")
	{
		const char *id = GXPlayerIdentity::getPlayerId();
		if (id == nullptr || id[0] == '\0')
		{
			// getPlayerId comes back empty when the platform CSPRNG refused, which
			// GXPlayerIdentity treats as fatal rather than inventing a guessable id, or while the
			// Windows migration has not yet brought the old GXPlayer.ini across (holdNewIdentity).
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayNoIdentity",
				L"No player identity this session - friends are unavailable. See the [GXID] line on "
				L"stderr."), GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayMyCodeWarning",
			L"Your friend code is below. Give it only to people you want as friends: anyone holding "
			L"it can appear as you to your other friends. Do not post it."),
			GameSpyColor[GSCOLOR_MOTD]);

		UnicodeString wide;
		wide.translate(AsciiString(id));
		UnicodeString note;
		note.format(L"%ls", wide.str());
		relaySocialSay(note, GameSpyColor[GSCOLOR_CHAT_OWNER]);
		return TRUE;
	}

	if (verb == "ignore" || verb == "unignore" || verb == "block" || verb == "unblock")		// Block is the ignore, plus the relay's
	{
		const Bool wantIgnore = (verb == "ignore" || verb == "block");
		rest.trim();

		if (rest.isEmpty())
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreUsage",
				L"Usage: /block <name, P3 or code>, /unblock <name, P3 or code> (or /ignore, /unignore). For a stranger it "
				L"lasts while you are in this lobby; with a friend code it is permanent, because "
				L"there is then something real to key it on."),
				GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		const UnsignedInt slot = relayResolveTargetSlot(rest);
		if (slot == 0)
		{
			// A code works on somebody who is not here. The resolver above answers for anyone present (by name, by P3, or
			// by the code of a friend whose slot is bound); present targets keep that path so the row recolours and the
			// session entry latches. The store keys ignores on ids, so a valid code goes straight at it.
			AsciiString code = rest;
			code.toUpper();				// codes are base32 upper; accept a lower-case paste
			if (GXPlayerIdentity::isValidPlayerId(code.str()))
			{
				if (strcmp(code.str(), GXPlayerIdentity::getPlayerId()) == 0)
				{
					relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreSelf",
						L"You cannot ignore yourself."), GameSpyColor[GSCOLOR_MOTD]);
					return TRUE;
				}

				// The short prefix is what gets echoed, never the whole code: the full string is a
				// bearer credential and the chat box ends up in screenshots. The nick is fetched
				// and COPIED before any mutation - store pointers die on the next write.
				UnicodeString shown;
				const char *knownNick = GXPlayerIdentity::getFriendNickById(code.str());
				if (knownNick != NULL && knownNick[0] != '\0')
				{
					shown.translate(AsciiString(knownNick));
				}
				else
				{
					char prefixBuf[8];
					strlcpy(prefixBuf, code.str(), 7);	// six characters identify it
					shown.translate(AsciiString(prefixBuf));
				}

				// Block's other halves (see relayIgnorePeer): the account's handle, read before the store changes, and the name.
				char handle[GX_RC_HANDLE_MAX];
				strlcpy(handle, GXPlayerIdentity::getHandleOfId(code.str()), sizeof(handle));
				AsciiString nickA;
				nickA.translate(shown);
				const Bool named = knownNick != NULL && knownNick[0] != '\0';		// read now: removeFriend frees what it points into
				UnicodeString note;
				if (wantIgnore)
				{
					// The return value is the SAVE, not the intent: addIgnore writes memory first
					// and answers FALSE only when persisting failed. Malformed and self are already
					// excluded above, so FALSE here has exactly one meaning.
					const Bool saved = GXPlayerIdentity::addIgnore(code.str());
					const Bool unfriended = GXPlayerIdentity::isFriend(code.str()) && GXPlayerIdentity::removeFriend(code.str());
					// The relay's half whether or not the local list saved: it is the half that outlives this session. Its
					// outcome is said when the relay answers (GXRelayBlockSettled).
					GXFriendsSyncBlock(handle, TRUE, named ? nickA.str() : NULL);
					if (saved)
						note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreSetByCode",
							L"Ignoring %ls permanently by friend code. They do not have to be here "
							L"for it to hold."), shown.str());
					else
						note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreByCodeSaveFailed",
							L"Ignoring %ls for this session, but the list could not be saved - check "
							L"that GXPlayer.ini in your user data folder is writable, or this will "
							L"not survive a restart."), shown.str());
					relaySocialSay(note, GameSpyColor[GSCOLOR_MOTD]);
					if (unfriended)
						relayUnfriendedNote(shown);
					return TRUE;
				}

				// Unignore: "was never there" and "could not save" both come back FALSE from
				// removeIgnore, so the two are told apart by asking first. Blocked by the relay alone (from another device) is
				// still blocked: the relay's half is undone without a local entry to remove.
				if (!GXPlayerIdentity::isIgnored(code.str()) && GXFriendsSyncIsBlocked(handle) && GXFriendsSyncBlock(handle, FALSE, NULL))
				{
					// told when the relay answers (GXRelayBlockSettled)
				}
				else if (!GXPlayerIdentity::isIgnored(code.str()))
				{
					note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayUnignoreByCodeAbsent",
						L"%ls is not on your ignore list."), shown.str());
				}
				else if (GXPlayerIdentity::removeIgnore(code.str()))
				{
					GXFriendsSyncBlock(handle, FALSE, NULL);		// the relay's half: told when it answers
					note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayUnignoreByCode",
						L"No longer ignoring %ls."), shown.str());
				}
				else
				{
					GXFriendsSyncBlock(handle, FALSE, NULL);		// removed in memory: the relay's half follows it
					note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayUnignoreByCodeSaveFailed",
						L"%ls is unignored for this session, but the list could not be saved - check "
						L"that GXPlayer.ini in your user data folder is writable, or they will still "
						L"be ignored after a restart."), shown.str());
				}
				if (!note.isEmpty())
					relaySocialSay(note, GameSpyColor[GSCOLOR_MOTD]);
				return TRUE;
			}

			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreNoSuchPlayer",
				L"Nobody in this lobby by that name. Chat lines are labelled [name] or [P3] - either "
				L"works - and a 26-character friend code works even when they are not here."),
				GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		if (wantIgnore && slot == relayMySlot())
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayIgnoreSelf",
				L"You cannot ignore yourself."), GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		UnicodeString wide;
		wide.translate(rest);
		relayIgnorePeer(slot, wantIgnore, wide);
		return TRUE;
	}

	// Private messages:  /msg <name|P3|friend code> <text>   and   /r <text>  (answer whoever last messaged you).
	// The line goes out as a unicast relay-header datagram to that one room slot (see relaySendPeerLine).
	// Every path returns TRUE, including errors: relaySubmitChat broadcasts what it does not recognise, so a mistyped
	// /msg would reach the whole room. Retired aliases are caught earlier by GXLobbyCommands.cpp.
	if (verb == "msg" || verb == "r")
	{
		const Bool isReply = (verb == "r");

		UnsignedInt slot = 0;
		if (isReply)
		{
			slot = s_lastDmFrom;
			rest.trim();
			if (slot == 0)
			{
				relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayMsgNoReplyTarget",
					L"Nobody has messaged you yet. /msg <name> <text> starts one."),
					GameSpyColor[GSCOLOR_MOTD]);
				return TRUE;
			}

			// REFUSE rather than send to whoever holds the slot now. Slots are recycled while a
			// lobby is open, so without this the reply to somebody who has left is delivered to
			// the stranger who replaced them - privately, and with no sign to the sender that it
			// went to the wrong person. Refusing loudly is the only acceptable behaviour here.
			Bool stillPresent = FALSE;
			const char *nowNick = relayRosterNickForSlot(slot, &stillPresent);
			if (!stillPresent || (!relayIsRemotePeer(slot) && strcmp(nowNick, s_lastDmNick) != 0))
			{
				s_lastDmFrom = 0;
				s_lastDmNick[0] = '\0';
				relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayMsgReplyTargetGone",
					L"They have left, or somebody else holds that slot now - nothing was sent. Use "
					L"/msg <name> <text> if they come back."), GameSpyColor[GSCOLOR_MOTD]);
				return TRUE;
			}
		}
		else
		{
			AsciiString target;
			rest.nextToken(&target);
			rest.trim();
			if (target.isEmpty())
			{
				relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayMsgUsage",
					L"Usage: /msg <name or P3> <text>. Only they see it. /r <text> answers the last "
					L"person who messaged you."), GameSpyColor[GSCOLOR_MOTD]);
				return TRUE;
			}

			Bool friendElsewhere = FALSE;
			if (s_whisperPeer != 0 && strcmp(target.str(), s_whisperNick) == 0)
			{
				// What the Whisper button just named, by the words it put in the chat box - for the one line it was pressed for
				// (relaySubmitChat disarms it for any other). An account is that account whatever became of its peer; a room slot
				// must still hold the name. 0 = they have left: refused, never given to somebody else of that name.
				slot = (s_whisperPeer == GX_WHISPER_GONE) ? 0 : (s_whisperHandle[0] != '\0') ? relayRemotePeer(s_whisperHandle, s_whisperNick)
					: (strcmp(relayLobbyNameOf(s_whisperPeer).str(), s_whisperNick) == 0 ? s_whisperPeer : 0);
				s_whisperPeer = 0;
			}
			else
				slot = relayResolveTargetSlot(target, &friendElsewhere);
			if (slot == 0)
			{
				// "Your friend is not here" is a different answer from "no such player", and giving
				// the second for the first sends the player hunting a spelling mistake that is not
				// there. Private messages cannot cross rooms: the relay routes on a virtual address
				// that only exists inside one room.
				relaySocialSay(friendElsewhere
					? TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayMsgFriendNotHere",
						L"They are on your friends list but not in this lobby - a private message only "
						L"reaches somebody in the same lobby.")
					: TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayMsgNoSuchPlayer",
						L"Nobody in this lobby by that name. Chat lines are labelled [name] or [P3] - "
						L"either works."), GameSpyColor[GSCOLOR_MOTD]);
				return TRUE;
			}
		}

		if (slot == relayMySlot())
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayMsgSelf",
				L"You cannot message yourself."), GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		if (rest.isEmpty())
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayMsgEmpty",
				L"Say something after the name."), GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		AsciiString body("dm ");
		body.concat(rest);
		if (!relaySendPeerLine(slot, body.str()))
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayMsgFailed",
				L"Could not send - not connected to a relay room."), GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		// Echoed locally, because the recipient is the only other copy - there is no broadcast to
		// hear ourselves on. Rendered with the arrow pointing away so a transcript cannot be
		// misread as something that was said to the room.
		UnicodeString wideTarget;
		const char *targetNick = relayRosterNickForSlot(slot);
		if (targetNick != nullptr && targetNick[0] != '\0')
			wideTarget.translate(AsciiString(targetNick));
		else
			wideTarget.format(L"P%d", (Int)slot);

		UnicodeString wideText;
		wideText.translate(rest);
		UnicodeString shown;
		shown.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayMsgSentRow",
			L"[to %ls, private] %ls"), wideTarget.str(), wideText.str());
		relaySocialSayKind(shown, GameSpyColor[GSCOLOR_MOTD], GX_NOTICE_WHISPER_SENT);
		return TRUE;
	}

	return FALSE;
}

// The seam the code-built friends panel drives. Not a second parser: the split below is what relaySubmitChat does
// above the same call (skip the '/', nextToken the verb, lowercase it, trim the rest), so a button and a typed line
// reach relayHandleSocialCommand in the same state. If the chat path's parsing changes, this must change with it.
// The panel synthesises the argument text a player would type, so name and slot resolution, the code-format check
// and every error string stay in this file.
Bool GXRelayRunSocialCommand( const AsciiString &line )
{
	// isEmpty first: getCharAt has a DEBUG_ASSERTCRASH on the index, so reading [0] out of an empty
	// string is a debug-build crash even though it returns 0 in release.
	if (line.isEmpty() || line.getCharAt(0) != '/')
		return FALSE;

	AsciiString rest = line.str() + 1;
	AsciiString verb;
	rest.nextToken(&verb);
	verb.toLower();
	rest.trim();

	return relayHandleSocialCommand(verb, rest);
}

/// Are we in the relay room our own games are hosted in? TRUE without a relay.
static Bool relayInOwnRoom()
{
	Transport *t = relayTransport();
	if (t == nullptr || !t->isRelayEnabled())
		return TRUE;
	const AsciiString own(Transport::getLocalHostRoom());
	return own.compare(t->getRelayRoom()) == 0;
}

/// Host a game on the relay. Same two calls the Direct Connect screen makes; the LAN callbacks push
/// the game options screen from OnGameCreate.
// GeneralsX: `hostName` and `password` come from PopupHostGame when the
// player hosted through it; both null reproduces the previous behaviour exactly, which is what the
// LAN screens and any non-popup caller still get.
static void relayHostGame( const UnicodeString *hostName = nullptr,
                           const AsciiString *password = nullptr )
{
	if (TheLAN == nullptr)
		return;

	// A join that did not finish left us in that host's room (relayJoinGame). A game is hosted in our own.
	if (s_relayLobby && !relayInOwnRoom())
	{
		if (!SetUpOnlineLobbyLAN())
		{
			GSMessageBoxOk(TheGameText->fetch("GUI:Error"),
				TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayJoinNoRoom", L"The relay did not let us into that game's room. Try again."), nullptr);
			return;
		}
		relayDeclareIdentity();
	}

	UnsignedInt localIP = TheLAN->GetLocalIP();
	UnicodeString localIPString;
	localIPString.format(L"%d.%d.%d.%d", PRINTF_IP_AS_4_INTS(localIP));

	// This layout has no name entry (GameSpy took the name from the login). The LAN preferences hold the name
	// Direct Connect and LAN use, so a player keeps one identity across all three.
	// The Game Name typed in the popup is the lobby name (GameInfo::setLobbyName), not the host's player name.
	LANPreferences userprefs;
	UnicodeString name = userprefs.getUserName();
	if (name.isEmpty())
		name = TheGameText->fetch("GUI:Player");
	name.truncateTo(g_lanPlayerNameLength);

	// Bind the password BEFORE RequestGameCreate, or the room is advertised and joinable without it.
	// Driven through applyLobbyCommand rather than a new LANAPI setter because LANAPI is in the sourceID digest.
	// The verb takes the whole remainder of the line, so a password with spaces survives; the local echo is discarded.
	if (password != nullptr)
	{
		AsciiString cmd("/password ");
		cmd.concat(password->str());		// empty clears, exactly as typing "/password" alone does
		UnicodeString ignoredEcho;
		TheLAN->applyLobbyCommand(cmd, ignoredEcho);
	}

	TheLAN->RequestSetName(name);
	relayClaimPersistedNickname();		// relay-held half of the same identity
	TheLAN->RequestGameCreate(localIPString, TRUE);

	// AFTER RequestGameCreate, because that call is what constructs the LANGameInfo this writes to;
	// there is nothing to name before it. The next announce carries it - the periodic re-announce
	// is what publishes lobby state, so nothing needs to be re-sent by hand here.
	//
	// localIPString above is still the argument to RequestGameCreate and still has nothing to do
	// with the display name: that parameter feeds LANGameInfo's IDENTITY, which is built as
	// "%8.8X%8.8X" of IP and seed and used as the lookup key in LANAPI.cpp's game search. Passing
	// a human name there would be truncated away by g_lanGameNameLength and would break matching
	// between two lobbies that chose the same title.
	if (hostName != nullptr && !hostName->isEmpty() && TheLAN->GetMyGame() != nullptr)
	{
		AsciiString lobbyName;
		lobbyName.translate(*hostName);
		TheLAN->GetMyGame()->setLobbyName(lobbyName);	// sanitises and caps; see setLobbyName
	}
}

/// GeneralsX: PopupHostGame's relay entry point.
///
/// The popup is stock Zero Hour UI (Menus/PopupHostGame.wnd, inside WindowZH.big) and it already
/// carries a Game Name and a Game Password box. Nothing about it is edited here and nothing needs
/// to be: LANAPI.h's note that "there is no way to add a text box" is about ADDING one - editing a
/// .wnd moves dataID and every peer then refuses with DATA_DIFFERS - and this adds none. It opens a
/// layout that has shipped, unused, since the GameSpy chain that used to open it died.
Bool GXRelayLobbyIsActive( void )
{
	return s_relayLobby;
}

void GXRelayHostGameWithOptions( const UnicodeString &gameName, const AsciiString &password )
{
	relayHostGame(&gameName, &password);
}

/// Join the selected game. Order matters: take the room from the LISTING; get an identity IN THAT ROOM;
/// rebuild TheLAN (LANGameInfo snapshots the local IP); then SetLocalIP (rebinds, re-runs initRelay); then dial.
// GX_UI trace: prints the game list and the selection, since a DXVK window cannot be screen-grabbed.
static void relayTraceGameList( const char *where )
{
	static const Bool s_on = (getenv("GX_UI") != NULL);
	if (!s_on)
		return;

	GameWindow *listbox = GetGameListBox();
	Int selectedRow = -1;
	if (listbox != nullptr)
		GadgetListBoxGetSelected(listbox, &selectedRow);

	fprintf(stderr, "[GXUI] %s: listbox=%s selectedRow=%d selectedID=%d listedGames=%d\n",
		where, (listbox != nullptr) ? "present" : "NULL", selectedRow,
		relaySelectedGameID(), s_relayGameCount);
	for (Int i = 0; i < s_relayGameCount; ++i)
	{
		fprintf(stderr, "[GXUI]   row %d: id=%d room='%s' host=%d.%d.%d.%d players=%d slots=%d\n",
			i, s_relayGames[i].id, s_relayGames[i].room,
			PRINTF_IP_AS_4_INTS(s_relayGames[i].hostVirtualIP),
			s_relayGames[i].players, s_relayGames[i].slots);
	}
	fflush(stderr);
}

static void relayJoinGame( const RelayListedGame &listed );

static void relayJoinSelectedGame()
{
	if (TheLAN == nullptr)
		return;

	relayTraceGameList("join pressed");

	const Int selectedID = relaySelectedGameID();
	const RelayListedGame *game = (selectedID > 0) ? relayFindGameByID(selectedID) : nullptr;
	if (game == nullptr)
	{
		GSMessageBoxOk(TheGameText->fetch("GUI:Error"), TheGameText->fetch("GUI:NoGameSelected"), nullptr);
		return;
	}

	relayJoinGame(*game);
}

/// Join a listed game, from the selection or from an invite.
static void relayJoinGame( const RelayListedGame &listed )
{
	const RelayListedGame *game = &listed;
	// GeneralsX: No refusal on the listing's count. It cannot tell a started game from a full one - the start
	// closes every open slot, so a running match lists n/n and read "the room is full" - and it is not the host's answer
	// anyway: the host says "already started" or "full" itself, and a relay-proven admin may still be seated in a full one.

	const UnsignedInt hostIP = game->hostVirtualIP;
	AsciiString targetRoom(game->room);

	// Deliberately NOT SetLobbyAttemptHostJoin(TRUE). On the GameSpy path that flag is cleared by a
	// response from the peer thread, and there is no peer thread here: a join that times out would
	// leave it set forever, and Back is gated on it too - so a single unreachable host would lock
	// the player on this screen with every button dead. LANAPI already refuses a second attempt
	// (RequestGameJoinDirectConnect answers RET_BUSY while m_pendingAction is set), which is the
	// same protection the Direct Connect screen relies on.

	Transport *transport = TheLAN->getTransport();
	if (transport != nullptr && transport->isRelayEnabled() && !targetRoom.isEmpty()
		&& strcmp(targetRoom.str(), transport->getRelayRoom()) != 0)
	{
		OptionPreferences optprefs;
		const AsciiString relayHost = optprefs.getRelayAddress();

		UnsignedInt joinIP = 0;
		if (Transport::enterRelayRoom(relayHost.str(), targetRoom.str(), joinIP))
		{
			DEBUG_LOG(("relayJoinSelectedGame - moving from room '%s' to '%s'; we are %d.%d.%d.%d there",
				transport->getRelayRoom(), targetRoom.str(), PRINTF_IP_AS_4_INTS(joinIP)));

			delete TheLAN;
			TheLAN = GXCreateLobbyLANAPI();
			DEBUG_ASSERTCRASH(TheLAN->GetMyGame() == nullptr,
				("relayJoinSelectedGame - a LANGameInfo already exists and has snapshotted the old local IP; SetLocalIP below will not reach it"));
			TheLAN->init();
			TheLAN->SetLocalIP(joinIP);

			// The browser was built from the old transport's replies and the new one has heard
			// nothing yet. Re-ask, so a failed join leaves a screen that refills itself instead of
			// an empty list.
			relayRequestGameList();
		}
		else
		{
			// Dialling anyway would reach the relay but never the host: we are not a member of the
			// room the packet has to be forwarded in. Say so rather than letting it time out as a
			// generic unreachable peer.
			DEBUG_LOG(("relayJoinSelectedGame - the relay would not give us an identity in room '%s'", targetRoom.str()));
			GSMessageBoxOk(TheGameText->fetch("GUI:JoinFailedDefault"),
				TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayJoinNoRoom", L"The relay did not let us into that game's room. Try again."), nullptr);
			return;		// the address is that room's: dialled from any other it is another host's
		}
	}

	LANPreferences userprefs;
	UnicodeString name = userprefs.getUserName();
	if (name.isEmpty())
		name = TheGameText->fetch("GUI:Player");
	name.truncateTo(g_lanPlayerNameLength);

	TheLAN->RequestSetName(name);
	relayClaimPersistedNickname();		// relay-held half of the same identity
	TheLAN->RequestGameJoinDirectConnect(hostIP);
}

/// Per-frame work for the relay lobby. Nothing else pumps the transport on this screen, and without
/// a pump the relay's replies sit in the socket and the browser stays empty - the same trap that
/// made the headless driver have to pump LANAPI itself.
static void relayLobbyUpdate()
{
	if (TheLAN == nullptr)
		return;

	Transport *transport = relayTransport();
	if (transport == nullptr)
		return;

	TheLAN->update();

	// Re-ask on the same cadence the screen already refreshes on, so a game that appears or dies
	// after we arrived shows up without the player pressing anything. Hosts re-advertise every 5 s
	// and the relay delists purely by not hearing from them, so this is also how a dead host leaves
	// the list.
	//
	// GeneralsX: Except after a withdrawal, which is not something to wait
	// out a poll for: the relay has already been told the game is gone, so the answer to the next
	// query is known to differ from the one on screen. Compared as a serial rather than timed, so
	// this fires exactly once per withdrawal however long the frame took.
	if (s_relayLastQueryTime == 0
		|| Transport::getAdvertWithdrawSerial() != s_relayWithdrawSerialSeen
		|| (time_t)(s_relayLastQueryTime + gameListRefreshInterval) <= (time_t)timeGetTime())
	{
		relayRequestGameList();
	}

	// GeneralsX: Rebuild when the list's CONTENT changes, not only when the
	// number of games does.
	//
	// The old test was `count != s_relayCountLastBuilt`, so a row was only ever rebuilt when a game
	// appeared or disappeared. A player joining or leaving an EXISTING game changes that game's
	// players field and nothing else - the count is still 1 - so the Slots column sat at its old
	// value until the player hit Refresh by hand. That was reported as the browser "not being
	// realtime", and it was: the data arrived every 3 s and was then discarded.
	//
	// Fingerprint deliberately EXCLUDES the ping. Latency moves on its own and would otherwise
	// rebuild the list every sweep for a number that is already redrawn in place.
	const Int count = transport->getGameListCount();

	UnsignedInt listPrint = 2166136261u;			// FNV-1a over the fields that are rendered
	for (Int g = 0; g < count; ++g)
	{
		const Transport::RelayGameListing *l = transport->getGameListing(g);
		if (l == nullptr)
			continue;

		const char *bytes[3] = { l->room, l->name, l->map };
		for (Int b = 0; b < 3; ++b)
		{
			for (const char *c = bytes[b]; *c != '\0'; ++c)
				listPrint = (listPrint ^ (UnsignedInt)(unsigned char)*c) * 16777619u;
			listPrint = (listPrint ^ 0xFFu) * 16777619u;	// field terminator
		}

		const UnsignedInt nums[3] = { l->hostVirtualIP, (UnsignedInt)l->players, (UnsignedInt)l->slots };
		for (Int n = 0; n < 3; ++n)
		{
			for (Int shift = 0; shift < 32; shift += 8)
				listPrint = (listPrint ^ ((nums[n] >> shift) & 0xFFu)) * 16777619u;
		}
	}

	if (count == s_relayCountLastFrame
		&& (count != s_relayCountLastBuilt || listPrint != s_relayListLastBuilt))
	{
		s_relayCountLastBuilt = count;
		s_relayListLastBuilt = listPrint;
		relayRebuildStagingRooms();

		// Redraw directly rather than through refreshGameList(), which only redraws when
		// hasStagingRoomListChanged() says so - and that flag is only ever raised by addStagingRoom.
		// A sweep that returns NO games adds nothing, so it never raises it, and the screen would go
		// on showing rows for games that have all gone away. That is the one case where a redraw
		// matters most: every row on screen is now unjoinable.
		RefreshGameListBoxes();

		// A game we had selected may be gone. Nothing else notices, because the selection ID stays
		// whatever it was and the player list would keep showing a room that no longer exists.
		s_relaySelectedID = -1;
	}
	s_relayCountLastFrame = count;

	const Int selectedID = relaySelectedGameID();
	if (selectedID != s_relaySelectedID)
	{
		s_relaySelectedID = selectedID;
		relayRefreshPlayerList();

		// Join follows the selection here too, not just on a click: a rebuild can drop the game the
		// player had highlighted, and Join would otherwise stay lit over nothing.
		if (buttonJoin)
			buttonJoin->winEnable(selectedID > 0);
	}
}

#if defined(RTS_DEBUG)
Bool g_fakeCRC = FALSE;
Bool g_debugSlots = FALSE;
#endif

std::list<PeerResponse> TheLobbyQueuedUTMs;

// GeneralsX: handleLobbySlashCommands is DELETED, not preserved.
//
// It was the GameSpy lobby's /host /me /refresh (/fakecrc /slots in debug) interceptor, and it
// has been unreachable in this build since the Online button started pushing WOLCustomLobby.wnd
// directly: nothing calls StartPatchCheck, so nothing reaches startOnline, so the GameSpy login
// screens are never pushed, TheGameSpyPeerMessageQueue stays null, s_relayLobby is always TRUE,
// and the relay branch break'd before the only call site. The relay path's commands live in the
// shared GXLobbyCommands table and relayHandleSocialCommand. g_fakeCRC and g_debugSlots survive
// above - WOLGameSetupMenu and the staging-room CRC path still read them; only the toggles died
// with the dead screen.

static Bool s_tryingToHostOrJoin = FALSE;
// GeneralsX: The sign-out request flags - see gxDrainSignOut.
static Bool s_signOutAsk = FALSE;	///< Sign Out was pressed: show the confirmation next frame
static Bool s_signOutGo = FALSE;	///< Yes was pressed and the sign-out DONE: leave (or explain) next frame
static GXSignOutResult s_signOutResult = GX_SIGNOUT_NOT_SIGNED_IN;	///< what that sign-out achieved
// GeneralsX: relayReacquireIfStranded's rebind failed and took the socket with it.
static Bool s_reacquireRebindOwed = FALSE;
void SetLobbyAttemptHostJoin(Bool start)
{
	s_tryingToHostOrJoin = start;
	// Create Game was cancelled (PopupHostGame) or the lobby was entered: the invite that was waiting for that game is over.
	if (!start)
		s_inviteOwedHandle[0] = '\0';
}

// Tooltips -------------------------------------------------------------------------------

static void playerTooltip(GameWindow *window,
													WinInstanceData *instData,
													UnsignedInt mouse)
{
	Int x, y, row, col;
	x = LOLONGTOSHORT(mouse);
	y = HILONGTOSHORT(mouse);

	GadgetListBoxGetEntryBasedOnXY(window, x, y, row, col);

	if (row == -1 || col == -1)
	{
		TheMouse->setCursorTooltip( UnicodeString::TheEmptyString);//TheGameText->fetch("TOOLTIP:PlayersInLobby") );
		return;
	}

	// GeneralsX: Same crash as gameTooltip, same screen, same window of
	// frames - see the long note in Core/.../GameSpy/LobbyUtils.cpp. WOLLobbyMenuShutdown calls
	// TearDownGameSpy(), which nulls TheGameSpyInfo, and then leaves the layout on screen animating
	// out; this listbox keeps its tooltip func the whole time, so pointer motion over a populated
	// row loads through a null vtable. Line 1338 clears the module's own listboxLobbyPlayers
	// handle, which does nothing for the GameWindow that actually still carries the callback.
	if (TheGameSpyInfo == nullptr)
	{
		if (TheMouse != nullptr)
			TheMouse->setCursorTooltip( UnicodeString::TheEmptyString );
		return;
	}

	UnicodeString uName = GadgetListBoxGetText(window, row, COLUMN_PLAYERNAME);
	AsciiString aName;
	aName.translate(uName);

	PlayerInfoMap::iterator it = TheGameSpyInfo->getPlayerInfoMap()->find(aName);

	// The invariant that every drawn row is a key in this map is maintained by convention only -
	// the note at the top of this file says so outright. A row left on screen after the map has
	// been repopulated is enough to miss, and &(end()->second) is a fault, not an empty tooltip.
	if (it == TheGameSpyInfo->getPlayerInfoMap()->end())
	{
		if (TheMouse != nullptr)
			TheMouse->setCursorTooltip( UnicodeString::TheEmptyString );
		return;
	}

	PlayerInfo *info = &(it->second);
	Bool isLocalPlayer = (TheGameSpyInfo->getLocalName().compareNoCase(info->m_name) == 0);

	if (col == 0)
	{
		if (info->m_preorder)
		{
			TheMouse->setCursorTooltip( TheGameText->fetch("TOOLTIP:LobbyOfficersClub") );
		}
		else
		{
			TheMouse->setCursorTooltip( UnicodeString::TheEmptyString);
		}
		return;
	}

	AsciiString	playerLocale = info->m_locale;
	AsciiString localeIdentifier;
	localeIdentifier.format("WOL:Locale%2.2d", atoi(playerLocale.str()));
	Int					playerWins   = info->m_wins;
	Int					playerLosses = info->m_losses;
	UnicodeString	playerInfo;
	playerInfo.format(TheGameText->fetchGameOnly("TOOLTIP:PlayerInfo"), TheGameText->fetch(localeIdentifier).str(), playerWins, playerLosses);

	UnicodeString tooltip = UnicodeString::TheEmptyString;//TheGameText->fetch("TOOLTIP:PlayersInLobby");
	if (isLocalPlayer)
	{
		tooltip.format(TheGameText->fetchGameOnly("TOOLTIP:LocalPlayer"), uName.str());
	}
	else
	{
		// not us
		if (TheGameSpyInfo->getBuddyMap()->find(info->m_profileID) != TheGameSpyInfo->getBuddyMap()->end())
		{
			// buddy
			tooltip.format(TheGameText->fetchGameOnly("TOOLTIP:BuddyPlayer"), uName.str());
		}
		else
		{
			if (info->m_profileID)
			{
				// non-buddy profiled player
				tooltip.format(TheGameText->fetchGameOnly("TOOLTIP:ProfiledPlayer"), uName.str());
			}
			else
			{
				// non-profiled player
				tooltip.format(TheGameText->fetchGameOnly("TOOLTIP:GenericPlayer"), uName.str());
			}
		}
	}

	if (info->isIgnored())
	{
		tooltip.concat(TheGameText->fetch("TOOLTIP:IgnoredModifier"));
	}

	if (info->m_profileID)
	{
		tooltip.concat(playerInfo);
	}

	Int rank = 0;
	Int i = 0;
	while( info->m_rankPoints >= TheRankPointValues->m_ranks[i + 1])
		++i;
	rank = i;
	AsciiString sideName = "GUI:RandomSide";
	if (info->m_side > 0)
	{
		const PlayerTemplate *fac = ThePlayerTemplateStore->getNthPlayerTemplate(info->m_side);
		if (fac)
		{
			sideName.format("SIDE:%s", fac->getSide().str());
		}
	}
	AsciiString rankName;
	rankName.format("GUI:GSRank%d", rank);
	UnicodeString tmp;
	tmp.format(L"\n%ls %ls", TheGameText->fetch(sideName).str(), TheGameText->fetch(rankName).str());
	tooltip.concat(tmp);

	TheMouse->setCursorTooltip( tooltip, -1, nullptr, 1.5f ); // the text and width are the only params used.  the others are the default values.
}

static void populateGroupRoomListbox(GameWindow *lb)
{
	if (!lb)
		return;

	GadgetComboBoxReset(lb);
	Int indexToSelect = -1;
	GroupRoomMap::iterator iter;

	// now populate the combo box
	for (iter = TheGameSpyInfo->getGroupRoomList()->begin(); iter != TheGameSpyInfo->getGroupRoomList()->end(); ++iter)
	{
		GameSpyGroupRoom room = iter->second;
		if (room.m_groupID != TheGameSpyConfig->getQMChannel())
		{
			DEBUG_LOG(("populateGroupRoomListbox(): groupID %d", room.m_groupID));
			if (room.m_groupID == TheGameSpyInfo->getCurrentGroupRoom())
			{
				Int selected = GadgetComboBoxAddEntry(lb, room.m_translatedName, GameSpyColor[GSCOLOR_CURRENTROOM]);
				GadgetComboBoxSetItemData(lb, selected, (void *)(room.m_groupID));
				indexToSelect = selected;
			}
			else
			{
				Int selected = GadgetComboBoxAddEntry(lb, room.m_translatedName, GameSpyColor[GSCOLOR_ROOM]);
				GadgetComboBoxSetItemData(lb, selected, (void *)(room.m_groupID));
			}
		}
		else
		{
			DEBUG_LOG(("populateGroupRoomListbox(): skipping QM groupID %d", room.m_groupID));
		}
	}

	GadgetComboBoxSetSelectedPos(lb, indexToSelect);
}

static const char *const rankNames[] = {
	"Private",
	"Corporal",
	"Sergeant",
	"Lieutenant",
	"Captain",
	"Major",
	"Colonel",
	"General",
	"Brigadier",
	"Commander",
};
static_assert(ARRAY_SIZE(rankNames) == MAX_RANKS, "Incorrect array size");


const Image* LookupSmallRankImage(Int side, Int rankPoints)
{
	if (rankPoints == 0)
		return nullptr;

	Int rank = 0;
	Int i = 0;
	while( rankPoints >= TheRankPointValues->m_ranks[i + 1])
		++i;
	rank = i;

	if (rank < 0 || rank >= 10)
		return nullptr;

	AsciiString sideStr = "N";
	switch(side)
	{
		case 2:  //USA
		case 5:  //Super Weapon
		case 6:  //Laser
		case 7:  //Air Force
			sideStr = "USA";
			break;

		case 3:  //China
		case 8:  //Tank
		case 9:  //Infantry
		case 10: //Nuke
			sideStr = "CHA";
			break;

		case 4:  //GLA
		case 11: //Toxin
		case 12: //Demolition
		case 13: //Stealth
			sideStr = "GLA";
			break;
	}

	AsciiString fullImageName;
	fullImageName.format("%s-%s", rankNames[rank], sideStr.str());
	const Image *img = TheMappedImageCollection->findImageByName(fullImageName);
	DEBUG_ASSERTLOG(img, ("*** Could not load small rank image '%s' from TheMappedImageCollection!", fullImageName.str()));
	return img;
}

static Int insertPlayerInListbox(const PlayerInfo& info, Color color)
{
	UnicodeString uStr;
	uStr.translate(info.m_name);

	Int currentRank = info.m_rankPoints;
	Int currentSide = info.m_side;
	/* since PersistentStorage updates now update PlayerInfo, we don't need this.
	if (info.m_profileID)
	{
		PSPlayerStats psStats = TheGameSpyPSMessageQueue->findPlayerStatsByID(info.m_profileID);
		if (psStats.id)
		{
			currentRank = CalculateRank(psStats);

			PerGeneralMap::iterator it;
			Int numGames = 0;
			for(it = psStats.games.begin(); it != psStats.games.end(); ++it)
			{
				if(it->second >= numGames)
				{
					numGames = it->second;
					currentSide = it->first;
				}
			}
			if(numGames == 0 || psStats.gamesAsRandom >= numGames )
			{
				currentSide = 0;
			}
		}
	}
	*/

	Bool isPreorder = TheGameSpyInfo->didPlayerPreorder(info.m_profileID);

	const Image *preorderImg = TheMappedImageCollection->findImageByName("OfficersClubsmall");
	Int w = (preorderImg)?preorderImg->getImageWidth():10;
	//Int h = (preorderImg)?preorderImg->getImageHeight():10;
	w = min(GadgetListBoxGetColumnWidth(listboxLobbyPlayers, 0), w);
	Int h = w;
	if (!isPreorder)
		preorderImg = nullptr;

	const Image *rankImg = LookupSmallRankImage(currentSide, currentRank);

#if 0  //Officer's Club (preorder image) no longer used in Zero Hour
	Int index = GadgetListBoxAddEntryImage(listboxLobbyPlayers, preorderImg, -1, 0, w, h);
	GadgetListBoxAddEntryImage(listboxLobbyPlayers, rankImg, index, 1, w, h);
	GadgetListBoxAddEntryText(listboxLobbyPlayers, uStr, color, index, 2);
#else
	Int index = GadgetListBoxAddEntryImage(listboxLobbyPlayers, rankImg, -1, 0, w, h);
	GadgetListBoxAddEntryText(listboxLobbyPlayers, uStr, color, index, 1);
#endif
	return index;
}


// ==============================================================================================
// GeneralsX @feature THE SECTIONED PLAYER LIST AND ITS TABS.
//
// Who is online, in sections - ADMINS and MODERATORS on top whatever they are doing, then IN LOBBY, IN GAME LOBBY, PLAYING
// and AFK - under four retail tabs: All | Friends | In Game | AFK. The data is the relay's (GXLobbyPresence's GXPLST list:
// everyone on the relay, at the furthest place the relay sees them); against a relay without it, the same sections are
// built from this shard's roster, where everyone is IN LOBBY.
//
// THE LOOK IS THE GAME'S. The tabs are the Select Map popup's radio buttons - the same mapped images, colours and font,
// made at runtime from WOLMapSelectMenu.wnd's own draw data, so no .wnd or .big changes. A header is not a row of text in
// the player colours (the first mockup read as player names): its cells are blank and the stock listbox draw is followed
// by an overlay - a collapse arrow, the label in small bold capitals, the count apart, a rule to the edge - in the tabs'
// lavender and frame blue. Clicking a header collapses or opens its section.
//
// Row geometry is the stock listbox's own (W3DListBox.cpp drawListBoxText: rows start 4 px down, displayPos scrolled,
// each row height + 1), so the overlay lands on the rows the listbox drew.
// ==============================================================================================
enum GXPresTab { GX_PRES_TAB_ALL = 0, GX_PRES_TAB_FRIENDS, GX_PRES_TAB_INGAME, GX_PRES_TAB_AFK, GX_PRES_TAB_COUNT };
enum GXPresSection { GX_PRES_SEC_ADMINS = 0, GX_PRES_SEC_MODS, GX_PRES_SEC_LOBBY, GX_PRES_SEC_GAMELOBBY, GX_PRES_SEC_PLAYING,
	GX_PRES_SEC_AFK, GX_PRES_SEC_COUNT };
enum { GX_PRES_ROWS_MAX = 256 };

static Int s_presTab = GX_PRES_TAB_ALL;
static UnsignedInt s_presCollapsed = 0;					///< bit per GXPresSection
static GameWindow *s_presTabWin[GX_PRES_TAB_COUNT] = { nullptr, nullptr, nullptr, nullptr };
static GameWinDrawFunc s_presStockDraw = nullptr;
static Int s_presRowSection[GX_PRES_ROWS_MAX];			///< the section a header row heads, -1 for any other row
static Int s_presRows = 0;
/// Who a row is, stamped when it was drawn. The slot is revalidated against the roster at the click; the handle needs nothing.
struct GXPresRow
{
	UnsignedInt slot;
	char        handle[GXLobbyPresence::GX_SOC_HANDLE_MAX];
	char        nick[GX_LOBBY_NICK_MAX];
	Bool        me;
};
static GXPresRow s_presRowWho[GX_PRES_ROWS_MAX];
static ICoord2D s_presListPos = { 0, 0 };				///< the list's authored place, restored on shutdown
static ICoord2D s_presListSize = { 0, 0 };
static GameWindow *s_presList = nullptr;				///< the list gxPresUiInit changed
static Bool s_presWasMulti = FALSE;						///< ...and was authored multi-select, which shutdown puts back
static Bool s_presFromTop = FALSE;						///< a new tab opens at its top; a refresh keeps the scroll
static Bool s_presDirty = FALSE;							///< a header was clicked: refill on the next update, not inside its message
static GameFont *s_presHdrFont = nullptr;
static GameFont *s_presCountFont = nullptr;
static DisplayString *s_presHdrText[GX_PRES_SEC_COUNT] = { nullptr };
static DisplayString *s_presHdrCount[GX_PRES_SEC_COUNT] = { nullptr };

static const Color GX_PRES_LAVENDER = GameMakeColor( 178, 183, 255, 255 );	// the selected tab's caps
static const Color GX_PRES_COUNT    = GameMakeColor( 140, 146, 220, 255 );
static const Color GX_PRES_RULE     = GameMakeColor(  37,  52, 254, 255 );	// the tabs' frame blue
static const Color GX_PRES_SHADOW   = GameMakeColor(   0,   0,   0, 255 );
static const Color GX_PRES_BLANK    = GameMakeColor(   0,   0,   0,   0 );

static UnicodeString gxPresSectionLabel( Int s )
{
	switch (s)
	{
		case GX_PRES_SEC_ADMINS:    return TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresAdmins",    L"ADMINS");
		case GX_PRES_SEC_MODS:      return TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresMods",      L"MODERATORS");
		case GX_PRES_SEC_LOBBY:     return TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresLobby",     L"IN LOBBY");
		case GX_PRES_SEC_GAMELOBBY: return TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresGameLobby", L"IN GAME LOBBY");
		case GX_PRES_SEC_PLAYING:   return TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresPlaying",   L"PLAYING");
		default:                    return TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresAfk",       L"AFK");
	}
}

static UnicodeString gxPresTabLabel( Int t )
{
	switch (t)
	{
		case GX_PRES_TAB_ALL:     return TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresTabAll",     L"All");
		case GX_PRES_TAB_FRIENDS: return TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresTabFriends", L"Friends");
		case GX_PRES_TAB_INGAME:  return TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresTabInGame",  L"In Game");
		default:                  return TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresTabAfk",     L"AFK");
	}
}

/** One person on the list, from whichever source this refresh has. */
struct GXPresPerson
{
	char        state;		///< 'l' 'g' 'p' 'a' - anything else is shown as IN LOBBY
	char        role;		///< 'a' 'm' or 0
	const char *os;
	UnsignedInt slot;		///< in our shard, 0 = elsewhere
	const char *handle;		///< the account's handle, "" = none: with neither there is nobody to act on
	UnicodeString nick;
	Bool        me;
	Bool        isFriend;
	Bool        friendByName;
	Bool        ignored;
};

static Int gxPresSectionOf( const GXPresPerson &p )
{
	if (p.role == 'a') return GX_PRES_SEC_ADMINS;
	if (p.role == 'm') return GX_PRES_SEC_MODS;
	switch (p.state)
	{
		case 'g': return GX_PRES_SEC_GAMELOBBY;
		case 'p': return GX_PRES_SEC_PLAYING;
		case 'a': return GX_PRES_SEC_AFK;
		default:  return GX_PRES_SEC_LOBBY;
	}
}

/** Is `p` on tab `t`? Admins stay on top of All and Friends whatever they are doing; the other two tabs
	* are places, so an admin is on them only when there. */
static Bool gxPresOnTab( const GXPresPerson &p, Int t )
{
	switch (t)
	{
		case GX_PRES_TAB_FRIENDS: return p.isFriend || p.me || p.role == 'a';
		case GX_PRES_TAB_INGAME:  return p.state == 'g' || p.state == 'p';
		case GX_PRES_TAB_AFK:     return p.state == 'a';
		default:                  return TRUE;
	}
}

static Bool gxPresNickLess( const GXPresPerson &a, const GXPresPerson &b )
{
	return a.nick.compareNoCase(b.nick) < 0;
}

/** Draw the header overlay on the rows the stock listbox just drew. */
static void gxPresListDraw( GameWindow *window, WinInstanceData *instData )
{
	if (s_presStockDraw != nullptr)
		s_presStockDraw( window, instData );
	ListboxData *list = (ListboxData *)window->winGetUserData();
	if (list == nullptr || TheDisplay == nullptr || list->listData == nullptr)
		return;

	Int x, y, w, h;
	window->winGetScreenPosition( &x, &y );
	window->winGetSize( &w, &h );
	if (list->slider != nullptr)
	{
		Int sw, sh;
		list->slider->winGetSize( &sw, &sh );
		w -= sw;
	}
	const Int top = y + 4;
	const Int bottom = y + h - 1;
	Int rowY = top - list->displayPos;
	const Int rows = (list->endPos < s_presRows) ? list->endPos : s_presRows;
	for (Int i = 0; i < rows; ++i)
	{
		const Int rowH = list->listData[i].height + 1;
		const Int sec = s_presRowSection[i];
		if (sec >= 0 && sec < GX_PRES_SEC_COUNT && rowY + rowH > top && rowY < bottom)
		{
			// A header half scrolled out is drawn clipped to the list, like the rows around it.
			IRegion2D clip;
			clip.lo.x = x;
			clip.lo.y = top;
			clip.hi.x = x + w;
			clip.hi.y = bottom;
			const auto inY = [top, bottom]( Int py ) { return py >= top && py <= bottom; };
			const Int midY = rowY + rowH / 2;
			const Int pad = (rowH / 6 > 2) ? rowH / 6 : 2;
			// The arrow: down when open, right when collapsed - a filled triangle of horizontal or vertical lines.
			const Int a = (rowH * 3 / 10 > 4) ? rowH * 3 / 10 : 4;
			const Int ax = x + pad;
			if (BitIsSet( s_presCollapsed, 1u << sec ))
			{
				for (Int k = 0; k <= a / 2; ++k)
				{
					const Int y0 = (midY - a / 2 + k > top) ? midY - a / 2 + k : top;
					const Int y1 = (midY + a / 2 - k < bottom) ? midY + a / 2 - k : bottom;
					if (y0 <= y1)
						TheDisplay->drawLine( ax + k, y0, ax + k, y1, 1.0f, GX_PRES_LAVENDER );
				}
			}
			else
			{
				for (Int k = 0; k <= a / 2; ++k)
					if (inY( midY - a / 4 + k ))
						TheDisplay->drawLine( ax + k, midY - a / 4 + k, ax + a - k, midY - a / 4 + k, 1.0f, GX_PRES_LAVENDER );
			}
			Int tx = ax + a + pad;
			Int tw = 0, th = 0;
			if (s_presHdrText[sec] != nullptr)
			{
				s_presHdrText[sec]->getSize( &tw, &th );
				s_presHdrText[sec]->setClipRegion( &clip );
				s_presHdrText[sec]->draw( tx, midY - th / 2, GX_PRES_LAVENDER, GX_PRES_SHADOW );
				tx += tw + pad;
			}
			if (s_presHdrCount[sec] != nullptr)
			{
				s_presHdrCount[sec]->getSize( &tw, &th );
				s_presHdrCount[sec]->setClipRegion( &clip );
				s_presHdrCount[sec]->draw( tx, midY - th / 2, GX_PRES_COUNT, GX_PRES_SHADOW );
				tx += tw + pad;
			}
			const Int right = x + w - pad;
			if (right > tx && inY( midY ))
				TheDisplay->drawLine( tx, midY, right, midY, (rowH >= 30) ? 2.0f : 1.0f, GX_PRES_RULE );
		}
		rowY += rowH;
		if (rowY > bottom)
			break;
	}
}

/** The retail tab look, copied from WOLMapSelectMenu.wnd:RadioButtonSystemMaps: draw data slots 0-5. */
static void gxPresApplyTabLook( GameWindow *b )
{
	struct Slot { const char *image; UnsignedByte c[4]; UnsignedByte bc[4]; };
	static const Slot enabled[3] = {
		{ "RadioButtonEnabledLeft",   {   1,   1,   1, 160 }, {  47,  55, 168, 255 } },
		{ "RadioButtonEnabledMiddle", { 128,   0,   0,   0 }, {   0,   0,   0,   0 } },
		{ "RadioButtonEnabledRight",  { 117,  43,   1, 200 }, { 128, 128, 255, 255 } } };
	static const Slot disabled[3] = {
		{ "RadioButtonDisabledLeft",   { 128, 128, 128, 255 }, { 192, 192, 192, 255 } },
		{ "RadioButtonDisabledMiddle", { 128, 128, 128, 255 }, { 192, 192, 192, 255 } },
		{ "RadioButtonDisabledRight",  {  64,  64,  64, 255 }, { 254, 254, 254, 255 } } };
	static const Slot hilite[6] = {
		enabled[0], enabled[1], enabled[2],
		{ "RadioButtonHilightedLeft",   {   0,   1,   0, 160 }, {  47,  55, 168, 255 } },
		{ "RadioButtonHilightedMiddle", {   0, 128,   0,   0 }, { 128, 255, 128, 255 } },
		{ "RadioButtonHilightedRight",  { 117,  43,   0, 200 }, { 254, 254, 254,   0 } } };
	const auto img = []( const char *n ) { return TheMappedImageCollection ? TheMappedImageCollection->findImageByName( n ) : nullptr; };
	const auto col = []( const UnsignedByte *c ) { return GameMakeColor( c[0], c[1], c[2], c[3] ); };
	for (Int i = 0; i < 3; ++i)
	{
		b->winSetEnabledImage( i, img( enabled[i].image ) );
		b->winSetEnabledColor( i, col( enabled[i].c ) );
		b->winSetEnabledBorderColor( i, col( enabled[i].bc ) );
		b->winSetDisabledImage( i, img( disabled[i].image ) );
		b->winSetDisabledColor( i, col( disabled[i].c ) );
		b->winSetDisabledBorderColor( i, col( disabled[i].bc ) );
	}
	for (Int i = 0; i < 6; ++i)
	{
		b->winSetHiliteImage( i, img( hilite[i].image ) );
		b->winSetHiliteColor( i, col( hilite[i].c ) );
		b->winSetHiliteBorderColor( i, col( hilite[i].bc ) );
	}
	b->winSetEnabledTextColors( GameMakeColor( 255, 255, 255, 255 ), GameMakeColor( 0, 0, 0, 255 ) );
	b->winSetDisabledTextColors( GameMakeColor( 192, 192, 192, 255 ), GameMakeColor( 64, 64, 64, 255 ) );
	b->winSetHiliteTextColors( GameMakeColor( 168, 255, 12, 255 ), GameMakeColor( 0, 1, 1, 255 ) );
}

/** The tabs over the list, the list moved down under them, the header fonts and strings, the draw overlay. Once per entry
	* to the lobby screen; gxPresUiShutdown undoes what outlives the layout. */
static void gxPresUiInit( GameWindow *listbox )
{
	s_presRows = 0;
	if (listbox == nullptr || TheWindowManager == nullptr || TheDisplay == nullptr)
		return;

	GameFont *base = listbox->winGetFont();
	if (base != nullptr && TheFontLibrary != nullptr)
	{
		const Int smallSize = (base->pointSize * 4 / 5 > 6) ? base->pointSize * 4 / 5 : 6;
		s_presHdrFont = TheFontLibrary->getFont( base->nameString, smallSize, TRUE );
		s_presCountFont = TheFontLibrary->getFont( base->nameString, smallSize, FALSE );
	}
	for (Int s = 0; s < GX_PRES_SEC_COUNT; ++s)
	{
		if (TheDisplayStringManager == nullptr)
			break;
		s_presHdrText[s] = TheDisplayStringManager->newDisplayString();
		s_presHdrCount[s] = TheDisplayStringManager->newDisplayString();
		if (s_presHdrText[s] != nullptr)
		{
			s_presHdrText[s]->setFont( s_presHdrFont != nullptr ? s_presHdrFont : base );
			s_presHdrText[s]->setText( gxPresSectionLabel( s ) );
		}
		if (s_presHdrCount[s] != nullptr)
			s_presHdrCount[s]->setFont( s_presCountFont != nullptr ? s_presCountFont : base );
	}
	// Room for a whole relay-wide list (128 people), its six headers and a notice. Retail authors 1000; a modded layout may not.
	{
		ListboxData *ld = (ListboxData *)listbox->winGetUserData();
		if (ld != nullptr && ld->listLength < GXLobbyPresence::GX_PRES_MAX + GX_PRES_SEC_COUNT + 2)
			GadgetListBoxSetListLength( listbox, GXLobbyPresence::GX_PRES_MAX + GX_PRES_SEC_COUNT + 2 );
	}
	if (listbox->winGetDrawFunc() != gxPresListDraw)
	{
		s_presStockDraw = listbox->winGetDrawFunc();
		listbox->winSetDrawFunc( gxPresListDraw );
	}
	// ONE ROW AT A TIME. Retail authors this list MULTISELECT (GameSpy messaged everyone selected); nothing on the relay reads the
	// selection, so every left click only lit one more row until four were lit at once.
	s_presWasMulti = FALSE;
	{
		ListboxData *ld = (ListboxData *)listbox->winGetUserData();
		if (ld != nullptr && ld->multiSelect)
		{
			GadgetListBoxRemoveMultiSelect( listbox );
			s_presWasMulti = TRUE;
		}
	}
	s_presList = listbox;		// from here on, shutdown has something to undo

	// The tabs take the list's top: the retail tab is 22 high where the list was authored 232 high (800x600).
	Int lx, ly, lw, lh;
	listbox->winGetPosition( &lx, &ly );
	listbox->winGetSize( &lw, &lh );
	const Int tabH = lh * 22 / 232;
	const Int gap = (tabH / 8 > 2) ? tabH / 8 : 2;
	if (tabH < 8 || lw < 64)
		return;
	GameWindow *parent = listbox->winGetParent();

	// THE CAPS ARE DRAWN AT THEIR IMAGES' OWN PIXEL WIDTH (W3DRadioButton: only the height stretches), so they are a fixed
	// ~2 x 27 px whatever the screen, and a label is readable only BETWEEN them. Measured, not assumed: a "half a tab
	// height each" guess let "In Game" run under the left cap on a 1920x1080 screen.
	Int capW = 0;
	if (TheMappedImageCollection != nullptr)
	{
		const char *ends[2][2] = { { "RadioButtonEnabledLeft", "RadioButtonHilightedLeft" },
			{ "RadioButtonEnabledRight", "RadioButtonHilightedRight" } };
		for (Int side = 0; side < 2; ++side)
		{
			Int w = 0;
			for (Int v = 0; v < 2; ++v)
			{
				const Image *im = TheMappedImageCollection->findImageByName( ends[side][v] );
				if (im != nullptr && im->getImageWidth() > w)
					w = im->getImageWidth();
			}
			capW += w;
		}
	}
	const Int pad = (tabH / 8 > 2) ? tabH / 8 : 2;

	// The largest font, down to three quarters of the list's, at which the widest label fits between the caps of a tab
	// `perRow` wide; nullptr if none does.
	GameFont *tabFont = base;
	Int perRow = GX_PRES_TAB_COUNT;
	if (base != nullptr && TheFontLibrary != nullptr && TheDisplayStringManager != nullptr)
	{
		DisplayString *probe = TheDisplayStringManager->newDisplayString();
		const auto fitFor = [&]( Int cols, Int minSize ) -> GameFont *
		{
			const Int room = (lw - gap * (cols - 1)) / cols - capW - 2 * pad;
			for (Int size = base->pointSize; probe != nullptr && size >= minSize; --size)
			{
				GameFont *f = TheFontLibrary->getFont( base->nameString, size, FALSE );
				if (f == nullptr)
					continue;
				Int widest = 0;
				for (Int t = 0; t < GX_PRES_TAB_COUNT; ++t)
				{
					probe->setFont( f );
					probe->setText( gxPresTabLabel( t ) );
					const Int pw = probe->getWidth();
					widest = (pw > widest) ? pw : widest;
				}
				if (widest <= room)
					return f;
			}
			return nullptr;
		};
		const Int readable = (base->pointSize * 3 / 4 > 6) ? base->pointSize * 3 / 4 : 6;
		// One row of four where the labels fit readably (wide screens); two rows of two where they do not (4:3, the iPad).
		GameFont *f = fitFor( GX_PRES_TAB_COUNT, readable );
		if (f == nullptr)
		{
			perRow = GX_PRES_TAB_COUNT / 2;
			f = fitFor( perRow, readable );
			if (f == nullptr)
				f = fitFor( perRow, 6 );
			if (f == nullptr)
				f = TheFontLibrary->getFont( base->nameString, 6, FALSE );	// nothing fits (a modded list, a long translation): smallest, never the list's own
		}
		if (f != nullptr)
			tabFont = f;
		if (probe != nullptr)
			TheDisplayStringManager->freeDisplayString( probe );
	}
	const Int rows = (GX_PRES_TAB_COUNT + perRow - 1) / perRow;
	const Int tabW = (lw - gap * (perRow - 1)) / perRow;
	const Int band = rows * (tabH + gap);
	if (tabW < 16 || lh - band < tabH * 3)
		return;

	for (Int t = 0; t < GX_PRES_TAB_COUNT; ++t)
	{
		WinInstanceData inst;
		inst.init();
		BitSet( inst.m_style, GWS_RADIO_BUTTON | GWS_MOUSE_TRACK );
		RadioButtonData rd;
		rd.screen = 0;
		rd.group = 0x47585054;		// its own group: selecting a tab never unchecks anything else on the screen
		GameWindow *b = TheWindowManager->gogoGadgetRadioButton( parent, WIN_STATUS_ENABLED | WIN_STATUS_IMAGE,
			lx + (t % perRow) * (tabW + gap), ly + (t / perRow) * (tabH + gap), tabW, tabH, &inst, &rd, tabFont, FALSE );
		s_presTabWin[t] = b;
		if (b == nullptr)
			continue;
		// Take the list's depth, not the front: winCreate prepends, so a new tab would cover ComboBoxGroupRooms' open list,
		// which retail authors in front of the list. Same move as lanPasswordRowSendBehind (LanGameOptionsMenu.cpp).
		TheWindowManager->unlinkChildWindow( b );
		TheWindowManager->insertWindowAheadOf( b, listbox );
		b->winSetOwner( listbox->winGetOwner() );		// its clicks reach WOLLobbyMenuSystem, like the list's
		gxPresApplyTabLook( b );
		GadgetRadioSetText( b, gxPresTabLabel( t ) );
		if (t == s_presTab)
			GadgetRadioSetSelection( b, FALSE );
	}
	s_presListPos.x = lx;
	s_presListPos.y = ly;
	s_presListSize.x = lw;
	s_presListSize.y = lh;
	listbox->winSetPosition( lx, ly + band );
	listbox->winSetSize( lw, lh - band );
}

/** Undo gxPresUiInit whole - tabs gone, the list back where and how it was drawn - so a layout that outlives this screen
	* is never given a second set of tabs or moved twice. */
static void gxPresUiShutdown( void )
{
	for (Int t = 0; t < GX_PRES_TAB_COUNT; ++t)
	{
		if (s_presTabWin[t] != nullptr && TheWindowManager != nullptr)
			TheWindowManager->winDestroy( s_presTabWin[t] );
		s_presTabWin[t] = nullptr;
	}
	if (s_presList != nullptr)
	{
		if (s_presStockDraw != nullptr && s_presList->winGetDrawFunc() == gxPresListDraw)
			s_presList->winSetDrawFunc( s_presStockDraw );
		if (s_presListSize.y > 0)
		{
			s_presList->winSetPosition( s_presListPos.x, s_presListPos.y );
			s_presList->winSetSize( s_presListSize.x, s_presListSize.y );
		}
		ListboxData *ld = (ListboxData *)s_presList->winGetUserData();
		if (s_presWasMulti && ld != nullptr && !ld->multiSelect && ld->selections == nullptr)
			GadgetListBoxAddMultiSelect( s_presList );
	}
	s_presWasMulti = FALSE;
	s_presList = nullptr;
	s_presListSize.x = s_presListSize.y = 0;
	s_presDirty = FALSE;
	for (Int s = 0; s < GX_PRES_SEC_COUNT; ++s)
	{
		if (TheDisplayStringManager != nullptr)
		{
			if (s_presHdrText[s] != nullptr)
				TheDisplayStringManager->freeDisplayString( s_presHdrText[s] );
			if (s_presHdrCount[s] != nullptr)
				TheDisplayStringManager->freeDisplayString( s_presHdrCount[s] );
		}
		s_presHdrText[s] = nullptr;
		s_presHdrCount[s] = nullptr;
	}
	s_presStockDraw = nullptr;
	s_presRows = 0;
}

/** A tab was clicked: true if it was one of ours. */
static Bool gxPresTabClicked( GameWindow *control )
{
	for (Int t = 0; t < GX_PRES_TAB_COUNT; ++t)
	{
		if (control != nullptr && control == s_presTabWin[t])
		{
			s_presTab = t;
			s_presFromTop = TRUE;
			PopulateLobbyPlayerListbox();
			return TRUE;
		}
	}
	return FALSE;
}

/** A row was selected: true if it was a header, which opens or collapses its section instead of selecting anything. */
static Bool gxPresHeaderClicked( Int row )
{
	if (row < 0 || row >= s_presRows || s_presRowSection[row] < 0)
		return FALSE;
	s_presCollapsed ^= (1u << s_presRowSection[row]);
	s_presDirty = TRUE;		// the listbox is still inside its own input handling; refilling it here frees rows under it
	return TRUE;
}

/** The colours of the list, for any person (tones in GXRosterTone.h). Colour, not a marker, because the name column wraps
	* rather than clips. You (green) wins over everything; then ignored (grey, a decision the player made, which nothing
	* overrides); then friend (blue, dimmer for a name that only looks like one); everyone else white. The role's name
	* colour overrides all but ignored, so a moderator you befriended is still findable, but never ignored. */
static void gxPresColors( const GXPresPerson &p, Color *rowColor, Color *nameColor )
{
	const unsigned int rgb = gxRosterTone( p.me, p.ignored, p.isFriend, p.friendByName );
	const Color c = GameMakeColor( (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, 255 );
	*rowColor = c;
	const GXAssertRole role = GXLobbyRoleFromCode( p.role == 'a' ? "a" : (p.role == 'm' ? "m" : "") );
	*nameColor = p.ignored ? c : GXLobbyRoleNameColor( role, c );
}

/** Fill the list: tab filter, sections, headers. `people` is this refresh's source, in any order. */
static void gxPresFill( GameWindow *listbox, std::vector<GXPresPerson> &people, Int notListed )
{
	const Int keepTop = s_presFromTop ? 0 : GadgetListBoxGetTopVisibleEntry( listbox );
	s_presFromTop = FALSE;
	GadgetListBoxReset( listbox );
	s_presRows = 0;

	std::vector<GXPresPerson> bySec[GX_PRES_SEC_COUNT];
	for (size_t i = 0; i < people.size(); ++i)
		if (gxPresOnTab( people[i], s_presTab ))
			bySec[gxPresSectionOf( people[i] )].push_back( people[i] );

	Int shown = 0;
	for (Int s = 0; s < GX_PRES_SEC_COUNT; ++s)
	{
		if (bySec[s].empty())
			continue;
		std::stable_sort( bySec[s].begin(), bySec[s].end(), gxPresNickLess );
		// The header row: blank cells the listbox sizes like any other row; gxPresListDraw draws on it.
		const Int hdr = GadgetListBoxAddEntryText( listbox, UnicodeString(L" "), GX_PRES_BLANK, -1, 1 );
		if (hdr < 0)
			break;
		if (hdr < GX_PRES_ROWS_MAX)
		{
			s_presRowSection[hdr] = s;
			s_presRows = hdr + 1;
		}
		if (s_presHdrCount[s] != nullptr)
		{
			UnicodeString n;
			n.format( L"%d", (Int)bySec[s].size() );
			s_presHdrCount[s]->setText( n );
		}
		shown += (Int)bySec[s].size();
		if (BitIsSet( s_presCollapsed, 1u << s ))
			continue;
		for (size_t i = 0; i < bySec[s].size(); ++i)
		{
			const GXPresPerson &p = bySec[s][i];
			Color rowColor, nameColor;
			gxPresColors( p, &rowColor, &nameColor );
			const Int row = GadgetListBoxAddEntryText( listbox, relayPlatformLabel( p.os ), rowColor, -1, 0 );
			if (row < 0)
				break;
			GadgetListBoxAddEntryText( listbox, p.nick, nameColor, row, 1 );
			// Who the row is, for the right-click handler; row + 1 rides it, so a notice row (no item data) is nobody.
			if (row < GX_PRES_ROWS_MAX)
			{
				GXPresRow &who = s_presRowWho[row];
				who.slot = p.slot;
				who.me = p.me;
				strlcpy( who.handle, p.handle, sizeof( who.handle ) );
				AsciiString nickA;
				nickA.translate( p.nick );
				strlcpy( who.nick, nickA.str(), sizeof( who.nick ) );
				GadgetListBoxSetItemData( listbox, reinterpret_cast<void *>( static_cast<intptr_t>( row + 1 ) ), row, 0 );
				s_presRowSection[row] = -1;
				s_presRows = row + 1;
			}
		}
	}

	if (shown == 0 && !people.empty())
	{
		UnicodeString none;
		switch (s_presTab)
		{
			case GX_PRES_TAB_FRIENDS: none = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresNoFriends", L"No friends online"); break;
			case GX_PRES_TAB_INGAME:  none = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresNoInGame",  L"Nobody is in a game"); break;
			case GX_PRES_TAB_AFK:     none = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresNoAfk",     L"Nobody is away"); break;
			default: break;
		}
		if (!none.isEmpty())
		{
			const Int row = GadgetListBoxAddEntryText( listbox, none, GameSpyColor[GSCOLOR_MOTD], -1, 1 );
			if (row >= 0 && row < GX_PRES_ROWS_MAX)
			{
				s_presRowSection[row] = -1;
				s_presRows = row + 1;
			}
		}
	}

	// The relay lists at most 128 and says how many it found; the rest are not lost silently.
	if (notListed > 0)
	{
		UnicodeString more;
		more.format( TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayPresMore", L"+%d more online").str(), notListed );
		const Int row = GadgetListBoxAddEntryText( listbox, more, GameSpyColor[GSCOLOR_MOTD], -1, 1 );
		if (row >= 0 && row < GX_PRES_ROWS_MAX)
		{
			s_presRowSection[row] = -1;
			s_presRows = row + 1;
		}
	}

	// Back to where the reader was, but never past the last full screen: after a collapse the list can be shorter, and a top
	// row left where it was would hide the sections above it behind empty space.
	const Int entries = GadgetListBoxGetNumEntries( listbox );
	ListboxData *ld = (ListboxData *)listbox->winGetUserData();
	Int top = (keepTop < entries) ? keepTop : entries - 1;
	if (top > 0 && ld != nullptr && ld->listData != nullptr)
	{
		const Int total = ld->listData[entries - 1].listHeight;
		Int maxTop = 0;
		for (Int t = entries - 1; t > 0; --t)
		{
			const Int rowTop = ld->listData[t - 1].listHeight;
			if (total - rowTop >= ld->displayHeight)
			{
				maxTop = t;
				break;
			}
		}
		top = (top < maxTop) ? top : maxTop;
	}
	if (top > 0)
		GadgetListBoxSetTopVisibleEntry( listbox, top );
}

void PopulateLobbyPlayerListbox()
{

	if (!listboxLobbyPlayers)
		return;

	// The online-player list on a relay: TheGameSpyInfo's PlayerInfoMap is populated by peerchat, which a relay lacks.
	// The relay answers GXROOM with the room's membership; the request is fired here and the answer used on the
	// next refresh, so the UI never blocks. Players are named by virtual IP (last octet = room slot).
	if (s_relayLobby)
	{
		if (TheLAN == nullptr)
		{
			GadgetListBoxReset(listboxLobbyPlayers);
			s_presRows = 0;
			return;
		}
		gxLobbyRequestRoster();

		UnsignedInt ips[GX_ROOM_SLOTS];
		const Int n = gxLobbyRoster(ips, GX_ROOM_SLOTS);
		if (n > 0)
			s_relayHeardFromRelay = TRUE;
		{
			const Transport *t = relayTransport();
			if (t != nullptr && t->hasPublishedGameList())
				s_relayHeardFromRelay = TRUE;	// same relay, so it is reachable and answering
		}

		// relayMySlot() is the single answer to "which row is me" - see its notes.
		const UnsignedInt me = relayMySlot();

		// GeneralsX @feature Everyone on the relay when it says so (GXPLST); this shard's roster when not.
		// Names, platforms and roles come from the relay either way; friend / ignored / you are this client's own.
		std::vector<GXPresPerson> people;
		const Bool relayWide = gxHaveLobbyPresence() && TheGXLobbyPresence->hasPresenceList();
		const Int count = relayWide ? TheGXLobbyPresence->getPresenceCount() : n;
		for (Int i = 0; i < count; ++i)
		{
			GXPresPerson p;
			AsciiString nick;
			if (relayWide)
			{
				p.state = TheGXLobbyPresence->getPresenceState(i);
				p.role  = TheGXLobbyPresence->getPresenceRole(i);
				p.os    = TheGXLobbyPresence->getPresenceOS(i);
				p.slot  = TheGXLobbyPresence->getPresenceSlot(i);
				p.handle = TheGXLobbyPresence->getPresenceHandle(i);
				nick    = TheGXLobbyPresence->getPresenceNick(i);
				if (nick.isEmpty())
					nick.format("P%d", (Int)p.slot);	// unnamed, in our room: the roster's own fallback
				// Our room's rows act through the ROSTER (the card checks its name, the colours its slot), and the two
				// answers arrive on their own clocks. A row keeps its slot only while the roster names the same player in it;
				// otherwise it is shown as the relay-wide list has it, with no slot - never one player's name with another's
				// role or state - until the two agree again.
				if (p.slot != 0)
				{
					Bool inRoster = FALSE;
					const char *rn = relayRosterNickForSlot(p.slot, &inRoster);
					AsciiString rosterNick;
					if (rn != NULL && rn[0] != '\0')
						rosterNick = rn;
					else
						rosterNick.format("P%d", (Int)p.slot);
					if (!inRoster || rosterNick.compare(nick) != 0)
						p.slot = 0;
				}
			}
			else
			{
				// The relay-held nickname when there is one, else P<slot>.
				const char *rn = gxLobbyRosterNick(i);
				const char *role = gxLobbyRosterRole(i);
				p.state = 'l';
				p.role  = (role != NULL && (role[0] == 'a' || role[0] == 'm')) ? role[0] : '\0';
				p.os    = gxLobbyRosterOS(i);
				p.slot  = ips[i];
				p.handle = "";
				if (rn != NULL && rn[0] != '\0')
					nick = rn;
				else
					nick.format("P%d", (Int)ips[i]);
			}
			p.nick.translate(nick);
			p.me = (p.slot != 0 && p.slot == me);
			const UnsignedInt remote = relayFindRemotePeer(p.handle);
			const char *handleId = relayIdForHandle(p.handle);
			p.ignored = (p.slot != 0) ? relaySlotIsIgnored(p.slot)
				: ((remote != 0 && s_ignoreSlot[remote]) || GXPlayerIdentity::isIgnored(handleId));
			p.friendByName = FALSE;
			if (p.slot != 0)
				p.isFriend = relaySlotIsFriend(p.slot, &p.friendByName);
			else if (handleId[0] != '\0')
				p.isFriend = GXPlayerIdentity::isFriend(handleId);		// the account we swapped cards with, wherever it is
			else
			{
				// Not in our room and no account of theirs is known: the name is all there is - the rule the
				// friends' games filter already uses (relayHostIsFriend).
				p.isFriend = (relayFriendIndexByNick(nick.str()) >= 0) ? TRUE : FALSE;
				p.friendByName = TRUE;
			}
			people.push_back(p);
		}
		const Int notListed = relayWide ? TheGXLobbyPresence->getPresenceTotal() - TheGXLobbyPresence->getPresenceCount() : 0;
		gxPresFill(listboxLobbyPlayers, people, notListed);

		// Do not answer before the relay has: "Checking" until it has, then "Nobody".
		if (people.empty() && !s_relayHeardFromRelay)
		{
			GadgetListBoxAddEntryText(listboxLobbyPlayers,
				TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayLobbySearching", L"Checking who's here..."),
				GameSpyColor[GSCOLOR_MOTD], -1, 1);
		}
		else if (people.empty())
		{
			GadgetListBoxAddEntryText(listboxLobbyPlayers,
				TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayLobbyNoPlayers", L"Nobody else here yet"),
				GameSpyColor[GSCOLOR_MOTD], -1, 1);
		}
		return;
	}

	// Display players
	PlayerInfoMap *players = TheGameSpyInfo->getPlayerInfoMap();
	PlayerInfoMap::iterator it;
	BuddyInfoMap *buddies = TheGameSpyInfo->getBuddyMap();
	BuddyInfoMap::iterator bIt;
	if (listboxLobbyPlayers)
	{
		// save off old selection
		Int maxSelectedItems = GadgetListBoxGetNumEntries(listboxLobbyPlayers);
		Int *selectedIndices;
		GadgetListBoxGetSelected(listboxLobbyPlayers, (Int *)(&selectedIndices));
		std::set<AsciiString> selectedNames;
		std::set<AsciiString>::const_iterator selIt;
		std::set<Int> indicesToSelect;
		UnicodeString uStr;
		Int numSelected = 0;
		Int i=0;
		for (; i<maxSelectedItems; ++i)
		{
			if (selectedIndices[i] < 0)
			{
				break;
			}
			++numSelected;
			AsciiString selectedName;
			uStr = GadgetListBoxGetText(listboxLobbyPlayers, selectedIndices[i], COLUMN_PLAYERNAME);
			selectedName.translate(uStr);
			selectedNames.insert(selectedName);
			DEBUG_LOG(("Saving off old selection %d (%s)", selectedIndices[i], selectedName.str()));
		}

		// save off old top entry
		Int previousTopIndex = GadgetListBoxGetTopVisibleEntry(listboxLobbyPlayers);

		GadgetListBoxReset(listboxLobbyPlayers);

		// Ops
		for (it = players->begin(); it != players->end(); ++it)
		{
			PlayerInfo info = it->second;
			if (info.m_flags & PEER_FLAG_OP || TheGameSpyConfig->isPlayerVIP(info.m_profileID))
			{
				Int index = insertPlayerInListbox(info, info.isIgnored()?GameSpyColor[GSCOLOR_PLAYER_IGNORED]:GameSpyColor[GSCOLOR_PLAYER_OWNER]);

				selIt = selectedNames.find(info.m_name);
				if (selIt != selectedNames.end())
				{
					DEBUG_LOG(("Marking index %d (%s) to re-select", index, info.m_name.str()));
					indicesToSelect.insert(index);
				}
			}
		}

		// Buddies
		for (it = players->begin(); it != players->end(); ++it)
		{
			PlayerInfo info = it->second;
			bIt = buddies->find(info.m_profileID);
			if ( !(info.m_flags & PEER_FLAG_OP || TheGameSpyConfig->isPlayerVIP(info.m_profileID)) && bIt != buddies->end() )
			{
				Int index = insertPlayerInListbox(info, info.isIgnored()?GameSpyColor[GSCOLOR_PLAYER_IGNORED]:GameSpyColor[GSCOLOR_PLAYER_BUDDY]);

				selIt = selectedNames.find(info.m_name);
				if (selIt != selectedNames.end())
				{
					DEBUG_LOG(("Marking index %d (%s) to re-select", index, info.m_name.str()));
					indicesToSelect.insert(index);
				}
			}
		}

		// Everyone else
		for (it = players->begin(); it != players->end(); ++it)
		{
			PlayerInfo info = it->second;
			bIt = buddies->find(info.m_profileID);
			if ( !(info.m_flags & PEER_FLAG_OP || TheGameSpyConfig->isPlayerVIP(info.m_profileID)) && bIt == buddies->end() )
			{
				Int index = insertPlayerInListbox(info, info.isIgnored()?GameSpyColor[GSCOLOR_PLAYER_IGNORED]:GameSpyColor[GSCOLOR_PLAYER_NORMAL]);

				selIt = selectedNames.find(info.m_name);
				if (selIt != selectedNames.end())
				{
					DEBUG_LOG(("Marking index %d (%s) to re-select", index, info.m_name.str()));
					indicesToSelect.insert(index);
				}
			}
		}

		// restore selection
		if (!indicesToSelect.empty())
		{
			std::set<Int>::const_iterator indexIt = indicesToSelect.begin();
			const size_t count = indicesToSelect.size();
			size_t index = 0;
			Int *newIndices = NEW Int[count];
			while (index < count)
			{
				newIndices[index] = *indexIt;
				DEBUG_LOG(("Queueing up index %d to re-select", *indexIt));
				++index;
				++indexIt;
			}
			GadgetListBoxSetSelected(listboxLobbyPlayers, newIndices, count);
			delete[] newIndices;
		}

		if (indicesToSelect.size() != numSelected)
		{
			TheWindowManager->winSetLoneWindow(nullptr);
		}

		// restore top visible entry
		GadgetListBoxSetTopVisibleEntry(listboxLobbyPlayers, previousTopIndex);
	}

}

//-------------------------------------------------------------------------------------------------
/** Initialize the WOL Lobby Menu */
//-------------------------------------------------------------------------------------------------
void WOLLobbyMenuInit( WindowLayout *layout, void *userData )
{
	nextScreen = nullptr;
	buttonPushed = false;
	isShuttingDown = false;
	s_signOutAsk = FALSE;	// GeneralsX: never carry a request into a new visit
	s_signOutGo = FALSE;
	s_signOutResult = GX_SIGNOUT_NOT_SIGNED_IN;
	s_reacquireRebindOwed = FALSE;	// SetUpOnlineLobbyLAN below binds afresh, or a joined game keeps its live socket

	// GeneralsX: Take up presence in the SHARED lobby room.
	//
	// Idempotent, and deliberately NOT paired with a leaveLobby() in WOLLobbyMenuShutdown: this
	// screen is torn down when you join a game, and dropping presence there is precisely the
	// behaviour being fixed - the person in a game-setup screen is the one everyone else most wants
	// to see and talk to. The socket lives for the process and costs one small datagram every 5 s.
	//
	// It opens nothing when no relay is configured, so LAN-only players are unaffected.
	if (TheGXLobbyPresence != NULL)
	{
		TheGXLobbyPresence->enterLobby();
	}

	// Clear LANbuttonPushed here, like every other lobby Init: it latches "a screen transition is in flight", and
	// LANAPI::update() then stops draining its receive loop. OnHostLeave and OnPlayerLeave pop back onto THIS screen,
	// so without the clear LANAPI stays dead: no game list refresh, no chat, Accept does nothing.
	LANbuttonPushed = false;

	SetLobbyAttemptHostJoin(FALSE); // not trying to host or join

	gameListRefreshTime = 0;
	playerListRefreshTime = 0;

	// GeneralsX: Matchmaking. Decide, once, who is driving this screen.
	//
	// A null peer message queue means no GameSpy backend was ever started - which is now the only
	// way anyone reaches this layout, since the Online button pushes it directly instead of running
	// the patch-check -> login -> peerchat chain. Everything GameSpy-shaped below is skipped in that
	// case, and every one of those calls would otherwise dereference a null queue.
	//
	// This runs BEFORE the singletons are touched, because SetUpOnlineLobbyLAN destroys and rebuilds
	// TheLAN and the relay identity has to be pinned before any LANGameInfo exists.
	s_relayLobby = (TheGameSpyPeerMessageQueue == nullptr);
	if (s_relayLobby)
	{
		relayResetGameTable();

		// Do not re-derive our identity if we are already in somebody else's game room: SetUpOnlineLobbyLAN() destroys
		// TheLAN and asks for an address in our own empty room, which always returns 10.42.0.1.
		// LANAPI::update() skips datagrams with senderIP == m_localIP, so everything from the host would be discarded
		// as our own echo. Claim a fresh identity only when we hold none in a joined game.
		const Transport *heldTransport = (TheLAN != nullptr) ? TheLAN->getTransport() : nullptr;
		const Bool alreadyInAGameRoom =
			(heldTransport != nullptr) && heldTransport->isRelayEnabled()
			&& (TheLAN->GetMyGame() != nullptr);

		if (!alreadyInAGameRoom)
			SetUpOnlineLobbyLAN();
		else
			DEBUG_LOG(("WOLLobbyMenuInit - keeping the identity we hold in the joined game's room"));

		if (TheGameSpyInfo == nullptr)
		{
			SetUpGameSpyForRelayLobby();
			s_relayOwnsGameSpy = TRUE;
		}
	}

	parentWOLLobbyID = TheNameKeyGenerator->nameToKey( "WOLCustomLobby.wnd:WOLLobbyMenuParent" );
	parent = TheWindowManager->winGetWindowFromId(nullptr, parentWOLLobbyID);
	gxDiscordLabelCreate(parent);

	buttonBackID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ButtonBack");
	buttonBack = TheWindowManager->winGetWindowFromId(parent, buttonBackID);

	buttonHostID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ButtonHost");
	buttonHost = TheWindowManager->winGetWindowFromId(parent, buttonHostID);

	buttonRefreshID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ButtonRefresh");
	buttonRefresh = TheWindowManager->winGetWindowFromId(parent, buttonRefreshID);

	buttonJoinID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ButtonJoin");
	buttonJoin = TheWindowManager->winGetWindowFromId(parent, buttonJoinID);
	buttonJoin->winEnable(FALSE);

	buttonBuddyID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ButtonBuddy");
	buttonBuddy = TheWindowManager->winGetWindowFromId(parent, buttonBuddyID);

	buttonEmoteID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ButtonEmote");
	buttonEmote = TheWindowManager->winGetWindowFromId(parent, buttonEmoteID);

	textEntryChatID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:TextEntryChat");
	textEntryChat = TheWindowManager->winGetWindowFromId(parent, textEntryChatID);

	listboxLobbyPlayersID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ListboxPlayers");
	listboxLobbyPlayers = TheWindowManager->winGetWindowFromId(parent, listboxLobbyPlayersID);
	listboxLobbyPlayers->winSetTooltipFunc(playerTooltip);
	relayFixPlayerListColumns(listboxLobbyPlayers);
	// The sectioned list's tabs and header overlay, and the relay-wide list asked for while this screen is up.
	if (s_relayLobby)
	{
		gxPresUiInit(listboxLobbyPlayers);
		if (TheGXLobbyPresence != NULL)
			TheGXLobbyPresence->setPresenceListWanted(TRUE);
	}
	relayClaimPersistedNickname();		// so a returning player is named without typing /nickname

	listboxLobbyChatID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ListboxChat");
	listboxLobbyChat = TheWindowManager->winGetWindowFromId(parent, listboxLobbyChatID);
	// GeneralsX @feature On the relay the box gets its gray time column, and is NOT a GameSpy text window:
	// GameSpyInfo::addText(..., nullptr) writes without a column, which would be the time column. Every
	// relay-lobby writer passes the box itself, through GXChatBoxAdd.
	if (s_relayLobby)
		GXChatBoxUseTimeColumn(listboxLobbyChat);
	else
		TheGameSpyInfo->registerTextWindow(listboxLobbyChat);

	comboLobbyGroupRoomsID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ComboBoxGroupRooms");
	comboLobbyGroupRooms = TheWindowManager->winGetWindowFromId(parent, comboLobbyGroupRoomsID);

	GadgetTextEntrySetText(textEntryChat, UnicodeString::TheEmptyString);

	if (s_relayLobby)
	{
		// Matchmaking: turn off the controls that have nothing behind them. Lobby chat is live (GXCHT/GXSAY).
		// ButtonEmote is the SEND button, not an emote picker: LanLobbyMenu.cpp sends on it.
		if (buttonEmote)
			buttonEmote->winEnable(TRUE);

		// ButtonBuddy is the FRIENDS button, reused: a new control means a new .wnd in WindowZH.big, which moves dataID
		// and makes peers refuse each other with DATA_DIFFERS. Relabelling (GadgetButtonSetText) touches no artwork.
		// The GBM_SELECTED handler below still refuses the GameSpy overlay on the relay path.
		if (buttonBuddy)
		{
			buttonBuddy->winEnable(TRUE);
			// FRIENDS, not "Friends": it sits in a row with CREATE GAME, JOIN GAME and BACK, and a
			// single title-case label in that row reads as a control from a different screen.
			s_friendsLabelCount = -1;
			relayLabelFriendsButton();
			buttonBuddy->winSetTooltip(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendsButton",
				L"Friends - your list, who is here, and how to add somebody."));
		}

		// Session state that must not survive a room change. Entering a game moves us to that
		// game's relay room and this screen re-initialises underneath it, so a slot-keyed ignore
		// from the old room would land on a different person in the new one.
		relayClearIgnores();
		relayCloseInvite(TRUE);

		// The group-room dropdown listed GameSpy chat lobbies. Ours is one relay, so there is no
		// second room to switch to - but there IS a second VIEW of the one we have, so the control
		// becomes the game-list filter instead of dead furniture.
		if (comboLobbyGroupRooms)
		{
			GadgetComboBoxReset(comboLobbyGroupRooms);
			OptionPreferences prefs;
			AsciiString relayHost = prefs.getRelayAddress();
			UnicodeString label;
			if (relayHost.isEmpty())
				label = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayLobbyNoRelay", L"No server configured");
			else
				// Do not put the relay address on screen: it would end up in screenshots, streams and bug reports.
				// Show a name instead (a fixed string until the signed relay list supplies the relay's region label).
				label = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayLobbyConnected", L"Online");

			if (relayHost.isEmpty())
			{
				// Nothing to filter and nothing to switch to. Keep the old behaviour exactly.
				GadgetComboBoxAddEntry(comboLobbyGroupRooms, label, GameSpyColor[GSCOLOR_CURRENTROOM]);
				GadgetComboBoxSetSelectedPos(comboLobbyGroupRooms, 0, FALSE);
				comboLobbyGroupRooms->winEnable(FALSE);
			}
			else
			{
				// GeneralsX: The dropdown is the game-list filter.
				//
				// Item data carries the meaning, not the row index: the strings are localised and
				// the order could reasonably change, and reading the selection back by position
				// would then silently invert the filter. Same 64-bit-safe cast this file uses for
				// every other listbox/combobox payload.
				const Int allIdx = GadgetComboBoxAddEntry(comboLobbyGroupRooms,
					TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayLobbyFilterAll", L"Online - all games"),
					GameSpyColor[GSCOLOR_CURRENTROOM]);
				GadgetComboBoxSetItemData(comboLobbyGroupRooms, allIdx,
					reinterpret_cast<void *>(static_cast<intptr_t>(0)));

				const Int friendsIdx = GadgetComboBoxAddEntry(comboLobbyGroupRooms,
					TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayLobbyFilterFriends",
						L"Online - friends' games"),
					GameSpyColor[GSCOLOR_CURRENTROOM]);
				GadgetComboBoxSetItemData(comboLobbyGroupRooms, friendsIdx,
					reinterpret_cast<void *>(static_cast<intptr_t>(1)));

				GadgetComboBoxSetSelectedPos(comboLobbyGroupRooms,
					s_relayFriendsOnly ? friendsIdx : allIdx, FALSE);
				comboLobbyGroupRooms->winEnable(TRUE);
			}
		}
	}
	else
	{
		populateGroupRoomListbox(comboLobbyGroupRooms);
	}

	// Show Menu
	layout->hide( FALSE );

	// if we're not in a room, this will join the best available one
	if (s_relayLobby)
	{
		// Declare our durable id and drop bindings from the previous room FIRST: this screen is re-entered after a game,
		// possibly into a different room, and a carried binding would attach a real person's identity to the new slot holder.
		// The wipe happens on a room change (see relaySyncSocialSessionToRoom); relayDeclareIdentity is idempotent.
		relaySyncSocialSessionToRoom();
		relayDeclareIdentity();

		// No group rooms: they are GameSpy chat channels; SetUpOnlineLobbyLAN already put us in our relay room.
		// Print the banner once, tracked by a flag rather than an empty chat box: /clear empties the box, and an
		// emptiness test would reprint it after CREATE GAME then BACK. One line only; the colour legend is `/help colours`.
		if (!s_lobbyBannerPrinted)
		{
			s_lobbyBannerPrinted = TRUE;
			GXLobbyPrintHelpHint(GX_LOBBY_SCREEN_ONLINE, relaySocialSay);
		}

		// GeneralsX: Say so, EVERY time, when the filter is still on.
		//
		// Outside the once-only block above on purpose. The filter survives leaving and re-entering
		// this screen, and a filtered browser with no friends online is indistinguishable from a
		// relay that has stopped answering - which is exactly the report that costs an evening.
		if (s_relayFriendsOnly)
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendsFilterStillOn",
				L"The game list is filtered to friends' games. Use the dropdown at the top to see "
				L"everything again."), GameSpyColor[GSCOLOR_MOTD]);
		}
	}
	else if (!TheGameSpyInfo->getCurrentGroupRoom())
	{
		if (groupRoomToJoin)
		{
			DEBUG_LOG(("WOLLobbyMenuInit() - rejoining group room %d", groupRoomToJoin));
			TheGameSpyInfo->joinGroupRoom(groupRoomToJoin);
			groupRoomToJoin = 0;
		}
		else
		{
			DEBUG_LOG(("WOLLobbyMenuInit() - joining best group room"));
			TheGameSpyInfo->joinBestGroupRoom();
		}
	}
	else
	{
		DEBUG_LOG(("WOLLobbyMenuInit() - not joining group room because we're already in one"));
	}

	GrabWindowInfo();

	TheGameSpyInfo->clearStagingRoomList();
	if (s_relayLobby)
	{
		// GeneralsX: Matchmaking. The relay's answer to PEERREQUEST_STARTGAMELIST. One
		// GXLIST out, one GXGAME datagram per game back, asynchronously on the transport's own
		// socket - relayLobbyUpdate notices them arriving.
		relayRequestGameList();
	}
	else
	{
		PeerRequest req;
		req.peerRequestType = PeerRequest::PEERREQUEST_STARTGAMELIST;
		req.gameList.restrictGameList = TheGameSpyConfig->restrictGamesToLobby();
		TheGameSpyPeerMessageQueue->addRequest(req);
	}

	// animate controls
//	TheShell->registerWithAnimateManager(parent, WIN_ANIMATION_SLIDE_TOP, TRUE);
	TheShell->showShellMap(TRUE);
	TheGameSpyGame->reset();

	CustomMatchPreferences pref;
//	GameWindow *slider = TheWindowManager->winGetWindowFromId(parent, sliderChatAdjustID);
//	if (slider)
//	{
//		GadgetSliderSetPosition(slider, pref.getChatSizeSlider());
//		doSliderTrack(slider, pref.getChatSizeSlider());
//	}
//
	if (pref.usesLongGameList())
	{
		ToggleGameListType();
	}

	// Set Keyboard to chat window
	if (!s_relayLobby)
		TheWindowManager->winSetFocus( textEntryChat );
	raiseMessageBoxes = true;

	TheLobbyQueuedUTMs.clear();
	justEntered = TRUE;
	initialGadgetDelay = 2;
	GameWindow *win = TheWindowManager->winGetWindowFromId(nullptr, TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:GadgetParent"));
	if(win)
		win->winHide(TRUE);
	DontShowMainMenu = TRUE;

}

//-------------------------------------------------------------------------------------------------
/** This is called when a shutdown is complete for this menu */
//-------------------------------------------------------------------------------------------------
static void shutdownComplete( WindowLayout *layout )
{

	isShuttingDown = false;

	// hide the layout
	layout->hide( TRUE );

	// our shutdown is complete
	TheShell->shutdownComplete( layout, (nextScreen != nullptr) );

	if (nextScreen != nullptr)
	{
		TheShell->push(nextScreen);
	}

	nextScreen = nullptr;

}

//-------------------------------------------------------------------------------------------------
/** WOL Lobby Menu shutdown method */
//-------------------------------------------------------------------------------------------------
void WOLLobbyMenuShutdown( WindowLayout *layout, void *userData )
{
	gxDiscordLabelDestroy();	// before the layout goes: a child the layout frees would leave this a dangling pointer
	s_signOutAsk = FALSE;	// GeneralsX: nor out of this one
	s_signOutGo = FALSE;
	s_signOutResult = GX_SIGNOUT_NOT_SIGNED_IN;

	// GeneralsX: The buddy overlay is an off-stack layout with its own
	// lifecycle, so nothing tears it down with this screen - it would otherwise stay on top of
	// whatever comes next, still holding keyboard focus. Closing is a no-op when it is not open.
	// (The CodeGui panel that used to get the same treatment here is deleted.)
	GXBuddyCloseRCMenu();
	GXBuddyOverlayClose();
	relayCloseInvite(TRUE);

	// Runs twice per visit in relay mode: Shell::push shuts the screen down (TearDownGameSpy() nulls TheGameSpyInfo),
	// then Shell::deconstruct popImmediate()s it, running shutdown again with TheGameSpyInfo == nullptr.
	// Skip the prefs save on the second run: nothing to save, and CustomMatchPreferences reads TheGameSpyInfo.
	// The rest is second-run safe: the closers are idempotent and the flags were cleared.
	if (TheGameSpyInfo != nullptr)
	{
		CustomMatchPreferences pref;
//		GameWindow *slider = TheWindowManager->winGetWindowFromId(parent, sliderChatAdjustID);
//		if (slider)
//		{
//			pref.setChatSizeSlider(GadgetSliderGetPosition(slider));
//		}
		if (GetGameInfoListBox())
		{
			pref.setUsesLongGameList(FALSE);
		}
		else
		{
			pref.setUsesLongGameList(TRUE);
		}
		pref.write();
	}

	ReleaseWindowInfo();

	if (TheGameSpyInfo)
		TheGameSpyInfo->unregisterTextWindow(listboxLobbyChat);

	//TheGameSpyChat->stopListingGames();
	if (TheGameSpyPeerMessageQueue)
	{
		PeerRequest req;
		req.peerRequestType = PeerRequest::PEERREQUEST_STOPGAMELIST;
		TheGameSpyPeerMessageQueue->addRequest(req);
	}

	gxPresUiShutdown();
	if (TheGXLobbyPresence != NULL)
		TheGXLobbyPresence->setPresenceListWanted(FALSE);	// the idle report goes on (game setup), the list does not
	listboxLobbyChat = nullptr;
	listboxLobbyPlayers = nullptr;

	// Matchmaking: give the presentation singletons back. They exist only for this screen; leaving them alive would
	// change what the rest of the game sees (Shell, score screen, recorder and GameLogic branch on TheGameSpyInfo).
	// Also runs on the push into game options, so the match runs with the same globals as Direct Connect.
	if (s_relayOwnsGameSpy)
	{
		TearDownGameSpy();
		s_relayOwnsGameSpy = FALSE;
	}
	s_relayLobby = FALSE;

	isShuttingDown = true;

	// if we are shutting down for an immediate pop, skip the animations
	Bool popImmediate = *(Bool *)userData;
	if( popImmediate )
	{

		shutdownComplete( layout );
		return;

	}

	TheShell->reverseAnimatewindow();
	DontShowMainMenu = FALSE;

	RaiseGSMessageBox();
	TheTransitionHandler->reverse("WOLCustomLobbyFade");

}

static void fillPlayerInfo(const PeerResponse *resp, PlayerInfo *info)
{
	info->m_name			= resp->nick.c_str();
	info->m_profileID	= resp->player.profileID;
	info->m_flags			= resp->player.flags;
	info->m_wins			= resp->player.wins;
	info->m_losses		= resp->player.losses;
	info->m_locale		= resp->locale.c_str();
	info->m_rankPoints= resp->player.rankPoints;
	info->m_side			= resp->player.side;
	info->m_preorder	= resp->player.preorder;
}

#ifdef PERF_TEST
static const char* getMessageString(Int t)
{
	switch(t)
	{
		case PeerResponse::PEERRESPONSE_LOGIN:
			return "login";
		case PeerResponse::PEERRESPONSE_DISCONNECT:
			return "disconnect";
		case PeerResponse::PEERRESPONSE_MESSAGE:
			return "message";
		case PeerResponse::PEERRESPONSE_GROUPROOM:
			return "group room";
		case PeerResponse::PEERRESPONSE_STAGINGROOM:
			return "staging room";
		case PeerResponse::PEERRESPONSE_STAGINGROOMPLAYERINFO:
			return "staging room player info";
		case PeerResponse::PEERRESPONSE_JOINGROUPROOM:
			return "group room join";
		case PeerResponse::PEERRESPONSE_CREATESTAGINGROOM:
			return "staging room create";
		case PeerResponse::PEERRESPONSE_JOINSTAGINGROOM:
			return "staging room join";
		case PeerResponse::PEERRESPONSE_PLAYERJOIN:
			return "player join";
		case PeerResponse::PEERRESPONSE_PLAYERLEFT:
			return "player part";
		case PeerResponse::PEERRESPONSE_PLAYERCHANGEDNICK:
			return "player nick";
		case PeerResponse::PEERRESPONSE_PLAYERINFO:
			return "player info";
		case PeerResponse::PEERRESPONSE_PLAYERCHANGEDFLAGS:
			return "player flags";
		case PeerResponse::PEERRESPONSE_ROOMUTM:
			return "room UTM";
		case PeerResponse::PEERRESPONSE_PLAYERUTM:
			return "player UTM";
		case PeerResponse::PEERRESPONSE_QUICKMATCHSTATUS:
			return "QM status";
		case PeerResponse::PEERRESPONSE_GAMESTART:
			return "game start";
		case PeerResponse::PEERRESPONSE_FAILEDTOHOST:
			return "host failure";
	}
	return "unknown";
}
#endif // PERF_TEST

//-------------------------------------------------------------------------------------------------

// GeneralsX: One submit path for lobby chat, shared by the Enter key
// (GEM_EDIT_DONE) and the send button (ButtonEmote). They were separate in the stock code and that
// is how the button ended up doing nothing while typing appeared to work.
// GeneralsX: Name for a roster slot, "" when that slot has not claimed
// one. Chat carries only the sender's virtual address, so this is how a line gets a name on it.
static UnicodeString relayNickFor( UnsignedInt lastOctet )
{
	// GeneralsX: One roster lookup, shared with the ignore bookkeeping.
	// This used to walk the roster itself; relayRosterNickForSlot is the same walk and is the
	// version relaySlotIsIgnored has to agree with exactly, or a chat line could be labelled with
	// one name and matched against another.
	UnicodeString out;
	const char *nick = relayRosterNickForSlot(lastOctet);
	if (nick != NULL && nick[0] != '\0')
		out.translate(AsciiString(nick));
	return out;
}

/// A slot's display name, falling back to "P3" so a line is never labelled with nothing.
static UnicodeString relayLabelFor( UnsignedInt slot )
{
	UnicodeString out = relayNickFor(slot);
	if (out.isEmpty())
		out.format(L"P%d", (Int)slot);
	return out;
}

/// Who a whisper or an invite is from, by the name this player knows them by. A lobby name is anybody's to pick, so the lobby name -
/// the one the player list shows and /msg finds - comes with what the sender is to this player: a friend known by account under
/// another name than the one in the friends list says that one; anybody else whose lobby name is a friend's, from an account that is
/// provably not that friend's (another handle, or another id swapped by card), says so. A friend known by name only cannot be told
/// apart from somebody using that name, and is shown as before.
static UnicodeString relayLabelForPrivate( UnsignedInt from )
{
	const char *id = relaySlotDurableId(from);
	const char *saved = GXPlayerIdentity::isFriend(id) ? GXPlayerIdentity::getFriendNickById(id) : "";
	UnicodeString out = relayLabelFor(from);
	if (saved[0] != '\0')
	{
		if (relayNamesMatch(saved, relayRosterNickForSlot(from)))
			return out;
		UnicodeString known, named;
		known.translate(AsciiString(saved));
		named.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayYourFriend", L"%ls (your friend %ls)"), out.str(), known.str());
		return named;
	}
	const Int f = relayFriendIndexByNick(relayRosterNickForSlot(from));
	if (f < 0 || GXPlayerIdentity::isFriend(id))
		return out;
	const char *friendId = GXPlayerIdentity::getFriendId(f);
	const char *friendHandle = GXPlayerIdentity::getHandleOfId(friendId);
	const char *handle = relayIsRemotePeer(from) ? relayRemoteHandle(from) : relayHandleForSlot(from);
	if ((id[0] != '\0' && strcmp(id, friendId) != 0) || (handle[0] != '\0' && friendHandle[0] != '\0' && strcmp(handle, friendHandle) != 0))
	{
		UnicodeString marked;
		marked.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayNotYourFriend", L"%ls (not your friend)"), out.str());
		return marked;
	}
	return out;
}

// GeneralsX @feature WHISPER, from the right-click menu: the chat box is filled with the command and takes the keyboard, so the
// player types the message where they type every other one. The peer is remembered, because a name can be shown by two people.
static void relayStartWhisper( UnsignedInt peer )
{
	if (textEntryChat == nullptr)
		return;
	const AsciiString name = relayLobbyNameOf(peer);
	UnicodeString wide, line;
	wide.translate(name);
	line.format(L"/msg %ls ", wide.str());
	s_whisperPeer = peer;
	strlcpy(s_whisperNick, name.str(), sizeof(s_whisperNick));
	strlcpy(s_whisperHandle, relayRemoteHandle(peer), sizeof(s_whisperHandle));
	GadgetTextEntrySetText(textEntryChat, line);
	TheWindowManager->winSetFocus(textEntryChat);
}

// GeneralsX @feature INVITES. From the lobby there is no game yet, so the button opens Create Game and the invite goes out from the
// game it makes (relayPumpInvite, every frame, wherever we are); from a game's setup room or the F5 list it goes at once. The wire is
// "inv <room> <name>" and nothing more: what the other side shows about the game is its own listing of that room, so an
// invite cannot describe a game that is not there.
enum { GX_INVITE_OWED_MS = 180000, GX_INVITE_LIST_WAIT_MS = 15000, GX_INVITE_GAP_MS = 10000, GX_INVITES_HELD = 5,
	GX_INVITE_KEEP_MS = 300000 };		// KEEP: as long as the relay holds one (relay.js SOC_INVITE_TTL_MS)

/// The relay was not there to take it. FALSE, for the caller to return.
static Bool relayNotSent()
{
	relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocNotSent", L"That was not sent. Try again in a moment."),
		GameSpyColor[GSCOLOR_MOTD]);
	return FALSE;
}

/// The relay room of the game we are in, "" when we are in none.
static const char *relayMyGameRoom()
{
	Transport *t = relayTransport();
	if (t == nullptr || TheLAN->GetMyGame() == nullptr || t->getRelayRoom() == nullptr)
		return "";
	return t->getRelayRoom();
}

static void relayAskInvite( UnsignedInt peer )
{
	const char *handle = relayIsRemotePeer(peer) ? relayRemoteHandle(peer) : relayHandleForSlot(peer);
	if (handle[0] == '\0')
	{
		relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayInviteCannot",
			L"Cannot invite them right now. They need to be signed in on the latest version."), GameSpyColor[GSCOLOR_MOTD]);
		return;
	}
	strlcpy(s_inviteOwedHandle, handle, sizeof(s_inviteOwedHandle));
	s_inviteOwedMs = timeGetTime();
	s_inviteOwedAsHost = (relayMyGameRoom()[0] == '\0');
	strlcpy(s_inviteOwedRoom, relayMyGameRoom(), sizeof(s_inviteOwedRoom));
	if (!s_inviteOwedAsHost)
		return;			// relayPumpInvite sends it this frame
	UnicodeString note;
	note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayInviteHostFirst",
		L"Create your game and %ls gets the invite."), relayLabelFor(peer).str());
	relaySocialSay(note, GameSpyColor[GSCOLOR_MOTD]);
	s_inviteHostAsk = TRUE;
}

/// From the friends list (F5), which works in a game's setup room too: the friend's account is the one the cards bound.
Bool GXRelayCanInviteFriend( const char *id )
{
	// In a setup room only: nobody joins a match that is running.
	if (!gxHaveLobbyPresence() || !TheGXLobbyPresence->relaySaidSoc1() || relayMyGameRoom()[0] == '\0' || !GXLanGameHasChat())
		return FALSE;
	return GXPlayerIdentity::isFriend(id) && GXPlayerIdentity::getHandleOfId(id)[0] != '\0';
}

Bool GXRelayInviteFriend( const char *id )
{
	if (!GXRelayCanInviteFriend(id))
		return FALSE;
	strlcpy(s_inviteOwedHandle, GXPlayerIdentity::getHandleOfId(id), sizeof(s_inviteOwedHandle));
	s_inviteOwedMs = timeGetTime();
	s_inviteOwedAsHost = FALSE;
	strlcpy(s_inviteOwedRoom, relayMyGameRoom(), sizeof(s_inviteOwedRoom));
	return TRUE;
}

static void relayPumpInvite()
{
	if (s_inviteOwedHandle[0] == '\0')
		return;
	relayRedeclareIdentityIfChanged();		// another account's invite is not ours to send: this forgets it
	if (s_inviteOwedHandle[0] == '\0')
		return;
	if ((timeGetTime() - s_inviteOwedMs) > (UnsignedInt)GX_INVITE_OWED_MS)
	{
		s_inviteOwedHandle[0] = '\0';
		if (GXLanGameHasChat())
			relayNotSent();
		return;
	}
	// Once this lobby is gone: the answer is said in the chat of the room we are then in.
	const char *room = relayMyGameRoom();
	if (room[0] == '\0' || !gxHaveLobbyPresence() || listboxLobbyChat != nullptr || !GXLanGameHasChat())
		return;
	if (s_inviteOwedAsHost ? !(TheLAN->GetMyGame()->amIHost() && relayInOwnRoom()) : strcmp(room, s_inviteOwedRoom) != 0)
	{
		s_inviteOwedHandle[0] = '\0';		// another game than the one it was for: a join that was under way got there first
		relayNotSent();
		return;
	}
	if (TheLAN->GetMyGame()->amIHost() && TheLAN->isHostingPrivate())
	{
		s_inviteOwedHandle[0] = '\0';		// an invite is answered from the game list, and a private game is not in it
		relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayInvitePrivate",
			L"Your game is Private, so nobody can answer an invite to it. Turn Private off and invite again."), GameSpyColor[GSCOLOR_MOTD]);
		return;
	}
	AsciiString body;
	body.format("inv %s", room);
	if (TheGXLobbyPresence->sendSocial(s_inviteOwedHandle, body.str()))
		s_inviteOwedHandle[0] = '\0';
}

// The receiving half. One invite at a time: a second one while the first is on screen is a chat line only.

static const Transport::RelayGameListing *relayListingForRoom( const char *room )
{
	Transport *t = relayTransport();
	if (t == nullptr || room[0] == '\0')
		return nullptr;
	for (Int i = 0; i < t->getGameListCount(); ++i)
	{
		const Transport::RelayGameListing *l = t->getGameListing(i);
		if (l != nullptr && strcmp(l->room, room) == 0)
			return l;
	}
	return nullptr;
}

/// That game is answered: another friend's invite to it is not asked as well.
static void relayDropInvitesTo( const char *room )
{
	for (size_t i = s_invitesWaiting.size(); i-- > 0; )
	{
		if (strcmp(s_invitesWaiting[i].room, room) == 0)
			s_invitesWaiting.erase(s_invitesWaiting.begin() + i);
	}
}

static void relayInviteYes( void )
{
	s_inviteBox = nullptr;		// destroyed after this returns
	// As gxSignOutYesCallback: the box can outlive the lobby it was opened over.
	s_inviteGo = (s_relayLobby && s_inviteRoom[0] != '\0');
}

static void relayInviteNo( void )
{
	s_inviteBox = nullptr;
	relayDropInvitesTo(s_inviteRoom);
	s_inviteRoom[0] = '\0';
}

/// Not asked any more: older than the relay keeps an invite, or its friend has been removed or ignored since it came.
static Bool relayInviteStale( UnsignedInt arrivedMs, const char *fromId )
{
	return (timeGetTime() - arrivedMs) > (UnsignedInt)GX_INVITE_KEEP_MS || !GXPlayerIdentity::isFriend(fromId)
		|| GXPlayerIdentity::isIgnored(fromId);
}

/// At most `held` invites that can still be asked, the one being asked included: what is no longer asked goes first, then whichever
/// came longest ago.
static void relayTrimInvites( size_t held )
{
	for (size_t i = s_invitesWaiting.size(); i-- > 0; )
	{
		if (relayInviteStale(s_invitesWaiting[i].arrivedMs, s_invitesWaiting[i].fromId))
			s_invitesWaiting.erase(s_invitesWaiting.begin() + i);
	}
	const size_t asking = (s_inviteRoom[0] != '\0' && !relayInviteStale(s_inviteArrivedMs, s_inviteFromId)) ? 1 : 0;
	const UnsignedInt now = timeGetTime();
	while (!s_invitesWaiting.empty() && s_invitesWaiting.size() + asking > held)
	{
		size_t oldest = 0;
		for (size_t i = 1; i < s_invitesWaiting.size(); ++i)
		{
			if ((now - s_invitesWaiting[i].arrivedMs) > (now - s_invitesWaiting[oldest].arrivedMs))
				oldest = i;
		}
		s_invitesWaiting.erase(s_invitesWaiting.begin() + oldest);
	}
}

/// The lobby is going: the question goes with it. With `keep` what was not answered is asked again on the next visit, first;
/// without it (another account) every invite is forgotten.
static void relayCloseInvite( Bool keep )
{
	if (s_inviteBox != nullptr && TheWindowManager != nullptr)
		TheWindowManager->winDestroy(s_inviteBox);
	s_inviteBox = nullptr;
	if (!keep)
		s_invitesWaiting.clear();
	else if (s_inviteRoom[0] != '\0' && !s_inviteGo)
	{
		// Not answered is not declined. Nothing waiting makes room for it: GX_INVITES_HELD counts it already.
		RelayWaitingInvite again;
		strlcpy(again.room, s_inviteRoom, sizeof(again.room));
		again.from = s_inviteFrom;
		strlcpy(again.fromId, s_inviteFromId, sizeof(again.fromId));
		again.arrivedMs = s_inviteArrivedMs;
		s_invitesWaiting.insert(s_invitesWaiting.begin(), again);
	}
	s_inviteRoom[0] = '\0';
	s_inviteGo = FALSE;
	s_inviteHostAsk = FALSE;
}

static void relayTakeInvite( UnsignedInt from, AsciiString rest )
{
	// FRIENDS ONLY, by account: a stranger cannot put a box on this screen.
	Bool byName = FALSE;
	if (!relaySlotIsFriend(from, &byName) || byName)
		return;
	const UnsignedInt now = timeGetTime();
	AsciiString room;
	rest.nextToken(&room);
	if (room.isEmpty() || room.getLength() >= GX_LOBBY_ROOM_MAX)
		return;
	const UnicodeString who = relayLabelForPrivate(from);
	char fromId[GX_LOBBY_ID_MAX];
	strlcpy(fromId, relaySlotDurableId(from), sizeof(fromId));
	// ONE INVITE PER FRIEND, their latest, as the relay holds one (relay.js SOC_REPLACES): it replaces whatever of theirs is not on
	// screen yet. The same game again is the one held, kept from now under the name they use now. Another friend's invite to that
	// game is their own, asked under their name.
	for (size_t i = s_invitesWaiting.size(); i-- > 0; )
	{
		if (strcmp(s_invitesWaiting[i].fromId, fromId) == 0)
			s_invitesWaiting.erase(s_invitesWaiting.begin() + i);
	}
	if (s_inviteRoom[0] != '\0' && strcmp(s_inviteFromId, fromId) == 0)
	{
		if (strcmp(s_inviteRoom, room.str()) == 0)
		{
			s_inviteArrivedMs = now;
			s_inviteFrom = who;			// a question already on screen keeps its text
			relayTrimInvites((size_t)GX_INVITES_HELD);
			return;
		}
		if (s_inviteBox == nullptr && !s_inviteGo)
			s_inviteRoom[0] = '\0';		// not on screen yet, nor answered: the newer one takes its place
	}
	// One line in the chat per friend per GX_INVITE_GAP_MS; the invite itself is kept either way.
	const Bool quiet = (s_inviteShownMs[from] != 0 && (now - s_inviteShownMs[from]) < (UnsignedInt)GX_INVITE_GAP_MS);
	if (!quiet)
		s_inviteShownMs[from] = (now != 0) ? now : 1;
	if (s_inviteBox == nullptr && s_inviteRoom[0] == '\0' && s_invitesWaiting.empty())
	{
		strlcpy(s_inviteRoom, room.str(), sizeof(s_inviteRoom));
		s_inviteFrom = who;
		strlcpy(s_inviteFromId, fromId, sizeof(s_inviteFromId));
		s_inviteAtMs = now;
		s_inviteArrivedMs = now;
		return;
	}
	// Behind the one asked and any kept from an earlier visit.
	relayTrimInvites((size_t)GX_INVITES_HELD - 1);
	RelayWaitingInvite next;
	strlcpy(next.room, room.str(), sizeof(next.room));
	next.from = who;
	strlcpy(next.fromId, fromId, sizeof(next.fromId));
	next.arrivedMs = now;
	s_invitesWaiting.push_back(next);
	if (quiet)
		return;
	UnicodeString busy;
	busy.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayInviteBusy", L"%ls also invites you to a game."), who.str());
	relaySocialSay(busy, GameMakeColor( 105, 190, 255, 255 ));
}

/// Every lobby update: show the invite once its game is in our list, act on the answer. Outside every window callback.
static void relayDrainInvite()
{
	if (s_inviteHostAsk)
	{
		s_inviteHostAsk = FALSE;
		if (!s_tryingToHostOrJoin && relayMyGameRoom()[0] == '\0')
			GameSpyOpenOverlay(GSOVERLAY_GAMEOPTIONS);
	}
	while (s_inviteRoom[0] == '\0' && s_inviteBox == nullptr && !s_invitesWaiting.empty())
	{
		const RelayWaitingInvite next = s_invitesWaiting.front();
		s_invitesWaiting.erase(s_invitesWaiting.begin());
		if (relayInviteStale(next.arrivedMs, next.fromId))
			continue;
		strlcpy(s_inviteRoom, next.room, sizeof(s_inviteRoom));
		s_inviteFrom = next.from;
		strlcpy(s_inviteFromId, next.fromId, sizeof(s_inviteFromId));
		s_inviteAtMs = timeGetTime();
		s_inviteArrivedMs = next.arrivedMs;
	}
	if (s_inviteRoom[0] == '\0' || s_inviteBox != nullptr || (TheLAN != nullptr && TheLAN->hasPendingAction()))
		return;			// a join that is under way is answered first

	const Transport::RelayGameListing *l = relayListingForRoom(s_inviteRoom);
	const Bool stale = relayInviteStale(s_inviteArrivedMs, s_inviteFromId);
	if (s_inviteGo)
	{
		s_inviteGo = FALSE;
		// The relay's own list, not the browser's: that one can be filtered to friends' games.
		relayDropInvitesTo(s_inviteRoom);
		s_inviteRoom[0] = '\0';
		if (stale)
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayInviteOld",
				L"That invite is too old now. If the game is still open, it is in the list."), GameSpyColor[GSCOLOR_MOTD]);
		else if (l != nullptr && !s_tryingToHostOrJoin)
		{
			RelayListedGame game;
			game.id = 0;
			strlcpy(game.room, l->room, sizeof(game.room));
			game.hostVirtualIP = l->hostVirtualIP;
			game.players = l->players;
			game.slots = l->slots;
			relayJoinGame(game);
		}
		else
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayInviteGone", L"That game is no longer open."), GameSpyColor[GSCOLOR_MOTD]);
		return;
	}
	if (stale)
	{
		s_inviteRoom[0] = '\0';
		return;
	}

	if (l == nullptr)
	{
		if ((timeGetTime() - s_inviteAtMs) > (UnsignedInt)GX_INVITE_LIST_WAIT_MS)
		{
			UnicodeString gone;
			gone.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayInviteUnlisted",
				L"%ls invited you, but their game is not in the list: it is private, or gone."), s_inviteFrom.str());
			relaySocialSay(gone, GameSpyColor[GSCOLOR_MOTD]);
			s_inviteRoom[0] = '\0';
		}
		return;
	}
	if (s_tryingToHostOrJoin || GameSpyIsOverlayOpen(GSOVERLAY_GAMEOPTIONS) || TheWindowManager->winGetModal() != nullptr)
		return;			// wait: the popup on screen is the player's own

	UnicodeString mapName, text;
	const AsciiString mapFile = relayResolveAdvertisedMap(l->map);
	const MapMetaData *md = (TheMapCache != nullptr) ? TheMapCache->findMap(mapFile) : nullptr;
	if (md != nullptr)
		mapName = md->m_displayName;
	else
		mapName.translate(AsciiString(l->map));
	if (l->lobbyName[0] != '\0')
	{
		UnicodeString gameName;
		gameName.translate(AsciiString(l->lobbyName));
		text.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayInvitePromptNamed", L"%ls invites you to %ls.\n%ls, %d of %d players. Join?"),
			s_inviteFrom.str(), gameName.str(), mapName.str(), l->players, l->slots);
	}
	else
		text.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayInvitePrompt", L"%ls invites you to a game.\n%ls, %d of %d players. Join?"),
			s_inviteFrom.str(), mapName.str(), l->players, l->slots);
	if (TheLanguageFilter != nullptr)
		TheLanguageFilter->filterLine(text);		// the lobby name is another player's text
	s_inviteBox = MessageBoxYesNo(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayInviteTitle", L"Game invite"), text, relayInviteYes, relayInviteNo);
}

/// What the relay did with a message to a handle, in words. "sent" of a whisper needs none: its line is already in the box.
static void relayDrainSocialResults()
{
	char handle[GXLobbyPresence::GX_SOC_HANDLE_MAX];
	char text[GXLobbyPresence::GX_LOBBY_PEER_TEXT_MAX];
	char code[GXLobbyPresence::GX_SOC_CODE_MAX];
	while (TheGXLobbyPresence != nullptr && TheGXLobbyPresence->takeSocialResult(handle, text, code))
	{
		AsciiString rest(text), kindWord, nonce;
		rest.nextToken(&kindWord);
		rest.nextToken(&nonce);			// of a card: which exchange this is the answer to
		const char *kind = kindWord.str();
		const UnsignedInt peer = relayFindRemotePeer(handle);
		UnicodeString who;
		if (peer != 0)
			who = relayLabelFor(peer);
		else
		{
			const char *id = GXPlayerIdentity::getIdOfHandle(handle);
			const char *nick = (id[0] != '\0') ? GXPlayerIdentity::getFriendNickById(id) : "";
			who.translate(AsciiString(nick[0] != '\0' ? nick : "That player"));
		}
		const Bool isAsk    = strcmp(kind, "fq") == 0;
		const Bool isInvite = strcmp(kind, "inv") == 0;
		const Bool isWords  = strcmp(kind, "dm") == 0;
		const Bool taken    = strcmp(code, "sent") == 0 || strcmp(code, "held") == 0;
		UnicodeString note;
		if (strcmp(kind, "fi") == 0 && peer != 0)
		{
			if (taken && strcmp(nonce.str(), s_cardFiNonce[peer]) == 0)
				s_cardFiNonce[peer][0] = '\0';
			continue;			// else it is said again (relayPumpCards); there is nothing for the player to do
		}
		if (strcmp(code, "sent") == 0)
		{
			if (isAsk)
				note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocAsked", L"Friend request sent to %ls."), who.str());
			else if (isInvite)
				note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocInvited", L"Invite sent to %ls."), who.str());
		}
		else if (strcmp(code, "held") == 0)
		{
			if (isAsk)
				note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocAskHeld",
					L"%ls is not in the lobby. They get your friend request when they are back."), who.str());
			else if (isInvite)
				note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocInviteHeld",
					L"%ls is not in the lobby. The invite waits five minutes for them."), who.str());
			else if (isWords)
				note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocWordsHeld",
					L"%ls is not in the lobby. They get your message when they are back."), who.str());
		}
		else
		{
			// Refused or lost: an offer that never left must not answer the next click with "already asked", and an answer that
			// never left leaves the request where it was, to be answered again.
			// "lost" is not "refused": the card may have arrived, so the latches that let its answer in stay (the nonce decides).
			if (strcmp(kind, "fa") == 0 && peer != 0 && s_cardWeAccepted[peer] && strcmp(nonce.str(), s_cardTheirNonce[peer]) == 0)
			{
				s_cardTheyAsked[peer] = TRUE;
				s_cardTheyAskedMs[peer] = timeGetTime();
			}
			if (isAsk && peer != 0)
			{
				if (strcmp(nonce.str(), s_cardOurs[peer][0]) == 0)
					s_cardWeAskedMs[peer] = 0;		// the next click may ask again
				if (strcmp(code, "lost") != 0)
					relayNonceDrop(s_cardOurs[peer], nonce.str());		// nobody will answer that one; the ones before it stand
			}
			if (strcmp(code, "gone") == 0)
				note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocGone", L"%ls is not online any more."), who.str());
			else if (strcmp(code, "slow") == 0)
				note = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocSlow", L"Too many messages at once. Wait a few seconds and try again.");
			else if (strcmp(code, "full") == 0)
				note.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocFull", L"%ls has unread messages from you. Wait until they are back."), who.str());
			else if (strcmp(code, "muted") == 0)
				note = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocMuted", L"You are muted here. You can still play.");
			else if (strcmp(code, "auth") == 0)
				note = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocAuth", L"Sign in first: /login.");
			else if (strcmp(code, "self") == 0)
				note = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocSelf", L"That is your own account.");
			else
				note = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelaySocLost", L"The relay did not answer. Try again.");
		}
		// The answer to a whisper (held, gone, slow, ...) is drawn in the whisper's own dim tone; chosen by the
		// card's kind, not by the words.
		if (!note.isEmpty())
			relaySocialSayKind(note, GameSpyColor[GSCOLOR_MOTD], isWords ? GX_NOTICE_WHISPER_NOTE : GX_NOTICE_PLAIN);
	}
}

/// FRIENDS, with how many are waiting for an answer: a request nobody saw arrive is a request nobody answers.
static void relayLabelFriendsButton()
{
	const Int n = GXRelayPendingRequestCount();
	if (buttonBuddy == nullptr || n == s_friendsLabelCount)
		return;
	s_friendsLabelCount = n;
	UnicodeString text = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendsButtonLabel", L"FRIENDS");
	if (n > 0)
	{
		UnicodeString count;
		count.format(L" (%d)", n);
		text.concat(count);
	}
	GadgetButtonSetText(buttonBuddy, text);
}

// Drain the unicast peer channel: private messages and friend cards (kinds in the design block above).
// A peer line is composed by another client, so every field is hostile input; only the sender's slot comes
// from the relay routing header. An unknown kind is dropped silently.
// GXRelayCardAction is the card exchange's one writer (overlay right-click, every BY_SLOT action). In order:
// the roster nick must still equal the snapshot taken when the menu opened, else nothing happens (Decline included);
// Offer and Accept need a non-empty local id and arm their latch only after the send succeeds;
// Delete resolves the durable id at action time through the slot binding; Decline sends nothing.
Bool GXRelayCardAction( Int action, Int slot, const AsciiString &nickSnapshot, const char *handle )
{
	const Bool remote = relayIsRemotePeer((UnsignedInt)slot);
	if (slot <= 0 || !relayPeerOk((UnsignedInt)slot) || (UnsignedInt)slot == relayMySlot())
		return FALSE;
	// The menu named an account: the key must still be that account's.
	if (strcmp(GXRelayPeerHandle(slot), handle) != 0)
		return FALSE;

	Bool present = FALSE;
	const char *now = relayRosterNickForSlot((UnsignedInt)slot, &present);
	if (!present || (!remote && strcmp(now, nickSnapshot.str()) != 0))		// an account is itself under any name
		return FALSE;

	if (action == GX_RC_ACT_WHISPER)
	{
		relayStartWhisper((UnsignedInt)slot);
		return TRUE;
	}

	if (action == GX_RC_ACT_INVITE)
	{
		relayAskInvite((UnsignedInt)slot);
		return TRUE;
	}

	if (action == GX_RC_ACT_IGNORE && remote)
	{
		relayIgnorePeer((UnsignedInt)slot, !relayPeerBlocked((UnsignedInt)slot), relayLabelFor((UnsignedInt)slot));
		return TRUE;
	}

	if (action == GX_RC_ACT_IGNORE)
	{
		AsciiString line;
		line.format(relayPeerBlocked((UnsignedInt)slot) ? "/unignore P%d" : "/ignore P%d", slot);
		return GXRelayRunSocialCommand(line);
	}

	// The request menu's own buttons act on a request and on nothing else: one that was answered while the menu was open is over.
	if ((action == GX_RC_ACT_ACCEPT && !s_cardTheyAsked[slot]) || (action == GX_RC_ACT_DECLINE && !relayRequestLive(slot)))
		return FALSE;
	if (action == GX_RC_ACT_DECLINE || action == GX_RC_ACT_DELETE)
	{
		if (action == GX_RC_ACT_DECLINE)
		{
			s_cardTheyAsked[slot] = FALSE;
			s_cardWeAccepted[slot] = FALSE;		// an earlier answer is taken back with it
			memset(s_cardAnswered[slot], 0, sizeof(s_cardAnswered[slot]));
			strlcpy(s_cardDoneNonce[slot], s_cardTheirNonce[slot], sizeof(s_cardDoneNonce[slot]));
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendDeclined",
				L"Request dismissed. They were not told."), GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}
		char durableId[GX_LOBBY_ID_MAX];
		strlcpy(durableId, relaySlotDurableId((UnsignedInt)slot), sizeof(durableId));
		if (durableId[0] == '\0')
			return FALSE;
		AsciiString line;
		line.format("/remove %s", durableId);
		return GXRelayRunSocialCommand(line);
	}

	if (action == GX_RC_ACT_ADD || action == GX_RC_ACT_ACCEPT)
	{
		// A seat's request is its asker's: never answer whoever sits there now (relayCardPeerUnchanged clears it).
		// And what we asked whoever sat there before is not this one's to answer.
		const Bool asked = s_cardTheyAsked[slot];
		if (!remote && !relayCardPeerUnchanged((UnsignedInt)slot) && asked)
			return FALSE;
		const char *myId = GXPlayerIdentity::getPlayerId();
		if (myId == nullptr || myId[0] == '\0')
			return FALSE;

		if (s_cardTheyAsked[slot])
		{
			// Accepting DISCLOSES our card to whoever holds this slot right now. Nothing on this
			// side of the wire can prove the slot did not change hands while the request sat on
			// screen - see the declaration block - so the honest bound is a time-to-live on the
			// request itself. An old one is dropped rather than answered.
			// Not a remote peer: its handle is one account for good, so a request from it does not go stale.
			if (!remote && (s_cardTheyAskedMs[slot] == 0
					|| (timeGetTime() - s_cardTheyAskedMs[slot]) > (UnsignedInt)GX_CARD_REQUEST_TTL_MS))
			{
				s_cardTheyAsked[slot] = FALSE;
				s_cardTheirNonce[slot][0] = '\0';
				s_cardTheyAskedMs[slot] = 0;
				gxLobbyRequestRoster();
				relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendRequestStale",
					L"That request is too old to answer safely - the slot may belong to somebody "
					L"else by now. Ask them to send it again."), GameSpyColor[GSCOLOR_MOTD]);
				return FALSE;
			}

			// Accepting echoes THEIR nonce - the proof we are answering the exchange they
			// started, not one somebody inherited. A request from a build that sent no nonce
			// cannot be accepted this way; /add is the road for that peer.
			if (s_cardTheirNonce[slot][0] == '\0')
			{
				relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendOldRequest",
					L"That request came from an older build and cannot be answered with a click - "
					L"swap codes with /add instead."), GameSpyColor[GSCOLOR_MOTD]);
				return FALSE;
			}
			AsciiString body("fa ");
			body.concat(s_cardTheirNonce[slot]);
			body.concat(' ');
			body.concat(myId);
			body.concat(' ');
			body.concat(relayMyCardNick());
			if (!relaySendPeerLine((UnsignedInt)slot, body.str()))
				return relayNotSent();
			relayCardLatch((UnsignedInt)slot);
			s_cardWeAccepted[slot] = TRUE;
			s_cardTheyAsked[slot] = FALSE;
			relayNoncePush(s_cardAnswered[slot], s_cardTheirNonce[slot]);
			strlcpy(s_cardDoneNonce[slot], s_cardTheirNonce[slot], sizeof(s_cardDoneNonce[slot]));
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendAccepted",
				L"Accepted - your code is on its way to them, theirs comes back the same way."),
				GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		// GeneralsX: Do not offer to somebody who is ALREADY a friend, and
		// do not offer twice. Reported from the live lobby: the buddy list showed the player and
		// the button still answered "Friend request sent".
		//
		// Keyed on the DURABLE ID, never on the nickname. A nickname-keyed check would silently
		// refuse a stranger who happens to have taken a friend's name, which is the same failure the
		// ignore list is careful to avoid one screen away. When we hold no id for the slot we have
		// genuinely never swapped codes with them, so the offer is allowed - that is the only way to
		// obtain one.
		const char *slotId = relaySlotDurableId((UnsignedInt)slot);
		if (slotId[0] != '\0' && GXPlayerIdentity::isFriend(slotId))
		{
			// No name interpolated on purpose: the player clicked a row that already shows it, and
			// the roster nickname is attacker-controlled text.
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendAlready",
				L"They are already on your friends list."), GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;			// handled - deliberately not FALSE, which reads as "button broken"
		}

		// An offer already in flight. Re-sending mints a NEW nonce, which invalidates the one the
		// other side is holding, so a second click would quietly break the exchange the first click
		// started rather than hurrying it along.
		if (s_cardWeAsked[slot]
				&& s_cardWeAskedMs[slot] != 0
				&& (timeGetTime() - s_cardWeAskedMs[slot]) <= (UnsignedInt)GX_CARD_REQUEST_TTL_MS)
		{
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendPending",
				L"You have already asked - waiting for them to accept."), GameSpyColor[GSCOLOR_MOTD]);
			return TRUE;
		}

		// Offering mints the exchange's nonce. A CSPRNG failure refuses the offer - a guessable
		// nonce is not a smaller version of this feature, it is the vulnerability again.
		// A new offer is a new nonce - one they declined stays declined - and the ones before it still answer.
		char minted[GX_CARD_NONCE_LEN + 1];
		if (!GXPlayerIdentity::mintNonce(minted, GX_CARD_NONCE_LEN))
			return FALSE;
		AsciiString body("fq ");
		body.concat(minted);
		body.concat(' ');
		body.concat(relayMyCardNick());
		if (!relaySendPeerLine((UnsignedInt)slot, body.str()))
			return relayNotSent();
		if (!s_cardWeAsked[slot])
			memset(s_cardOurs[slot], 0, sizeof(s_cardOurs[slot]));
		relayNoncePush(s_cardOurs[slot], minted);
		relayCardLatch((UnsignedInt)slot);
		s_cardWeAsked[slot] = TRUE;
		s_cardWeAskedMs[slot] = timeGetTime();
		// A remote peer's request is confirmed by the relay's answer, which also says whether they are here to read it
		// (relayDrainSocialResults).
		if (!remote)
			relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendAsked",
			L"Friend request sent. Nothing of yours is shared unless they accept."),
			GameSpyColor[GSCOLOR_MOTD]);
		return TRUE;
	}

	return FALSE;
}

/// Is there a request from this peer to answer now? A seat's is its asker's only while the seat is (relayCardPeerUnchanged), and
/// only for GX_CARD_REQUEST_TTL_MS; a remote peer's stays.
static Bool relayRequestLive( Int peer )
{
	if (!relayPeerOk((UnsignedInt)peer) || !s_cardTheyAsked[peer])
		return FALSE;
	if (relayIsRemotePeer((UnsignedInt)peer))
		return TRUE;
	return relayCardPeerUnchanged((UnsignedInt)peer) && s_cardTheyAskedMs[peer] != 0
		&& (timeGetTime() - s_cardTheyAskedMs[peer]) <= (UnsignedInt)GX_CARD_REQUEST_TTL_MS;
}

// The overlay's window into the pending rows: slots whose occupant sent "fq", with the nick that
// was latched when it arrived. Count-then-at iteration; both re-walk the array, which at eight
// slots costs nothing and needs no cursor state to invalidate.
Int GXRelayPendingRequestCount( void )
{
	Int n = 0;
	for (Int s = 1; s <= GX_PEER_KEYS; ++s)
	{
		if (relayRequestLive(s))
			++n;
	}
	return n;
}

Bool GXRelayPendingRequestAt( Int index, Int *outSlot, AsciiString *outNick )
{
	Int n = 0;
	for (Int s = 1; s <= GX_PEER_KEYS; ++s)
	{
		if (!relayRequestLive(s))
			continue;
		if (n == index)
		{
			if (outSlot != nullptr)
				*outSlot = s;
			if (outNick != nullptr)
				*outNick = AsciiString(relayIsRemotePeer((UnsignedInt)s) ? relayRosterNickForSlot((UnsignedInt)s) : s_cardNick[s]);
			return TRUE;
		}
		++n;
	}
	return FALSE;
}

/// The exchange's last card: its nonce, echoed, our id and our name.
static AsciiString relayFiBody( const char *nonce, const char *myId )
{
	AsciiString body("fi ");
	body.concat(nonce);
	body.concat(' ');
	body.concat(myId);
	body.concat(' ');
	body.concat(relayMyCardNick());
	return body;
}

/// Say every owed "fi" again until the relay takes it (relayDrainSocialResults clears it).
static void relayPumpCards()
{
	const char *myId = GXPlayerIdentity::getPlayerId();
	if (myId == nullptr || myId[0] == '\0')
		return;
	const UnsignedInt now = timeGetTime();
	for (UnsignedInt k = GX_REMOTE_BASE + 1; k <= (UnsignedInt)GX_PEER_KEYS; ++k)
	{
		if (s_cardFiNonce[k][0] == '\0' || (s_cardFiMs[k] != 0 && (now - s_cardFiMs[k]) < (UnsignedInt)GX_CARD_FI_RETRY_MS))
			continue;
		if (relaySendPeerLine(k, relayFiBody(s_cardFiNonce[k], myId).str()))
			s_cardFiMs[k] = (now != 0) ? now : 1;
	}
}

static Bool relayNonceOk( const AsciiString &nonce )
{
	if (nonce.getLength() != GX_CARD_NONCE_LEN)
		return FALSE;
	for (Int i = 0; i < GX_CARD_NONCE_LEN; ++i)
	{
		const char ch = nonce.getCharAt(i);
		if (!((ch >= 'A' && ch <= 'Z') || (ch >= '2' && ch <= '7')))
			return FALSE;
	}
	return TRUE;
}

/// Somebody asks to be friends: one row, one line of chat. `nonce` "" = a build that sends none, which cannot be accepted.
static void relayNoteRequest( UnsignedInt from, const char *nonce, const AsciiString &carriedNick )
{
	// The same request said again: answered already, or on screen.
	if (nonce[0] != '\0' && (strcmp(nonce, s_cardDoneNonce[from]) == 0 || relayNonceIn(s_cardAnswered[from], nonce)))
		return;
	if (nonce[0] != '\0' && s_cardTheyAsked[from] && strcmp(nonce, s_cardTheirNonce[from]) == 0)
	{
		s_cardTheyAskedMs[from] = timeGetTime();
		return;
	}
	strlcpy(s_cardTheirNonce[from], nonce, sizeof(s_cardTheirNonce[from]));
	// One person, one request: by account when there is one. A seat's request is only as good as the seat (GX_CARD_REQUEST_TTL_MS).
	if (relayIsRemotePeer(from))
	{
		for (UnsignedInt seat = 1; seat <= (UnsignedInt)GX_ROOM_SLOTS; ++seat)
		{
			if (s_cardTheyAsked[seat] && strcmp(relayHandleForSlot(seat), relayRemoteHandle(from)) == 0)
				s_cardTheyAsked[seat] = FALSE;
		}
	}
	else
	{
		const UnsignedInt remote = relayFindRemotePeer(relayHandleForSlot(from));
		if (remote != 0)
			s_cardTheyAsked[remote] = FALSE;
	}
	s_cardTheyAsked[from] = TRUE;
	s_cardTheyAskedMs[from] = timeGetTime();
	// Ask the relay who is in the room now, so the row the player sees is as current as
	// the client can make it before they decide.
	gxLobbyRequestRoster();
	// Latch the roster name, never the carried one: relayCardPeerUnchanged compares s_cardNick with the live
	// roster, so latching the wire value would make Accept a dead button.
	// The carried nick is attacker-controlled: display only, and only while the roster has nothing yet.
	char before[GX_LOBBY_NICK_MAX];
	strlcpy(before, s_cardNick[from], sizeof(before));
	relayCardLatch(from);
	if (s_cardNick[from][0] == '\0' && !carriedNick.isEmpty())
		strlcpy(s_cardNick[from], carriedNick.str(), sizeof(s_cardNick[from]));
	// The latch now names another occupant: what we had asked or answered the one before must not be finished with this one.
	if (!relayIsRemotePeer(from) && before[0] != '\0' && strcmp(before, s_cardNick[from]) != 0)
		relayEndOurHalf(from);
	UnicodeString shown;
	shown.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendRequestRecv",
		L"%ls would like to be friends. Right-click their name to accept, here or in FRIENDS."), relayLabelFor(from).str());
	relaySocialSay(shown, GameMakeColor( 105, 190, 255, 255 ));
}

/// One peer line from `from`: a room slot, or a remote peer (relayIsRemotePeer).
static void relayHandlePeerLine( UnsignedInt from, const char *line )
{
	// An ignored player cannot reach us privately either. Checked BEFORE the kind is parsed, so
	// a blocked peer cannot use a friend request as a way to keep putting text on screen.
	if (relaySlotIsIgnored(from))
		return;

	AsciiString rest(line);
	AsciiString kind;
	rest.nextToken(&kind);
	rest.trim();

	if (kind == "dm")
	{
		if (rest.isEmpty())
			return;

		UnicodeString wideText;
		wideText.translate(rest);
		if (TheLanguageFilter != nullptr)
			TheLanguageFilter->filterLine(wideText);	// GeneralsX @feature filtered on the way in
		UnicodeString shown;
		shown.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayMsgRecvRow",
			L"[%ls, private to you] %ls"), relayLabelForPrivate(from).str(), wideText.str());
		relaySocialSayKind(shown, GameSpyColor[GSCOLOR_MOTD], GX_NOTICE_WHISPER_RECV);

		// /r answers the most recent sender. Set AFTER the line is shown so a reply always
		// answers something the player has actually seen. The name is latched with it; see the
		// declaration for why a bare slot number would eventually reply to a stranger.
		s_lastDmFrom = from;
		strlcpy(s_lastDmNick, relayRosterNickForSlot(from), sizeof(s_lastDmNick));
		return;
	}

	if (kind == "fq")
	{
		// The asking half carries no id, so an unsolicited one costs the recipient only a line of text.
		// "fq <nonce> <nick>": the nonce is the exchange's continuity proof (our "fa" echoes it, their "fi" must echo it back).
		// Outstanding solicitations to this slot are not cleared: the nonce closes the nick-replay, and clearing would
		// break two people clicking Add on each other at once. A bare "fq <nick>" shows its row but cannot be accepted.
		AsciiString maybeNonce;
		rest.nextToken(&maybeNonce);
		rest.trim();
		const Bool nonceOk = relayNonceOk(maybeNonce);
		// A bare "fq <nick>": the whole remainder was the nick all along.
		if (!nonceOk && !maybeNonce.isEmpty())
		{
			AsciiString whole = maybeNonce;
			if (!rest.isEmpty())
			{
				whole.concat(' ');
				whole.concat(rest);
			}
			rest = whole;
		}
		relayNoteRequest(from, nonceOk ? maybeNonce.str() : "", rest);
		return;
	}

	if (kind == "inv")
	{
		relayTakeInvite(from, rest);
		return;
	}

	if (kind == "fa" || kind == "fi")
	{
		// Unsolicited cards are dropped; this test is the security of the exchange, or any member could add themselves
		// to this player's friends list with one unasked datagram. relayCardPeerUnchanged is the second half:
		// pending state is keyed on a recyclable slot. The nonce check is the real solicitation test.
		AsciiString echoedNonce;
		rest.nextToken(&echoedNonce);
		rest.trim();
		// "fi" echoes a request we ANSWERED, whatever newer one arrived since. "fa" answers one of ours - or is their answer to the
		// very exchange we answered too, when one side forgot it and was asked again (below): both halves are then said, and both end.
		const Bool answered = s_cardWeAccepted[from] && relayNonceIn(s_cardAnswered[from], echoedNonce.str());
		const Bool solicited = answered || (kind == "fa" && s_cardWeAsked[from] && relayNonceIn(s_cardOurs[from], echoedNonce.str()));
		if (!solicited || !relayCardPeerUnchanged(from))
		{
			if (!relayIsRemotePeer(from) || !relayNonceOk(echoedNonce))
				return;
			// An account's own card, of an exchange this side has finished, or has forgotten: a restart or a sign-out in between.
			const char *known = GXPlayerIdentity::getIdOfHandle(relayRemoteHandle(from));
			if (known[0] != '\0' && GXPlayerIdentity::isFriend(known))
			{
				if (kind == "fa")		// they have not had our half
				{
					strlcpy(s_cardFiNonce[from], echoedNonce.str(), sizeof(s_cardFiNonce[from]));
					s_cardFiMs[from] = 0;
				}
				return;
			}
			// They said yes to it and we no longer know what to: ask, rather than drop it and leave them with half a friendship.
			AsciiString theirCode;
			rest.nextToken(&theirCode);
			rest.trim();
			relayNoteRequest(from, echoedNonce.str(), rest);
			return;
		}

		AsciiString theirId;
		rest.nextToken(&theirId);
		rest.trim();
		theirId.toUpper();
		if (!GXPlayerIdentity::isValidPlayerId(theirId.str()))
			return;
		// Their own id must not equal ours. addFriend refuses it anyway, but refusing here as
		// well keeps the SLOT BINDING from being made - and a slot bound to our own id would
		// make us our own friend for colouring and, worse, a valid /msg destination.
		if (strcmp(theirId.str(), GXPlayerIdentity::getPlayerId()) == 0)
			return;

		// One code, one account: a friend's code that comes from ANOTHER account is not that friend's to give. Nothing is kept
		// or sent, or whoever learnt a friend's code could take the friend's place on this list.
		const AsciiString heldHandle(GXPlayerIdentity::isFriend(theirId.str()) ? GXPlayerIdentity::getHandleOfId(theirId.str()) : "");
		if (relayIsRemotePeer(from) && !heldHandle.isEmpty() && heldHandle.compare(relayRemoteHandle(from)) != 0)
		{
			relayEndOurHalf(from);
			s_cardTheyAsked[from] = FALSE;
			UnicodeString friendName, taken;
			friendName.translate(AsciiString(GXPlayerIdentity::getFriendNickById(theirId.str())));
			taken.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendCodeTaken",
				L"%ls has the friend code of your friend %ls, on another account. If it is the same person, remove %ls and add them again."),
				relayLabelFor(from).str(), friendName.str(), friendName.str());
			relaySocialSay(taken, GameSpyColor[GSCOLOR_MOTD]);
			return;
		}

		// GeneralsX: On "fa" the REPLY GOES FIRST, and state only
		// mutates when the send call succeeds. The old order added them, cleared the latch,
		// then tried to send "fi" - a failed send left a one-sided exchange the peer could
		// never learn about and nothing could restart. Now a failed send leaves the latch
		// armed and nothing added, so clicking Add again replays the whole exchange cleanly.
		// Loss beyond the send call is the peer-line protocol's documented best-effort limit,
		// the same one "dm" lives with.
		if (kind == "fa")
		{
			const char *myId = GXPlayerIdentity::getPlayerId();
			if (myId == nullptr || myId[0] == '\0')
				return;
			if (relayIsRemotePeer(from))
			{
				// Their "fa" is here and the relay will not say it again, so our half is owed until the relay takes it.
				strlcpy(s_cardFiNonce[from], echoedNonce.str(), sizeof(s_cardFiNonce[from]));
				s_cardFiMs[from] = 0;
			}
			else if (!relaySendPeerLine(from, relayFiBody(echoedNonce.str(), myId).str()))
				return;
			relayEndOurHalf(from);
			// If they had ALSO asked us (the crossing), this completion resolves that too -
			// the pending row retires rather than inviting a second, redundant exchange.
			s_cardTheyAsked[from] = FALSE;
		}
		else
		{
			s_cardWeAccepted[from] = FALSE;
			memset(s_cardAnswered[from], 0, sizeof(s_cardAnswered[from]));
			s_cardTheyAsked[from] = FALSE;		// shown again after an answer that seemed lost
			s_cardTheirNonce[from][0] = '\0';
		}

		relayBindSlotId(from, theirId.str());
		const Bool already = GXPlayerIdentity::isFriend(theirId.str()) && (!relayIsRemotePeer(from) || !heldHandle.isEmpty());
		// The account goes beside the id only when the exchange itself named it: a room slot's handle is the list's, which can be a
		// few seconds behind the seat.
		// And a seat does not rename a friend whose account is known.
		const Bool added = (!relayIsRemotePeer(from) && !heldHandle.isEmpty())
			|| GXPlayerIdentity::addFriend(theirId.str(), rest.str(), relayRemoteHandle(from));
		if (added && already)
			return;			// both asked and both accepted: one friendship, said once

		UnicodeString shown;
		shown.format(added
			? TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendCardDone",
				L"%ls is now on your friends list - codes swapped, so it is really them next time.")
			: TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayFriendCardSaveFailed",
				L"Swapped codes with %ls, but the friends list could not be written. Check that "
				L"GXPlayer.ini in your user data folder is writable."),
			relayLabelFor(from).str());
		relaySocialSay(shown, GameSpyColor[GSCOLOR_MOTD]);
		return;
	}

	// Anything else is from a newer build. Dropped in silence, deliberately - see the note at
	// the top of this function.
}

// Read from the carrier that shares a room with the roster (counterpart to relaySendPeerLine). Everything parsed
// here is indexed by slot, and those arrays hold one meaning of "slot" at a time, so the two carriers are not
// drained together: a nonce minted for the lobby's P3 would be checked against the game room's P3.
static void relayDrainPeerLines()
{
	if (listboxLobbyChat == nullptr)
		return;

	// The account these lines are read as is the one signed in NOW: a sign-in that finished since the last frame comes first.
	relayRedeclareIdentityIfChanged();

	const Bool viaPresence = gxHaveLobbyPresence();
	Transport *transport = viaPresence ? nullptr : relayTransport();
	if (!viaPresence && transport == nullptr)
		return;

	// The slot that means "me" in whichever room we are reading from. relayMySlot() already answers
	// this for the shared room; the game room needs the transport's own octet, because on the lobby
	// screen relayMySlot() would be the shared-room row and would silently eat another player's
	// private line whenever the two numbers happened to coincide.
	const UnsignedInt meSlot = viaPresence ? relayMySlot() : relayMyTransportSlot();

	char line[256];
	UnsignedInt from = 0;
	while (viaPresence
			? TheGXLobbyPresence->takePeerLine(line, sizeof(line), &from)
			: transport->takeRelayPeerLine(line, sizeof(line), &from))
	{
		if (from == 0 || from > (UnsignedInt)GX_ROOM_SLOTS || from == meSlot)
			continue;
		relayHandlePeerLine(from, line);
	}

	// ...and what came by handle, from people who are not in our room (GXLobbyPresence::takeSocial). Same lines, same rules.
	if (viaPresence)
	{
		relayPumpCards();
		char handle[GXLobbyPresence::GX_SOC_HANDLE_MAX];
		char nick[GXLobbyPresence::GX_LOBBY_NICK_MAX];
		char text[GXLobbyPresence::GX_LOBBY_PEER_TEXT_MAX];
		while (TheGXLobbyPresence->takeSocial(handle, nick, text))
		{
			const UnsignedInt peer = relayRemotePeer(handle, nick);
			if (peer != 0)
				relayHandlePeerLine(peer, text);
		}
	}
}

/// Drain a presence answer and a slow background poll, so the friends panel is warm rather than
/// blank when it is opened.
///
/// THE POLL IS SLOW ON PURPOSE. It is one datagram, but on a relay that does not speak GXSEEN it is
/// one datagram that gets dropped and rate-limit-logged, and the deployed relay is that relay. 30 s
/// matches the cadence Transport already uses for its own identity tags, for the same reason.
static void relayUpdatePresence()
{
	Transport *transport = relayTransport();
	if (transport == nullptr)
		return;

	UnsignedInt mask = 0;
	Int count = 0;
	if (transport->takeRelayPresence(&mask, &count))
	{
		// Guarded against an answer wider than the question. The mask is positional and
		// s_presenceAsked has a fixed 16 entries, so a longer count would read past it.
		if (count > 0 && count <= 16 && count <= s_presenceAskedCount)
		{
			s_presenceMask = mask;
			s_presenceKnownCount = count;
			s_presenceAnsweredMs = timeGetTime();
		}
	}

	// GeneralsX: A login or logout completed while this screen is open has
	// to reach the relay. Cheap: a strncmp against the last value declared, and a no-op unless it
	// actually moved. See relayRedeclareIdentityIfChanged.
	relayRedeclareIdentityIfChanged();

	static const UnsignedInt PRESENCE_POLL_MS = 30000;
	const UnsignedInt now = timeGetTime();
	if (GXPlayerIdentity::getFriendCount() > 0
		&& (s_presenceLastPollMs == 0 || (now - s_presenceLastPollMs) >= PRESENCE_POLL_MS))
	{
		relayPollPresence();
		// Stamped here as well as inside relayPollPresence, and it is not redundant: that function
		// leaves the stamp alone when the send FAILS, so without this a relay that is refusing
		// everything would be re-polled on every single frame.
		s_presenceLastPollMs = now;
	}
}

/// A signed-out lobby transport the relay no longer accepts gets a new id as the screen's entry does (enterRelayRoom,
/// then SetLocalIP). See Transport::isRelayIdentityStranded.
/// Only with no game on this TheLAN and nothing in flight: a LANGameInfo holds its own copy of the address.
/// Retries start at 30 s and double per unanswered attempt up to 5 min: enterRelayRoom blocks this thread.
static void relayReacquireIfStranded()
{
	static const UnsignedInt REACQUIRE_RETRY_MS = 30000;
	static const UnsignedInt REACQUIRE_MAX_MS = 300000;
	static UnsignedInt s_nextReacquireMs = 0;
	static UnsignedInt s_reacquireWaitMs = REACQUIRE_RETRY_MS;

	Transport *transport = relayTransport();
	if (transport == nullptr || !(transport->isRelayIdentityStranded() || s_reacquireRebindOwed))
		return;
	// hasPendingAction: a same-room browser join sets no flag here (see relayJoinSelectedGame), and a new id
	// mid-handshake leaves the host holding the old one.
	if (s_tryingToHostOrJoin || isShuttingDown || TheLAN->GetMyGame() != nullptr || TheLAN->hasPendingAction())
		return;
	const UnsignedInt now = timeGetTime();
	if (s_nextReacquireMs != 0 && (Int)(now - s_nextReacquireMs) < 0)
		return;
	s_nextReacquireMs = now + s_reacquireWaitMs;

	OptionPreferences prefs;
	const AsciiString relayHost = prefs.getRelayAddress();
	const AsciiString room = transport->getRelayRoom();
	UnsignedInt ip = 0;
	if (relayHost.isEmpty() || !Transport::enterRelayRoom(relayHost.str(), room.str(), ip))
	{
		s_reacquireWaitMs = min(s_reacquireWaitMs * 2, REACQUIRE_MAX_MS);
		return;
	}
	s_reacquireWaitMs = REACQUIRE_RETRY_MS;
	// GeneralsX: THE DEADLINE TOO: it was stamped above with the
	// interval an earlier outage had raised, up to 5 min, so a failed rebind below - which re-arms this very
	// path - waited that out instead of the 30 s an answer resets to.
	s_nextReacquireMs = now + s_reacquireWaitMs;

	fprintf(stderr, "[GXRELAY] lobby id unanswered since sign-out; re-entering room '%s' as %d.%d.%d.%d\n",
		room.str(), PRINTF_IP_AS_4_INTS(ip));
	fflush(stderr);
	// A failed bind has already deleted the old socket, and initRelay zeroed the count: nothing would ever
	// ask again. So the failure itself is what re-arms the next attempt, 30 s on.
	s_reacquireRebindOwed = !TheLAN->SetLocalIP(ip);
	if (s_reacquireRebindOwed)
		return;
	relayDeclareIdentity();		// the durable id now, not on the 30 s tag tick; a no-op identity when signed out
}

// Apply a nickname to every identity at once: the relay-held nickname, the LAN slot-list name (via RequestSetName)
// and the persisted preference. Works in a plain LAN game too.
// The parameter is the WIDE remainder (AsciiString::translate casts each WideChar to char); use GXLobbyTakeNickRest.
// Normalised once: trimmed, none of , : ; (the LAN packet format tokenises on them), g_lanPlayerNameLength max, ASCII.
Bool GXApplyNickname( const UnicodeString &requested, UnicodeString &outNote,
					  UnicodeString *outApplied )
{
	WideChar buf[g_lanPlayerNameLength + 1];
	Int kept = 0;
	const WideChar *c = requested.str();
	while (c != NULL && *c == L' ')
		++c;
	for (; c != NULL && *c != L'\0' && kept < g_lanPlayerNameLength; ++c)
	{
		if (*c == L',' || *c == L':' || *c == L';')
			continue;
		// '@' is reserved for the role decoration (moderator <@Name>, admin @Name), so a name with one would forge it.
		// Refused here too, as the relay's NICK_RE drops it silently: `/nick bob@evil` would succeed locally
		// while the roster showed `bobevil`.
		if (*c == L'@')
		{
			outNote = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayNickReserved",
				L"Names cannot contain @ - it marks moderators and admins.");
			return FALSE;
		}
		if (*c > 127)
		{
			outNote = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayNickAscii",
				L"Names are plain characters for now - no accents or non-Latin letters.");
			return FALSE;
		}
		buf[kept++] = *c;
	}
	while (kept > 0 && buf[kept - 1] == L' ')
		--kept;
	buf[kept] = L'\0';

	if (kept == 0)
	{
		outNote = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayNickUsage",
			L"Usage: /nick <name>   (up to 12 plain characters)");
		return FALSE;
	}

	const UnicodeString wide(buf);
	AsciiString narrow;
	narrow.translate(wide);		// safe: anything above 127 was refused above

	// GeneralsX: The relay's refusal, carried back to whichever screen
	// asked - plan G, item G-1. Empty means the relay-held nickname was claimed, or was never
	// attempted at all because TheLAN is null. Non-empty is the clause appended to outNote below,
	// and every /nick call site prints outNote through its own sink, so this is how the message
	// reaches the two LAN screens as well as this one.
	UnicodeString relayRefusal;

	if (TheLAN != nullptr)
	{
		// Slot list + the periodic re-announce, so GAME OPTIONS shows it.
		TheLAN->RequestSetName(wide);
		// Relay-held, so the browser and anyone joining later sees it without a refresh. May
		// legitimately fail when we are not on a relay; that does not make the command a failure.
		// &relayRefusal: the player typed this one line ago and is looking at a chat box, so a name
		// the relay cannot hold has to be said out loud rather than dropped.
		gxLobbySetNickname(narrow.str(), &relayRefusal);
		gxLobbyRequestRoster();
	}

	// Persist, so it survives a restart rather than reverting to the machine name.
	//
	// GeneralsX: QUOTED-PRINTABLE, not the raw string.
	//
	// LANPreferences::getUserName() reads this key back through
	// QuotedPrintableToUnicodeString (LanLobbyMenu.cpp), so a name written raw is decoded as if it
	// were encoded, and comes back as unrenderable code points - the GAME OPTIONS slot showed a
	// three-character name as three empty boxes. Every other writer of this key in the tree
	// (LanLobbyMenu, NetworkDirectConnect, SkirmishGameOptionsMenu) already encodes it; this one
	// did not, so the name only looked right until something read it back.
	LANPreferences prefs;
	prefs["UserName"] = UnicodeStringToQuotedPrintable(wide);
	prefs.write();

	// One note tells the truth about both halves. The relay nickname is the only half that can fail, and RequestSetName has
	// run and the preference is written, so this still returns TRUE and fills outApplied on a refusal.
	// The refusal is appended, not formatted through: a translated string used as a vswprintf format can crash.
	outNote.format(TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayNickSet",
		L"You are now known as %ls"), wide.str());
	if (!relayRefusal.isEmpty())
	{
		outNote.concat(L" ");
		outNote.concat(relayRefusal);
	}
	if (outApplied != NULL)
		*outApplied = wide;
	return TRUE;
}

static void relaySubmitChat( void )
{
	if (!textEntryChat)
		return;

	UnicodeString txtInput;
	txtInput.set(GadgetTextEntryGetText( textEntryChat ));
	GadgetTextEntrySetText(textEntryChat, UnicodeString::TheEmptyString);
	txtInput.trim();
	if (txtInput.isEmpty())
		return;

	AsciiString ascii;
	ascii.translate(txtInput);

	// The Whisper target is for the line it began, and no other.
	if (s_whisperPeer != 0)
	{
		AsciiString words(ascii.str()[0] == '/' ? ascii.str() + 1 : ""), verb, name;		// split as the command is, below
		words.nextToken(&verb);
		words.nextToken(&name);
		verb.toLower();
		if (verb.compare("msg") != 0 || strcmp(name.str(), s_whisperNick) != 0)
			s_whisperPeer = 0;
	}

	// GeneralsX: /help, /clear, and the verbs this build has retired.
	//
	// FIRST, and that ordering is load-bearing rather than tidy: three of the retired verbs
	// (/pass, /nopassword, /lobbyhelp) are still recognised DOWNSTREAM by
	// LANAPI::applyLobbyCommand, which this branch deliberately does not edit because LANAPI.cpp
	// is inside the SimID source digest. Intercepting above it is what retires them without
	// forcing an atomic four-platform rebuild.
	if (GXLobbyChatCommand(ascii, GX_LOBBY_SCREEN_ONLINE, listboxLobbyChat, relaySocialSay))
	{
		GadgetTextEntrySetText(textEntryChat, UnicodeString::TheEmptyString);
		TheWindowManager->winSetFocus( textEntryChat );
		return;
	}

	// GeneralsX: One chat line every ChatRate::MIN_INTERVAL_MS, shared
	// with every other chat box in the game - see GameClient/ChatRateLimit.h. Placed BELOW the
	// slash-command interception on purpose, so /help and /clear cost no allowance, and the
	// refused line goes back in the box rather than being dropped.
	//
	// The notice goes through relaySocialSay rather than the relay, for the same reason the
	// send-failure notice above does: your own client telling you to slow down is a local event
	// and must not be broadcast to the room.
	{
		unsigned int gxChatWait = 0;
		if (!ChatRate::consumeShared(timeGetTime(), &gxChatWait))
		{
			GadgetTextEntrySetText(textEntryChat, txtInput);
			TheWindowManager->winSetFocus( textEntryChat );
			relaySocialSay(
				TheGameText->FETCH_OR_SUBSTITUTE_FORMAT("GUI:ChatRateLimited",
					L"Please wait %d more second(s) before sending another message.",
					(Int)gxChatWait),
				GameSpyColor[GSCOLOR_MOTD]);
			return;
		}
	}

	// GeneralsX: /nick <name> - claim a display name.
	//
	// Sent to the RELAY, which holds it on the member record and returns it with the roster. That
	// is what makes it stick without anyone refreshing: a name broadcast peer-to-peer is only
	// heard by whoever is already in the room, so late arrivals would never learn it and everyone
	// would have to keep re-announcing. One GXNICK, and every peer that asks for the roster from
	// then on - including peers who have not joined yet - gets the name for free.
	//
	// Handled here rather than in handleLobbySlashCommands because that helper is the GameSpy
	// path: it queries the QR2 hosting state and writes to the peerchat queue, neither of which
	// exists on a relay.
	if (ascii.getCharAt(0) == '/')
	{
		AsciiString rest = ascii.str() + 1;
		AsciiString verb;
		rest.nextToken(&verb);
		verb.toLower();
		// GeneralsX: The name comes off the WIDE line - see
		// GXLobbyTakeNickRest. The ascii tokens above still dispatch every other verb.
		{
			UnicodeString nickRest;
			if (GXLobbyTakeNickRest(txtInput, nickRest))
			{
				UnicodeString note;
				GXApplyNickname(nickRest, note);
				relaySocialSay(note, GameSpyColor[GSCOLOR_MOTD]);
				GadgetTextEntrySetText(textEntryChat, UnicodeString::TheEmptyString);
				TheWindowManager->winSetFocus( textEntryChat );
				return;
			}
		}

		// GeneralsX: Friends and ignore. Handled before the send below
		// for the same reason /nick is - and here it also matters that an unrecognised line used to
		// be BROADCAST: see the note on relayHandleSocialCommand.
		if (relayHandleSocialCommand(verb, rest))
		{
			GadgetTextEntrySetText(textEntryChat, UnicodeString::TheEmptyString);
			TheWindowManager->winSetFocus( textEntryChat );
			return;
		}

		// GeneralsX: /password, /private, /public. The relay
		// lobby is the screen a player hosts and joins from, so it is where these have to be
		// typeable; the LAN screens get the same commands for free because LANAPI::RequestChat
		// intercepts them, and this screen does not go through RequestChat.
		//
		// This MUST come before sendLobbyChat below. That call puts the line on the relay, and a
		// password that reaches the relay has been disclosed to every member of the room - which
		// is the exact observer this feature exists to keep it away from.
		//
		// Ordered after the social commands only because the two verb sets are disjoint and this
		// one is the more expensive miss; neither may fall through to the send.
		if (TheLAN != nullptr)
		{
			UnicodeString note;
			if (TheLAN->applyLobbyCommand(ascii, note))
			{
				// GeneralsX: Through the sink, not around it. This is a
				// line this client produced for this player alone - the definition of [S] - and it
				// was the one such line printing bare, because it wrote to the listbox directly.
				// Going around the sink also meant it landed between a block's header and its
				// continuations without closing the block.
				relaySocialSay(note, GameSpyColor[GSCOLOR_MOTD]);
				GadgetTextEntrySetText(textEntryChat, UnicodeString::TheEmptyString);
				TheWindowManager->winSetFocus( textEntryChat );
				return;
			}
		}

		// GeneralsX: A '/' line nothing recognised is REFUSED, not sent.
		//
		// THIS IS WHAT MAKES RETIRING AN ALIAS SAFE. sendLobbyChat below publishes to every member
		// of the room, so without this "/w bob meet me at the back" - a private-message verb this
		// build no longer has - is said out loud to everyone, which is the exact failure /msg
		// exists to prevent, reached by a rename. // is the escape for a line that really starts
		// with a slash, and it rewrites `ascii` in place.
		Bool escaped = FALSE;
		if (GXLobbyGuardUnknownCommand(ascii, GX_LOBBY_SCREEN_ONLINE, relaySocialSay, escaped))
		{
			GadgetTextEntrySetText(textEntryChat, UnicodeString::TheEmptyString);
			TheWindowManager->winSetFocus( textEntryChat );
			return;
		}

		// The local echo below must show what was actually SENT, which after a // escape is one
		// character shorter than what was typed.
		//
		// Trimmed on the WIDE string rather than re-derived from `ascii`. AsciiString::translate
		// casts each WideChar to char - its own @todo says "will only work for 7-bit ascii" - so
		// `txtInput.translate(ascii)` would flatten every accented, Cyrillic, Arabic or CJK line
		// the player echoes back to themselves.
		if (escaped)
			txtInput = UnicodeString(txtInput.str() + 1);
	}
	if (!gxLobbySendChat(ascii.str()))
	{
		// Say so rather than swallowing it. A line that vanishes with no trace is the failure the
		// operator hit, and "nothing happened" is indistinguishable from "the relay ate it".
		// Through the sink for the same reason as the note above: your client telling you alone
		// that the send failed is [S], and it must close any block it lands after.
		relaySocialSay(
			TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayLobbyChatFailed",
				L"Could not send - not connected to a relay room."),
			GameSpyColor[GSCOLOR_MOTD]);
		return;
	}

	// Echoed locally because the relay sends GXSAY to every OTHER member of the room - the sender
	// never receives their own line.
	// Prefer the relay-held nickname, so your own lines read the same way everyone else sees them.
	//
	// GeneralsX: Go through relayMySlot(), do NOT re-derive the slot here.
	// This line had its own inlined copy of the pre-fix relayMySlot() body, so it asked the GAME
	// transport which slot we are while the roster it then indexes comes from the shared room. That
	// is what put another player's name on our own echoed chat lines. There must be exactly one
	// answer to "which slot am I" on this screen, and relayMySlot() is it.
	UnicodeString myName = relayNickFor(relayMySlot());
	if (myName.isEmpty())
		myName = TheLAN->GetMyName();
	if (myName.isEmpty())
		myName = TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayLobbyChatMe", L"me");
	// GeneralsX: Timestamped like every other line. Your own echo is
	// decorated with YOUR role too - the relay knows it, and a moderator who cannot see their own
	// marker has no way to tell whether it is working.
	// GeneralsX @feature Shown filtered, as every other client shows it; the line was sent as typed.
	// The role is the relay's for our own slot, the one every other client draws us with.
	UnicodeString shownInput = txtInput;
	if (TheLanguageFilter != nullptr)
		TheLanguageFilter->filterLine(shownInput);
	const GXAssertRole myRole = GXLobbyRoleFromCode(relayRosterRoleForSlot(relayMySlot()));
	const UnicodeString mySpeaker = GXLobbyDecorateName(myName, myRole);
	// Somebody talking - you - never folds into a [S] block nor opens one (GXChatBoxAdd, empty tag).
	GXChatBoxAdd(listboxLobbyChat, UnicodeString::TheEmptyString, GXLobbySaid(mySpeaker, shownInput),
		GXLobbyRoleTextColor(myRole, GXChatPlayerColor()));

	// GeneralsX: Put the caret back in the box.
	//
	// Submitting drops focus, so on iPadOS the on-screen keyboard closes and the entry stops
	// accepting input - the operator had to tap another control and tap back to type a second
	// message. On desktop it is barely noticeable because the field usually keeps keyboard focus
	// anyway; on a touch device it makes the box look broken after exactly one line.
	// The screen already does this on entry (winSetFocus at init), so this is the same call at the
	// one other moment focus is lost.
	if (textEntryChat)
		TheWindowManager->winSetFocus( textEntryChat );
}

/** refreshGameList
		The Bool is used to force refresh if the refresh button was hit.*/
//-------------------------------------------------------------------------------------------------
void refreshGameList( Bool forceRefresh )
{
	Int refreshInterval = gameListRefreshInterval;

	if (forceRefresh || ((gameListRefreshTime == 0) || ((gameListRefreshTime + refreshInterval) <= timeGetTime())))
	{
		if (TheGameSpyInfo->hasStagingRoomListChanged())
		{
			//DEBUG_LOG(("################### refreshing game list"));
			//DEBUG_LOG(("gameRefreshTime=%d, refreshInterval=%d, now=%d", gameListRefreshTime, refreshInterval, timeGetTime()));
			RefreshGameListBoxes();
			gameListRefreshTime = timeGetTime();
		} else {
			//DEBUG_LOG(("-"));
		}
	} else {
		//DEBUG_LOG(("gameListRefreshTime: %d refreshInterval: %d", gameListRefreshTime, refreshInterval));
	}
}
//-------------------------------------------------------------------------------------------------
/** refreshPlayerList
		The Bool is used to force refresh if the refresh button was hit.*/
//-------------------------------------------------------------------------------------------------
/* GeneralsX: THE ROSTER AS IT IS RENDERED, as one number.
 *
 * Deliberately the same device the GAME list already uses a few hundred lines up (s_relayListLastBuilt):
 * an FNV-1a over exactly the fields that are drawn, so the screen rebuilds when its CONTENT changes and
 * not merely when the number of rows does. A count alone would miss one player leaving as another joins,
 * which is the defect that pattern was introduced to fix for games.
 *
 * s_relayHeardFromRelay is mixed in because it is drawn too: it is the difference between an empty list
 * and "Checking who's here...". Without it, a relay that answers with nobody in the room leaves the
 * placeholder up until the next tick, because an empty roster hashes to the same basis as no roster. */
static UnsignedInt gxLobbyRosterPrint( void )
{
	UnsignedInt print = 2166136261u;
	UnsignedInt ips[GX_ROOM_SLOTS];
	const Int n = gxLobbyRoster(ips, GX_ROOM_SLOTS);
	for (Int i = 0; i < n; ++i)
	{
		for (Int shift = 0; shift < 32; shift += 8)
			print = (print ^ ((ips[i] >> shift) & 0xFFu)) * 16777619u;

		const char *bytes[3] = { gxLobbyRosterNick(i), gxLobbyRosterOS(i), gxLobbyRosterRole(i) };
		for (Int b = 0; b < 3; ++b)
		{
			for (const char *c = (bytes[b] != NULL) ? bytes[b] : ""; *c != '\0'; ++c)
				print = (print ^ (UnsignedInt)(unsigned char)*c) * 16777619u;
			print = (print ^ 0xFFu) * 16777619u;	// field terminator
		}
	}
	// GeneralsX @feature The relay-wide list too: a GXPLST that changes only a state, a role or a count leaves this
	// shard's roster as it was, and would otherwise wait for the 5 s timer.
	if (gxHaveLobbyPresence())
	{
		const UnsignedInt gen = TheGXLobbyPresence->getPresenceGeneration();
		for (Int shift = 0; shift < 32; shift += 8)
			print = (print ^ ((gen >> shift) & 0xFFu)) * 16777619u;
		print = (print ^ (TheGXLobbyPresence->hasPresenceList() ? 1u : 0u)) * 16777619u;
	}
	return (print ^ (s_relayHeardFromRelay ? 1u : 0u)) * 16777619u;
}

void refreshPlayerList( Bool forceRefresh )
{
		Int refreshInterval = playerListRefreshInterval;

		/* Repaint when the roster changes as well as on the timer: the timer alone painted on the first frame, before any
		 * relay answer existed, and again 5 s later. The presence socket refreshes on its own 4 s timer, so key on content.
		 * The timer stays as the backstop: PopulateLobbyPlayerListbox draws more than the roster. */
		const UnsignedInt print = gxLobbyRosterPrint();

		if (forceRefresh ||((playerListRefreshTime == 0) || (print != s_playerListPrint)
			|| ((playerListRefreshTime + refreshInterval) <= timeGetTime())))
		{
				PopulateLobbyPlayerListbox();
				playerListRefreshTime = timeGetTime();
				s_playerListPrint = print;
		}
}
//-------------------------------------------------------------------------------------------------
/** WOL Lobby Menu update method */
// The retail buddy overlay, opened directly on the relay path: GameSpyOpenOverlay dereferences the buddy
// message queue, which is never created here.
// A layout outside overlayLayouts[] owns its lifecycle: create + runInit on open, runUpdate pumped from
// WOLLobbyMenuUpdate, runShutdown then destroyWindows + deleteInstance on close. gx mode wraps runInit..destruction.
static WindowLayout *s_gxOverlay = nullptr;
static Bool s_gxOverlayMissing = FALSE;		///< the layout did not load once: the pump does not try again every frame

Bool GXBuddyOverlayIsOpen( void )
{
	return (s_gxOverlay != nullptr);
}

void GXBuddyOverlayOpen( void )
{
	if (s_gxOverlay != nullptr)
	{
		s_gxOverlay->bringForward();
		return;
	}
	GXBuddyOverlaySetGxMode(TRUE);
	s_gxOverlay = TheWindowManager->winCreateLayout("Menus/WOLBuddyOverlay.wnd");
	if (s_gxOverlay == nullptr)
	{
		// The layout ships inside WindowZH.big; failing to load it means the data is damaged.
		// Clear the mode rather than leaving the next GameSpy overlay poisoned by it.
		GXBuddyOverlaySetGxMode(FALSE);
		s_gxOverlayMissing = TRUE;
		return;
	}
	s_gxOverlay->runInit();
	s_gxOverlay->hide(FALSE);
	s_gxOverlay->bringForward();
}

void GXBuddyOverlayClose( void )
{
	// An RC menu opened FROM the overlay is an independent lone-window layout; closing the
	// overlay without it leaves an actionable menu floating over nothing (of the diff
	// review - the Escape path reached here without the transition closers running).
	GXBuddyCloseRCMenu();
	if (s_gxOverlay == nullptr)
		return;
	// Nulled FIRST: runShutdown paths can re-enter close (the Shell transitions and this screen's
	// own Shutdown both call it), and the second entry must see "already closed".
	WindowLayout *layout = s_gxOverlay;
	s_gxOverlay = nullptr;
	layout->runShutdown();
	layout->destroyWindows();
	deleteInstance(layout);
	GXBuddyOverlaySetGxMode(FALSE);
	// The relay-wide list was asked for for the panel (GXBuddyOverlayPump); the lobby screen asks for its own while it is up.
	if (gxHaveLobbyPresence() && listboxLobbyChat == nullptr)
		TheGXLobbyPresence->setPresenceListWanted(FALSE);
}

// GeneralsX: THE PLAYER'S OWN OPEN AND CLOSE are what the panel comes back as on the next Online
// screen and after a restart (GXBuddyOverlaySaveOpen). Only on an Online screen: F5 in a match opens it for that match,
// and nothing ever brings it back over a match on its own - it must never cost frames or take input there unasked.
static Bool gxInShell( void )
{
	return TheShell != nullptr && TheShell->isShellActive();
}

void GXBuddyOverlayToggle( void )
{
	if (GXBuddyOverlayIsOpen())
	{
		GXBuddyOverlayClose();
		if (gxInShell())
			GXBuddyOverlaySaveOpen(FALSE);
	}
	else
	{
		GXBuddyOverlayOpen();
		if (gxInShell() && GXBuddyOverlayIsOpen())
			GXBuddyOverlaySaveOpen(TRUE);
	}
}

void GXBuddyOverlayCloseByPlayer( void )
{
	if (gxInShell())
		GXBuddyOverlaySaveOpen(FALSE);
	GXBuddyOverlayClose();
}

// GeneralsX: The Online screens the panel lives on: the relay lobby and a relay game's setup
// screen (LanGameOptionsMenu). Not the score screen, not a match, not under a message box, not while the lobby animates out.
static Bool gxPanelHome( void )
{
	if (!gxInShell() || TheWindowManager == nullptr || TheWindowManager->winGetModal() != nullptr)
		return FALSE;
	if (s_relayLobby && listboxLobbyChat != nullptr && !isShuttingDown)
		return TRUE;
	return relayTransport() != nullptr && GXLanGameHasChat();
}

#if defined(GX_TEST_INSTRUMENTS)
#include "Common/MessageStream.h"	// the raw mouse messages Mouse.cpp posts
// GeneralsX: GX_TEST_FRIENDS_PICTURES=<open>,<dx>,<dy>[,<host>]: pictures of the Communicator from inside the
// Online lobby, for a rig that may not touch the screen. Counted from the first frame in the lobby: at 6 s, <open>=1 opens
// the panel as the FRIENDS button does (a player's open: it is saved); at 16 s a PNG shot of the backbuffer (Ctrl+F12's);
// with a drag, at 18 s a press on the title bar's middle, 20 moves summing to (dx, dy) and a release, posted as the very
// MSG_RAW_MOUSE_* messages Mouse.cpp posts for a real mouse, so WindowXlat, the window manager's grab and clamp and the
// overlay's own handler all run; at 24 s a second shot. <host>=1: at 28 s host a game (the lobby's own host path), and 10 s into
// its setup screen a third shot - the panel must have come back there by itself. Test-instruments builds only.
static void gxTestFriendsPictures( void )
{
	// s_hostGame, not s_host: Windows' <inaddr.h> defines s_host as a macro (S_un.S_un_b.s_b2), which broke the win64 test-instruments build
	static Int s_on = -1, s_open = 0, s_dx = 0, s_dy = 0, s_hostGame = 0, s_tab = 0, s_step = 0, s_moves = 0;
	static UnsignedInt s_t0 = 0, s_setupAt = 0;
	static ICoord2D s_at = { 0, 0 };
	if (s_on < 0)
	{
		const char *e = getenv("GX_TEST_FRIENDS_PICTURES");
		s_on = (e != nullptr && sscanf(e, "%d,%d,%d,%d,%d", &s_open, &s_dx, &s_dy, &s_hostGame, &s_tab) >= 3) ? 1 : 0;
	}
	if (s_on == 0 || TheMessageStream == nullptr)
		return;
	if (s_step == 10)
	{
		// Hosting: the game's setup screen (LanGameOptionsMenu) is up when its chat box is.
		if (!GXLanGameHasChat())
			return;
		if (s_setupAt == 0)
			s_setupAt = timeGetTime();
		else if (timeGetTime() - s_setupAt >= 10000)
		{
			TheDisplay->takeScreenShot(SCREENSHOT_PNG);
			fprintf(stderr, "[GXTEST] friends pictures: shot 3 (game setup), panel %s\n", GXBuddyOverlayIsOpen() ? "open" : "closed");
			s_step = 11;
		}
		return;
	}
	if (!(s_relayLobby && listboxLobbyChat != nullptr))
		return;
	const UnsignedInt now = timeGetTime();
	if (s_t0 == 0)
		s_t0 = now;
	const UnsignedInt t = now - s_t0;
	auto post = [&]( GameMessage::Type type, const ICoord2D &pos, const ICoord2D *delta )
	{
		GameMessage *m = TheMessageStream->appendMessage(type);
		m->appendPixelArgument(pos);
		if (delta != nullptr)
			m->appendPixelArgument(*delta);
		m->appendIntegerArgument(0);
		if (delta == nullptr)
			m->appendIntegerArgument((Int)now);	// Mouse.cpp: a press or release carries its time, a drag does not
	};
	if (s_step == 0 && t >= 6000)
	{
		if (s_open && !GXBuddyOverlayIsOpen())
			GXBuddyOverlayToggle();
		// <tab>=1 (a fifth field): the Settings tab, pressed as a click on it would (GBM_SELECTED to the panel).
		GameWindow *panel = (s_gxOverlay != nullptr) ? s_gxOverlay->getFirstWindow() : nullptr;
		const NameKeyType tabId = TheNameKeyGenerator->nameToKey("WOLBuddyOverlay.wnd:RadioButtonIgnore");
		GameWindow *tab = (panel != nullptr && s_tab) ? TheWindowManager->winGetWindowFromId(panel, tabId) : nullptr;
		if (tab != nullptr)
		{
			GadgetRadioSetSelection(tab, FALSE);
			TheWindowManager->winSendSystemMsg(panel, GBM_SELECTED, (WindowMsgData)tab, tabId);
		}
		fprintf(stderr, "[GXTEST] friends pictures: panel %s%s\n", GXBuddyOverlayIsOpen() ? "open" : "closed", tab != nullptr ? ", Settings tab" : "");
		s_step = 1;
	}
	else if (s_step == 1 && t >= 16000)
	{
		TheDisplay->takeScreenShot(SCREENSHOT_PNG);
		fprintf(stderr, "[GXTEST] friends pictures: shot 1\n");
		s_step = (s_dx != 0 || s_dy != 0) ? 2 : 9;
	}
	else if (s_step == 2 && t >= 18000)
	{
		GameWindow *panel = (s_gxOverlay != nullptr) ? s_gxOverlay->getFirstWindow() : nullptr;
		GameWindow *tab = (panel != nullptr) ? TheWindowManager->winGetWindowFromId(panel,
			TheNameKeyGenerator->nameToKey("WOLBuddyOverlay.wnd:RadioButtonBuddies")) : nullptr;
		if (panel == nullptr || tab == nullptr)
		{
			fprintf(stderr, "[GXTEST] friends pictures: no panel to drag\n");
			s_step = 9;
			return;
		}
		Int px = 0, py = 0, pw = 0, ph = 0, tx = 0, ty = 0;
		panel->winGetScreenPosition(&px, &py);
		panel->winGetSize(&pw, &ph);
		tab->winGetScreenPosition(&tx, &ty);
		s_at.x = px + pw / 2;
		s_at.y = py + (ty - py) / 2;
		fprintf(stderr, "[GXTEST] friends pictures: drag from (%d,%d), panel at (%d,%d) %dx%d\n", s_at.x, s_at.y, px, py, pw, ph);
		post(GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_DOWN, s_at, nullptr);
		s_moves = 0;
		s_step = 3;
	}
	else if (s_step == 3)
	{
		if (s_moves < 20)
		{
			ICoord2D d;
			d.x = (s_dx * (s_moves + 1)) / 20 - (s_dx * s_moves) / 20;
			d.y = (s_dy * (s_moves + 1)) / 20 - (s_dy * s_moves) / 20;
			s_at.x += d.x;
			s_at.y += d.y;
			post(GameMessage::MSG_RAW_MOUSE_LEFT_DRAG, s_at, &d);
			++s_moves;
		}
		else
		{
			post(GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_UP, s_at, nullptr);
			s_step = 4;
		}
	}
	else if (s_step == 4 && t >= 24000)
	{
		GameWindow *panel = (s_gxOverlay != nullptr) ? s_gxOverlay->getFirstWindow() : nullptr;
		Int px = -1, py = -1;
		if (panel != nullptr)
			panel->winGetScreenPosition(&px, &py);
		TheDisplay->takeScreenShot(SCREENSHOT_PNG);
		fprintf(stderr, "[GXTEST] friends pictures: shot 2, panel at (%d,%d)\n", px, py);
		s_step = 9;
	}
	else if (s_step == 9 && s_hostGame && t >= 28000)
	{
		fprintf(stderr, "[GXTEST] friends pictures: hosting a game\n");
		s_step = 10;
		GXRelayHostGameWithOptions(UnicodeString(L"Ridgeback"), AsciiString::TheEmptyString);
	}
}
#endif

void GXBuddyOverlayPump( void )
{
#if defined(GX_TEST_INSTRUMENTS)
	gxTestFriendsPictures();
#endif
	// Every frame, panel open or not: the relay's copy of the friend settings, the friends list and the blocks (WOLBuddyOverlay.cpp).
	GXFriendsSyncPump();
	// Every frame, wherever we are: an invite waits for the game it is to, and its answer for a chat box to say it in.
	relayPumpInvite();
	if (listboxLobbyChat != nullptr || GXLanGameHasChat())
		relayDrainSocialResults();
	if (s_gxOverlay == nullptr)
	{
		// GeneralsX: Left open, it stays open: every screen change closes it (Shell::doPush/doPop),
		// and the first frame of the next Online screen opens it again, over that screen, where the player put it.
		// Opened for the player, not by them: the keyboard stays where the screen put it (the chat box), since the
		// overlay's Init takes the focus as retail's did when it was only ever opened by a click.
		if (!s_gxOverlayMissing && gxPanelHome() && GXBuddyOverlaySavedOpen())
		{
			GameWindow *focus = TheWindowManager->winGetFocus();
			GXBuddyOverlayOpen();
			if (s_gxOverlay != nullptr)
				TheWindowManager->winSetFocus(focus);
		}
		if (s_gxOverlay == nullptr)
			return;
	}
	// The relay-wide list is what says lobby / game room / match / away for each friend (GXRelayFriendStatus). The lobby
	// screen asks for it for its player list; in a game's setup screen the panel asks. A suspended socket (a match) sends
	// nothing, so there the panel says what GXSEEN says.
	if (gxHaveLobbyPresence())
		TheGXLobbyPresence->setPresenceListWanted(TRUE);
	// GeneralsX: Presence follows the overlay out of the lobby. The lobby
	// screen polls it (WOLLobbyMenuUpdate); in a game room or a match that screen is gone, so while the overlay
	// is open there, poll from here - GXSEEN needs no room (Transport::requestRelayPresence) and this stays the
	// one takeRelayPresence consumer. Not while the lobby screen runs its own, so nothing polls twice.
	if (!(s_relayLobby && listboxLobbyChat != nullptr && TheLAN != nullptr))
		relayUpdatePresence();
	s_gxOverlay->runUpdate();
}

// ONLINE ONLY: the relay lobby, a relay game room, a relay match. Offline - skirmish,
// campaign, replay, a plain LAN match, the main menu - the key falls through to the meta map and a bare F5
// recalls View 5 as it always did. The rule and why each fact is needed: GameClient/GXFriendsKey.h.
Bool GXFriendsKeyHere( void )
{
	const Bool relaying = relayTransport() != nullptr;
	return GXFriendsKeyOnline(
		TheShell != nullptr && TheShell->isShellActive(),
		s_relayLobby,
		relaying,
		relaying && TheLAN->GetMyGame() != nullptr,
		TheGameLogic != nullptr && TheGameLogic->isInMultiplayerGame(),
		TheNetwork != nullptr);
}

// GeneralsX: SIGN-OUT FROM THE PLAYER'S OWN NAME. See GUICallbacks.h.
//
// Two flags, drained one frame apart, so no message box is ever opened from inside another
// window's callback (the wedge MainMenu.cpp documents) and the confirmation's Yes never does the
// work itself. Both are cleared on screen entry AND exit: a request raised just before the lobby
// went away must not fire on the next visit, when the player has long forgotten asking.
// (s_signOutAsk / s_signOutGo are declared beside s_tryingToHostOrJoin, above WOLLobbyMenuInit,
// because Init and Shutdown clear them.)

void GXLobbyAskSignOut( void )
{
	s_signOutAsk = TRUE;
}

/// THE SIGN-OUT HAPPENS HERE, AT THE CLICK - only the window work waits a frame.
///
/// Everything below touches files, memory and a socket, and no window, so it is safe inside a
/// message box's callback: the wedge MainMenu.cpp documents is opening ANOTHER box from one, and
/// the shell must not be popped from one either - both of those are left to gxDrainSignOut.
///
/// Doing the work here rather than there is what makes Yes mean yes. The lobby can go away while
/// this box is open - the relay connection drops, and the screen is popped underneath it - and a
/// Yes that only raised a flag would then be drained by nobody: the player confirmed, and stayed
/// signed in, and was told nothing. Now the sign-in is gone the moment they confirm, whatever
/// screen is left to report it.
static void gxSignOutYesCallback( void )
{
	// Only while this lobby is still the screen. A relay join does not set s_tryingToHostOrJoin (see relayJoinSelectedGame), so one already under way can complete while this box is open, and the box then outlives the lobby over the GAME ROOM. Signing out there is what /logout refuses in a relay room: the relay would be told to forget the account and may remove the player from a room others are waiting in.
	// So a Yes that arrives after the lobby has gone does nothing. The drain below applies the same test, which also keeps its simulated Back away from a screen that is animating out (WOLLobbyMenuSystem ignores input then anyway).
	if (!s_relayLobby || isShuttingDown || s_tryingToHostOrJoin)
		return;

	s_signOutResult = GXLobbySignOut();

	// Bring this screen's own bookkeeping up to date now rather than on a tick that may not come.
	// It keeps only a fingerprint of what it last declared (never the token), and the transport's
	// copy was emptied by GXLobbySignOut, so this sends nothing a second time. No window is touched.
	relayRedeclareIdentityIfChanged();

	s_signOutGo = TRUE;
}

static void gxSignOutNoCallback( void )
{
	// Nothing was done, so there is nothing to undo.
}

/// Signing out mid-session: offered only on the player's own name in the Online lobby, never in a room or match.
///
/// It signs out and leaves this lobby, as Back and ESC do: staying would leave the relay holding an unidentified one.
/// Online then asks "Sign in?", which is how a fresh assertion is reached. If the sign-in file could not be
/// deleted, the screen stays and says so in the chat. gxSignOutYesCallback does the sign-out.
static void gxDrainSignOut( void )
{
	// Nothing here may act on a lobby that is going away - see gxSignOutYesCallback.
	if (!s_relayLobby || isShuttingDown)
	{
		s_signOutAsk = FALSE;
		s_signOutGo = FALSE;
		return;
	}

	if (s_signOutAsk)
	{
		s_signOutAsk = FALSE;
		// Re-checked when asking, not when the menu opened: a frame has passed.
		if (GXPlayerIdentity::hasVerifiedIdentity() && !s_tryingToHostOrJoin)
		{
			// A QUESTION, TWO LINES. Asked rather than asserted, because whether the file can be
			// deleted is only known afterwards - and afterwards is when the rare failure is reported,
			// in the chat, below. The retail box does not grow (see the sign-in prompt in
			// MainMenu.cpp, whose five-line predecessor lost its last line), so the break is placed
			// by hand. The second sentence is the one thing a player could wrongly assume: that a
			// copy of this sign-in held anywhere else stops working. It does not, until it expires.
			MessageBoxYesNo(
				TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXSignOutTitle", L"Sign out?"),
				TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXSignOutPrompt",
					L"Remove the sign-in saved on this computer\n"
					L"and leave the lobby? It is not revoked on the server."),
				gxSignOutYesCallback, gxSignOutNoCallback);
		}
		return;		// never ask and act in the same frame
	}

	if (!s_signOutGo)
		return;
	s_signOutGo = FALSE;

	// The sign-out itself already happened, in gxSignOutYesCallback. What is left is the WINDOW
	// half, which is why it waited for a frame outside every callback.
	//
	// ANYTHING LEFT ON DISK KEEPS THE PLAYER HERE, where the chat can say what and why. The same
	// words /logout uses for the same outcomes; the same soft red as its refusals.
	if (s_signOutResult == GX_SIGNOUT_FILE_SURVIVED)
	{
		relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXLoginOutPartial",
			L"Signed out for now, but the account file could not be deleted - you will be "
			L"signed in again next launch."), GameMakeColor(255, 140, 140, 255));
		return;
	}
	if (s_signOutResult == GX_SIGNOUT_COPY_SURVIVED)
	{
		relaySocialSay(TheGameText->FETCH_OR_SUBSTITUTE("GUI:GXLoginOutCopy",
			L"Signed out, but a leftover copy (GXLogin.txt.tmp) could not be deleted. It is "
			L"never used to sign in; delete it by hand to remove it."), GameMakeColor(255, 140, 140, 255));
		return;
	}

	// Leave exactly the way ESC does: a simulated press of Back, so the one leave path runs.
	if (parent != nullptr && buttonBack != nullptr)
		TheWindowManager->winSendSystemMsg(parent, GBM_SELECTED, (WindowMsgData)buttonBack, buttonBackID);
}

void WOLLobbyMenuUpdate( WindowLayout * layout, void *userData)
{
	// GeneralsX: The gx overlay's update is pumped by GameClient::update now
	// (GXBuddyOverlayPump): F5 opens it in the game room and in a match, where this screen is gone.

	gxDrainSignOut();	// GeneralsX: see above

	if (s_whisperPeer != 0 && textEntryChat != nullptr && GadgetTextEntryGetText(textEntryChat).isEmpty())
		s_whisperPeer = 0;		// the Whisper draft was cleared: a name typed later is a name again

	if (s_presDirty && listboxLobbyPlayers != nullptr)
	{
		s_presDirty = FALSE;
		GadgetListBoxSetSelected(listboxLobbyPlayers, -1);
		PopulateLobbyPlayerListbox();
	}

		if(justEntered)
	{
		if(initialGadgetDelay == 1)
		{
			TheTransitionHandler->remove("MainMenuDefaultMenuLogoFade");
			TheTransitionHandler->setGroup("WOLCustomLobbyFade");
			initialGadgetDelay = 2;
			justEntered = FALSE;
		}
		else
			initialGadgetDelay--;
	}
	if (TheGameLogic->isInShellGame() && TheGameLogic->getFrame() == 1)
	{
		SignalUIInteraction(SHELL_SCRIPT_HOOK_GENERALS_ONLINE_ENTERED_FROM_GAME);
	}


	// Drain the login flow's queued lines into the chat box. The service issues a short code the player types in the browser, and this is the only thing that puts it on screen: GXLoginFlow lives below the GUI and cannot print it itself. Undrained, /login opens a browser asking for a code the player was never shown.
	{
		UnicodeString loginLine;
		Color loginColor = 0;
		while (GXLoginFlow::takeMessage(&loginLine, &loginColor))
		{
			relaySocialSay(loginLine, loginColor);
		}
	}

	// GeneralsX: Drain incoming relay lobby chat into the chat box.
	//
	// Drained here rather than from the transport's receive path because the listbox is a UI object
	// and doRecv runs wherever the socket is serviced. The queue is bounded (Transport.h), so a
	// flood costs at most GX_CHAT_QUEUE lines per frame and cannot grow without limit.
	//
	// The sender is identified by the relay-assigned virtual IP, which is the only identity that
	// exists on a relay - there are no accounts. Last octet is the room slot, so "player 3" is the
	// honest thing to call them until there is something better to use.
	if (s_relayLobby && listboxLobbyChat && TheLAN != nullptr)
	{
		char chatLine[256];
		UnsignedInt senderIp = 0;
		while (gxLobbyTakeChat(chatLine, sizeof(chatLine), &senderIp))
		{
			UnicodeString wide;
			wide.translate(AsciiString(chatLine));

			// GeneralsX: The OPERATOR, from the admin panel's Say - drawn
			// exactly like an admin's own line ("HH:MM @Admin text" in the admin row colour) so it
			// reads as somebody with authority speaking rather than as a grey room notice. Only the
			// relay can produce this sender (GXRelaySay.h); never ignorable, never folded into a block.
			//
			// GeneralsX: ...AND A MODERATOR IS DRAWN AS A MODERATOR. The role
			// comes from the sender token the relay stamped, so it is as trustworthy as the relay and
			// nothing on this side decides it. This branch used to be admin-only and the relay had one
			// token, so a moderator's Say drew as "@Admin" in the admin colour.
			const GXSayVoice sayVoice = gxSayVoiceOf(senderIp);
			if (sayVoice == GX_SAY_VOICE_OPERATOR || sayVoice == GX_SAY_VOICE_MODERATOR)
			{
				const GXAssertRole sayRole = (sayVoice == GX_SAY_VOICE_OPERATOR) ? GX_ROLE_ADMIN : GX_ROLE_MOD;
				GXChatBoxAdd(listboxLobbyChat, UnicodeString::TheEmptyString,
					GXLobbySaid(GXLobbyOperatorName(sayRole), wide), GXLobbyRoleTextColor(sayRole, GXChatPlayerColor()));
				continue;
			}

			// Sender 0 is the relay talking, not a player: room slots are never 0, so the relay uses 0.0.0.0 as the
			// sender of a system notice (for example a name change). Rendered grey and verbatim, with no [name]
			// wrapper, so it reads as a statement about the room.
			if (senderIp == 0)
			{
				// GeneralsX: "[L]HH:MM " - the LOBBY is talking, not a
				// player and not your own client.
				//
				// "[L]" does NOT collide with the OS column on this same screen - that column
				// stores the wire tag "L" but RENDERS "Linux". Checked, because it looked like one.
				//
				// Grouped on the same terms as [S]: a burst of room notices in one minute - which
				// is what a lobby filling up looks like - prints one "[L]HH:MM " and indents the
				// rest under it.
				GXChatBoxAdd(listboxLobbyChat, UnicodeString(L"[L]"), wide, GXChatMutedColor());
				// A notice means room state changed under us - re-ask, so the player list and the
				// names on subsequent chat lines update without waiting for the next sweep.
				if (TheLAN != nullptr)
					gxLobbyRequestRoster();
				continue;
			}

			// GeneralsX: Lobby ignore, applied HERE and nowhere else.
			//
			// Receive side, in the menu layer, on purpose. Filtering at the sender would be a
			// promise the wire cannot keep - the relay broadcasts GXSAY to every member of the room
			// and has no per-recipient state, so "do not send this to player X" is not expressible; and
			// filtering in Transport would put a UI preference inside the digest, where changing it
			// costs a four-platform rebuild. The line is still DRAINED either way, so an ignored
			// talker cannot fill the bounded queue and starve everybody else out of it.
			if (relaySlotIsIgnored(senderIp))
				continue;

			// GeneralsX: A player's words go through the language filter on the way in, like every other chat box
			// in the game; the sender's client is not trusted to have done it.
			if (TheLanguageFilter != nullptr)
				TheLanguageFilter->filterLine(wide);

			// GeneralsX: The role decoration and the row colour.
			//
			// The relay decided the role from a signed assertion and enforces every actual rule
			// itself, so this is presentation and nothing else - a patched client can paint itself
			// any colour it likes and still be muted.
			//
			// The DECORATION carries the role without relying on colour at all: <@Name> for a
			// moderator, @Name for an admin. Somebody who cannot tell the two greens apart, or who
			// is reading a screenshot, can still tell them apart. '@' is refused in every path that
			// assigns a name, which is what makes the marker mean something.
			const GXAssertRole role = GXLobbyRoleFromCode(relayRosterRoleForSlot(senderIp));
			const UnicodeString who = relayNickFor(senderIp);
			UnicodeString body;
			if (who.isEmpty())
			{
				UnicodeString anon;
				anon.format(L"P%d", (Int)senderIp);
				body = GXLobbySaid(GXLobbyDecorateName(anon, role), wide);
			}
			else
			{
				body = GXLobbySaid(GXLobbyDecorateName(who, role), wide);
			}
			// Every line carries the stamp, not just [S].
			//
			// A player line never folds into the notice block above and never opens one, hence the empty tag: folding it
			// under an [S] header would make somebody else's words look like this client talking to itself.
			GXChatBoxAdd(listboxLobbyChat, UnicodeString::TheEmptyString, body,
				GXLobbyRoleTextColor(role, GXChatPlayerColor()));
		}

		// Re-key here because admission is asynchronous: enterLobby() leaves presence in STATE_ACQUIRING and the identity
		// arrives later in GXYOU, so the drain below would read presence slots against a game-room key.
		// Cheap per frame; placed before the drain so no slot-keyed state is parsed before the boundary settles.
		relaySyncSocialSessionToRoom();

		// GeneralsX: The private channel, drained beside the public one
		// and for the same reason: the listbox is a UI object and the socket is serviced elsewhere.
		// Both queues are bounded in Transport, so a flood costs a fixed number of lines per frame.
		relayDrainPeerLines();
		relayDrainInvite();
		relayLabelFriendsButton();
		relayUpdatePresence();
		relayReacquireIfStranded();
	}

	// We'll only be successful if we've requested to
	if(isShuttingDown && TheShell->isAnimFinished() && TheTransitionHandler->isFinished())
		shutdownComplete(layout);

	// GX_UI trace: dumps the gates that can swallow every button click on this screen (GBM_SELECTED opens with
	// `if (buttonPushed) break;`; update work is gated on isAnimFinished() and TheTransitionHandler->isFinished()).
	{
		static const Bool s_on = (getenv("GX_UI") != NULL);
		static UnsignedInt s_last = 0;
		const UnsignedInt now = timeGetTime();
		if (s_on && (now - s_last) > 1000)
		{
			s_last = now;
			// selectedRow and joinEnabled are the two that actually matter for driving this screen:
			// ButtonJoin is created DISABLED (winEnable(FALSE) in Init) and is only re-enabled by
			// GLM_SELECTED on the games listbox. A disabled button never emits GBM_SELECTED, so a
			// click on it is silent - which is indistinguishable from a click that missed. Watching
			// selectedRow says whether the row click landed; joinEnabled says whether Join is even
			// clickable yet.
			GameWindow *glb = GetGameListBox();
			Int selRow = -1;
			if (glb != nullptr)
				GadgetListBoxGetSelected(glb, &selRow);
			const Int joinEnabled =
				(buttonJoin != nullptr) ? ((buttonJoin->winGetStatus() & WIN_STATUS_ENABLED) ? 1 : 0) : -1;

			fprintf(stderr,
				"[GXUI] lobby state: animFinished=%d transitionFinished=%d buttonPushed=%d "
				"relayLobby=%d shuttingDown=%d raiseMsgBox=%d listedGames=%d selectedRow=%d joinEnabled=%d\n",
				(Int)TheShell->isAnimFinished(), (Int)TheTransitionHandler->isFinished(),
				(Int)buttonPushed, (Int)s_relayLobby, (Int)isShuttingDown,
				(Int)raiseMessageBoxes, s_relayGameCount, selRow, joinEnabled);
			fflush(stderr);
		}
	}

	if (raiseMessageBoxes)
	{
		RaiseGSMessageBox();
		raiseMessageBoxes = false;
	}

	// GeneralsX: Matchmaking. The relay's half of the update. The GameSpy block below is
	// already gated on TheGameSpyPeerMessageQueue, which is null here, so these are exclusive.
	if (s_relayLobby && !isShuttingDown && !buttonPushed)
	{
		relayLobbyUpdate();
	}

	if (TheShell->isAnimFinished() && TheTransitionHandler->isFinished() && !buttonPushed && TheGameSpyPeerMessageQueue)
	{
		HandleBuddyResponses();
		HandlePersistentStorageResponses();

#ifdef PERF_TEST
		UnsignedInt start = timeGetTime();
		UnsignedInt end = timeGetTime();
		std::list<Int> responses;
		Int numMessages = 0;
#endif // PERF_TEST

		Int allowedMessages = TheGameSpyInfo->getMaxMessagesPerUpdate();
		Bool sawImportantMessage = FALSE;
		Bool shouldRepopulatePlayers = FALSE;
		PeerResponse resp;
		while (allowedMessages-- && !sawImportantMessage && TheGameSpyPeerMessageQueue->getResponse( resp ))
		{
#ifdef PERF_TEST
			++numMessages;
			responses.push_back(resp.peerResponseType);
#endif // PERF_TEST
			switch (resp.peerResponseType)
			{
			case PeerResponse::PEERRESPONSE_JOINGROUPROOM:
				sawImportantMessage = TRUE;
				if (resp.joinGroupRoom.ok)
				{
					//buttonPushed = true;
					TheGameSpyInfo->setCurrentGroupRoom(resp.joinGroupRoom.id);
					TheGameSpyInfo->getPlayerInfoMap()->clear();
					GroupRoomMap::iterator iter = TheGameSpyInfo->getGroupRoomList()->find(resp.joinGroupRoom.id);
					if (iter != TheGameSpyInfo->getGroupRoomList()->end())
					{
						GameSpyGroupRoom room = iter->second;
						UnicodeString msg;
						msg.format(TheGameText->fetchGameOnly("GUI:LobbyJoined"), room.m_translatedName.str());
						TheGameSpyInfo->addText(msg, GameSpyColor[GSCOLOR_DEFAULT], nullptr);
					}
				}
				else
				{
					DEBUG_LOG(("WOLLobbyMenuUpdate() - joining best group room"));
					TheGameSpyInfo->joinBestGroupRoom();
				}
				populateGroupRoomListbox(comboLobbyGroupRooms);
				shouldRepopulatePlayers = TRUE;
				break;
			case PeerResponse::PEERRESPONSE_PLAYERCHANGEDFLAGS:
				{
					PlayerInfo p;
					fillPlayerInfo(&resp, &p);
					TheGameSpyInfo->updatePlayerInfo(p);
					shouldRepopulatePlayers = TRUE;
				}
				break;
			case PeerResponse::PEERRESPONSE_PLAYERCHANGEDNICK:
				{
					PlayerInfo p;
					fillPlayerInfo(&resp, &p);
					TheGameSpyInfo->updatePlayerInfo(p);
					shouldRepopulatePlayers = TRUE;
				}
				break;
			case PeerResponse::PEERRESPONSE_PLAYERINFO:
				{
					PlayerInfo p;
					fillPlayerInfo(&resp, &p);
					TheGameSpyInfo->updatePlayerInfo(p);
					shouldRepopulatePlayers = TRUE;
				}
				break;
			case PeerResponse::PEERRESPONSE_PLAYERJOIN:
				{
					if (resp.player.roomType == GroupRoom)
					{
						PlayerInfo p;
						fillPlayerInfo(&resp, &p);
						TheGameSpyInfo->updatePlayerInfo(p);
						shouldRepopulatePlayers = TRUE;
					}
				}
				break;
			case PeerResponse::PEERRESPONSE_PLAYERUTM:
			case PeerResponse::PEERRESPONSE_ROOMUTM:
				{
					DEBUG_LOG(("Putting off a UTM in the lobby"));
					TheLobbyQueuedUTMs.push_back(resp);
				}
				break;
			case PeerResponse::PEERRESPONSE_PLAYERLEFT:
				{
					PlayerInfo p;
					fillPlayerInfo(&resp, &p);
					TheGameSpyInfo->playerLeftGroupRoom(resp.nick.c_str());
					shouldRepopulatePlayers = TRUE;
				}
				break;
			case PeerResponse::PEERRESPONSE_MESSAGE:
				{
					TheGameSpyInfo->addChat(resp.nick.c_str(), resp.message.profileID,
						UnicodeString(resp.text.c_str()), !resp.message.isPrivate, resp.message.isAction, listboxLobbyChat);
				}
				break;
			case PeerResponse::PEERRESPONSE_DISCONNECT:
				{
					sawImportantMessage = TRUE;
					UnicodeString title, body;
					AsciiString disconMunkee;
					disconMunkee.format("GUI:GSDisconReason%d", resp.discon.reason);
					title = TheGameText->fetch( "GUI:GSErrorTitle" );
					body = TheGameText->fetch( disconMunkee );
					GameSpyCloseAllOverlays();
					GSMessageBoxOk( title, body );
					TheGameSpyInfo->reset();
					TheShell->pop();
				}
				break;
			case PeerResponse::PEERRESPONSE_CREATESTAGINGROOM:
				{
					sawImportantMessage = TRUE;
					SetLobbyAttemptHostJoin(FALSE);
					if (resp.createStagingRoom.result == PEERJoinSuccess)
					{
						// Woohoo!  On to our next screen!
						buttonPushed = true;
						nextScreen = "Menus/GameSpyGameOptionsMenu.wnd";
						TheShell->pop();
						TheGameSpyInfo->markAsStagingRoomHost();
						TheGameSpyInfo->setGameOptions();
					}
				}
				break;
			case PeerResponse::PEERRESPONSE_JOINSTAGINGROOM:
				{
					sawImportantMessage = TRUE;
					SetLobbyAttemptHostJoin(FALSE);
					Bool isHostPresent = TRUE;
					if (resp.joinStagingRoom.ok == PEERTrue)
					{
						GameSpyStagingRoom *room = TheGameSpyInfo->getCurrentStagingRoom();
						if (!room)
						{
							isHostPresent = FALSE;
						}
						else
						{
							isHostPresent = FALSE;
							for (Int i=0; i<MAX_SLOTS; ++i)
							{
								AsciiString hostName;
								hostName.translate(room->getConstSlot(0)->getName());
								const char *firstPlayer = resp.stagingRoomPlayerNames[i].c_str();
								if (strcmp(hostName.str(), firstPlayer) == 0)
								{
									DEBUG_LOG(("Saw host %s == %s in slot %d", hostName.str(), firstPlayer, i));
									isHostPresent = TRUE;
								}
							}
						}
					}
					if (resp.joinStagingRoom.ok == PEERTrue && isHostPresent)
					{
						// Woohoo!  On to our next screen!
						buttonPushed = true;
						nextScreen = "Menus/GameSpyGameOptionsMenu.wnd";
						TheShell->pop();
					}
					else
					{
						UnicodeString s;

						switch(resp.joinStagingRoom.result)
						{
						case PEERFullRoom:        // The room is full.
							s = TheGameText->fetch("GUI:JoinFailedRoomFull");
							break;
						case PEERInviteOnlyRoom:  // The room is invite only.
							s = TheGameText->fetch("GUI:JoinFailedInviteOnly");
							break;
						case PEERBannedFromRoom:  // The local user is banned from the room.
							s = TheGameText->fetch("GUI:JoinFailedBannedFromRoom");
							break;
						case PEERBadPassword:     // An incorrect password (or none) was given for a passworded room.
							s = TheGameText->fetch("GUI:JoinFailedBadPassword");
							break;
						case PEERAlreadyInRoom:   // The local user is already in or entering a room of the same type.
							s = TheGameText->fetch("GUI:JoinFailedAlreadyInRoom");
							break;
						case PEERNoConnection:    // Can't join a room if there's no chat connection.
							s = TheGameText->fetch("GUI:JoinFailedNoConnection");
							break;
						default:
							s = TheGameText->fetch("GUI:JoinFailedDefault");
							break;
						}
						GSMessageBoxOk(TheGameText->fetch("GUI:JoinFailedDefault"), s);
						if (groupRoomToJoin)
						{
							DEBUG_LOG(("WOLLobbyMenuUpdate() - rejoining group room %d", groupRoomToJoin));
							TheGameSpyInfo->joinGroupRoom(groupRoomToJoin);
							groupRoomToJoin = 0;
						}
						else
						{
							DEBUG_LOG(("WOLLobbyMenuUpdate() - joining best group room"));
							TheGameSpyInfo->joinBestGroupRoom();
						}
					}
				}
				break;
			case PeerResponse::PEERRESPONSE_STAGINGROOMLISTCOMPLETE:
				TheGameSpyInfo->sawFullGameList();
				break;
			case PeerResponse::PEERRESPONSE_STAGINGROOM:
				{
					GameSpyStagingRoom room;
					switch(resp.stagingRoom.action)
					{
					case PEER_CLEAR:
						TheGameSpyInfo->clearStagingRoomList();
						//TheGameSpyInfo->addText( L"gameList: PEER_CLEAR", GameSpyColor[GSCOLOR_DEFAULT], listboxLobbyChat );
						break;
					case PEER_ADD:
					case PEER_UPDATE:
					{
						if (resp.stagingRoom.percentComplete == 100)
						{
							TheGameSpyInfo->sawFullGameList();
						}

						//if (ParseAsciiStringToGameInfo(&room, resp.stagingRoomMapName.c_str()))
						//if (ParseAsciiStringToGameInfo(&room, resp.stagingServerGameOptions.c_str()))
						Bool serverOk = TRUE;
						if (resp.stagingRoomMapName.empty())
						{
							serverOk = FALSE;
						}
						// fix for ghost game problem - need to iterate over all resp.stagingRoomPlayerNames[i]
						Bool sawSelf = FALSE;
						//for (Int i=0; i<MAX_SLOTS; ++i)
						//{
							if (TheGameSpyInfo->getLocalName() == resp.stagingRoomPlayerNames[0].c_str())
							{
								sawSelf = TRUE; // don't show ghost games for myself
							}
						//}
						if (sawSelf)
							serverOk = FALSE;

						if (serverOk)
						{
							room.setGameName(UnicodeString(resp.stagingServerName.c_str()));
							room.setID(resp.stagingRoom.id);
							room.setHasPassword(resp.stagingRoom.requiresPassword);
							room.setVersion(resp.stagingRoom.version);
							room.setExeCRC(resp.stagingRoom.exeCRC);
							room.setIniCRC(resp.stagingRoom.iniCRC);
							room.setAllowObservers(resp.stagingRoom.allowObservers);
              room.setUseStats(resp.stagingRoom.useStats);
							room.setPingString(resp.stagingServerPingString.c_str());
							room.setLadderIP(resp.stagingServerLadderIP.c_str());
							room.setLadderPort(resp.stagingRoom.ladderPort);
							room.setReportedNumPlayers(resp.stagingRoom.numPlayers);
							room.setReportedMaxPlayers(resp.stagingRoom.maxPlayers);
							room.setReportedNumObservers(resp.stagingRoom.numObservers);

							Int i;
							AsciiString gsMapName = resp.stagingRoomMapName.c_str();
							AsciiString mapName = "";
							for (i=0; i<gsMapName.getLength(); ++i)
							{
								char c = gsMapName.getCharAt(i);
								if (c != '/')
									mapName.concat(c);
								else
									mapName.concat('\\');
							}
							room.setMap(TheGameState->portableMapPathToRealMapPath(mapName));

							Int numPlayers = 0;
							for (i=0; i<MAX_SLOTS; ++i)
							{
								GameSpyGameSlot *slot = room.getGameSpySlot(i);
								if (slot)
								{
									slot->setWins( resp.stagingRoom.wins[i] );
									slot->setLosses( resp.stagingRoom.losses[i] );
									slot->setProfileID( resp.stagingRoom.profileID[i] );
									slot->setPlayerTemplate( resp.stagingRoom.faction[i] );
									slot->setColor( resp.stagingRoom.color[i] );
									if (resp.stagingRoom.profileID[i] == SLOT_EASY_AI)
									{
										slot->setState(SLOT_EASY_AI);
										++numPlayers;
									}
									else if (resp.stagingRoom.profileID[i] == SLOT_MED_AI)
									{
										slot->setState(SLOT_MED_AI);
										++numPlayers;
									}
									else if (resp.stagingRoom.profileID[i] == SLOT_BRUTAL_AI)
									{
										slot->setState(SLOT_BRUTAL_AI);
										++numPlayers;
									}
									else if (!resp.stagingRoomPlayerNames[i].empty())
									{
										UnicodeString nameUStr;
										nameUStr.translate(resp.stagingRoomPlayerNames[i].c_str());
										slot->setState(SLOT_PLAYER, nameUStr);
										++numPlayers;
									}
									else
									{
										slot->setState(SLOT_OPEN);
									}
								}
							}
							DEBUG_ASSERTCRASH(numPlayers, ("Game had no players!"));
							//DEBUG_LOG(("Saw room: hasPass=%d, allowsObservers=%d", room.getHasPassword(), room.getAllowObservers()));
							if (resp.stagingRoom.action == PEER_ADD)
							{
								TheGameSpyInfo->addStagingRoom(room);
								//TheGameSpyInfo->addText( L"gameList: PEER_ADD", GameSpyColor[GSCOLOR_DEFAULT], listboxLobbyChat );
							}
							else
							{
								TheGameSpyInfo->updateStagingRoom(room);
								//TheGameSpyInfo->addText( L"gameList: PEER_UPDATE", GameSpyColor[GSCOLOR_DEFAULT], listboxLobbyChat );
							}
						}
						else
						{
							room.setID(resp.stagingRoom.id);
							TheGameSpyInfo->removeStagingRoom(room);
							//TheGameSpyInfo->addText( L"gameList: PEER_UPDATE FAILED", GameSpyColor[GSCOLOR_DEFAULT], listboxLobbyChat );
						}
						break;
					}
					case PEER_REMOVE:
						room.setID(resp.stagingRoom.id);
						TheGameSpyInfo->removeStagingRoom(room);
						//TheGameSpyInfo->addText( L"gameList: PEER_REMOVE", GameSpyColor[GSCOLOR_DEFAULT], listboxLobbyChat );
						break;
					default:
						//TheGameSpyInfo->addText( L"gameList: Unknown", GameSpyColor[GSCOLOR_DEFAULT], listboxLobbyChat );
						break;
					}
				}
				break;
			}
		}
#if 0
		if (shouldRepopulatePlayers)
		{
			PopulateLobbyPlayerListbox();
		}
#else
		refreshPlayerList();
#endif

#ifdef PERF_TEST
		// check performance
		end = timeGetTime();
		PERF_LOG(("Frame time was %d ms", end-start));
		std::list<Int>::const_iterator it;
		for (it = responses.begin(); it != responses.end(); ++it)
		{
			PERF_LOG(("  %s", getMessageString(*it)));
		}
		PERF_LOG((""));
#endif // PERF_TEST

#if 0
// Removed 2-17-03 to pull out into a function so we can do the same checks
		Int refreshInterval = gameListRefreshInterval;

		if ((gameListRefreshTime == 0) || ((gameListRefreshTime + refreshInterval) <= timeGetTime()))
		{
			if (TheGameSpyInfo->hasStagingRoomListChanged())
			{
				//DEBUG_LOG(("################### refreshing game list"));
				//DEBUG_LOG(("gameRefreshTime=%d, refreshInterval=%d, now=%d", gameListRefreshTime, refreshInterval, timeGetTime()));
				RefreshGameListBoxes();
				gameListRefreshTime = timeGetTime();
			} else {
				//DEBUG_LOG(("-"));
			}
		} else {
			//DEBUG_LOG(("gameListRefreshTime: %d refreshInterval: %d", gameListRefreshTime, refreshInterval));
		}
#else
	refreshGameList();
#endif
	}
}

//-------------------------------------------------------------------------------------------------
/** WOL Lobby Menu input callback */
//-------------------------------------------------------------------------------------------------
WindowMsgHandledType WOLLobbyMenuInput( GameWindow *window, UnsignedInt msg,
																			 WindowMsgData mData1, WindowMsgData mData2 )
{
	switch( msg )
	{

		// --------------------------------------------------------------------------------------------
		case GWM_CHAR:
		{
			UnsignedByte key = mData1;
			UnsignedByte state = mData2;
			if (buttonPushed)
				break;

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
																							(WindowMsgData)buttonBack, buttonBackID );

					}

					// don't let key fall through anywhere else
					return MSG_HANDLED;

				}

			}

		}

	}

	return MSG_IGNORED;
}

//static void doSliderTrack(GameWindow *control, Int val)
//{
//	Int sliderW, sliderH, sliderX, sliderY;
//	control->winGetPosition(&sliderX, &sliderY);
//	control->winGetSize(&sliderW, &sliderH);
//	Real cursorY = sliderY + (100-val)*0.01f*sliderH;
//
//	extern GameWindow *listboxLobbyGamesSmall;
//	extern GameWindow *listboxLobbyGamesLarge;
//	extern GameWindow *listboxLobbyGameInfo;
//
//	static Int gwsX = 0, gwsY = 0, gwsW = 0, gwsH = 0;
//	static Int gwlX = 0, gwlY = 0, gwlW = 0, gwlH = 0;
//	static Int gwiX = 0, gwiY = 0, gwiW = 0, gwiH = 0;
//	static Int pwX = 0, pwY = 0, pwW = 0, pwH = 0;
//	static Int chatPosX = 0, chatPosY = 0, chatW = 0, chatH = 0;
//	static Int spacing = 0;
//	if (chatPosX == 0)
//	{
//		listboxLobbyChat->winGetPosition(&chatPosX, &chatPosY);
//		listboxLobbyChat->winGetSize(&chatW, &chatH);
//
////		listboxLobbyGamesSmall->winGetPosition(&gwsX, &gwsY);
////		listboxLobbyGamesSmall->winGetSize(&gwsW, &gwsH);
//
//		listboxLobbyGamesLarge->winGetPosition(&gwlX, &gwlY);
//		listboxLobbyGamesLarge->winGetSize(&gwlW, &gwlH);
//
////		listboxLobbyGameInfo->winGetPosition(&gwiX, &gwiY);
////		listboxLobbyGameInfo->winGetSize(&gwiW, &gwiH);
////
//		listboxLobbyPlayers->winGetPosition(&pwX, &pwY);
//		listboxLobbyPlayers->winGetSize(&pwW, &pwH);
//
//		spacing = chatPosY - pwY - pwH;
//	}
//
//	Int newChatY = cursorY;
//	Int newChatH = chatH + chatPosY - newChatY;
//	listboxLobbyChat->winSetPosition(chatPosX, newChatY);
//	listboxLobbyChat->winSetSize(chatW, newChatH);
//
//	Int newH = cursorY - pwY - spacing;
//	listboxLobbyPlayers->winSetSize(pwW, newH);
////	listboxLobbyGamesSmall->winSetSize(gwsW, newH);
//	listboxLobbyGamesLarge->winSetSize(gwlW, newH);
////	listboxLobbyGameInfo->winSetSize(gwiW, newH);


//-------------------------------------------------------------------------------------------------
/** WOL Lobby Menu window system callback */
//-------------------------------------------------------------------------------------------------
WindowMsgHandledType WOLLobbyMenuSystem( GameWindow *window, UnsignedInt msg,
														 WindowMsgData mData1, WindowMsgData mData2 )
{
	UnicodeString txtInput;
	static NameKeyType buttonGameListTypeToggleID = NAMEKEY_INVALID;

	// A screen animating out must not act on clicks: WOLLobbyMenuShutdown nulls TheGameSpyInfo and clears s_relayLobby
	// but leaves the layout live for the exit animation, so a tap on Back reaches `TheGameSpyInfo->leaveGroupRoom()`.
	// Ignore all interaction instead. GWM_CREATE / GWM_DESTROY / GWM_INPUT_FOCUS still pass through:
	// swallowing lifecycle messages would strand the window manager.
	if( isShuttingDown )
	{
		switch( msg )
		{
			case GWM_CREATE:
			case GWM_DESTROY:
			case GWM_INPUT_FOCUS:
				break;
			default:
				return MSG_IGNORED;
		}
	}

	switch( msg )
	{


		//---------------------------------------------------------------------------------------------
		case GWM_CREATE:
			{
				buttonGameListTypeToggleID = NAMEKEY("WOLCustomLobby.wnd:ButtonGameListToggle");
//				sliderChatAdjustID = NAMEKEY("WOLCustomLobby.wnd:SliderChatAdjust");

				break;
			}

		//---------------------------------------------------------------------------------------------
		case GWM_DESTROY:
			{
				break;
			}

		//---------------------------------------------------------------------------------------------
		case GWM_INPUT_FOCUS:
			{
				// if we're givin the opportunity to take the keyboard focus we must say we want it
				if( mData1 == TRUE )
					*(Bool *)mData2 = TRUE;

				return MSG_HANDLED;
			}

		//---------------------------------------------------------------------------------------------
		case GLM_SELECTED:
			{
				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();
				if (s_relayLobby && controlID == listboxLobbyPlayersID && gxPresHeaderClicked((Int)mData2))
					break;
				if ( controlID == GetGameListBoxID() )
				{
					int rowSelected = mData2;
					if (s_relayLobby)
					{
						// There is no extended-info round trip: the GXGAME reply is everything the relay knows about a game.
						// Enable Join on the row's game, not its index: row 0 is the header and the "no lobbies available" notice
						// takes a row, neither with item data. relaySelectedGameID() returns 0 for a row with no game, so the
						// button state and the join precondition are one test.
						s_relaySelectedID = relaySelectedGameID();

						// GeneralsX: Do not leave a non-game row HIGHLIGHTED.
						//
						// Gating Join on the row's game (above) stopped the header row from arming a
						// join, but the listbox still DREW it selected - so the column header sat
						// there highlighted as though it were a chosen game, and so did the "no
						// lobbies available" notice. Dropping the selection makes the visible state
						// agree with the button state, and turns a click on the header into a
						// visible no-op rather than something that looks like it worked.
						if (s_relaySelectedID == 0 && rowSelected >= 0)
							GadgetListBoxSetSelected(control, -1);

						buttonJoin->winEnable(s_relaySelectedID > 0);
						relayRefreshPlayerList();
						break;
					}
					if( rowSelected >= 0 )
					{
						buttonJoin->winEnable(TRUE);
						static UnsignedInt lastFrame = 0;
						static Int lastID = -1;
						UnsignedInt now = TheGameClient->getFrame();

						PeerRequest req;
						req.peerRequestType = PeerRequest::PEERREQUEST_GETEXTENDEDSTAGINGROOMINFO;
					// GeneralsX: 64-bit safe pointer cast
					req.stagingRoom.id = static_cast<Int>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(control, rowSelected, 0)));

						lastID = req.stagingRoom.id;
						lastFrame = now;
					}
					else
					{
						buttonJoin->winEnable(FALSE);
					}
					if (GetGameInfoListBox())
					{
						RefreshGameInfoListBox(GetGameListBox(), GetGameInfoListBox());
					}
				}

				break;
			}

		//---------------------------------------------------------------------------------------------
		case GBM_SELECTED:
			{
				if (buttonPushed)
					break;

				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();

				if (HandleSortButton((NameKeyType)controlID))
					break;

				if (s_relayLobby && gxPresTabClicked(control))
					break;

				// GeneralsX: ButtonEmote is the SEND button on this screen.
				if (s_relayLobby && controlID == buttonEmoteID)
				{
					relaySubmitChat();
					break;
				}

				// If we back out, just bail - we haven't gotten far enough to need to log out
				if ( controlID == buttonBackID )
				{
					if (s_tryingToHostOrJoin)
						break;

					if (s_relayLobby)
					{
						// GeneralsX: Matchmaking. Nothing to leave - a relay room is not a
						// chat channel and leaveGroupRoom() is a peerchat request. And no next
						// screen: WOLWelcomeMenu is the GameSpy login screen, so pushing it would
						// send a player who pressed Back straight back into the dead service the
						// Online button was changed to avoid. Pop to wherever we came from.
						SetLobbyAttemptHostJoin( TRUE ); // pretend, so nothing else queues up
						buttonPushed = true;
						nextScreen = nullptr;
						TheShell->pop();
						break;
					}

					// Leave any group room, then pop off the screen
					TheGameSpyInfo->leaveGroupRoom();

					SetLobbyAttemptHostJoin( TRUE ); // pretend, since we don't want to queue up another action
					buttonPushed = true;
					nextScreen = "Menus/WOLWelcomeMenu.wnd";
					TheShell->pop();

				}
				else if ( controlID == buttonRefreshID )
				{
					// Added 2/17/03 added the game refresh button
					if (s_relayLobby)
					{
						// GeneralsX: Matchmaking. Redrawing what we already have is not a
						// refresh - the relay only answers when asked, so ask again first.
						relayRequestGameList();
					}
					refreshGameList(TRUE);
					refreshPlayerList(TRUE);
				}
				else if ( controlID == buttonHostID )
				{
					if (s_tryingToHostOrJoin)
						break;

					if (s_relayLobby)
					{
						// GSOVERLAY_GAMEOPTIONS is the GameSpy staging-room overlay. Our lobby is a LAN game on a virtual network, so
						// hosting is the same two calls Direct Connect makes, and LANAPI::OnGameCreate pushes the game options screen.
						// Ask first: open Menus/PopupHostGame.wnd so the password is set before the room is advertised.
						// No SetLobbyAttemptHostJoin: the popup's Cancel clears it unconditionally.
						GameSpyOpenOverlay(GSOVERLAY_GAMEOPTIONS);
						break;
					}

					SetLobbyAttemptHostJoin( TRUE );
					TheLobbyQueuedUTMs.clear();
					groupRoomToJoin = TheGameSpyInfo->getCurrentGroupRoom();
					GameSpyOpenOverlay(GSOVERLAY_GAMEOPTIONS);
				}
				else if ( controlID == buttonJoinID )
				{
					if (s_tryingToHostOrJoin)
						break;

					if (s_relayLobby)
					{
						relayJoinSelectedGame();
						break;
					}

					TheLobbyQueuedUTMs.clear();
					// Look for a game to join
					groupRoomToJoin = TheGameSpyInfo->getCurrentGroupRoom();
					Int selected;
					GadgetListBoxGetSelected(GetGameListBox(), &selected);
					if (selected >= 0)
					{
						// GeneralsX: 64-bit safe pointer cast
						Int selectedID = static_cast<Int>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(GetGameListBox(), selected)));
						if (selectedID > 0)
						{
							StagingRoomMap *srm = TheGameSpyInfo->getStagingRoomList();
							StagingRoomMap::iterator srmIt = srm->find(selectedID);
							if (srmIt != srm->end())
							{
								GameSpyStagingRoom *roomToJoin = srmIt->second;
								if (!roomToJoin || roomToJoin->getExeCRC() != TheGlobalData->m_exeCRC || roomToJoin->getIniCRC() != TheGlobalData->m_iniCRC)
								{
									// bad crc.  don't go.
									DEBUG_LOG(("WOLLobbyMenuSystem - CRC mismatch with the game I'm trying to join. My CRC's - EXE:0x%08X INI:0x%08X  Their CRC's - EXE:0x%08x INI:0x%08x", TheGlobalData->m_exeCRC, TheGlobalData->m_iniCRC, roomToJoin->getExeCRC(), roomToJoin->getIniCRC()));
#if defined(RTS_DEBUG)
									if (TheGlobalData->m_netMinPlayers)
									{
										GSMessageBoxOk(TheGameText->fetch("GUI:JoinFailedDefault"), TheGameText->fetch("GUI:JoinFailedCRCMismatch"));
										break;
									}
									else if (g_fakeCRC)
									{
										TheWritableGlobalData->m_exeCRC = roomToJoin->getExeCRC();
										TheWritableGlobalData->m_iniCRC = roomToJoin->getIniCRC();
									}
#else
									GSMessageBoxOk(TheGameText->fetch("GUI:JoinFailedDefault"), TheGameText->fetch("GUI:JoinFailedCRCMismatch"));
									break;
#endif
								}
								Bool unknownLadder = (roomToJoin->getLadderPort() && TheLadderList->findLadder(roomToJoin->getLadderIP(), roomToJoin->getLadderPort()) == nullptr);
								if (unknownLadder)
								{
									GSMessageBoxOk(TheGameText->fetch("GUI:JoinFailedDefault"), TheGameText->fetch("GUI:JoinFailedUnknownLadder"));
									break;
								}
								if (roomToJoin->getNumPlayers() == MAX_SLOTS)
								{
									GSMessageBoxOk(TheGameText->fetch("GUI:JoinFailedDefault"), TheGameText->fetch("GUI:JoinFailedRoomFull"));
									break;
								}
								TheGameSpyInfo->markAsStagingRoomJoiner(selectedID);
								TheGameSpyGame->setGameName(roomToJoin->getGameName());
								TheGameSpyGame->setLadderIP(roomToJoin->getLadderIP());
								TheGameSpyGame->setLadderPort(roomToJoin->getLadderPort());
								SetLobbyAttemptHostJoin( TRUE );
								if (roomToJoin->getHasPassword())
								{
									GameSpyOpenOverlay(GSOVERLAY_GAMEPASSWORD);
								}
								else
								{
									// no password - just join it
									PeerRequest req;
									req.peerRequestType = PeerRequest::PEERREQUEST_JOINSTAGINGROOM;
									req.text = srmIt->second->getGameName().str();
									req.stagingRoom.id = selectedID;
									req.password = "";
									TheGameSpyPeerMessageQueue->addRequest(req);
								}
							}
						}
						else
						{
							GSMessageBoxOk(TheGameText->fetch("GUI:Error"), TheGameText->fetch("GUI:NoGameInfo"), nullptr);
						}
					}
					else
					{
						GSMessageBoxOk(TheGameText->fetch("GUI:Error"), TheGameText->fetch("GUI:NoGameSelected"), nullptr);
					}
				}
				else if ( controlID == buttonBuddyID )
				{
					// The buddy list is a GameSpy profile feature, and GameSpyOpenOverlay dereferences the buddy message queue we
					// never created. On the relay path this button is FRIENDS: it opens the retail overlay on the local store.
					// relayPrintFriends is still what /friend with no argument runs.
					if (s_relayLobby)
					{
						GXBuddyOverlayToggle();
						break;
					}

					GameSpyToggleOverlay( GSOVERLAY_BUDDY );
				}
				else if ( controlID == buttonGameListTypeToggleID )
				{
					ToggleGameListType();
				}
				else if ( controlID == buttonEmoteID )
				{
					// GeneralsX: Matchmaking. No chat channel exists on the relay, and
					// sendChat posts to the peer message queue. See the note in Init.
					if (s_relayLobby)
						break;

				// read the user's input and clear the entry box
					UnicodeString txtInput;
					txtInput.set(GadgetTextEntryGetText( textEntryChat ));
					GadgetTextEntrySetText(textEntryChat, UnicodeString::TheEmptyString);
					txtInput.trim();
					if (!txtInput.isEmpty())
					{
						// Send the message
						TheGameSpyInfo->sendChat( txtInput, FALSE, listboxLobbyPlayers ); // 'emote' button now just sends text
					}
				}

				break;
			}

		//---------------------------------------------------------------------------------------------
		case GCM_SELECTED:
			{
				if (s_tryingToHostOrJoin)
					break;
				// GeneralsX: Matchmaking. The group-room dropdown does not switch rooms
				// here: it names the relay we are on, and joinGroupRoom/leaveGroupRoom are both
				// peerchat requests.
				// GeneralsX: It IS the game-list filter now, so the relay
				// path reads the selection instead of ignoring the message outright.
				if (s_relayLobby)
				{
					GameWindow *relayControl = (GameWindow *)mData1;
					if (relayControl != nullptr
						&& relayControl->winGetWindowId() == (Int)comboLobbyGroupRoomsID)
					{
						Int row = -1;
						GadgetComboBoxGetSelectedPos(relayControl, &row);
						if (row >= 0)
						{
							// GeneralsX: 64-bit safe pointer cast, as elsewhere in this file
							const Int data = static_cast<Int>(reinterpret_cast<intptr_t>(
								GadgetComboBoxGetItemData(relayControl, row)));
							// relaySetFriendsOnly returns immediately when nothing changed, which is
							// what makes it safe for this to also be raised by our own
							// GadgetComboBoxSetSelectedPos call in relaySyncFilterCombo.
							relaySetFriendsOnly(data != 0);
						}
					}
					break;
				}
				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();
				if( controlID == comboLobbyGroupRoomsID )
				{
					int rowSelected = -1;
					GadgetComboBoxGetSelectedPos(control, &rowSelected);

					DEBUG_LOG(("Row selected = %d", rowSelected));
					if (rowSelected >= 0)
					{
						Int groupID;
						// GeneralsX: 64-bit safe pointer cast
						groupID = static_cast<Int>(reinterpret_cast<intptr_t>(GadgetComboBoxGetItemData(comboLobbyGroupRooms, rowSelected)));
						DEBUG_LOG(("ItemData was %d, current Group Room is %d", groupID, TheGameSpyInfo->getCurrentGroupRoom()));
						if (groupID && groupID != TheGameSpyInfo->getCurrentGroupRoom())
						{
							TheGameSpyInfo->leaveGroupRoom();
							TheGameSpyInfo->joinGroupRoom(groupID);

							if (TheGameSpyConfig->restrictGamesToLobby())
							{
								TheGameSpyInfo->clearStagingRoomList();
								RefreshGameListBoxes();
								PeerRequest req;
								req.peerRequestType = PeerRequest::PEERREQUEST_STARTGAMELIST;
								req.gameList.restrictGameList = TRUE;
								TheGameSpyPeerMessageQueue->addRequest(req);
							}
						}
					}
				}
			}
			break;

		//---------------------------------------------------------------------------------------------
		case GLM_DOUBLE_CLICKED:
			{
				if (buttonPushed)
					break;

				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();
				if (controlID == GetGameListBoxID())
				{
					int rowSelected = mData2;

					if (rowSelected >= 0)
					{
						GadgetListBoxSetSelected( control, rowSelected );
						GameWindow *button = TheWindowManager->winGetWindowFromId( window, buttonJoinID );

						TheWindowManager->winSendSystemMsg( window, GBM_SELECTED,
																								(WindowMsgData)button, buttonJoinID );
					}
				}
				break;
			}

		//---------------------------------------------------------------------------------------------
		case GLM_RIGHT_CLICKED:
			{
				// GeneralsX: On the relay this is the SENDING HALF of
				// the card exchange - the click-a-name idiom the retail RC menus were built for,
				// re-pointed at slots instead of GameSpy profiles. The old blanket break said
				// "every entry is a no-op or a null queue write", which was true until the
				// overlay's handler learned the BY_SLOT payload; now the stranger menu's Add
				// offers our card, the request menu answers one, and the friend menu's entries
				// act on the durable id resolved at action time.
				if (s_relayLobby)
				{
					GameWindow *rControl = (GameWindow *)mData1;
					if (rControl == nullptr || rControl->winGetWindowId() != listboxLobbyPlayersID)
						break;
					RightClickStruct *rc = (RightClickStruct *)mData2;
					if (rc == nullptr || rc->pos < 0)
						break;
					// Who the row is was stamped when it was drawn; a header or a notice is nobody.
					// GeneralsX: 64-bit safe pointer cast, as elsewhere in this file
					const Int row = static_cast<Int>(reinterpret_cast<intptr_t>(
						GadgetListBoxGetItemData(rControl, rc->pos, 0))) - 1;
					if (row != rc->pos || row < 0 || row >= s_presRows || s_presRowSection[row] >= 0)
						break;
					const GXPresRow who = s_presRowWho[row];
					// GeneralsX: THE PLAYER'S OWN NAME opens EA's "this is
					// me" menu - RCLocalPlayerMenu.wnd, the one the GameSpy branch below opens for
					// the local profile - carrying Sign Out. Only while signed in (there is nothing
					// to remove otherwise) and not mid host/join (leaving would strand it). The
					// retail GameSpy path is untouched; this is the relay branch's own row.
					if (who.me)
					{
						if (GXPlayerIdentity::hasVerifiedIdentity() && !s_tryingToHostOrJoin)
						{
							GadgetListBoxSetSelected(rControl, rc->pos);
							GXBuddyOpenSelfRCMenu(rc->mouseX, rc->mouseY);
						}
						break;
					}

					// EVERY OTHER ROW OPENS A MENU. By handle when the relay gave one - a player in a match, in another lobby, or
					// here on a client that reads them - else by room slot (an older client here), else with its buttons
					// greyed and a line saying why: an unsigned player elsewhere, or a relay that cannot reach them.
					// A request that came by slot is answered by slot, whatever the row could do now.
					UnsignedInt peer = 0;
					if (who.slot > 0 && who.slot <= (UnsignedInt)GX_ROOM_SLOTS && relayRequestLive((Int)who.slot)
							&& strcmp(relayRosterNickForSlot(who.slot), who.nick) == 0)
						peer = who.slot;
					else if (who.handle[0] != '\0' && gxHaveLobbyPresence() && TheGXLobbyPresence->relaySaidSoc1()
							&& GXPlayerIdentity::hasVerifiedIdentity())		// a guest can still use a room slot
						peer = relayRemotePeer(who.handle, who.nick);
					if (peer == 0 && who.slot > 0 && who.slot <= (UnsignedInt)GX_ROOM_SLOTS)
					{
						// Revalidation point one of two: the rendered row must still name the current
						// occupant. Roster nicks are GXNICK tokens (seven-bit), so the ascii round
						// trip of the row text is lossless here. Mismatch means the roster moved under
						// the click: redraw and refuse, and the next click acts on what it sees.
						Bool present = FALSE;
						const char *now = relayRosterNickForSlot(who.slot, &present);
						char expected[64];
						if (now[0] != '\0')
							strlcpy(expected, now, sizeof(expected));
						else
							snprintf(expected, sizeof(expected), "P%u", who.slot);
						if (!present || strcmp(who.nick, expected) != 0)
						{
							PopulateLobbyPlayerListbox();
							break;
						}
						peer = who.slot;
					}

					GadgetListBoxSetSelected(rControl, rc->pos);
					Bool byName = FALSE;
					const char *layoutName = "Menus/RCNonBuddiesMenu.wnd";
					if (peer != 0 && relayRequestLive((Int)peer))
						layoutName = "Menus/RCBuddyRequestMenu.wnd";
					else if (peer != 0 && relaySlotIsFriend(peer, &byName) && !byName)
						// A name-only match stays on the stranger menu: its Add offers the
						// exchange that upgrades them to id-confirmed, and no id-keyed entry can
						// fire off a name claim - the taxonomy above, applied to a menu.
						layoutName = "Menus/RCBuddiesMenu.wnd";

					if (peer == 0)
					{
						UnicodeString wideNick, why;
						wideNick.translate(AsciiString(who.nick));
						why.format((who.handle[0] != '\0' && !GXPlayerIdentity::hasVerifiedIdentity())
							? TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayRowSignIn", L"Sign in to reach %ls: /login.")
							: TheGameText->FETCH_OR_SUBSTITUTE("GUI:RelayRowUnreachable",
							L"%ls cannot be reached from here right now. Try again when they are back in the lobby."), wideNick.str());
						relaySocialSay(why, GameSpyColor[GSCOLOR_MOTD]);
					}

					// Snapshot the RAW roster nick - possibly empty; the P<n> spelling is
					// presentation, not identity.
					GXBuddyOpenRosterRCMenu(layoutName, (Int)peer,
						AsciiString(peer != 0 ? relayRosterNickForSlot(peer) : who.nick),
						rc->mouseX, rc->mouseY, peer != 0 && relayPeerBlocked(peer));
					break;
				}

				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();

				if( controlID == listboxLobbyPlayersID )
				{
					RightClickStruct *rc = (RightClickStruct *)mData2;
					WindowLayout *rcLayout = nullptr;
					GameWindow *rcMenu;
					if(rc->pos < 0)
					{
						GadgetListBoxSetSelected(control, -1);
						break;
					}

					GPProfile profileID = 0;
					AsciiString aName;
					aName.translate(GadgetListBoxGetText(control, rc->pos, COLUMN_PLAYERNAME));
					PlayerInfoMap::iterator it = TheGameSpyInfo->getPlayerInfoMap()->find(aName);
					if (it != TheGameSpyInfo->getPlayerInfoMap()->end())
						profileID = it->second.m_profileID;

					Bool isBuddy = FALSE;
					if (profileID <= 0)
						rcLayout = TheWindowManager->winCreateLayout("Menus/RCNoProfileMenu.wnd");
					else
					{
						if (profileID == TheGameSpyInfo->getLocalProfileID())
						{
							rcLayout = TheWindowManager->winCreateLayout("Menus/RCLocalPlayerMenu.wnd");
						}
						else if(TheGameSpyInfo->isBuddy(profileID))
						{
							rcLayout = TheWindowManager->winCreateLayout("Menus/RCBuddiesMenu.wnd");
							isBuddy = TRUE;
						}
						else
							rcLayout = TheWindowManager->winCreateLayout("Menus/RCNonBuddiesMenu.wnd");
					}
					if(!rcLayout)
						break;

					GadgetListBoxSetSelected(control, rc->pos);

					rcMenu = rcLayout->getFirstWindow();
					rcMenu->winGetLayout()->runInit();
					rcMenu->winBringToTop();
					rcMenu->winHide(FALSE);
					setUnignoreText( rcLayout, aName, profileID);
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
					rcData->m_nick = aName;
					rcData->m_itemType = (isBuddy)?ITEM_BUDDY:ITEM_NONBUDDY;
					rcMenu->winSetUserData((void *)rcData);
					TheWindowManager->winSetLoneWindow(rcMenu);
				}
				else if( controlID == GetGameListBoxID() )
				{
					RightClickStruct *rc = (RightClickStruct *)mData2;
					WindowLayout *rcLayout = nullptr;
					GameWindow *rcMenu;
					if(rc->pos < 0)
					{
						GadgetListBoxSetSelected(control, -1);
						break;
					}

					// GeneralsX: 64-bit safe pointer cast
					Int selectedID = static_cast<Int>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(control, rc->pos)));
					if (selectedID > 0)
					{
						StagingRoomMap *srm = TheGameSpyInfo->getStagingRoomList();
						StagingRoomMap::iterator srmIt = srm->find(selectedID);
						if (srmIt != srm->end())
						{
							GameSpyStagingRoom *theRoom = srmIt->second;
							if (!theRoom)
								break;
							const LadderInfo *linfo = TheLadderList->findLadder(theRoom->getLadderIP(), theRoom->getLadderPort());
							if (linfo)
							{
								rcLayout = TheWindowManager->winCreateLayout("Menus/RCGameDetailsMenu.wnd");
								if (!rcLayout)
									break;

								GadgetListBoxSetSelected(control, rc->pos);

								rcMenu = rcLayout->getFirstWindow();
								rcMenu->winGetLayout()->runInit();
								rcMenu->winBringToTop();
								rcMenu->winHide(FALSE);
								rcMenu->winSetPosition(rc->mouseX, rc->mouseY);

								rcMenu->winSetUserData((void *)selectedID);
								TheWindowManager->winSetLoneWindow(rcMenu);
							}
						}
					}
				}
				break;
			}

//		//---------------------------------------------------------------------------------------------
//		case GSM_SLIDER_TRACK:
//		{
//				if (buttonPushed)
//					break;
//
//			GameWindow *control = (GameWindow *)mData1;
//			Int val = (Int)mData2;
//			Int controlID = control->winGetWindowId();
//			if (controlID == sliderChatAdjustID)
//			{
//				doSliderTrack(control, val);
//			}
//			break;
//		}

		//---------------------------------------------------------------------------------------------
		case GEM_EDIT_DONE:
			{
				if (buttonPushed)
					break;

				// read the user's input and clear the entry box
				UnicodeString txtInput;
				txtInput.set(GadgetTextEntryGetText( textEntryChat ));
				GadgetTextEntrySetText(textEntryChat, UnicodeString::TheEmptyString);
				txtInput.trim();
				if (txtInput.isEmpty())
					break;

				// GeneralsX: Relay lobby chat - see relaySubmitChat().
				// Deliberately NOT routed through TheGameSpyInfo->sendChat: that writes to the
				// peerchat message queue, which does not exist on a relay, and its slash commands
				// query the GameSpy QR2 hosting state.
				if (s_relayLobby)
				{
					GadgetTextEntrySetText(textEntryChat, txtInput);	// relaySubmitChat re-reads it
					relaySubmitChat();
					break;
				}

				// Send the message. The GameSpy slash interceptor that used to gate this is
				// deleted - see the note where it lived - so the unreachable GameSpy path just
				// sends, as retail did before the slash commands existed.
				//
				// GeneralsX: Rate limited like every other chat box.
				// No notice on this one: it is the legacy GameSpy path, which this build cannot
				// reach, and inventing a sink for a dead screen is not worth the code.
				{
					unsigned int gxChatWait = 0;
					if (!ChatRate::consumeShared(timeGetTime(), &gxChatWait))
					{
						GadgetTextEntrySetText(textEntryChat, txtInput);
						break;
					}
				}
				TheGameSpyInfo->sendChat( txtInput, false, listboxLobbyPlayers );
				break;
			}

		//---------------------------------------------------------------------------------------------
		default:
			return MSG_IGNORED;

	}

	return MSG_HANDLED;
}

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
// FILE: LANAPIHandlers.cpp
// Author: Matthew D. Campbell, October 2001
// Description: LAN callback handlers
///////////////////////////////////////////////////////////////////////////////////////

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine
#include "Common/GXProRules.h"	// GeneralsX: Pro Rules (the start stamp)

#include "Common/crc.h"
#include "Common/GameState.h"
#include "Common/Registry.h"
#include "Common/GlobalData.h"
#include "Common/QuotedPrintable.h"
#include "Common/UserPreferences.h"
#include "GameNetwork/LANAPI.h"
#include "Common/GXHostCheats.h"	// GeneralsX: host cheats - the start's key must be the lobby's
#include "Common/Diagnostic/SimulationId.h"
#include "GameNetwork/LANAPICallbacks.h"
#include "GameClient/MapUtil.h"
// GeneralsX: TheGameText, for the host-camera lobby notice below.
// FETCH_OR_SUBSTITUTE, so the line ships as CODE ONLY - a new .csf would mean a new .big and a
// new .big moves assetID, which turns a one-line chat message into a data rollout.
#include "GameClient/GameText.h"
// GeneralsX: Host-authoritative camera height limits. This header
// resolves to GameClient/GXHostCamera.h when feat/hostcam-apply is present and to a set of
// inert no-ops when it is not, so the wire half builds and links on its own. See GXHostCamSeam.h.
#include "GameNetwork/GXHostCamSeam.h"

// GeneralsX: WideCharWindows conversion helpers (fighter19 pattern)
// These functions handle conversion between WideChar (wchar_t) and WideCharWindows (uint16_t)
// Required because wchar_t size varies (2 bytes Windows, 4 bytes Linux) but network protocol needs fixed size

void CopyWcharToWindowsWideChar( WideCharWindows *dest, const WideChar *src, UnsignedInt len )
{
	// GeneralsX: The copy stops at the source terminator instead of running exactly `len` iterations.
	// Every caller passes ARRAY_SIZE(dest)-1, i.e. the *destination* capacity, so a
	// short source would be over-read by up to len-1 elements: UnicodeString::str() hands back a pointer
	// to the single static &TheNullChr when the string is empty, and one caller passes a bare L""
	// literal, so the 100-element chat field would read ~400 bytes off the end of a 4-byte object. The low
	// 16 bits of each stray word would then go out on a UDP broadcast to the whole subnet. The remainder of the
	// field is zeroed so no residue is put on the wire either. This writes dest[0..len], so it stays in
	// bounds at every call site.
	UnsignedInt i = 0;
	while (i < len && src[i] != 0)
	{
		dest[i] = src[i];
		++i;
	}
	while (i <= len)
	{
		dest[i] = 0;
		++i;
	}
}

// GeneralsX: WindowsWideCharToWchar and the field-size-deduced
// GetWindowsWideCharFieldAsWchar live in LANAPI.h, so the SAFE reader is the exported one.
// There is no unbounded pointer form.

void LANAPI::handleRequestLocations( LANMessage *msg, UnsignedInt senderIP )
{
	if (m_inLobby)
	{
		LANMessage reply;
		fillInLANMessage( &reply );
		reply.messageType = LANMessage::MSG_LOBBY_ANNOUNCE;

		sendMessage(&reply);
		m_lastResendTime = timeGetTime();
	}
	else
	{
		// In game - are we a game host?
		if (m_currentGame)
		{
			if (m_currentGame->getIP(0) == m_localIP)
			{
				// TheSuperHackers @bugfix bobtista 23/08/2026 Bail on an empty options string rather
				// than announce a payload no receiver can parse.
				AsciiString gameOpts = GenerateGameOptionsString();
				if (!gameOpts.isEmpty())
				{
					LANMessage reply;
					fillInLANMessage( &reply );
					reply.messageType = LANMessage::MSG_GAME_ANNOUNCE;
					strlcpy(reply.GameInfo.options, gameOpts.str(), ARRAY_SIZE(reply.GameInfo.options));
					// GeneralsX: Use CopyWcharToWindowsWideChar (fighter19 pattern)
					CopyWcharToWindowsWideChar(reply.GameInfo.gameName, m_currentGame->getName().str(), ARRAY_SIZE(reply.GameInfo.gameName) - 1);
					reply.GameInfo.inProgress = m_currentGame->isGameInProgress();
					reply.GameInfo.isDirectConnect = m_currentGame->getIsDirectConnect();

					sendMessage(&reply);
				}
			}
			else
			{
				// We're a joiner
			}
		}
	}
	// Add the player to the lobby player list
	LANPlayer *player = LookupPlayer(senderIP);
	if (!player)
	{
		player = NEW LANPlayer;
		player->setIP(senderIP);
	}
	else
	{
		removePlayer(player);
	}
	// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
	player->setName(UnicodeString(GetWindowsWideCharFieldAsWchar(msg->name)));
	player->setHost(msg->hostName);
	player->setLogin(msg->userName);
	player->setLastHeard(timeGetTime());

	addPlayer(player);

	OnNameChange(player->getIP(), player->getName());
}

void LANAPI::handleGameAnnounce( LANMessage *msg, UnsignedInt senderIP )
{
	if (senderIP == m_localIP)
	{
		return; // Don't try to update own info
	}
	else if (m_currentGame && m_currentGame->isGameInProgress())
	{
		return; // Don't care about games if we're playing
	}
	else if (senderIP == m_directConnectRemoteIP)
	{

		if (m_currentGame == nullptr)
		{
			// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
			LANGameInfo *game = LookupGame(UnicodeString(GetWindowsWideCharFieldAsWchar(msg->GameInfo.gameName)));
			if (!game)
			{
				game = NEW LANGameInfo;
				// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
				game->setName(UnicodeString(GetWindowsWideCharFieldAsWchar(msg->GameInfo.gameName)));
				addGame(game);
			}
			Bool success = ParseGameOptionsString(game,AsciiString(msg->GameInfo.options));
			// GeneralsX: Flags only from a parsed announce (as the other branch). The address we
			// dialled is otherwise trusted for its game as before - through NAT its slot 0 is a private address.
			if (success)
			{
				game->setGameInProgress(msg->GameInfo.inProgress);
				game->setIsDirectConnect(msg->GameInfo.isDirectConnect);
				game->setLastHeard(timeGetTime());
			}
			if (!success)
			{
				// remove from list
				removeGame(game);
				delete game;
				return;
			}
			// GeneralsX: Only the FIRST announce advances the handshake.
			// m_currentGame stays null until the accept arrives, so this branch is re-entered by
			// every further announce from the host - including its periodic 10 s re-announce and
			// the replies to the reasserted game-info request above. Each would call
			// RequestGameJoin again, whose ACT_JOIN guard answers OnGameJoin(RET_BUSY) - aborting
			// a join that was proceeding normally. Bookkeeping above still runs; the join is
			// kicked off exactly once.
			if (m_pendingAction == ACT_JOINDIRECTCONNECT)
				RequestGameJoin(game, m_directConnectRemoteIP);
		}
	}
	else
	{
		// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
		LANGameInfo *game = LookupGame(UnicodeString(GetWindowsWideCharFieldAsWchar(msg->GameInfo.gameName)));
		// An announce speaks only for its sender own game. The lookup is by name and the game we are in is in m_games,
		// so the game we are in or joining answers only to its slot-0 address (handleGameStart, OnGameOptions require
		// getIP(0) == senderIP). Any other row is taken only if self-consistent: slot 0 is the sender, or it says in
		// progress and the sender plays in it. Checked on a scratch copy, so a refused announce changes nothing.
		const Bool joiningThis = (game != nullptr) && (m_pendingAction == ACT_JOIN)
			&& (game->getIP(0) == m_lastJoinRequest.GameToJoin.gameIP);
		Bool accepted;
		if ((game != nullptr) && ((game == m_currentGame) || joiningThis))
		{
			accepted = (game->getIP(0) == senderIP);
		}
		else
		{
			LANGameInfo probe;
			accepted = ParseGameOptionsString(&probe, AsciiString(msg->GameInfo.options));
			if (accepted && (probe.getIP(0) != senderIP))
			{
				accepted = FALSE;
				for (Int i = 1; msg->GameInfo.inProgress && (i < MAX_SLOTS); ++i)
				{
					if (probe.getIP(i) == senderIP)
					{
						accepted = TRUE;
						break;
					}
				}
			}
		}
		if (!accepted)
		{
			static Int s_refusals = 0;	// Trade-off: capped so a flood cannot become a flood of fflush
			if (s_refusals < 32)
			{
				++s_refusals;
				fprintf(stderr, "[LAN] game announce from %d.%d.%d.%d ignored: it does not speak for that game\n",
					PRINTF_IP_AS_4_INTS(senderIP));
				fflush(stderr);
			}
			return;
		}
		if (!game)
		{
			game = NEW LANGameInfo;
			// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
			game->setName(UnicodeString(GetWindowsWideCharFieldAsWchar(msg->GameInfo.gameName)));
			addGame(game);
		}
		Bool success = ParseGameOptionsString(game,AsciiString(msg->GameInfo.options));
		// GeneralsX: Only a parsed announce updates the flags: the game we are in is kept on
		// a failed parse, and must not become "in progress" (which stops every later announce, option and start)
		// on the word of an announce whose options were refused.
		if (success)
		{
			game->setGameInProgress(msg->GameInfo.inProgress);
			game->setIsDirectConnect(msg->GameInfo.isDirectConnect);
			game->setLastHeard(timeGetTime());
		}
		else if (game != m_currentGame)
		{
			// remove from list
			removeGame(game);
			delete game;
			game = nullptr;
		}

		OnGameList( m_games );
	//	if (game == m_currentGame && !m_inLobby)
	//		OnSlotList(RET_OK, game);
	}
}

void LANAPI::handleLobbyAnnounce( LANMessage *msg, UnsignedInt senderIP )
{
	LANPlayer *player = LookupPlayer(senderIP);
	if (!player)
	{
		player = NEW LANPlayer;
		player->setIP(senderIP);
	}
	else
	{
		removePlayer(player);
	}
	// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
	player->setName(UnicodeString(GetWindowsWideCharFieldAsWchar(msg->name)));
	player->setHost(msg->hostName);
	player->setLogin(msg->userName);
	player->setLastHeard(timeGetTime());

	addPlayer(player);

	OnNameChange(player->getIP(), player->getName());
}

void LANAPI::handleRequestGameInfo( LANMessage *msg, UnsignedInt senderIP )
{
	// In game - are we a game host?
	if (m_currentGame)
	{
		if (m_currentGame->getIP(0) == m_localIP || (m_currentGame->isGameInProgress() && TheNetwork && TheNetwork->isPacketRouter())) // if we're in game we should reply if we're the packet router
		{
			// TheSuperHackers @bugfix bobtista 23/08/2026 Bail on an empty options string rather than
			// answer a directed request with a payload the asker cannot parse.
			AsciiString gameOpts = GameInfoToAsciiString(m_currentGame);
			if (gameOpts.isEmpty())
			{
				return;
			}

			LANMessage reply;
			fillInLANMessage( &reply );
			reply.messageType = LANMessage::MSG_GAME_ANNOUNCE;

			strlcpy(reply.GameInfo.options,gameOpts.str(), ARRAY_SIZE(reply.GameInfo.options));
			// GeneralsX: Use CopyWcharToWindowsWideChar (fighter19 pattern)
			CopyWcharToWindowsWideChar(reply.GameInfo.gameName, m_currentGame->getName().str(), ARRAY_SIZE(reply.GameInfo.gameName) - 1);
			reply.GameInfo.inProgress = m_currentGame->isGameInProgress();
			reply.GameInfo.isDirectConnect = m_currentGame->getIsDirectConnect();

			sendMessage(&reply, senderIP);
		}
	}
}

static Bool IsInvalidCharForPlayerName(const WideChar c)
{
	return c < L' ' // C0 control chars
		|| c == L',' || c == L':' || c == L';' // chars used for strtok in ParseAsciiStringToGameInfo
		|| (c >= L'\x007f' && c <= L'\x009f') // DEL + C1 control chars
		|| c == L'\x2028' || c == L'\x2029' // line and paragraph separators
		|| (c >= L'\xdc00' && c <= L'\xdfff') // low surrogate, for chars beyond the Unicode Basic Multilingual Plane
		|| (c >= L'\xd800' && c <= L'\xdbff'); // high surrogate, for chars beyond the BMP
}

static Bool IsSpaceCharacter(const WideChar c)
{
	return c == L' ' // space
		|| c == L'\xA0' // no-break space
		|| c == L'\x1680' // ogham space mark
		|| (c >= L'\x2000' && c <= L'\x200A') // en/em spaces, figure, punctuation, thin, hair
		|| c == L'\x202F' // narrow no-break space
		|| c == L'\x205F' // medium mathematical space
		|| c == L'\x3000'; // ideographic space
}

static Bool ContainsInvalidChars(const WideChar* playerName)
{
	DEBUG_ASSERTCRASH(playerName != nullptr, ("playerName is null"));
	while (*playerName)
	{
		if (IsInvalidCharForPlayerName(*playerName++))
			return true;
	}

	return false;
}

static Bool ContainsAnyReadableChars(const WideChar* playerName)
{
	DEBUG_ASSERTCRASH(playerName != nullptr, ("playerName is null"));
	while (*playerName)
	{
		if (!IsSpaceCharacter(*playerName++))
			return true;
	}

	return false;
}

// Tier2 SimID warnings, worded in one place so the host (inline from handleRequestJoin) and the joiner (deferred,
// see LANAPI::flushPendingSimWarnings) say the same thing. Warnings, not denials. Once per
// lobby: every caller passes the same LANAPI member as said; nullptr is for the self-test. PLATFORM keeps firing:
// WIDECHAR command arguments go on the lockstep wire at sizeof(wchar_t), 4 bytes on Apple and Linux, 2 on Windows.
static void PostSimWarningsToChat( LANAPI *lan, UnsignedInt warn, UnsignedInt *said, UnsignedInt localIP )
{
	warn = GXSimWarnUnsaidFlags( warn, said );

	if (warn & SIMID_WARN_ASSET)
		lan->OnChat(UnicodeString::TheEmptyString, localIP,
			UnicodeString(L"Note: not every machine here has the same game archives loaded (mods?). That normally plays fine - if this game desyncs, it is the first thing to check."),
			LANAPIInterface::LANCHAT_SYSTEM);
	if (warn & SIMID_WARN_PARSE)
		lan->OnChat(UnicodeString::TheEmptyString, localIP,
			UnicodeString(L"Warning: the other machine parses INI decimal numbers differently. If the game desyncs, this is the likely cause."),
			LANAPIInterface::LANCHAT_SYSTEM);
	if (warn & SIMID_WARN_PLATFORM)
		lan->OnChat(UnicodeString::TheEmptyString, localIP,
			UnicodeString(L"Note: another machine here uses a different system math library. That is expected in a mixed-platform game and has not caused a known desync - worth mentioning only if this game does desync."),
			LANAPIInterface::LANCHAT_SYSTEM);
	// Release-visible on purpose: a degraded detector must never be mistaken for a passing check.
	if (warn & SIMID_WARN_SOURCE_UNKNOWN)
		lan->OnChat(UnicodeString::TheEmptyString, localIP,
			UnicodeString(L"Warning: one of these builds has no git information, so its source code could not be compared."),
			LANAPIInterface::LANCHAT_SYSTEM);
}

// Single place the host-camera notice is worded: GXHostCamDiffFlags decides, this renders, and the host and joiner
// sentences sit together so they cannot drift. TO_JOINER says the camera changes and to what; TO_HOST names whose
// changes and by how much. The host own camera never moves. Both pairs are always shown, as whole world units
// (matching GXHOSTCAM_NOTICE_EPSILON), so a difference invisible at that precision does not fire the notice.
enum GXHostCamNoticeRole
{
	GXHOSTCAM_NOTICE_TO_JOINER,	///< printed where the overridden pair is the reader's own
	GXHOSTCAM_NOTICE_TO_HOST,	///< printed where the authoritative pair is the reader's own
};

static Int GXHostCamRound( Real v )
{
	// Camera heights are positive by construction (the seam's floors are 50 and 100), so a plain
	// half-up round is enough and does not need the negative case.
	return (Int)(v + 0.5f);
}

/// `authoritative*` is the pair that will govern the match; `overridden*` is the pair belonging to
/// the machine whose own settings lose. `subjectName` names the owner of the overridden pair and is
/// used only by the host-side sentence - the joiner already knows the answer is "you".
static void PostHostCameraNoticeToChat( LANAPI *lan, GXHostCamNoticeRole role, UnsignedInt diffFlags,
	const WideChar *subjectName,
	Real authoritativeMin, Real authoritativeMax,
	Real overriddenMin, Real overriddenMax, UnsignedInt localIP )
{
	if (diffFlags == 0)
		return;		// nothing differs; a notice that always fires is not a notice

	UnicodeString msg;

	if (role == GXHOSTCAM_NOTICE_TO_HOST)
	{
		// A missing name cannot happen on the live path (handleRequestJoin has already refused a
		// blank or unreadable name by here) but a nameless sentence is still better than a crash.
		const WideChar *who = (subjectName != nullptr && subjectName[0] != 0)
			? subjectName : L"A player";

		msg = TheGameText->FETCH_OR_SUBSTITUTE_FORMAT("LAN:CameraMismatchHost",
			L"%ls prefers camera limits of %d to %d. Yours, %d to %d, govern this game, so their view will match yours.",
			who,
			GXHostCamRound(overriddenMin), GXHostCamRound(overriddenMax),
			GXHostCamRound(authoritativeMin), GXHostCamRound(authoritativeMax));
	}
	else
	{
		msg = TheGameText->FETCH_OR_SUBSTITUTE_FORMAT("LAN:CameraMismatch",
			L"The host's camera limits apply to everyone in this game: %d to %d, instead of your %d to %d.",
			GXHostCamRound(authoritativeMin), GXHostCamRound(authoritativeMax),
			GXHostCamRound(overriddenMin), GXHostCamRound(overriddenMax));
	}

	lan->OnChat(UnicodeString::TheEmptyString, localIP, msg, LANAPIInterface::LANCHAT_SYSTEM);
}

// GeneralsX: The digest LobbySeatProof keeps: every byte of the request from its start through GameToJoin - the type,
// the names in the header and the whole join body (join-hardening r2). A join request goes out at the fixed legacy
// wire size, which covers GameToJoin (see LANMessageWireSize), and the sender zeroes the message first, so a lost
// accept's re-send hashes the same and any changed field does not.
static void gxJoinRequestDigest( const LANMessage *msg, UnsignedByte *out )
{
	const UnsignedByte *start = (const UnsignedByte *)msg;
	const UnsignedInt len = (UnsignedInt)(((const UnsignedByte *)&msg->GameToJoin - start) + sizeof(msg->GameToJoin));
	UnsignedByte full[32];
	LobbyPasswordSha256( start, len, full );
	memcpy(out, full, LOBBYPW_DIGEST_BYTES);
}

// GeneralsX: What every MSG_JOIN_DENY appends past the retail fields, in ONE place for both deny paths (the gates' reply and
// the kick hold's): the host's build kind, and the request it refuses (JOINREPLY_WIRE_TAG) - its join attempt, so a delayed
// deny cannot end a later join, and its kind, so the joiner knows when its admin claim was the knock judged (jfs plan
// r1). Call it only once messageType is final: accept and deny put their appended fields at different offsets.
static void gxStampJoinDeny( LANMessage &reply, const LANMessage *request )
{
	reply.GameNotJoined.buildTag    = BUILDKIND_WIRE_TAG;
	reply.GameNotJoined.buildFlags  = gxLocalBuildKind();
	reply.GameNotJoined.replyTag    = JOINREPLY_WIRE_TAG;
	reply.GameNotJoined.joinAttempt = request->GameToJoin.joinAttempt;
	reply.GameNotJoined.answersTag  = request->GameToJoin.pwTag;
	reply.GameNotJoined.answersSeq  = request->GameToJoin.claimSeq;
}

// GeneralsX: What every MSG_JOIN_ACCEPT appends past the retail fields - the build kind, our newest start nonce and our
// camera limits - in ONE place for both accept paths (handleRequestJoin and reacceptSeat). The re-sent accept used to
// carry only the build kind, so a guest reclaiming its seat (a lost accept, a crash-rejoin inside the reap window) seeded
// no start-nonce history and a delayed older start could launch it on that start's stamps.
// Call it only once messageType is final: accept and deny put their appended fields at different offsets.
// `joinAttempt`: the request's own id, echoed so the joiner can tell this accept from one to an earlier attempt.
void LANAPI::gxStampJoinAccept( LANMessage &reply, UnsignedInt joinAttempt )
{
	reply.GameJoined.buildTag   = BUILDKIND_WIRE_TAG;
	reply.GameJoined.buildFlags = gxLocalBuildKind();
	// Our newest start nonce: the joiner treats every start up to it as stale (LANAPI.h GameJoined).
	reply.GameJoined.startNonceTag = STARTNONCE_WIRE_TAG;
	reply.GameJoined.startNonce = m_startNonceCounter;
	reply.GameJoined.joinAttempt = joinAttempt;
	reply.GameJoined.roomId = m_roomId;

	// GeneralsX: Our camera height limits ride the accept. The DENY path deliberately carries nothing - a peer that was
	// refused has no use for our camera settings, and every byte of a deny is read by code that predates this.
	//
	// The explicit clear is not redundant with the memset of the message. It is the statement that matters: an
	// unstamped field means 'we are not telling you', and the only way to say that is to make sure the tag is not
	// there. GAME_START, whose message is NOT memset, depends on exactly this discipline.
	GXHostCamera::Limits mine;
	if (GXHostCamera::getLocalLimits(&mine))
		GXHostCamWireWrite(reply.GameJoined.cam, mine.minHeight, mine.maxHeight);
	else
		GXHostCamWireClear(reply.GameJoined.cam);
}

// GeneralsX: Re-send the accept for a seat this address already holds - our lost accept, or the seat given back after
// the gates (handleRequestJoin). No setSlot, OnPlayerJoin or warning re-post; the accept's appended fields as in the
// first accept (gxStampJoinAccept).
void LANAPI::reacceptSeat( Int seated, UnsignedInt senderIP, UnsignedInt joinAttempt )
{
	LANGameSlot *seatedSlot = m_currentGame->getLANSlot(seated);
	// Clear the slot's accept. For a true retransmission this is a no-op - the peer has not seen our accept, so it cannot
	// have readied up. For a crash-and-rejoin inside the 80 s reap window it is the fix: the old session's accept must not
	// let the host start a match the returning player never re-consented to. Team, colour and start position
	// deliberately survive - a quick reconnect keeping its seat is a feature; a stale consent is not. The options
	// rebroadcast below propagates it.
	seatedSlot->unAccept();
	m_seatSetupIP[seated] = 0;	// GeneralsX lobby-start-0981f: nor its setup confirmation (lobby-start)

	LANMessage reply;
	memset(&reply, 0, sizeof(reply));
	fillInLANMessage( &reply );
	reply.messageType = LANMessage::MSG_JOIN_ACCEPT;
	CopyWcharToWindowsWideChar(reply.GameJoined.gameName, m_currentGame->getName().str(), ARRAY_SIZE(reply.GameJoined.gameName) - 1);
	reply.GameJoined.slotPosition = seated;
	reply.GameJoined.gameIP = m_localIP;
	reply.GameJoined.playerIP = senderIP;
	SimulationId::get().toWire( reply.GameJoined.sim );
	gxStampJoinAccept( reply, joinAttempt );

	fprintf(stderr, "[LAN] duplicate join request from %d.%d.%d.%d - re-sending accept for slot %d\n",
		PRINTF_IP_AS_4_INTS(senderIP), seated);
	fflush(stderr);

	sendMessage(&reply, senderIP);
	RequestGameOptions(GenerateGameOptionsString(), true);
}

// GeneralsX: Host: a seat ends, however it comes: its holder's address keeps no challenge, so a delayed answer cannot seat
// it again. `kicked`: the host took the seat away, and the address is not heard for LOBBYPW_KICK_HOLD_MS, so
// a join still pending at the kick cannot take it back on a fresh challenge (lead jh-2, jh-3 r1, r2).
void LANAPI::endHostSeat( Int slot, Bool kicked )
{
	m_hostSeatProof[slot].clear();		// an open seat keeps nothing of its last holder
	m_hostSeatByAdmin[slot] = FALSE;
	m_hostSeatObserverOnly[slot] = FALSE;
	if (kicked && m_hostSeat[slot].ip != 0)
		m_hostKickHolds.hold( m_hostSeat[slot].ip, timeGetTime() );
	m_hostSeat[slot].end( m_hostPwChallenges );
}

// GeneralsX: Host: every seat its holder no longer holds ends as a kick. The lobby UI's player box opens or reassigns a slot
// directly (LanGameOptionsMenu), and nothing else need say so: this reads the slots as they stand. Run before a request is
// judged and before a leave is, so a kicked player's late answer finds no challenge, and a kick is never read as a leave
// (lead jh-2).
void LANAPI::endRemovedHostSeats()
{
	if (m_inLobby || m_currentGame == nullptr || m_currentGame->getIP(0) != m_localIP)
		return;
	for (Int s = 0; s < MAX_SLOTS; ++s)
		if (m_hostSeat[s].ended( m_currentGame->getLANSlot(s)->isHuman(), m_currentGame->getIP(s) ))
			endHostSeat( s, TRUE );
}

void LANAPI::handleRequestJoin( LANMessage *msg, UnsignedInt senderIP, Bool viaRelay )
{
	if (msg->GameToJoin.gameIP != m_localIP)
	{
		return; // Not us.  Ignore it.
	}
	endRemovedHostSeats();
	// GeneralsX: Once our match has started every join is refused with RET_GAME_STARTED below, a held address's too: neither
	// hold applies, so the joiner is told the game began instead of timing out, and no held datagram logs on the match loop
	// The holds exist to keep a seat from being taken, and a started match gives none.
	// GeneralsX: ...and so has a start under way: the countdown closed every open slot (gxBeginCountdown), so a joiner
	// was told "full" about a game that was starting. A cancel resets the timer (ResetGameStartTimer) and reopens the slots.
	const Bool gameStarted = !m_inLobby && m_currentGame && m_currentGame->getIP(0) == m_localIP
		&& (m_currentGame->isGameInProgress() || m_gameStartTime != 0);
	// GeneralsX: An address the host just took out of a seat is not answered while the kick's hold lasts: a join of its
	// still pending at the kick (its accept lost) would otherwise be offered a fresh challenge and take a seat again. Each
	// request it sends restarts the hold, so a join kept alive by delayed offers ends in its own timeout, however late they
	// come; the address is heard again once it has been quiet for LOBBYPW_KICK_HOLD_MS. Logged at most once per
	// LOBBYPW_LOG_MS, with the count since the last line.
	if (!gameStarted && m_hostKickHolds.holds( senderIP, timeGetTime() ))
	{
		m_hostKickHolds.hold( senderIP, timeGetTime() );
		UnsignedInt unanswered = 0;
		if (m_hostKickHolds.log.due( timeGetTime(), unanswered ))
		{
			fprintf(stderr, "[LAN] join from %d.%d.%d.%d not answered: the host took it out of a seat moments ago (%u unanswered since the last such line)\n",
				PRINTF_IP_AS_4_INTS(senderIP), unanswered);
			fflush(stderr);
		}
		// GeneralsX: Not judged, and told so: RET_KICKED ends its join with the reason instead of a timeout. No
		// challenge, so nothing it can answer, and no options broadcast; one datagram per request, as every deny.
		LANMessage kicked;
		memset(&kicked, 0, sizeof(kicked));
		fillInLANMessage( &kicked );
		kicked.messageType = LANMessage::MSG_JOIN_DENY;
		kicked.GameNotJoined.reason = LANAPIInterface::RET_KICKED;
		kicked.GameNotJoined.gameIP = m_localIP;
		kicked.GameNotJoined.playerIP = senderIP;
		gxStampJoinDeny( kicked, msg );
		sendMessage(&kicked, senderIP);
		return;
	}
	LANMessage reply;
	// GeneralsX: `reply` carries every deny AND the accept in this
	// function, and only the RET_GAME_FULL branch fills GameNotJoined.gameName. The
	// RET_GAME_STARTED branch, both RET_DUPLICATE_NAME branches and the RET_GAME_GONE branch
	// all shipped ~34 bytes of uninitialised stack that handleJoinDeny then feeds straight into
	// LookupGame(). Zeroing here is a prerequisite for the appended sim field being trustworthy
	// and independently fixes an existing stack leak onto the LAN broadcast.
	memset(&reply, 0, sizeof(reply));
	fillInLANMessage( &reply );
	Bool adminBypass = FALSE;		// admitted without the password on the relay's word; the room is told below
	Int overflowSeat = -1;			// GeneralsX: the admin overflow seat this request is given (LobbyFullGate); the room is told below
	// GeneralsX: What the knock carries: a password answer, a claim to be checked as an admin (no answer), or neither.
	// An answer to a challenge we no longer hold (consumed, expired, replaced, or another address's) cannot be checked, so
	// it proves nothing either way: it is treated as no answer - NEEDS_PASSWORD and a fresh challenge, answered
	// automatically - and only a wrong answer to a live challenge is the terminal BAD_PASSWORD (join-hardening r4).
	// One clock reading for both looks at the challenge, so it cannot expire between them.
	const UnsignedInt pwNow = timeGetTime();
	const Bool pwOffered = (msg->GameToJoin.pwTag == LOBBYPW_WIRE_TAG)
		&& m_hostPwChallenges.find( msg->GameToJoin.pwChallenge, senderIP, pwNow ) >= 0;
	// A claim carries no answer: one with password fields filled is malformed and spends nothing (join-hardening r2).
	static const UnsignedByte s_noAnswer[LOBBYPW_DIGEST_BYTES] = { 0 };
	const Bool claimsAdmin = (msg->GameToJoin.pwTag == LOBBYPW_ADMIN_TAG)
		&& msg->GameToJoin.pwChallenge == 0 && LobbyPasswordEqual(msg->GameToJoin.pwResponse, s_noAnswer);
	// GeneralsX: An address that gave LOBBYPW_WRONG_ANSWERS wrong answers has its ANSWERS go unjudged and unanswered for
	// LOBBYPW_WRONG_HOLD_MS after each further one (seat-rules review P2-1). A plain knock or an admin claim is no guess and is
	// handled as ever, so a relay-confirmed admin still gets in. Requests do not restart the hold, which would
	// cost a guesser nothing (it just waits) and keep a player who retries early held. The guesser picks how often this
	// fires, so it logs at most once per LOBBYPW_LOG_MS, with the count since the last line.
	if (!gameStarted && msg->GameToJoin.pwTag == LOBBYPW_WIRE_TAG && m_hostWrongAnswers.holds( senderIP, pwNow ))
	{
		UnsignedInt dropped = 0;
		if (m_hostWrongAnswers.log.due( pwNow, dropped ))
		{
			fprintf(stderr, "[LAN] answer from %d.%d.%d.%d not judged: it answered wrongly %d times (%u held answers since the last such line)\n",
				PRINTF_IP_AS_4_INTS(senderIP), (Int)LOBBYPW_WRONG_ANSWERS, dropped);
			fflush(stderr);
		}
		return;
	}
	// The answer is checked once (a right one consumes its challenge), and only from the address it was issued to.
	auto answered = [&]() -> Bool
	{
		return checkPasswordResponse(msg->GameToJoin.pwChallenge, msg->GameToJoin.pwResponse, senderIP, pwNow);
	};
	Bool seatedByAnswer = FALSE;	// the gate admitted a right answer: the seat keeps its request, see LobbySeatProof
	UnsignedByte reqDigest[LOBBYPW_DIGEST_BYTES];
	gxJoinRequestDigest( msg, reqDigest );
	Int reclaim = -1;				// a seat this address and name hold, given back only if the request passes every gate
	// GeneralsX: RET_GAME_FULL, from the seat search and from an overflow seat's give-back. gxStampJoinDeny names the request
	// it refuses, so a FULL to an admin claim reads as that claim's judgement (LobbyJoinTally::full).
	auto denyFull = [&]
	{
		reply.messageType = LANMessage::MSG_JOIN_DENY;
		// GeneralsX: Use CopyWcharToWindowsWideChar (fighter19 pattern)
		CopyWcharToWindowsWideChar(reply.GameNotJoined.gameName, m_currentGame->getName().str(), ARRAY_SIZE(reply.GameNotJoined.gameName) - 1);
		reply.GameNotJoined.reason = LANAPIInterface::RET_GAME_FULL;
		reply.GameNotJoined.gameIP = m_localIP;
		reply.GameNotJoined.playerIP = senderIP;
	};
	if (!m_inLobby && m_currentGame && m_currentGame->getIP(0) == m_localIP)
	{
		if (gameStarted)
		{
			reply.messageType = LANMessage::MSG_JOIN_DENY;
			reply.GameNotJoined.reason = LANAPIInterface::RET_GAME_STARTED;
			reply.GameNotJoined.gameIP = m_localIP;
			reply.GameNotJoined.playerIP = senderIP;
			DEBUG_LOG(("LANAPI::handleRequestJoin - join denied because game already started."));
		}
		else
		{
			// Idempotent re-accept: the joiner re-sends an unanswered MSG_REQUEST_JOIN once a second, so a request from
			// a peer already seated means our accept was lost. Without this branch it gets RET_DUPLICATE_NAME, or
			// RET_BAD_PASSWORD once the first accept consumed the challenge. Re-send before the SimID and password gates;
			// no setSlot, OnPlayerJoin or warning re-post. The build-kind stamp is duplicated because this branch returns early.
			for (int seated = 1; seated < MAX_SLOTS; ++seated)
			{
				LANGameSlot *seatedSlot = m_currentGame->getLANSlot(seated);
				if (seatedSlot && seatedSlot->isHuman()
					&& m_currentGame->getIP(seated) == senderIP
					&& seatedSlot->getName().compare(GetWindowsWideCharFieldAsWchar(msg->name)) == 0)
				{
					// GeneralsX: At a password game only OUR LOST ACCEPT is re-sent here: the request that won this seat with a
					// right answer, byte for byte, inside LOBBYPW_RESEND_MS (FOLLOWUP item 2). Address and name are all this
					// path matches, and after a crash the relay can hand the address to someone else behind the same public
					// IP (relay.js reclaim: same address, no secret), who can type the same name. Anything else - a holder
					// back after a crash, an admin claim, that someone - passes every gate below like a new join, and only
					// then gets this seat back (team, colour and start kept), instead of a refusal for the name it holds.
					// GeneralsX: An admin overflow seat likewise, password or not: it is given back only on the relay's word.
					if ((m_hostPwRequired || m_hostSeatObserverOnly[seated]) && !m_hostSeatProof[seated].resent( reqDigest, timeGetTime() ))
					{
						reclaim = seated;
						fprintf(stderr, "[LAN] join from %d.%d.%d.%d matches slot %d's address and name but not the request that won it - judged by the gates\n",
							PRINTF_IP_AS_4_INTS(senderIP), seated);
						fflush(stderr);
						break;
					}
					reacceptSeat( seated, senderIP, msg->GameToJoin.joinAttempt );
					return;
				}
			}

			int player;
			Bool canJoin = true;

			// Join-time build/data compatibility check, unconditional: RTS_ZEROHOUR=1 compiled the inner CRC check away
			// and the RTS_DEBUG plus m_netMinPlayers guard skipped it in release. The immutable SimulationId snapshot is
			// compared, not TheGlobalData m_iniCRC/m_exeCRC, which the RTS_DEBUG backdoor in WOLLobbyMenu can overwrite.
			// Legacy exeCRC/iniCRC are still sent for old peers. This is the first gate.
			const SimIdVerdict simVerdict = SimIdCompare( msg->GameToJoin.sim );

			// GeneralsX: Does the build KIND explain this mismatch?
			//
			// computeEngineID() puts RTS_DEBUG in engine bit 7, and engineID is tier1 - so a debug
			// peer against a release host is already refused here, as SIMID_ENGINE_DIFFERS, before
			// the build-kind gate further down can ever see it. Left alone, the person is told
			// "build mismatch, engine 00000080 vs 00000000" and has to know what bit 7 means.
			//
			// So the refusal stays exactly where it was and only its REASON changes. That keeps
			// one gate, one order and one set of side effects, and avoids the alternative of
			// moving the build-kind check above the SimID check - which would have quietly
			// changed which diagnosis every other kind of mismatch gets.
			const Bool kindKnown = (msg->GameToJoin.buildTag == BUILDKIND_WIRE_TAG);
			const Bool kindDiffers = kindKnown && (msg->GameToJoin.buildFlags != gxLocalBuildKind());

			if (simVerdict != SIMID_OK)
			{
				reply.messageType            = LANMessage::MSG_JOIN_DENY;
				reply.GameNotJoined.reason   = kindDiffers ? LANAPIInterface::RET_DEBUG_PEER
														   : LANAPIInterface::RET_CRC_MISMATCH;
				reply.GameNotJoined.gameIP   = m_localIP;
				reply.GameNotJoined.playerIP = senderIP;
				CopyWcharToWindowsWideChar(reply.GameNotJoined.gameName, m_currentGame->getName().str(),
					ARRAY_SIZE(reply.GameNotJoined.gameName) - 1);
				// Give the joiner our identity so it can name the specific field too.
				SimulationId::get().toWire( reply.GameNotJoined.sim );
				canJoin = false;

				// Release-visible, unlike the DEBUG_LOG this replaces. The host is already inside
				// LanGameOptionsMenu with the listbox live, so this reaches the screen.
				const SimulationId &me = SimulationId::get();

				// GeneralsX: The chat line below is capped at what fits
				// on screen and drops parseID/assetID/platformID entirely. Log the full field-by-field
				// comparison to stderr as well, so a refusal is diagnosable from the log alone - this
				// is the host half of the pair, the joiner half is in the JOIN_ACCEPT handler.
				{
					char peerAddr[24];
					snprintf(peerAddr, sizeof(peerAddr), "%u.%u.%u.%u",
						(senderIP >> 24) & 0xFF, (senderIP >> 16) & 0xFF, (senderIP >> 8) & 0xFF, senderIP & 0xFF);
					SimIdLogMismatch("HOST", peerAddr, simVerdict, msg->GameToJoin.sim);
				}

				UnicodeString sysMsg;
				if (kindDiffers)
				{
					// Named FIRST, because when it applies it is the whole explanation and the
					// digests below are a consequence of it rather than an independent fact.
					sysMsg.format(L"%ls could not join: they are running a different kind of build (theirs 0x%02x, yours 0x%02x). Debug, profiled and sanitizer builds do not simulate identically to a release build.",
						GetWindowsWideCharFieldAsWchar(msg->name),
						msg->GameToJoin.buildFlags, gxLocalBuildKind());
				}
				else if (simVerdict == SIMID_LOCAL_INVALID)
				{
					// Blaming the joiner here would be the wrong diagnosis - we are the broken
					// machine. RequestGameCreate refuses to host in this state, so reaching this
					// means a future caller found a way to host without going through it.
					sysMsg.format(L"%ls could not join: THIS machine did not finish loading its data and cannot host a network game. Restart the game.",
						GetWindowsWideCharFieldAsWchar(msg->name));
				}
				else if (simVerdict == SIMID_PEER_SILENT)
				{
					sysMsg.format(L"%ls could not join: their build is too old to report a build identity.",
						GetWindowsWideCharFieldAsWchar(msg->name));
				}
				else if (simVerdict == SIMID_DATA_DIFFERS)
				{
					// GeneralsX: Same engine and source, different game data. Plain words; the digests are in the
					// HOST line SimIdLogMismatch just wrote to the log.
					sysMsg.format(L"%ls could not join: their game files differ from yours (a mod, or changed files). Only players with the same files can play together.",
						GetWindowsWideCharFieldAsWchar(msg->name));
				}
				else
				{
					// GeneralsX: "build %u" was a commit count and is now
					// a unix build timestamp - see SimulationId.h. Left as a raw number rather
					// than a date: this is the HOST's diagnostic chat line, sitting beside four
					// %08X digests, and a reader comparing it against the [SIMID] stderr line
					// wants the same number they will find there.
					sysMsg.format(L"%ls could not join: build mismatch. Theirs built %u / engine %08X / source %08X / data %08X / ordinal %08X; yours built %u / %08X / %08X / %08X / %08X.",
						GetWindowsWideCharFieldAsWchar(msg->name),
						msg->GameToJoin.sim.buildTime, msg->GameToJoin.sim.engineID,
						msg->GameToJoin.sim.sourceID,  msg->GameToJoin.sim.dataID,
						msg->GameToJoin.sim.ordinalID,
						me.buildTime, me.engineID, me.sourceID, me.dataID, me.ordinalID);
				}
				OnChat(UnicodeString::TheEmptyString, m_localIP, sysMsg, LANAPIInterface::LANCHAT_SYSTEM);
			}
			// LOBBY PASSWORD GATE, enforced here in the host inbound handler: a prompt on the joining machine protects
			// nothing. Runs after the SimID check and before the name and slot scans, so a refused joiner never reaches
			// setSlot. NEEDS_PASSWORD is the honest first knock and is answered automatically; only BAD_PASSWORD
			// reaches the player as an error.
			// GeneralsX: THE ADMIN BYPASS (LobbyPassword.h): without a right answer, a joiner the relay names an admin is
			// admitted. Asked about senderIP, and only when the relay delivered the request (viaRelay), so the address is
			// the relay's attribution - never anything in the message: a copied admin request proves nothing.
			if (canJoin && m_hostPwRequired)
			{
				const LobbyPwGate pwGate = LobbyPasswordGate( pwOffered, claimsAdmin, answered,
					[&] { return relayProvesAdmin( senderIP, viaRelay ); } );
				if (pwGate == LOBBYPW_GATE_DEFER)
				{
					fprintf(stderr, "[LAN] join from %d.%d.%d.%d waits: the relay was asked under %d ms ago - judged on its next re-send\n",
						PRINTF_IP_AS_4_INTS(senderIP), (Int)LOBBYPW_ADMIN_ASK_EVERY_MS);
					fflush(stderr);
					return;
				}
				adminBypass = (pwGate == LOBBYPW_GATE_ADMIN);
				seatedByAnswer = (pwGate == LOBBYPW_GATE_OPEN);
				if (seatedByAnswer)
					m_hostWrongAnswers.right( senderIP );
				// Only a wrong answer to a live challenge issued to senderIP is BAD, so this counts only the sender's own guesses.
				const Bool nowHeld = (pwGate == LOBBYPW_GATE_BAD) && m_hostWrongAnswers.wrong( senderIP, pwNow );
				if (adminBypass)
				{
					fprintf(stderr, "[LAN] admin bypass: %d.%d.%d.%d joins without the lobby password - the relay names it an admin\n",
						PRINTF_IP_AS_4_INTS(senderIP));
					fflush(stderr);
				}
				else if (pwGate != LOBBYPW_GATE_OPEN)
				{
					reply.messageType            = LANMessage::MSG_JOIN_DENY;
					reply.GameNotJoined.reason   = (pwGate == LOBBYPW_GATE_BAD) ? LANAPIInterface::RET_BAD_PASSWORD
																			: LANAPIInterface::RET_NEEDS_PASSWORD;
					reply.GameNotJoined.gameIP   = m_localIP;
					reply.GameNotJoined.playerIP = senderIP;
					CopyWcharToWindowsWideChar(reply.GameNotJoined.gameName, m_currentGame->getName().str(),
						ARRAY_SIZE(reply.GameNotJoined.gameName) - 1);

					// Hand back the salt and a FRESH single-use challenge, so the joiner can
					// compute an answer. Sending these on a wrong-password refusal too is
					// deliberate: without it a mistyped password would leave the joiner holding a
					// consumed challenge and every retry would fail for the wrong reason.
					reply.GameNotJoined.pwTag       = LOBBYPW_WIRE_TAG;
					reply.GameNotJoined.pwSalt      = m_hostPwSalt;
					reply.GameNotJoined.pwChallenge = issuePasswordChallenge( senderIP );

					canJoin = false;

					fprintf(stderr, "[LAN] join refused from %d.%d.%d.%d: %s%s%s\n",
						PRINTF_IP_AS_4_INTS(senderIP),
						(pwGate == LOBBYPW_GATE_BAD) ? "wrong password"
							: (msg->GameToJoin.pwTag == LOBBYPW_WIRE_TAG) ? "an answer to a challenge no longer held" : "no password supplied",
						claimsAdmin ? ", and the relay names no admin there" : "",
						(reply.GameNotJoined.pwChallenge == 0) ? " (no challenge could be drawn)" : "");
					if (nowHeld)
						fprintf(stderr, "[LAN] %d.%d.%d.%d has answered wrongly %d times: not answered for %d s\n",
							PRINTF_IP_AS_4_INTS(senderIP), (Int)LOBBYPW_WRONG_ANSWERS, (Int)LOBBYPW_WRONG_HOLD_MS / 1000);
					fflush(stderr);
				}
			}

			// BUILD-KIND GATE: sourceID digests only the simulation source, so debug and release builds of one commit
			// join each other but do not simulate identically, and under lockstep the slowest peer sets the pace.
			// Rule: match the host, so an all-debug lobby works. A peer sending no tag is admitted (older build).
			// GX_ALLOW_DEBUG_PEERS=1 on the host disables it; an environment variable, not Options.ini.
			if (canJoin && msg->GameToJoin.buildTag == BUILDKIND_WIRE_TAG)
			{
				const UnsignedInt theirs = msg->GameToJoin.buildFlags;
				const UnsignedInt ours   = gxLocalBuildKind();
				const char *allow = getenv("GX_ALLOW_DEBUG_PEERS");
				if (theirs != ours && !(allow && allow[0] == '1'))
				{
					reply.messageType            = LANMessage::MSG_JOIN_DENY;
					reply.GameNotJoined.reason   = LANAPIInterface::RET_DEBUG_PEER;
					reply.GameNotJoined.gameIP   = m_localIP;
					reply.GameNotJoined.playerIP = senderIP;
					CopyWcharToWindowsWideChar(reply.GameNotJoined.gameName, m_currentGame->getName().str(),
						ARRAY_SIZE(reply.GameNotJoined.gameName) - 1);

					canJoin = false;

					fprintf(stderr, "[LAN] join refused from %d.%d.%d.%d: build kind 0x%02x, "
						"this host is 0x%02x\n", PRINTF_IP_AS_4_INTS(senderIP), theirs, ours);
					fflush(stderr);
				}
			}

			// The tier2 warnings for a peer that passes are NOT emitted here: this function is
			// reached by every MSG_REQUEST_JOIN datagram, including duplicates and requests that
			// are about to be refused for a duplicate name or a full game. They are emitted from
			// the JOIN_ACCEPT branch below instead, so they appear exactly once, and only about
			// a peer that actually got into a slot.

			// GeneralsX: A request at a seated address and name that passed every gate above - the holder back after a
			// crash with the password, or an admin the relay names now - gets its own seat back (FOLLOWUP item 2). Its
			// request is now the one that won the seat, if an answer won it.
			// GeneralsX: An admin overflow seat is an admin's alone: given back only on the relay's word now, never on a password
			// (the someone behind the same public IP may know it). Anyone else is told the game is full, and the seat keeps its
			// holder until it leaves or is reaped.
			if (canJoin && reclaim >= 0 && m_hostSeatObserverOnly[reclaim])
			{
				const LobbyFullStep back = LobbyFullGate( TRUE, adminBypass, claimsAdmin,
					[&] { return relayProvesAdmin( senderIP, viaRelay ); } );
				if (back == LOBBYPW_FULL_DEFER)
				{
					fprintf(stderr, "[LAN] join from %d.%d.%d.%d waits: the relay was asked under %d ms ago - judged on its next re-send\n",
						PRINTF_IP_AS_4_INTS(senderIP), (Int)LOBBYPW_ADMIN_ASK_EVERY_MS);
					fflush(stderr);
					return;
				}
				if (back != LOBBYPW_FULL_SEAT)
				{
					denyFull();
					canJoin = false;
					fprintf(stderr, "[LAN] join refused from %d.%d.%d.%d: slot %d is an admin's overflow seat%s\n",
						PRINTF_IP_AS_4_INTS(senderIP), reclaim, claimsAdmin ? ", and the relay names no admin there" : "");
					fflush(stderr);
				}
			}
			if (canJoin && reclaim >= 0)
			{
				if (seatedByAnswer)
					m_hostSeatProof[reclaim].remember( reqDigest, timeGetTime() );
				else
					m_hostSeatProof[reclaim].clear();
				m_hostSeat[reclaim].take( senderIP );
				reacceptSeat( reclaim, senderIP, msg->GameToJoin.joinAttempt );
				// The bypass is never silent: a seat it newly gives is announced, once - not an admin's re-sent claim
				// for the seat it already holds (join-hardening r2).
				if (adminBypass && !m_hostSeatByAdmin[reclaim])
					RequestChat(TheGameText->FETCH_OR_SUBSTITUTE_FORMAT("LAN:AdminJoined", L"Admin %ls joined without the password.",
						GetWindowsWideCharFieldAsWchar(msg->name)), LANAPIInterface::LANCHAT_SYSTEM);
				m_hostSeatByAdmin[reclaim] = adminBypass || m_hostSeatObserverOnly[reclaim];	// an overflow seat was announced when given
				return;
			}

// TheSuperHackers @tweak Disables the duplicate serial check
#if 0
			// check for a duplicate serial
			AsciiString s;
			for (player = 0; canJoin && player<MAX_SLOTS; ++player)
			{
				LANGameSlot *slot = m_currentGame->getLANSlot(player);
				s.clear();
				if (player == 0)
				{
					GetStringFromRegistry("\\ergc", "", s);
				}
				else if (slot->isHuman())
				{
					s = slot->getSerial();
					if (s.isEmpty())
						s = "<Munkee>";
				}

				if (s.isNotEmpty())
				{
					DEBUG_LOG(("Checking serial '%s' in slot %d", s.str(), player));

					if (!strncmp(s.str(), msg->GameToJoin.serial, g_maxSerialLength))
					{
						// serials match!  kick the punk!
						reply.messageType = LANMessage::MSG_JOIN_DENY;
						reply.GameNotJoined.reason = LANAPIInterface::RET_SERIAL_DUPE;
						reply.GameNotJoined.gameIP = m_localIP;
						reply.GameNotJoined.playerIP = senderIP;
						canJoin = false;

						DEBUG_LOG(("LANAPI::handleRequestJoin - join denied because of duplicate serial # (%s).", s.str()));
						break;
					}
				}
			}
#endif

			// TheSuperHackers @bugfix slurmlord 18/09/2025 need to validate the name of the connecting player before
			// allowing them to join to prevent messing up the format of game state string. Commas, colons, semicolons etc.
			// should not be in a player name. It should also not consist of only space characters.
			if (canJoin)
			{
				// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
				if (ContainsInvalidChars(GetWindowsWideCharFieldAsWchar(msg->name)) || !ContainsAnyReadableChars(GetWindowsWideCharFieldAsWchar(msg->name)))
				{
					// Just deny with a duplicate name reason, for backwards compatibility with retail
					reply.messageType = LANMessage::MSG_JOIN_DENY;
					reply.GameNotJoined.reason = LANAPIInterface::RET_DUPLICATE_NAME;
					reply.GameNotJoined.gameIP = m_localIP;
					reply.GameNotJoined.playerIP = senderIP;
					canJoin = false;

					DEBUG_LOG(("LANAPI::handleRequestJoin - join denied because of illegal characters in the player name."));
				}
			}	

			// Then see if the player has a duplicate name
			for (player = 0; canJoin && player<MAX_SLOTS; ++player)
			{
				LANGameSlot *slot = m_currentGame->getLANSlot(player);
				// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
				if (slot->isHuman() && slot->getName().compare(GetWindowsWideCharFieldAsWchar(msg->name)) == 0)
				{
					// just deny duplicates
					reply.messageType = LANMessage::MSG_JOIN_DENY;
					reply.GameNotJoined.reason = LANAPIInterface::RET_DUPLICATE_NAME;
					reply.GameNotJoined.gameIP = m_localIP;
					reply.GameNotJoined.playerIP = senderIP;
					canJoin = false;

					DEBUG_LOG(("LANAPI::handleRequestJoin - join denied because of duplicate names."));
					break;
				}
			}

			// TheSuperHackers @bugfix Stubbjax 26/09/2025 Players can now join open slots regardless of starting spots on the map.
			// GeneralsX: Humans may only occupy slots 0..MAX_HUMAN_SLOTS-1:
			// the byte-wide relay destination mask cannot address a machine in slot 8+, so a human
			// placed there would form the lobby and then never receive a single in-match command.
			// Slots MAX_HUMAN_SLOTS..MAX_SLOTS-1 are for AI only. See NetworkDefs.h.
			// GeneralsX: THE ADMIN OVERFLOW SEAT (LobbyFullGate, wh1ter0se e2ba). No human slot is open: a joiner the relay names an
			// admin now - the password bypass's proof, asked only for a knock that claims it - is seated as an OBSERVER in the
			// first slot nobody holds, so nobody's seat, team or start position moves and the map's capacity still holds
			// (observers take no start and share the ReplayObserver). Everyone else is told the game is full.
			if (canJoin)
			{
				// One seat per address (jfs plan r1): an address already seated - here under another name, the same name
				// was the reclaim above - gets no second one, or two slots would claim one machine and peers could disagree
				// on which is its own (getLocalSlotNum takes the first).
				Bool anyOpen = FALSE;
				Bool addressSeated = FALSE;
				Int freeSeat = -1;
				for (Int s = 0; s < MAX_SLOTS; ++s)
				{
					const LANGameSlot *slot = m_currentGame->getLANSlot(s);
					if (s < MAX_HUMAN_SLOTS && slot->isOpen())
						anyOpen = TRUE;
					if (s < MAX_HUMAN_SLOTS && freeSeat < 0 && !slot->isOccupied())
						freeSeat = s;
					if (slot->isHuman() && m_currentGame->getIP(s) == senderIP)
						addressSeated = TRUE;
				}
				if (!anyOpen)
				{
					const LobbyFullStep full = LobbyFullGate( freeSeat >= 0 && !addressSeated, adminBypass, claimsAdmin,
						[&] { return relayProvesAdmin( senderIP, viaRelay ); } );
					if (full == LOBBYPW_FULL_DEFER)
					{
						fprintf(stderr, "[LAN] join from %d.%d.%d.%d waits: the relay was asked under %d ms ago - judged on its next re-send\n",
							PRINTF_IP_AS_4_INTS(senderIP), (Int)LOBBYPW_ADMIN_ASK_EVERY_MS);
						fflush(stderr);
						return;
					}
					if (full == LOBBYPW_FULL_SEAT)
					{
						overflowSeat = freeSeat;
						fprintf(stderr, "[LAN] admin overflow: %d.%d.%d.%d joins the full game as an observer in slot %d - the relay names it an admin\n",
							PRINTF_IP_AS_4_INTS(senderIP), overflowSeat);
						fflush(stderr);
					}
				}
			}

			for (player = 0; canJoin && player<MAX_HUMAN_SLOTS; ++player)
			{
				if (m_currentGame->getLANSlot(player)->isOpen() || player == overflowSeat)
				{
					// OK, add him in.
					reply.messageType = LANMessage::MSG_JOIN_ACCEPT;
					// GeneralsX: Use CopyWcharToWindowsWideChar (fighter19 pattern)
					CopyWcharToWindowsWideChar(reply.GameJoined.gameName, m_currentGame->getName().str(), ARRAY_SIZE(reply.GameJoined.gameName) - 1);
					reply.GameJoined.slotPosition = player;
					reply.GameJoined.gameIP = m_localIP;
					reply.GameJoined.playerIP = senderIP;
					// GeneralsX: The accept carries the host's identity so
					// the joiner can verify it too - the host is the machine that may be stale, and
					// its own check above only proves the joiner matches whatever the host is.
					SimulationId::get().toWire( reply.GameJoined.sim );

					LANGameSlot newSlot;
					// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
					newSlot.setState(SLOT_PLAYER, UnicodeString(GetWindowsWideCharFieldAsWchar(msg->name)));
					newSlot.setIP(senderIP);
					newSlot.setPort(NETWORK_BASE_PORT_NUMBER);
					newSlot.setLastHeard(timeGetTime());
					newSlot.setSerial(msg->GameToJoin.serial);
					// GeneralsX: The overflow seat observes, and stays observing (OnGameOptions coerces it); colour, start and team
					// are already -1 (setState).
					if (player == overflowSeat)
						newSlot.setPlayerTemplate(PLAYERTEMPLATE_OBSERVER);
					m_currentGame->setSlot(player,newSlot);
					// What won it, for the re-accept fast path: the answered request, or nothing (no password, or the bypass).
					// A new seat starts with nothing of an earlier holder's, however the slot was opened.
					m_hostSeatProof[player].clear();
					if (seatedByAnswer)
						m_hostSeatProof[player].remember( reqDigest, timeGetTime() );
					m_hostSeatByAdmin[player] = adminBypass || player == overflowSeat;	// the room is told below, once
					m_hostSeatObserverOnly[player] = (player == overflowSeat);
					m_hostSeat[player].take( senderIP );
					DEBUG_LOG(("LANAPI::handleRequestJoin - added player %ls at ip 0x%08x to the game", msg->name, senderIP));

					// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
					OnPlayerJoin(player, UnicodeString(GetWindowsWideCharFieldAsWchar(msg->name)));

					// GeneralsX: Host side tier2 warnings, posted only
					// now that the peer is genuinely in a slot. The LanGameOptionsMenu listbox is
					// already live on this side, so unlike the joiner (see flushPendingSimWarnings)
					// these can go straight out.
					// GeneralsX: The mask argument is what stops this
					// repeating per joiner: this runs once for EVERY peer that takes a slot, so
					// before it a 4-player lobby printed the same sentence three times.
					// (Deliberately not naming the member in prose - a comment that spells it
					// makes `grep -c` over this file count two call sites where there is one.)
					PostSimWarningsToChat( this, SimIdWarnFlags( msg->GameToJoin.sim ),
						&m_saidSimWarnFlags, m_localIP );

					// Host side of the camera notice, inline because the LanGameOptionsMenu chat listbox is already live
					// here (only the joiner defers). The host own camera does not move: this tells the host which player
					// has settings replaced and by how much. Both queries must succeed or nothing is said: an untagged
					// field is a peer predating the feature, and a pair validate() refuses cannot be quoted.
					{
						Real joinerCamMin = 0.0f;
						Real joinerCamMax = 0.0f;
						GXHostCamera::Limits theirs;
						GXHostCamera::Limits mine;
						if (GXHostCamWireRead(msg->GameToJoin.cam, &joinerCamMin, &joinerCamMax)
							&& GXHostCamera::validate(joinerCamMin, joinerCamMax, &theirs)
							&& GXHostCamera::getLocalLimits(&mine))
						{
							// Same predicate as the joiner side, same epsilon, same silence when the
							// two agree. Passed straight to the emitter, which is a no-op on 0 -
							// PostSimWarningsToChat above is called the same way for the same reason.
							PostHostCameraNoticeToChat( this, GXHOSTCAM_NOTICE_TO_HOST,
								GXHostCamDiffFlags( mine.minHeight, mine.maxHeight,
									theirs.minHeight, theirs.maxHeight ),
								GetWindowsWideCharFieldAsWchar( msg->name ),
								mine.minHeight, mine.maxHeight,
								theirs.minHeight, theirs.maxHeight, m_localIP );
						}
					}

					break;
				}
			}

			if (canJoin && player == MAX_HUMAN_SLOTS)
			{
				denyFull();
				fprintf(stderr, "[LAN] join refused from %d.%d.%d.%d: the game is full%s\n", PRINTF_IP_AS_4_INTS(senderIP),
					claimsAdmin ? " and the relay names no admin there, or no slot is left" : "");
				fflush(stderr);
			}
		}
	}
	else
	{
		reply.messageType = LANMessage::MSG_JOIN_DENY;
		reply.GameNotJoined.reason = LANAPIInterface::RET_GAME_GONE;
		reply.GameNotJoined.gameIP = m_localIP;
		reply.GameNotJoined.playerIP = senderIP;
	}
	// GeneralsX: The host's own build kind rides EVERY reply, accept or
	// deny, and it is stamped HERE - one place, immediately before the send, after messageType has
	// stopped changing.
	//
	// It has to be keyed on messageType because accept and deny are different arms of a union and
	// put this field at different offsets. An earlier version stamped GameNotJoined unconditionally,
	// which on the accept path writes those eight bytes into the middle of GameJoined - somewhere
	// around sim - and corrupts the identity the joiner is about to verify. The union is why this
	// looks like it needs a switch and does.
	if (reply.messageType == LANMessage::MSG_JOIN_ACCEPT)
		gxStampJoinAccept( reply, msg->GameToJoin.joinAttempt );	// GeneralsX: here, once messageType has stopped changing (union offsets)
	else if (reply.messageType == LANMessage::MSG_JOIN_DENY)
		gxStampJoinDeny( reply, msg );

	// Address the accept to the requester, not zero (which takes sendMessage broadcast branch): Darwin refuses a send
	// to 255.255.255.255 with EHOSTUNREACH, so a LAN-lobby host seated the joiner while the joiner timed out. Other
	// recipients discard it on the playerIP == m_localIP test in handleJoinAccept, and the lobby learns of the new
	// player from the MSG_GAME_OPTIONS below.
#if defined(GX_TEST_INSTRUMENTS)
	// GX_TEST_STALE_ACCEPT=1 - a TEST INSTRUMENT: a delayed accept from this joiner's EARLIER attempt in this room (it
	// carries the start nonce we had then, one fewer) reaches it just before the real one. net-kill-gates.sh stale-accept.
	if (getenv("GX_TEST_STALE_ACCEPT") != NULL && reply.messageType == LANMessage::MSG_JOIN_ACCEPT && m_startNonceCounter > 1)
	{
		LANMessage stale = reply;
		stale.GameJoined.startNonce = m_startNonceCounter - 1;
		stale.GameJoined.joinAttempt = reply.GameJoined.joinAttempt + 1;	// that attempt's id, not this one's
		sendMessage(&stale, senderIP);
		m_transport->update();
		fprintf(stderr, "[GXFORGE] sent an earlier attempt's accept, nonce %u, before the real one (nonce %u)\n",
			(unsigned)stale.GameJoined.startNonce, (unsigned)m_startNonceCounter);
		fflush(stderr);
	}
#endif
	sendMessage(&reply, senderIP);
	RequestGameOptions(GenerateGameOptionsString(), true);

	// GeneralsX: The admin bypass is never silent - strangers' private games are not entered invisibly. One line to the
	// whole room, after the accept and the slot list, so the admin is seated and hears it too. Only on an accept: a
	// bypass refused later (name, full) said nothing, and the re-accept of a lost accept returns above, so it is once.
	// GeneralsX: The overflow seat likewise, in one line that says both when both applied.
	if (overflowSeat >= 0 && reply.messageType == LANMessage::MSG_JOIN_ACCEPT)
	{
		RequestChat(adminBypass
			? TheGameText->FETCH_OR_SUBSTITUTE_FORMAT("LAN:AdminJoinedFullNoPw", L"Admin %ls joined without the password, as an observer: the game was full.",
				GetWindowsWideCharFieldAsWchar(msg->name))
			: TheGameText->FETCH_OR_SUBSTITUTE_FORMAT("LAN:AdminJoinedFull", L"Admin %ls joined as an observer: the game was full.",
				GetWindowsWideCharFieldAsWchar(msg->name)), LANAPIInterface::LANCHAT_SYSTEM);
	}
	else if (adminBypass && reply.messageType == LANMessage::MSG_JOIN_ACCEPT)
	{
		RequestChat(TheGameText->FETCH_OR_SUBSTITUTE_FORMAT("LAN:AdminJoined", L"Admin %ls joined without the password.",
			GetWindowsWideCharFieldAsWchar(msg->name)), LANAPIInterface::LANCHAT_SYSTEM);
	}
}

void LANAPI::handleJoinAccept( LANMessage *msg, UnsignedInt senderIP )
{
	// NAT: the host fills playerIP with the packet source (our public IP) while m_localIP is private, so the stock
	// equality test drops the accept silently. Accept the second form only for a direct-connect join we initiated to
	// this exact host; m_directConnectRemoteIP is zero for ordinary LAN joins, so LAN behaviour is unchanged.
	const Bool addressedToUs = (msg->GameJoined.playerIP == m_localIP);
	// GeneralsX: Addressed to us is not enough: it must come from the host our pending
	// MSG_REQUEST_JOIN went to. Any peer could send an accept naming our address and seat us in whatever listing, at
	// whatever slot, it named. That host is the address we dialled for a direct connect
	// (sendJoinRequest keeps it as m_lastJoinRequestDest) - the only authority there: the slot-0 address it announced
	// can be a private one some peer on our own LAN holds - and otherwise the listing's host, the gameIP the
	// request named, which answers from the address handleGameStart already requires. Through NAT a direct-connect
	// host sees our public address, so there the accept need not name m_localIP.
	const Bool directJoin = (m_lastJoinRequestDest != 0);
	const UnsignedInt askedHost = directJoin ? m_lastJoinRequestDest : m_lastJoinRequest.GameToJoin.gameIP;
	const Bool fromHostWeAsked = (askedHost != 0) && (senderIP == askedHost);

	if (fromHostWeAsked && (addressedToUs || directJoin)) // Is it for us?
	{
		// Adopt the address the host assigned us. Every peer in this game will refer to us by it,
		// and the slot list we are about to parse is keyed on it - keeping the private address
		// here would leave us unable to find our own slot.
		if (!addressedToUs && msg->GameJoined.playerIP != 0)
		{
			DEBUG_LOG(("handleJoinAccept - NAT: host sees us as %d.%d.%d.%d, we call ourselves %d.%d.%d.%d",
				PRINTF_IP_AS_4_INTS(msg->GameJoined.playerIP), PRINTF_IP_AS_4_INTS(m_localIP)));
			fprintf(stderr, "[LAN] NAT: host sees us as %d.%d.%d.%d, local is %d.%d.%d.%d\n",
				PRINTF_IP_AS_4_INTS(msg->GameJoined.playerIP), PRINTF_IP_AS_4_INTS(m_localIP));
			fflush(stderr);
		}

		if (m_pendingAction == ACT_JOIN) // Are we trying to join?
		{
			// GeneralsX: Only an accept to THIS join (its password retries included), before anything is adopted: a delayed
			// accept from an EARLIER join attempt would seed an older start nonce, so a start issued between the two attempts
			// could launch us. Both accept paths echo the id (gxStampJoinAccept).
			if (msg->GameJoined.joinAttempt != m_lastJoinRequest.GameToJoin.joinAttempt)
			{
				fprintf(stderr, "[LAN] join accept for attempt %08x dropped: our request is attempt %08x\n",
					(unsigned)msg->GameJoined.joinAttempt, (unsigned)m_lastJoinRequest.GameToJoin.joinAttempt);
				fflush(stderr);
				return;
			}
#if defined(GX_TEST_INSTRUMENTS)
			// GX_TEST_DROP_ACCEPTS=N - a TEST INSTRUMENT: the first N accepts are lost, so our re-sent request is answered by
			// the host's reacceptSeat - the seat-reclaim path (net-kill-gates.sh host-cheat-reclaim).
			static Int s_dropAccepts = getenv("GX_TEST_DROP_ACCEPTS") ? atoi(getenv("GX_TEST_DROP_ACCEPTS")) : 0;
			if (s_dropAccepts > 0)
			{
				--s_dropAccepts;
				fprintf(stderr, "[LAN] TEST dropped Join Accept (%d more to drop)\n", s_dropAccepts);
				fflush(stderr);
				return;
			}
#endif
			// GeneralsX: The host may be the un-upgraded machine:
			// handleRequestJoin's only pre-SimID check was wrapped in #if defined(RTS_DEBUG) and
			// #if !RTS_ZEROHOUR, so a stale host accepts happily and the desync surfaces around
			// frame 100. Verify the host's identity here, independently. Runs before LookupGame
			// below, so no game state is mutated on a rejected accept.
			// GeneralsX: The host let us in, and this says what it is
			// running. Under lockstep a debug HOST degrades every peer in the match, and the host
			// is the one machine whose build kind nobody else can refuse - so if it is going to be
			// slow, it should at least be explicable from the log rather than a mystery.
			if (msg->GameJoined.buildTag == BUILDKIND_WIRE_TAG && msg->GameJoined.buildFlags != 0)
			{
				// stderr for the same reason as the deny trace: DEBUG_LOG is ((void)0) in every
				// release preset, and "the host is a debug build" is precisely the fact somebody
				// wants when they later ask why the match was slow.
				fprintf(stderr, "[LAN] the HOST of this game is running a debug/instrumented build "
					"(kind 0x%02x); expect it to set the pace for everyone\n",
					msg->GameJoined.buildFlags);
				fflush(stderr);
			}

			m_remoteSim        = msg->GameJoined.sim;
			m_remoteSimValid   = (m_remoteSim.tag == SIMID_WIRE_TAG);
			m_remoteSimVerdict = SimIdCompare( m_remoteSim );
			if (m_remoteSimVerdict != SIMID_OK)
			{
				// GeneralsX: Joiner half of the refusal trace. Without
				// this the joiner only ever shows RET_CRC_MISMATCH in a MessageBox, which names no
				// field, and the host's stderr is on a different machine.
				{
					char peerAddr[24];
					snprintf(peerAddr, sizeof(peerAddr), "%u.%u.%u.%u",
						(senderIP >> 24) & 0xFF, (senderIP >> 16) & 0xFF, (senderIP >> 8) & 0xFF, senderIP & 0xFF);
					SimIdLogMismatch("JOINER", peerAddr, m_remoteSimVerdict, m_remoteSim);
				}

				// Free the slot the host already reserved rather than leaving a ghost player.
				LANMessage leaveMsg;
				memset(&leaveMsg, 0, sizeof(leaveMsg));
				leaveMsg.messageType = LANMessage::MSG_REQUEST_GAME_LEAVE;
				fillInLANMessage( &leaveMsg );
				CopyWcharToWindowsWideChar(leaveMsg.PlayerInfo.playerName, m_name.str(),
					ARRAY_SIZE(leaveMsg.PlayerInfo.playerName) - 1);
				sendMessage(&leaveMsg, senderIP);
				m_pendingAction = ACT_NONE;
				m_expiration = 0;
				OnGameJoin(RET_CRC_MISMATCH, nullptr);
				return;
			}
			m_pendingSimWarnFlags = SimIdWarnFlags( m_remoteSim );

			// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
			m_currentGame = LookupGame(UnicodeString(GetWindowsWideCharFieldAsWchar(msg->GameJoined.gameName)));
			m_gxStartHeardUntil = 0;	// GeneralsX: a new room has heard no start
			m_gxForceEnd = 0;

			if (!m_currentGame)
			{
				DEBUG_CRASH(("Could not find game to join!"));
				OnGameJoin(RET_UNKNOWN, nullptr);
			}
			else
			{
				m_inLobby = false;
				// GeneralsX: Fresh room, fresh start-nonce history. A new host
				// counts nonces from 1, so a stale value from a previous room's host could swallow
				// this room's first genuine start.
				// ...SEEDED WITH THE HOST'S NEWEST NONCE when the accept carries it: a delayed copy of any start this
				// host issued before we (re)joined - a map-transfer round's, a previous match's - is then stale, and
				// cannot launch us on its admin or host-cheat stamps.
				m_lastStartNonceProcessed = (msg->GameJoined.startNonceTag == STARTNONCE_WIRE_TAG) ? msg->GameJoined.startNonce : 0;
				m_roomId = msg->GameJoined.roomId;	// this room's starts must carry it (handleGameStart)

				// GeneralsX: The host's camera height limits, learned in the
				// lobby. Adopted here rather than only at GAME_START so the pair is known while the
				// player can still back out; the GAME_START copy is the authoritative one and REPLACES
				// whatever this left behind, including replacing it with nothing (see handleGameStart).
				//
				// Nothing is validated here: the seam's setHostLimits clamps, refuses NaN and refuses an
				// inverted pair, and a second range check in this file would be a second thing to keep
				// in step with OptionPreferences. An untagged field is not an error and not a zero - it
				// is a host that never wrote those bytes, and it leaves us on our own limits.
				{
					Real hostCamMin = 0.0f;
					Real hostCamMax = 0.0f;
					if (GXHostCamWireRead(msg->GameJoined.cam, &hostCamMin, &hostCamMax))
					{
						GXHostCamera::setHostLimits(hostCamMin, hostCamMax);

						// Announce only if it changes anything for us. Compared after validate(), which applies the clamp
						// setHostLimits will apply, not the raw wire pair. Either query failing means silence: a pair
						// validate() refuses is not adopted, and without our own limits there is nothing to compare.
						// Stashed, not printed: OnChat would drop it, see flushPendingHostCameraNotice.
						GXHostCamera::Limits inForce;
						GXHostCamera::Limits mine;
						if (GXHostCamera::validate(hostCamMin, hostCamMax, &inForce)
							&& GXHostCamera::getLocalLimits(&mine))
						{
							const UnsignedInt diff = GXHostCamDiffFlags(inForce.minHeight, inForce.maxHeight,
								mine.minHeight, mine.maxHeight);
							if (diff != 0)
							{
								m_pendingHostCamFlags    = diff;
								m_pendingHostCamHostMin  = inForce.minHeight;
								m_pendingHostCamHostMax  = inForce.maxHeight;
								m_pendingHostCamLocalMin = mine.minHeight;
								m_pendingHostCamLocalMax = mine.maxHeight;
							}
						}
					}
				}
				AsciiString options = GameInfoToAsciiString(m_currentGame);
				m_currentGame->enterGame();
				ParseAsciiStringToGameInfo(m_currentGame, options);

				Int pos = msg->GameJoined.slotPosition;

				LANGameSlot slot;
				slot.setState(SLOT_PLAYER, m_name);
				slot.setIP(m_localIP);
				slot.setPort(NETWORK_BASE_PORT_NUMBER);
				slot.setLastHeard(0);
				slot.setLogin(m_userName);
				slot.setHost(m_hostName);
				m_currentGame->setSlot(pos, slot);

				m_currentGame->getLANSlot(0)->setHost(msg->hostName);
				m_currentGame->getLANSlot(0)->setLogin(msg->userName);

				LANPreferences prefs;
				AsciiString entry;
				entry.format("%d.%d.%d.%d:%s", PRINTF_IP_AS_4_INTS(senderIP), UnicodeStringToQuotedPrintable(m_currentGame->getSlot(0)->getName()).str());
				prefs["RemoteIP0"] = entry;
				prefs.write();

				OnGameJoin(RET_OK, m_currentGame);
				// GeneralsX: Seated after our admin claim at a full game: an observer seat. The room's line can arrive before our
				// lobby screen exists and be lost, so say it to ourselves once it does (jfs).
				m_pendingObserverNotice = m_joinTally.sawFull && m_joinTally.claims > 0;
				//DEBUG_CRASH(("setting host to %ls@%ls", m_currentGame->getLANSlot(0)->getUser()->getLogin().str(),
				//	m_currentGame->getLANSlot(0)->getUser()->getHost().str()));
			}
			m_pendingAction = ACT_NONE;
			m_expiration = 0;
		}
	}
}

// GeneralsX: Joining side only. handleJoinAccept discovers the tier2
// warnings, but cannot print them: OnChat routes to listboxChatWindowLanGame once we are in a
// game setup, and LanGameOptionsMenuInit does not assign that window until Shell::update()
// instantiates the layout - Shell::push only records m_pendingPush - so anything emitted from
// handleJoinAccept is dropped by OnChat's `if (chatWindow == nullptr) return;`. LANAPI::update()
// calls this every tick while flags are pending. Lives in this file rather than LANAPI.cpp
// because LANAPICallbacks.h, which declares the listbox, is already included here.
void LANAPI::flushPendingSimWarnings()
{
	if (m_pendingSimWarnFlags == 0)
		return;

	// Nothing left to attach the message to: the join was abandoned before the menu appeared,
	// we are back in the lobby, or the match has already started. Drop the warnings rather than
	// let them surface later in an unrelated game.
	if (m_inLobby || m_currentGame == nullptr || m_currentGame->isGameInProgress())
	{
		m_pendingSimWarnFlags = 0;
		return;
	}

	// Keep waiting rather than lose the message.
	if (listboxChatWindowLanGame == nullptr)
		return;

	const UnsignedInt warn = m_pendingSimWarnFlags;
	m_pendingSimWarnFlags = 0;   // cleared first, so nothing OnChat does can print these twice
	// GeneralsX: The SAME mask the host side passes. A joiner reaches this
	// once per join and so does not repeat on its own, but it must share the mask anyway: the two
	// paths are not exclusive - a peer that hosts after joining, or joins after hosting, runs both
	// against one LANAPI, and a second mask is exactly how the two sentences drift apart.
	PostSimWarningsToChat( this, warn, &m_saidSimWarnFlags, m_localIP );
}

// GeneralsX: The admin overflow seat, said to the admin itself (handleJoinAccept), deferred like the two above.
void LANAPI::flushPendingObserverNotice()
{
	if (!m_pendingObserverNotice)
		return;
	if (m_inLobby || m_currentGame == nullptr || m_currentGame->isGameInProgress())
	{
		m_pendingObserverNotice = FALSE;
		return;
	}
	if (listboxChatWindowLanGame == nullptr)
		return;		// keep waiting rather than lose the message
	// Only for the seat the host actually gave (a regular seat may have opened before our claim arrived - jfs r3), and
	// not cleared before the host's slot list says what it is: kept pending until it observes, or the game ends or starts
	// (dropped above) - review jfs.
	const Int mine = m_currentGame->getLocalSlotNum();
	if (mine < 0 || !m_currentGame->getLANSlot(mine)->isObserver())
		return;
	m_pendingObserverNotice = FALSE;
	OnChat(UnicodeString::TheEmptyString, m_localIP, TheGameText->FETCH_OR_SUBSTITUTE("LAN:AdminObserverSeat",
		L"The game was full: you joined as an observer, as an admin."), LANAPIInterface::LANCHAT_SYSTEM);
}

// GeneralsX: Tell the host what kind of lobby they just opened.
//
// This is not decoration. /password and /private both survive from one game to the next (they
// have to - the relay join path destroys and rebuilds LANAPI, see the note in LANAPI.cpp), so a
// player who set a password to get into somebody else's game would otherwise host a locked lobby
// without knowing it and would read their friends' "cannot join" as a network fault.
//
// Deferred exactly like flushPendingSimWarnings: OnGameCreate pushes the game options screen, and
// the listbox it writes to does not exist until Shell::update has instantiated that layout.
void LANAPI::flushPendingLobbyNotice()
{
	if (!m_pendingLobbyNotice)
		return;

	// Left the game before the menu came up, or the match already started. Drop it rather than
	// let it surface in an unrelated lobby later.
	if (m_inLobby || m_currentGame == nullptr || m_currentGame->isGameInProgress())
	{
		m_pendingLobbyNotice = FALSE;
		return;
	}

	if (listboxChatWindowLanGame == nullptr)
		return;		// keep waiting rather than lose the message

	m_pendingLobbyNotice = FALSE;   // cleared first, so nothing OnChat does can print it twice

	if (m_hostPwRequired)
		OnChat(UnicodeString::TheEmptyString, m_localIP,
			UnicodeString(L"This game requires a password to join. Type /nopassword here to open it to everyone."),
			LANAPIInterface::LANCHAT_SYSTEM);

	if (m_hostPrivate)
		OnChat(UnicodeString::TheEmptyString, m_localIP,
			UnicodeString(L"This game is private: it is not listed in the browser and not announced on the LAN. Type /public to list it."),
			LANAPIInterface::LANCHAT_SYSTEM);
}

// GeneralsX: Joining side only, and deferred for the third time in this
// file for the third identical reason: handleJoinAccept discovers the difference, but OnChat routes
// to listboxChatWindowLanGame and LanGameOptionsMenuInit has not assigned it yet - Shell::push only
// records m_pendingPush, and the layout is not instantiated until Shell::update runs. A line emitted
// at discovery time is dropped by OnChat's null check and nobody ever sees it.
//
// The HOST needs none of this. Its counterpart goes out inline from handleRequestJoin, through the
// same PostHostCameraNoticeToChat, because its chat listbox already exists when a join arrives.
// That is the whole asymmetry: one deferred caller, one immediate one, one emitter.
void LANAPI::flushPendingHostCameraNotice()
{
	if (m_pendingHostCamFlags == 0)
		return;

	// The join was abandoned before the menu appeared, we are back in the lobby, or the match has
	// already started. Drop it rather than let it surface later in an unrelated game.
	if (m_inLobby || m_currentGame == nullptr || m_currentGame->isGameInProgress())
	{
		m_pendingHostCamFlags = 0;
		return;
	}

	if (listboxChatWindowLanGame == nullptr)
		return;		// keep waiting rather than lose the message

	const UnsignedInt diff = m_pendingHostCamFlags;
	m_pendingHostCamFlags = 0;   // cleared first, so nothing OnChat does can print it twice

	// Authoritative = the host's pair, overridden = ours. The mirror image of the host-side call.
	PostHostCameraNoticeToChat( this, GXHOSTCAM_NOTICE_TO_JOINER, diff,
		nullptr,	// the joiner-side sentence says "your", so it needs no name
		m_pendingHostCamHostMin, m_pendingHostCamHostMax,
		m_pendingHostCamLocalMin, m_pendingHostCamLocalMax,
		m_localIP );
}

void LANAPI::handleJoinDeny( LANMessage *msg, UnsignedInt senderIP )
{
	// NAT: a DENY must also be accepted when it comes from the host we direct-connect to. The host fills playerIP with
	// the packet source (our public address) while m_localIP is private; without the fallback handleJoinAccept has,
	// every refusal (build mismatch, wrong password, game full) is discarded and reported as RET_TIMEOUT.
	// Same shape as the accept: addressed to us, OR from the host we are direct-connecting to.
	const Bool denyAddressedToUs = (msg->GameNotJoined.playerIP == m_localIP);
	// GeneralsX: As handleJoinAccept: only the host our pending join went to may refuse us.
	// Any peer could abort our join with a denial addressed to us, or answer NEEDS_PASSWORD naming itself as gameIP,
	// which would re-aim the password retry (and so m_lastJoinRequest) at itself and let its own accept through.
	const Bool denyDirectJoin = (m_lastJoinRequestDest != 0);
	const UnsignedInt denyAskedHost = denyDirectJoin ? m_lastJoinRequestDest : m_lastJoinRequest.GameToJoin.gameIP;
	const Bool denyFromHostWeAsked = (denyAskedHost != 0) && (senderIP == denyAskedHost);

	if (denyFromHostWeAsked && (denyAddressedToUs || denyDirectJoin)) // Is it for us?
	{
		if (m_pendingAction == ACT_JOIN) // Are we trying to join?
		{
			// GeneralsX: Only a deny to THIS join, as only an accept to it (handleJoinAccept): a delayed deny from an EARLIER
			// attempt - a KICKED, a FULL that judged an old claim - would end this one with the wrong reason (jfs plan r1).
			// A deny without the echo is from an older host, judged as before.
			if (msg->GameNotJoined.replyTag == JOINREPLY_WIRE_TAG
				&& msg->GameNotJoined.joinAttempt != m_lastJoinRequest.GameToJoin.joinAttempt)
			{
				fprintf(stderr, "[LAN] join deny for attempt %08x dropped: our request is attempt %08x\n",
					(unsigned)msg->GameNotJoined.joinAttempt, (unsigned)m_lastJoinRequest.GameToJoin.joinAttempt);
				fflush(stderr);
				return;
			}
			// GeneralsX: OnGameJoin cannot take extra parameters without
			// changing the LANAPIInterface virtual contract, so stash the host's identity here for
			// the failure dialog to format. Note this function reads msg->GameJoined.playerIP out
			// of a JOIN_DENY, which works because both union arms keep playerIP at the same
			// offset - the appended sim field is last in each arm and does not disturb that.
			m_remoteSim        = msg->GameNotJoined.sim;
			m_remoteSimValid   = (m_remoteSim.tag == SIMID_WIRE_TAG);
			m_remoteSimVerdict = SimIdCompare( m_remoteSim );

			// GeneralsX: Both sides of the build-kind comparison, in the
			// log the joiner actually has. The dialog can only say what the rule is; this says
			// which side broke it, and it is the one piece of information that turns "refused"
			// into "turn off your debug build".
			if (msg->GameNotJoined.buildTag == BUILDKIND_WIRE_TAG)
			{
				// stderr, NOT DEBUG_LOG. Every active release preset compiles DEBUG_LOG to
				// ((void)0), and this is the one line that turns "refused" into "turn off your
				// debug build" - so putting it behind a macro that is off in exactly the builds
				// most people run would leave the dialog promising a diagnosis nobody can find.
				// The SimID mismatch trace beside it made the same choice for the same reason.
				fprintf(stderr, "[LAN] build kind: host 0x%02x, ours 0x%02x%s\n",
					msg->GameNotJoined.buildFlags, gxLocalBuildKind(),
					msg->GameNotJoined.reason == LANAPIInterface::RET_DEBUG_PEER
						? " - and that is why we were refused" : "");
				fflush(stderr);
			}

			// GeneralsX: We were denied by the host. Log why, but only
			// for the build-mismatch reason - this branch also carries "game full", "duplicate
			// name" and friends, and dumping a SimID table for those would be noise.
			if (msg->GameNotJoined.reason == LANAPIInterface::RET_CRC_MISMATCH)
			{
				char peerAddr[24];
				snprintf(peerAddr, sizeof(peerAddr), "%u.%u.%u.%u",
					(senderIP >> 24) & 0xFF, (senderIP >> 16) & 0xFF, (senderIP >> 8) & 0xFF, senderIP & 0xFF);
				SimIdLogMismatch("JOINER-DENIED", peerAddr, m_remoteSimVerdict, m_remoteSim);
			}

			// GeneralsX: What the join ends with: the host's reason, unless a full game is the last word (the NEEDS path below).
			LANAPIInterface::ReturnType endReason = msg->GameNotJoined.reason;

			// GeneralsX: A verdict on an EARLIER claim of ours (the echo numbers it) is late: the newest claim is still being
			// judged, so it neither spends a claim nor ends the join (jfs r4) - FULL, NEEDS or anything else alike.
			if (LobbyStaleClaimVerdict( msg->GameNotJoined.replyTag == JOINREPLY_WIRE_TAG,
					msg->GameNotJoined.answersTag == LOBBYPW_ADMIN_TAG, msg->GameNotJoined.answersSeq, m_joinTally.claims ))
			{
				fprintf(stderr, "[LAN] a verdict on our claim %u - claim %d is the one being judged\n",
					(unsigned)msg->GameNotJoined.answersSeq, (Int)m_joinTally.claims);
				fflush(stderr);
				return;
			}

			// GeneralsX: Lobby password: take the host's salt and
			// challenge off the refusal, then answer it.
			//
			// This is what makes the two-phase handshake invisible to the player. They type
			// /password once and press Join once; the "you need a password" refusal is consumed
			// here and turned straight into a second, answered request. Only a genuinely wrong
			// password ever reaches the dialog.
			//
			// The budgets (LobbyJoinTally) are reset only by a user-initiated RequestGameJoin. A host
			// that answers every attempt with NEEDS_PASSWORD - broken, or hostile - therefore
			// costs us a few datagrams, not a loop.
			if ((msg->GameNotJoined.reason == LANAPIInterface::RET_NEEDS_PASSWORD
			  || msg->GameNotJoined.reason == LANAPIInterface::RET_BAD_PASSWORD)
			 && msg->GameNotJoined.pwTag == LOBBYPW_WIRE_TAG)
			{
				m_joinPwHost      = msg->GameNotJoined.gameIP;
				m_joinPwSalt      = msg->GameNotJoined.pwSalt;
				m_joinPwChallenge = msg->GameNotJoined.pwChallenge;
				m_joinPwOffered   = (m_joinPwChallenge != 0);

				// Only NEEDS_PASSWORD is retried: BAD_PASSWORD means the held password is wrong, and re-sending it
				// would just burn the new challenge. Up to LOBBYPW_JOIN_ANSWERS answers: the 1 Hz join-request reassert
				// can make the host answer several knocks with NEEDS_PASSWORD plus a fresh challenge, and a budget of 1
				// treated the second deny as terminal. A hostile host costs that many datagrams.
				// GeneralsX: No password to answer with: if the relay names OUR address an admin right now, knock again
				// claiming it (LOBBYPW_ADMIN_TAG), and the host asks the relay itself - the only knock that costs it a
				// relay ask, so ordinary joiners never wait behind a flood of them. The same fresh,
				// nonce-tied GXAKR answer the host trusts, asked about ourselves, once per join: a later claim needs no
				// second wait, during which the host's accept could queue behind a refusal (join-hardening r2).
				// A relay that names nobody, or a host that still says no: the normal prompt.
				// And once an answer or a claim is out, a refusal never ends the join (LobbyJoinTally::needs): it may
				// answer an earlier request while the accept for a later one is on its way (join-hardening r3, r4).
				// GeneralsX: Once our claim is out, a NEEDS that answers some earlier knock (the echo says which) is a late copy: it
				// neither spends a claim nor ends the join (jfs r2).
				if (msg->GameNotJoined.reason == LANAPIInterface::RET_NEEDS_PASSWORD && m_joinTally.claims > 0
					&& msg->GameNotJoined.replyTag == JOINREPLY_WIRE_TAG && msg->GameNotJoined.answersTag != LOBBYPW_ADMIN_TAG)
				{
					fprintf(stderr, "[LAN] host wants a password - a late answer to an earlier knock; our admin claim is out\n");
					fflush(stderr);
					return;
				}
				if (msg->GameNotJoined.reason == LANAPIInterface::RET_NEEDS_PASSWORD)
				{
					unsigned char key[32];
					// GeneralsX: Once a claim is out (a full game's, LobbyJoinTally::full) we claim on, password or not: answering
					// would replace the claim the host is still judging (jfs plan r1).
					const Bool mayClaim = (m_joinPassword.isEmpty() || m_joinTally.claims > 0) && m_transport != nullptr && m_transport->isRelayEnabled();
					const LobbyNeedsStep step = m_joinTally.needs( m_joinPwOffered && !m_joinPassword.isEmpty(), m_joinPwChallenge, mayClaim,
						timeGetTime(), [&] {
							if (!m_transport->refreshRelayAdminKeysNow( LOBBYPW_ADMIN_WAIT_MS ))
								return LOBBYPW_ADMIN_LATER;
							return m_transport->getRelayAdminKeyForIP( m_transport->getLocalVirtualIP(), key ) ? LOBBYPW_ADMIN_YES : LOBBYPW_ADMIN_NO;
						} );
					if (step == LOBBYPW_NEEDS_WAIT && !m_joinTally.fullIsLastWord( timeGetTime() ))
					{
						fprintf(stderr, "[LAN] host wants a password - waiting: an answer or claim of ours is out, or the relay has not said yet\n");
						fflush(stderr);
						return;
					}
					// GeneralsX: ...but a full game whose every claim is spent ends here, with the reason it had (jfs r1).
					if (step == LOBBYPW_NEEDS_WAIT)
						endReason = LANAPIInterface::RET_GAME_FULL;
					if (step == LOBBYPW_NEEDS_ANSWER || step == LOBBYPW_NEEDS_CLAIM)
					{
						if (step == LOBBYPW_NEEDS_CLAIM)
						{
							m_joinClaimAdmin = TRUE;
							fprintf(stderr, "[LAN] host wants a password; the relay names us an admin - asking to be checked as one\n");
							fflush(stderr);
						}
						// Unicast to the host that refused us rather than re-broadcasting: it is the only peer that can act
						// on it, and the challenge is worthless to anyone else. Stay in ACT_JOIN and give the new request a
						// fresh deadline, otherwise a join that had already spent most of its timeout on the first knock
						// would report RET_TIMEOUT while the answer was still in flight.
						sendJoinRequest( msg->GameNotJoined.gameIP, senderIP );
						m_expiration = timeGetTime() + m_actionTimeout;
						return;
					}
				}
			}

			// GeneralsX: THE ADMIN OVERFLOW SEAT, joiner side. A full game seats an admin as an
			// observer, judged by the host on the relay's word about the address it CLAIMS - so if the relay names our own
			// address an admin right now, knock again claiming it. A FULL that answers a claim (the echo) judged it: claim again,
			// LOBBYPW_JOIN_RETRIES in all, since the host's "no" may be its relay ask timing out; then it is the last word. A FULL
			// to any other knock while our claim is out answers an earlier request: wait for the claim's answer.
			if (msg->GameNotJoined.reason == LANAPIInterface::RET_GAME_FULL)
			{
				unsigned char key[32];
				const Bool judged = (msg->GameNotJoined.replyTag == JOINREPLY_WIRE_TAG && msg->GameNotJoined.answersTag == LOBBYPW_ADMIN_TAG);
				const Bool mayClaim = (m_transport != nullptr && m_transport->isRelayEnabled());
				const LobbyNeedsStep step = m_joinTally.full( judged, mayClaim, timeGetTime(), [&] {
#if defined(GX_TEST_INSTRUMENTS)
					// GX_TEST_CLAIM_ADMIN=1 - a TEST INSTRUMENT (net-kill-gates.sh admin-join-full, ADMIN_JOIN_FORGE=1): claim whatever
					// the relay says about us, so what is tested is the HOST refusing a claim the relay does not back.
					if (getenv("GX_TEST_CLAIM_ADMIN") != NULL)
					{
						fprintf(stderr, "[GXFORGE] claiming admin without the relay's word\n");
						return LOBBYPW_ADMIN_YES;
					}
#endif
					if (!m_transport->refreshRelayAdminKeysNow( LOBBYPW_ADMIN_WAIT_MS ))
						return LOBBYPW_ADMIN_LATER;
					return m_transport->getRelayAdminKeyForIP( m_transport->getLocalVirtualIP(), key ) ? LOBBYPW_ADMIN_YES : LOBBYPW_ADMIN_NO;
				} );
				if (step == LOBBYPW_NEEDS_WAIT)
				{
					fprintf(stderr, "[LAN] host says the game is full - waiting: our admin claim is out, or the relay has not said yet\n");
					fflush(stderr);
					return;
				}
				if (step == LOBBYPW_NEEDS_CLAIM)
				{
					m_joinClaimAdmin = TRUE;
					fprintf(stderr, "[LAN] host says the game is full; the relay names us an admin - asking for a seat as one\n");
					fflush(stderr);
					sendJoinRequest( msg->GameNotJoined.gameIP, senderIP );
					m_expiration = timeGetTime() + m_actionTimeout;
					return;
				}
			}

			// GeneralsX: The host answered no. Stop re-knocking - each
			// further knock would be re-denied, and on a password game each re-deny mints a fresh
			// challenge into the 8-deep ring, evicting other joiners' live challenges.
			m_lastJoinRequestValid = FALSE;

			// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
			OnGameJoin(endReason, LookupGame(UnicodeString(GetWindowsWideCharFieldAsWchar(msg->GameNotJoined.gameName))));
			m_pendingAction = ACT_NONE;
			m_expiration = 0;
		}
	}
}

void LANAPI::handleRequestGameLeave( LANMessage *msg, UnsignedInt senderIP )
{
	if (!m_inLobby && m_currentGame && !m_currentGame->isGameInProgress())
	{
		int player;
		for (player = 0; player < MAX_SLOTS; ++player)
		{
			if (m_currentGame->getIP(player) == senderIP)
			{
				if (player == 0)
				{
					// GeneralsX: The host said goodbye - stop showing its game.
					//
					// This is the EXPLICIT half of "the host is gone". The other half, the host that
					// crashed or lost its link, is caught by the staleness sweep in LANAPI::update();
					// both have to suppress or the browser is only clean on whichever path was taken.
					// This one usually needs no help - a host that leaves deliberately sends its own
					// GXUNAD and the relay delists at once - but that is the host's datagram, sent on
					// the host's socket, and it is not guaranteed to arrive. When it is lost, this is
					// the only evidence THIS client has that the game is dead, and it is direct.
					if (m_transport != NULL && m_transport->isRelayEnabled())
						Transport::suppressRoomListing(m_transport->getRelayRoom());

					OnHostLeave();
					removeGame(m_currentGame);
					delete m_currentGame;
					m_currentGame = nullptr;

					/// @todo re-add myself to lobby?  Or just keep me there all the time?  If we send a LOBBY_ANNOUNCE things'll work out...
					LANPlayer *lanPlayer = LookupPlayer(m_localIP);
					if (!lanPlayer)
					{
						lanPlayer = NEW LANPlayer;
						lanPlayer->setIP(m_localIP);
					}
					else
					{
						removePlayer(lanPlayer);
					}
					lanPlayer->setName(UnicodeString(m_name));
					lanPlayer->setHost(m_hostName);
					lanPlayer->setLogin(m_userName);
					lanPlayer->setLastHeard(timeGetTime());
					addPlayer(lanPlayer);

				}
				else
				{
					// GeneralsX: An admin overflow seat goes back to CLOSED: it was a slot the host had closed (or the map's
					// own capacity had), and reopening it would hand the next ordinary joiner a seat the host never offered (jfs
					// r3; it outranks r1's reopen-when-the-map-has-room: after a map change the host opens it in the player box). Read
					// before endHostSeat forgets it; host only (a guest has none).
					const Bool overflowEnds = AmIHost() && m_hostSeatObserverOnly[player];
					if (AmIHost())
					{
						// remove the deadbeat
						endRemovedHostSeats();				// GeneralsX: a seat the host took away already ended as a kick
						LANGameSlot slot;
						slot.setState(overflowEnds ? SLOT_CLOSED : SLOT_OPEN);
						m_currentGame->setSlot( player, slot );
						endHostSeat( player, FALSE );		// GeneralsX: nor can the join that took it seat it again
					}
					// GeneralsX: A remote leave is never ours (update() drops our own
					// datagrams), but OnPlayerLeave reads our own name as "we are leaving" - and the name is the
					// packet's, so a seated peer naming the host would make the host walk out of its own game.
					// Its other branch does not use the name; a leave that names us is simply not
					// passed on (the options sent below still tell the room). The packet's name stays otherwise: a
					// guest's /nick does not reach the host's copy of its slot (on the slot-name version).
					// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
					const UnicodeString leaverName(GetWindowsWideCharFieldAsWchar(msg->name));
					if (m_name.compare(leaverName) != 0)
					{
						OnPlayerLeave(leaverName);
					}
					else if (AmIHost())
					{
						// What OnPlayerLeave does for anybody else's leave (LANAPICallbacks.cpp): the room gets a
						// fresh slot list now (- an honest guest renamed to our name must still be seen to go).
						m_lastResendTime = 0;
						lanUpdateSlotList();
						RequestGameOptions( GenerateGameOptionsString(), true );
					}
					m_currentGame->getLANSlot(player)->setState(overflowEnds ? SLOT_CLOSED : SLOT_OPEN);
					m_currentGame->resetAccepted();
					m_seatSetupIP[player] = 0;	// GeneralsX lobby-start-0981f: the seat's ack leaves with its human
					RequestGameOptions(GenerateGameOptionsString(), false, senderIP);
					//m_currentGame->endGame();
				}
				break;
			}
			DEBUG_ASSERTCRASH(player < MAX_SLOTS, ("Didn't find player!"));
		}
	}
	else if (m_inLobby)
	{
		// Look for dissappearing games
		LANGameInfo *game = m_games;
		while (game)
		{
			// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
			// GeneralsX: Only the game's own host takes its listing down; any peer could
			// delete any row by naming it, then announce that name itself.
			if (game->getName().compare(GetWindowsWideCharFieldAsWchar(msg->GameToLeave.gameName)) == 0
				&& game->getIP(0) == senderIP)
			{
				removeGame(game);
				delete game;
				OnGameList(m_games);
				break;
			}
			game = game->getNext();
		}
	}
}

void LANAPI::handleRequestLobbyLeave( LANMessage *msg, UnsignedInt senderIP )
{
	if (m_inLobby)
	{
		LANPlayer *player = m_lobbyPlayers;
		while (player)
		{
			if (player->getIP() == senderIP)
			{
				removePlayer(player);
				delete player;
				OnPlayerList(m_lobbyPlayers);
				break;
			}
			player = player->getNext();
		}
	}
}

void LANAPI::handleSetAccept( LANMessage *msg, UnsignedInt senderIP )
{
	if (!m_inLobby && m_currentGame && !m_currentGame->isGameInProgress())
	{
		int player;
		for (player = 0; player < MAX_SLOTS; ++player)
		{
			if (m_currentGame->getIP(player) == senderIP)
			{
				// GeneralsX: (lobby-start-0981f) THE HOST REMEMBERS EACH SEAT'S LAST ACK OF THE LOBBY AS IT
				// STOOD - setup and roster (gxStartRosterHashOf) in this start round - accept or confirmation; hostSeatHoldsCurrentSetup
				// judges it against the lobby as it stands when asked, so any later change voids it. Only a matching ack is kept: a
				// delayed old one cannot erase a current one (lobby-start). An observer's client confirms every slot list
				// by itself (handleGameOptions); a confirmation never touches the ready flag, and one that is behind gets the current
				// options back, like a stale accept below.
				const Bool rounded = (msg->Accept.roundTag == STARTROUND_WIRE_TAG);
				if (AmIHost() && senderIP != m_localIP && rounded && msg->Accept.setupTag == STARTSETUP_WIRE_TAG
					&& msg->Accept.round == m_startNonceCounter && msg->Accept.setupHash == gxStartRosterHashOf(*m_currentGame))
				{
					m_seatSetupIP[player] = senderIP;
					m_seatSetupHash[player] = msg->Accept.setupHash;
					m_seatSetupRound[player] = msg->Accept.round;
					// ...and its map availability WITH it, before anything can start on this ack (LANAPI.h Accept.hasMap)
					if (m_currentGame->getLANSlot(player)->hasMap() != (msg->Accept.hasMap != 0))
						OnHasMap(senderIP, msg->Accept.hasMap != 0);
				}
				if (rounded && msg->Accept.confirmOnly == 1)
				{
					// at most once a second per seat: a confirmation that cannot match (a copy that hashes otherwise until the map
					// arrives) must not ping-pong options and confirmations at the speed of the network
					static UnsignedInt s_resentAt[MAX_SLOTS] = { 0 };
					const UnsignedInt now = timeGetTime();
					if (AmIHost() && senderIP != m_localIP && !hostSeatHoldsCurrentSetup(player) && (now - s_resentAt[player]) >= 1000)
					{
						s_resentAt[player] = now;
						fprintf(stderr, "[LAN] setup confirmation from slot %d for setup %08X round %u is behind this lobby (%08X round %u) - sent it the current options\n",
							player, (unsigned)msg->Accept.setupHash, (unsigned)msg->Accept.round, (unsigned)gxStartRosterHashOf(*m_currentGame),
							(unsigned)m_startNonceCounter);
						fflush(stderr);
						RequestGameOptions(GenerateGameOptionsString(), false, senderIP);
					}
					break;
				}
				// GeneralsX: (desync-commander-1123 H2) AN ACCEPT COUNTS ONLY FOR THE SETUP THE HOST
				// HOLDS NOW. MSG_SET_ACCEPT used to name no setup, so an accept sent before the host's last change (a team,
				// a start spot, the cash) that arrived after it counted for the new setup; a joiner that also lost that
				// options packet then started a different game and the first CRC check split the match
				// (net-kill-gates.sh stale-options). Dropped here, and the joiner is sent the options it is missing; its
				// next accept, on the current setup, counts.
				// GeneralsX: (lobby-start-0981f) ...AND ONLY FOR THE CURRENT START ROUND: a start that
				// only transferred the map resets every accept under the same setup, so an accept sent before it and still in
				// flight would count for the second start without its player readying again (net-kill-gates.sh
				// transfer-stale-accept). The round is the newest start nonce: ours, the one the joiner took.
				if (msg->Accept.isAccepted && AmIHost() && senderIP != m_localIP)
				{
					const UnsignedInt mine = gxStartRosterHashOf(*m_currentGame);	// lobby-start-0981f: setup AND roster
					const Bool tagged = (msg->Accept.setupTag == STARTSETUP_WIRE_TAG);
					const UnsignedInt round = rounded ? msg->Accept.round : ~m_startNonceCounter;
#if defined(GX_TEST_INSTRUMENTS)
					// GX_TEST_COUNT_STALE_ACCEPTS=1 - a TEST INSTRUMENT: this check off, so stale-options-forced proves the
					// joiner's own refusal at the start (handleGameStart) stands behind it.
					static const Bool s_countStale = getenv("GX_TEST_COUNT_STALE_ACCEPTS") != NULL;
#else
					const Bool s_countStale = FALSE;
#endif
					if ((!tagged || msg->Accept.setupHash != mine || round != m_startNonceCounter) && !s_countStale)
					{
						fprintf(stderr, "[LAN] accept from slot %d for setup %08X round %u dropped: this lobby's setup is %08X round %u - sent it the current options\n",
							player, tagged ? (unsigned)msg->Accept.setupHash : 0u, (unsigned)round, (unsigned)mine, (unsigned)m_startNonceCounter);
						fflush(stderr);
						RequestGameOptions(GenerateGameOptionsString(), false, senderIP);
						break;
					}
				}
				OnAccept(senderIP, msg->Accept.isAccepted);
				break;
			}
		}
	}
}

void LANAPI::handleHasMap( LANMessage *msg, UnsignedInt senderIP )
{
	if (!m_inLobby && m_currentGame)
	{
		CRC mapNameCRC;
//	mapNameCRC.computeCRC(m_currentGame->getMap().str(), m_currentGame->getMap().getLength());
		AsciiString portableMapName = TheGameState->realMapPathToPortableMapPath(m_currentGame->getMap());
		mapNameCRC.computeCRC(portableMapName.str(), portableMapName.getLength());
		if (mapNameCRC.get() != msg->MapStatus.mapCRC)
		{
			// GeneralsX: This drop is logged because it is the
			// leading suspect for "the announce arrived and the host still started alone": the
			// sender computes its CRC over a portable name for a file it may not HAVE, and the
			// conversion's documented fallback ships the raw path. A refused hasMap=false leaves
			// the slot at its default TRUE. Release-visible because the whole failure class is
			// invisible without it.
			fprintf(stderr, "[LAN] DROPPING map availability from %d.%d.%d.%d: their mapCRC=%08X"
				" ours=%08X (our portable='%s') hasMap=%d\n",
				PRINTF_IP_AS_4_INTS(senderIP), msg->MapStatus.mapCRC, mapNameCRC.get(),
				portableMapName.str(), (int)msg->MapStatus.hasMap);
			fflush(stderr);
			return;
		}

		int player;
		for (player = 0; player < MAX_SLOTS; ++player)
		{
			if (m_currentGame->getIP(player) == senderIP)
			{
				OnHasMap(senderIP, msg->MapStatus.hasMap);
				break;
			}
		}
	}
}

void LANAPI::handleChat( LANMessage *msg, UnsignedInt senderIP )
{
	if (m_inLobby)
	{
		LANPlayer *player;
		if((player=LookupPlayer(senderIP)) != nullptr)
		{
			// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
			OnChat(UnicodeString(player->getName()), player->getIP(), UnicodeString(GetWindowsWideCharFieldAsWchar(msg->Chat.message)), msg->Chat.chatType);
			player->setLastHeard(timeGetTime());
		}
	}
	else
	{
		// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
		if (LookupGame(UnicodeString(GetWindowsWideCharFieldAsWchar(msg->Chat.gameName))) != m_currentGame)
		{
			DEBUG_LOG(("Game '%ls' is not my game", msg->Chat.gameName));
			if (m_currentGame)
			{
				DEBUG_LOG(("Current game is '%ls'", m_currentGame->getName().str()));
			}
			return;
		}

		int player;
		for (player = 0; player < MAX_SLOTS; ++player)
		{
			if (m_currentGame && m_currentGame->getIP(player) == senderIP)
			{
				// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
				OnChat(UnicodeString(GetWindowsWideCharFieldAsWchar(msg->name)), m_currentGame->getIP(player), UnicodeString(GetWindowsWideCharFieldAsWchar(msg->Chat.message)), msg->Chat.chatType);
				break;
			}
		}
	}
}

void LANAPI::handleGameStart( LANMessage *msg, UnsignedInt senderIP )
{
	// GeneralsX: Deterministic loss forcing for the netem harness. The
	// natural rate of "both immediate start copies lost" is p-squared per start - too rare to
	// force economically with netem (15/15 baseline runs passed while the round-2 class sat at
	// ~1 in 8) - so the harness drops the first N starts HERE and the recovery machinery has to
	// prove itself against a certainty instead of a lottery ticket. Env-gated, zero cost off.
	static Int s_dropStarts = getenv("GX_TEST_DROP_STARTS") ? atoi(getenv("GX_TEST_DROP_STARTS")) : 0;
	if (s_dropStarts > 0)
	{
		--s_dropStarts;
		fprintf(stderr, "[LAN] TEST dropped Game Start (%d more to drop)\n", s_dropStarts);
		fflush(stderr);
		return;
	}

	// GeneralsX: A start from our room's host address must be for THIS room, checked before the nonce gate: a host that
	// recreated its LANAPI counts nonces from 1 again, so a delayed start from its previous room could pass this room's
	// floor. The id is drawn at RequestGameCreate and learned from the accept.
	if (!m_inLobby && m_currentGame && m_currentGame->getIP(0) == senderIP && msg->GameStart.roomId != m_roomId)
	{
		static Int s_roomLogged = 0;	// capped: the start burst re-sends it
		if (s_roomLogged < 8)
		{
			++s_roomLogged;
			fprintf(stderr, "[LAN] start nonce %u dropped: room %08x is not this room (%08x)\n",
				(unsigned)msg->GameStart.nonce, (unsigned)msg->GameStart.roomId, (unsigned)m_roomId);
			fflush(stderr);
		}
		return;
	}

	// Nonce dedupe first, unconditionally: the legacy duplicate gate below (!isGameInProgress) is disarmed after a
	// transfer-only round restores the lobby and during the drain-before-teardown epilogue. Serial ordering, not
	// equality: a delayed copy of start N can land after start N+1, so anything at or before the newest processed
	// nonce is stale. m_lastStartNonceProcessed resets to 0 on room entry; hosts never issue nonce 0.
	const Bool nonced = (msg->GameStart.nonceTag == STARTNONCE_WIRE_TAG && msg->GameStart.nonce != 0);
	if (nonced && m_lastStartNonceProcessed != 0
		&& (Int)(msg->GameStart.nonce - m_lastStartNonceProcessed) <= 0)
	{
		static Int s_staleLogged = 0;	// capped: every re-send of a processed start lands here too
		if (s_staleLogged < 8)
		{
			++s_staleLogged;
			fprintf(stderr, "[LAN] start nonce %u dropped as stale (newest processed %u)\n",
				(unsigned)msg->GameStart.nonce, (unsigned)m_lastStartNonceProcessed);
			fflush(stderr);
		}
		return;
	}

	if (!m_inLobby && m_currentGame && m_currentGame->getIP(0) == senderIP && !m_currentGame->isGameInProgress())
	{
		if (nonced)
		{
			fprintf(stderr, "[LAN] start nonce %u taken (newest processed before: %u)\n",
				(unsigned)msg->GameStart.nonce, (unsigned)m_lastStartNonceProcessed);
			fflush(stderr);
			m_lastStartNonceProcessed = msg->GameStart.nonce;
		}

		// GeneralsX: Adopt the host's camera height limits, and do it
		// HERE - after the nonce gate, so a re-sent start cannot re-latch, and before OnGameStart,
		// which is where the match begins and after which the seam refuses to change the pair.
		//
		// THE else CLEAR IS THE POINT, not tidiness. This message is authoritative in BOTH
		// directions: a host that says nothing must leave us on our own limits, even if we
		// adopted a pair from an earlier lobby's JOIN_ACCEPT. Without it, 'joined a host that
		// sets limits, left, joined one that does not' would silently keep the first host's
		// ceiling - a stale-state bug that would only ever show up on somebody else's machine.
		{
			Real hostCamMin = 0.0f;
			Real hostCamMax = 0.0f;
			if (GXHostCamWireRead(msg->GameStart.cam, &hostCamMin, &hostCamMax))
				GXHostCamera::setHostLimits(hostCamMin, hostCamMax);
			else
				GXHostCamera::clearHostLimits();
		}

		// GeneralsX: Adopt the host's relay-proven admin slots and keys from THIS message, for the
		// reason the camera pair is adopted here: every peer starts on the one mask the host stamped, never on a
		// lobby options string that may be stale. Adopting is not trusting - OnGameStart refuses to start unless a
		// fresh answer from our own relay says exactly this. An unstamped arm reads as no admin at all.
		m_gxStartAdminUnconfirmed = GXAdminWireRead(msg->GameStart.admin, *m_currentGame);

		// GeneralsX: HOST CHEATS - the start's word must be exactly our own lobby copy's: on with the very key it
		// announced ("HX=<key>"), or off. Anything else - our lobby never showed them, showed another key, or shows them
		// on while the start says off (a start delayed from an earlier match, or forged) - OnGameStart refuses.
		{
			unsigned char hostKey[32];
			const Bool hostCheats = GXHostCheatWireRead(msg->GameStart.hostCheat, hostKey);
			m_gxStartHostCheatsUnshown = gxHostCheatStartRefused(hostCheats == TRUE, hostKey,
				m_currentGame->getGxHostCheats() == TRUE, m_currentGame->getGxHostKey());
			if (!m_gxStartHostCheatsUnshown)
			{
				m_currentGame->setGxHostCheats(hostCheats);
				m_currentGame->setGxHostKey(hostCheats ? hostKey : nullptr);
			}
		}

		// GeneralsX: PRO RULES - the start's mask, adopted for the reason the camera pair is: every peer starts on the one
		// the host stamped, never on a lobby options string that may be stale (pro-rules plan r1). Said once when it
		// differs from what this lobby showed, so a player is never surprised silently.
		{
			// only the rules this build knows (a forged or garbled stamp cannot put an unknown bit into the CRC)
			const UnsignedInt startRules = GXProRulesWireRead(msg->GameStart.proRules) & GXProRules::ALL;
			if (startRules != m_currentGame->getGxProRules())
			{
				fprintf(stderr, "[GXPRORULES] start: the host's rules %X differ from this lobby's %X - starting on the host's\n",
					startRules, m_currentGame->getGxProRules());
				fflush(stderr);
				m_currentGame->setGxProRules(startRules);
			}
		}

		// GeneralsX: (lobby-start-0981f) WHO STILL LACKS THE MAP is the host's word, not this copy's:
		// every peer decides from the seats' has-map flags whether this start only transfers the map, and a joiner that missed
		// one announcement would play while the others transfer (lobby-start). Not in the setup hash.
		if (msg->GameStart.transferTag == STARTXFER_WIRE_TAG)
		{
			for (Int i = 1; i < MAX_SLOTS; ++i)
			{
				GameSlot *slot = m_currentGame->getSlot(i);
				const Bool lacks = (msg->GameStart.transferMask & gxSlotBit(i)) != 0;
				if (slot != nullptr && slot->isHuman() && slot->hasMap() == lacks)
				{
					fprintf(stderr, "[LAN] start: the host says slot %d %s the map, this lobby copy said otherwise - taking the host's word\n",
						i, lacks ? "lacks" : "has");
					fflush(stderr);
					slot->setMapAvailability(!lacks);
				}
			}
		}

		// GeneralsX: (desync-commander-1123 H2) The start names the setup it starts; a lobby copy that
		// hashes otherwise is stale and OnGameStart refuses rather than desync everyone at the first CRC check.
		m_gxStartSetupStale = (msg->GameStart.setupTag != STARTSETUP_WIRE_TAG)
			|| (msg->GameStart.setupHash != gxStartSetupHashOf(*m_currentGame));
		if (m_gxStartSetupStale)
		{
			fprintf(stderr, "[LAN] the start is for setup %08X, this lobby copy is %08X - refusing it (stale lobby options)\n",
				(unsigned)msg->GameStart.setupHash, (unsigned)gxStartSetupHashOf(*m_currentGame));
			fflush(stderr);
		}
#if defined(GX_TEST_INSTRUMENTS)
		// GX_TEST_START_STALE_OK=1 - a TEST INSTRUMENT (desync-autosend-part2): start on the stale copy anyway. With the host's
		// GX_TEST_COUNT_STALE_ACCEPTS both H2 layers are off, so net-kill-gates.sh stale-options-desync makes the real desync
		// the out-of-sync report is written for (DesyncReport.cpp).
		if (m_gxStartSetupStale && getenv("GX_TEST_START_STALE_OK") != NULL)
		{
			fprintf(stderr, "[GXFORGE] starting on stale lobby options anyway (GX_TEST_START_STALE_OK)\n");
			fflush(stderr);
			m_gxStartSetupStale = FALSE;
		}
		// GX_TEST_START_OPTIONS_TRACE=1: net-kill-gates.sh stale-options compares this with the host's options at its start.
		if (getenv("GX_TEST_START_OPTIONS_TRACE") != NULL)
		{
			fprintf(stderr, "[LAN] TEST starting on options: %s\n", GameInfoToAsciiString(m_currentGame).str());
			fflush(stderr);
		}
#endif
		OnGameStart();
	}
}

void LANAPI::handleGameStartTimer( LANMessage *msg, UnsignedInt senderIP )
{
	if (!m_inLobby && m_currentGame && m_currentGame->getIP(0) == senderIP && !m_currentGame->isGameInProgress())
	{
		// GeneralsX: remember what the host said, for isStartUnderWay. A tick (seconds > 0) or a forced start (-60..-1 s left
		// to accept) holds until the next one is overdue - the host sends both once a second, so one lost packet is covered and
		// a lost or late cancel shuts nobody out for longer - and 0 calls it off. Anything below -60 is not a notice.
		const Int seconds = msg->StartTimer.seconds;
		if (seconds < -60)
			return;
		if (seconds == 0)
			m_gxStartHeardUntil = 0;
		else
		{
			m_gxStartHeardUntil = timeGetTime() + GX_START_HEARD_MS;
			if (m_gxStartHeardUntil == 0)
				m_gxStartHeardUntil = 1;	// 0 means none
		}
		// a forced start's own deadline, so every joiner (one who arrived late or lost a packet too) can say how long is left
		m_gxForceEnd = seconds < 0 ? timeGetTime() + (UnsignedInt)-seconds * 1000u : 0;
		if (seconds < 0 && m_gxForceEnd == 0)
			m_gxForceEnd = 1;
		if (seconds > 0)
			OnGameStartTimer(seconds);
	}
}

void LANAPI::handleGameOptions( LANMessage *msg, UnsignedInt senderIP )
{
	if (!m_inLobby && m_currentGame && !m_currentGame->isGameInProgress())
	{
#if defined(GX_TEST_INSTRUMENTS)
		// GX_TEST_STALE_OPTIONS=1 - a TEST INSTRUMENT (net-kill-gates.sh stale-options): once this joiner holds an accepted
		// seat, every later options packet from the host is lost, while HeadlessMatch keeps its accept going out - the
		// accept that crosses the host's last change on the wire, and that change never arriving.
		static const Bool s_staleOptions = getenv("GX_TEST_STALE_OPTIONS") != NULL;
		const Int localSlot = m_currentGame->getLocalSlotNum();
		// GX_TEST_STALE_OPTIONS_MAX=N: only the first N are lost (stale-options-recover), then the joiner hears the host again.
		static const Int s_staleMax = getenv("GX_TEST_STALE_OPTIONS_MAX") != NULL ? atoi(getenv("GX_TEST_STALE_OPTIONS_MAX")) : -1;
		static Int s_dropped = 0;
		if (s_staleOptions && !AmIHost() && senderIP == m_currentGame->getIP(0) && localSlot > 0 && (s_staleMax < 0 || s_dropped < s_staleMax)
			&& m_currentGame->getLANSlot(localSlot) != NULL && m_currentGame->getLANSlot(localSlot)->isAccepted())
		{
			const char *pr = strstr(msg->GameOptions.options, ";PR=");	// net-kill-gates.sh stale-pro-rules: which rules C lost
			fprintf(stderr, "[LAN] TEST dropped host options #%d (PR=%.*s): %.160s\n", ++s_dropped, pr ? (int)strcspn(pr + 4, ";") : 1,
				pr ? pr + 4 : "-", msg->GameOptions.options);
			fflush(stderr);
			return;
		}
#endif
		int player;
		for (player = 0; player < MAX_SLOTS; ++player)
		{
			if (m_currentGame->getIP(player) == senderIP)
			{
				OnGameOptions(senderIP, player, AsciiString(msg->GameOptions.options));
				// GeneralsX: (lobby-start-0981f) AN OBSERVER CONFIRMS EVERY SLOT LIST THE HOST SENDS, by
				// itself: it has nothing to choose, so the host must not wait for it to press Accept (an admin overflow observer
				// who never did held the standing host's start) - and must not start it on a setup it never saw either.
				if (player == 0 && !AmIHost() && m_currentGame != nullptr && !m_currentGame->isGameInProgress())
				{
					const Int me = m_currentGame->getLocalSlotNum();
					const GameSlot *mine = (me > 0) ? m_currentGame->getConstSlot(me) : nullptr;
					if (mine != nullptr && mine->getPlayerTemplate() == PLAYERTEMPLATE_OBSERVER)
						RequestSetupConfirm();
				}
				break;
			}
		}
	}
}

void LANAPI::handleInActive(LANMessage *msg, UnsignedInt senderIP) {
	if (m_inLobby || (m_currentGame == nullptr) || (m_currentGame->isGameInProgress())) {
		return;
	}

	// check to see if we are the host of this game.
	if (m_currentGame->amIHost() == FALSE) {
		return;
	}

	UnicodeString playerName;
	// GeneralsX: Wrap WideCharWindows with GetWindowsWideCharFieldAsWchar (fighter19 pattern)
	playerName = UnicodeString(GetWindowsWideCharFieldAsWchar(msg->name));

	Int slotNum = m_currentGame->getSlotNum(playerName);
	if (slotNum < 0)
		return;
	GameSlot *slot = m_currentGame->getSlot(slotNum);
	if (slot == nullptr) {
		return;
	}

	if (senderIP != slot->getIP()) {
		return;
	}

	// don't want to unaccept the host, that's silly.  They can't hit start alt-tabbed anyways.
	if (senderIP == GetLocalIP()) {
		return;
	}

	// only unaccept if the timer hasn't started yet.
	if (m_gameStartTime != 0) {
		return;
	}

	slot->unAccept();
	AsciiString options = GenerateGameOptionsString();
	RequestGameOptions(options, FALSE);
	lanUpdateSlotList();
}

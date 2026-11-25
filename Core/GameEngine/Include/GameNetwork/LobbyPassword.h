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

// Password-protected lobbies. The password never leaves the typing machine; the host keeps only salt and verifier:
//   verifier = trunc16( SHA-256( "GXLOBBYPW/1" | salt_be32 | password ) )
//   response = trunc16( SHA-256( "GXLOBBYRS/1" | verifier | challenge_be32 ) )
// The challenge is consumed by its first answer, right or wrong, so a captured join cannot be replayed. SHA-256, not invertible FNV or CRC.

#pragma once

// BaseTypeCore.h rather than BaseType.h: this header is pulled into LANAPI.h, and everything
// needed here (Int/UnsignedInt/UnsignedByte/Bool) is in the core file. The full BaseType.h drags
// in Lib/trig.h, which is one of this fork's documented simulation-math divergences and has no
// business being reachable from a lobby credential header.
#include "Lib/BaseTypeCore.h"

/// Bytes of SHA-256 output kept for a verifier or a response. 128 bits is far past what a lobby
/// needs and keeps the appended wire fields inside the union's existing dead space.
enum { LOBBYPW_DIGEST_BYTES = 16 };

/// How many outstanding challenges a host remembers, and how many of them one address may hold: a joiner's 1 Hz re-send
/// can draw a second and a third refusal before its answer to the first arrives, and all three must stay good (
/// join-hardening r2). An address at its share is re-sent its newest (join-hardening r4). The ring holds every address's full share
/// for the largest relay room (relay.js MEMBERS_PER_ROOM = 34 addresses, 3 each = 102), so nobody's live challenge is
/// ever evicted by others (join-hardening r3); plain LAN, unbounded in theory, is a local network.
enum { LOBBYPW_CHALLENGE_RING = 128, LOBBYPW_CHALLENGES_PER_ADDRESS = 3 };

/// Draws one challenge gets at most: a generator that keeps giving 0 or a value already held refuses that join, never
/// holds the host's lobby loop (join-hardening).
enum { LOBBYPW_CHALLENGE_DRAWS = 8 };

/// A challenge older than this is refused even if it is still in the ring, so a packet captured
/// and held cannot be used later. Milliseconds.
enum { LOBBYPW_CHALLENGE_LIFETIME_MS = 120000 };

/// Raw SHA-256. `out` receives 32 bytes.
void LobbyPasswordSha256( const void *data, UnsignedInt len, UnsignedByte *out32 );

// The compression function and initial state, exported so the per-packet HMAC in Transport can reuse this code:
// a caller with a long-lived key compresses the fixed ipad/opad blocks once and keeps the states.
// state is LOBBYPW_SHA256_STATE_WORDS words, block exactly LOBBYPW_SHA256_BLOCK_BYTES bytes; neither is checked.
// Padding and big-endian output are the caller job; LobbyPasswordSha256 is the safe entry point.
enum { LOBBYPW_SHA256_BLOCK_BYTES = 64, LOBBYPW_SHA256_STATE_WORDS = 8 };
extern const UnsignedInt LOBBYPW_SHA256_IV[LOBBYPW_SHA256_STATE_WORDS];
void LobbyPasswordSha256Block( UnsignedInt *state, const UnsignedByte *block );

/// verifier = trunc16( SHA-256( "GXLOBBYPW/1" | salt_be32 | password ) ).
/// `password` is NUL terminated and may be empty; an empty password still produces a verifier,
/// so "the password is the empty string" and "there is no password" stay distinguishable at the
/// caller rather than here.
void LobbyPasswordVerifier( UnsignedInt salt, const char *password, UnsignedByte *outDigest );

/// response = trunc16( SHA-256( "GXLOBBYRS/1" | verifier | challenge_be32 ) ).
void LobbyPasswordResponse( const UnsignedByte *verifier, UnsignedInt challenge, UnsignedByte *outDigest );

/// Constant-time compare of two LOBBYPW_DIGEST_BYTES buffers. Constant time is not load-bearing
/// against a network attacker at this scale, but a variable-time memcmp on a secret is the kind
/// of thing that gets copied into somewhere it does matter.
Bool LobbyPasswordEqual( const UnsignedByte *a, const UnsignedByte *b );

/// A non-simulation random 32-bit value for salts and challenges.
///
/// DELIBERATELY NOT GameLogicRandomValue: that generator is part of the lockstep simulation and
/// drawing from it out of a lobby handler would desync every peer. This is a SHA-256 chained
/// state seeded from wall clock, a monotonically increasing counter and a stack address, which is
/// not a CSPRNG and is not claimed to be one - it only has to make a salt unguessable in advance
/// and a challenge non-repeating.
UnsignedInt LobbyPasswordRandom( void );

// GeneralsX: THE ADMIN BYPASS. A signed-in admin joins a passworded game without its password, on the RELAY's word:
// its fresh, nonce-tied GXAKR answer names the joiner's relay address (relay.js gxLiveAdmin - the signed moderation
// document's admin list, not banned; moderators are never in it). Nothing the joiner sends asks for it or proves it,
// so there is nothing to copy. The host tells the room ("Admin <name> joined without the password.").

/// The relay's word on one joiner, as the host can have it right now.
enum LobbyAdminAnswer
{
	LOBBYPW_ADMIN_NO,		///< not an admin, or nothing to ask (no relay, not relay-delivered, no answer)
	LOBBYPW_ADMIN_YES,		///< an answer asked for now names it
	LOBBYPW_ADMIN_LATER		///< the relay was asked inside the window: no decision now (see LobbyAdminAsks)
};

/// What the host's password gate decided, in the order it decides: a right answer, then the relay's admin answer.
enum LobbyPwGate
{
	LOBBYPW_GATE_OPEN,		///< the password was answered: admitted as anyone is
	LOBBYPW_GATE_ADMIN,		///< no right answer, but the relay names this joiner an admin: admitted, and the room told
	LOBBYPW_GATE_NEEDS,		///< nothing offered: RET_NEEDS_PASSWORD, the honest first knock
	LOBBYPW_GATE_BAD,		///< a wrong answer: RET_BAD_PASSWORD
	LOBBYPW_GATE_DEFER		///< no reply at all: the joiner re-sends the same request every second until answered
};

/// Both questions are asked lazily and only when they matter: checking an answer consumes its challenge, and asking
/// the relay is a round trip.
///
/// Only a knock that CLAIMS admin (LOBBYPW_ADMIN_TAG: no password, "check me") asks the relay. Every other knock is
/// decided at once, so a flood of claims - each one a relay ask, served in line (LobbyAdminAsks) - can delay only
/// claimants, never an ordinary joiner's NEEDS_PASSWORD. The claim is the joiner's word and proves
/// nothing: the relay's answer still decides.
template <class Answered, class RelayProvesAdmin>
inline LobbyPwGate LobbyPasswordGate( Bool offered, Bool claimsAdmin, Answered answered, RelayProvesAdmin relayProvesAdmin )
{
	if (offered && answered())
		return LOBBYPW_GATE_OPEN;
	if (!claimsAdmin)
		return offered ? LOBBYPW_GATE_BAD : LOBBYPW_GATE_NEEDS;
	switch (relayProvesAdmin())
	{
		case LOBBYPW_ADMIN_YES:		return LOBBYPW_GATE_ADMIN;
		case LOBBYPW_ADMIN_LATER:	return LOBBYPW_GATE_DEFER;
		default:					return offered ? LOBBYPW_GATE_BAD : LOBBYPW_GATE_NEEDS;
	}
}

// GeneralsX: THE ADMIN OVERFLOW SEAT. A game with no open human slot that has not started seats a joiner the
// relay names an admin - the same proof as the password bypass, asked only for a knock that claims it - as an OBSERVER in
// a slot no human holds, so nobody's seat, team or start position moves. Everyone else is told the game is full.
enum LobbyFullStep
{
	LOBBYPW_FULL_REFUSE,	///< RET_GAME_FULL
	LOBBYPW_FULL_SEAT,		///< seat it as an observer in a free slot, and tell the room
	LOBBYPW_FULL_DEFER		///< no reply at all: the joiner re-sends the same request every second until answered
};

/// `seatFree`: a slot below MAX_HUMAN_SLOTS holds nobody. `provenAlready`: the password gate's relay answer for THIS request
/// named the joiner (one request, one ask). The relay is asked only when its answer could seat somebody.
template <class RelayProvesAdmin>
inline LobbyFullStep LobbyFullGate( Bool seatFree, Bool provenAlready, Bool claimsAdmin, RelayProvesAdmin relayProvesAdmin )
{
	if (!seatFree)
		return LOBBYPW_FULL_REFUSE;
	if (provenAlready)
		return LOBBYPW_FULL_SEAT;
	if (!claimsAdmin)
		return LOBBYPW_FULL_REFUSE;
	switch (relayProvesAdmin())
	{
		case LOBBYPW_ADMIN_YES:		return LOBBYPW_FULL_SEAT;
		case LOBBYPW_ADMIN_LATER:	return LOBBYPW_FULL_DEFER;
		default:					return LOBBYPW_FULL_REFUSE;
	}
}

/// A knock at a protected game without a right answer asks the relay, and the host's lobby loop waits for the answer, so
/// the relay is asked at most once per window - one bounded wait, however many knocks are queued. A deferred joiner that
/// has not re-sent for LOBBYPW_ADMIN_GONE_MS (it re-sends every second) has given up. Milliseconds.
enum { LOBBYPW_ADMIN_ASK_EVERY_MS = 1000, LOBBYPW_ADMIN_WAIT_MS = 750, LOBBYPW_ADMIN_GONE_MS = 2500 };

/// The window since the last ask is over. Unsigned subtraction, so it is right across the timeGetTime wrap; whether
/// anything was asked at all is the caller's separate flag (no sentinel value of the clock).
inline Bool LobbyPasswordAdminAskDue( UnsignedInt lastAskMs, UnsignedInt now )
{
	return (UnsignedInt)(now - lastAskMs) >= (UnsignedInt)LOBBYPW_ADMIN_ASK_EVERY_MS;
}

/// What the host does before granting the bypass.
enum LobbyAdminPlan
{
	LOBBYPW_ADMIN_REFUSE,	///< no bypass, and no ask
	LOBBYPW_ADMIN_DEFER,	///< no decision now: no reply, and the joiner's next re-send is judged afresh
	LOBBYPW_ADMIN_ASK		///< ask the relay now, and decide on that answer alone
};

/// The host's relay asks: at most one per window, served first come first served.
///
/// plan(): `viaRelay` - the relay delivered the request, so its source address is the relay's attribution; a direct
/// datagram's is proven by a pair key, and an address's previous holder keeps its old key for a while. An answer already
/// held is never used: a "yes" may be stale (the address may have changed hands since), a "no" may predate an admin who
/// has just arrived. So a request that cannot be asked about now waits (DEFER) for the joiner's next re-send - and waits
/// in line: when the window is over, the address that has waited longest is asked about first, so a joiner knocking
/// non-stop cannot take every window from one that re-sends once a second.
struct LobbyAdminAsks
{
	enum { WAITERS = 16 };

	Bool			asked;					///< anything asked yet
	UnsignedInt		askedMs;				///< when the last ask began
	UnsignedInt		waitIP[WAITERS];		///< deferred addresses, 0 = free
	UnsignedInt		waitSinceMs[WAITERS];	///< when each was first deferred: its place in line
	UnsignedInt		waitSeenMs[WAITERS];	///< when each was last heard

	void reset()
	{
		asked = FALSE;
		askedMs = 0;
		for (Int i = 0; i < WAITERS; ++i)
			waitIP[i] = waitSinceMs[i] = waitSeenMs[i] = 0;
	}

	LobbyAdminPlan plan( UnsignedInt vip, Bool viaRelay, UnsignedInt now )
	{
		if (!viaRelay || vip == 0)
			return LOBBYPW_ADMIN_REFUSE;
		Int mine = -1, oldest = -1, freeSlot = -1;
		for (Int i = 0; i < WAITERS; ++i)
		{
			if (waitIP[i] != 0 && (UnsignedInt)(now - waitSeenMs[i]) > (UnsignedInt)LOBBYPW_ADMIN_GONE_MS)
				waitIP[i] = 0;				// stopped re-sending: gave up
			if (waitIP[i] == 0)
			{
				if (freeSlot < 0)
					freeSlot = i;
				continue;
			}
			if (waitIP[i] == vip)
				mine = i;
			if (oldest < 0 || (Int)(waitSinceMs[i] - waitSinceMs[oldest]) < 0)
				oldest = i;
		}
		const Bool windowOver = !asked || LobbyPasswordAdminAskDue(askedMs, now);
		if (windowOver && (oldest < 0 || oldest == mine))
		{
			if (mine >= 0)
				waitIP[mine] = 0;
			asked = TRUE;
			askedMs = now;
			return LOBBYPW_ADMIN_ASK;
		}
		if (mine < 0 && freeSlot >= 0)
		{
			mine = freeSlot;
			waitIP[mine] = vip;
			waitSinceMs[mine] = now;
		}
		if (mine >= 0)
			waitSeenMs[mine] = now;
		return LOBBYPW_ADMIN_DEFER;
	}
};


/// How long after a seat was accepted a byte-identical re-send of the request that seated it still counts as that
/// request. The joiner re-sends an unanswered join once a second until its 5 s action expires, so twice that covers
/// a lost accept; a copy held longer (to use after the holder crashes) is not it. Milliseconds.
enum { LOBBYPW_RESEND_MS = 10000 };

/// How many requests that won one seat it remembers: a joiner answers up to LOBBYPW_JOIN_ANSWERS challenges in one join,
/// the host can take them in any order, and the one the joiner keeps re-sending is whichever it built last.
enum { LOBBYPW_SEAT_PROOFS = 2 * LOBBYPW_CHALLENGES_PER_ADDRESS };

/// FOLLOWUP item 2: the requests that won a seat at a password game with a right answer, so the host's re-accept fast
/// path can tell OUR LOST ACCEPT (the joiner re-sends that request byte for byte, and its challenge is already
/// consumed) from anything else at the same address and name - which, after a crash, the relay can hand to someone
/// else behind the same public IP. Anything else must pass every gate again (LANAPI::handleRequestJoin). Kept as a
/// digest of the WHOLE request, so a copy with any field changed (a build identity, say) is not it. Every right answer
/// that seated or re-seated it is kept, not just the last: answers taken out of order must not void the one the joiner
/// re-sends.
struct LobbySeatProof
{
	Bool			armed[LOBBYPW_SEAT_PROOFS];								///< a right answer seated it, inside the window
	UnsignedByte	request[LOBBYPW_SEAT_PROOFS][LOBBYPW_DIGEST_BYTES];		///< digest of that request
	UnsignedInt		atMs[LOBBYPW_SEAT_PROOFS];								///< when it was accepted

	void clear()
	{
		for (Int k = 0; k < LOBBYPW_SEAT_PROOFS; ++k)
			drop(k);
	}

	Bool any() const
	{
		for (Int k = 0; k < LOBBYPW_SEAT_PROOFS; ++k)
			if (armed[k])
				return TRUE;
		return FALSE;
	}

	/// The same request again restarts its window; a new one takes a free entry, else the oldest.
	void remember( const UnsignedByte *digest, UnsignedInt now )
	{
		Int at = -1;
		for (Int k = 0; k < LOBBYPW_SEAT_PROOFS && at < 0; ++k)
			if (armed[k] && LobbyPasswordEqual(digest, request[k]))
				at = k;
		for (Int k = 0; k < LOBBYPW_SEAT_PROOFS && at < 0; ++k)
			if (!armed[k])
				at = k;
		if (at < 0)
		{
			at = 0;
			for (Int k = 1; k < LOBBYPW_SEAT_PROOFS; ++k)
				if ((UnsignedInt)(now - atMs[k]) > (UnsignedInt)(now - atMs[at]))
					at = k;
		}
		armed[at] = TRUE;
		atMs[at] = now;
		for (Int i = 0; i < LOBBYPW_DIGEST_BYTES; ++i)
			request[at][i] = digest[i];
	}

	/// Retired once the window is over, every frame (LANAPI::update). `now` must be read after every proof it judges was
	/// made - LANAPI::update reads it after the frame's joins, so a slow frame never retires a fresh one (
	/// join-hardening r4). Unsigned, as resent(): so no gap between sweeps, the 49.7-day wrap included, can keep an old
	/// one until it reads as new again.
	void expire( UnsignedInt now )
	{
		for (Int k = 0; k < LOBBYPW_SEAT_PROOFS; ++k)
			if (armed[k] && (UnsignedInt)(now - atMs[k]) > (UnsignedInt)LOBBYPW_RESEND_MS)
				drop(k);
	}

	/// A request that seated it, re-sent inside the window.
	Bool resent( const UnsignedByte *digest, UnsignedInt now ) const
	{
		for (Int k = 0; k < LOBBYPW_SEAT_PROOFS; ++k)
			if (armed[k] && (UnsignedInt)(now - atMs[k]) <= (UnsignedInt)LOBBYPW_RESEND_MS && LobbyPasswordEqual(digest, request[k]))
				return TRUE;
		return FALSE;
	}

	void drop( Int k )
	{
		armed[k] = FALSE;
		atMs[k] = 0;
		for (Int i = 0; i < LOBBYPW_DIGEST_BYTES; ++i)
			request[k][i] = 0;
	}
};

/// The host's outstanding password challenges: each bound to the address it was sent to (only that address may answer
/// it), single use, LOBBYPW_CHALLENGE_LIFETIME_MS at most, LOBBYPW_CHALLENGES_PER_ADDRESS per address.
struct LobbyChallengeRing
{
	UnsignedInt		challenge[LOBBYPW_CHALLENGE_RING];	///< 0 = free
	UnsignedInt		atMs[LOBBYPW_CHALLENGE_RING];
	UnsignedInt		ip[LOBBYPW_CHALLENGE_RING];
	UnsignedInt		seq[LOBBYPW_CHALLENGE_RING];		///< issue order: "oldest" never depends on two issues' clock ticks
	UnsignedInt		nextSeq;

	void reset()
	{
		for (Int i = 0; i < LOBBYPW_CHALLENGE_RING; ++i)
			challenge[i] = atMs[i] = ip[i] = seq[i] = 0;
		nextSeq = 0;
	}

	/// The challenge to send `to`. An address holding its share of live ones is re-sent its newest, and nothing is replaced:
	/// its own knocks (a first one and its 1 Hz re-sends can all arrive before the first challenge gets back) must never void
	/// the one it is answering (join-hardening r4) - while that newest has half its life left. An older share is
	/// renewed instead, a fresh draw over its own oldest, so an offer delayed in flight never arrives expired; a join's own
	/// challenges are all minutes younger. Otherwise a fresh draw into a free (or expired)
	/// entry, else over the oldest; expired entries count for nothing. 0 when LOBBYPW_CHALLENGE_DRAWS draws gave
	/// nothing usable.
	template <class Draw>
	UnsignedInt issue( UnsignedInt to, UnsignedInt now, Draw draw )
	{
		expire(now);
		Int mine = 0, myNewest = -1, myOldest = -1, freeAt = -1, oldest = -1;
		for (Int i = 0; i < LOBBYPW_CHALLENGE_RING; ++i)
		{
			if (challenge[i] == 0)
			{
				if (freeAt < 0)
					freeAt = i;
				continue;
			}
			if (oldest < 0 || (Int)(seq[i] - seq[oldest]) < 0)
				oldest = i;
			if (ip[i] == to)
			{
				++mine;
				if (myNewest < 0 || (Int)(seq[i] - seq[myNewest]) > 0)
					myNewest = i;
				if (myOldest < 0 || (Int)(seq[i] - seq[myOldest]) < 0)
					myOldest = i;
			}
		}
		const Bool share = (mine >= LOBBYPW_CHALLENGES_PER_ADDRESS);
		if (share && (UnsignedInt)(now - atMs[myNewest]) <= (UnsignedInt)LOBBYPW_CHALLENGE_LIFETIME_MS / 2)
			return challenge[myNewest];
		// Never 0 (a free entry) and never one this address already holds (consuming one would leave its twin).
		for (Int n = 0; n < LOBBYPW_CHALLENGE_DRAWS; ++n)
		{
			const UnsignedInt c = draw();
			if (c == 0 || find( c, to, now ) >= 0)
				continue;
			const Int at = share ? myOldest : (freeAt >= 0) ? freeAt : oldest;
			challenge[at] = c;
			atMs[at] = now;
			ip[at] = to;
			seq[at] = nextSeq++;
			return c;
		}
		return 0;
	}

	/// The entry holding challenge `c` issued to `from`, or -1. An expired one is dropped, so a packet captured and held
	/// cannot be used later; unsigned subtraction, right across the timeGetTime wrap.
	Int find( UnsignedInt c, UnsignedInt from, UnsignedInt now )
	{
		if (c == 0)
			return -1;
		for (Int i = 0; i < LOBBYPW_CHALLENGE_RING; ++i)
		{
			if (challenge[i] != c || ip[i] != from)
				continue;
			if ((UnsignedInt)(now - atMs[i]) > (UnsignedInt)LOBBYPW_CHALLENGE_LIFETIME_MS)
			{
				challenge[i] = 0;
				return -1;
			}
			return i;
		}
		return -1;
	}

	void consume( Int i ) { challenge[i] = 0; }

	/// Drops every challenge issued to `to`: its seat was left or reaped, so a delayed answer to one of them cannot seat it
	/// again.
	void forget( UnsignedInt to )
	{
		for (Int i = 0; i < LOBBYPW_CHALLENGE_RING; ++i)
			if (ip[i] == to)
				challenge[i] = 0;
	}

	/// Drops every expired challenge. Also run every frame (LANAPI::update), so an idle ring can never keep one until the
	/// 49.7-day clock wrap makes it read as new.
	void expire( UnsignedInt now )
	{
		for (Int i = 0; i < LOBBYPW_CHALLENGE_RING; ++i)
			if (challenge[i] != 0 && (UnsignedInt)(now - atMs[i]) > (UnsignedInt)LOBBYPW_CHALLENGE_LIFETIME_MS)
				challenge[i] = 0;
	}
};

/// How long a host refuses to hear an address it took out of a seat (a kick), so a join still pending at the kick - its
/// accept lost - ends in its own timeout instead of being offered a fresh challenge and seated again.
/// Twice the joiner's 5 s action, as LOBBYPW_RESEND_MS. Milliseconds.
enum { LOBBYPW_KICK_HOLD_MS = 10000 };

/// GeneralsX: A refusal that judged one of our admin claims (the deny's echo names the claim) but not the newest one is a late
/// verdict: it neither spends a claim nor ends the join (jfs r4). `answersClaim`: the echo says the refused knock was a
/// claim; `answersSeq`: which; `claims`: how many this join has sent.
inline Bool LobbyStaleClaimVerdict( Bool echo, Bool answersClaim, UnsignedInt answersSeq, Int claims )
{
	return echo && answersClaim && claims > 0 && answersSeq != (UnsignedInt)claims;
}

/// GeneralsX: A host's kick of a relay-proven admin is refused and the room told (LANAPI::hostRemoveSeat, wh1ter0se c19f). The
/// same seat holder kicked again inside this window is refused on that answer, unasked and untold: repeated clicks neither
/// spam the room nor stall the host's screen on a relay ask each. Milliseconds.
enum { LOBBYPW_ADMIN_KICK_TOLD_MS = 10000 };

/// The kick of `ip` falls inside the window of the last refusal told for this seat (`toldIp` at `toldMs`; 0 = none).
/// Unsigned subtraction, right across the timeGetTime wrap.
inline Bool LobbyAdminKickToldRecently( UnsignedInt toldIp, UnsignedInt toldMs, UnsignedInt ip, UnsignedInt now )
{
	return toldIp != 0 && toldIp == ip && (UnsignedInt)(now - toldMs) < (UnsignedInt)LOBBYPW_ADMIN_KICK_TOLD_MS;
}

/// Who holds one host seat, so the seat's end, however it comes, takes away what belongs to it: LANAPI::endHostSeat.
struct LobbySeatHolder
{
	UnsignedInt		ip;			///< the address seated, 0 = nobody

	void take( UnsignedInt to ) { ip = to; }

	/// Its holder no longer holds it: the slot is open, closed, an AI's or another address's, however that came about.
	Bool ended( Bool human, UnsignedInt slotIP ) const { return ip != 0 && !(human && slotIP == ip); }

	/// The seat ends: its address keeps no challenge, so a delayed answer cannot seat it again, whenever it was drawn - a
	/// challenge drawn after the seat may be the same join's late retry, which the host cannot tell from a rejoin.
	///
	void end( LobbyChallengeRing &ring )
	{
		if (ip != 0)
			ring.forget( ip );
		ip = 0;
	}
};

/// A held datagram's log line goes out at most once per LOBBYPW_LOG_MS for the whole host, whatever the sender does: each is
/// an fprintf and fflush on the host's loop, which keeps pumping the lobby during a match, and the sender picks how often it
/// fires. Milliseconds.
enum { LOBBYPW_LOG_MS = 10000 };

/// One limited log line. Swept every frame by its owner's expire, so no gap can make an old window read as open after the wrap.
struct LobbyLogLimit
{
	UnsignedInt		unlogged;	///< events since the last line
	UnsignedInt		atMs;		///< when that line went out
	Bool			armed;		///< ...under LOBBYPW_LOG_MS ago

	void reset()
	{
		unlogged = atMs = 0;
		armed = FALSE;
	}

	/// One more event. TRUE when it is to be logged; `events` = how many that line stands for, its own included.
	Bool due( UnsignedInt now, UnsignedInt &events )
	{
		++unlogged;
		if (armed && (UnsignedInt)(now - atMs) < (UnsignedInt)LOBBYPW_LOG_MS)
			return FALSE;
		armed = TRUE;
		atMs = now;
		events = unlogged;
		unlogged = 0;
		return TRUE;
	}

	void expire( UnsignedInt now )
	{
		if (armed && (UnsignedInt)(now - atMs) >= (UnsignedInt)LOBBYPW_LOG_MS)
			armed = FALSE;
	}
};

/// The addresses the host took out of a seat (a kick) in the last LOBBYPW_KICK_HOLD_MS, each on its own: a slot kicked twice
/// keeps both. Full, a new one replaces the oldest; that is 16 kicks inside ten seconds.
struct LobbyKickHolds
{
	enum { HOLDS = 16 };

	UnsignedInt		ip[HOLDS];		///< 0 = free
	UnsignedInt		atMs[HOLDS];
	LobbyLogLimit	log;			///< the "not answered" line

	void reset()
	{
		for (Int i = 0; i < HOLDS; ++i)
			ip[i] = atMs[i] = 0;
		log.reset();
	}

	/// The same address again restarts its own hold; a new one takes a free (or expired) entry, else the oldest.
	void hold( UnsignedInt to, UnsignedInt now )
	{
		Int at = -1, oldest = 0;
		for (Int i = 0; i < HOLDS && at < 0; ++i)
			if (ip[i] == to)
				at = i;
		for (Int i = 0; i < HOLDS && at < 0; ++i)
		{
			if (ip[i] == 0 || (UnsignedInt)(now - atMs[i]) >= (UnsignedInt)LOBBYPW_KICK_HOLD_MS)
				at = i;
			else if ((UnsignedInt)(now - atMs[i]) > (UnsignedInt)(now - atMs[oldest]))
				oldest = i;
		}
		if (at < 0)
			at = oldest;
		ip[at] = to;
		atMs[at] = now;
	}

	/// The host took `from` out of a seat less than LOBBYPW_KICK_HOLD_MS ago.
	Bool holds( UnsignedInt from, UnsignedInt now ) const
	{
		for (Int i = 0; i < HOLDS; ++i)
			if (ip[i] != 0 && ip[i] == from && (UnsignedInt)(now - atMs[i]) < (UnsignedInt)LOBBYPW_KICK_HOLD_MS)
				return TRUE;
		return FALSE;
	}

	/// Each hold retired once over, and the log window, every frame (LANAPI::update), so no gap can make an old one read as
	/// new after the wrap.
	void expire( UnsignedInt now )
	{
		for (Int i = 0; i < HOLDS; ++i)
			if (ip[i] != 0 && (UnsignedInt)(now - atMs[i]) >= (UnsignedInt)LOBBYPW_KICK_HOLD_MS)
				ip[i] = 0;
		log.expire(now);
	}
};

/// Wrong password answers one address may give before the host stops judging its answers, how long after each further one
/// they go unjudged, and how long its count outlives its last wrong answer (seat-rules review P2-1: answers were unlimited,
/// ~1,280 guesses a second). Each challenge takes one answer and one join sends at most LOBBYPW_JOIN_ANSWERS, so two
/// mistyped joins cost at most twelve however the link behaves, and thirteen always lets them through (static_assert at
/// LobbyJoinTally; jh-4 r1). After that a guesser gets one guess per hold (120 an hour), and waiting the count out
/// buys thirteen per LOBBYPW_WRONG_FORGET_MS (195 an hour). The count is forgotten before the relay can hand the address to
/// another member - relay.js holds a dropped member's address for RECLAIM_GRACE_MS (300 s by default) after its membership
/// ends - so a newcomer never inherits one. Milliseconds.
enum { LOBBYPW_WRONG_ANSWERS = 13, LOBBYPW_WRONG_HOLD_MS = 30000, LOBBYPW_WRONG_FORGET_MS = 240000 };

/// The addresses that answered the host's challenges wrongly. Only a wrong answer to a live challenge issued to that very
/// address counts, so nobody can run up another player's count without that player's challenge.
struct LobbyWrongAnswers
{
	enum { ENTRIES = 64 };		///< every address of the largest relay room (34) with room to spare

	UnsignedInt		ip[ENTRIES];		///< 0 = free
	UnsignedInt		count[ENTRIES];
	UnsignedInt		lastMs[ENTRIES];	///< the last wrong answer
	LobbyLogLimit	log;				///< the "not judged" line

	void reset()
	{
		for (Int i = 0; i < ENTRIES; ++i)
			ip[i] = count[i] = lastMs[i] = 0;
		log.reset();
	}

	Bool heldAt( Int i, UnsignedInt now ) const
	{
		return ip[i] != 0 && count[i] >= (UnsignedInt)LOBBYPW_WRONG_ANSWERS && (UnsignedInt)(now - lastMs[i]) < (UnsignedInt)LOBBYPW_WRONG_HOLD_MS;
	}

	/// Entry i is replaced before entry j: not a hold, then the lower count, then the staler.
	Bool sooner( Int i, Int j, UnsignedInt now ) const
	{
		if (heldAt(i, now) != heldAt(j, now))
			return !heldAt(i, now);
		if (count[i] != count[j])
			return count[i] < count[j];
		return (UnsignedInt)(now - lastMs[i]) > (UnsignedInt)(now - lastMs[j]);
	}

	/// A wrong answer from `from`. TRUE when it starts (or restarts) a hold. A new address takes a free (or forgotten) entry,
	/// else the one that is not a hold, then has the lowest count, then is the stalest: a hold is replaced only when all
	/// ENTRIES are holds, an address at the limit only when every entry is.
	Bool wrong( UnsignedInt from, UnsignedInt now )
	{
		Int at = -1, stalest = -1;
		for (Int i = 0; i < ENTRIES && at < 0; ++i)
			if (ip[i] == from)
				at = i;
		if (at >= 0 && (UnsignedInt)(now - lastMs[at]) >= (UnsignedInt)LOBBYPW_WRONG_FORGET_MS)
			count[at] = 0;			// forgotten, and this frame's sweep has not run yet
		if (at < 0)
		{
			for (Int i = 0; i < ENTRIES && at < 0; ++i)
			{
				if (ip[i] == 0 || (UnsignedInt)(now - lastMs[i]) >= (UnsignedInt)LOBBYPW_WRONG_FORGET_MS)
					at = i;
				else if (stalest < 0 || sooner( i, stalest, now ))
					stalest = i;
			}
			if (at < 0)
				at = stalest;
			ip[at] = from;
			count[at] = 0;
		}
		if (count[at] < (UnsignedInt)LOBBYPW_WRONG_ANSWERS)
			++count[at];
		lastMs[at] = now;
		return count[at] >= (UnsignedInt)LOBBYPW_WRONG_ANSWERS;
	}

	/// A right answer from `from`: its count is forgotten.
	void right( UnsignedInt from )
	{
		for (Int i = 0; i < ENTRIES; ++i)
			if (ip[i] == from)
				ip[i] = 0;
	}

	/// `from` gave LOBBYPW_WRONG_ANSWERS wrong answers, the last under LOBBYPW_WRONG_HOLD_MS ago.
	Bool holds( UnsignedInt from, UnsignedInt now ) const
	{
		for (Int i = 0; i < ENTRIES; ++i)
			if (ip[i] == from && heldAt(i, now))
				return TRUE;
		return FALSE;
	}

	/// Each count retired once forgotten, and the log window once over, every frame (LANAPI::update), so no gap can make an
	/// old one read as new after the wrap.
	void expire( UnsignedInt now )
	{
		for (Int i = 0; i < ENTRIES; ++i)
			if (ip[i] != 0 && (UnsignedInt)(now - lastMs[i]) >= (UnsignedInt)LOBBYPW_WRONG_FORGET_MS)
				ip[i] = 0;
		log.expire(now);
	}
};

/// What a joiner does with a NEEDS_PASSWORD from the host it asked.
enum LobbyNeedsStep
{
	LOBBYPW_NEEDS_ANSWER,	///< answer the challenge it carries with our password
	LOBBYPW_NEEDS_CLAIM,	///< knock again claiming admin: the relay names our own address
	LOBBYPW_NEEDS_WAIT,		///< not the host's last word: an answer or claim of ours is out, and its accept may be on its way
	LOBBYPW_NEEDS_END		///< end the join: the normal prompt
};

/// Admin claims, and password answers, one join sends at most: a host that refuses everything costs that many datagrams.
/// Answers get room for a whole share of the host's challenges dying under the join and then as many fresh ones: a
/// player's own LEAVE, delayed past its rejoin's knocks, drops the challenges they drew, and the answers to those are
/// refused with fresh ones the join must still be able to answer (lead jh-2). And how often one join asks the relay
/// about itself before its first claim - each a blocking wait of up to LOBBYPW_ADMIN_WAIT_MS, at most one per
/// LOBBYPW_ADMIN_ASK_EVERY_MS - so copies of one refusal never stack waits.
enum { LOBBYPW_JOIN_RETRIES = 3, LOBBYPW_JOIN_ANSWERS = 2 * LOBBYPW_CHALLENGES_PER_ADDRESS, LOBBYPW_SELF_CHECKS = 2 };
static_assert(LOBBYPW_SEAT_PROOFS >= LOBBYPW_JOIN_ANSWERS, "the host keeps a proof for every answer of one join that can win its seat");
static_assert(LOBBYPW_WRONG_ANSWERS > 2 * LOBBYPW_JOIN_ANSWERS, "two mistyped joins, each sending every answer a join may, are never held");

/// The joiner's count of one join, reset by every user-initiated join.
struct LobbyJoinTally
{
	Int			answers;							///< requests built with a password answer
	Int			claims;								///< requests built claiming admin
	UnsignedInt	answered[LOBBYPW_JOIN_ANSWERS];		///< the challenges those answers were to
	Int			selfChecks;							///< relay asks about our own address, before the first claim
	UnsignedInt	selfCheckMs;						///< when the last one began
	UnsignedInt	claimMs;							///< GeneralsX: when full() last sent a claim (a verdict inside its window is a copy's)
	Bool		sawFull;							///< GeneralsX: the host said the game is full during this join

	void reset()
	{
		answers = claims = selfChecks = 0;
		selfCheckMs = 0;
		claimMs = 0;
		sawFull = FALSE;
		for (Int k = 0; k < LOBBYPW_JOIN_ANSWERS; ++k)
			answered[k] = 0;
	}

	/// Counted where the request is built (LANAPI::sendJoinRequest), so a join's first request - an answer to the
	/// challenge its prompt left - counts too.
	void answering( UnsignedInt challenge )
	{
		if (answers < LOBBYPW_JOIN_ANSWERS)
			answered[answers] = challenge;
		++answers;
	}
	void claiming() { ++claims; }

	Bool hasAnswered( UnsignedInt challenge ) const
	{
		for (Int k = 0; k < answers && k < LOBBYPW_JOIN_ANSWERS; ++k)
			if (answered[k] == challenge)
				return TRUE;
		return FALSE;
	}

	/// A NEEDS_PASSWORD from the host we asked, carrying `challenge`: what to do. `canAnswer`: it carries a challenge and we
	/// hold a password. `mayClaim`: no password, and a relay to ask. `relayNamesUs` - a blocking round trip - is asked only
	/// before the first claim, LOBBYPW_SELF_CHECKS times at most and LOBBYPW_ADMIN_ASK_EVERY_MS apart: YES claims, NO is the
	/// prompt, LATER (no answer in time) waits and asks again on a later refusal; a second LATER is the prompt too, so a
	/// relay that never answers still ends in it.
	///
	/// Once an answer or a claim is out, a NEEDS_PASSWORD never ends the join: it may answer an earlier request (a re-send,
	/// a copy, a claim whose relay check timed out) while the accept for a later one is on its way, and the host says a
	/// wrong password with BAD_PASSWORD, not this. Such a join ends on an accept, another refusal, or its deadline (
	/// join-hardening r3, r4, join-hardening-2 r1). Only a joiner with nothing that could be accepted out - plain knocks
	/// only - gets the prompt at once. A challenge already answered in this join is a copy, or the host's re-send of it:
	/// that answer is out, and the 1 Hz re-send repeats it, so it spends nothing.
	template <class RelayNamesUs>
	LobbyNeedsStep needs( Bool canAnswer, UnsignedInt challenge, Bool mayClaim, UnsignedInt now, RelayNamesUs relayNamesUs )
	{
		// GeneralsX: never once a claim is out (a full game's, full()): the answer would replace the claim the host is judging,
		// and a password does not open a full game (jfs plan r1).
		if (canAnswer && claims == 0 && answers < LOBBYPW_JOIN_ANSWERS && !hasAnswered(challenge))
			return LOBBYPW_NEEDS_ANSWER;
		if (mayClaim && claims < LOBBYPW_JOIN_RETRIES)
		{
			// GeneralsX: a refusal inside the window after our last claim is a copy's verdict: it spends nothing (jfs r2).
			if (claims > 0)
			{
				if (!LobbyPasswordAdminAskDue( claimMs, now ))
					return LOBBYPW_NEEDS_WAIT;
				claimMs = now;
				return LOBBYPW_NEEDS_CLAIM;
			}
			const LobbyNeedsStep asked = selfCheck( now, relayNamesUs );
			if (asked == LOBBYPW_NEEDS_CLAIM)
				claimMs = now;
			if (asked != LOBBYPW_NEEDS_END)
				return asked;
		}
		return (answers > 0 || claims > 0) ? LOBBYPW_NEEDS_WAIT : LOBBYPW_NEEDS_END;
	}

	/// GeneralsX: A GAME_FULL from the host we asked (the admin overflow seat, LobbyFullGate). `judged`: it answers a claim of
	/// ours (the deny's echo). With a claim out: a judged FULL claims again, LOBBYPW_JOIN_RETRIES claims in all - the host's
	/// "no" may be its relay ask timing out, as with needs() - and then ends the join ("This game is full"); any other FULL
	/// answers an earlier request, so wait, the claim's 1 Hz re-send goes on. Before any claim, with a relay to ask, the same
	/// self-check as needs(), on the same budget, so a full AND passworded game never asks more than a passworded one.
	/// A judged FULL inside LOBBYPW_ADMIN_ASK_EVERY_MS of our last claim is a verdict on a copy of an earlier one (the 1 Hz
	/// re-send): it spends nothing, so copies arriving together cannot use up the claims before the newest is judged (
	/// jfs r1).
	template <class RelayNamesUs>
	LobbyNeedsStep full( Bool judged, Bool mayClaim, UnsignedInt now, RelayNamesUs relayNamesUs )
	{
		sawFull = TRUE;
		if (claims > 0)
		{
			if (!judged || !LobbyPasswordAdminAskDue( claimMs, now ))
				return LOBBYPW_NEEDS_WAIT;
			if (claims >= LOBBYPW_JOIN_RETRIES)
				return LOBBYPW_NEEDS_END;
			claimMs = now;
			return LOBBYPW_NEEDS_CLAIM;
		}
		if (!mayClaim)
			return LOBBYPW_NEEDS_END;
		const LobbyNeedsStep step = selfCheck( now, relayNamesUs );
		if (step == LOBBYPW_NEEDS_CLAIM)
			claimMs = now;
		return step;
	}

	/// GeneralsX: The host said FULL and every claim this join may send is spent: whatever refuses us now (a NEEDS_PASSWORD
	/// to a claim whose relay ask timed out), the answer to give the player is the full game (jfs r1).
	/// Not inside the window after the final claim: a refusal there is a copy's, and that claim is still being judged (jfs r3).
	Bool fullIsLastWord( UnsignedInt now ) const
	{
		return sawFull && claims >= LOBBYPW_JOIN_RETRIES && LobbyPasswordAdminAskDue( claimMs, now );
	}

	/// The relay's word on our own address, before the first claim: LOBBYPW_SELF_CHECKS asks at most, LOBBYPW_ADMIN_ASK_EVERY_MS
	/// apart. CLAIM on a yes; WAIT inside the window, or on no answer in time with an ask left; END otherwise.
	template <class RelayNamesUs>
	LobbyNeedsStep selfCheck( UnsignedInt now, RelayNamesUs relayNamesUs )
	{
		if (selfChecks > 0 && !LobbyPasswordAdminAskDue( selfCheckMs, now ))
			return LOBBYPW_NEEDS_WAIT;
		if (selfChecks >= LOBBYPW_SELF_CHECKS)
			return LOBBYPW_NEEDS_END;
		++selfChecks;
		selfCheckMs = now;
		switch (relayNamesUs())
		{
			case LOBBYPW_ADMIN_YES:		return LOBBYPW_NEEDS_CLAIM;
			case LOBBYPW_ADMIN_LATER:	return (selfChecks < LOBBYPW_SELF_CHECKS) ? LOBBYPW_NEEDS_WAIT : LOBBYPW_NEEDS_END;
			default:					return LOBBYPW_NEEDS_END;
		}
	}
};

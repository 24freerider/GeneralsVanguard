// GeneralsX: What a quick setup line does to a lobby, shared by the skirmish screen and the LAN /
// online host's room. It changes the same GameInfo the combo boxes change, so a click and a typed line reach the same
// place and the host's normal game options message carries it to the joiners. Included into a menu's own translation
// unit (no new .cpp: GeneralsMD/Code/GameEngine/CMakeLists.txt is part of the simulation digest).
//
// All or nothing. Every check runs before the first change, so a line that is refused leaves the lobby as it was.
#pragma once

#include "Common/MultiplayerSettings.h"
#include "Common/PlayerTemplate.h"
#include "GameClient/MapUtil.h"
#include "GameClient/GXQuickSetupParse.h"
#include "GameNetwork/GameInfo.h"

struct GXQuickSetupArmy { const char *id; const char *templateName; const WideChar *label; Bool isGeneral; };

static const GXQuickSetupArmy s_gxqsArmies[] =
{
	{ "usa",         "FactionAmerica",                   L"USA",                 FALSE },
	{ "airforce",    "FactionAmericaAirForceGeneral",    L"USA Air Force",       TRUE  },
	{ "laser",       "FactionAmericaLaserGeneral",       L"USA Laser",           TRUE  },
	{ "superweapon", "FactionAmericaSuperWeaponGeneral", L"USA Superweapon",     TRUE  },
	{ "china",       "FactionChina",                     L"China",               FALSE },
	{ "tank",        "FactionChinaTankGeneral",          L"China Tank",          TRUE  },
	{ "infantry",    "FactionChinaInfantryGeneral",      L"China Infantry",      TRUE  },
	{ "nuke",        "FactionChinaNukeGeneral",          L"China Nuke",          TRUE  },
	{ "gla",         "FactionGLA",                       L"GLA",                 FALSE },
	{ "demo",        "FactionGLADemolitionGeneral",      L"GLA Demolition",      TRUE  },
	{ "stealth",     "FactionGLAStealthGeneral",         L"GLA Stealth",         TRUE  },
	{ "toxin",       "FactionGLAToxinGeneral",           L"GLA Toxin",           TRUE  },
};

static const GXQuickSetupArmy *gxqsFindArmy( const std::string &id )
{
	for( size_t i = 0; i < sizeof( s_gxqsArmies ) / sizeof( s_gxqsArmies[ 0 ] ); ++i )
		if( id == s_gxqsArmies[ i ].id )
			return &s_gxqsArmies[ i ];
	return nullptr;	// "random"
}

/// The slot value of an army id; PLAYERTEMPLATE_RANDOM for "random"; PLAYERTEMPLATE_MIN - 1 if this game's data has no such
/// template (a mod), which is refused by name rather than quietly leaving the seat on Random.
static Int gxqsTemplateIndex( const std::string &id )
{
	if( id == "random" )
		return PLAYERTEMPLATE_RANDOM;
	const GXQuickSetupArmy *army = gxqsFindArmy( id );
	if( army != nullptr )
	{
		for( Int i = 0; i < ThePlayerTemplateStore->getPlayerTemplateCount(); ++i )
		{
			const PlayerTemplate *t = ThePlayerTemplateStore->getNthPlayerTemplate( i );
			if( t != nullptr && t->getName().compareNoCase( army->templateName ) == 0 )
				return i;
		}
	}
	return PLAYERTEMPLATE_MIN - 1;
}

/// The army a seat gets, or nullptr for no change. One army named goes to the AI seats; two or more go to teams in order.
static const std::string *gxqsSeatArmy( const GXQuickSetupSpec &spec, Int team, Bool isAI )
{
	if( spec.armies.size() == 1 )
		return isAI ? &spec.armies[ 0 ] : nullptr;
	if( spec.armies.empty() || team < 0 )
		return nullptr;
	if( spec.armies.size() == spec.teams.size() )
		return &spec.armies[ team ];
	return &spec.armies[ team == 0 ? 0 : 1 ];
}

/// The AI level of the aiIndex-th AI seat this line fills. Mixed is a repeating spread of the three; nothing asked means Hard.
static SlotState gxqsAIState( Int difficulty, Int aiIndex )
{
	static const SlotState spread[ 3 ] = { SLOT_BRUTAL_AI, SLOT_MED_AI, SLOT_EASY_AI };
	if( difficulty == GXQS_EASY )
		return SLOT_EASY_AI;
	if( difficulty == GXQS_MEDIUM )
		return SLOT_MED_AI;
	if( difficulty == GXQS_MIXED )
		return spread[ aiIndex % 3 ];
	return SLOT_BRUTAL_AI;
}

/// Applies a parsed line. Returns FALSE with one short hint and nothing changed, or TRUE with the summary to show.
/// `aiFlipped[slot]` says which seats became or stopped being AI, for screens whose army lists depend on that.
static Bool gxqsApply( const GXQuickSetupSpec &spec, GameInfo *game, Int localSlot, UnicodeString &line,
											 Bool aiFlipped[ MAX_SLOTS ] )
{
	for( Int i = 0; i < MAX_SLOTS; ++i )
		aiFlipped[ i ] = FALSE;

	const MapMetaData *current = TheMapCache->findMap( game->getMap() );
	Int seats = spec.seatCount();
	if( spec.ffaSeats == GXQS_FFA_FILL )
	{
		if( current == nullptr )
		{
			line = L"Pick a map first";
			return FALSE;
		}
		seats = current->m_numPlayers;
	}
	const Bool shapeAsked = seats > 0;

	// Seats the host may not fill stay as they are; humans keep their seat.
	Int humans = 0;
	Int observers = 0;
	Bool otherHumans = FALSE;
	for( Int i = 0; i < MAX_SLOTS; ++i )
	{
		const GameSlot *slot = game->getConstSlot( i );
		if( slot == nullptr || !slot->isHuman() )
			continue;
		if( slot->getPlayerTemplate() == PLAYERTEMPLATE_OBSERVER )
		{
			++observers;
			continue;
		}
		++humans;
		if( i != localSlot )
			otherHumans = TRUE;
	}
	if( shapeAsked && humans > seats )
	{
		line.format( L"%d players are here - that shape has %d seats", humans, seats );
		return FALSE;
	}
	if( shapeAsked && seats > MAX_SLOTS - observers )
	{
		line.format( L"Only %d seats are free - observers hold the rest", MAX_SLOTS - observers );
		return FALSE;
	}
	if( (Int)spec.teams.size() > MAX_SLOTS / 2 )	// the options decoder refuses a higher team, so the joiners would never get it
	{
		line.format( L"%d teams is the most", MAX_SLOTS / 2 );
		return FALSE;
	}

	// The host picks the map (Select Map); a shape it cannot hold is refused rather than moving to another one.
	if( shapeAsked )
	{
		if( current != nullptr && current->m_numPlayers < seats )
		{
			line.format( L"This map holds %d players - pick a bigger one with Select Map", current->m_numPlayers );
			return FALSE;
		}
	}

	// Armies: every name must exist and pass Limit Armies before anything moves.
	for( size_t i = 0; i < spec.armies.size(); ++i )
	{
		const GXQuickSetupArmy *army = gxqsFindArmy( spec.armies[ i ] );
		if( gxqsTemplateIndex( spec.armies[ i ] ) == PLAYERTEMPLATE_MIN - 1 )
		{
			line.format( L"This game has no %hs army", spec.armies[ i ].c_str() );
			return FALSE;
		}
		if( army != nullptr && army->isGeneral && game->oldFactionsOnly() )
		{
			line.format( L"%ls is a general - Limit Armies is on", army->label );
			return FALSE;
		}
	}

	Money cash;
	if( spec.cash >= 0 )
	{
		Bool listed = FALSE;
		const MultiplayerStartingMoneyList &list = TheMultiplayerSettings->getStartingMoneyList();
		for( MultiplayerStartingMoneyList::const_iterator it = list.begin(); it != list.end(); ++it )
			if( (long)it->countMoney() == spec.cash )
				listed = TRUE;
		if( !listed )
		{
			UnicodeString options;
			for( MultiplayerStartingMoneyList::const_iterator it = list.begin(); it != list.end(); ++it )
			{
				UnicodeString one;
				one.format( L"%s%d", options.isEmpty() ? L"" : L" ", it->countMoney() );
				options.concat( one );
			}
			line.format( L"Cash can be: %ls", options.str() );
			return FALSE;
		}
		cash.deposit( (UnsignedInt)spec.cash, FALSE, FALSE );
	}

	// Past this point nothing is refused.
	if( spec.cash >= 0 )
		game->setStartingCash( cash );
	if( spec.superweapons >= 0 )
		game->setSuperweaponRestriction( spec.superweapons == 0 ? 1 : 0 );

	Int aiIndex = 0;

	if( shapeAsked )
	{
		Int aiLeft = seats - humans;
		Int seat = 0;
		for( Int i = 0; i < MAX_SLOTS; ++i )
		{
			GameSlot *slot = game->getSlot( i );
			if( slot == nullptr || ( slot->isHuman() && slot->getPlayerTemplate() == PLAYERTEMPLATE_OBSERVER ) )
				continue;

			// The seat's team: cumulative through the shape; free for all has none.
			Int team = -1;
			if( !spec.teams.empty() )
			{
				Int last = 0;
				for( size_t t = 0; t < spec.teams.size(); ++t )
				{
					last += spec.teams[ t ];
					if( seat < last )
					{
						team = (Int)t;
						break;
					}
				}
			}

			if( slot->isHuman() )
			{
				if( i == localSlot )
				{
					const std::string *army = gxqsSeatArmy( spec, team, FALSE );
					slot->setTeamNumber( team );
					if( army != nullptr )
						slot->setPlayerTemplate( gxqsTemplateIndex( *army ) );
				}
				++seat;
				continue;
			}

			const Bool wasAI = slot->isAI();
			if( aiLeft > 0 )
			{
				--aiLeft;
				// setState clears the seat's army, team and colour unless it stays AI, so those come after it.
				const Int keptTemplate = wasAI ? slot->getPlayerTemplate() : PLAYERTEMPLATE_RANDOM;
				slot->setState( gxqsAIState( spec.difficulty, aiIndex++ ) );
				slot->setPlayerTemplate( keptTemplate );
				slot->setTeamNumber( team );
				const std::string *army = gxqsSeatArmy( spec, team, TRUE );
				if( army != nullptr )
					slot->setPlayerTemplate( gxqsTemplateIndex( *army ) );
				aiFlipped[ i ] = !wasAI;
				++seat;
			}
			else
			{
				// Past the shape the seat closes, never opens: a seat the map closed past its capacity stays closed, and
				// nobody can join a lobby the host's Start would then refuse.
				slot->setState( gxqsLeftoverState( slot->getState() == SLOT_CLOSED ) == GXQS_LEFTOVER_CLOSED ? SLOT_CLOSED : SLOT_OPEN );
				aiFlipped[ i ] = wasAI;
			}
		}
	}
	else
	{
		// No shape: the words change the AI seats that are already here.
		for( Int i = 0; i < MAX_SLOTS; ++i )
		{
			GameSlot *slot = game->getSlot( i );
			if( slot == nullptr || !slot->isAI() )
				continue;
			if( spec.difficulty != GXQS_DIFFICULTY_UNSET )
				slot->setState( gxqsAIState( spec.difficulty, aiIndex++ ) );
			if( spec.armies.size() == 1 )
				slot->setPlayerTemplate( gxqsTemplateIndex( spec.armies[ 0 ] ) );
		}
	}

	// Start spots follow what a click on the map may do: the host moves itself and the AI seats, a joiner's spot is their own.
	if( shapeAsked || spec.autoPos )
	{
		for( Int i = 0; i < MAX_SLOTS; ++i )
		{
			GameSlot *slot = game->getSlot( i );
			if( i == localSlot || slot->isAI() )
				slot->setStartPos( -1 );
		}
	}

	// autopos: the seats take the map's free start spots in seat order.
	if( spec.autoPos )
	{
		const Int spots = current != nullptr ? current->m_numPlayers : MAX_SLOTS;
		Int spot = 0;
		for( Int i = 0; i < MAX_SLOTS; ++i )
		{
			GameSlot *slot = game->getSlot( i );
			if( ( i != localSlot && !slot->isAI() ) || slot->getPlayerTemplate() == PLAYERTEMPLATE_OBSERVER || !slot->isOccupied() )
				continue;
			for( ; spot < spots; ++spot )
			{
				Bool taken = FALSE;
				for( Int j = 0; j < MAX_SLOTS; ++j )
					if( game->getConstSlot( j )->getStartPos() == spot )
						taken = TRUE;
				if( !taken )
					break;
			}
			if( spot >= spots )
				break;
			slot->setStartPos( spot++ );
		}
	}

	// What happened, in the words a player would use.
	line = L"Set:";
	UnicodeString part;
	if( spec.ffaSeats != 0 )
	{
		part.format( L" free for all %d", seats );
		line.concat( part );
	}
	else if( !spec.teams.empty() )
	{
		line.concat( L" " );
		for( size_t t = 0; t < spec.teams.size(); ++t )
		{
			part.format( t == 0 ? L"%d" : L"v%d", spec.teams[ t ] );
			line.concat( part );
		}
	}
	if( spec.difficulty != GXQS_DIFFICULTY_UNSET || shapeAsked )
		line.concat( spec.difficulty == GXQS_EASY ? L", Easy" : spec.difficulty == GXQS_MEDIUM ? L", Medium"
			: spec.difficulty == GXQS_MIXED ? L", Mixed" : L", Hard" );
	for( size_t i = 0; i < spec.armies.size(); ++i )
	{
		const GXQuickSetupArmy *army = gxqsFindArmy( spec.armies[ i ] );
		line.concat( i == 0 ? L", " : L" vs " );
		line.concat( army != nullptr ? army->label : L"Random" );
	}
	if( spec.cash >= 0 )
	{
		part.format( L", $%ld", spec.cash );
		line.concat( part );
	}
	if( spec.autoPos )
		line.concat( L", auto positions" );
	if( spec.superweapons >= 0 )
		line.concat( spec.superweapons == 0 ? L", superweapons limited" : L", superweapons not limited" );
	if( otherHumans && ( shapeAsked || spec.autoPos ) )
		line.concat( L" (other players keep their own team and spot)" );
	return TRUE;
}

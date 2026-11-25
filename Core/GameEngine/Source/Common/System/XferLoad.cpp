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

// FILE: XferLoad.cpp /////////////////////////////////////////////////////////////////////////////
// Author: Colin Day, February 2002
// Desc:   Xfer implementation for loading from disk
///////////////////////////////////////////////////////////////////////////////////////////////////

// USER INCLUDES //////////////////////////////////////////////////////////////////////////////////
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine
#include "Common/Debug.h"
#include "Common/GameState.h"
#include "Common/Snapshot.h"
#include "Common/XferLoad.h"
#include "GameClient/SaveLoadFeedback.h"	// notePreventedLoadCrash

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
XferLoad::XferLoad()
{

	m_xferMode = XFER_LOAD;
	m_fileFP = nullptr;
	m_unicodeUnitSize = 2;

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
XferLoad::~XferLoad()
{

	// warn the user if a file was left open
	if( m_fileFP != nullptr )
	{

		DEBUG_CRASH(( "Warning: Xfer file '%s' was left open", m_identifier.str() ));
		close();

	}

}

//-------------------------------------------------------------------------------------------------
/** Open file 'identifier' for reading */
//-------------------------------------------------------------------------------------------------
void XferLoad::open( AsciiString identifier )
{

	// sanity, check to see if we're already open
	if( m_fileFP != nullptr )
	{

		DEBUG_CRASH(( "Cannot open file '%s' cause we've already got '%s' open",
									identifier.str(), m_identifier.str() ));
		throw XFER_FILE_ALREADY_OPEN;

	}

	// call base class
	Xfer::open( identifier );

	// open the file
	m_fileFP = fopen( identifier.str(), "rb" );
	if( m_fileFP == nullptr )
	{

		DEBUG_CRASH(( "File '%s' not found", identifier.str() ));
		throw XFER_FILE_NOT_FOUND;

	}

	// GeneralsX: which width the file's unicode strings have. They are 2-byte UTF-16 (xferUnicodeString), as every
	// Windows and retail save always was - but a GeneralsX build on macOS, Linux or iPad wrote its 4-byte wchar_t
	// until TheSuperHackers #3720. Such a save ends in a build trailer (SaveLoadFeedback.cpp: identity, u16 LE
	// length, "GXBUILD1") whose identity has no "/w2": every 2-byte writer adds that mark, every 4-byte one never
	// did. A file without a trailer is read as 2-byte; the load gate refuses those unless it is a mission save.
	m_unicodeUnitSize = 2;
	unsigned char tail[ 10 ];
	char id[ 256 ];
	if( fseek( m_fileFP, -10, SEEK_END ) == 0 && fread( tail, 1, 10, m_fileFP ) == 10 && memcmp( tail + 2, "GXBUILD1", 8 ) == 0 )
	{
		const long len = (long)tail[ 0 ] | ( (long)tail[ 1 ] << 8 );
		if( len > 0 && len < 256 && fseek( m_fileFP, -10 - len, SEEK_END ) == 0 && fread( id, 1, len, m_fileFP ) == (size_t)len )
		{
			id[ len ] = '\0';
			if( strstr( id, "/w2" ) == nullptr )
			{
				m_unicodeUnitSize = 4;
				fprintf( stderr, "[SAVELOAD] '%s' was written with 4-byte characters (build %.12s); reading it that way\n",
					identifier.str(), id );
			}
		}
	}
	rewind( m_fileFP );	// also clears the EOF/error flags a short file set above

}

//-------------------------------------------------------------------------------------------------
/** Close our current file */
//-------------------------------------------------------------------------------------------------
void XferLoad::close()
{

	// sanity, if we don't have an open file we can do nothing
	if( m_fileFP == nullptr )
	{

		DEBUG_CRASH(( "Xfer close called, but no file was open" ));
		throw XFER_FILE_NOT_OPEN;

	}

	// close the file
	fclose( m_fileFP );
	m_fileFP = nullptr;

	// erase the filename
	m_identifier.clear();

}

//-------------------------------------------------------------------------------------------------
/** Read a block size descriptor from the file at the current position */
//-------------------------------------------------------------------------------------------------
Int XferLoad::beginBlock()
{

	// sanity
	DEBUG_ASSERTCRASH( m_fileFP != nullptr, ("Xfer begin block - file pointer for '%s' is null",
										 m_identifier.str()) );

	// read block size
	XferBlockSize blockSize;
	if( fread( &blockSize, sizeof( XferBlockSize ), 1, m_fileFP ) != 1 )
	{

		DEBUG_CRASH(( "Xfer - Error reading block size for '%s'", m_identifier.str() ));
		return 0;

	}

	// return the block size
	return blockSize;

}

// ------------------------------------------------------------------------------------------------
/** End block ... this does nothing when reading */
// ------------------------------------------------------------------------------------------------
void XferLoad::endBlock()
{

}

//-------------------------------------------------------------------------------------------------
/** Skip forward 'dataSize' bytes in the file */
//-------------------------------------------------------------------------------------------------
void XferLoad::skip( Int dataSize )
{

	// sanity
	DEBUG_ASSERTCRASH( m_fileFP != nullptr, ("XferLoad::skip - file pointer for '%s' is null",
										 m_identifier.str()) );

	// GeneralsX: A negative size is never a skip: the assert below is compiled out
	// of release, and fseek then went BACKWARDS. GameState::xferSaveData skips an unknown block by its stored
	// size, so a size of minus that block's own token and size re-read the same block for ever (a hang,
	// scripts/test/save-compat-test.sh autoload-negunknown); GameLogic::xfer skips an object of an unknown
	// template the same way. Throw, as a failed seek does: every caller catches it, and inside
	// GameState::loadGame that is SC_INVALID_DATA; noted, so the player hears it would have hung. XferLoad
	// reads nothing but save files (GameState.cpp is its only user). Ahead of the assert, so a debug build
	// takes this recovery too instead of stopping in the assert dialog.
	if( dataSize < 0 )
	{
		notePreventedLoadCrash( "a block with a negative size, which the loader would have re-read for ever" );
		throw XFER_SKIP_ERROR;
	}

	// sanity
	DEBUG_ASSERTCRASH( dataSize >=0, ("XferLoad::skip - dataSize '%d' must be greater than 0",
										 dataSize) );

	// skip datasize in the file from the current position
	if( fseek( m_fileFP, dataSize, SEEK_CUR ) != 0 )
		throw XFER_SKIP_ERROR;

}

// ------------------------------------------------------------------------------------------------
/** Entry point for xfering a snapshot */
// ------------------------------------------------------------------------------------------------
void XferLoad::xferSnapshot( Snapshot *snapshot )
{

	if( snapshot == nullptr )
	{

		DEBUG_CRASH(( "XferLoad::xferSnapshot - Invalid parameters" ));
		throw XFER_INVALID_PARAMETERS;

	}

	// run the xfer function of the snapshot
	snapshot->xfer( this );

	// add this snapshot to the game state for later post processing if not restricted
	if( BitIsSet( getOptions(), XO_NO_POST_PROCESSING ) == FALSE )
		TheGameState->addPostProcessSnapshot( snapshot );

}

// ------------------------------------------------------------------------------------------------
/** Read string from file and store in ascii string */
// ------------------------------------------------------------------------------------------------
void XferLoad::xferAsciiString( AsciiString *asciiStringData )
{

	// read bytes of string length to follow
	UnsignedByte len;
	xferUnsignedByte( &len );

	// read all the string data
	const Int MAX_XFER_LOAD_STRING_BUFFER = 1024;
	static Char buffer[ MAX_XFER_LOAD_STRING_BUFFER ];

	if( len > 0 )
		xferUser( buffer, sizeof( Byte ) * len );
	buffer[ len ] = 0;  // terminate

	// save into ascii string
	asciiStringData->set( buffer );

}

// ------------------------------------------------------------------------------------------------
/** Read string from file and store in unicode string */
// ------------------------------------------------------------------------------------------------
void XferLoad::xferUnicodeString( UnicodeString *unicodeStringData )
{

	// read bytes of string length to follow
	UnsignedByte len;
	xferUnsignedByte( &len );

	// read all the string data
	const Int MAX_XFER_LOAD_STRING_BUFFER = 1024;
	static WideChar buffer[ MAX_XFER_LOAD_STRING_BUFFER ];

	// TheSuperHackers @bugfix alviss7 22/11/2026 Reads unicode strings as 2 byte UTF-16 code units
	// instead of the native WideChar. wchar_t is 2 bytes on Windows but 4 bytes on the Unix targets,
	// so reading sizeof( WideChar ) consumed twice the bytes the string occupies, which truncated
	// the text to every second character and desynchronized every following read in the file.
	// GeneralsX: m_unicodeUnitSize is 4 for an older macOS/Linux/iPad save (see open); units are little-endian. A
	// 4-byte WideChar takes a surrogate pair back as the one character XferSave split; a 2-byte one keeps the pair, and
	// splits an older save's character past U+FFFF the same way. At most 2 x 255 WideChars, inside the buffer.
	Int count = 0;
	if( len > 0 )
	{

		UnsignedByte fileBuffer[ 4 * MAX_XFER_UNICODE_STRING_LEN ];
		xferUser( fileBuffer, m_unicodeUnitSize * len );
		for( Int i = 0; i < len; ++i )
		{
			const UnsignedByte *unit = fileBuffer + i * m_unicodeUnitSize;
			UnsignedInt code = unit[ 0 ] | ( unit[ 1 ] << 8 );
			if( m_unicodeUnitSize == 4 )
				code |= ( (UnsignedInt)unit[ 2 ] << 16 ) | ( (UnsignedInt)unit[ 3 ] << 24 );
			else if( sizeof( WideChar ) == 4 && code >= 0xD800 && code <= 0xDBFF && i + 1 < len )
			{
				const UnsignedInt low = unit[ 2 ] | ( unit[ 3 ] << 8 );
				if( low >= 0xDC00 && low <= 0xDFFF )
				{
					code = 0x10000 + ( ( code - 0xD800 ) << 10 ) + ( low - 0xDC00 );
					++i;
				}
			}
			if( sizeof( WideChar ) == 2 && code > 0xFFFF && code <= 0x10FFFF )
			{
				buffer[ count++ ] = (WideChar)( 0xD800 + ( ( code - 0x10000 ) >> 10 ) );
				code = 0xDC00 + ( ( code - 0x10000 ) & 0x3FF );
			}
			buffer[ count++ ] = (WideChar)code;
		}

	}
	buffer[ count ] = 0;  // terminate

	// save into unicode string
	unicodeStringData->set( buffer );

}

//-------------------------------------------------------------------------------------------------
/** Perform the read operation */
//-------------------------------------------------------------------------------------------------
void XferLoad::xferImplementation( void *data, Int dataSize )
{

	// sanity
	DEBUG_ASSERTCRASH( m_fileFP != nullptr, ("XferLoad - file pointer for '%s' is null",
										 m_identifier.str()) );

	// read data from file
	if( fread( data, dataSize, 1, m_fileFP ) != 1 )
	{

		DEBUG_CRASH(( "XferLoad - Error reading from file '%s'", m_identifier.str() ));
		// GeneralsX: say where: a retail save fails here and nothing else said so
		fprintf( stderr, "[SAVELOAD] read error in '%s': wanted %d bytes at offset %ld\n", m_identifier.str(), (int)dataSize, ftell( m_fileFP ) );
		throw XFER_READ_ERROR;

	}

}


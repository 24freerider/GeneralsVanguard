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

// One INI number parser for every platform, so every peer turns the same text into the same bits. Apple libc++
// lacks float from_chars before macOS/iOS 26 and sscanf differs at the edges, so floats use fast_float everywhere.
// inf and nan are rejected as in retail; integers use std::from_chars. Out-of-range numbers are not errors: retail's sscanf
// accepted them, and ShockWave's SpawnReplaceDelay = 9999999999999999999 crashed every start until TheSuperHackers #3436
// (issue #3). Engine-free: scripts/test/ini-numbers.

#pragma once

#include <fast_float/fast_float.h>

#include <charconv>
#include <cstdint>
#include <limits>
#include <string_view>
#include <system_error>
#include <type_traits>

// Parses token as INI.cpp's scanReal/scanInt/scanUnsignedInt do. Returns false where they throw
// INI_INVALID_DATA. A leading '+' is dropped first: neither parser accepts it, and custom INI files use it.
template <typename Type>
inline bool gxIniScanNumber(std::string_view token, Type &out)
{
	if (!token.empty() && token[0] == '+')
	{
		token.remove_prefix(1);
		// TheSuperHackers #3436: retail's sscanf rejected "+-1"; dropping the '+' must not turn it into -1.
		if (!token.empty() && token[0] == '-')
		{
			return false;
		}
	}

	if constexpr (std::is_floating_point_v<Type>)
	{
		// no_infnan: retail's VC6 sscanf("%f") rejected "inf"/"nan" (INI_INVALID_DATA), and an accepted one
		// can turn into a NaN whose sign bit differs between x86 and ARM, which splits the CRC.
		// Out of range is legacy, not an error (#3436): sscanf("%f") gave +-inf on overflow and a signed zero on
		// underflow, and fast_float has already stored exactly that in out.
		const auto result = fast_float::from_chars(token.data(), token.data() + token.size(), out,
			fast_float::chars_format::general | fast_float::chars_format::no_infnan);
		return result.ec == std::errc{} || result.ec == std::errc::result_out_of_range;
	}
	else
	{
		// TheSuperHackers @info std::from_chars cannot parse "-1" as uint32, so integers go through int64.
		std::int64_t value{};
		const auto result = std::from_chars(token.data(), token.data() + token.size(), value);
		if (result.ec == std::errc::result_out_of_range)
		{
			// More digits than int64 holds. #3436's legacy saturation, which it takes from strtoll/strtoull, written out
			// so every C library agrees: signed saturates to the int64 limit; unsigned keeps the value mod 2^64 while it
			// is below 2^64 (negated after a '-'), else 2^64-1. Then the low 32 bits, as below.
			const bool negative = token[0] == '-';
			if constexpr (std::is_signed_v<Type>)
			{
				value = negative ? std::numeric_limits<std::int64_t>::min() : std::numeric_limits<std::int64_t>::max();
				out = static_cast<Type>(value);
			}
			else
			{
				std::uint64_t magnitude{};
				const auto digits = std::from_chars(token.data() + negative, token.data() + token.size(), magnitude);
				out = static_cast<Type>(digits.ec != std::errc{} ? std::numeric_limits<std::uint64_t>::max()
					: negative ? 0 - magnitude : magnitude);
			}
			return true;
		}
		out = static_cast<Type>(value);
		return result.ec == std::errc{};
	}
}

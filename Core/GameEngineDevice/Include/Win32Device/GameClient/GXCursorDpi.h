// GeneralsX: Windows cursor size under display scaling. The exe is PerMonitorV2 DPI-aware, so Windows
// no longer scales the 32 px .ANI cursors, while the desktop's own cursor grows at 125-200 %: the game's cursor looked tiny.
// The size to load at is Windows' own SM_CXCURSOR (stepped, follows the pointer-size setting), not a formula of ours.
#pragma once

namespace GXCursorDpi
{
// Pixel edge to load a stock 32 px cursor at, from the SM_CXCURSOR metric. Never below 32, never 0 (LoadImage reads 0 as
// "the file's own size"), capped at 512 against a bogus metric.
inline int pixelsForMetric( int cxCursor )
{
	return cxCursor < 32 ? 32 : (cxCursor > 512 ? 512 : cxCursor);
}
}

// Engine state reads used by declarative gating.
//
// Kept in its own translation unit because Renderer.cpp must not see RE headers
// (they have to be included before any Windows header). Everything here is a
// cheap, allocation-free lookup that the renderer calls once per frame.

#pragma once

namespace ovl
{
	// Bitset over Trigger.h's kMenuNames, built from the game's UI manager.
	// Returns 0 when the UI singleton is unavailable (loading, shutdown), which
	// simply means "no menu is open" for gating purposes.
	unsigned OpenMenuMask() noexcept;
}

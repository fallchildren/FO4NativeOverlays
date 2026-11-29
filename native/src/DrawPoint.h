// Choosing where in the frame the overlay is drawn.
//
// Issue #4 is "the overlay covers the HUD". Drawing at Present puts us last in
// the frame, so the overlay is on top of everything. To get the HUD on top we
// have to draw earlier, and the only way to know *which* earlier point is right
// is to observe where the engine's pixels actually go.
//
// Candidate anchors, in frame order (ids from commonlibf4 / True-Through-Scope):
//   2318323  DrawWorld::Render_PostUI   after upscaling, before the UI
//   2318322  DrawWorld::Render_UI       the UI pass itself, hook enabled in TTS
//   2284747  UI::ScreenSpace_RenderMenus  disabled in TTS: dereferences its
//            second argument, which a no-arg hook cannot supply. Do not retry.
//
// Rather than assume which one "works", DrawPoint probes: it hooks each
// candidate, records the render target bound at each point once per frame, and
// writes the sequence to the log. Then the choice is evidence-based.

#pragma once

namespace ovl
{
	enum class DrawPoint
	{
		Present,      // last in the frame; always above the HUD
		BeforeUI,     // after Render_PostUI
		AfterUI       // after Render_UI: should be under any later HUD composite
	};

	// Installs the probe hooks and, if an anchor resolves, the draw hook.
	// Idempotent. Returns the point that will actually be drawn at.
	DrawPoint InstallBeforeUIHook();

	DrawPoint CurrentDrawPoint();

	// True once the frame-order probe has captured a full sequence.
	bool ProbeComplete();
}

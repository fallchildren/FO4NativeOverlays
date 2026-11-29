#pragma once
#include "Overlay.h"
#include <algorithm>
#include <cmath>

namespace ovl
{
	// NDC rect (top-left origin), independent of engine/D3D for host testing.
	inline void ComputeLayerRect(Anchor anchor, float screenW, float screenH,
		float imgW, float imgH, float rect[4])
	{
		std::fill_n(rect, 4, 0.0f);
		if (!std::isfinite(screenW) || !std::isfinite(screenH) ||
			!std::isfinite(imgW) || !std::isfinite(imgH) ||
			screenW <= 0 || screenH <= 0 || imgW <= 0 || imgH <= 0) return;
		float w = 2.0f, h = 2.0f;
		if (anchor == Anchor::Fit || anchor == Anchor::Cover) {
			const float ratio = (imgW / imgH) / (screenW / screenH);
			if (anchor == Anchor::Cover) {
				if (ratio > 1) w *= ratio;
				else h /= ratio;
			} else {
				if (ratio > 1) h /= ratio;
				else w *= ratio;
			}
		} else if (anchor != Anchor::Fill) {
			w = 2 * imgW / screenW; h = 2 * imgH / screenH;
		}
		float x = -w / 2, y = -h / 2;
		switch (anchor) {
		case Anchor::BottomLeft: x = -1; y = 1-h; break;
		case Anchor::BottomRight: x = 1-w; y = 1-h; break;
		case Anchor::TopLeft: x = -1; y = -1; break;
		case Anchor::TopRight: x = 1-w; y = -1; break;
		default: break;
		}
		rect[0]=x; rect[1]=y; rect[2]=w; rect[3]=h;
	}

	inline void ApplyLayerOverscan(Anchor anchor, float over, float rect[4])
	{
		if (anchor == Anchor::Cover) {
			// Scale about the translated centre; adding equal NDC padding to
			// unequal cover dimensions would reintroduce aspect distortion.
			const float dx = rect[2] * over, dy = rect[3] * over;
			rect[0] -= dx; rect[1] -= dy;
			rect[2] += 2*dx; rect[3] += 2*dy;
		} else {
			// Preserve existing placement/overscan behaviour for older anchors.
			rect[0] -= 2*over; rect[1] -= 2*over;
			rect[2] += 4*over; rect[3] += 4*over;
		}
	}
}

// Papyrus bindings for the overlay renderer.
//
// See scripts/Source/NativeOverlays.psc for the script-facing documentation.

#pragma once

#include "RE/Fallout.h"

namespace ovl::papyrus
{
	// Binds every native function. Returns false if the VM is unavailable.
	bool Register(RE::BSScript::IVirtualMachine* a_vm);
}

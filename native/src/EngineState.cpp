#include "EngineState.h"

#include "RE/Fallout.h"
#include "Trigger.h"

namespace
{
	// Interned once: BSFixedString construction hashes the literal, so building
	// these every frame would be pointless work on the render thread.
	struct MenuNames
	{
		std::array<RE::BSFixedString, ovl::kMenuNames.size()> names;
		MenuNames()
		{
			for (std::size_t i = 0; i < names.size(); ++i)
				names[i] = RE::BSFixedString(ovl::kMenuNames[i].data());
		}
	};

	const MenuNames &Menus()
	{
		static const MenuNames cached;
		return cached;
	}
}

namespace ovl
{
	unsigned OpenMenuMask() noexcept
	{
		const auto *ui = RE::UI::GetSingleton();
		if (!ui)
			return 0;
		unsigned mask{};
		const auto &menus = Menus();
		for (std::size_t i = 0; i < menus.names.size(); ++i)
			if (ui->GetMenuOpen(menus.names[i]))
				mask |= 1u << i;
		return mask;
	}
}

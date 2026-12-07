#include "Sneak.h"

#include "Movement.h"
#include "Settings.h"

// Hold-to-crouch: the vanilla SneakHandler toggles sneak mode on every tap.
// With CrouchIsHold, we only let the handler toggle when the state doesn't match the key:
//   pressed and not crouched     -> toggle (enter)
//   released and crouched        -> toggle (leave), handing the handler a "tap" event
// Any other Sneak event is swallowed. This way the game itself still decides whether you can
// crouch (mounted, swimming etc.), without a double toggle.

namespace DM::Sneak
{
	namespace
	{
		struct ProcessButtonHook
		{
			static void thunk(RE::SneakHandler* a_this, RE::ButtonEvent* a_event, RE::PlayerControlsData* a_data)
			{
				if (a_event && a_event->IsDown()) {
					auto pl = RE::PlayerCharacter::GetSingleton();
					if (pl && GetSettings().enabled && pl->AsActorState()->IsSprinting()) {
						// the game doesn't allow crouching while sprinting: cut the sprint and turn it into a slide at sprint speed
						Movement::StopSprint(pl);
						Movement::MarkSprintSlide();
					}
					Movement::PreSlideFlag();
				}
				if (!GetSettings().crouchIsHold || !a_event) {
					return func(a_this, a_event, a_data);
				}
				auto player = RE::PlayerCharacter::GetSingleton();
				if (!player) {
					return func(a_this, a_event, a_data);
				}
				const bool sneaking = player->IsSneaking();

				if (a_event->IsDown()) {
					if (!sneaking) {
						func(a_this, a_event, a_data);
					}
					return;
				}
				if (a_event->IsUp()) {
					if (sneaking) {
						auto&       rt = a_event->GetRuntimeData();
						const float oldValue = rt.value;
						const float oldHeld = rt.heldDownSecs;
						rt.value = 1.0f;
						rt.heldDownSecs = 0.0f;  // looks like a fresh tap to the handler
						func(a_this, a_event, a_data);
						rt.value = oldValue;
						rt.heldDownSecs = oldHeld;
					}
					return;
				}
				// holding: nothing to do
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// While sliding, a held sprint button is ignored: otherwise the game turns sprint back on every
		// frame and the animation graph leaves the crouch (and the slide loses its animation).
		struct SprintButtonHook
		{
			static void thunk(RE::SprintHandler* a_this, RE::ButtonEvent* a_event, RE::PlayerControlsData* a_data)
			{
				if (GetSettings().enabled && Movement::IsSliding()) {
					return;
				}
				func(a_this, a_event, a_data);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// Vanilla jump swallowed during a ground dash: the mod decides (advanced jump inside the window, nothing outside it)
		struct JumpButtonHook
		{
			static void thunk(RE::JumpHandler* a_this, RE::ButtonEvent* a_event, RE::PlayerControlsData* a_data)
			{
				if (GetSettings().enabled && Movement::IsJumpLocked()) {
					return;
				}
				func(a_this, a_event, a_data);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}
	void Install()
	{
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_SneakHandler[0] };
		// SE/AE (< 1.6.1170+1.7.99): PlayerInputHandler::ProcessButton = slot 04
		ProcessButtonHook::func = vtbl.write_vfunc(0x4, ProcessButtonHook::thunk);
		REL::Relocation<std::uintptr_t> sprintVtbl{ RE::VTABLE_SprintHandler[0] };
		SprintButtonHook::func = sprintVtbl.write_vfunc(0x4, SprintButtonHook::thunk);
		REL::Relocation<std::uintptr_t> jumpVtbl{ RE::VTABLE_JumpHandler[0] };
		JumpButtonHook::func = jumpVtbl.write_vfunc(0x4, JumpButtonHook::thunk);
		SKSE::log::info("Crouch (hold) hook installed.");
	}
}

#include "Sneak.h"

#include "Movement.h"
#include "Settings.h"

// Agachar segurando: o SneakHandler vanilla alterna o modo furtivo a cada toque.
// Com CrouchIsHold, só deixamos o handler alternar quando o estado não bate com a tecla:
//   apertou e não está agachado  -> alterna (entra)
//   soltou e está agachado        -> alterna (sai), entregando ao handler um evento de "toque"
// Qualquer outro evento de Sneak é engolido. Assim o próprio jogo continua decidindo se dá para
// agachar (montado, nadando etc.), sem duplo toggle.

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
						// o jogo não deixa agachar correndo no sprint: corta o sprint e vira slide com a velocidade do sprint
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
						rt.heldDownSecs = 0.0f;  // parece um toque novo para o handler
						func(a_this, a_event, a_data);
						rt.value = oldValue;
						rt.heldDownSecs = oldHeld;
					}
					return;
				}
				// segurando: nada a fazer
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// Enquanto desliza, o botão de sprint segurado é ignorado: senão o jogo religa o sprint a cada
		// frame e o grafo de animação sai do agachado (e o slide fica sem animação).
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

		// Pulo vanilla engolido durante o dash no chão: o mod decide (pulo avançado na janela, nada fora dela)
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
		SKSE::log::info("Hook de agachar (segurar) instalado.");
	}
}

#include "Input.h"

#include "Movement.h"
#include "Settings.h"

namespace DM
{
	void InputHandler::Register()
	{
		if (auto mgr = RE::BSInputDeviceManager::GetSingleton()) {
			mgr->AddEventSink(GetSingleton());
			SKSE::log::info("Leitor de input registrado.");
		}
	}

	RE::BSEventNotifyControl InputHandler::ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*)
	{
		using Ctl = RE::BSEventNotifyControl;
		if (!a_event) {
			return Ctl::kContinue;
		}

		auto ui = RE::UI::GetSingleton();
		if (ui && (ui->GameIsPaused() || ui->IsMenuOpen(RE::Console::MENU_NAME))) {
			return Ctl::kContinue;
		}

		const auto& s = GetSettings();
		if (!s.enabled) {
			return Ctl::kContinue;
		}

		for (auto e = *a_event; e; e = e->next) {
			auto button = e->AsButtonEvent();
			if (!button) {
				continue;
			}

			const auto device = button->GetDevice();
			const auto code = button->GetIDCode();

			bool isDash = false;
			bool isCrouch = false;
			if (device == RE::INPUT_DEVICE::kKeyboard) {
				isDash = s.dashKey != 0 && code == s.dashKey;
				isCrouch = s.crouchKey != 0 && code == s.crouchKey;
			} else if (device == RE::INPUT_DEVICE::kGamepad) {
				isDash = s.dashGamepad != 0 && code == s.dashGamepad;
				isCrouch = s.crouchGamepad != 0 && code == s.crouchGamepad;
			}

			if (s.debugLog && button->IsDown() && (isDash || isCrouch || button->QUserEvent() == RE::UserEvents::GetSingleton()->jump)) {
				SKSE::log::info("[diag] tecla recebida: device={} code=0x{:X} userEvent='{}' dash={} crouch={}",
					static_cast<int>(device), code, button->QUserEvent().c_str(), isDash, isCrouch);
			}

			if (isDash && button->IsDown()) {
				Movement::QueueDash();
			}
			if (isCrouch) {
				if (button->IsDown()) {
					Movement::SetCrouchHeld(true);
					Movement::QueueCrouchPress();
				} else if (button->IsUp()) {
					Movement::SetCrouchHeld(false);
				}
			}

			if (s.useJumpUserEvent && button->IsDown()) {
				const auto events = RE::UserEvents::GetSingleton();
				if (events && button->QUserEvent() == events->jump) {
					Movement::QueueJump();
				}
			}
		}
		return Ctl::kContinue;
	}
}

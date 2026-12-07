#include "RE/Skyrim.h"
#include "SKSE/SKSE.h"

#include "HUD.h"
#include "Input.h"
#include "Movement.h"
#include "Perks.h"
#include "Settings.h"
#include "Sneak.h"

namespace
{
	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			DM::InputHandler::Register();
			DM::HUD::Install();
			DM::Perks::OnDataLoaded();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			DM::Movement::Reset();
			DM::Perks::OnGameLoaded();
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);

	SKSE::log::info("DeadlockMovement carregando...");
	DM::GetSettings().Load("Data/SKSE/Plugins/DeadlockMovement.ini");

	DM::Movement::Install();
	DM::Sneak::Install();

	if (auto messaging = SKSE::GetMessagingInterface()) {
		messaging->RegisterListener(OnMessage);
	}

	SKSE::log::info("DeadlockMovement pronto.");
	return true;
}

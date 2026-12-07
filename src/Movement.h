#pragma once

#include "RE/Skyrim.h"
#include "SKSE/SKSE.h"

namespace DM::Movement
{
	// Installs the hooks on the character's physics states (ground, jump, air).
	void Install();

	// Called by the input reader (main thread).
	void QueueDash();
	void QueueCrouchPress();
	void SetCrouchHeld(bool a_held);
	void QueueJump();

	// Resets the internal state (e.g. when a save is loaded).
	void Reset();

	// Current charges (fractional) for the HUD; < 0 = charge system off / no data yet.
	float GetCharges();
	int   GetMaxCharges();  // MaxCharges from the INI + perks

	// true during the advanced-jump window (HUD turns blue)
	bool IsAdvJumpWindow();

	// true when the vanilla jump must be swallowed (ground dash playing / advanced-jump window)
	bool IsJumpLocked();

	// Called on crouch press (main thread), before the game toggles sneak mode.
	void PreSlideFlag();

	// Sprint -> slide: cuts the game's sprint (main thread) and marks that the next crouch came from a sprint.
	void StopSprint(RE::PlayerCharacter* a_player);
	void MarkSprintSlide();

	// true while the slide is active
	bool IsSliding();
}

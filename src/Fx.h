#pragma once

namespace DM::Fx
{
	enum Event : int
	{
		kDash = 1 << 0,     // dash started
		kAirJump = 1 << 1,  // double jump
	};

	// Main thread, every frame (after the player's Update).
	// a_mode: current movement mode (2 = slide, see Movement.cpp); a_events: this frame's Events.
	void Update(RE::PlayerCharacter* a_player, float a_delta, int a_mode, bool a_dashing, int a_events);
}

#pragma once

namespace DM::Fx
{
	enum Event : int
	{
		kDash = 1 << 0,     // dash começou
		kAirJump = 1 << 1,  // pulo duplo
	};

	// Thread principal, a cada frame (depois do Update do jogador).
	// a_mode: modo atual do movimento (2 = slide, ver Movement.cpp); a_events: Event deste frame.
	void Update(RE::PlayerCharacter* a_player, float a_delta, int a_mode, bool a_dashing, int a_events);
}

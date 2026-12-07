#pragma once

#include "RE/Skyrim.h"
#include "SKSE/SKSE.h"

namespace DM::Movement
{
	// Instala os hooks nos estados de física do personagem (chão, pulo, ar).
	void Install();

	// Chamado pelo leitor de input (thread principal).
	void QueueDash();
	void QueueCrouchPress();
	void SetCrouchHeld(bool a_held);
	void QueueJump();

	// Zera o estado interno (ao carregar um save, por exemplo).
	void Reset();

	// Cargas atuais (fração) para o HUD; < 0 = sistema de cargas desligado / ainda sem dados.
	float GetCharges();
	int   GetMaxCharges();  // MaxCharges do INI + perks

	// true durante a janela do pulo avançado (HUD fica azul)
	bool IsAdvJumpWindow();

	// true quando o pulo vanilla deve ser engolido (dash no chão tocando / janela do pulo avançado)
	bool IsJumpLocked();

	// Chamado no aperto do agachar (thread principal), antes do jogo alternar o modo furtivo.
	void PreSlideFlag();

	// Sprint -> slide: corta o sprint do jogo (thread principal) e marca que o próximo agachar veio do sprint.
	void StopSprint(RE::PlayerCharacter* a_player);
	void MarkSprintSlide();

	// true enquanto o slide está ativo
	bool IsSliding();
}

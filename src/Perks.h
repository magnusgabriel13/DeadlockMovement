#pragma once

// Árvore de perks do Deadlock Movement (DeadlockMovement.esp + Custom Skills Framework).
// Os perks não têm efeito no ESP: a DLL checa se o jogador tem cada um e aplica o efeito.
namespace DM::Perks
{
	void OnDataLoaded();               // acha os forms do ESP, registra o evento de conjuração
	void OnGameLoaded();               // dá o poder ao jogador, loga os perks
	void Update(RE::PlayerCharacter* a_player, float a_delta);  // thread principal, a cada frame

	// lidos pela física (qualquer thread)
	int   BonusCharges();      // Extra Stamina + Stamina Mastery I
	float RegenMult();         // Stamina Mastery II
	float SpeedMult();         // Stamina Mastery II (dash, pulo avançado, slide)
	float IceBlend();          // Frost Surfer: 0..1 (quanto do bônus do gelo está ativo)
	float SlideSpeedMult();    // Frost Surfer: slide em cima de campo de gelo

	void  OnAdvancedJump();    // física -> fila para a thread principal
	float AnimDeltaMult(RE::PlayerCharacter* a_player);  // Kinetic Dash (thread principal)
}

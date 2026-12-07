#pragma once

// Deadlock Movement perk tree (DeadlockMovement.esp + Custom Skills Framework).
// The perks have no effect in the ESP: the DLL checks whether the player has each one and applies the effect.
namespace DM::Perks
{
	void OnDataLoaded();               // finds the ESP forms, registers the cast event
	void OnGameLoaded();               // gives the power to the player, logs the perks
	void Update(RE::PlayerCharacter* a_player, float a_delta);  // main thread, every frame

	// read by the physics (any thread)
	int   BonusCharges();      // Extra Stamina + Stamina Mastery I
	float RegenMult();         // Stamina Mastery II
	float SpeedMult();         // Stamina Mastery II (dash, advanced jump, slide)
	float IceBlend();          // Frost Surfer: 0..1 (how much of the ice bonus is active)
	float SlideSpeedMult();    // Frost Surfer: slide on an ice patch

	void  OnAdvancedJump();    // physics -> queued for the main thread
	float AnimDeltaMult(RE::PlayerCharacter* a_player);  // Kinetic Dash (main thread)
}

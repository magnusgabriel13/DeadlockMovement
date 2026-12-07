#pragma once

// All speeds are in Havok units per second (1 Havok unit ~= 1 meter ~= 70 Skyrim units).
// Default values come from DeadlockMovement.ini; these are only fallbacks in case the INI doesn't exist.

#include <cstdint>
#include <filesystem>
#include <string>

namespace DM
{
	struct Settings
	{
		// [General]
		bool  enabled = true;
		bool  debugLog = false;
		int   directionSource = 0;  // 0 = camera, 1 = where the character faces
		bool  disableWhenWeaponDrawn = false;
		bool  preventFallDamage = true;

		// [Keys]  (DirectInput scan codes; 0 = disabled)
		std::uint32_t dashKey = 0x2A;        // Left Shift
		std::uint32_t crouchKey = 0x1D;      // Left Ctrl
		std::uint32_t dashGamepad = 0;       // XInput mask, 0 = disabled
		std::uint32_t crouchGamepad = 0;
		bool          crouchIsHold = true;      // crouch only while the key is held (vanilla = toggle)
		bool          useJumpUserEvent = true;  // jump uses the game's "Jump" button (Space / A)

		// [Stamina]  (Deadlock-style charges)
		int   maxCharges = 3;
		float chargeRegenTime = 2.5f;   // seconds per charge
		bool  regenInAir = true;
		float skyrimStaminaCostPerCharge = 0.0f;
		bool  notifyOutOfCharges = false;

		// [Dash]
		float dashSpeed = 16.0f;
		float dashDuration = 0.20f;
		float dashExitSpeed = 9.0f;          // speed left when the dash ends
		float airDashSpeed = 21.0f;         // air dash (faster than on the ground)
		float airDashDuration = 0.32f;      // air dash duration (s)
		bool  noDashWhileCrouched = true;   // no dash while sliding or crouched
		float airDashExitSpeed = 13.0f;     // speed left at the end of the air dash
		float dashCooldown = 0.15f;
		float airDashVerticalSpeed = 0.0f;   // 0 = straight air dash (no falling during the dash)
		int   maxAirDashes = 1;
		bool  dashWithoutInputGoesForward = true;
		float dashAnimLockTime = 0.5f;    // after the dash, keep the dash direction for this long (the animation doesn't pull toward a cardinal direction)

		// [DashJump]
		float dashJumpWindowStart = 0.35f;   // fraction of the dash duration
		float dashJumpWindowEnd = 0.85f;
		float dashJumpHorizontalSpeed = 15.0f;
		float dashJumpVerticalSpeed = 6.0f;

		// advanced jump: jump between AdvJumpDelay and AdvJumpDelay+AdvJumpWindow s after a ground dash
		bool  advJumpEnabled = true;
		float advJumpDelay = 0.30f;
		float advJumpWindow = 0.25f;
		float advJumpHorizontalSpeed = 21.0f;  // > dashSpeed
		float advJumpVerticalSpeed = 9.5f;     // > normal jump

		// perk tree (DeadlockMovement.esp + Custom Skills Framework)
		float perkMastery2RegenMult = 1.5f;   // Stamina Mastery II: charge regen
		float perkMastery2SpeedMult = 1.25f;  // Stamina Mastery II: dash, advanced jump, slide
		float perkKineticDuration = 10.f;     // Kinetic Dash: buff duration (s)
		float perkKineticAnimMult = 1.3f;     // Kinetic Dash: attack/spell animation speed
		float perkArcaneMagicka = 50.f;       // Arcane Surge: magicka restored
		float perkFrostSurferSlideMult = 2.f;  // Frost Surfer: slide speed on ice
		float perkFrostPuddleDuration = 5.f;   // s each ice patch lasts
		float perkFrostPuddleRadius = 170.f;   // patch radius (units)
		float perkFrostSlideCapMult = 2.f;     // on ice: slide cap = SlideMaxSpeed x this
		float perkFrostIceLinger = 0.6f;       // s the bonus lasts after leaving the ice
		float perkFrostRampUp = 0.15f;         // s to reach the full bonus
		float perkFrostRampDown = 0.4f;        // s to return to normal
		float perkFrostPuddleInterval = 0.2f;  // s between patches while casting
		float perkFrostPuddleRange = 900.f;    // reach of the Frostbite ray to the ground
		std::string perkFrostPuddleModel = "";  // optional extra model; the mark is Frostbite's own
		float perkFrostPuddleScale = 1.f;
		int   perkDebugPoints = 0;            // DEBUG: ensures this many perk points on load
		float earlyDashJumpMult = 0.6f;       // weak "jump-dash" when the jump comes too early
		float dashSlideWindow = 0.6f;         // seconds after the dash in which Ctrl still turns into a slide

		// [Slide]
		float slideMinStartSpeed = 4.5f;      // minimum ground speed to start a slide (vanilla run ~5.2 m/s)
		float runSlideStartSpeed = 8.0f;      // starting speed when sliding from a run
		float sprintSlideStartSpeed = 9.0f;   // starting speed when sliding from a sprint
		float dashSlideSpeedMult = 0.95f;     // fraction of the dash speed kept in a dash-slide
		float slideFriction = 3.0f;           // constant deceleration (m/s²)
		float slideFrictionLinear = 0.35f;    // deceleration proportional to speed (1/s)
		float slideGravity = 13.0f;           // gravity used to speed up downhill
		float slideSlopeMult = 1.0f;
		float slideMaxSpeed = 22.0f;
		float slideEndSpeed = 1.0f;          // the slide lasts until almost stopped (no fixed time)
		float slideSteerDegPerSec = 70.0f;
		bool  slideEndsOnCrouchRelease = false;  // Skyrim uses toggle crouch by default
		float slideJumpBoost = 1.0f;          // extra speed when jumping out of a slide
		float slideJumpMaxSpeed = 20.0f;

		// [Air]
		int   maxAirJumps = 1;
		bool  airJumpCostsCharge = true;
		float airJumpVerticalSpeed = 7.0f;
		float airJumpHorizontalSpeed = 7.5f;   // minimum speed in the chosen direction
		float airJumpMomentumKeep = 0.85f;
		float airGravity = 15.0f;
		float airControlAccel = 10.0f;
		float airDrag = 0.15f;                 // 1/s
		float airBaseSpeed = 7.0f;             // air steering only accelerates up to this
		bool  landIntoSlideWhenCrouching = true;
		float groundMomentumDecay = 6.0f;      // m/s² when landing at high speed without a slide

		// [HUD]  charge bar near the crosshair
		bool  hudEnabled = true;
		float hudOffsetX = 0.0f;     // pixels from the screen center (at 1080p; scales with resolution)
		float hudOffsetY = 48.0f;
		float hudScale = 1.0f;
		float hudOpacity = 0.9f;
		bool  hudFadeWhenFull = true;
		float hudFadeDelay = 1.5f;   // seconds at full charges before fading out

		// [Animations]  behavior graph events (empty = none)
		std::string dashEventForward;
		std::string dashEventBack;
		std::string dashEventLeft;
		std::string dashEventRight;
		std::string slideStartEvent;
		std::string slideEndEvent;
		std::string airJumpEvent;
		std::string dashCancelEvent;  // sent when a slide starts while the dash animation is still playing (TK Dodge: TKDodgeStop)
		bool        dashAlwaysForwardAnim = true;  // always use DashEventForward and turn the model toward the dash direction (omnidirectional)
		bool        faceMoveDirection = true;      // 3rd person: turn the model toward the dash/slide direction (the camera doesn't rotate)
		float       airDashAnimValue = 2.f;  // value of the same actor value during an air dash (dive animation in OAR); 0 = off
		float       airDashAnimTime = 0.45f; // how long (s) the air-dash animation stays, if still airborne
		float       slideAnimHoldTime = 0.75f;  // s after the slide starts during which the pose is frozen (before the animation's "stand up"); 0 = off
		bool        disableSkyParkourSlide = true;         // turns off SkyParkour's own slide/roll (they clash with ours)
		bool        parkourSlideEnabled = true;            // ending a climb (SkyParkour) while holding crouch forward turns into a slide
		float       parkourSlideMinDot = 0.3f;             // how 'forward' the pressed direction must be (cosine of the angle)
		std::string parkourVariable = "SkyParkourOngoing";  // behavior variable that is set during a climb
		bool        slideSheatheFists = true;   // unarmed with fists raised: lower the fists for the slide
		bool        slideRedrawFists = true;    // ...and raise them again when the slide ends
		int         slideActorValue = 77;  // index of the actor value set to 1 during a slide (77 = Variable10) for OAR conditions; -1 = off

		// [Slope] sliding on a slope: gravity along the slope is added (as a vector) to the slide velocity
		bool  slideSlopeEnabled = true;
		float slideSlopeMinAngle = 15.f;        // degrees; gentler uphills are ignored (don't slow down)
		float slideSlopeDownhillMult = 1.35f;   // multiplies the acceleration when going downhill
		float slideSlopeMinAngleDown = 5.f;     // degrees; downhills from this angle already speed up the slide
		float slideSlopeGravity = 12.f;         // acceleration (u/s²) = this * sin(angle)
		bool  slideSlopeNoFrictionDownhill = true;  // going downhill in the direction of movement: no slide friction
		float slideSlopeMaxSpeed = 22.f;        // speed limit of a slope-accelerated slide
		float slideDownhillStartSpeed = 3.f;    // Ctrl on a downhill in the movement direction: the slide always starts, with at least this
		float slideDownhillMinDot = 0.3f;       // how much the direction must point down the slope (cosine)
		bool  stickEnabled = true;              // ground magnetism while sliding / ground dashing / carrying momentum
		float stickMaxAngle = 75.f;             // degrees; steeper than this doesn't stick
		float stickGraceTime = 0.25f;           // s after losing the ground during which it still pulls back (bumps)
		float stickDownSpeed = 6.f;             // downward speed (u/s) used to stick
		float stickProbeDist = 60.f;  // raycast: ground up to this distance (units) below the feet counts for sticking
		bool  stickWhileWalking = true;   // magnetism also while walking normally (only downhill / flat)
		float stickWalkMaxUpVz = 0.1f;    // walking: if the game asks for vz above this (going up a step/ramp), don't stick
		float stickGapMin = 4.f;      // gap (units) between feet and ground that triggers a pull even when 'on ground'

		// [Effects] visual effects (vanilla assets)
		bool          fxEnabled = true;
		std::uint32_t fxDashTrailShader = 0x0010F9A6;   // ShockPlayerCloakFXShader (recolored) - dash and double jump; 0 = none
		std::string   fxDashTrailColor = "60,140,255";  // R,G,B applied to the dash trail shader; empty = original color
		bool          fxDashBodyShader = false;         // body shader during the dash (besides the world trail)
		bool          fxSlideBodyShader = false;        // body shader during the slide
		std::string   fxDashTrailModel = "Effects\\ImpactEffects\\FXGhostImpactBlue.nif";  // world trail: left behind along the dash path
		std::string   fxDashTrailNode = "NPC Spine2 [Spn2]";
		float         fxDashTrailInterval = 0.03f;      // (unused: the trail is now distance-based)
		float         fxDashTrailSpacing = 8.f;         // distance (u) between trail particles; smaller = more continuous
		float         fxTrailEmitAfterAir = 0.15f;       // same, when airborne
		float         fxTrailEmitAfter = 0.6f;          // s the trail keeps being emitted after the dash/jump ends
		float         fxTrailHeight = 90.f;             // height (u) used if the chest bone isn't found
		float         fxDashTrailScale = 0.7f;
		float         fxTrailLinger = 0.4f;             // s the trail lingers after the end
		float         fxAirJumpTrailTime = 0.3f;        // s of trail on a double jump
		std::uint32_t fxSlideTrailShader = 0x0010FDF9;  // SteamFXShader (grey) - slide; 0 = none
		float         fxSlideTrailLinger = 0.4f;
		std::string   fxSlideTrailModel = "Effects\\FXdustBurstTiny.nif";  // grey trail at the chest during the slide; empty = none
		float         fxSlideTrailSpacing = 12.f;
		float         fxSlideTrailScale = 0.7f;
		std::string   fxSlideTrailColor = "150,150,150";  // R,G,B of the slide trail particles; empty = original color
		bool          fxSlideTrailNoVertexColor = false;   // ignore the particles' vertex color (greyer, loses the fade)
		std::string   fxDustModel = "Effects\\FXdustBurstTiny.nif";  // dust at the feet while sliding
		float         fxDustInterval = 0.08f;           // s between dust puffs; 0 = none
		float         fxDustScale = 0.8f;
		std::string   fxAirJumpPuffModel = "Effects\\FXdustBurstSm.nif";  // cloud at the feet on double jump
		float         fxAirJumpPuffScale = 1.0f;
		std::string   fxAirJumpPuffModel2 = "Magic\\ShoutAreaExplosionSmall01.nif";  // wind ring; empty = none
		float         fxAirJumpPuffScale2 = 0.25f;
		float         fxParticleLifetime = 2.0f;
		void Load(const std::filesystem::path& a_path);
	};

	Settings& GetSettings();
}

#include "Movement.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <xmmintrin.h>

#include "Fx.h"
#include "Perks.h"
#include "Settings.h"

// -----------------------------------------------------------------------------
//  How it works
//
//  Skyrim's character is moved by a Havok "character proxy". On every
//  physics step, the current state (on ground, jumping, in air) computes the
//  desired velocity in hkpCharacterOutput::velocity. We call the original
//  function and then replace that velocity while one of the mod's mechanics
//  is active (dash, slide, air momentum). Collisions are still resolved
//  by Havok, so walls and ceilings work normally.
//
//  Units: velocities in Havok units/s (~ meters/s).
// -----------------------------------------------------------------------------

namespace DM::Movement
{
	namespace
	{
		// ---------- minimal math ----------
		struct V2
		{
			float x{ 0.f }, y{ 0.f };
			V2 operator+(V2 o) const { return { x + o.x, y + o.y }; }
			V2 operator-(V2 o) const { return { x - o.x, y - o.y }; }
			V2 operator*(float s) const { return { x * s, y * s }; }
			float Len() const { return std::sqrt(x * x + y * y); }
			V2 Norm() const
			{
				const float l = Len();
				return l > 1e-4f ? V2{ x / l, y / l } : V2{};
			}
			float Dot(V2 o) const { return x * o.x + y * o.y; }
		};

		struct V3
		{
			float x{ 0.f }, y{ 0.f }, z{ 0.f };
		};

		V3 Load(const RE::hkVector4& a_v)
		{
			alignas(16) float f[4];
			_mm_store_ps(f, a_v.quad);
			return { f[0], f[1], f[2] };
		}

		void Store(RE::hkVector4& a_v, const V3& a_in)
		{
			a_v.quad = _mm_setr_ps(a_in.x, a_in.y, a_in.z, 0.f);
		}

		// rotates "a_from" toward "a_to" by at most a_maxRad radians (keeps the length)
		V2 RotateTowards(V2 a_from, V2 a_toDir, float a_maxRad)
		{
			const float speed = a_from.Len();
			if (speed < 1e-3f || a_toDir.Len() < 1e-3f) {
				return a_from;
			}
			const float cur = std::atan2(a_from.y, a_from.x);
			const float tgt = std::atan2(a_toDir.y, a_toDir.x);
			float       diff = tgt - cur;
			while (diff > 3.14159265f) diff -= 6.2831853f;
			while (diff < -3.14159265f) diff += 6.2831853f;
			diff = std::clamp(diff, -a_maxRad, a_maxRad);
			const float ang = cur + diff;
			return { std::cos(ang) * speed, std::sin(ang) * speed };
		}

		// ---------- state ----------
		enum class Mode
		{
			kNone,         // vanilla game in control
			kDash,         // dash on the ground or in the air
			kSlide,        // sliding
			kAir,          // air momentum controlled by the mod
			kGroundCarry,  // landed / left a dash fast: momentum bleeds off on the ground
		};

		enum class Kind
		{
			kOnGround,
			kJumping,
			kInAir,
		};

		struct State
		{
			Mode  mode{ Mode::kNone };
			V2    hVel{};  // horizontal velocity controlled by the mod
			float vz{ 0.f };
			float airTime{ 0.f };  // time since the mod launched the player into the air

			V2    dashDir{};
			float dashElapsed{ 0.f };
			bool  dashStartedInAir{ false };
			float dashCooldown{ 0.f };
			float sinceDashEnd{ 99.f };
			float slopeLogTimer{ 0.f };
			float sinceGround{ 0.f };
			float lastGroundAngle{ 0.f };
			float sinceJump{ 10.f };
			float stickLogTimer{ 0.f };
			float hoverTime{ 0.f };
			float stickBlock{ 0.f };
			float groundDashAge{ -1.f };  // seconds since a ground dash (advanced jump window); < 0 = none

			float charges{ 3.f };
			int   airJumpsUsed{ 0 };
			int   airDashesUsed{ 0 };

			bool wasGrounded{ true };
			bool haveLastCmd{ false };
			V3   lastCmd{};

			std::chrono::steady_clock::time_point lastStep{};
		};

		State g_state;

		std::atomic<bool> g_pendingDash{ false };
		std::atomic<bool> g_pendingCrouch{ false };
		std::atomic<bool> g_pendingJump{ false };
		std::atomic<bool> g_crouchHeld{ false };
		// parkour (SkyParkour): climbed while holding crouch forward -> slide at max speed
		std::atomic<bool>  g_parkourEnded{ false };
		std::atomic<float> g_climbX{ 0.f };
		std::atomic<float> g_climbY{ 1.f };
		std::atomic<bool> g_resetRequested{ false };
		std::atomic<int>  g_fxEvents{ 0 };  // Fx::Event flags queued for the main thread

		// Ground probe (downward raycast from the feet), done on the main thread every frame.
		// g_probeDist: distance (game units) from the feet to the ground; < 0 = nothing in range.
		std::atomic<float> g_probeDist{ -1.f };
		std::atomic<float> g_probeNz{ 1.f };

		// downward speed (Havok/s) that reaches the ground in ~2 steps, at least StickDownSpeed
		float StickPull(float a_distGame, float a_dt)
		{
			const auto& s = GetSettings();
			float       v = s.stickDownSpeed;
			if (a_distGame > 0.f && a_dt > 0.f) {
				v = std::max(v, a_distGame * RE::bhkWorld::GetWorldScale() / a_dt * 0.5f);
			}
			return std::min(v, 30.f);
		}

		void Log(std::string_view a_msg);

		// Reads SkyParkour's behavior variable (or another configured one) to know when a climb ends.
		void WatchParkour(RE::PlayerCharacter* a_player)
		{
			const auto& s = GetSettings();
			static bool was = false;
			if (!s.parkourSlideEnabled || s.parkourVariable.empty()) {
				was = false;
				return;
			}
			const RE::BSFixedString var(s.parkourVariable.c_str());
			bool on = false;
			if (bool b = false; a_player->GetGraphVariableBool(var, b)) {
				on = b;
			} else if (int i = 0; a_player->GetGraphVariableInt(var, i)) {
				on = i != 0;
			}
			if (on && !was) {
				const float yaw = a_player->data.angle.z;
				g_climbX = std::sin(yaw);
				g_climbY = std::cos(yaw);
				Log("[parkour] climb started");
			} else if (!on && was) {
				g_parkourEnded = true;
				Log(std::format("[parkour] climb ended (crouch held={})", g_crouchHeld.load()));
			}
			was = on;
		}

		void ProbeGround(RE::PlayerCharacter* a_player)
		{
			const auto& s = GetSettings();
			auto        cell = a_player->GetParentCell();
			auto        world = cell ? cell->GetbhkWorld() : nullptr;
			if (!s.stickEnabled || !world || s.stickProbeDist <= 0.f) {
				g_probeDist = -1.f;
				return;
			}
			const float        scale = RE::bhkWorld::GetWorldScale();
			const RE::NiPoint3 pos = a_player->GetPosition();
			constexpr float    kUp = 30.f;  // start a little above the feet
			const float        len = kUp + s.stickProbeDist;

			RE::CFilter filter{};
			a_player->GetCollisionFilterInfo(filter);
			RE::bhkPickData pick{};
			pick.rayInput.from = RE::hkVector4(pos.x * scale, pos.y * scale, (pos.z + kUp) * scale, 0.f);
			pick.rayInput.to = RE::hkVector4(pos.x * scale, pos.y * scale, (pos.z - s.stickProbeDist) * scale, 0.f);
			pick.rayInput.filterInfo.filter = (filter.filter & 0xFFFF0000) | static_cast<std::uint32_t>(RE::COL_LAYER::kLOS);
			{
				RE::BSReadLockGuard lock(world->worldLock);
				world->PickObject(pick);
			}
			if (pick.rayOutput.HasHit()) {
				g_probeDist = pick.rayOutput.hitFraction * len - kUp;
				g_probeNz = pick.rayOutput.normal.quad.m128_f32[2];
			} else {
				g_probeDist = -1.f;
			}
		}

		void Log(std::string_view a_msg)
		{
			if (GetSettings().debugLog) {
				SKSE::log::info("{}", a_msg);
			}
		}

		std::atomic<float> g_chargesPublic{ -1.f };
		std::atomic<int>   g_modePublic{ 0 };
		std::atomic<bool>  g_advWindow{ false };
		std::atomic<bool>  g_jumpLock{ false };  // ground dash playing: only the advanced jump is allowed
		std::atomic<float> g_faceX{ 0.f };
		std::atomic<float> g_faceY{ 0.f };
		float              g_yawOffset{ 0.f };  // current visual offset (rad, counter-clockwise)

		// Rotates only the 3D model (third person) toward the dash/slide direction without touching the actor's heading
		// (so the camera doesn't turn). Runs after the player's Update, every frame.
		void ApplyFacing(RE::PlayerCharacter* a_player, float a_delta)
		{
			const auto& s = GetSettings();
			auto        root = a_player->Get3D1(false);
			auto        cam = RE::PlayerCamera::GetSingleton();
			if (!root || !cam || cam->IsInFirstPerson()) {
				g_yawOffset = 0.f;
				return;
			}
			// actor heading (0 = +Y, clockwise) and the model's current forward
			const float a = a_player->GetAngleZ();
			const V2    heading{ std::sin(a), std::cos(a) };
			auto&       R = root->local.rotate;
			const V2    model = V2{ R.entry[0][1], R.entry[1][1] }.Norm();
			if (model.Len() < 0.5f) {
				return;
			}
			auto angleBetween = [](V2 a_from, V2 a_to) {
				return std::atan2(a_from.x * a_to.y - a_from.y * a_to.x, a_from.Dot(a_to));
			};

			float     target = 0.f;
			const V2  face{ g_faceX.load(), g_faceY.load() };
			if (s.faceMoveDirection && face.Len() > 0.5f) {
				target = angleBetween(heading, face.Norm());
			}
			// smoothing (~0.08 s)
			float diff = target - g_yawOffset;
			while (diff > 3.14159265f) diff -= 6.2831853f;
			while (diff < -3.14159265f) diff += 6.2831853f;
			g_yawOffset += diff * std::min(1.f, a_delta * 12.f);
			if (std::abs(target) < 1e-3f && std::abs(g_yawOffset) < 1e-3f) {
				g_yawOffset = 0.f;
			}

			// how far the model is already rotated from the heading (the game may or may not have reset it)
			const float current = angleBetween(heading, model);
			const float delta = g_yawOffset - current;
			if (std::abs(delta) < 1e-4f) {
				return;
			}
			const float c = std::cos(delta), sn = std::sin(delta);
			RE::NiMatrix3 rz;
			rz.entry[0][0] = c;   rz.entry[0][1] = -sn; rz.entry[0][2] = 0.f;
			rz.entry[1][0] = sn;  rz.entry[1][1] = c;   rz.entry[1][2] = 0.f;
			rz.entry[2][0] = 0.f; rz.entry[2][1] = 0.f; rz.entry[2][2] = 1.f;
			R = rz * R;
			RE::NiUpdateData ctx{};
			root->Update(ctx);
		}

		// ---------- slide animation (main thread) ----------
		// The physical slide starts immediately; the animation depends on the graph leaving dodge/sprint and entering
		// sneak. That isn't always accepted on the first frame, so we retry for a few frames.
		std::atomic<bool> g_dodgeActive{ false };   // TKDodge sent and no TKDR_DodgeEnd yet
		std::atomic<int>  g_slideEnforceReq{ 0 };   // 1 = slide started, 2 = slide started from a dash
		float             g_enforceTime{ 0.f };     // retry time left
		bool              g_enforceDodge{ false };
		int               g_enforceTries{ 0 };
		bool              g_sneakStartOk{ false };  // the graph already accepted a SneakStart in this slide
		float             g_dodgeAge{ 99.f };
		std::atomic<bool> g_dodgeNew{ false };
		bool              g_airDashAnimOn{ false };
		std::chrono::steady_clock::time_point g_airDashAnimUntil{};
		int               g_sinkTimer{ 0 };

		struct GraphSink : RE::BSTEventSink<RE::BSAnimationGraphEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* a_event, RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
			{
				if (a_event && a_event->tag.data()) {
					const std::string_view tag = a_event->tag.c_str();
					if (tag == "TKDR_DodgeEnd"sv) {
						g_dodgeActive = false;
						Log("[diag] graph: TKDR_DodgeEnd");
					} else if (tag == "TKDR_DodgeStart"sv) {
						Log("[diag] graph: TKDR_DodgeStart");
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		GraphSink g_graphSink;

		void EnforceSlideAnim(RE::PlayerCharacter* a_player, float a_delta)
		{
			const auto& s = GetSettings();
			if (--g_sinkTimer <= 0) {
				g_sinkTimer = 60;
				a_player->AddAnimationGraphEventSink(&g_graphSink);  // no duplicates; re-added after a 3D/camera change
			}
			if (g_dodgeNew.exchange(false)) {
				g_dodgeAge = 0.f;
			}
			g_dodgeAge += a_delta;
			if (g_dodgeAge > 1.5f) {
				g_dodgeActive = false;  // safety in case the end event never arrives
			}

			if (const int req = g_slideEnforceReq.exchange(0); req != 0) {
				g_enforceTime = 0.5f;
				g_enforceDodge = req == 2 || g_dodgeActive.load();
				g_enforceTries = 0;
				g_sneakStartOk = false;
			}
			if (g_enforceTime <= 0.f) {
				return;
			}
			g_enforceTime -= a_delta;
			if (static_cast<Mode>(g_modePublic.load()) != Mode::kSlide || (s.crouchIsHold && !g_crouchHeld.load())) {
				g_enforceTime = 0.f;
				return;
			}
			++g_enforceTries;
			auto state = a_player->AsActorState();
			if (state->IsSprinting()) {
				StopSprint(a_player);
			}
			if (g_enforceDodge && !s.dashCancelEvent.empty()) {
				if (g_dodgeActive.load()) {
					const bool ok = a_player->NotifyAnimationGraph(RE::BSFixedString(s.dashCancelEvent.c_str()));
					Log(std::format("[diag] slide: '{}' -> {} (try {})", s.dashCancelEvent, ok, g_enforceTries));
				} else {
					g_enforceDodge = false;
				}
			}
			bool graphSneak = false;
			a_player->GetGraphVariableBool("IsSneaking"sv, graphSneak);
			if (!state->IsSneaking() || !graphSneak) {
				// force sneak (the game refuses to sneak during sprint/dodge)
				state->actorState1.sneaking = 1;
				if (g_sneakStartOk) {
					return;  // already accepted: don't resend (only keep the sneak flag)
				}
				const bool ok = a_player->NotifyAnimationGraph("SneakStart"sv);
				g_sneakStartOk = ok;
				Log(std::format("[diag] slide: forcing sneak (sneak={} graph={}) SneakStart -> {} (try {})",
					state->IsSneaking(), graphSneak, ok, g_enforceTries));
			} else if (!g_enforceDodge) {
				g_enforceTime = 0.f;  // done
			}
		}

		// Hold-to-crouch: the key being held is the source of truth. If it was released and the game is still
		// sneaking (quick tap, vanilla toggle refused, sneak forced by the slide) -> force standing up.
		float g_unsneakTimer{ 0.f };
		int   g_unsneakTries{ 0 };

		void SyncHeldCrouch(RE::PlayerCharacter* a_player, float a_delta)
		{
			const auto& s = GetSettings();
			auto        state = a_player->AsActorState();
			if (!s.enabled || !s.crouchIsHold || g_crouchHeld.load() || !state->IsSneaking()) {
				g_unsneakTimer = 0.f;
				g_unsneakTries = 0;
				return;
			}
			g_unsneakTimer += a_delta;
			if (g_unsneakTimer < 0.05f) {
				return;  // give the game's normal toggle a frame or two to stand up
			}
			state->actorState1.sneaking = 0;
			const bool ok = a_player->NotifyAnimationGraph("SneakStop"sv);
			if (++g_unsneakTries <= 3 || g_unsneakTries % 30 == 0) {
				Log(std::format("[diag] Ctrl released but still sneaking: standing up (SneakStop -> {}, try {})", ok, g_unsneakTries));
			}
		}

		// Long slide: the animation (SprintSlide) is ~1.18 s and ends "getting up" (Recovery annotation at
		// ~0.78 s). After SlideAnimHoldTime in the slide we freeze the pose: the player's animation Update
		// runs with delta 0 until the slide ends.
		float g_slideAnimAge{ 0.f };
		bool  g_holdPose{ false };

		void UpdatePoseHold(float a_delta)
		{
			const auto& s = GetSettings();
			if (static_cast<Mode>(g_modePublic.load()) == Mode::kSlide && s.slideAnimHoldTime > 0.f) {
				g_slideAnimAge += a_delta;
				const bool hold = g_slideAnimAge >= s.slideAnimHoldTime;
				if (hold && !g_holdPose) {
					Log("[diag] slide: pose frozen");
				}
				g_holdPose = hold;
			} else {
				g_slideAnimAge = 0.f;
				g_holdPose = false;
			}
		}

		struct UpdateAnimationHook
		{
			static void thunk(RE::PlayerCharacter* a_this, float a_delta)
			{
				func(a_this, g_holdPose ? 0.f : a_delta * Perks::AnimDeltaMult(a_this));
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		struct PlayerUpdateHook
		{
			static void thunk(RE::PlayerCharacter* a_this, float a_delta)
			{
				func(a_this, a_delta);
				ProbeGround(a_this);
				WatchParkour(a_this);
				if (static_cast<Mode>(g_modePublic.load()) == Mode::kSlide && a_this->AsActorState()->IsSprinting()) {
					StopSprint(a_this);  // holding sprint doesn't interrupt the slide
				}
				EnforceSlideAnim(a_this, a_delta);
				SyncHeldCrouch(a_this, a_delta);
				UpdatePoseHold(a_delta);
				{
					const int mode = g_modePublic.load();
					Perks::Update(a_this, a_delta);
					Fx::Update(a_this, a_delta, mode, static_cast<Mode>(mode) == Mode::kDash, g_fxEvents.exchange(0));
				}
				ApplyFacing(a_this, a_delta);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
		std::atomic<bool>  g_slidePreset{ false };
		std::atomic<bool>  g_sprintSlide{ false };

		// Sends an event to the player's behavior graph on the main thread (empty = nothing).
		void SendAnimEvent(const std::string& a_event)
		{
			if (a_event.empty()) {
				return;
			}
			Log(std::format("anim event '{}'", a_event));
			SKSE::GetTaskInterface()->AddTask([a_event]() {
				if (auto p = RE::PlayerCharacter::GetSingleton()) {
					p->NotifyAnimationGraph(RE::BSFixedString(a_event.c_str()));
				}
			});
		}

		// Flags the slide in a player actor value (Variable10 by default) so OAR can swap animations.
		void SetAnimFlag(float a_value)
		{
			const int av = GetSettings().slideActorValue;
			if (av < 0 || av >= static_cast<int>(RE::ActorValue::kTotal)) {
				return;
			}
			SKSE::GetTaskInterface()->AddTask([av, a_value]() {
				if (auto p = RE::PlayerCharacter::GetSingleton()) {
					p->AsActorValueOwner()->SetActorValue(static_cast<RE::ActorValue>(av), a_value);
				}
			});
		}

		// Unarmed with fists raised, the game's arm pose fights the slide animation:
		// lower the fists when the slide starts (and, if configured, raise them again when it ends).
		std::atomic<bool> g_fistsSheathed{ false };

		void SetSlideFlag(bool a_on)
		{
			SetAnimFlag(a_on ? 1.f : 0.f);
			const auto& s = GetSettings();
			if (!s.slideSheatheFists) {
				return;
			}
			const bool redraw = s.slideRedrawFists;
			SKSE::GetTaskInterface()->AddTask([a_on, redraw]() {
				auto p = RE::PlayerCharacter::GetSingleton();
				if (!p) {
					return;
				}
				if (a_on) {
					const bool unarmed = !p->GetEquippedObject(false) && !p->GetEquippedObject(true);
					if (p->AsActorState()->IsWeaponDrawn() && unarmed) {
						p->DrawWeaponMagicHands(false);
						g_fistsSheathed = true;
						Log("slide: fists lowered (unarmed)");
					}
				} else if (g_fistsSheathed.exchange(false) && redraw) {
					p->DrawWeaponMagicHands(true);
					Log("slide: fists raised again");
				}
			});
		}

		void Notify(const char* a_msg)
		{
			SKSE::GetTaskInterface()->AddTask([a_msg]() { RE::SendHUDMessage::ShowHUDMessage(a_msg, nullptr, true); });
		}

		// ---------- direction ----------
		V2 Heading(RE::PlayerCharacter* a_player)
		{
			if (GetSettings().directionSource == 0) {
				if (auto cam = RE::PlayerCamera::GetSingleton(); cam && cam->cameraRoot) {
					const auto& r = cam->cameraRoot->world.rotate;
					V2 f{ r.entry[0][1], r.entry[1][1] };  // local Y axis (forward) in world space
					if (f.Len() > 0.05f) {
						return f.Norm();
					}
				}
			}
			const float a = a_player->GetAngleZ();
			return { std::sin(a), std::cos(a) };
		}

		// stick/WASD direction in world space; returns {0,0} with no input
		V2 InputDir(RE::PlayerCharacter* a_player)
		{
			auto controls = RE::PlayerControls::GetSingleton();
			if (!controls) {
				return {};
			}
			const auto mv = controls->data.moveInputVec;
			V2         in{ mv.x, mv.y };
			if (in.Len() < 0.15f) {
				return {};
			}
			const V2 fwd = Heading(a_player);
			const V2 right{ fwd.y, -fwd.x };
			return (right * in.x + fwd * in.y).Norm();
		}

		// vertical speed that keeps the movement glued to the surface (slope)
		float TangentVz(V2 a_h, const V3& a_n)
		{
			const float nz = std::max(a_n.z, 0.3f);
			return -(a_n.x * a_h.x + a_n.y * a_h.y) / nz;
		}

		V3 SurfaceNormal(const RE::bhkCharacterController* a_ctrl)
		{
			if (a_ctrl->surfaceInfo.supportedState.get() != RE::hkpSurfaceInfo::SupportedState::kUnsupported) {
				V3 n = Load(a_ctrl->surfaceInfo.surfaceNormal);
				const float l = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
				if (l > 0.5f && n.z > 0.f) {
					return { n.x / l, n.y / l, n.z / l };
				}
			}
			return { 0.f, 0.f, 1.f };
		}

		int MaxCharges()
		{
			const int base = GetSettings().maxCharges;
			return base > 0 ? base + Perks::BonusCharges() : 0;
		}

		// ---------- costs ----------
		bool TrySpendCharge(RE::PlayerCharacter* a_player)
		{
			const auto& s = GetSettings();
			if (s.maxCharges > 0 && g_state.charges < 1.f) {
				if (s.notifyOutOfCharges) {
					Notify("Out of movement stamina");
				}
				return false;
			}
			if (s.skyrimStaminaCostPerCharge > 0.f) {
				auto av = a_player->AsActorValueOwner();
				if (av->GetActorValue(RE::ActorValue::kStamina) < s.skyrimStaminaCostPerCharge) {
					if (s.notifyOutOfCharges) {
						Notify("Not enough stamina");
					}
					return false;
				}
				const float cost = s.skyrimStaminaCostPerCharge;
				SKSE::GetTaskInterface()->AddTask([cost]() {
					if (auto p = RE::PlayerCharacter::GetSingleton()) {
						p->AsActorValueOwner()->DamageActorValue(RE::ActorValue::kStamina, cost);
					}
				});
			}
			if (s.maxCharges > 0) {
				g_state.charges -= 1.f;
			}
			return true;
		}

		// Makes the fall damage calculation start from the current highest point.
		void RefreshFallStart(RE::PlayerCharacter* a_player, RE::bhkCharacterController* a_ctrl, bool a_force)
		{
			if (!GetSettings().preventFallDamage) {
				return;
			}
			const float z = a_player->GetPositionZ();
			if (a_force || z > a_ctrl->fallStartHeight) {
				a_ctrl->fallStartHeight = z;
				a_ctrl->fallTime = 0.f;
			}
		}

		// ---------- actions ----------
		void StartSlide(float a_speed, V2 a_dir)
		{
			const auto& s = GetSettings();
			if (a_dir.Len() < 1e-3f) {
				return;
			}
			g_state.mode = Mode::kSlide;
			const float pm = Perks::SpeedMult();  // Stamina Mastery II
			g_state.hVel = a_dir.Norm() * std::min(a_speed * pm, s.slideMaxSpeed * pm);
			Log(std::format("slide start v={:.2f}", a_speed));
		}

		void EnterAir(V2 a_h, float a_vz)
		{
			g_state.mode = Mode::kAir;
			g_state.hVel = a_h;
			g_state.vz = a_vz;
			g_state.airTime = 0.f;
			g_state.haveLastCmd = false;
		}

		void EndDash(bool a_grounded, const V3& a_actual)
		{
			const auto& s = GetSettings();
			g_state.sinceDashEnd = 0.f;
			g_state.dashCooldown = s.dashCooldown;
			const V2 exitVel = g_state.dashDir * (g_state.dashStartedInAir ? s.airDashExitSpeed : s.dashExitSpeed);
			if (a_grounded && g_crouchHeld.load()) {
				// holding crouch when the dash ends: chain straight into a slide
				StartSlide(s.dashSpeed * s.dashSlideSpeedMult, g_state.dashDir);
			} else if (a_grounded) {
				g_state.mode = Mode::kGroundCarry;
				g_state.hVel = exitVel;
			} else {
				EnterAir(exitVel, g_state.dashStartedInAir ? s.airDashVerticalSpeed : a_actual.z);
			}
		}

		// jump during the dash: Deadlock's "dash-jump"
		void DoDashJump(float a_vanillaVz)
		{
			const auto& s = GetSettings();
			const float t = g_state.dashElapsed / s.dashDuration;
			float       h;
			const char* kind;
			if (t < s.dashJumpWindowStart) {
				h = s.dashExitSpeed + (s.dashJumpHorizontalSpeed - s.dashExitSpeed) * s.earlyDashJumpMult;
				kind = "early (jump-dash)";
			} else if (t <= s.dashJumpWindowEnd) {
				h = s.dashJumpHorizontalSpeed;
				kind = "perfect";
			} else {
				h = s.dashExitSpeed;
				kind = "late";
			}
			g_state.sinceDashEnd = 0.f;
			g_state.dashCooldown = s.dashCooldown;
			EnterAir(g_state.dashDir * h, std::max(a_vanillaVz, s.dashJumpVerticalSpeed));
			Log(std::format("dash-jump {} t={:.2f}", kind, t));
		}

		// advanced jump (Deadlock): a jump in the window right after a ground dash.
		// Launches forward faster than the dash and higher than a normal jump.
		void DoAdvancedJump(RE::PlayerCharacter* a_player, RE::bhkCharacterController* a_ctrl, float a_vanillaVz)
		{
			const auto& s = GetSettings();
			V2          dir = g_state.dashDir.Len() > 0.5f ? g_state.dashDir : Heading(a_player);
			if (const V2 in = InputDir(a_player); in.Len() > 0.f && in.Dot(dir) > 0.f) {
				dir = in;  // can be aimed a little, as long as it's forward
			}
			g_state.groundDashAge = -1.f;
			g_state.sinceDashEnd = 10.f;  // don't chain into a dash-slide
			const float hs = s.advJumpHorizontalSpeed * Perks::SpeedMult();
			EnterAir(dir * hs, std::max(a_vanillaVz, s.advJumpVerticalSpeed));
			Perks::OnAdvancedJump();
			RefreshFallStart(a_player, a_ctrl, true);
			g_fxEvents.fetch_or(Fx::kAirJump);
			Log(std::format("ADVANCED JUMP h={:.1f} vz={:.1f} (perk x{:.2f})", hs, s.advJumpVerticalSpeed, Perks::SpeedMult()));
		}

		// jump during slide/momentum: keeps the horizontal speed
		void DoMomentumJump(float a_vanillaVz)
		{
			const auto& s = GetSettings();
			V2          h = g_state.hVel;
			const float speed = std::min(h.Len() + s.slideJumpBoost, s.slideJumpMaxSpeed);
			h = h.Norm() * speed;
			EnterAir(h, std::max(a_vanillaVz, s.airJumpVerticalSpeed));
			Log(std::format("slide-jump v={:.2f}", speed));
		}

		bool TryAirJump(RE::PlayerCharacter* a_player, RE::bhkCharacterController* a_ctrl, const V3& a_actual)
		{
			const auto& s = GetSettings();
			if (g_state.airJumpsUsed >= s.maxAirJumps) {
				return false;
			}
			if (s.airJumpCostsCharge && !TrySpendCharge(a_player)) {
				return false;
			}
			g_state.airJumpsUsed++;

			V2 h = (g_state.mode == Mode::kAir || g_state.mode == Mode::kDash) ? g_state.hVel : V2{ a_actual.x, a_actual.y };
			if (g_state.mode == Mode::kDash) {
				h = g_state.dashDir * s.dashExitSpeed;
			}
			const V2 dir = InputDir(a_player);
			if (dir.Len() > 0.f) {
				h = dir * std::max(h.Len() * s.airJumpMomentumKeep, s.airJumpHorizontalSpeed);
			} else {
				h = h * s.airJumpMomentumKeep;
			}
			EnterAir(h, s.airJumpVerticalSpeed);
			RefreshFallStart(a_player, a_ctrl, true);
			Log("double jump");
			g_fxEvents.fetch_or(Fx::kAirJump);
			SendAnimEvent(s.airJumpEvent);
			return true;
		}

		bool TryStartDash(RE::PlayerCharacter* a_player, RE::bhkCharacterController* a_ctrl, bool a_grounded)
		{
			const auto& s = GetSettings();
			if (g_state.mode == Mode::kDash || g_state.dashCooldown > 0.f) {
				return false;
			}
			if (s.noDashWhileCrouched && (g_state.mode == Mode::kSlide || a_player->IsSneaking() || g_crouchHeld.load())) {
				return false;  // no dashing while sliding or crouched
			}
			if (!a_grounded && g_state.airDashesUsed >= s.maxAirDashes) {
				return false;
			}
			V2 dir = InputDir(a_player);
			if (dir.Len() < 1e-3f) {
				if (!s.dashWithoutInputGoesForward) {
					return false;
				}
				dir = Heading(a_player);
			}
			if (!TrySpendCharge(a_player)) {
				return false;
			}
			if (!a_grounded) {
				g_state.airDashesUsed++;
				RefreshFallStart(a_player, a_ctrl, true);
			}
			g_state.mode = Mode::kDash;
			g_state.dashDir = dir;
			const bool airAnim = !a_grounded && s.airDashAnimValue > 0.f && s.slideActorValue >= 0;
			{
				// animation event based on the dash direction relative to the camera/character
				const V2    fwd = Heading(a_player);
				const V2    right{ fwd.y, -fwd.x };
				const float f = dir.Dot(fwd), r = dir.Dot(right);
				if (airAnim) {
					// air dash: dive animation through OAR (actor value flag), without TK Dodge's roll
					// (the flag is set in the physics hook)
				} else if (s.dashAlwaysForwardAnim) {
					SendAnimEvent(s.dashEventForward);  // the model is turned toward the dash direction
				} else if (std::abs(f) >= std::abs(r)) {
					SendAnimEvent(f >= 0.f ? s.dashEventForward : s.dashEventBack);
				} else {
					SendAnimEvent(r >= 0.f ? s.dashEventRight : s.dashEventLeft);
				}
			}
			if (!airAnim) {
				g_dodgeActive = true;
				g_dodgeNew = true;
			}
			g_fxEvents.fetch_or(Fx::kDash);
			g_state.dashElapsed = 0.f;
			g_state.dashStartedInAir = !a_grounded;
			g_state.groundDashAge = a_grounded ? 0.f : -1.f;
			g_state.hVel = dir * ((a_grounded ? s.dashSpeed : s.airDashSpeed) * Perks::SpeedMult());
			g_state.vz = 0.f;
			Log(a_grounded ? "dash" : "air dash");
			return true;
		}

		bool IsBlocked(RE::PlayerCharacter* a_player)
		{
			const auto& s = GetSettings();
			if (!s.enabled) {
				return true;
			}
			if (a_player->IsOnMount() || a_player->IsInKillMove() || a_player->IsInRagdollState()) {
				return true;
			}
			auto state = a_player->AsActorState();
			if (state->IsSwimming() || state->IsFlying()) {
				return true;
			}
			if (s.disableWhenWeaponDrawn && state->IsWeaponDrawn()) {
				return true;
			}
			return false;
		}

		// ---------- diagnostics (DebugLog) ----------
		std::atomic<std::uint32_t> g_diagCalls[3]{};
		std::atomic<std::uint32_t> g_diagPlayer[3]{};
		std::atomic<std::uint32_t> g_diagMismatchLogged{ 0 };
		V3                         g_diagVanilla{};
		V3                         g_diagWritten{};
		bool                       g_diagWroteLast{ false };
		std::atomic<std::int64_t>  g_diagLastLog{ 0 };

		const char* ModeName(Mode a_m)
		{
			switch (a_m) {
			case Mode::kNone: return "None";
			case Mode::kDash: return "Dash";
			case Mode::kSlide: return "Slide";
			case Mode::kAir: return "Air";
			case Mode::kGroundCarry: return "GroundCarry";
			}
			return "?";
		}

		void DiagTick()
		{
			if (!GetSettings().debugLog) {
				return;
			}
			const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
			auto       last = g_diagLastLog.load();
			if (nowMs - last < 2000 || !g_diagLastLog.compare_exchange_strong(last, nowMs)) {
				return;
			}
			std::uint32_t c[3], p[3];
			for (int i = 0; i < 3; ++i) {
				c[i] = g_diagCalls[i].exchange(0);
				p[i] = g_diagPlayer[i].exchange(0);
			}
			std::string extra = "no player/ctrl";
			if (auto player = RE::PlayerCharacter::GetSingleton()) {
				if (auto ctrl = player->GetCharController()) {
					const V3 ov = Load(ctrl->outVelocity), iv = Load(ctrl->initialVelocity), vm = Load(ctrl->velocityMod);
					RE::hkVector4 lv;
					ctrl->GetLinearVelocityImpl(lv);
					const V3 l = Load(lv);
					extra = std::format(
						"ctxState={} wantState={} outVel=({:.2f},{:.2f},{:.2f}) initVel=({:.2f},{:.2f},{:.2f}) velMod=({:.2f},{:.2f},{:.2f}) linVel=({:.2f},{:.2f},{:.2f}) |linVelXY|={:.2f}",
						static_cast<int>(ctrl->context.currentState), static_cast<int>(ctrl->wantState),
						ov.x, ov.y, ov.z, iv.x, iv.y, iv.z, vm.x, vm.y, vm.z, l.x, l.y, l.z, std::sqrt(l.x * l.x + l.y * l.y));
				}
			}
			SKSE::log::info(
				"[diag] calls ground/jump/air={}/{}/{} player={}/{}/{} mode={} charges={:.2f} vanilla=({:.2f},{:.2f},{:.2f}) written{}=({:.2f},{:.2f},{:.2f}) {}",
				c[0], c[1], c[2], p[0], p[1], p[2], ModeName(g_state.mode), g_state.charges,
				g_diagVanilla.x, g_diagVanilla.y, g_diagVanilla.z, g_diagWroteLast ? "" : "(nada)",
				g_diagWritten.x, g_diagWritten.y, g_diagWritten.z, extra);
		}

		// ---------- main step ----------
		// Called after the state's physics (bhkCharacterState vfunc 0x08) has already computed ctrl->outVelocity.
		void OnStateUpdate(Kind a_kind, RE::PlayerCharacter* player, RE::bhkCharacterController* ctrl)
		{
			g_diagPlayer[static_cast<int>(a_kind)]++;
			g_diagVanilla = Load(ctrl->outVelocity);
			g_diagWroteLast = false;

			const auto& s = GetSettings();
			auto&       st = g_state;

			// step far from the previous one (menu, loading, swimming...) => start clean
			const auto now = std::chrono::steady_clock::now();
			if (g_resetRequested.exchange(false) ||
				st.lastStep.time_since_epoch().count() == 0 ||
				now - st.lastStep > std::chrono::milliseconds(500)) {
				const float keepCharges = st.lastStep.time_since_epoch().count() == 0 ? static_cast<float>(s.maxCharges) : st.charges;
				st = State{};
				st.charges = keepCharges;
			}
			st.lastStep = now;

			if (IsBlocked(player)) {
				if (g_pendingDash || g_pendingCrouch || g_pendingJump) {
					Log("[diag] input dropped: IsBlocked (mounted/swimming/killmove/ragdoll/weapon)");
				}
				st.mode = Mode::kNone;
				g_jumpLock = false;
				g_advWindow = false;
				g_pendingDash = false;
				g_pendingCrouch = false;
				g_pendingJump = false;
				return;
			}

			float dt = ctrl->stepInfo.deltaTime;
			if (!(dt > 0.f && dt < 0.1f)) {
				dt = 1.f / 60.f;
			}

			const bool    rawGrounded = a_kind == Kind::kOnGround;
			RE::hkVector4 linVel;
			ctrl->GetLinearVelocityImpl(linVel);
			const V3 actual = Load(linVel);
			const V3 vanilla = Load(ctrl->outVelocity);
			const V3 n = SurfaceNormal(ctrl);
			const float surfAngle = std::acos(std::clamp(n.z, -1.f, 1.f)) * 57.29578f;

			// ---- ground "magnetism" (slide / ground dash / momentum) ----
			// The game's controller treats steep slopes (up to StickMaxAngle) as "unsupported", and on
			// bumps the character takes off. In those cases we keep treating it as ground and pull down.
			if (rawGrounded) {
				st.sinceGround = 0.f;
				st.lastGroundAngle = surfAngle;
			} else {
				st.sinceGround += dt;
			}
			if (a_kind == Kind::kJumping || g_pendingJump.load()) {
				st.sinceJump = 0.f;
			} else {
				st.sinceJump = std::min(st.sinceJump + dt, 10.f);
			}
			bool stuck = false;
			bool gapPull = false;  // grounded for the game, but the probe sees a gap under the feet: pull before taking off
			// main-thread raycast: ground right below the feet (and not too steep)
			const float probeDist = g_probeDist.load();
			const float probeAngle = std::acos(std::clamp(g_probeNz.load(), -1.f, 1.f)) * 57.29578f;
			const bool  probeNear = probeDist >= 0.f && probeDist < s.stickProbeDist && probeAngle < s.stickMaxAngle;
			{
				// normal walking also sticks (as long as we didn't just jump and aren't going up)
				// (no vz check: on rough terrain bumps throw the character upward)
				// going up (stairs, uphill: the game asks for vz > 0) never pulls down while walking, or the step gets stuck
				const bool walkStick = s.stickWhileWalking && st.mode == Mode::kNone && st.sinceJump > 0.6f && vanilla.z <= s.stickWalkMaxUpVz && actual.z <= s.stickWalkMaxUpVz;
				const bool stickMode = walkStick || st.mode == Mode::kSlide || st.mode == Mode::kGroundCarry || (st.mode == Mode::kDash && !st.dashStartedInAir);
				if (!rawGrounded && s.stickEnabled && a_kind == Kind::kInAir && stickMode && !g_pendingJump.load()) {
					const bool steepContact = ctrl->surfaceInfo.supportedState.get() != RE::hkpSurfaceInfo::SupportedState::kUnsupported &&
					                          surfAngle < s.stickMaxAngle;
					const bool grace = st.sinceGround < s.stickGraceTime && st.lastGroundAngle < s.stickMaxAngle;
					stuck = (steepContact || probeNear || grace) && st.stickBlock <= 0.f;
				}
				// walking: the "gap" only pulls going down (stair steps and edges fool the probe going up)
				const bool gapAllowed = st.mode != Mode::kNone || actual.z < -0.5f;
				if (rawGrounded && s.stickEnabled && stickMode && gapAllowed && !g_pendingJump.load() && probeNear && probeDist > s.stickGapMin) {
					gapPull = true;
				}
				// safety: if 'stuck' but not really falling (caught on an edge, floating), release for a while
				st.stickBlock = std::max(0.f, st.stickBlock - dt);
				if (stuck && !probeNear && actual.z > -1.f) {
					st.hoverTime += dt;
					if (st.hoverTime > 0.15f) {
						st.stickBlock = 0.6f;
						st.hoverTime = 0.f;
						stuck = false;
						Log("[diag] magnetism released (no real ground)");
					}
				} else {
					st.hoverTime = 0.f;
				}
			}
			const bool grounded = rawGrounded || stuck;
			st.stickLogTimer -= dt;
			if ((stuck || gapPull) && st.stickLogTimer <= 0.f) {
				st.stickLogTimer = 0.5f;
				Log(std::format("[diag] magnetism{}: mode={} angle={:.1f} vz={:.2f} probe={:.0f} ({:.0f} deg)", gapPull ? " (gap)" : "", ModeName(st.mode), surfAngle, actual.z, probeDist, probeAngle));
			}
			// ---- timers / stamina ----
			st.dashCooldown = std::max(0.f, st.dashCooldown - dt);
			st.sinceDashEnd += dt;
			if (s.maxCharges > 0 && (grounded || s.regenInAir)) {
				st.charges = std::min(static_cast<float>(MaxCharges()), st.charges + dt / s.chargeRegenTime * Perks::RegenMult());
			}

			// ---- ground/air transitions ----
			if (grounded && !st.wasGrounded) {
				st.airJumpsUsed = 0;
				st.airDashesUsed = 0;
				if (st.mode == Mode::kAir && (st.vz <= 0.f || st.airTime > 0.2f)) {
					const float speed = st.hVel.Len();
					const bool  crouching = g_crouchHeld.load() || player->IsSneaking();
					if (s.landIntoSlideWhenCrouching && crouching && speed > s.slideEndSpeed + 1.f) {
						StartSlide(speed, st.hVel);
					} else {
						st.mode = Mode::kGroundCarry;
					}
				} else if (st.mode == Mode::kNone && s.landIntoSlideWhenCrouching) {
					// a normal jump landing crouched and fast also becomes a slide
					const V2 act{ actual.x, actual.y };
					if (g_crouchHeld.load() && act.Len() >= s.slideMinStartSpeed) {
						StartSlide(act.Len(), act);
					}
				}
			} else if (!grounded && st.wasGrounded) {
				if (st.mode == Mode::kSlide || st.mode == Mode::kGroundCarry) {
					EnterAir(st.hVel, actual.z);  // left a ledge with momentum
				}
			}
			st.wasGrounded = grounded;

			// ---- pending inputs ----
			const bool jumpPressed = g_pendingJump.exchange(false);

			// climb ended while holding crouch toward the front of what was climbed: slide at max speed
			if (g_parkourEnded.exchange(false) && s.parkourSlideEnabled && g_crouchHeld.load() && st.mode != Mode::kSlide) {
				const V2 climb{ g_climbX.load(), g_climbY.load() };
				V2       dir = InputDir(player);
				if (dir.Len() < 0.1f) {
					dir = climb;  // no direction pressed: keep going forward
				}
				const float dot = dir.Dot(climb);
				if (dot >= s.parkourSlideMinDot) {
					StartSlide(s.slideMaxSpeed, dir);
					Log(std::format("[parkour] slide after climb (dot={:.2f})", dot));
				} else {
					Log(std::format("[parkour] climb ended, direction is not forward (dot={:.2f})", dot));
				}
			}

			if (g_pendingDash.exchange(false)) {
				const bool ok = TryStartDash(player, ctrl, grounded);
				Log(std::format("[diag] dash requested in hook: ok={} grounded={} mode={} cooldown={:.2f} charges={:.2f}",
					ok, grounded, ModeName(st.mode), st.dashCooldown, st.charges));
			}

			if (g_pendingCrouch.exchange(false)) {
				Log(std::format("[diag] crouch in hook: grounded={} mode={} |vel|={:.2f} sprint={}",
					grounded, ModeName(st.mode), std::sqrt(actual.x * actual.x + actual.y * actual.y), player->AsActorState()->IsSprinting()));
				if (st.mode == Mode::kDash) {
					if (grounded) {
						// dash-slide: Ctrl during the dash cancels into a slide
						st.sinceDashEnd = 0.f;
						st.dashCooldown = s.dashCooldown;
						StartSlide(s.dashSpeed * s.dashSlideSpeedMult, st.dashDir);
					} else {
						// dash cancel in the air
						EndDash(false, actual);
					}
				} else if (st.mode == Mode::kSlide) {
					st.mode = Mode::kGroundCarry;  // pressing again ends the slide
				} else if (grounded) {
					const V2 act{ actual.x, actual.y };
					V2       dir = act.Len() > 0.5f ? act.Norm() : InputDir(player);
					if (dir.Len() < 1e-3f) {
						dir = Heading(player);
					}
					float speed = std::max(act.Len(), st.mode == Mode::kGroundCarry ? st.hVel.Len() : 0.f);
					if (st.mode == Mode::kGroundCarry && st.hVel.Len() > 0.5f) {
						dir = st.hVel.Norm();
					}
					if (st.sinceDashEnd < s.dashSlideWindow) {
						StartSlide(std::max(speed, s.dashSpeed * s.dashSlideSpeedMult), dir);
					} else if (g_sprintSlide.exchange(false) || player->AsActorState()->IsSprinting()) {
						StartSlide(std::max(speed, s.sprintSlideStartSpeed), dir);
					} else if (speed >= s.slideMinStartSpeed) {
						StartSlide(std::max(speed, s.runSlideStartSpeed), dir);
					} else if (s.slideSlopeEnabled && surfAngle >= s.slideSlopeMinAngleDown) {
						// slope going the way the player is heading: the slide always starts, even when slow
						const V2 down = V2{ n.x, n.y }.Norm();
						V2       want = act.Len() > 0.5f ? act.Norm() : InputDir(player);
						if (want.Len() < 1e-3f) {
							want = Heading(player);
						}
						if (down.Len() > 0.5f && want.Norm().Dot(down) > s.slideDownhillMinDot) {
							Log(std::format("[diag] downhill slide: angle={:.1f}", surfAngle));
							StartSlide(std::max(speed, s.slideDownhillStartSpeed), want);
						}
					}
				}
			}

			g_sprintSlide = false;  // only applies to this step's crouch press

			if ((s.slideEndsOnCrouchRelease || s.crouchIsHold) && st.mode == Mode::kSlide && !g_crouchHeld.load()) {
				st.mode = Mode::kGroundCarry;
			}

			// ---- jumps ----
			// advanced jump window: AdvJumpDelay s after a ground dash, lasts AdvJumpWindow s
			if (st.groundDashAge >= 0.f) {
				st.groundDashAge += dt;
				if (st.groundDashAge > s.advJumpDelay + s.advJumpWindow || st.mode == Mode::kAir) {
					st.groundDashAge = -1.f;
				}
			}
			const bool advWindow = s.advJumpEnabled && st.groundDashAge >= s.advJumpDelay;
			// during the ground dash (until the animation ends) no other jump is allowed; a slide unlocks it
			const bool jumpLock = s.advJumpEnabled && !advWindow && !st.dashStartedInAir &&
			                      (st.mode == Mode::kDash || (st.mode == Mode::kGroundCarry && st.sinceDashEnd < s.dashAnimLockTime));
			g_advWindow = advWindow;
			g_jumpLock = jumpLock;
			if (advWindow && (a_kind == Kind::kJumping || (jumpPressed && grounded))) {
				if (TrySpendCharge(player)) {
					DoAdvancedJump(player, ctrl, std::max(vanilla.z, 0.f));
				} else {
					Log("advanced jump: no stamina");
				}
			} else if (jumpLock && (jumpPressed || a_kind == Kind::kJumping)) {
				Log("jump blocked (dash playing, outside the window)");
			} else if (a_kind == Kind::kJumping && (st.mode == Mode::kDash || st.mode == Mode::kSlide || st.mode == Mode::kGroundCarry)) {
				// the game started a normal jump: we turn it into a dash-jump / slide-jump
				if (st.mode == Mode::kDash) {
					DoDashJump(vanilla.z);
				} else {
					DoMomentumJump(vanilla.z);
				}
			} else if (jumpPressed) {
				if (grounded) {
					// we do the jump ourselves during dash/slide (the game may block jumping while crouched)
					if (st.mode == Mode::kDash) {
						DoDashJump(0.f);
					} else if (st.mode == Mode::kSlide || (st.mode == Mode::kGroundCarry && st.hVel.Len() > s.slideMinStartSpeed)) {
						DoMomentumJump(0.f);
					}
				} else if (a_kind == Kind::kInAir || st.mode == Mode::kAir) {
					TryAirJump(player, ctrl, actual);
				}
			}

			// ---- apply the current mode ----
			V3 out = vanilla;
			switch (st.mode) {
			case Mode::kNone:
				st.haveLastCmd = false;
				if (stuck || gapPull) {
					out.z = std::min(out.z, -StickPull(probeNear ? probeDist : -1.f, dt));  // walking downhill: pull to the ground
					Store(ctrl->outVelocity, out);
				}
				return;  // vanilla

			case Mode::kDash:
				{
					st.dashElapsed += dt;
					const V2 h = st.dashDir * ((st.dashStartedInAir ? s.airDashSpeed : s.dashSpeed) * Perks::SpeedMult());
					if (grounded) {
						out = { h.x, h.y, TangentVz(h, n) - 0.5f };
					} else {
						if (st.dashStartedInAir) {
							st.vz = s.airDashVerticalSpeed;
						} else {
							st.vz = (st.haveLastCmd ? st.vz : actual.z) - s.airGravity * dt;
						}
						out = { h.x, h.y, st.vz };
						RefreshFallStart(player, ctrl, false);
					}
					if (st.dashElapsed >= (st.dashStartedInAir ? s.airDashDuration : s.dashDuration)) {
						EndDash(grounded, actual);
					}
					break;
				}

			case Mode::kSlide:
				{
					if (!grounded) {
						EnterAir(st.hVel, actual.z);
						out = { st.hVel.x, st.hVel.y, actual.z };
						break;
					}
					V2 h = st.hVel;
					// wall: if Havok stopped us, adopt the real velocity
					const V2 act{ actual.x, actual.y };
					if (st.haveLastCmd && act.Len() < 0.5f * h.Len() && h.Len() > 1.f) {
						h = act;
					}
					const float iceBlend = Perks::IceBlend();  // Frost Surfer: 0..1 while on ice
					const float speedBefore = h.Len();
					float frictionScale = 1.f;
					float maxSpeed = s.slideMaxSpeed * Perks::SpeedMult();
					if (s.slideSlopeEnabled) {
						// 1) slope: angle from the ground normal; below the minimum it is ignored.
						//    The acceleration (g * sin θ) points down the slope and is added as a vector:
						//    downhill speeds up, uphill slows down, sideways curves the slide toward the downhill side.
						const float nz = std::clamp(n.z, -1.f, 1.f);
						const float angle = std::acos(nz) * 57.29578f;
						const V2    down = V2{ n.x, n.y }.Norm();
						float       accel = 0.f;
						float       along = 0.f;
						// downhill counts from MinAngleDown; uphill/sideways only from MinAngle
						const bool goingDown = down.Len() > 0.5f && h.Len() > 0.1f && h.Norm().Dot(down) > 0.f;
						const float minAngle = goingDown ? s.slideSlopeMinAngleDown : s.slideSlopeMinAngle;
						if (angle >= minAngle && down.Len() > 0.5f) {
							accel = s.slideSlopeGravity * (goingDown ? s.slideSlopeDownhillMult : 1.f) * std::sqrt(std::max(0.f, 1.f - nz * nz));
							h = h + down * (accel * dt);
							along = h.Len() > 0.1f ? h.Norm().Dot(down) : 0.f;
							if (s.slideSlopeNoFrictionDownhill && along > 0.f) {
								frictionScale = 1.f - along;  // fully downhill: no friction
							}
							maxSpeed = std::max(maxSpeed, s.slideSlopeMaxSpeed * Perks::SpeedMult());
						}
						st.slopeLogTimer -= dt;
						if (st.slopeLogTimer <= 0.f) {
							st.slopeLogTimer = 0.25f;
							Log(std::format("[diag] slide slope: angle={:.1f} accel={:.2f} along={:.2f} friction={:.2f} v={:.2f}",
								angle, accel, along, frictionScale, h.Len()));
						}
					} else {
						// legacy mode: horizontal component of g projected on the plane, no threshold
						const float g = s.slideGravity * s.slideSlopeMult;
						h = h + V2{ n.x * n.z, n.y * n.z } * (g * dt);
					}
					// 2) friction: constant + proportional to speed
					float speed = h.Len();
					speed -= (s.slideFriction + s.slideFrictionLinear * speed) * frictionScale * dt;
					if (iceBlend > 0.f && speed < speedBefore) {
						speed += (speedBefore - speed) * iceBlend;  // on ice: no slowdown at all (neither friction nor uphill)
					}
					speed = std::clamp(speed, 0.f, maxSpeed);
					h = h.Norm() * speed;
					// 3) light steering
					if (const V2 dir = InputDir(player); dir.Len() > 0.f && dir.Dot(h.Norm()) > -0.2f) {
						h = RotateTowards(h, dir, s.slideSteerDegPerSec * 0.0174533f * dt);
					}
					st.hVel = h;
					if (speed <= s.slideEndSpeed) {
						st.mode = Mode::kNone;
						Log("slide end");
						return;
					}
					{
						V2 hv = h * Perks::SlideSpeedMult();  // Frost Surfer: on ice the slide moves x2 (without changing the stored momentum)
						if (iceBlend > 0.f) {
							const float cap = s.slideMaxSpeed * s.perkFrostSlideCapMult;  // cap: 2x the base slide speed
							if (hv.Len() > cap) {
								hv = hv.Norm() * cap;
							}
						}
						out = { hv.x, hv.y, TangentVz(hv, n) - 0.5f };
					}
					break;
				}

			case Mode::kGroundCarry:
				{
					if (!grounded) {
						EnterAir(st.hVel, actual.z);
						out = { st.hVel.x, st.hVel.y, actual.z };
						break;
					}
					const V2 van{ vanilla.x, vanilla.y };
					if (st.sinceDashEnd < s.dashAnimLockTime && st.dashDir.Len() > 0.5f) {
						// dash animation still playing: use its strength, but in the exact dash direction
						const float speed = std::max(std::max(0.f, st.hVel.Len() - s.groundMomentumDecay * dt), van.Len());
						st.hVel = st.dashDir * speed;
						out = { st.hVel.x, st.hVel.y, vanilla.z };
						break;
					}
					const V2    dir = InputDir(player);
					V2          h = st.hVel;
					const float decay = s.groundMomentumDecay * (dir.Len() > 0.f ? 1.f : 2.5f);
					float       speed = std::max(0.f, h.Len() - decay * dt);
					h = h.Norm() * speed;
					if (dir.Len() > 0.f) {
						h = RotateTowards(h, dir, 6.f * dt);
					}
					st.hVel = h;
					if (speed <= van.Len() + 0.2f) {
						st.mode = Mode::kNone;
						st.haveLastCmd = false;
						return;
					}
					out = { h.x, h.y, vanilla.z };
					break;
				}

			case Mode::kAir:
				{
					st.airTime += dt;
					if (grounded) {
						if (st.vz > 0.f && st.airTime < 0.2f) {
							// still taking off (Havok takes a few steps to leave the ground)
							out = { st.hVel.x, st.hVel.y, st.vz };
							break;
						}
						st.mode = Mode::kGroundCarry;
						out = { st.hVel.x, st.hVel.y, vanilla.z };
						break;
					}
					V2 h = st.hVel;
					const V2 act{ actual.x, actual.y };
					if (st.haveLastCmd) {
						const V2 last{ st.lastCmd.x, st.lastCmd.y };
						if (last.Len() > 1.f && act.Len() < 0.5f * last.Len()) {
							h = act;  // hit a wall
						}
						if (st.lastCmd.z > 0.5f && actual.z < 0.1f * st.lastCmd.z) {
							st.vz = std::min(st.vz, 0.f);  // hit the ceiling
						}
					}
					st.vz = std::max(st.vz - s.airGravity * dt, -60.f);

					// air control: can turn, but only accelerates up to airBaseSpeed
					const float before = h.Len();
					if (const V2 dir = InputDir(player); dir.Len() > 0.f) {
						h = h + dir * (s.airControlAccel * dt);
						const float cap = std::max(before, s.airBaseSpeed);
						if (h.Len() > cap) {
							h = h.Norm() * cap;
						}
					}
					h = h * std::max(0.f, 1.f - s.airDrag * dt);
					st.hVel = h;
					out = { h.x, h.y, st.vz };
					RefreshFallStart(player, ctrl, false);
					break;
				}
			}

			if (stuck || gapPull) {
				out.z = std::min(out.z, -StickPull(probeNear ? probeDist : -1.f, dt));  // pull back to the ground
			}
			Store(ctrl->outVelocity, out);
			g_diagWritten = out;
			g_diagWroteLast = true;
			st.lastCmd = out;
			st.haveLastCmd = true;
		}

		// ---------- hooks ----------
		// Skyrim doesn't use hkpCharacterState::Update (slot 06): bhkCharacterController calls
		// each state's physics directly in slot 08 (SimulateStatePhysics(bhkCharacterController*)),
		// which computes ctrl->outVelocity. We call the original and then overwrite outVelocity.
		template <Kind K>
		struct StateUpdateHook
		{
			static void thunk(RE::bhkCharacterState* a_this, RE::bhkCharacterController* a_ctrl)
			{
				func(a_this, a_ctrl);
				g_diagCalls[static_cast<int>(K)]++;
				DiagTick();
				auto player = RE::PlayerCharacter::GetSingleton();
				if (!player || !a_ctrl || player->GetCharController() != a_ctrl) {
					return;  // not the player
				}
				const Mode before = g_state.mode;
				OnStateUpdate(K, player, a_ctrl);
				const Mode after = g_state.mode;
				if (before != Mode::kSlide && after == Mode::kSlide) {
					// slide coming from a dash: cut the dash animation so the slide kicks in immediately
					// and force sneak (the game refuses during sprint/dodge); done on the main thread, with retries
					const bool fromDash = before == Mode::kDash || g_state.sinceDashEnd < GetSettings().dashAnimLockTime;
					g_slideEnforceReq = fromDash ? 2 : 1;
					Log(std::format("[diag] slide started (from dash={})", fromDash));
					SendAnimEvent(GetSettings().slideStartEvent);
					SetSlideFlag(true);
				} else if (before == Mode::kSlide && after != Mode::kSlide) {
					SendAnimEvent(GetSettings().slideEndEvent);
					SetSlideFlag(false);
				}
				{
					// air dash animation: flag = airDashAnimValue while it lasts (and still in the air)
					const auto& s = GetSettings();
					const auto  now = std::chrono::steady_clock::now();
					const bool  newAirDash = after == Mode::kDash && before != Mode::kDash && g_state.dashStartedInAir &&
					                        s.airDashAnimValue > 0.f && s.slideActorValue >= 0;
					if (newAirDash) {
						g_airDashAnimOn = true;
						g_airDashAnimUntil = now + std::chrono::milliseconds(static_cast<int>(s.airDashAnimTime * 1000.f));
						SetAnimFlag(s.airDashAnimValue);
						Log("[diag] air dash: dive animation");
					} else if (g_airDashAnimOn && (now >= g_airDashAnimUntil || K == Kind::kOnGround || after == Mode::kSlide)) {
						g_airDashAnimOn = false;
						if (after != Mode::kSlide) {
							SetAnimFlag(0.f);
						}
					}
				}
				g_chargesPublic = GetSettings().maxCharges > 0 ? g_state.charges : -1.f;
				g_modePublic = static_cast<int>(after);
				{
					// direction the model should face (visual only, applied in the player's Update)
					V2   face{};
					const auto& s = GetSettings();
					if (after == Mode::kDash || (after == Mode::kGroundCarry && g_state.sinceDashEnd < s.dashAnimLockTime)) {
						face = g_state.dashDir;
					} else if (after == Mode::kSlide) {
						face = g_state.hVel.Norm();
					}
					g_faceX = face.x;
					g_faceY = face.y;
				}
				// the slide flag was set early on the Ctrl press: if the slide didn't start, clear it
				if (g_slidePreset.load() && !g_pendingCrouch.load()) {
					g_slidePreset = false;
					if (after != Mode::kSlide) {
						SetSlideFlag(false);
					}
				}
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		template <Kind K>
		void WriteHook(REL::VariantID a_vtbl)
		{
			REL::Relocation<std::uintptr_t> vtbl{ a_vtbl };
			StateUpdateHook<K>::func = vtbl.write_vfunc(0x8, StateUpdateHook<K>::thunk);
		}
	}

	void Install()
	{
		WriteHook<Kind::kOnGround>(RE::VTABLE_bhkCharacterStateOnGround[0]);
		WriteHook<Kind::kJumping>(RE::VTABLE_bhkCharacterStateJumping[0]);
		WriteHook<Kind::kInAir>(RE::VTABLE_bhkCharacterStateInAir[0]);
		{
			REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_PlayerCharacter[0] };
			PlayerUpdateHook::func = vtbl.write_vfunc(0xAD, PlayerUpdateHook::thunk);
			UpdateAnimationHook::func = vtbl.write_vfunc(0x7D, UpdateAnimationHook::thunk);
		}
		SKSE::log::info("Physics hooks installed.");
	}

	void QueueDash() { g_pendingDash = true; }
	void QueueCrouchPress() { g_pendingCrouch = true; }
	void SetCrouchHeld(bool a_held) { g_crouchHeld = a_held; }
	void QueueJump() { g_pendingJump = true; }
	void Reset()
	{
		g_resetRequested = true;
		SetSlideFlag(false);  // a save made mid-slide doesn't leave the animation stuck
	}
	float GetCharges() { return g_chargesPublic.load(); }
	int   GetMaxCharges() { return MaxCharges(); }
	bool  IsAdvJumpWindow() { return g_advWindow.load(); }
	bool  IsJumpLocked() { return g_jumpLock.load() || g_advWindow.load(); }

	void StopSprint(RE::PlayerCharacter* a_player)
	{
		if (!a_player) {
			return;
		}
		a_player->AsActorState()->actorState1.sprinting = 0;
		a_player->GetPlayerRuntimeData().playerFlags.isSprinting = false;
		if (auto controls = RE::PlayerControls::GetSingleton(); controls && controls->sprintHandler) {
			controls->sprintHandler->SetHeldStateActive(false);  // holding the key doesn't turn sprint back on
		}
		a_player->NotifyAnimationGraph("SprintStop"sv);
		a_player->UpdateSprinting();
		Log("sprint cut for the slide");
	}

	void MarkSprintSlide() { g_sprintSlide = true; }
	bool IsSliding() { return static_cast<Mode>(g_modePublic.load()) == Mode::kSlide; }

	void PreSlideFlag()
	{
		// Main thread, before the game toggles sneak: if the slide is likely to start,
		// set the OAR flag right away so the sneak animation never gets to play.
		const auto& s = GetSettings();
		const int   av = s.slideActorValue;
		if (!s.enabled || av < 0 || av >= static_cast<int>(RE::ActorValue::kTotal)) {
			return;
		}
		auto player = RE::PlayerCharacter::GetSingleton();
		auto ctrl = player ? player->GetCharController() : nullptr;
		if (!ctrl) {
			return;
		}
		RE::hkVector4 lv;
		ctrl->GetLinearVelocityImpl(lv);
		const V3    v = Load(lv);
		const float speed = std::sqrt(v.x * v.x + v.y * v.y);
		const auto  mode = static_cast<Mode>(g_modePublic.load());
		const bool  likely = mode == Mode::kSlide || mode == Mode::kDash || mode == Mode::kGroundCarry || speed >= s.slideMinStartSpeed;
		if (likely && !player->IsSneaking()) {
			player->AsActorValueOwner()->SetActorValue(static_cast<RE::ActorValue>(av), 1.f);
			g_slidePreset = true;
		}
	}
}

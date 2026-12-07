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
//  Como funciona
//
//  O personagem do Skyrim é movido por um "character proxy" do Havok. A cada
//  passo de física, o estado atual (no chão, pulando, no ar) calcula a
//  velocidade desejada em hkpCharacterOutput::velocity. Nós chamamos a função
//  original e, logo depois, substituímos essa velocidade quando uma mecânica
//  do mod está ativa (dash, slide, momentum aéreo). As colisões continuam sendo
//  resolvidas pelo Havok, então paredes e tetos funcionam normalmente.
//
//  Unidades: velocidades em unidades Havok/s (~ metros/s).
// -----------------------------------------------------------------------------

namespace DM::Movement
{
	namespace
	{
		// ---------- matemática mínima ----------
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

		// gira "a_from" em direção a "a_to" no máximo a_maxRad radianos (mantém o módulo)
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

		// ---------- estado ----------
		enum class Mode
		{
			kNone,         // jogo vanilla controla
			kDash,         // dash no chão ou no ar
			kSlide,        // deslizando
			kAir,          // momentum aéreo controlado pelo mod
			kGroundCarry,  // aterrissou/saiu do dash rápido: momentum se dissipa no chão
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
			V2    hVel{};  // velocidade horizontal controlada pelo mod
			float vz{ 0.f };
			float airTime{ 0.f };  // tempo desde que o mod lançou o jogador no ar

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
			float groundDashAge{ -1.f };  // s desde um dash no chão (janela do pulo avançado); < 0 = nenhuma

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
		// parkour (SkyParkour): escalou segurando agachar para frente -> slide na velocidade máxima
		std::atomic<bool>  g_parkourEnded{ false };
		std::atomic<float> g_climbX{ 0.f };
		std::atomic<float> g_climbY{ 1.f };
		std::atomic<bool> g_resetRequested{ false };
		std::atomic<int>  g_fxEvents{ 0 };  // Fx::Event acumulados para a thread principal

		// Sonda de chão (raycast para baixo a partir dos pés), feita na thread principal a cada frame.
		// g_probeDist: distância (unidades do jogo) dos pés até o chão; < 0 = nada dentro do alcance.
		std::atomic<float> g_probeDist{ -1.f };
		std::atomic<float> g_probeNz{ 1.f };

		// velocidade para baixo (Havok/s) que encosta no chão em ~2 passos, no mínimo StickDownSpeed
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

		// Lê a variável de behavior do SkyParkour (ou outra configurada) para saber quando uma escalada termina.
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
				Log("[parkour] escalada começou");
			} else if (!on && was) {
				g_parkourEnded = true;
				Log(std::format("[parkour] escalada terminou (agachar seguro={})", g_crouchHeld.load()));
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
			constexpr float    kUp = 30.f;  // começa um pouco acima dos pés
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
		std::atomic<bool>  g_jumpLock{ false };  // dash no chão tocando: só o pulo avançado vale
		std::atomic<float> g_faceX{ 0.f };
		std::atomic<float> g_faceY{ 0.f };
		float              g_yawOffset{ 0.f };  // offset visual atual (rad, sentido anti-horário)

		// Gira só o modelo 3D (3ª pessoa) para a direção do dash/slide, sem mexer no heading do ator
		// (assim a câmera não gira). Roda depois do Update do jogador, a cada frame.
		void ApplyFacing(RE::PlayerCharacter* a_player, float a_delta)
		{
			const auto& s = GetSettings();
			auto        root = a_player->Get3D1(false);
			auto        cam = RE::PlayerCamera::GetSingleton();
			if (!root || !cam || cam->IsInFirstPerson()) {
				g_yawOffset = 0.f;
				return;
			}
			// heading do ator (0 = +Y, horário) e frente atual do modelo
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
			// suaviza (~0,08 s)
			float diff = target - g_yawOffset;
			while (diff > 3.14159265f) diff -= 6.2831853f;
			while (diff < -3.14159265f) diff += 6.2831853f;
			g_yawOffset += diff * std::min(1.f, a_delta * 12.f);
			if (std::abs(target) < 1e-3f && std::abs(g_yawOffset) < 1e-3f) {
				g_yawOffset = 0.f;
			}

			// quanto o modelo já está girado em relação ao heading (o jogo pode ou não ter resetado)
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

		// ---------- animação do slide (thread principal) ----------
		// O slide físico começa na hora; a animação depende do grafo sair do dodge/sprint e entrar no
		// agachado. Isso nem sempre aceita no primeiro frame, então tentamos de novo por alguns frames.
		std::atomic<bool> g_dodgeActive{ false };   // TKDodge enviado e ainda sem TKDR_DodgeEnd
		std::atomic<int>  g_slideEnforceReq{ 0 };   // 1 = slide começou, 2 = slide começou vindo do dash
		float             g_enforceTime{ 0.f };     // tempo restante tentando
		bool              g_enforceDodge{ false };
		int               g_enforceTries{ 0 };
		bool              g_sneakStartOk{ false };  // o grafo já aceitou um SneakStart neste slide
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
						Log("[diag] grafo: TKDR_DodgeEnd");
					} else if (tag == "TKDR_DodgeStart"sv) {
						Log("[diag] grafo: TKDR_DodgeStart");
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
				a_player->AddAnimationGraphEventSink(&g_graphSink);  // não duplica; refaz após troca de 3D/câmera
			}
			if (g_dodgeNew.exchange(false)) {
				g_dodgeAge = 0.f;
			}
			g_dodgeAge += a_delta;
			if (g_dodgeAge > 1.5f) {
				g_dodgeActive = false;  // segurança caso o evento de fim não chegue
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
					Log(std::format("[diag] slide: '{}' -> {} (tentativa {})", s.dashCancelEvent, ok, g_enforceTries));
				} else {
					g_enforceDodge = false;
				}
			}
			bool graphSneak = false;
			a_player->GetGraphVariableBool("IsSneaking"sv, graphSneak);
			if (!state->IsSneaking() || !graphSneak) {
				// força o agachado (o jogo recusa agachar durante o sprint/dodge)
				state->actorState1.sneaking = 1;
				if (g_sneakStartOk) {
					return;  // já aceito: não reenvia (só mantém a marca de agachado)
				}
				const bool ok = a_player->NotifyAnimationGraph("SneakStart"sv);
				g_sneakStartOk = ok;
				Log(std::format("[diag] slide: forçando agachar (sneak={} grafo={}) SneakStart -> {} (tentativa {})",
					state->IsSneaking(), graphSneak, ok, g_enforceTries));
			} else if (!g_enforceDodge) {
				g_enforceTime = 0.f;  // pronto
			}
		}

		// Agachar segurando: a fonte da verdade é a tecla estar segurada. Soltou e o jogo continua
		// agachado (toque rápido, toggle vanilla recusado, agachado forçado pelo slide) -> levanta à força.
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
				return;  // dá um frame ou dois para o toggle normal do jogo levantar
			}
			state->actorState1.sneaking = 0;
			const bool ok = a_player->NotifyAnimationGraph("SneakStop"sv);
			if (++g_unsneakTries <= 3 || g_unsneakTries % 30 == 0) {
				Log(std::format("[diag] Ctrl solto mas ainda agachado: levantando (SneakStop -> {}, tentativa {})", ok, g_unsneakTries));
			}
		}

		// Slide longo: a animação (SprintSlide) tem ~1,18 s e termina "levantando" (anotação Recovery em
		// ~0,78 s). Depois de SlideAnimHoldTime no slide, congelamos a pose: o Update da animação do
		// jogador roda com delta 0 até o slide acabar.
		float g_slideAnimAge{ 0.f };
		bool  g_holdPose{ false };

		void UpdatePoseHold(float a_delta)
		{
			const auto& s = GetSettings();
			if (static_cast<Mode>(g_modePublic.load()) == Mode::kSlide && s.slideAnimHoldTime > 0.f) {
				g_slideAnimAge += a_delta;
				const bool hold = g_slideAnimAge >= s.slideAnimHoldTime;
				if (hold && !g_holdPose) {
					Log("[diag] slide: pose congelada");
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
					StopSprint(a_this);  // segurar o sprint não interrompe o slide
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

		// Dispara um evento do behavior graph do jogador na thread principal (vazio = nada).
		void SendAnimEvent(const std::string& a_event)
		{
			if (a_event.empty()) {
				return;
			}
			Log(std::format("anim evento '{}'", a_event));
			SKSE::GetTaskInterface()->AddTask([a_event]() {
				if (auto p = RE::PlayerCharacter::GetSingleton()) {
					p->NotifyAnimationGraph(RE::BSFixedString(a_event.c_str()));
				}
			});
		}

		// Marca o slide num actor value do jogador (padrão Variable10) para o OAR trocar a animação.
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

		// Desarmado com os punhos levantados a pose de braços do jogo briga com a animação do slide:
		// guarda os punhos ao começar o slide (e, se configurado, levanta de novo ao terminar).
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
						Log("slide: punhos guardados (desarmado)");
					}
				} else if (g_fistsSheathed.exchange(false) && redraw) {
					p->DrawWeaponMagicHands(true);
					Log("slide: punhos levantados de novo");
				}
			});
		}

		void Notify(const char* a_msg)
		{
			SKSE::GetTaskInterface()->AddTask([a_msg]() { RE::SendHUDMessage::ShowHUDMessage(a_msg, nullptr, true); });
		}

		// ---------- direção ----------
		V2 Heading(RE::PlayerCharacter* a_player)
		{
			if (GetSettings().directionSource == 0) {
				if (auto cam = RE::PlayerCamera::GetSingleton(); cam && cam->cameraRoot) {
					const auto& r = cam->cameraRoot->world.rotate;
					V2 f{ r.entry[0][1], r.entry[1][1] };  // eixo Y local (frente) no mundo
					if (f.Len() > 0.05f) {
						return f.Norm();
					}
				}
			}
			const float a = a_player->GetAngleZ();
			return { std::sin(a), std::cos(a) };
		}

		// direção do analógico/WASD no mundo; retorna {0,0} sem input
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

		// velocidade vertical que mantém o movimento colado na superfície (rampa)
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

		// ---------- custos ----------
		bool TrySpendCharge(RE::PlayerCharacter* a_player)
		{
			const auto& s = GetSettings();
			if (s.maxCharges > 0 && g_state.charges < 1.f) {
				if (s.notifyOutOfCharges) {
					Notify("Sem estamina de movimento");
				}
				return false;
			}
			if (s.skyrimStaminaCostPerCharge > 0.f) {
				auto av = a_player->AsActorValueOwner();
				if (av->GetActorValue(RE::ActorValue::kStamina) < s.skyrimStaminaCostPerCharge) {
					if (s.notifyOutOfCharges) {
						Notify("Estamina insuficiente");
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

		// Faz o cálculo de dano de queda começar do ponto mais alto atual.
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

		// ---------- ações ----------
		void StartSlide(float a_speed, V2 a_dir)
		{
			const auto& s = GetSettings();
			if (a_dir.Len() < 1e-3f) {
				return;
			}
			g_state.mode = Mode::kSlide;
			const float pm = Perks::SpeedMult();  // Stamina Mastery II
			g_state.hVel = a_dir.Norm() * std::min(a_speed * pm, s.slideMaxSpeed * pm);
			Log(std::format("slide inicio v={:.2f}", a_speed));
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
				// segurando agachar quando o dash termina: emenda direto no slide
				StartSlide(s.dashSpeed * s.dashSlideSpeedMult, g_state.dashDir);
			} else if (a_grounded) {
				g_state.mode = Mode::kGroundCarry;
				g_state.hVel = exitVel;
			} else {
				EnterAir(exitVel, g_state.dashStartedInAir ? s.airDashVerticalSpeed : a_actual.z);
			}
		}

		// pulo durante o dash: o "dash-jump" do Deadlock
		void DoDashJump(float a_vanillaVz)
		{
			const auto& s = GetSettings();
			const float t = g_state.dashElapsed / s.dashDuration;
			float       h;
			const char* kind;
			if (t < s.dashJumpWindowStart) {
				h = s.dashExitSpeed + (s.dashJumpHorizontalSpeed - s.dashExitSpeed) * s.earlyDashJumpMult;
				kind = "cedo (jump-dash)";
			} else if (t <= s.dashJumpWindowEnd) {
				h = s.dashJumpHorizontalSpeed;
				kind = "perfeito";
			} else {
				h = s.dashExitSpeed;
				kind = "atrasado";
			}
			g_state.sinceDashEnd = 0.f;
			g_state.dashCooldown = s.dashCooldown;
			EnterAir(g_state.dashDir * h, std::max(a_vanillaVz, s.dashJumpVerticalSpeed));
			Log(std::format("dash-jump {} t={:.2f}", kind, t));
		}

		// pulo avançado (Deadlock): pulo na janela logo depois de um dash no chão.
		// Lança para frente mais rápido que o dash e mais alto que um pulo normal.
		void DoAdvancedJump(RE::PlayerCharacter* a_player, RE::bhkCharacterController* a_ctrl, float a_vanillaVz)
		{
			const auto& s = GetSettings();
			V2          dir = g_state.dashDir.Len() > 0.5f ? g_state.dashDir : Heading(a_player);
			if (const V2 in = InputDir(a_player); in.Len() > 0.f && in.Dot(dir) > 0.f) {
				dir = in;  // dá para mirar um pouco, desde que seja para frente
			}
			g_state.groundDashAge = -1.f;
			g_state.sinceDashEnd = 10.f;  // não emenda em dash-slide
			const float hs = s.advJumpHorizontalSpeed * Perks::SpeedMult();
			EnterAir(dir * hs, std::max(a_vanillaVz, s.advJumpVerticalSpeed));
			Perks::OnAdvancedJump();
			RefreshFallStart(a_player, a_ctrl, true);
			g_fxEvents.fetch_or(Fx::kAirJump);
			Log(std::format("PULO AVANÇADO h={:.1f} vz={:.1f} (perk x{:.2f})", hs, s.advJumpVerticalSpeed, Perks::SpeedMult()));
		}

		// pulo durante o slide/momentum: mantém a velocidade horizontal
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
			Log("pulo duplo");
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
				return false;  // sem dash deslizando ou agachado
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
				// evento de animação conforme a direção do dash em relação à câmera/personagem
				const V2    fwd = Heading(a_player);
				const V2    right{ fwd.y, -fwd.x };
				const float f = dir.Dot(fwd), r = dir.Dot(right);
				if (airAnim) {
					// dash aéreo: animação de mergulho via OAR (marca no actor value), sem o rolamento do TK Dodge
					// (a marca é ligada no hook de física)
				} else if (s.dashAlwaysForwardAnim) {
					SendAnimEvent(s.dashEventForward);  // o modelo é virado para a direção do dash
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
			Log(a_grounded ? "dash" : "dash aereo");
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

		// ---------- diagnóstico (DebugLog) ----------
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
			std::string extra = "sem player/ctrl";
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

		// ---------- passo principal ----------
		// Chamado depois da física do estado (bhkCharacterState vfunc 0x08) já ter calculado ctrl->outVelocity.
		void OnStateUpdate(Kind a_kind, RE::PlayerCharacter* player, RE::bhkCharacterController* ctrl)
		{
			g_diagPlayer[static_cast<int>(a_kind)]++;
			g_diagVanilla = Load(ctrl->outVelocity);
			g_diagWroteLast = false;

			const auto& s = GetSettings();
			auto&       st = g_state;

			// passo muito distante do anterior (menu, loading, nado...) => recomeça limpo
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
					Log("[diag] input descartado: IsBlocked (montado/nadando/killmove/ragdoll/arma)");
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

			// ---- "magnetismo" ao chão (slide / dash no chão / momentum) ----
			// Rampas íngremes (até StickMaxAngle) o controlador do jogo trata como "sem apoio", e em
			// lombadas o personagem decola. Nesses casos seguimos tratando como chão e puxamos para baixo.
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
			bool gapPull = false;  // no chão para o jogo, mas a sonda vê um vão sob os pés: puxa antes de decolar
			// raycast da thread principal: chão logo abaixo dos pés (e não íngreme demais)
			const float probeDist = g_probeDist.load();
			const float probeAngle = std::acos(std::clamp(g_probeNz.load(), -1.f, 1.f)) * 57.29578f;
			const bool  probeNear = probeDist >= 0.f && probeDist < s.stickProbeDist && probeAngle < s.stickMaxAngle;
			{
				// andando normal também gruda (desde que não tenha pulado agora e não esteja subindo)
				// (sem checar vz: em terreno irregular a lombada joga o personagem para cima)
				// subindo (escada, rampa acima: o jogo manda vz > 0) nunca puxa para baixo andando, senão trava o passo
				const bool walkStick = s.stickWhileWalking && st.mode == Mode::kNone && st.sinceJump > 0.6f && vanilla.z <= s.stickWalkMaxUpVz && actual.z <= s.stickWalkMaxUpVz;
				const bool stickMode = walkStick || st.mode == Mode::kSlide || st.mode == Mode::kGroundCarry || (st.mode == Mode::kDash && !st.dashStartedInAir);
				if (!rawGrounded && s.stickEnabled && a_kind == Kind::kInAir && stickMode && !g_pendingJump.load()) {
					const bool steepContact = ctrl->surfaceInfo.supportedState.get() != RE::hkpSurfaceInfo::SupportedState::kUnsupported &&
					                          surfAngle < s.stickMaxAngle;
					const bool grace = st.sinceGround < s.stickGraceTime && st.lastGroundAngle < s.stickMaxAngle;
					stuck = (steepContact || probeNear || grace) && st.stickBlock <= 0.f;
				}
				// andando: o "vão" só puxa descendo (degraus e quinas de escada enganam a sonda na subida)
				const bool gapAllowed = st.mode != Mode::kNone || actual.z < -0.5f;
				if (rawGrounded && s.stickEnabled && stickMode && gapAllowed && !g_pendingJump.load() && probeNear && probeDist > s.stickGapMin) {
					gapPull = true;
				}
				// segurança: se 'grudado' mas sem cair de verdade (preso numa quina, flutuando), solta por um tempo
				st.stickBlock = std::max(0.f, st.stickBlock - dt);
				if (stuck && !probeNear && actual.z > -1.f) {
					st.hoverTime += dt;
					if (st.hoverTime > 0.15f) {
						st.stickBlock = 0.6f;
						st.hoverTime = 0.f;
						stuck = false;
						Log("[diag] magnetismo solto (sem chão de verdade)");
					}
				} else {
					st.hoverTime = 0.f;
				}
			}
			const bool grounded = rawGrounded || stuck;
			st.stickLogTimer -= dt;
			if ((stuck || gapPull) && st.stickLogTimer <= 0.f) {
				st.stickLogTimer = 0.5f;
				Log(std::format("[diag] magnetismo{}: modo={} angulo={:.1f} vz={:.2f} sonda={:.0f} ({:.0f} graus)", gapPull ? " (vão)" : "", ModeName(st.mode), surfAngle, actual.z, probeDist, probeAngle));
			}
			// ---- timers / estamina ----
			st.dashCooldown = std::max(0.f, st.dashCooldown - dt);
			st.sinceDashEnd += dt;
			if (s.maxCharges > 0 && (grounded || s.regenInAir)) {
				st.charges = std::min(static_cast<float>(MaxCharges()), st.charges + dt / s.chargeRegenTime * Perks::RegenMult());
			}

			// ---- transições chão/ar ----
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
					// pulo normal aterrissando agachado e rápido também vira slide
					const V2 act{ actual.x, actual.y };
					if (g_crouchHeld.load() && act.Len() >= s.slideMinStartSpeed) {
						StartSlide(act.Len(), act);
					}
				}
			} else if (!grounded && st.wasGrounded) {
				if (st.mode == Mode::kSlide || st.mode == Mode::kGroundCarry) {
					EnterAir(st.hVel, actual.z);  // saiu de uma borda com momentum
				}
			}
			st.wasGrounded = grounded;

			// ---- inputs pendentes ----
			const bool jumpPressed = g_pendingJump.exchange(false);

			// fim de escalada segurando agachar para a frente do que foi escalado: slide na velocidade máxima
			if (g_parkourEnded.exchange(false) && s.parkourSlideEnabled && g_crouchHeld.load() && st.mode != Mode::kSlide) {
				const V2 climb{ g_climbX.load(), g_climbY.load() };
				V2       dir = InputDir(player);
				if (dir.Len() < 0.1f) {
					dir = climb;  // sem direção apertada: segue em frente
				}
				const float dot = dir.Dot(climb);
				if (dot >= s.parkourSlideMinDot) {
					StartSlide(s.slideMaxSpeed, dir);
					Log(std::format("[parkour] slide após escalada (dot={:.2f})", dot));
				} else {
					Log(std::format("[parkour] escalada terminou, direção não é para frente (dot={:.2f})", dot));
				}
			}

			if (g_pendingDash.exchange(false)) {
				const bool ok = TryStartDash(player, ctrl, grounded);
				Log(std::format("[diag] dash pedido no hook: ok={} grounded={} mode={} cooldown={:.2f} charges={:.2f}",
					ok, grounded, ModeName(st.mode), st.dashCooldown, st.charges));
			}

			if (g_pendingCrouch.exchange(false)) {
				Log(std::format("[diag] agachar no hook: grounded={} mode={} |vel|={:.2f} sprint={}",
					grounded, ModeName(st.mode), std::sqrt(actual.x * actual.x + actual.y * actual.y), player->AsActorState()->IsSprinting()));
				if (st.mode == Mode::kDash) {
					if (grounded) {
						// dash-slide: Ctrl durante o dash cancela em slide
						st.sinceDashEnd = 0.f;
						st.dashCooldown = s.dashCooldown;
						StartSlide(s.dashSpeed * s.dashSlideSpeedMult, st.dashDir);
					} else {
						// dash cancel no ar
						EndDash(false, actual);
					}
				} else if (st.mode == Mode::kSlide) {
					st.mode = Mode::kGroundCarry;  // apertar de novo encerra o slide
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
						// rampa a favor de para onde o jogador vai: o slide sempre sai, mesmo devagar
						const V2 down = V2{ n.x, n.y }.Norm();
						V2       want = act.Len() > 0.5f ? act.Norm() : InputDir(player);
						if (want.Len() < 1e-3f) {
							want = Heading(player);
						}
						if (down.Len() > 0.5f && want.Norm().Dot(down) > s.slideDownhillMinDot) {
							Log(std::format("[diag] slide na descida: angulo={:.1f}", surfAngle));
							StartSlide(std::max(speed, s.slideDownhillStartSpeed), want);
						}
					}
				}
			}

			g_sprintSlide = false;  // só vale para o aperto de agachar deste passo

			if ((s.slideEndsOnCrouchRelease || s.crouchIsHold) && st.mode == Mode::kSlide && !g_crouchHeld.load()) {
				st.mode = Mode::kGroundCarry;
			}

			// ---- pulos ----
			// janela do pulo avançado: AdvJumpDelay s depois de um dash no chão, dura AdvJumpWindow s
			if (st.groundDashAge >= 0.f) {
				st.groundDashAge += dt;
				if (st.groundDashAge > s.advJumpDelay + s.advJumpWindow || st.mode == Mode::kAir) {
					st.groundDashAge = -1.f;
				}
			}
			const bool advWindow = s.advJumpEnabled && st.groundDashAge >= s.advJumpDelay;
			// durante o dash no chão (até a animação acabar) nenhum outro pulo vale; slide libera
			const bool jumpLock = s.advJumpEnabled && !advWindow && !st.dashStartedInAir &&
			                      (st.mode == Mode::kDash || (st.mode == Mode::kGroundCarry && st.sinceDashEnd < s.dashAnimLockTime));
			g_advWindow = advWindow;
			g_jumpLock = jumpLock;
			if (advWindow && (a_kind == Kind::kJumping || (jumpPressed && grounded))) {
				if (TrySpendCharge(player)) {
					DoAdvancedJump(player, ctrl, std::max(vanilla.z, 0.f));
				} else {
					Log("pulo avançado sem estamina");
				}
			} else if (jumpLock && (jumpPressed || a_kind == Kind::kJumping)) {
				Log("pulo bloqueado (dash tocando, fora da janela)");
			} else if (a_kind == Kind::kJumping && (st.mode == Mode::kDash || st.mode == Mode::kSlide || st.mode == Mode::kGroundCarry)) {
				// o jogo iniciou um pulo normal: convertemos em dash-jump / slide-jump
				if (st.mode == Mode::kDash) {
					DoDashJump(vanilla.z);
				} else {
					DoMomentumJump(vanilla.z);
				}
			} else if (jumpPressed) {
				if (grounded) {
					// fazemos o pulo nós mesmos durante dash/slide (o jogo pode bloquear o pulo agachado)
					if (st.mode == Mode::kDash) {
						DoDashJump(0.f);
					} else if (st.mode == Mode::kSlide || (st.mode == Mode::kGroundCarry && st.hVel.Len() > s.slideMinStartSpeed)) {
						DoMomentumJump(0.f);
					}
				} else if (a_kind == Kind::kInAir || st.mode == Mode::kAir) {
					TryAirJump(player, ctrl, actual);
				}
			}

			// ---- aplicar o modo atual ----
			V3 out = vanilla;
			switch (st.mode) {
			case Mode::kNone:
				st.haveLastCmd = false;
				if (stuck || gapPull) {
					out.z = std::min(out.z, -StickPull(probeNear ? probeDist : -1.f, dt));  // descendo rampa andando: puxa ao chão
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
					// parede: se o Havok nos parou, adotamos a velocidade real
					const V2 act{ actual.x, actual.y };
					if (st.haveLastCmd && act.Len() < 0.5f * h.Len() && h.Len() > 1.f) {
						h = act;
					}
					const float iceBlend = Perks::IceBlend();  // Frost Surfer: 0..1 em cima do gelo
					const float speedBefore = h.Len();
					float frictionScale = 1.f;
					float maxSpeed = s.slideMaxSpeed * Perks::SpeedMult();
					if (s.slideSlopeEnabled) {
						// 1) rampa: ângulo pela normal do chão; abaixo do mínimo é ignorada.
						//    A aceleração (g * sin θ) aponta para baixo da rampa e é somada como vetor:
						//    a favor acelera, contra freia, de lado curva o slide para o lado que desce.
						const float nz = std::clamp(n.z, -1.f, 1.f);
						const float angle = std::acos(nz) * 57.29578f;
						const V2    down = V2{ n.x, n.y }.Norm();
						float       accel = 0.f;
						float       along = 0.f;
						// descida (indo a favor) conta a partir de MinAngleDown; subida/lado só a partir de MinAngle
						const bool goingDown = down.Len() > 0.5f && h.Len() > 0.1f && h.Norm().Dot(down) > 0.f;
						const float minAngle = goingDown ? s.slideSlopeMinAngleDown : s.slideSlopeMinAngle;
						if (angle >= minAngle && down.Len() > 0.5f) {
							accel = s.slideSlopeGravity * (goingDown ? s.slideSlopeDownhillMult : 1.f) * std::sqrt(std::max(0.f, 1.f - nz * nz));
							h = h + down * (accel * dt);
							along = h.Len() > 0.1f ? h.Norm().Dot(down) : 0.f;
							if (s.slideSlopeNoFrictionDownhill && along > 0.f) {
								frictionScale = 1.f - along;  // totalmente a favor: sem atrito
							}
							maxSpeed = std::max(maxSpeed, s.slideSlopeMaxSpeed * Perks::SpeedMult());
						}
						st.slopeLogTimer -= dt;
						if (st.slopeLogTimer <= 0.f) {
							st.slopeLogTimer = 0.25f;
							Log(std::format("[diag] slide rampa: angulo={:.1f} accel={:.2f} a_favor={:.2f} atrito={:.2f} v={:.2f}",
								angle, accel, along, frictionScale, h.Len()));
						}
					} else {
						// modo antigo: componente horizontal de g projetada no plano, sem limiar
						const float g = s.slideGravity * s.slideSlopeMult;
						h = h + V2{ n.x * n.z, n.y * n.z } * (g * dt);
					}
					// 2) atrito: constante + proporcional à velocidade
					float speed = h.Len();
					speed -= (s.slideFriction + s.slideFrictionLinear * speed) * frictionScale * dt;
					if (iceBlend > 0.f && speed < speedBefore) {
						speed += (speedBefore - speed) * iceBlend;  // no gelo: nenhuma desaceleração (atrito nem subida)
					}
					speed = std::clamp(speed, 0.f, maxSpeed);
					h = h.Norm() * speed;
					// 3) leve controle de direção
					if (const V2 dir = InputDir(player); dir.Len() > 0.f && dir.Dot(h.Norm()) > -0.2f) {
						h = RotateTowards(h, dir, s.slideSteerDegPerSec * 0.0174533f * dt);
					}
					st.hVel = h;
					if (speed <= s.slideEndSpeed) {
						st.mode = Mode::kNone;
						Log("slide fim");
						return;
					}
					{
						V2 hv = h * Perks::SlideSpeedMult();  // Frost Surfer: no gelo, o slide anda x2 (sem mudar o momentum guardado)
						if (iceBlend > 0.f) {
							const float cap = s.slideMaxSpeed * s.perkFrostSlideCapMult;  // teto: 2x a velocidade base do slide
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
						// animação do dash ainda tocando: usa a força dela, mas na direção exata do dash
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
							// ainda decolando (o Havok leva alguns passos para sair do chão)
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
							h = act;  // bateu numa parede
						}
						if (st.lastCmd.z > 0.5f && actual.z < 0.1f * st.lastCmd.z) {
							st.vz = std::min(st.vz, 0.f);  // bateu a cabeça
						}
					}
					st.vz = std::max(st.vz - s.airGravity * dt, -60.f);

					// controle aéreo: dá para virar, mas só acelera até airBaseSpeed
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
				out.z = std::min(out.z, -StickPull(probeNear ? probeDist : -1.f, dt));  // puxa de volta ao chão
			}
			Store(ctrl->outVelocity, out);
			g_diagWritten = out;
			g_diagWroteLast = true;
			st.lastCmd = out;
			st.haveLastCmd = true;
		}

		// ---------- hooks ----------
		// O Skyrim não usa hkpCharacterState::Update (slot 06): o bhkCharacterController chama
		// direto a física de cada estado no slot 08 (SimulateStatePhysics(bhkCharacterController*)),
		// que calcula ctrl->outVelocity. Chamamos o original e depois sobrescrevemos outVelocity.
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
					return;  // não é o jogador
				}
				const Mode before = g_state.mode;
				OnStateUpdate(K, player, a_ctrl);
				const Mode after = g_state.mode;
				if (before != Mode::kSlide && after == Mode::kSlide) {
					// slide vindo do dash: corta a animação do dash para o slide entrar na hora
					// e força o agachado (o jogo recusa durante sprint/dodge); feito na thread principal, com novas tentativas
					const bool fromDash = before == Mode::kDash || g_state.sinceDashEnd < GetSettings().dashAnimLockTime;
					g_slideEnforceReq = fromDash ? 2 : 1;
					Log(std::format("[diag] slide começou (do dash={})", fromDash));
					SendAnimEvent(GetSettings().slideStartEvent);
					SetSlideFlag(true);
				} else if (before == Mode::kSlide && after != Mode::kSlide) {
					SendAnimEvent(GetSettings().slideEndEvent);
					SetSlideFlag(false);
				}
				{
					// animação do dash aéreo: marca = airDashAnimValue enquanto dura (e ainda no ar)
					const auto& s = GetSettings();
					const auto  now = std::chrono::steady_clock::now();
					const bool  newAirDash = after == Mode::kDash && before != Mode::kDash && g_state.dashStartedInAir &&
					                        s.airDashAnimValue > 0.f && s.slideActorValue >= 0;
					if (newAirDash) {
						g_airDashAnimOn = true;
						g_airDashAnimUntil = now + std::chrono::milliseconds(static_cast<int>(s.airDashAnimTime * 1000.f));
						SetAnimFlag(s.airDashAnimValue);
						Log("[diag] dash aereo: animacao de mergulho");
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
					// direção para onde o modelo deve olhar (só visual, aplicado no Update do jogador)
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
				// a marca de slide foi ligada antecipadamente no aperto do Ctrl: se o slide não começou, desliga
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
		SKSE::log::info("Hooks de física instalados.");
	}

	void QueueDash() { g_pendingDash = true; }
	void QueueCrouchPress() { g_pendingCrouch = true; }
	void SetCrouchHeld(bool a_held) { g_crouchHeld = a_held; }
	void QueueJump() { g_pendingJump = true; }
	void Reset()
	{
		g_resetRequested = true;
		SetSlideFlag(false);  // um save salvo no meio do slide não deixa a animação presa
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
			controls->sprintHandler->SetHeldStateActive(false);  // segurar a tecla não religa o sprint
		}
		a_player->NotifyAnimationGraph("SprintStop"sv);
		a_player->UpdateSprinting();
		Log("sprint cortado para o slide");
	}

	void MarkSprintSlide() { g_sprintSlide = true; }
	bool IsSliding() { return static_cast<Mode>(g_modePublic.load()) == Mode::kSlide; }

	void PreSlideFlag()
	{
		// Thread principal, antes do jogo alternar o agachar: se o slide provavelmente vai começar,
		// liga a marca do OAR já agora, para a animação de agachar nem chegar a tocar.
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

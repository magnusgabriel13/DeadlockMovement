#include "Perks.h"

#include "Settings.h"

// Logs prefixed with "[perks]" to check each perk in DeadlockMovement.log.

namespace DM::Perks
{
	namespace
	{
		constexpr const char* kPlugin = "DeadlockMovement.esp";
		constexpr const char* kTreeId = "deadlockmovement";  // SKSE/Plugins/CustomSkills/deadlockmovement.json

		RE::SpellItem* g_power = nullptr;
		RE::SpellItem* g_surgeBuff = nullptr;
		RE::BGSPerk*   g_extraStamina = nullptr;
		RE::BGSPerk*   g_kineticDash = nullptr;
		RE::BGSPerk*   g_mastery1 = nullptr;
		RE::BGSPerk*   g_arcaneSurge = nullptr;
		RE::BGSPerk*   g_mastery2 = nullptr;
		RE::BGSPerk*   g_frostSurfer = nullptr;
		RE::SpellItem* g_frostbite = nullptr;  // Skyrim.esm 0x2B96B

		std::atomic<int>   g_bonusCharges{ 0 };
		std::atomic<float> g_regenMult{ 1.f };
		std::atomic<float> g_speedMult{ 1.f };
		std::atomic<int>   g_advJumps{ 0 };

		// main-thread state
		float g_pollTimer{ 0.f };
		int   g_lastMask{ -1 };
		float g_kineticTimer{ 0.f };
		bool  g_kineticLoggedUse{ false };
		bool  g_ownedLogged{ false };
		float g_surgeTimer{ 0.f };      // Arcane Surge active (seconds left)
		float g_lastMagicka{ -1.f };    // Frost Surfer: magicka on the previous frame
		float g_refunded{ 0.f };        // Frost Surfer: magicka refunded during this cast
		std::atomic<bool> g_onIce{ false };  // Frost Surfer: standing on an ice patch

		template <class T>
		T* Find(std::uint32_t a_id, const char* a_name)
		{
			auto dh = RE::TESDataHandler::GetSingleton();
			auto f = dh ? dh->LookupForm<T>(a_id, kPlugin) : nullptr;
			if (f) {
				SKSE::log::info("[perks] {} -> {:08X}", a_name, f->GetFormID());
			} else {
				SKSE::log::warn("[perks] {} ({:03X}) NOT found in {} (is the ESP enabled?)", a_name, a_id, kPlugin);
			}
			return f;
		}

		bool Has(RE::PlayerCharacter* a_player, RE::BGSPerk* a_perk)
		{
			return a_perk && a_player->HasPerk(a_perk);
		}

		void OpenTree()
		{
			auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm) {
				SKSE::log::warn("[perks] Papyrus VM unavailable; could not open the tree");
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
			auto args = RE::MakeFunctionArguments(RE::BSFixedString(kTreeId));
			const bool ok = vm->DispatchStaticCall("CustomSkills", "OpenCustomSkillMenu", args, callback);
			SKSE::log::info("[perks] opening tree '{}' (CustomSkills.OpenCustomSkillMenu) -> {}", kTreeId,
				ok ? "ok" : "FAILED (is Custom Skills Framework enabled?)");
		}

		// SkyParkour has its own crouch slide/roll, which clash with ours.
		// Turn them off through its Papyrus function (the same one its MCM uses), a few seconds after loading.
		float g_spTimer{ -1.f };
		int   g_spCalls{ 0 };

		void DisableSkyParkourSlide()
		{
			auto dh = RE::TESDataHandler::GetSingleton();
			if (!dh || !dh->LookupModByName("SkyParkour.esp")) {
				return;
			}
			auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm) {
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;
			auto args = RE::MakeFunctionArguments(false);
			const bool ok = vm->DispatchStaticCall("SkyParkourPapyrus", "SetEnableCrouchSlide", args, callback);
			SKSE::log::info("[compat] SkyParkour: turning off its own slide/roll -> {}", ok ? "ok" : "failed");
		}

		struct CastSink : RE::BSTEventSink<RE::TESSpellCastEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const RE::TESSpellCastEvent* a_event, RE::BSTEventSource<RE::TESSpellCastEvent>*) override
			{
				if (a_event && g_power && a_event->spell == g_power->GetFormID() &&
					a_event->object && a_event->object.get() == RE::PlayerCharacter::GetSingleton()) {
					SKSE::log::info("[perks] power 'Deadlock Movement Perk Tree' used");
					SKSE::GetTaskInterface()->AddTask([] { OpenTree(); });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		CastSink g_castSink;

		void Poll(RE::PlayerCharacter* a_player, bool a_force)
		{
			const bool e = Has(a_player, g_extraStamina);
			const bool k = Has(a_player, g_kineticDash);
			const bool m1 = Has(a_player, g_mastery1);
			const bool a = Has(a_player, g_arcaneSurge);
			const bool m2 = Has(a_player, g_mastery2);
			const int  mask = (e ? 1 : 0) | (k ? 2 : 0) | (m1 ? 4 : 0) | (a ? 8 : 0) | (m2 ? 16 : 0);
			const auto& s = GetSettings();
			g_bonusCharges = (e ? 1 : 0) + (m1 ? 1 : 0);
			g_regenMult = m2 ? s.perkMastery2RegenMult : 1.f;
			g_speedMult = m2 ? s.perkMastery2SpeedMult : 1.f;
			if (mask != g_lastMask || a_force) {
				SKSE::log::info("[perks] perks: ExtraStamina={} KineticDash={} StaminaMasteryI={} ArcaneSurge={} StaminaMasteryII={}",
					e, k, m1, a, m2);
				SKSE::log::info("[perks] effect: max charges = {} + {} | regen x{:.2f} | dash/advanced jump/slide speed x{:.2f} | free perk points = {}",
					s.maxCharges, g_bonusCharges.load(), g_regenMult.load(), g_speedMult.load(),
					a_player->GetPlayerRuntimeData().perkCount);
				g_lastMask = mask;
			}
		}

		bool IsAttackingOrCasting(RE::PlayerCharacter* a_player)
		{
			if (a_player->AsActorState()->GetAttackState() != RE::ATTACK_STATE_ENUM::kNone) {
				return true;
			}
			for (auto src : { RE::MagicSystem::CastingSource::kLeftHand, RE::MagicSystem::CastingSource::kRightHand,
					 RE::MagicSystem::CastingSource::kOther, RE::MagicSystem::CastingSource::kInstant }) {
				auto caster = a_player->GetMagicCaster(src);
				if (caster && caster->state.get() != RE::MagicCaster::State::kNone) {
					return true;
				}
			}
			return false;
		}
		// ---------- Frost Surfer: ice patches ----------
		// While Frostbite is being cast, every interval a ray goes from the head toward
		// the crosshair; if it hits the ground, an ice patch appears (vanilla model, visual only) and lasts a few seconds.
		struct Puddle
		{
			RE::NiPoint3                            pos;
			float                                   timeLeft{ 0.f };
			RE::NiPointer<RE::BSTempEffectParticle> fx;
		};
		std::vector<Puddle> g_puddles;
		float               g_iceGrip{ 0.f };
		float               g_iceBlend{ 0.f };
		std::atomic<float>  g_iceBlendPublic{ 0.f };
		RE::NiPoint3        g_aimDir{};
		bool                g_hasAim{ false };

		RE::BGSImpactDataSet* FrostbiteImpact()
		{
			if (!g_frostbite) {
				return nullptr;
			}
			for (auto eff : g_frostbite->effects) {
				if (eff && eff->baseEffect && eff->baseEffect->data.impactDataSet) {
					return eff->baseEffect->data.impactDataSet;
				}
			}
			return nullptr;
		}
		float               g_puddleTimer{ 0.f };

		bool RayHit(RE::PlayerCharacter* a_player, const RE::NiPoint3& a_from, const RE::NiPoint3& a_to, RE::NiPoint3& a_hit, float& a_nz)
		{
			auto cell = a_player->GetParentCell();
			auto world = cell ? cell->GetbhkWorld() : nullptr;
			if (!world) {
				return false;
			}
			const float scale = RE::bhkWorld::GetWorldScale();
			RE::CFilter filter{};
			a_player->GetCollisionFilterInfo(filter);
			RE::bhkPickData pick{};
			pick.rayInput.from = RE::hkVector4(a_from.x * scale, a_from.y * scale, a_from.z * scale, 0.f);
			pick.rayInput.to = RE::hkVector4(a_to.x * scale, a_to.y * scale, a_to.z * scale, 0.f);
			pick.rayInput.filterInfo.filter = (filter.filter & 0xFFFF0000) | static_cast<std::uint32_t>(RE::COL_LAYER::kLOS);
			{
				RE::BSReadLockGuard lock(world->worldLock);
				world->PickObject(pick);
			}
			if (!pick.rayOutput.HasHit()) {
				return false;
			}
			const float k = pick.rayOutput.hitFraction;
			a_hit = a_from + (a_to - a_from) * k;
			a_nz = pick.rayOutput.normal.quad.m128_f32[2];
			return true;
		}

		void SpawnPuddle(RE::PlayerCharacter* a_player, const RE::NiPoint3& a_pos)
		{
			const auto& s = GetSettings();
			for (auto& p : g_puddles) {
				if ((p.pos - a_pos).Length() < s.perkFrostPuddleRadius * 0.5f) {
					p.timeLeft = s.perkFrostPuddleDuration;  // there is already a patch here: refresh it
					return;
				}
			}
			Puddle p;
			p.pos = a_pos;
			p.timeLeft = s.perkFrostPuddleDuration;
			// same frost mark as Frostbite: plays the spell's own impact (decal) at the aimed point
			if (auto ids = FrostbiteImpact(); ids && g_hasAim) {
				auto mgr = RE::BGSImpactManager::GetSingleton();
				RE::NiPoint3 dir = g_aimDir;
				const bool ok = mgr && mgr->PlayImpactEffect(a_player, ids, "NPC Head [Head]", dir, s.perkFrostPuddleRange, false, false);
				SKSE::log::info("[perks] Frost Surfer: Frostbite frost mark -> {}", ok ? "ok" : "failed");
			}
			if (auto cell = a_player->GetParentCell(); cell && !s.perkFrostPuddleModel.empty()) {
				auto fx = RE::BSTempEffectParticle::Spawn(cell, s.perkFrostPuddleDuration + 1.f, s.perkFrostPuddleModel.c_str(),
					RE::NiPoint3{}, a_pos, s.perkFrostPuddleScale, 7, nullptr);
				p.fx.reset(fx);
			}
			g_puddles.push_back(std::move(p));
			SKSE::log::info("[perks] Frost Surfer: ice patch at ({:.0f},{:.0f},{:.0f}), {} active", a_pos.x, a_pos.y, a_pos.z, g_puddles.size());
		}

		void UpdatePuddles(RE::PlayerCharacter* a_player, float a_delta, bool a_castingFrost)
		{
			const auto& s = GetSettings();
			if (a_castingFrost) {
				g_puddleTimer -= a_delta;
				if (g_puddleTimer <= 0.f) {
					g_puddleTimer = s.perkFrostPuddleInterval;
					const float  pitch = a_player->data.angle.x;
					const float  yaw = a_player->data.angle.z;
					const RE::NiPoint3 dir{ std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), -std::sin(pitch) };
					g_aimDir = dir;
					g_hasAim = true;
					RE::NiPoint3 from = a_player->GetPosition() + RE::NiPoint3{ 0.f, 0.f, 110.f * a_player->GetScale() };
					RE::NiPoint3 hit;
					float        nz = 0.f;
					if (RayHit(a_player, from + dir * 30.f, from + dir * s.perkFrostPuddleRange, hit, nz) && nz > 0.5f) {
						SpawnPuddle(a_player, hit);
					}
				}
			} else {
				g_puddleTimer = 0.f;
			}

			bool onIce = false;
			const RE::NiPoint3 me = a_player->GetPosition();
			for (auto it = g_puddles.begin(); it != g_puddles.end();) {
				it->timeLeft -= a_delta;
				if (it->timeLeft <= 0.f) {
					if (it->fx) {
						if (auto obj = it->fx->particleObject.get()) {
							obj->SetAppCulled(true);
						}
						it->fx->lifetime = 0.f;
					}
					it = g_puddles.erase(it);
					continue;
				}
				const float dx = me.x - it->pos.x, dy = me.y - it->pos.y, dz = me.z - it->pos.z;
				if (dx * dx + dy * dy < s.perkFrostPuddleRadius * s.perkFrostPuddleRadius && std::abs(dz) < 100.f) {
					onIce = true;
				}
				++it;
			}
			onIce = onIce && Has(a_player, g_frostSurfer);
			// keep the bonus a little after leaving the ice and ramp it up/down smoothly (otherwise it's a short jolt)
			g_iceGrip = onIce ? s.perkFrostIceLinger : std::max(0.f, g_iceGrip - a_delta);
			const float target = (onIce || g_iceGrip > 0.f) ? 1.f : 0.f;
			const float rate = target > g_iceBlend ? 1.f / std::max(s.perkFrostRampUp, 0.01f) : 1.f / std::max(s.perkFrostRampDown, 0.01f);
			g_iceBlend = target > g_iceBlend ? std::min(target, g_iceBlend + rate * a_delta) : std::max(target, g_iceBlend - rate * a_delta);
			g_iceBlendPublic = g_iceBlend;
			if (onIce != g_onIce.load()) {
				SKSE::log::info("[perks] Frost Surfer: {} ice patch (slide x{:.1f})", onIce ? "ENTERED" : "left", onIce ? s.perkFrostSurferSlideMult : 1.f);
			}
			g_onIce = onIce;
		}

		// Frost Surfer: during Arcane Surge, casting Frostbite costs no magicka.		// Frostbite is a concentration spell (costs per second): we refund the magicka lost since the previous frame
		// while only Frostbite is being cast.
		void FrostSurferRefund(RE::PlayerCharacter* a_player, float a_delta)
		{
			if (g_surgeTimer > 0.f) {
				g_surgeTimer = std::max(0.f, g_surgeTimer - a_delta);
			}
			auto        av = a_player->AsActorValueOwner();
			const float mag = av->GetActorValue(RE::ActorValue::kMagicka);
			bool        frost = false, other = false;
			if (g_frostbite && Has(a_player, g_frostSurfer)) {  // ice patches: always with the perk
				for (auto src : { RE::MagicSystem::CastingSource::kLeftHand, RE::MagicSystem::CastingSource::kRightHand }) {
					auto caster = a_player->GetMagicCaster(src);
					if (!caster || caster->state.get() == RE::MagicCaster::State::kNone) {
						continue;
					}
					(caster->currentSpell == g_frostbite ? frost : other) = true;
				}
			}
			const bool free = frost && !other && g_surgeTimer > 0.f;  // zero cost: only during Arcane Surge
			if (free && g_lastMagicka >= 0.f && mag < g_lastMagicka) {
				const float back = g_lastMagicka - mag;
				av->RestoreActorValue(RE::ActorValue::kMagicka, back);
				if (g_refunded == 0.f) {
					SKSE::log::info("[perks] Frost Surfer: free Frostbite during Arcane Surge ({:.1f} s left)", g_surgeTimer);
				}
				g_refunded += back;
			} else if (!free && g_refunded > 0.f) {
				SKSE::log::info("[perks] Frost Surfer: Frostbite stopped; total magicka refunded = {:.1f}", g_refunded);
				g_refunded = 0.f;
			}
			g_lastMagicka = av->GetActorValue(RE::ActorValue::kMagicka);
			UpdatePuddles(a_player, a_delta, frost);
		}
	}

	void OnDataLoaded()
	{
		g_power = Find<RE::SpellItem>(0x820, "power DM_PerkTreePower");
		g_surgeBuff = Find<RE::SpellItem>(0x821, "buff DM_ArcaneSurgeBuff");
		g_extraStamina = Find<RE::BGSPerk>(0x830, "perk Extra Stamina");
		g_kineticDash = Find<RE::BGSPerk>(0x831, "perk Kinetic Dash");
		g_mastery1 = Find<RE::BGSPerk>(0x832, "perk Stamina Mastery I");
		g_arcaneSurge = Find<RE::BGSPerk>(0x833, "perk Arcane Surge");
		g_mastery2 = Find<RE::BGSPerk>(0x834, "perk Stamina Mastery II");
		g_frostSurfer = Find<RE::BGSPerk>(0x835, "perk Frost Surfer");
		if (auto dh = RE::TESDataHandler::GetSingleton()) {
			g_frostbite = dh->LookupForm<RE::SpellItem>(0x2B96B, "Skyrim.esm");
			SKSE::log::info("[perks] Frostbite (Skyrim.esm 02B96B) -> {}", g_frostbite ? "ok" : "NOT found");
		}
		if (auto src = RE::ScriptEventSourceHolder::GetSingleton()) {
			src->AddEventSink<RE::TESSpellCastEvent>(&g_castSink);
		}
	}

	void OnGameLoaded()
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;
		}
		if (g_power && !player->HasSpell(g_power)) {
			player->AddSpell(g_power);
			SKSE::log::info("[perks] power 'Deadlock Movement Perk Tree' added to the player");
		}
		const auto& s = GetSettings();
		if (s.perkDebugPoints > 0) {
			auto& pts = player->GetPlayerRuntimeData().perkCount;
			if (pts < s.perkDebugPoints) {
				SKSE::log::info("[perks] DEBUG: perk points {} -> {} (PerkDebugPoints)", pts, s.perkDebugPoints);
				pts = static_cast<std::uint8_t>(std::min(s.perkDebugPoints, 255));
			}
		}
		g_kineticTimer = 0.f;
		g_advJumps = 0;
		g_spTimer = GetSettings().disableSkyParkourSlide ? 0.f : -1.f;
		g_spCalls = 0;
		Poll(player, true);
	}

	void Update(RE::PlayerCharacter* a_player, float a_delta)
	{
		if (!a_player) {
			return;
		}
		const auto& s = GetSettings();
		if (g_spTimer >= 0.f) {
			g_spTimer += a_delta;
			// twice (2 s and 8 s): its MCM script may turn it back on when the save loads
			if ((g_spCalls == 0 && g_spTimer > 2.f) || (g_spCalls == 1 && g_spTimer > 8.f)) {
				DisableSkyParkourSlide();
				if (++g_spCalls >= 2) {
					g_spTimer = -1.f;
				}
			}
		}
		g_pollTimer -= a_delta;
		if (g_pollTimer <= 0.f) {
			g_pollTimer = 0.5f;
			Poll(a_player, false);
		}

		// advanced jumps coming from the physics
		for (int n = g_advJumps.exchange(0); n > 0; --n) {
			const bool k = Has(a_player, g_kineticDash);
			const bool a = Has(a_player, g_arcaneSurge);
			SKSE::log::info("[perks] advanced jump: KineticDash={} ArcaneSurge={}", k, a);
			if (k) {
				if (g_kineticTimer > 0.f) {
					SKSE::log::info("[perks] Kinetic Dash: already active ({:.1f} s left), duration restarted", g_kineticTimer);
				}
				g_kineticTimer = s.perkKineticDuration;  // doesn't stack: just restarts
				g_kineticLoggedUse = false;
				SKSE::log::info("[perks] Kinetic Dash: attacks/spells x{:.2f} for {:.1f} s", s.perkKineticAnimMult, s.perkKineticDuration);
			}
			if (a) {
				auto        av = a_player->AsActorValueOwner();
				const float before = av->GetActorValue(RE::ActorValue::kMagicka);
				av->RestoreActorValue(RE::ActorValue::kMagicka, s.perkArcaneMagicka);
				const float after = av->GetActorValue(RE::ActorValue::kMagicka);
				SKSE::log::info("[perks] Arcane Surge: magicka {:.0f} -> {:.0f} (+{:.0f} requested)", before, after, s.perkArcaneMagicka);
				if (g_surgeBuff) {
					// doesn't stack: remove the previous buff before applying it again (just restarts the 10 s)
					std::vector<RE::ActiveEffect*> old;
					if (auto list = a_player->AsMagicTarget()->GetActiveEffectList()) {
						for (auto ae : *list) {
							if (ae && ae->spell == g_surgeBuff && !ae->flags.any(RE::ActiveEffect::Flag::kDispelled)) {
								old.push_back(ae);
							}
						}
					}
					for (auto ae : old) {
						ae->Dispel(true);  // outside the loop: Dispel may modify the list
					}
					const auto removed = old.size();
					if (removed > 0) {
						SKSE::log::info("[perks] Arcane Surge: previous buff removed ({} effects), duration restarted", removed);
					}
					if (auto caster = a_player->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant)) {
						caster->CastSpellImmediate(g_surgeBuff, false, a_player, 1.f, false, 0.f, a_player);
						g_surgeTimer = 10.f;  // same duration as the spell in the ESP
						SKSE::log::info("[perks] Arcane Surge: cost buff applied. Modifiers now: Alt={:.0f} Con={:.0f} Des={:.0f} Ilu={:.0f} Res={:.0f} (% discount)",
							av->GetActorValue(RE::ActorValue::kAlterationModifier), av->GetActorValue(RE::ActorValue::kConjurationModifier),
							av->GetActorValue(RE::ActorValue::kDestructionModifier), av->GetActorValue(RE::ActorValue::kIllusionModifier),
							av->GetActorValue(RE::ActorValue::kRestorationModifier));
					}
				} else {
					SKSE::log::warn("[perks] Arcane Surge: spell DM_ArcaneSurgeBuff not found");
				}
			}
		}

		FrostSurferRefund(a_player, a_delta);

		if (g_kineticTimer > 0.f) {
			g_kineticTimer -= a_delta;
			if (g_kineticTimer <= 0.f) {
				g_kineticTimer = 0.f;
				SKSE::log::info("[perks] Kinetic Dash: buff ended");
			}
		}
	}

	float IceBlend() { return g_iceBlendPublic.load(); }

	float SlideSpeedMult()
	{
		return 1.f + (GetSettings().perkFrostSurferSlideMult - 1.f) * g_iceBlendPublic.load();
	}

	int   BonusCharges() { return g_bonusCharges.load(); }
	float RegenMult() { return g_regenMult.load(); }
	float SpeedMult() { return g_speedMult.load(); }

	void OnAdvancedJump() { g_advJumps.fetch_add(1); }

	float AnimDeltaMult(RE::PlayerCharacter* a_player)
	{
		if (g_kineticTimer <= 0.f || !a_player || !IsAttackingOrCasting(a_player)) {
			return 1.f;
		}
		if (!g_kineticLoggedUse) {
			g_kineticLoggedUse = true;
			SKSE::log::info("[perks] Kinetic Dash: speeding up attack/spell animation (x{:.2f})", GetSettings().perkKineticAnimMult);
		}
		return GetSettings().perkKineticAnimMult;
	}
}

#include "Fx.h"

#include "Settings.h"

// Movement visual effects, vanilla assets only:
//  - dash / double-jump trail: effect shader on the character (default FrostShortFXShader, blue),
//    which lingers for TrailLinger seconds after the dash/jump ends;
//  - slide trail: effect shader (default SteamFXShader, grey) while sliding;
//  - dust at the feet while sliding and a "puff" at the feet on double jump: temporary particles
//    (the game's dust/explosion .nif models) spawned at the feet, with no gameplay effect.

namespace DM::Fx
{
	namespace
	{
		constexpr int kModeSlide = 2;  // Movement::Mode::kSlide

		// We don't keep the pointer returned by ApplyEffectShader (on AE it is not a reliable
		// pointer and caused a crash). To stop it, we look the effect up in the game's effect list.
		struct Trail
		{
			bool                 active{ false };
			float                checkTimer{ 0.f };
			std::uint32_t        formID{ 0 };
			RE::TESEffectShader* shader{ nullptr };
		};

		Trail g_dashTrail;
		Trail g_slideTrail;
		float g_airJumpTimer{ 0.f };
		float g_dustTimer{ 0.f };
		float g_trailTimer{ 0.f };
		float g_emitAfter{ 0.f };

		// Recolors the shader (fill, edge and particles) with "R,G,B". Changes the vanilla form in memory.
		void Tint(RE::TESEffectShader* a_shader, const std::string& a_rgb)
		{
			if (!a_shader || a_rgb.empty()) {
				return;
			}
			int r = 0, g = 0, b = 0;
			if (std::sscanf(a_rgb.c_str(), "%d , %d , %d", &r, &g, &b) != 3) {
				SKSE::log::warn("Effects: invalid color '{}'", a_rgb);
				return;
			}
			auto clamp8 = [](int v) { return static_cast<std::uint8_t>(std::clamp(v, 0, 255)); };
			auto set = [&](RE::Color& c) { c.red = clamp8(r); c.green = clamp8(g); c.blue = clamp8(b); };
			auto& d = a_shader->data;
			set(d.fillTextureEffectColorKey1);
			set(d.edgeEffectColor);
			set(d.colorKey1);
			set(d.colorKey2);
			set(d.colorKey3);
			SKSE::log::info("Effects: shader {:08X} recolored to {},{},{}", a_shader->GetFormID(), r, g, b);
		}

		RE::TESEffectShader* Resolve(Trail& a_trail, std::uint32_t a_formID, const std::string& a_tint = {})
		{
			if (a_trail.formID != a_formID) {
				a_trail.formID = a_formID;
				a_trail.shader = a_formID ? RE::TESForm::LookupByID<RE::TESEffectShader>(a_formID) : nullptr;
				if (a_formID && !a_trail.shader) {
					SKSE::log::warn("Effects: effect shader {:08X} not found.", a_formID);
				}
				Tint(a_trail.shader, a_tint);
			}
			return a_trail.shader;
		}
		// Applies a_fn to each effect of this shader on the player; returns how many it found.
		int ForEachOurs(RE::PlayerCharacter* a_player, RE::TESEffectShader* a_shader, const std::function<void(RE::ShaderReferenceEffect*)>& a_fn)
		{
			auto lists = RE::ProcessLists::GetSingleton();
			if (!lists || !a_shader) {
				return 0;
			}
			int found = 0;
			lists->ForEachShaderEffect([&](RE::ShaderReferenceEffect* a_effect) {
				if (a_effect && a_effect->effectData == a_shader && !a_effect->finished) {
					auto target = a_effect->target.get();
					if (target && target.get() == a_player) {
						++found;
						a_fn(a_effect);
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			return found;
		}

		// Keeps the shader on while a_want; when turned off, lets it finish after a_linger seconds.
		void Hold(Trail& a_trail, std::uint32_t a_formID, RE::PlayerCharacter* a_player, bool a_want, float a_linger, float a_delta, const std::string& a_tint = {})
		{
			auto shader = Resolve(a_trail, a_formID, a_tint);
			if (!a_player || !shader) {
				a_trail.active = false;
				return;
			}
			if (a_want) {
				a_trail.checkTimer -= a_delta;
				if (a_trail.active && a_trail.checkTimer <= 0.f) {
					a_trail.checkTimer = 0.5f;
					if (ForEachOurs(a_player, shader, [](RE::ShaderReferenceEffect*) {}) == 0) {
						a_trail.active = false;  // the game ended it (cell change etc.): reapply
					}
				}
				if (!a_trail.active) {
					a_player->ApplyEffectShader(shader, -1.f);
					a_trail.active = true;
					a_trail.checkTimer = 0.5f;
				}
				return;
			}
			if (a_trail.active) {
				const float linger = std::max(a_linger, 0.f);
				ForEachOurs(a_player, shader, [linger](RE::ShaderReferenceEffect* a_effect) {
					a_effect->lifetime = a_effect->age + linger;
				});
				a_trail.active = false;
			}
		}
		RE::NiAVObject* FindNode(RE::PlayerCharacter* a_player, const char* a_name)
		{
			auto root = a_player->Get3D();
			return root ? root->GetObjectByName(a_name) : nullptr;
		}

		// Particles that need recoloring: the model is cloned asynchronously, so
		// we wait for particleObject to appear (up to ~1 s) and then change the materials' color.
		struct PendingTint
		{
			RE::NiPointer<RE::BSTempEffectParticle> fx;
			float                                   age{ 0.f };
			float                                   life{ 1.f };
			bool                                    tint{ false };
			bool                                    tinted{ false };
			float                                   r{ 1.f }, g{ 1.f }, b{ 1.f };
		};
		std::vector<PendingTint> g_pendingTints;
		bool                     g_tintLogged{ false };

		bool ParseRGB(const std::string& a_rgb, float& r, float& g, float& b)
		{
			int ir = 0, ig = 0, ib = 0;
			if (a_rgb.empty() || std::sscanf(a_rgb.c_str(), "%d , %d , %d", &ir, &ig, &ib) != 3) {
				return false;
			}
			r = std::clamp(ir, 0, 255) / 255.f;
			g = std::clamp(ig, 0, 255) / 255.f;
			b = std::clamp(ib, 0, 255) / 255.f;
			return true;
		}

		void ApplyTint(RE::NiAVObject* a_obj, float r, float g, float b)
		{
			const bool noVertexColor = GetSettings().fxSlideTrailNoVertexColor;
			RE::BSVisit::TraverseScenegraphGeometries(a_obj, [&](RE::BSGeometry* a_geom) {
				auto prop = a_geom->GetGeometryRuntimeData().shaderProperty.get();
				auto effect = prop ? netimmerse_cast<RE::BSEffectShaderProperty*>(prop) : nullptr;
				if (!effect) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				auto mat = effect->GetMaterial();
				if (!g_tintLogged) {
					g_tintLogged = true;
					SKSE::log::info("Effects: tint '{}' flags={:016X} base=({:.2f},{:.2f},{:.2f},{:.2f}) tex='{}' grey='{}'",
						a_geom->name.c_str(), effect->flags.underlying(),
						mat ? mat->baseColor.red : -1.f, mat ? mat->baseColor.green : -1.f, mat ? mat->baseColor.blue : -1.f, mat ? mat->baseColor.alpha : -1.f,
						mat ? mat->sourceTexturePath.c_str() : "", mat ? mat->greyscaleTexturePath.c_str() : "");
				}
				// the color palette (greyscale -> color) and vertex colors tint it blue: turn them off and use the base color
				effect->flags.reset(RE::BSShaderProperty::EShaderPropertyFlag::kGrayscaleToPaletteColor);
				if (noVertexColor) {
					effect->flags.reset(RE::BSShaderProperty::EShaderPropertyFlag::kVertexColors);
				}
				if (mat) {
					mat->baseColor.red = r;
					mat->baseColor.green = g;
					mat->baseColor.blue = b;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		// The lifetime passed to Spawn doesn't cut particles the .nif already emitted (they stay
		// in the air for seconds). So we keep the trail ones and hide the whole model at the end.
		void UpdateTints(float a_delta)
		{
			for (auto it = g_pendingTints.begin(); it != g_pendingTints.end();) {
				it->age += a_delta;
				auto obj = it->fx ? it->fx->particleObject.get() : nullptr;
				if (obj && it->tint && !it->tinted) {
					ApplyTint(obj, it->r, it->g, it->b);
					it->tinted = true;
				}
				bool done = !it->fx;
				if (!done && it->age >= it->life) {
					if (obj) {
						obj->SetAppCulled(true);
					}
					it->fx->lifetime = 0.f;
					done = true;
				}
				if (done) {
					it = g_pendingTints.erase(it);
				} else {
					++it;
				}
			}
		}

		void SpawnAt(RE::PlayerCharacter* a_player, const std::string& a_model, const RE::NiPoint3& a_pos, float a_scale, float a_lifetime, const std::string& a_tint = {}, bool a_cull = false)
		{
			if (a_model.empty()) {
				return;
			}
			auto cell = a_player->GetParentCell();
			if (!cell) {
				return;
			}
			auto fx = RE::BSTempEffectParticle::Spawn(cell, a_cull ? a_lifetime + 0.5f : a_lifetime, a_model.c_str(), RE::NiPoint3{}, a_pos, a_scale, 7, nullptr);
			if (!fx) {
				static int failed = 0;
				if ((++failed % 50) == 1) {
					SKSE::log::info("Effects: the game refused particle '{}' ({} times)", a_model, failed);
				}
				return;
			}
			PendingTint t;
			t.tint = ParseRGB(a_tint, t.r, t.g, t.b);
			if ((t.tint || a_cull) && g_pendingTints.size() < 1024) {
				t.fx.reset(fx);
				t.life = a_cull ? a_lifetime : 1.f;
				g_pendingTints.push_back(std::move(t));
			}
		}
		void SpawnAtFeet(RE::PlayerCharacter* a_player, const std::string& a_model, float a_scale, float a_lifetime)
		{
			bool any = false;
			for (auto name : { "NPC L Foot [Lft ]", "NPC R Foot [Rft ]" }) {
				if (auto node = FindNode(a_player, name)) {
					SpawnAt(a_player, a_model, node->world.translate, a_scale, a_lifetime);
					any = true;
				}
			}
			if (!any) {
				SpawnAt(a_player, a_model, a_player->GetPosition(), a_scale, a_lifetime);
			}
		}
		// Continuous trail in the world: particles every a_spacing units along the path
		// travelled since the last frame (interpolated). Each stays where it spawned and fades in a_life s.
		struct Emitter
		{
			bool         have{ false };
			RE::NiPoint3 last{};
		};
		Emitter g_dashEmitter;
		Emitter g_slideEmitter;

		void Emit(Emitter& a_em, RE::PlayerCharacter* a_player, bool a_on, const std::string& a_model, const std::string& a_node, float a_spacing, float a_scale, float a_life, const std::string& a_tint = {})
		{
			if (!a_on || a_model.empty()) {
				a_em.have = false;
				return;
			}
			const auto& s = GetSettings();
			auto        node = FindNode(a_player, a_node.c_str());
			const auto  pos = node ? node->world.translate : a_player->GetPosition() + RE::NiPoint3{ 0.f, 0.f, s.fxTrailHeight * a_player->GetScale() };
			if (!a_em.have) {
				SpawnAt(a_player, a_model, pos, a_scale, a_life, a_tint, true);
				a_em.last = pos;
				a_em.have = true;
				return;
			}
			const RE::NiPoint3 d = pos - a_em.last;
			const float        dist = d.Length();
			const float        spacing = std::max(a_spacing, 2.f);
			if (dist > 500.f) {
				a_em.last = pos;  // teleport / cell change
			} else if (dist >= spacing) {
				const int n = std::min(static_cast<int>(dist / spacing), 12);
				for (int k = 1; k <= n; ++k) {
					SpawnAt(a_player, a_model, a_em.last + d * ((spacing * k) / dist), a_scale, a_life, a_tint, true);
				}
				a_em.last = a_em.last + d * ((spacing * n) / dist);
			}
		}	}

	void Update(RE::PlayerCharacter* a_player, float a_delta, int a_mode, bool a_dashing, int a_events)
	{
		const auto& s = GetSettings();
		if (!a_player || !s.fxEnabled) {
			Hold(g_dashTrail, s.fxDashTrailShader, a_player, false, 0.f, a_delta, s.fxDashTrailColor);
			Hold(g_slideTrail, s.fxSlideTrailShader, a_player, false, 0.f, a_delta);
			return;
		}

		// double jump: puff of wind/dust from the feet
		if (a_events & kAirJump) {
			g_airJumpTimer = s.fxAirJumpTrailTime;
			SpawnAtFeet(a_player, s.fxAirJumpPuffModel, s.fxAirJumpPuffScale, s.fxParticleLifetime);
			if (!s.fxAirJumpPuffModel2.empty()) {
				SpawnAt(a_player, s.fxAirJumpPuffModel2, a_player->GetPosition(), s.fxAirJumpPuffScale2, s.fxParticleLifetime);
			}
		}
		g_airJumpTimer = std::max(0.f, g_airJumpTimer - a_delta);

		// blue trail: dash and double jump. Particles left in the world along the path (they stay where
		// they spawned and fade ~TrailLinger later); the body shader is optional.
		UpdateTints(a_delta);
		const bool sliding = a_mode == kModeSlide;
		const bool inAir = a_player->IsInMidair();
		const float emitAfter = inAir ? s.fxTrailEmitAfterAir : s.fxTrailEmitAfter;
		if (a_dashing || g_airJumpTimer > 0.f) {
			g_emitAfter = emitAfter;
		} else {
			g_emitAfter = std::min(std::max(0.f, g_emitAfter - a_delta), emitAfter);
		}
		if (sliding) {
			g_emitAfter = 0.f;  // became a slide: the blue trail stops and the grey one starts
		}
		const bool trailOn = !sliding && (a_dashing || g_airJumpTimer > 0.f || g_emitAfter > 0.f);
		Hold(g_dashTrail, s.fxDashTrailShader, a_player, s.fxDashBodyShader && trailOn, s.fxTrailLinger, a_delta, s.fxDashTrailColor);
		Emit(g_dashEmitter, a_player, trailOn, s.fxDashTrailModel, s.fxDashTrailNode, s.fxDashTrailSpacing, s.fxDashTrailScale, std::max(s.fxTrailLinger, 0.05f) + 0.1f);

		// slide: grey trail + dust at the feet
		Hold(g_slideTrail, s.fxSlideTrailShader, a_player, s.fxSlideBodyShader && sliding, s.fxSlideTrailLinger, a_delta);
		Emit(g_slideEmitter, a_player, sliding, s.fxSlideTrailModel, s.fxDashTrailNode, s.fxSlideTrailSpacing, s.fxSlideTrailScale, std::max(s.fxSlideTrailLinger, 0.05f) + 0.1f, s.fxSlideTrailColor);
		if (sliding && s.fxDustInterval > 0.f) {
			g_dustTimer -= a_delta;
			if (g_dustTimer <= 0.f) {
				g_dustTimer = s.fxDustInterval;
				SpawnAtFeet(a_player, s.fxDustModel, s.fxDustScale, s.fxParticleLifetime);
			}
		} else {
			g_dustTimer = 0.f;
		}
	}
}

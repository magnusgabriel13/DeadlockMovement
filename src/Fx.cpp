#include "Fx.h"

#include "Settings.h"

// Efeitos visuais do movimento, só com assets vanilla:
//  - rastro do dash / pulo duplo: effect shader no personagem (padrão FrostShortFXShader, azul),
//    que continua por TrailLinger segundos depois que o dash/pulo acaba;
//  - rastro do slide: effect shader (padrão SteamFXShader, cinza) enquanto desliza;
//  - poeira nos pés durante o slide e "lufada" nos pés no pulo duplo: partículas temporárias
//    (modelos .nif de poeira/explosão do jogo) criadas na posição dos pés, sem efeito de gameplay.

namespace DM::Fx
{
	namespace
	{
		constexpr int kModeSlide = 2;  // Movement::Mode::kSlide

		// Não guardamos o ponteiro devolvido por ApplyEffectShader (no AE ele não é um ponteiro
		// confiável e causou crash). Para encerrar, procuramos o efeito na lista de efeitos do jogo.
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

		// Recolore o shader (fill, borda e partículas) com "R,G,B". Muda o form vanilla em memória.
		void Tint(RE::TESEffectShader* a_shader, const std::string& a_rgb)
		{
			if (!a_shader || a_rgb.empty()) {
				return;
			}
			int r = 0, g = 0, b = 0;
			if (std::sscanf(a_rgb.c_str(), "%d , %d , %d", &r, &g, &b) != 3) {
				SKSE::log::warn("Efeitos: cor inválida '{}'", a_rgb);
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
			SKSE::log::info("Efeitos: shader {:08X} recolorido para {},{},{}", a_shader->GetFormID(), r, g, b);
		}

		RE::TESEffectShader* Resolve(Trail& a_trail, std::uint32_t a_formID, const std::string& a_tint = {})
		{
			if (a_trail.formID != a_formID) {
				a_trail.formID = a_formID;
				a_trail.shader = a_formID ? RE::TESForm::LookupByID<RE::TESEffectShader>(a_formID) : nullptr;
				if (a_formID && !a_trail.shader) {
					SKSE::log::warn("Efeitos: effect shader {:08X} não encontrado.", a_formID);
				}
				Tint(a_trail.shader, a_tint);
			}
			return a_trail.shader;
		}
		// Aplica a_fn a cada efeito deste shader no jogador; devolve quantos achou.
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

		// Liga o shader enquanto a_want; ao desligar, deixa ele terminar depois de a_linger segundos.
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
						a_trail.active = false;  // o jogo encerrou (troca de célula etc.): reaplica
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

		// Partículas que precisam ser recoloridas: o modelo é clonado de forma assíncrona, então
		// esperamos o particleObject aparecer (até ~1 s) e aí trocamos a cor dos materiais.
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
					SKSE::log::info("Efeitos: tint '{}' flags={:016X} base=({:.2f},{:.2f},{:.2f},{:.2f}) tex='{}' grey='{}'",
						a_geom->name.c_str(), effect->flags.underlying(),
						mat ? mat->baseColor.red : -1.f, mat ? mat->baseColor.green : -1.f, mat ? mat->baseColor.blue : -1.f, mat ? mat->baseColor.alpha : -1.f,
						mat ? mat->sourceTexturePath.c_str() : "", mat ? mat->greyscaleTexturePath.c_str() : "");
				}
				// paleta de cor (greyscale -> cor) e cor por vértice tingem de azul: desliga e usa a cor base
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

		// O tempo de vida passado ao Spawn não corta as partículas que o .nif já emitiu (elas ficam
		// no ar segundos). Por isso guardamos as do rastro e escondemos o modelo inteiro no fim.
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
					SKSE::log::info("Efeitos: o jogo recusou partícula '{}' ({} vezes)", a_model, failed);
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
		// Rastro contínuo no mundo: partículas espaçadas a cada a_spacing unidades ao longo do caminho
		// percorrido desde o último frame (interpolado). Cada uma fica onde nasceu e some em a_life s.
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
				a_em.last = pos;  // teleporte / troca de célula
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

		// pulo duplo: lufada de vento/poeira saindo dos pés
		if (a_events & kAirJump) {
			g_airJumpTimer = s.fxAirJumpTrailTime;
			SpawnAtFeet(a_player, s.fxAirJumpPuffModel, s.fxAirJumpPuffScale, s.fxParticleLifetime);
			if (!s.fxAirJumpPuffModel2.empty()) {
				SpawnAt(a_player, s.fxAirJumpPuffModel2, a_player->GetPosition(), s.fxAirJumpPuffScale2, s.fxParticleLifetime);
			}
		}
		g_airJumpTimer = std::max(0.f, g_airJumpTimer - a_delta);

		// rastro azul: dash e pulo duplo. Partículas deixadas no mundo ao longo do caminho (ficam onde
		// nasceram e somem ~TrailLinger depois); o shader no corpo é opcional.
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
			g_emitAfter = 0.f;  // virou slide: o rastro azul para e entra o cinza
		}
		const bool trailOn = !sliding && (a_dashing || g_airJumpTimer > 0.f || g_emitAfter > 0.f);
		Hold(g_dashTrail, s.fxDashTrailShader, a_player, s.fxDashBodyShader && trailOn, s.fxTrailLinger, a_delta, s.fxDashTrailColor);
		Emit(g_dashEmitter, a_player, trailOn, s.fxDashTrailModel, s.fxDashTrailNode, s.fxDashTrailSpacing, s.fxDashTrailScale, std::max(s.fxTrailLinger, 0.05f) + 0.1f);

		// slide: rastro cinza + poeira nos pés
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

#include "Settings.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <string>
#include <unordered_map>

#include "SKSE/SKSE.h"

namespace DM
{
	namespace
	{
		std::string Trim(std::string a_str)
		{
			auto notSpace = [](unsigned char c) { return !std::isspace(c); };
			a_str.erase(a_str.begin(), std::find_if(a_str.begin(), a_str.end(), notSpace));
			a_str.erase(std::find_if(a_str.rbegin(), a_str.rend(), notSpace).base(), a_str.end());
			return a_str;
		}

		std::string Lower(std::string a_str)
		{
			std::ranges::transform(a_str, a_str.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_str;
		}

		using IniMap = std::unordered_map<std::string, std::string>;

		IniMap Parse(const std::filesystem::path& a_path)
		{
			IniMap        map;
			std::ifstream file(a_path);
			if (!file) {
				return map;
			}
			std::string section;
			std::string line;
			while (std::getline(file, line)) {
				if (auto pos = line.find_first_of(";#"); pos != std::string::npos) {
					line.erase(pos);
				}
				line = Trim(line);
				if (line.empty()) {
					continue;
				}
				if (line.front() == '[' && line.back() == ']') {
					section = Lower(Trim(line.substr(1, line.size() - 2)));
					continue;
				}
				auto eq = line.find('=');
				if (eq == std::string::npos) {
					continue;
				}
				map[section + "." + Lower(Trim(line.substr(0, eq)))] = Trim(line.substr(eq + 1));
			}
			return map;
		}

		void Get(const IniMap& a_map, const char* a_key, float& a_out)
		{
			if (auto it = a_map.find(Lower(a_key)); it != a_map.end()) {
				try {
					a_out = std::stof(it->second);
				} catch (...) {
					SKSE::log::warn("Valor inválido para {}: {}", a_key, it->second);
				}
			}
		}

		void Get(const IniMap& a_map, const char* a_key, int& a_out)
		{
			if (auto it = a_map.find(Lower(a_key)); it != a_map.end()) {
				try {
					a_out = std::stoi(it->second, nullptr, 0);
				} catch (...) {
					SKSE::log::warn("Valor inválido para {}: {}", a_key, it->second);
				}
			}
		}

		void Get(const IniMap& a_map, const char* a_key, std::uint32_t& a_out)
		{
			if (auto it = a_map.find(Lower(a_key)); it != a_map.end()) {
				try {
					a_out = static_cast<std::uint32_t>(std::stoul(it->second, nullptr, 0));  // aceita 0x2A
				} catch (...) {
					SKSE::log::warn("Valor inválido para {}: {}", a_key, it->second);
				}
			}
		}

		void Get(const IniMap& a_map, const char* a_key, std::string& a_out)
		{
			if (auto it = a_map.find(Lower(a_key)); it != a_map.end()) {
				a_out = it->second;
			}
		}

		void Get(const IniMap& a_map, const char* a_key, bool& a_out)
		{
			if (auto it = a_map.find(Lower(a_key)); it != a_map.end()) {
				auto v = Lower(it->second);
				a_out = (v == "1" || v == "true" || v == "yes" || v == "on");
			}
		}
	}

	Settings& GetSettings()
	{
		static Settings settings;
		return settings;
	}

	void Settings::Load(const std::filesystem::path& a_path)
	{
		auto ini = Parse(a_path);
		if (ini.empty()) {
			SKSE::log::warn("INI não encontrado ou vazio ({}); usando valores padrão.", a_path.string());
		}
		// Patches: DeadlockMovement_*.ini na mesma pasta sobrescrevem só as chaves que trazem (ordem alfabética)
		{
			std::vector<std::filesystem::path> patches;
			std::error_code                    ec;
			const auto                         stem = Lower(a_path.stem().string()) + "_";
			for (const auto& e : std::filesystem::directory_iterator(a_path.parent_path(), ec)) {
				const auto name = Lower(e.path().filename().string());
				if (e.is_regular_file() && name.starts_with(stem) && e.path().extension() == ".ini") {
					patches.push_back(e.path());
				}
			}
			std::ranges::sort(patches);
			for (const auto& p : patches) {
				const auto over = Parse(p);
				for (const auto& [k, v] : over) {
					ini[k] = v;
				}
				SKSE::log::info("INI de patch aplicado: {} ({} chaves)", p.filename().string(), over.size());
			}
		}
		if (ini.empty()) {
			return;
		}

#define DM_GET(section, name) Get(ini, section "." #name, name)
		DM_GET("General", enabled);
		DM_GET("General", debugLog);
		DM_GET("General", directionSource);
		DM_GET("General", disableWhenWeaponDrawn);
		DM_GET("General", preventFallDamage);

		DM_GET("Keys", dashKey);
		DM_GET("Keys", crouchKey);
		DM_GET("Keys", dashGamepad);
		DM_GET("Keys", crouchGamepad);
		DM_GET("Keys", crouchIsHold);
		DM_GET("Keys", useJumpUserEvent);

		DM_GET("Stamina", maxCharges);
		DM_GET("Stamina", chargeRegenTime);
		DM_GET("Stamina", regenInAir);
		DM_GET("Stamina", skyrimStaminaCostPerCharge);
		DM_GET("Stamina", notifyOutOfCharges);

		DM_GET("Dash", dashSpeed);
		DM_GET("Dash", dashDuration);
		DM_GET("Dash", dashExitSpeed);
		DM_GET("Dash", airDashSpeed);
		DM_GET("Dash", airDashDuration);
		DM_GET("Dash", noDashWhileCrouched);
		DM_GET("Dash", airDashExitSpeed);
		DM_GET("Dash", dashCooldown);
		DM_GET("Dash", airDashVerticalSpeed);
		DM_GET("Dash", maxAirDashes);
		DM_GET("Dash", dashWithoutInputGoesForward);
		DM_GET("Dash", dashAnimLockTime);

		DM_GET("DashJump", dashJumpWindowStart);
		DM_GET("DashJump", dashJumpWindowEnd);
		DM_GET("DashJump", dashJumpHorizontalSpeed);
		DM_GET("DashJump", dashJumpVerticalSpeed);
		DM_GET("AdvancedJump", advJumpEnabled);
		DM_GET("AdvancedJump", advJumpDelay);
		DM_GET("AdvancedJump", advJumpWindow);
		DM_GET("AdvancedJump", advJumpHorizontalSpeed);
		DM_GET("AdvancedJump", advJumpVerticalSpeed);
		DM_GET("Perks", perkMastery2RegenMult);
		DM_GET("Perks", perkMastery2SpeedMult);
		DM_GET("Perks", perkKineticDuration);
		DM_GET("Perks", perkKineticAnimMult);
		DM_GET("Perks", perkArcaneMagicka);
		DM_GET("Perks", perkFrostSurferSlideMult);
		DM_GET("Perks", perkFrostPuddleDuration);
		DM_GET("Perks", perkFrostPuddleRadius);
		DM_GET("Perks", perkFrostSlideCapMult);
		DM_GET("Perks", perkFrostIceLinger);
		DM_GET("Perks", perkFrostRampUp);
		DM_GET("Perks", perkFrostRampDown);
		DM_GET("Perks", perkFrostPuddleInterval);
		DM_GET("Perks", perkFrostPuddleRange);
		DM_GET("Perks", perkFrostPuddleModel);
		DM_GET("Perks", perkFrostPuddleScale);
		DM_GET("Perks", perkDebugPoints);
		DM_GET("DashJump", earlyDashJumpMult);
		DM_GET("DashJump", dashSlideWindow);

		DM_GET("Slide", slideMinStartSpeed);
		DM_GET("Slide", sprintSlideStartSpeed);
		DM_GET("Slide", runSlideStartSpeed);
		DM_GET("Slide", dashSlideSpeedMult);
		DM_GET("Slide", slideFriction);
		DM_GET("Slide", slideFrictionLinear);
		DM_GET("Slide", slideGravity);
		DM_GET("Slide", slideSlopeMult);
		DM_GET("Slide", slideMaxSpeed);
		DM_GET("Slide", slideEndSpeed);
		DM_GET("Slide", slideSteerDegPerSec);
		DM_GET("Slide", slideEndsOnCrouchRelease);
		DM_GET("Slide", slideJumpBoost);
		DM_GET("Slide", slideJumpMaxSpeed);

		DM_GET("Air", maxAirJumps);
		DM_GET("Air", airJumpCostsCharge);
		DM_GET("Air", airJumpVerticalSpeed);
		DM_GET("Air", airJumpHorizontalSpeed);
		DM_GET("Air", airJumpMomentumKeep);
		DM_GET("Air", airGravity);
		DM_GET("Air", airControlAccel);
		DM_GET("Air", airDrag);
		DM_GET("Air", airBaseSpeed);
		DM_GET("Air", landIntoSlideWhenCrouching);
		DM_GET("Air", groundMomentumDecay);

		Get(ini, "hud.enabled", hudEnabled);
		Get(ini, "hud.offsetx", hudOffsetX);
		Get(ini, "hud.offsety", hudOffsetY);
		Get(ini, "hud.scale", hudScale);
		Get(ini, "hud.opacity", hudOpacity);
		Get(ini, "hud.fadewhenfull", hudFadeWhenFull);
		Get(ini, "hud.fadedelay", hudFadeDelay);

		DM_GET("Animations", dashEventForward);
		DM_GET("Animations", dashEventBack);
		DM_GET("Animations", dashEventLeft);
		DM_GET("Animations", dashEventRight);
		DM_GET("Animations", slideStartEvent);
		DM_GET("Animations", slideEndEvent);
		DM_GET("Animations", airJumpEvent);
		DM_GET("Animations", dashCancelEvent);
		DM_GET("Animations", slideActorValue);
		DM_GET("Slide", disableSkyParkourSlide);
		DM_GET("Slide", parkourSlideEnabled);
		DM_GET("Slide", parkourSlideMinDot);
		DM_GET("Slide", parkourVariable);
		DM_GET("Animations", slideSheatheFists);
		DM_GET("Animations", slideRedrawFists);
		DM_GET("Animations", slideAnimHoldTime);
		DM_GET("Animations", airDashAnimValue);
		DM_GET("Animations", airDashAnimTime);
		DM_GET("Animations", dashAlwaysForwardAnim);
		DM_GET("Animations", faceMoveDirection);
		DM_GET("Slope", slideSlopeEnabled);
		DM_GET("Slope", slideSlopeMinAngle);
		DM_GET("Slope", slideSlopeMinAngleDown);
		DM_GET("Slope", slideSlopeDownhillMult);
		DM_GET("Slope", slideSlopeGravity);
		DM_GET("Slope", slideSlopeNoFrictionDownhill);
		DM_GET("Slope", slideSlopeMaxSpeed);
		DM_GET("Slope", slideDownhillStartSpeed);
		DM_GET("Slope", slideDownhillMinDot);
		DM_GET("Slope", stickEnabled);
		DM_GET("Slope", stickMaxAngle);
		DM_GET("Slope", stickGraceTime);
		DM_GET("Slope", stickDownSpeed);
		DM_GET("Slope", stickProbeDist);
		DM_GET("Slope", stickGapMin);
		DM_GET("Slope", stickWhileWalking);
		DM_GET("Slope", stickWalkMaxUpVz);
		DM_GET("Effects", fxEnabled);
		DM_GET("Effects", fxDashTrailShader);
		DM_GET("Effects", fxDashTrailColor);
		DM_GET("Effects", fxTrailLinger);
		DM_GET("Effects", fxDashBodyShader);
		DM_GET("Effects", fxSlideBodyShader);
		DM_GET("Effects", fxDashTrailModel);
		DM_GET("Effects", fxDashTrailNode);
		DM_GET("Effects", fxDashTrailInterval);
		DM_GET("Effects", fxDashTrailSpacing);
		DM_GET("Effects", fxTrailEmitAfter);
		DM_GET("Effects", fxTrailEmitAfterAir);
		DM_GET("Effects", fxTrailHeight);
		DM_GET("Effects", fxDashTrailScale);
		DM_GET("Effects", fxAirJumpTrailTime);
		DM_GET("Effects", fxSlideTrailShader);
		DM_GET("Effects", fxSlideTrailLinger);
		DM_GET("Effects", fxSlideTrailModel);
		DM_GET("Effects", fxSlideTrailSpacing);
		DM_GET("Effects", fxSlideTrailScale);
		DM_GET("Effects", fxSlideTrailColor);
		DM_GET("Effects", fxSlideTrailNoVertexColor);
		DM_GET("Effects", fxDustModel);
		DM_GET("Effects", fxDustInterval);
		DM_GET("Effects", fxDustScale);
		DM_GET("Effects", fxAirJumpPuffModel);
		DM_GET("Effects", fxAirJumpPuffScale);
		DM_GET("Effects", fxAirJumpPuffModel2);
		DM_GET("Effects", fxAirJumpPuffScale2);
		DM_GET("Effects", fxParticleLifetime);
#undef DM_GET

		maxCharges = std::max(maxCharges, 0);
		chargeRegenTime = std::max(chargeRegenTime, 0.01f);
		dashDuration = std::max(dashDuration, 0.01f);

		SKSE::log::info("Configurações carregadas de {}", a_path.string());
	}
}
